// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <wbackend.h>
#include <wbufferrenderer.h>
#include <wquicktextureproxy.h>
#include <woutput.h>
#include <woutputlayer.h>
#include <woutputrenderwindow.h>
#include <woutputviewport.h>
#include <wrenderhelper.h>
#include <wserver.h>
#include <wlr_all.h>

extern "C" {
#include <wlr/interfaces/wlr_output.h>
}

#include <QGuiApplication>
#include <QPainter>
#include <QQuickPaintedItem>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>

WAYLIB_SERVER_USE_NAMESPACE

class CursorImage : public QQuickPaintedItem
{
public:
    using QQuickPaintedItem::QQuickPaintedItem;

    void paint(QPainter *painter) override
    {
        painter->fillRect(boundingRect(), Qt::red);
    }
};

class OutputFrameTest : public QObject
{
    Q_OBJECT

    void checkCursorPixels(wlr_buffer *buffer)
    {
        void *data = nullptr;
        uint32_t format = 0;
        size_t stride = 0;
        QVERIFY(wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ,
                                                 &data, &format, &stride));
        const auto end = qScopeGuard([&] { wlr_buffer_end_data_ptr_access(buffer); });
        QImage image(static_cast<uchar *>(data), buffer->width, buffer->height, stride,
                     QImage::Format_ARGB32_Premultiplied);
        QCOMPARE(image.pixelColor(8, 8), QColor(Qt::red));
        if (buffer->height > 16)
            QCOMPARE(image.pixelColor(8, 16), QColor(Qt::transparent));
    }

    QColor mirrorPixel(WOutputViewport &mirror, int x)
    {
        auto *buffer = mirror.bufferRenderer()->lastBuffer();
        void *data = nullptr;
        uint32_t format = 0;
        size_t stride = 0;
        if (!buffer || !wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ,
                                                         &data, &format, &stride))
            return {};
        const auto end = qScopeGuard([&] { wlr_buffer_end_data_ptr_access(buffer); });
        return QImage(static_cast<const uchar *>(data), buffer->width, buffer->height,
                      stride, QImage::Format_RGB32).pixelColor(x, 18);
    }

    void mirrorCursor(WOutputRenderWindow &window, WOutputViewport &source, WOutputViewport &mirror)
    {
        source.setColorLoadPolicy(WGlobal::ColorLoadPolicy::Clear);
        source.bufferRenderer()->setClearColor(Qt::black);
        QQuickItem content(window.contentItem());
        content.setX(64);
        content.setSize({64, 64});
        WQuickTextureProxy proxy(&content);
        proxy.setSize(content.size());
        proxy.setSourceItem(&source);
        mirror.setX(64);
        mirror.setInput(&content);
        mirror.setDepends({&source});

        CursorImage image(window.contentItem());
        image.setSize({16, 16});
        image.setPosition({8, 10});
        WOutputLayer layer(&image);
        layer.setFlags(WOutputLayer::Cursor);
        layer.setOutputs({&source});
        layer.setKeepLayer(true);
        source.output()->setForceSoftwareCursor(true);
        const auto cleanup = qScopeGuard([&] {
            layer.setEnabled(false);
            source.output()->setForceSoftwareCursor(false);
            mirror.resetInput();
            mirror.setDepends({});
        });
        auto render = [&] {
            source.output()->handle()->frame_pending = false;
            window.render(&source, true);
            mirror.output()->handle()->frame_pending = false;
            window.render(&mirror, true);
        };
        // Inline software cursor before the independent cursor layer is enabled.
        render();
        render();
        QCOMPARE(mirrorPixel(mirror, 16), QColor(Qt::red));
        image.setVisible(false);
        render();
        QVERIFY(mirrorPixel(mirror, 16) != QColor(Qt::red));
        layer.setEnabled(true);
        image.setVisible(true);
        render();
        QVERIFY(source.output()->handle()->cursor_front_buffer);
        checkCursorPixels(source.output()->handle()->cursor_front_buffer);
        QCOMPARE(mirrorPixel(mirror, 16), QColor(Qt::red));
        image.setX(32);
        source.output()->handle()->frame_pending = false;
        wlr_output_send_frame(source.output()->handle());
        mirror.output()->handle()->frame_pending = false;
        wlr_output_send_frame(mirror.output()->handle());
        QVERIFY(mirrorPixel(mirror, 16) != QColor(Qt::red));
        QCOMPARE(mirrorPixel(mirror, 40), QColor(Qt::red));

        // Hardware planes are mapped separately and must leave the texture.
        source.output()->setForceSoftwareCursor(false);
        render();
        QVERIFY(source.output()->handle()->hardware_cursor);
        QVERIFY(mirrorPixel(mirror, 40) != QColor(Qt::red));
        source.output()->setForceSoftwareCursor(true);
        render();
        QCOMPARE(mirrorPixel(mirror, 40), QColor(Qt::red));
        image.setVisible(false);
        render();
        QVERIFY(mirrorPixel(mirror, 40) != QColor(Qt::red));
    }

    void cursorCapture(WOutputRenderWindow &window, WOutputViewport &viewport)
    {
        auto *output = viewport.output();
        auto *out = output->handle();

        CursorImage image(window.contentItem());
        image.setSize({16, 16});
        image.setPosition({8, 10});
        WOutputLayer layer(&image);
        output->setForceSoftwareCursor(true);
        QVERIFY(output->forceSoftwareCursor());
        layer.setFlags(WOutputLayer::Cursor);
        layer.setCursorHotSpot({2, 3});
        layer.setOutputs({&viewport});
        layer.setKeepLayer(true);
        layer.setEnabled(true);
        const auto detach = qScopeGuard([&] { layer.setEnabled(false); });
        auto frame = [&] {
            viewport.update();
            out->frame_pending = false;
            wlr_output_send_frame(out);
        };

        // Capture starts in software mode, before any plane has been used.
        frame();
        QVERIFY(!out->hardware_cursor);
        QVERIFY(out->cursor_swapchain && out->cursor_front_buffer);
        wlr_ext_image_capture_source_v1 source;
        wlr_ext_image_capture_source_v1_init(&source, nullptr);
        const auto finish = qScopeGuard([&] { wlr_ext_image_capture_source_v1_finish(&source); });
        QVERIFY(wlr_ext_image_capture_source_v1_set_constraints_from_swapchain(
            &source, out->cursor_swapchain, out->renderer));
        QCOMPARE(source.width, 16u);
        QCOMPARE(source.height, 16u);
        QVERIFY(source.shm_formats_len > 0);
        checkCursorPixels(out->cursor_front_buffer);

        output->setForceSoftwareCursor(false);
        frame();
        QVERIFY(out->hardware_cursor && out->hardware_cursor->visible);
        QCOMPARE(out->hardware_cursor->hotspot_x, 2);
        QCOMPARE(out->hardware_cursor->hotspot_y, 3);
        QCOMPARE(out->hardware_cursor->x, 10.);
        QCOMPARE(out->hardware_cursor->y, 13.);
        output->setForceSoftwareCursor(true);
        frame();
        QVERIFY(!out->hardware_cursor && out->cursor_front_buffer);
        checkCursorPixels(out->cursor_front_buffer);
        wlr_output_lock_software_cursors(out, true);
        output->setForceSoftwareCursor(false);
        frame();
        QVERIFY(!out->hardware_cursor && out->cursor_front_buffer);
        QCOMPARE(out->cursor_swapchain->width, 16);
        QCOMPARE(out->cursor_swapchain->height, 16);
        checkCursorPixels(out->cursor_front_buffer);
        wlr_output_lock_software_cursors(out, false);
        frame();
        QVERIFY(out->hardware_cursor);
        layer.setEnabled(false);
        QVERIFY(!out->hardware_cursor && !out->cursor_front_buffer);

        // Headless commits require the original backend vtable. Simulate a
        // fixed-size plane without calling that backend's commit hook.
        auto *original = out->impl;
        auto impl = *original;
        impl.commit = [](wlr_output *, const wlr_output_state *) { return true; };
        impl.get_cursor_sizes = [](wlr_output *, size_t *count) {
            static const wlr_output_cursor_size sizes[] = {{16, 32}};
            *count = 1;
            return sizes;
        };
        out->impl = &impl;
        const auto restore = qScopeGuard([&] { out->impl = original; });
        layer.setEnabled(true);
        frame();
        QVERIFY(out->hardware_cursor && out->cursor_front_buffer);
        QCOMPARE(out->cursor_swapchain->width, 16);
        QCOMPARE(out->cursor_swapchain->height, 32);
        QCOMPARE(out->cursor_front_buffer->height, 32);
        checkCursorPixels(out->cursor_front_buffer);

        impl.set_cursor = [](wlr_output *, wlr_buffer *buffer, int, int) { return !buffer; };
        frame();
        QVERIFY(!out->hardware_cursor && out->cursor_front_buffer);
        checkCursorPixels(out->cursor_front_buffer);

        impl.get_cursor_sizes = [](wlr_output *, size_t *count) -> const wlr_output_cursor_size * {
            *count = 0;
            return nullptr;
        };
        impl.get_cursor_formats = [](wlr_output *, uint32_t) -> const wlr_drm_format_set * {
            return nullptr;
        };
        image.update();
        frame();
        QVERIFY(!out->hardware_cursor && out->cursor_front_buffer);
        QCOMPARE(out->cursor_swapchain->height, 16);
        QCOMPARE(out->cursor_front_buffer->height, 16);
        layer.setEnabled(false);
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

        cursorCapture(window, a);
        mirrorCursor(window, a, b);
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
