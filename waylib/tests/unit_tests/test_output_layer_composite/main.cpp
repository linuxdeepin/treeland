// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <wbackend.h>
#include <woutput.h>
#include <woutputlayer.h>
#include <woutputrenderwindow.h>
#include <woutputviewport.h>
#include <wrenderhelper.h>
#include <wserver.h>
#include <wlr_all.h>

#include <QGuiApplication>
#include <QImage>
#include <QScopeGuard>
#include <QTest>

#include <private/qquickrectangle_p.h>

#include <memory>
#include <vector>

WAYLIB_SERVER_USE_NAMESPACE

// Keeps a copy of the last frame committed to the output.
struct CommittedFrame
{
    explicit CommittedFrame(wlr_output *output)
    {
        listener.notify = [](wl_listener *l, void *data) {
            CommittedFrame *self = wl_container_of(l, self, listener);
            self->capture(static_cast<wlr_output_event_commit *>(data)->state);
        };
        wl_signal_add(&output->events.commit, &listener);
    }

    ~CommittedFrame() { wl_list_remove(&listener.link); }

    void capture(const wlr_output_state *state)
    {
        if (!(state->committed & WLR_OUTPUT_STATE_BUFFER))
            return;
        void *data = nullptr;
        uint32_t format = 0;
        size_t stride = 0;
        if (!wlr_buffer_begin_data_ptr_access(state->buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ,
                                              &data, &format, &stride))
            return;
        image = QImage(static_cast<const uchar *>(data), state->buffer->width,
                       state->buffer->height, static_cast<qsizetype>(stride),
                       QImage::Format_RGB32).copy();
        wlr_buffer_end_data_ptr_access(state->buffer);
    }

    wl_listener listener;
    QImage image;
};

class OutputLayerCompositeTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void hidingSeveralLayersRemovesAllOfThem()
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
        QCOMPARE(outputs.size(), 1);

        constexpr int cell = 16;
        constexpr int layerCount = 5;

        WOutputRenderWindow window;
        window.setWidth(cell * layerCount);
        window.setHeight(cell);
        window.init(renderer, allocator);
        WOutputViewport viewport(window.contentItem());
        viewport.setSize(QSizeF(cell * layerCount, cell));
        viewport.setOutput(outputs[0]);
        {
            wlr_output_state state;
            wlr_output_state_init(&state);
            const auto stateCleanup = qScopeGuard([&] { wlr_output_state_finish(&state); });
            wlr_output_state_set_custom_mode(&state, cell * layerCount, cell, 60000);
            wlr_output_state_set_enabled(&state, true);
            QVERIFY(wlr_output_commit_state(outputs[0]->handle(), &state));
        }

        QQuickRectangle background(window.contentItem());
        background.setSize(QSizeF(cell * layerCount, cell));
        background.setColor(Qt::blue);

        std::vector<std::unique_ptr<QQuickRectangle>> items;
        for (int i = 0; i < layerCount; ++i) {
            auto item = std::make_unique<QQuickRectangle>(window.contentItem());
            item->setPosition(QPointF(i * cell, 0));
            item->setSize(QSizeF(cell, cell));
            item->setColor(Qt::red);
            auto *layer = new WOutputLayer(item.get());
            // Composite through the shadow renderer, like the OpenGL path does.
            layer->setForce(true);
            layer->setZ(i + 1);
            layer->setOutputs({ &viewport });
            layer->setEnabled(true);
            items.push_back(std::move(item));
        }

        CommittedFrame frame(outputs[0]->handle());
        auto render = [&] {
            frame.image = {};
            outputs[0]->handle()->frame_pending = false;
            window.render(&viewport, true);
        };
        auto isRed = [&](int i) {
            return frame.image.pixelColor(i * cell + cell / 2, cell / 2) == QColor(Qt::red);
        };

        // The very first frame is committed without a buffer.
        render();
        render();
        QVERIFY(!frame.image.isNull());
        for (int i = 0; i < layerCount; ++i)
            QVERIFY2(isRed(i), qPrintable(QStringLiteral("layer %1 is missing").arg(i)));

        // Drop all layers but the first one in a single frame.
        for (int i = 1; i < layerCount; ++i)
            items[i]->setVisible(false);
        render();
        QVERIFY(!frame.image.isNull());
        QVERIFY(isRed(0));
        for (int i = 1; i < layerCount; ++i)
            QVERIFY2(!isRed(i), qPrintable(QStringLiteral("layer %1 is still shown").arg(i)));
    }
};

int main(int argc, char **argv)
{
    qputenv("WLR_BACKENDS", "headless");
    qputenv("WLR_HEADLESS_OUTPUTS", "1");
    qputenv("QT_QUICK_BACKEND", "software");
    // The headless backend accepts every hardware layer; composite them instead.
    qputenv("WAYLIB_NO_HARDWARE_LAYERS", "1");
    WServer::initializeQPA();
    QGuiApplication app(argc, argv);
    OutputLayerCompositeTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "main.moc"
