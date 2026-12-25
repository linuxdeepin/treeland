// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "output/cursorrenderpolicy.h"
#include <wbackend.h>
#include <woutputcursorrenderwindow.h>
#include <woutput.h>
#include <woutputitem.h>
#include <wquickcursor.h>
#include <woutputrenderwindow.h>
#include <woutputviewport.h>
#include <wrenderhelper.h>
#include <wserver.h>
#include <wlr_all.h>

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QScopeGuard>
#include <QTest>
#include <drm_fourcc.h>

WAYLIB_SERVER_USE_NAMESPACE

class CursorPolicyTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void sharedWindowAndIndependentPlanes()
    {
        WServer server;
        auto *backend = server.attach<WBackend>();
        server.start();
        auto *renderer = WRenderHelper::createRenderer(backend->handle());
        QVERIFY(renderer);
        const auto rendererCleanup = qScopeGuard([&] { wlr_renderer_destroy(renderer); });
        auto *allocator = wlr_allocator_autocreate(backend->handle(), renderer);
        QVERIFY(allocator);
        const auto allocatorCleanup = qScopeGuard([&] { wlr_allocator_destroy(allocator); });
        QVERIFY(wlr_backend_start(backend->handle()));
        const auto outputs = backend->outputList();
        QCOMPARE(outputs.size(), 2);

        WOutputRenderWindow window;
        window.setWidth(128);
        window.setHeight(64);
        window.init(renderer, allocator);
        WOutputViewport a(window.contentItem());
        WOutputViewport b(window.contentItem());
        a.setOutput(outputs[0]);
        b.setOutput(outputs[1]);
        for (int i = 0; i < outputs.size(); ++i) {
            wlr_output_state state;
            wlr_output_state_init(&state);
            const auto stateCleanup = qScopeGuard([&] { wlr_output_state_finish(&state); });
            wlr_output_state_set_custom_mode(&state, 64, 64, i == 0 ? 60000 : 144000);
            wlr_output_state_set_enabled(&state, true);
            QVERIFY(wlr_output_commit_state(outputs[i]->handle(), &state));
        }

        qmlRegisterType<WQuickCursor>("CursorTest", 1, 0, "Cursor");
        QQmlEngine engine;
        QQmlComponent delegate(&engine);
        delegate.setData(R"(
            import CursorTest 1.0
            Cursor {
                required property var outputCursor
                cursor: outputCursor.cursor
                output: outputCursor.output.output
                visible: valid && outputCursor.visible
                x: outputCursor.hardware ? 0 : cursor.position.x
                y: outputCursor.hardware ? 0 : cursor.position.y
            }
        )", QUrl());
        QVERIFY2(delegate.isReady(), qPrintable(delegate.errorString()));
        wlr_output_impl impl = *outputs[0]->handle()->impl;
        impl.get_cursor_sizes = nullptr;
        impl.set_cursor = [](wlr_output *, wlr_buffer *, int, int) { return true; };
        impl.move_cursor = [](wlr_output *, int, int) { return true; };
        wlr_drm_format_set formats{};
        QVERIFY(wlr_drm_format_set_add(&formats, DRM_FORMAT_ARGB8888, DRM_FORMAT_MOD_INVALID));
        struct Plane : wlr_output_impl {
            const wlr_drm_format_set *formats;
        } plane{impl, &formats};
        plane.get_cursor_formats = [](wlr_output *out, uint32_t) {
            return static_cast<const Plane *>(out->impl)->formats;
        };
        const auto *original = outputs[0]->handle()->impl;
        QCOMPARE(outputs[1]->handle()->impl, original);
        const auto restore = qScopeGuard([&] {
            for (auto *output : outputs)
                output->handle()->impl = original;
            wlr_drm_format_set_finish(&formats);
        });

        CursorRenderPolicy policy;
        WOutputItem first(window.contentItem());
        WOutputItem second(window.contentItem());
        WCursor cursor;
        QPixmap pixmap(16, 16);
        pixmap.fill(Qt::green);
        cursor.setCursor(QCursor(pixmap, 2, 2));
        cursor.setVisible(true);
        cursor.handle()->x = cursor.handle()->y = 10;
        // Overlap the viewports to exercise two simultaneous hardware planes.
        int index = 0;
        for (auto *item : { &first, &second }) {
            auto *output = outputs[index++];
            output->handle()->impl = &plane;
            QQmlEngine::setContextForObject(item, engine.rootContext());
            item->setHardwareCursorEnabled(true);
            item->setCursorDelegate(&delegate);
            policy.addOutput(item);
            item->setOutput(output);
            output->addCursor(&cursor);
        }
        const auto remove = qScopeGuard([&] {
            for (auto *output : outputs)
                output->removeCursor(&cursor);
        });
        auto hardware = [](WOutputItem &item) -> QPointer<WOutputCursorRenderWindow> {
            return qobject_cast<WOutputCursorRenderWindow *>(item.cursorItems().first()->window());
        };
        auto left = hardware(first);
        auto right = hardware(second);
        QVERIFY(left && right && left != right);
        outputs[0]->setForceSoftwareCursor(true);
        QVERIFY(!left && !right);
        QCOMPARE(first.cursorItems().first()->window(), &window);
        QCOMPARE(second.cursorItems().first()->window(), &window);
        outputs[1]->setForceSoftwareCursor(true);
        outputs[0]->setForceSoftwareCursor(false);
        QVERIFY(!hardware(first) && !hardware(second));
        outputs[1]->setForceSoftwareCursor(false);
        left = hardware(first);
        right = hardware(second);
        QVERIFY(left && right);
        plane.move_cursor = [](wlr_output *, int, int) { return false; };
        cursor.handle()->x++;
        Q_EMIT cursor.positionChanged();
        QVERIFY(!left && !right);
        QCOMPARE(first.cursorItems().first()->window(), &window);
        QCOMPARE(second.cursorItems().first()->window(), &window);
        plane.move_cursor = impl.move_cursor;
        cursor.setVisible(false);
        cursor.setVisible(true);
        left = hardware(first);
        right = hardware(second);
        QVERIFY(left && right);
        second.setX(64);
        cursor.handle()->x++;
        Q_EMIT cursor.positionChanged();
        QVERIFY(left && !right);
        QVERIFY(second.cursorItems().isEmpty());
        cursor.setVisible(false);
        QVERIFY(!left && !right);
        QVERIFY(first.cursorItems().isEmpty() && second.cursorItems().isEmpty());
        QCOMPARE(cursor.eventWindow(), &window);
    }
};

int main(int argc, char **argv)
{
    qputenv("WLR_BACKENDS", "headless");
    qputenv("WLR_HEADLESS_OUTPUTS", "2");
    qputenv("QT_QUICK_BACKEND", "software");
    WServer::initializeQPA();
    QGuiApplication app(argc, argv);
    CursorPolicyTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "main.moc"
