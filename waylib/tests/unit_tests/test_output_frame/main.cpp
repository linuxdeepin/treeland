// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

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
#include <QKeyEvent>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>
#include <drm_fourcc.h>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
struct CursorBackend : wlr_output_impl
{
    mutable int sets = 0;
    mutable int clears = 0;
    mutable int moves = 0;
    mutable QSize imageSize;
    mutable QRgb firstPixel = 0;
    mutable uint32_t imageFormat = DRM_FORMAT_INVALID;
    wlr_drm_format_set formats{};
    bool failMove = false;
    bool requestFrame = false;

    explicit CursorBackend(const wlr_output_impl &impl)
        : wlr_output_impl(impl)
    {
        get_cursor_sizes = nullptr;
        get_cursor_formats = [](wlr_output *out, uint32_t) {
            return &static_cast<const CursorBackend *>(out->impl)->formats;
        };
        set_cursor = setCursor;
        move_cursor = moveCursor;
    }

    ~CursorBackend() { wlr_drm_format_set_finish(&formats); }

    static bool setCursor(wlr_output *output, wlr_buffer *buffer, int, int)
    {
        auto *self = static_cast<const CursorBackend *>(output->impl);
        if (buffer) {
            ++self->sets;
            self->imageSize = QSize(buffer->width, buffer->height);
            void *data = nullptr;
            size_t stride = 0;
            if (wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ,
                                                 &data, &self->imageFormat, &stride)) {
                self->firstPixel = *static_cast<const QRgb *>(data);
                wlr_buffer_end_data_ptr_access(buffer);
            }
        } else {
            ++self->clears;
        }
        return true;
    }

    static bool moveCursor(wlr_output *output, int, int)
    {
        auto *self = static_cast<const CursorBackend *>(output->impl);
        ++self->moves;
        if (self->requestFrame)
            output->needs_frame = true;
        return !self->failMove;
    }
};
}

class OutputFrameTest : public QObject
{
    Q_OBJECT

private:
    void cursorMotionSkipsMainWindow(WOutputRenderWindow &window, WOutput *output,
                                     WOutputLayout *layout = nullptr)
    {
        auto *handle = output->handle();
        const auto *original = handle->impl;
        CursorBackend backend(*original);
        QVERIFY(wlr_drm_format_set_add(&backend.formats, DRM_FORMAT_ARGB8888, DRM_FORMAT_MOD_INVALID));
        const auto restore = qScopeGuard([&] { handle->impl = original; });
        handle->impl = &backend;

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
        WOutputItem item(window.contentItem());
        QQmlEngine::setContextForObject(&item, engine.rootContext());
        item.setHardwareCursorEnabled(true);
        item.setCursorDelegate(&delegate);
        item.setOutput(output);
        WCursor cursor;
        QPixmap pixmap(16, 16);
        pixmap.fill(Qt::green);
        cursor.setCursor(QCursor(pixmap, 2, 2));
        cursor.setVisible(true);
        cursor.handle()->x = cursor.handle()->y = 10;
        if (layout)
            cursor.setLayout(layout);
        else
            output->addCursor(&cursor);
        const auto remove = qScopeGuard([&] {
            if (!layout)
                output->removeCursor(&cursor);
        });
        QVERIFY(backend.sets > 0);
        QVERIFY(handle->hardware_cursor && handle->cursor_front_buffer && handle->cursor_swapchain);
        if (layout) {
            QCOMPARE(wl_list_length(&handle->cursors), 1);
            QCOMPARE(backend.firstPixel, qRgb(0, 255, 0));
            QCOMPARE(handle->cursor_swapchain->width, 16);
            QCOMPARE(handle->cursor_swapchain->height, 16);
            QCOMPARE(handle->hardware_cursor->hotspot_x, 2);
            QCOMPARE(handle->hardware_cursor->hotspot_y, 2);
        }
        QCOMPARE(cursor.eventWindow(), &window);
        // The headless commit implementation verifies its own vtable.
        handle->impl = original;
        handle->frame_pending = false;
        wlr_output_send_frame(handle);
        const int sets = backend.sets;
        const int moves = backend.moves;
        QSignalSpy rendered(&window, &WOutputRenderWindow::renderEnd);
        backend.requestFrame = true;
        for (int x = 11; x < 21; ++x) {
            handle->frame_pending = false;
            handle->needs_frame = false;
            handle->impl = &backend;
            if (layout) {
                cursor.setPosition({ qreal(x), 10 });
                QCOMPARE(handle->hardware_cursor->x, double(x));
            } else {
                cursor.handle()->x = x;
                Q_EMIT cursor.positionChanged();
            }
            handle->impl = original;
            wlr_output_send_frame(handle);
        }
        QCOMPARE(backend.moves, moves + 10);
        QCOMPARE(backend.sets, sets);
        QCOMPARE(rendered.size(), 0);
        handle->impl = &backend;
        QPointer<WOutputCursorRenderWindow> hardware =
            qobject_cast<WOutputCursorRenderWindow *>(item.cursorItems().first()->window());
        QVERIFY(hardware);
        QCOMPARE(item.cursorItems().first()->parentItem(), hardware->contentItem());
        for (auto *child : window.contentItem()->childItems())
            QVERIFY(!qobject_cast<WQuickCursor *>(child));
        pixmap.fill(Qt::red);
        cursor.setCursor(QCursor(pixmap, 3, 3));
        QCoreApplication::sendPostedEvents(&item, QEvent::MetaCall);
        QCOMPARE(backend.sets, sets + 1);
        QCOMPARE(backend.firstPixel, qRgb(255, 0, 0));
        QCOMPARE(rendered.size(), 0);
        pixmap.fill(Qt::blue);
        cursor.setCursor(QCursor(pixmap, 4, 4));
        output->setForceSoftwareCursor(true);
        QVERIFY(hardware.isNull());
        QPointer<QQuickItem> software = item.cursorItems().first();
        QCOMPARE(software->parentItem(), window.contentItem());
        QCOMPARE(cursor.eventWindow(), &window);
        output->setForceSoftwareCursor(false);
        QVERIFY(software.isNull());
        hardware = qobject_cast<WOutputCursorRenderWindow *>(item.cursorItems().first()->window());
        QVERIFY(hardware);
        QCOMPARE(cursor.eventWindow(), &window);
        const int restoredSets = backend.sets;
        QCoreApplication::sendPostedEvents(&item, QEvent::MetaCall);
        QCOMPARE(backend.sets, restoredSets);
        if (layout) {
            QVERIFY(handle->hardware_cursor && handle->cursor_front_buffer);
            QCOMPARE(backend.firstPixel, qRgb(0, 0, 255));
            QCOMPARE(wl_list_length(&handle->cursors), 1);
            cursor.setVisible(false);
            QVERIFY(!handle->cursor_front_buffer);
            return;
        }
        backend.failMove = true;
        cursor.handle()->x++;
        Q_EMIT cursor.positionChanged();
        QVERIFY(hardware.isNull());
        QCOMPARE(item.cursorItems().first()->window(), &window);
        const int failedSets = backend.sets;
        cursor.handle()->x++;
        Q_EMIT cursor.positionChanged();
        QCOMPARE(backend.sets, failedSets);
    }

    void hardwareCursorFallback(WOutput *output, WOutput *other)
    {
        auto *handle = output->handle();
        const auto *original = handle->impl;
        CursorBackend cursorBackend(*original);
        const auto restore = qScopeGuard([&] { handle->impl = original; });
        handle->impl = &cursorBackend;

        auto *otherHandle = other->handle();
        const auto *otherOriginal = otherHandle->impl;
        CursorBackend otherBackend(*otherOriginal);
        const auto restoreOther = qScopeGuard([&] { otherHandle->impl = otherOriginal; });
        otherHandle->impl = &otherBackend;
        QVERIFY(wlr_drm_format_set_add(&cursorBackend.formats, DRM_FORMAT_ARGB8888, DRM_FORMAT_MOD_INVALID));
        QVERIFY(wlr_drm_format_set_add(&otherBackend.formats, DRM_FORMAT_ABGR8888, DRM_FORMAT_MOD_INVALID));
        QImage image(32, 32, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::red);
        WOutputCursorRenderWindow otherCursor(other);
        WOutputCursorRenderWindow cursor(output);
        QVERIFY(cursor.flags().testFlag(Qt::WindowTransparentForInput));
        QVERIFY(cursor.flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QKeyEvent key(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier);
        QCoreApplication::sendEvent(&cursor, &key);
        QVERIFY(!key.isAccepted());

        QVERIFY(cursor.present(image, image.size(), { 2, 3 }, { 5, 6 }));
        QVERIFY(otherCursor.present(image, image.size(), {}, { 1, 2 }));
        QVERIFY(handle->cursor_swapchain);
        QVERIFY(otherHandle->cursor_swapchain);
        QVERIFY(handle->cursor_swapchain != otherHandle->cursor_swapchain);
        QCOMPARE(QSize(handle->cursor_swapchain->width, handle->cursor_swapchain->height), image.size());
        QVERIFY(handle->cursor_front_buffer);
        QVERIFY(handle->hardware_cursor && handle->hardware_cursor->visible);
        QCOMPARE(handle->hardware_cursor->hotspot_x, 2);
        QCOMPARE(handle->hardware_cursor->hotspot_y, 3);
        QCOMPARE(cursorBackend.imageFormat, DRM_FORMAT_ARGB8888);
        QCOMPARE(cursorBackend.firstPixel, qRgb(255, 0, 0));
        QCOMPARE(otherBackend.imageFormat, DRM_FORMAT_ABGR8888);
        const int moves = cursorBackend.moves;
        const int otherMoves = otherBackend.moves;
        QVERIFY(cursor.moveCursor({ 6, 7 }));
        QCOMPARE(handle->hardware_cursor->x, 6.0);
        QCOMPARE(handle->hardware_cursor->y, 7.0);
        QCOMPARE(cursorBackend.sets, 1);
        QCOMPARE(cursorBackend.moves, moves + 1);
        output->setForceSoftwareCursor(true);
        QVERIFY(!cursor.moveCursor({ 6, 7 }));
        QVERIFY(!handle->hardware_cursor);
        QVERIFY(!handle->cursor_front_buffer);
        QVERIFY(otherHandle->cursor_front_buffer);
        QVERIFY(otherCursor.active());
        QCOMPARE(otherBackend.moves, otherMoves);
        QCOMPARE(otherBackend.clears, 0);
        QVERIFY(!cursor.active());
        QCOMPARE(cursorBackend.clears, 1);
        wlr_output_lock_software_cursors(handle, true);
        output->setForceSoftwareCursor(false);
        QVERIFY(!cursor.present(image, image.size(), {}, { 6, 7 }));
        wlr_output_lock_software_cursors(handle, false);
        cursorBackend.failMove = true;
        QVERIFY(!cursor.present(image, image.size(), {}, { 7, 8 }));
        QCOMPARE(cursorBackend.clears, 2);
        QVERIFY(!cursor.active());
        cursorBackend.failMove = false;
        QVERIFY(cursor.present(image, image.size(), {}, { 7, 8 }));
        cursor.clear();
        QCOMPARE(cursorBackend.clears, 3);

        cursorBackend.get_cursor_sizes = [](wlr_output *, size_t *count) {
            static const wlr_output_cursor_size sizes[] = { { 64, 64 }, { 32, 48 } };
            *count = 2;
            return sizes;
        };
        QVERIFY(cursor.present(image, image.size(), {}, { 7, 8 }));
        // wlroots chooses the first supported size that fits the texture.
        QCOMPARE(cursorBackend.imageSize, QSize(64, 64));
        QVERIFY(handle->cursor_swapchain && handle->cursor_front_buffer);
        QCOMPARE(QSize(handle->cursor_swapchain->width, handle->cursor_swapchain->height), QSize(64, 64));
        QCOMPARE(QSize(handle->cursor_front_buffer->width, handle->cursor_front_buffer->height),
                 cursorBackend.imageSize);
        cursor.clear();
        QVERIFY(!handle->hardware_cursor);
        QVERIFY(!handle->cursor_front_buffer);
    }

private Q_SLOTS:
    void nativeFramesOnlyCommitTheirOutput()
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

        QSignalSpy rendered(&window, &WOutputRenderWindow::renderEnd);
        auto prepare = [&] {
            // Both outputs are dirty and ready. Emit frames explicitly rather
            // than dispatching the headless backend's refresh timers.
            a.update();
            b.update();
            for (auto *output : outputs)
                output->handle()->frame_pending = false;
            rendered.clear();
        };

        prepare();
        wlr_output_send_frame(outputs[0]->handle());
        QCOMPARE(rendered.size(), 1);
        QCOMPARE(qvariant_cast<QList<QPointer<WOutput>>>(rendered.takeFirst().first()),
                 QList<QPointer<WOutput>>{outputs[0]});

        prepare();
        wlr_output_send_frame(outputs[1]->handle());
        QCOMPARE(rendered.size(), 1);
        QCOMPARE(qvariant_cast<QList<QPointer<WOutput>>>(rendered.takeFirst().first()),
                 QList<QPointer<WOutput>>{outputs[1]});

        hardwareCursorFallback(outputs[0], outputs[1]);
        QCOMPARE(rendered.size(), 0);
        cursorMotionSkipsMainWindow(window, outputs[0]);
        WOutputLayout layout(&server);
        layout.add(outputs[0], {});
        cursorMotionSkipsMainWindow(window, outputs[0], &layout);
        layout.remove(outputs[0]);
    }
};

int main(int argc, char **argv)
{
    qputenv("WLR_BACKENDS", "headless");
    qputenv("WLR_HEADLESS_OUTPUTS", "2");
    qputenv("QT_QUICK_BACKEND", "software");
    WServer::initializeQPA();
    QGuiApplication app(argc, argv);
    OutputFrameTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "main.moc"
