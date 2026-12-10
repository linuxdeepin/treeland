// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "core/rootsurfacecontainer.h"
#include "core/shellhandler.h"
#include "core/treeland.h"
#include "core/treelandinit.h"
#include "core/waylandserver.h"
#include "dconfig/dconfigmanager.h"
#include "modules/prelaunch-splash/prelaunchsplash.h"
#include "output/output.h"
#include "output/outputmanager.h"
#include "server-bridge.h"
#include "session/session.h"
#include "session/sessionmanager.h"
#include "session/sessionprelaunch.h"
#include "session/sessionprotocols.h"
#include "surface/seatsurfacemanager.h"
#include "surface/surfacewrapper.h"
#include "test-accounts-service.h"
#include "test-dconfig-service.h"
#include "treelandconfig.hpp"
#include "workspace/workspace.h"
#include "xdg-toplevel-client.h"

#include <wbackend.h>
#include <woutput.h>
#include <woutputlayout.h>
#include <woutputrenderwindow.h>
#include <woutputviewport.h>
#include <wsocket.h>
#include <wxdgshell.h>
#include <wxdgtoplevelsurface.h>

#include <wlr_all.h>

#include <QCoreApplication>
#include <QEventLoop>
#include <QMetaMethod>
#include <QMetaObject>
#include <QPointer>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {

struct NextOutputIdentity
{
    QByteArray model;
    QByteArray serial;
    wl_listener listener {};
    bool installed = false;
};

NextOutputIdentity g_nextIdentity;

void onHeadlessNewOutput(wl_listener *listener, void *data)
{
    Q_UNUSED(listener);
    auto *wlrOut = static_cast<wlr_output *>(data);
    if (!wlrOut)
        return;

    if (!g_nextIdentity.model.isEmpty()) {
        std::free(wlrOut->model);
        wlrOut->model = strdup(g_nextIdentity.model.constData());
    }
    if (!g_nextIdentity.serial.isEmpty()) {
        std::free(wlrOut->serial);
        wlrOut->serial = strdup(g_nextIdentity.serial.constData());
    }
}

void installHeadlessIdentityHook(WBackend *backend)
{
    if (g_nextIdentity.installed || !backend)
        return;

    wlr_backend *multi = backend->handle();
    wlr_backend *headless = nullptr;
    wlr_multi_for_each_backend(
        multi,
        [](wlr_backend *sub, void *data) {
            if (wlr_backend_is_headless(sub))
                *static_cast<wlr_backend **>(data) = sub;
        },
        &headless);
    if (!headless)
        return;

    g_nextIdentity.listener.notify = onHeadlessNewOutput;
    // Insert at the head of listener_list so model/serial are set before
    // wlr_multi_backend forwards new_output to WBackend::outputAdded().
    wl_list_insert(&headless->events.new_output.listener_list, &g_nextIdentity.listener.link);
    g_nextIdentity.installed = true;
}

class HeadlessClientDriver : public QObject
{
    Q_OBJECT
public:
    explicit HeadlessClientDriver(const QByteArray &socketName, QObject *parent = nullptr)
        : QObject(parent)
        , m_socketName(socketName)
        , m_shared(std::make_shared<Shared>())
    {
    }

    ~HeadlessClientDriver() override { stop(); }

    bool start()
    {
        m_thread = std::thread(&HeadlessClientDriver::run, m_socketName, m_shared, QPointer<HeadlessClientDriver>(this));
        waitUntil([this] { return m_shared->started; }, 10000);
        std::lock_guard<std::mutex> lock(m_shared->mutex);
        return m_shared->started && m_shared->connected;
    }

    void stop()
    {
        if (!m_thread.joinable())
            return;
        {
            std::lock_guard<std::mutex> lock(m_shared->mutex);
            m_shared->quit = true;
        }
        m_shared->cv.notify_all();
        waitUntil([this] { return m_shared->exited.load(); }, 5000);
        if (m_shared->exited.load()) {
            m_thread.join();
        } else {
            std::fprintf(stderr, "HeadlessClientDriver: thread did not exit in time\n");
            m_thread.detach();
        }
    }

    bool createWindow(int width, int height)
    {
        quint64 id = 0;
        {
            std::lock_guard<std::mutex> lock(m_shared->mutex);
            id = ++m_shared->nextCmdId;
            m_shared->queue.push_back({ id, width, height });
        }
        m_shared->cv.notify_all();
        const bool done = waitUntil([this, id] {
            return m_shared->completedId >= id || !m_shared->connected;
        }, 10000);
        if (!done)
            return false;
        std::lock_guard<std::mutex> lock(m_shared->mutex);
        return m_shared->lastOk;
    }

    bool roundtrip()
    {
        return createWindow(0, 0);
    }

Q_SIGNALS:
    void stateUpdated();

private:
    struct Command
    {
        quint64 id = 0;
        int width = 0;
        int height = 0;
    };

    struct Shared
    {
        std::mutex mutex;
        std::condition_variable cv;
        std::deque<Command> queue;
        std::atomic<bool> exited { false };
        bool started = false;
        bool connected = false;
        bool quit = false;
        bool lastOk = false;
        quint64 nextCmdId = 0;
        quint64 completedId = 0;
    };

    template<typename Pred>
    bool waitUntil(Pred &&pred, int timeoutMs)
    {
        {
            std::lock_guard<std::mutex> lock(m_shared->mutex);
            if (pred())
                return true;
        }
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        connect(this, &HeadlessClientDriver::stateUpdated, &loop, [&] {
            std::lock_guard<std::mutex> lock(m_shared->mutex);
            if (pred())
                loop.quit();
        });
        timeout.start(timeoutMs);
        loop.exec();
        std::lock_guard<std::mutex> lock(m_shared->mutex);
        return pred();
    }

    static void notify(const QPointer<HeadlessClientDriver> &self)
    {
        if (self) {
            QMetaObject::invokeMethod(self, [self] {
                if (self)
                    Q_EMIT self->stateUpdated();
            }, Qt::QueuedConnection);
        }
    }

    static void run(QByteArray socketName,
                    std::shared_ptr<Shared> shared,
                    QPointer<HeadlessClientDriver> self)
    {
        client_connection conn {};
        std::vector<std::unique_ptr<xdg_toplevel_client>> windows;
        const bool ok = client_connect(&conn, socketName.constData()) != 0;
        if (!ok) {
            std::fprintf(stderr,
                         "HeadlessClientDriver: client_connect('%s') failed (display=%p, errno=%d: %s)\n",
                         socketName.constData(),
                         static_cast<void *>(conn.display),
                         errno,
                         std::strerror(errno));
            if (conn.display)
                client_disconnect(&conn);
        }
        {
            std::lock_guard<std::mutex> lock(shared->mutex);
            shared->connected = ok;
            shared->started = true;
        }
        shared->cv.notify_all();
        notify(self);
        if (!ok) {
            shared->exited = true;
            notify(self);
            return;
        }

        while (true) {
            Command cmd {};
            {
                std::unique_lock<std::mutex> lock(shared->mutex);
                shared->cv.wait(lock, [&shared] { return shared->quit || !shared->queue.empty(); });
                if (shared->quit && shared->queue.empty())
                    break;
                cmd = shared->queue.front();
                shared->queue.pop_front();
            }

            bool cmdOk = false;
            if (cmd.width > 0 && cmd.height > 0) {
                auto win = std::make_unique<xdg_toplevel_client>();
                cmdOk = xdg_toplevel_client_create_with_solid_buffer(
                            &conn, win.get(), cmd.width, cmd.height, 0xff4488ccu)
                    != 0;
                if (cmdOk) {
                    wl_display_roundtrip(conn.display);
                    windows.push_back(std::move(win));
                }
            } else {
                cmdOk = wl_display_roundtrip(conn.display) >= 0;
            }

            {
                std::lock_guard<std::mutex> lock(shared->mutex);
                shared->lastOk = cmdOk;
                shared->completedId = cmd.id;
            }
            shared->cv.notify_all();
            notify(self);
        }

        for (auto &win : windows) {
            xdg_toplevel_client_destroy(win.get());
        }
        wl_display_flush(conn.display);
        client_disconnect(&conn);
        shared->exited = true;
        notify(self);
    }

    QByteArray m_socketName;
    std::shared_ptr<Shared> m_shared;
    std::thread m_thread;
};

} // namespace

class PlacementTrackerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        auto *server = WaylandServer::instance();
        QVERIFY(server);

        auto ensureOutputInLayout = [server](WOutput *output) {
            if (!output)
                return;
            if (!output->renderer()) {
                auto *window = server->window();
                if (window->renderer() && window->allocator()) {
                    wlr_output_init_render(output->handle(),
                                           window->allocator(),
                                           window->renderer());
                }
            }
            Output *outputObj = server->getOutput(output);
            if (!output->isEnabled() || !outputObj || !outputObj->isSource())
                return;
            auto *layout = server->rootSurfaceContainer()->outputLayout();
            if (output->renderer() && layout && !layout->outputs().contains(output))
                layout->autoAdd(output);
        };

        connect(server->window(),
                &WOutputRenderWindow::outputViewportInitialized,
                this,
                [ensureOutputInLayout](WOutputViewport *viewport) {
                    ensureOutputInLayout(viewport->output());
                });
        connect(server->backend(),
                &WBackend::outputAdded,
                this,
                [this, ensureOutputInLayout](WOutput *output) {
                    connect(output,
                            &WOutput::enabledChanged,
                            this,
                            [ensureOutputInLayout, output] { ensureOutputInLayout(output); });
                    ensureOutputInLayout(output);
                });

        installHeadlessIdentityHook(server->backend());

        QTRY_VERIFY_WITH_TIMEOUT(server->outputHardware()
                                     && server->outputHardware()->initialOutputScanFinished(),
                                 20s);
        QTRY_VERIFY_WITH_TIMEOUT(server->rootSurfaceContainer()->outputs().size() == 1
                                     && server->rootSurfaceContainer()->primaryOutput()
                                     && !server->rootSurfaceContainer()->primaryOutput()->geometry().isEmpty(),
                                 20s);
    }

    void init()
    {
        auto *server = WaylandServer::instance();
        QVERIFY(server);
        auto *root = server->rootSurfaceContainer();
        QVERIFY(root);
        QCOMPARE(root->outputs().size(), 1);
        QVERIFY(root->primaryOutput() != nullptr);
    }

    void cleanup()
    {
        auto *server = WaylandServer::instance();
        if (!server)
            return;
        auto *root = server->rootSurfaceContainer();
        auto *ws = server->workspace();

        if (root)
            root->cancelMoveResize(root->moveResizeSurface());

        if (ws) {
            for (int wsId : std::as_const(m_createdWorkspaces)) {
                if (ws->count() <= 1)
                    break;
                if (ws->current() && ws->current()->id() == wsId)
                    ws->switchTo(0, false);
                for (int i = 0; i < ws->count(); ++i) {
                    if (auto *model = ws->modelAt(i); model && model->id() == wsId) {
                        ws->removeModel(i);
                        break;
                    }
                }
            }
        }
        m_createdWorkspaces.clear();

        for (const auto &wout : std::as_const(m_createdWOutputs)) {
            if (wout && wout->handle())
                wlr_output_destroy(wout->handle());
        }
        m_createdWOutputs.clear();

        if (root) {
            QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
        }
    }

    void unplugAndReplugRestoresNormalMaximizedTiledAndHiddenWorkspace()
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        auto *om = server->outputHardware();
        auto *ws = server->workspace();
        QVERIFY(root && om && ws);

        Output *primary = root->primaryOutput();
        QVERIFY(primary);

        Output *secondary = addSecondaryOutput("TestMonitor", "SN-EXT-1", 1280, 720);
        QVERIFY(secondary);
        QCOMPARE(secondary->getOutputId(), QStringLiteral("TestMonitorSN-EXT-1"));

        const QRectF secGeo = secondary->geometry();
        const QString expectedLayoutId = om->outputLayoutId();
        QVERIFY(!expectedLayoutId.isEmpty());

        const auto session = server->sessionManager()->globalSession();
        QVERIFY(session && session->socket() && session->socket()->isValid());
        HeadlessClientDriver client(session->socket()->fullServerName().toUtf8());
        QVERIFY(client.start());

        SurfaceWrapper *wNormal = createMappedWindow(client, 300, 200);
        SurfaceWrapper *wMax = createMappedWindow(client, 320, 220);
        SurfaceWrapper *wTiled = createMappedWindow(client, 340, 240);
        SurfaceWrapper *wHiddenWs = createMappedWindow(client, 280, 180);
        QVERIFY(wNormal && wMax && wTiled && wHiddenWs);

        // Place wNormal explicitly on secondary
        const QPointF normalPos(secGeo.x() + 120, secGeo.y() + 80);
        wNormal->setPositionAutomatic(false);
        wNormal->setOwnsOutput(secondary);
        wNormal->setPosition(normalPos);
        QTRY_COMPARE_WITH_TIMEOUT(wNormal->geometry().topLeft(), normalPos, 5s);
        QCOMPARE(wNormal->ownsOutput(), secondary);

        // Place wMax on secondary and maximize it
        const QPointF maxRestorePos(secGeo.x() + 40, secGeo.y() + 40);
        wMax->setPositionAutomatic(false);
        wMax->setOwnsOutput(secondary);
        wMax->setPosition(maxRestorePos);
        QTRY_COMPARE_WITH_TIMEOUT(wMax->geometry().topLeft(), maxRestorePos, 5s);
        wMax->maximize();
        QTRY_VERIFY_WITH_TIMEOUT(wMax->isMaximized()
                                     && wMax->maximizedGeometry() == secondary->validGeometry()
                                     && wMax->position() == secondary->validGeometry().topLeft(),
                                 5s);
        const QRectF maxSavedNormalGeo = wMax->normalGeometry();

        // Place wTiled on secondary and left-tile it
        const QPointF tileRestorePos(secGeo.x() + 60, secGeo.y() + 60);
        wTiled->setPositionAutomatic(false);
        wTiled->setOwnsOutput(secondary);
        wTiled->setPosition(tileRestorePos);
        QTRY_COMPARE_WITH_TIMEOUT(wTiled->geometry().topLeft(), tileRestorePos, 5s);
        wTiled->applyTileMode(SurfaceWrapper::TileMode::Left, secondary);
        const QRectF expectedTileGeo = secondary->tileGeometry(SurfaceWrapper::TileMode::Left, wTiled);
        QTRY_VERIFY_WITH_TIMEOUT(wTiled->isTiling()
                                     && wTiled->tileMode() == SurfaceWrapper::TileMode::Left
                                     && wTiled->tilingGeometry() == expectedTileGeo
                                     && wTiled->position() == expectedTileGeo.topLeft(),
                                 5s);

        // Place wHiddenWs on secondary, then move it to a non-current workspace
        const QPointF hiddenPos(secGeo.x() + 200, secGeo.y() + 150);
        wHiddenWs->setPositionAutomatic(false);
        wHiddenWs->setOwnsOutput(secondary);
        wHiddenWs->setPosition(hiddenPos);
        QTRY_COMPARE_WITH_TIMEOUT(wHiddenWs->geometry().topLeft(), hiddenPos, 5s);

        const int ws0 = ws->current()->id();
        const int ws2 = ws->createModel(QStringLiteral("SecondWS"));
        m_createdWorkspaces.append(ws2);
        ws->moveSurfaceTo(wHiddenWs, ws2);
        QCOMPARE(wHiddenWs->workspaceId(), ws2);
        QVERIFY(ws->current()->id() == ws0);

        const QRectF normalGeoBefore = wNormal->geometry();
        const QRectF hiddenGeoBefore = wHiddenWs->geometry();
        QVERIFY(client.roundtrip());

        // Unplug secondary
        QPointer<Output> removedGuard(secondary);
        destroyOutput(secondary);
        QTRY_VERIFY_WITH_TIMEOUT(!removedGuard && root->outputs().size() == 1, 10s);
        QTRY_COMPARE_WITH_TIMEOUT(wNormal->ownsOutput(), primary, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wMax->ownsOutput(), primary, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wTiled->ownsOutput(), primary, 5s);
        QCOMPARE(wTiled->tileMode(), SurfaceWrapper::TileMode::Left);

        // Replug secondary with the same output ID and resolution
        Output *replugged = addSecondaryOutput("TestMonitor", "SN-EXT-1", 1280, 720);
        QVERIFY(replugged);
        QCOMPARE(replugged->getOutputId(), QStringLiteral("TestMonitorSN-EXT-1"));
        QCOMPARE(replugged->geometry(), secGeo);
        QCOMPARE(om->outputLayoutId(), expectedLayoutId);

        QTRY_COMPARE_WITH_TIMEOUT(wNormal->ownsOutput(), replugged, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wNormal->geometry(), normalGeoBefore, 5s);
        QCOMPARE(wNormal->surfaceState(), SurfaceWrapper::State::Normal);

        QTRY_COMPARE_WITH_TIMEOUT(wMax->ownsOutput(), replugged, 5s);
        QVERIFY(wMax->isMaximized());
        QTRY_COMPARE_WITH_TIMEOUT(wMax->maximizedGeometry(), replugged->validGeometry(), 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wMax->position(), replugged->validGeometry().topLeft(), 5s);
        QCOMPARE(wMax->normalGeometry(), maxSavedNormalGeo);

        QTRY_COMPARE_WITH_TIMEOUT(wTiled->ownsOutput(), replugged, 5s);
        QVERIFY(wTiled->isTiling());
        QCOMPARE(wTiled->tileMode(), SurfaceWrapper::TileMode::Left);
        QTRY_COMPARE_WITH_TIMEOUT(wTiled->tilingGeometry(), expectedTileGeo, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wTiled->position(), expectedTileGeo.topLeft(), 5s);

        QTRY_COMPARE_WITH_TIMEOUT(wHiddenWs->ownsOutput(), replugged, 5s);
        QCOMPARE(wHiddenWs->geometry(), hiddenGeoBefore);

        client.stop();
        destroyOutput(replugged);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
    }

    void userInteractionDuringUnplugPreventsRestore()
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        QVERIFY(root);

        Output *primary = root->primaryOutput();
        Output *secondary = addSecondaryOutput("TestMonitor", "SN-EXT-2", 1280, 720);
        QVERIFY(primary && secondary);

        const QRectF secGeo = secondary->geometry();
        const auto session = server->sessionManager()->globalSession();
        HeadlessClientDriver client(session->socket()->fullServerName().toUtf8());
        QVERIFY(client.start());

        SurfaceWrapper *wUntouched = createMappedWindow(client, 260, 180);
        SurfaceWrapper *wMoved = createMappedWindow(client, 260, 180);
        QVERIFY(wUntouched && wMoved);

        const QPointF p1(secGeo.x() + 50, secGeo.y() + 50);
        const QPointF p2(secGeo.x() + 140, secGeo.y() + 90);
        wUntouched->setPositionAutomatic(false);
        wUntouched->setOwnsOutput(secondary);
        wUntouched->setPosition(p1);
        wMoved->setPositionAutomatic(false);
        wMoved->setOwnsOutput(secondary);
        wMoved->setPosition(p2);
        QTRY_COMPARE_WITH_TIMEOUT(wUntouched->geometry().topLeft(), p1, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wMoved->geometry().topLeft(), p2, 5s);

        // Unplug secondary
        destroyOutput(secondary);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
        QTRY_COMPARE_WITH_TIMEOUT(wUntouched->ownsOutput(), primary, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wMoved->ownsOutput(), primary, 5s);

        // User interactively moves wMoved while secondary is unplugged
        auto *seat = root->getSeatContainerOrDefault();
        QVERIFY(seat);
        const quint64 beforeCount = wMoved->interactiveMoveResizeCount();
        seat->beginMoveResize(wMoved, Qt::Edges(), false);
        seat->doMoveResize(QPointF(40, 30));
        seat->endMoveResize();
        QCOMPARE(wMoved->interactiveMoveResizeCount(), beforeCount + 1);
        const QPointF movedPosOnPrimary = wMoved->geometry().topLeft();

        // Replug secondary with the same ID & geometry
        Output *replugged = addSecondaryOutput("TestMonitor", "SN-EXT-2", 1280, 720);
        QVERIFY(replugged);

        QTRY_COMPARE_WITH_TIMEOUT(wUntouched->ownsOutput(), replugged, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wUntouched->geometry().topLeft(), p1, 5s);
        QCOMPARE(wMoved->ownsOutput(), primary);
        QCOMPARE(wMoved->geometry().topLeft(), movedPosOnPrimary);

        client.stop();
        destroyOutput(replugged);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
    }

    void differentGeometryDoesNotRestore()
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        QVERIFY(root);

        Output *primary = root->primaryOutput();
        Output *secondary = addSecondaryOutput("TestMonitor", "SN-EXT-3", 1280, 720);
        QVERIFY(primary && secondary);

        const QRectF secGeo = secondary->geometry();
        const auto session = server->sessionManager()->globalSession();
        HeadlessClientDriver client(session->socket()->fullServerName().toUtf8());
        QVERIFY(client.start());

        SurfaceWrapper *wStay = createMappedWindow(client, 260, 180);
        QVERIFY(wStay);
        const QPointF p(secGeo.x() + 60, secGeo.y() + 60);
        wStay->setPositionAutomatic(false);
        wStay->setOwnsOutput(secondary);
        wStay->setPosition(p);
        QTRY_COMPARE_WITH_TIMEOUT(wStay->geometry().topLeft(), p, 5s);

        destroyOutput(secondary);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
        QTRY_COMPARE_WITH_TIMEOUT(wStay->ownsOutput(), primary, 5s);

        // Replug with a different resolution -> layout fingerprint differs -> stay on primary
        Output *replugged = addSecondaryOutput("TestMonitor", "SN-EXT-3", 1600, 900);
        QVERIFY(replugged);
        QCOMPARE(replugged->geometry().size(), QSizeF(1600, 900));
        QTest::qWait(100);
        QCOMPARE(wStay->ownsOutput(), primary);

        client.stop();
        destroyOutput(replugged);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
    }

    void cancelledMoveDoesNotBlockRestore()
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        QVERIFY(root);

        Output *primary = root->primaryOutput();
        Output *secondary = addSecondaryOutput("TestMonitor", "SN-EXT-4", 1280, 720);
        QVERIFY(primary && secondary);

        const QRectF secGeo = secondary->geometry();
        const auto session = server->sessionManager()->globalSession();
        HeadlessClientDriver client(session->socket()->fullServerName().toUtf8());
        QVERIFY(client.start());

        SurfaceWrapper *w = createMappedWindow(client, 260, 180);
        QVERIFY(w);
        const QPointF p(secGeo.x() + 80, secGeo.y() + 80);
        w->setPositionAutomatic(false);
        w->setOwnsOutput(secondary);
        w->setPosition(p);
        QTRY_COMPARE_WITH_TIMEOUT(w->geometry().topLeft(), p, 5s);

        // Unplug secondary -> evacuated to primary
        destroyOutput(secondary);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
        QTRY_COMPARE_WITH_TIMEOUT(w->ownsOutput(), primary, 5s);

        // Start a move and cancel it via RootSurfaceContainer::cancelMoveResize(SurfaceWrapper*)
        const quint64 beforeCount = w->interactiveMoveResizeCount();
        root->beginMoveResize(w, Qt::Edges());
        root->doMoveResize(QPointF(50, 40));
        root->cancelMoveResize(w);
        QCOMPARE(w->interactiveMoveResizeCount(), beforeCount);

        // Replug secondary -> untouched window must still restore back
        Output *replugged = addSecondaryOutput("TestMonitor", "SN-EXT-4", 1280, 720);
        QVERIFY(replugged);
        QTRY_COMPARE_WITH_TIMEOUT(w->ownsOutput(), replugged, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(w->geometry().topLeft(), p, 5s);

        client.stop();
        destroyOutput(replugged);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
    }

    void tilingPreservesTileModeAcrossFullscreenAndMinimize()
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        QVERIFY(root);

        Output *primary = root->primaryOutput();
        QVERIFY(primary);

        const auto session = server->sessionManager()->globalSession();
        HeadlessClientDriver client(session->socket()->fullServerName().toUtf8());
        QVERIFY(client.start());

        SurfaceWrapper *w = createMappedWindow(client, 300, 220);
        QVERIFY(w);
        w->applyTileMode(SurfaceWrapper::TileMode::Left, primary);
        QTRY_VERIFY_WITH_TIMEOUT(w->isTiling() && w->tileMode() == SurfaceWrapper::TileMode::Left, 5s);

        w->minimize(false);
        QVERIFY(w->isMinimized());
        QCOMPARE(w->tileMode(), SurfaceWrapper::TileMode::Left);
        w->restoreFromMinimized(false);
        QVERIFY(!w->isMinimized());
        QCOMPARE(w->tileMode(), SurfaceWrapper::TileMode::Left);

        w->enterFullscreen();
        QTRY_COMPARE_WITH_TIMEOUT(w->surfaceState(), SurfaceWrapper::State::Fullscreen, 5s);
        QCOMPARE(w->tileMode(), SurfaceWrapper::TileMode::None);
        w->leaveFullscreen();
        QTRY_COMPARE_WITH_TIMEOUT(w->surfaceState(), SurfaceWrapper::State::Tiling, 5s);
        QCOMPARE(w->tileMode(), SurfaceWrapper::TileMode::Left);

        client.stop();
    }

    void prelaunchConvertedSurfaceRestoresOnReplug()
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        QVERIFY(root);

        const bool prevPrelaunch = server->globalConfig()->enablePrelaunchSplash();
        server->globalConfig()->setEnablePrelaunchSplash(true);

        const auto session = server->sessionManager()->globalSession();
        QVERIFY(session && session->prelaunch() && session->prelaunch()->protocol());

        auto *xdgShell = session->protocols()->xdgShell();
        QVERIFY(xdgShell);
        const int slotIdx = server->shellHandler()->metaObject()->indexOfSlot(
            "onXdgToplevelSurfaceAdded(Waylib::Server::WXdgToplevelSurface*)");
        QVERIFY(slotIdx >= 0);
        const QMetaMethod toplevelAddedSlot = server->shellHandler()->metaObject()->method(slotIdx);
        QVERIFY(toplevelAddedSlot.isValid());

        auto reconnectShellHandler = [&]() -> QMetaObject::Connection {
            auto *handler = server->shellHandler();
            return QObject::connect(
                xdgShell,
                &WXdgShell::toplevelSurfaceAdded,
                handler,
                [handler, toplevelAddedSlot](WXdgToplevelSurface *surface) {
                    const bool invoked = toplevelAddedSlot.invoke(
                        handler,
                        Qt::DirectConnection,
                        Q_ARG(Waylib::Server::WXdgToplevelSurface *, surface));
                    Q_ASSERT(invoked);
                });
        };

        bool shellHandlerDisconnected = false;
        const auto restoreTestState = qScopeGuard([&]() {
            if (shellHandlerDisconnected && xdgShell && server->shellHandler()) {
                reconnectShellHandler();
                shellHandlerDisconnected = false;
            }
            server->globalConfig()->setEnablePrelaunchSplash(prevPrelaunch);
        });

        Output *primary = root->primaryOutput();
        Output *secondary = addSecondaryOutput("TestMonitor", "SN-EXT-5", 1280, 720);
        QVERIFY(primary && secondary);
        const QRectF secGeo = secondary->geometry();

        SurfaceWrapper *splash = nullptr;
        QObject::connect(session->prelaunch(),
                         &SessionPrelaunch::splashCreated,
                         server,
                         [&splash](SurfaceWrapper *wrapper) { splash = wrapper; },
                         Qt::SingleShotConnection);

        Q_EMIT session->prelaunch()->protocol()->splashRequested(QStringLiteral("prelaunch-test-app"),
                                                                 QStringLiteral("inst-1"),
                                                                 nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(
            splash && splash->type() == SurfaceWrapper::Type::SplashScreen
                && splash->hasInitializeContainer(),
            5s);

        HeadlessClientDriver client(session->socket()->fullServerName().toUtf8());
        QVERIFY(client.start());

        // Disconnect ShellHandler so this test converts the prelaunch SplashScreen
        // wrapper directly via SessionPrelaunch::takeSplash() without an app-id-resolver client.
        // ShellHandler::registerSession() connects via PMF, so pass nullptr for the slot.
        QVERIFY(QObject::disconnect(xdgShell,
                                    &WXdgShell::toplevelSurfaceAdded,
                                    server->shellHandler(),
                                    nullptr));
        shellHandlerDisconnected = true;
        QObject::connect(
            xdgShell,
            &WXdgShell::toplevelSurfaceAdded,
            server,
            [session](WXdgToplevelSurface *toplevel) {
                SurfaceWrapper *converted = session->prelaunch()->takeSplash(
                    QStringLiteral("prelaunch-test-app"),
                    toplevel,
                    SurfaceWrapper::Type::XdgToplevel);
                Q_ASSERT(converted);
            },
            Qt::SingleShotConnection);

        QVERIFY(client.createWindow(280, 200));
        QTRY_VERIFY_WITH_TIMEOUT(
            splash->type() == SurfaceWrapper::Type::XdgToplevel
                && splash->hasInitializeContainer()
                && !splash->geometry().isEmpty(),
            5s);

        const auto reconnected = reconnectShellHandler();
        QVERIFY(bool(reconnected));
        shellHandlerDisconnected = false;

        const QPointF p(secGeo.x() + 90, secGeo.y() + 90);
        splash->setPositionAutomatic(false);
        splash->setOwnsOutput(secondary);
        splash->setPosition(p);
        QTRY_COMPARE_WITH_TIMEOUT(splash->geometry().topLeft(), p, 5s);

        // Unplug secondary -> prelaunched window must evacuate to primary
        destroyOutput(secondary);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
        QTRY_COMPARE_WITH_TIMEOUT(splash->ownsOutput(), primary, 5s);

        // Replug secondary -> prelaunched converted window must restore back
        Output *replugged = addSecondaryOutput("TestMonitor", "SN-EXT-5", 1280, 720);
        QVERIFY(replugged);
        QTRY_COMPARE_WITH_TIMEOUT(splash->ownsOutput(), replugged, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(splash->geometry().topLeft(), p, 5s);

        // Prove the restored ShellHandler connection handles subsequent normal windows.
        const int surfacesBefore = server->workspace()->surfaces().size();
        QVERIFY(client.createWindow(160, 120));
        QTRY_COMPARE_WITH_TIMEOUT(server->workspace()->surfaces().size(), surfacesBefore + 1, 5s);

        client.stop();
        destroyOutput(replugged);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
    }

    void autoPlacedNormalWindowRestoresExactPosition()
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        QVERIFY(root);

        Output *primary = root->primaryOutput();
        Output *secondary = addSecondaryOutput("TestMonitor", "SN-EXT-6", 1280, 720);
        QVERIFY(primary && secondary);
        const QRectF secGeo = secondary->geometry();

        const auto session = server->sessionManager()->globalSession();
        QVERIFY(session && session->socket() && session->socket()->isValid());
        HeadlessClientDriver client(session->socket()->fullServerName().toUtf8());
        QVERIFY(client.start());

        SurfaceWrapper *w = createMappedWindow(client, 260, 180);
        QVERIFY(w);
        QVERIFY(w->positionAutomatic());

        w->setOwnsOutput(secondary);
        QTRY_VERIFY_WITH_TIMEOUT(w->ownsOutput() == secondary
                                     && secGeo.contains(w->geometry().center()),
                                 5s);
        QVERIFY(client.roundtrip());
        QVERIFY(w->positionAutomatic());
        const QPointF savedPos = w->geometry().topLeft();

        // Unplug secondary -> auto-placed window evacuates to primary
        destroyOutput(secondary);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
        QTRY_COMPARE_WITH_TIMEOUT(w->ownsOutput(), primary, 5s);

        QList<QPointF> positionsOnReplug;
        const auto spyConn = QObject::connect(w, &SurfaceWrapper::geometryChanged, this, [w, secGeo, &positionsOnReplug] {
            const QPointF topLeft = w->geometry().topLeft();
            if (secGeo.contains(w->geometry().center()))
                positionsOnReplug.append(topLeft);
        });

        // Replug secondary -> auto-placed window restores without redundant InitialPlacement jump
        Output *replugged = addSecondaryOutput("TestMonitor", "SN-EXT-6", 1280, 720);
        QVERIFY(replugged);
        QTRY_COMPARE_WITH_TIMEOUT(w->ownsOutput(), replugged, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(w->geometry().topLeft(), savedPos, 5s);
        QObject::disconnect(spyConn);

        QVERIFY(w->positionAutomatic());
        for (const QPointF &pos : std::as_const(positionsOnReplug))
            QCOMPARE(pos, savedPos);
    }

    void reparentAndActiveMoveResizePlacementBehavior()
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        auto *ws = server->workspace();
        QVERIFY(root && ws);

        Output *primary = root->primaryOutput();
        Output *secondary = addSecondaryOutput("TestMonitor", "SN-EXT-7", 1280, 720);
        QVERIFY(primary && secondary);
        const QRectF secGeo = secondary->geometry();

        const auto session = server->sessionManager()->globalSession();
        QVERIFY(session && session->socket() && session->socket()->isValid());
        HeadlessClientDriver client(session->socket()->fullServerName().toUtf8());
        QVERIFY(client.start());

        SurfaceWrapper *wReparent = createMappedWindow(client, 260, 180);
        SurfaceWrapper *wDragging = createMappedWindow(client, 260, 180);
        QVERIFY(wReparent && wDragging);

        const QPointF p1(secGeo.x() + 50, secGeo.y() + 50);
        const QPointF p2(secGeo.x() + 140, secGeo.y() + 140);
        wReparent->setPositionAutomatic(false);
        wReparent->setOwnsOutput(secondary);
        wReparent->setPosition(p1);
        wDragging->setPositionAutomatic(false);
        wDragging->setOwnsOutput(secondary);
        wDragging->setPosition(p2);
        QTRY_COMPARE_WITH_TIMEOUT(wReparent->geometry().topLeft(), p1, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wDragging->geometry().topLeft(), p2, 5s);

        // Unplug secondary -> both evacuate to primary
        destroyOutput(secondary);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputs().size() == 1, 10s);
        QTRY_COMPARE_WITH_TIMEOUT(wReparent->ownsOutput(), primary, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wDragging->ownsOutput(), primary, 5s);

        // Simulate transient container removal + re-add (like parent reparenting in ShellHandler):
        // placement history for the previous layout must survive.
        ws->removeSurface(wReparent);
        ws->addSurface(wReparent);
        wReparent->setOwnsOutput(primary);

        // Begin an active move on wDragging before replugging.
        root->beginMoveResize(wDragging, Qt::Edges());
        QVERIFY(root->isSurfaceInMoveResize(wDragging));

        Output *replugged = addSecondaryOutput("TestMonitor", "SN-EXT-7", 1280, 720);
        QVERIFY(replugged);

        // Reparented window still restores back; actively dragged window stays put.
        QTRY_COMPARE_WITH_TIMEOUT(wReparent->ownsOutput(), replugged, 5s);
        QTRY_COMPARE_WITH_TIMEOUT(wReparent->geometry().topLeft(), p1, 5s);
        QCOMPARE(wDragging->ownsOutput(), primary);

        root->cancelMoveResize(wDragging);
    }

    void copyModeClampsWindowInsideSourceOutput()
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        auto *outputManager = server->outputHardware();
        QVERIFY(server && root && outputManager);

        Output *primary = root->primaryOutput();
        Output *secondary = addSecondaryOutput("TestMonitor", "SN-COPY-1", 1280, 720);
        QVERIFY(primary && secondary && primary->output() && secondary->output());
        const QRectF primaryGeo = primary->geometry();
        const QRectF secGeo = secondary->geometry();
        QVERIFY(!primaryGeo.isEmpty() && !secGeo.isEmpty());
        QVERIFY(!primaryGeo.intersects(secGeo));
        QVERIFY(root->outputLayout()->outputs().contains(primary->output()));
        QVERIFY(root->outputLayout()->outputs().contains(secondary->output()));

        const auto session = server->sessionManager()->globalSession();
        QVERIFY(session && session->socket() && session->socket()->isValid());
        HeadlessClientDriver client(session->socket()->fullServerName().toUtf8());
        QVERIFY(client.start());

        SurfaceWrapper *w = createMappedWindow(client, 260, 180);
        QVERIFY(w);
        w->setPositionAutomatic(false);
        w->setOwnsOutput(primary);
        w->setPosition(primaryGeo.topLeft() + QPointF(80, 80));
        QTRY_COMPARE_WITH_TIMEOUT(w->geometry().topLeft(),
                                  primaryGeo.topLeft() + QPointF(80, 80),
                                  5s);

        outputManager->applyMode(OutputManager::Mode::Copy);
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Copy, 5s);

        Output *mirror = nullptr;
        for (Output *out : std::as_const(root->outputs())) {
            if (out && !out->isSource()) {
                mirror = out;
                break;
            }
        }
        QVERIFY(mirror && mirror->output());
        QVERIFY(root->outputLayout()->outputs().contains(primary->output()));
        QVERIFY(!root->outputLayout()->outputs().contains(mirror->output()));

        // Moving the window into the mirror's former extension coordinates must clamp
        // back onto the active source output rather than staying off-screen.
        const QPointF offscreenPos = secGeo.topLeft() + QPointF(100, 100);
        QVERIFY(!primaryGeo.contains(offscreenPos));
        w->setPosition(offscreenPos);
        QVERIFY(!primaryGeo.intersects(w->geometry()));
        root->ensureSurfaceNormalPositionValid(w);
        QVERIFY(primaryGeo.intersects(w->geometry()));
        QVERIFY(w->geometry().left() < primaryGeo.right());

        outputManager->applyMode(OutputManager::Mode::Extension);
        QTRY_COMPARE_WITH_TIMEOUT(outputManager->mode(), OutputManager::Mode::Extension, 5s);
        QTRY_VERIFY_WITH_TIMEOUT(root->outputLayout()->outputs().size() == 2, 5s);
    }

private:
    Output *addSecondaryOutput(const QByteArray &model,
                               const QByteArray &serial,
                               int width,
                               int height)
    {
        auto *server = WaylandServer::instance();
        auto *root = server->rootSurfaceContainer();
        const int before = root->outputs().size();

        g_nextIdentity.model = model;
        g_nextIdentity.serial = serial;

        WOutput *wout = add_headless_output(server->backend(), false, width, height);
        g_nextIdentity.model.clear();
        g_nextIdentity.serial.clear();
        if (!wout)
            return nullptr;
        m_createdWOutputs.append(wout);

        QEventLoop waitLoop;
        QTimer pollTimer;
        QTimer timeoutTimer;
        timeoutTimer.setSingleShot(true);
        const auto ready = [root, server, wout, before] {
            auto *o = server->getOutput(wout);
            return root->outputs().size() > before && o && !o->geometry().isEmpty();
        };
        QObject::connect(&pollTimer, &QTimer::timeout, &waitLoop, [&waitLoop, &ready] {
            if (ready())
                waitLoop.quit();
        });
        QObject::connect(&timeoutTimer, &QTimer::timeout, &waitLoop, &QEventLoop::quit);
        if (!ready()) {
            pollTimer.start(20);
            timeoutTimer.start(10000);
            waitLoop.exec();
        }
        return ready() ? server->getOutput(wout) : nullptr;
    }

    static void destroyOutput(Output *output)
    {
        if (output && output->output())
            wlr_output_destroy(output->output()->handle());
    }

    QList<QPointer<WOutput>> m_createdWOutputs;
    QList<int> m_createdWorkspaces;

    static SurfaceWrapper *createMappedWindow(HeadlessClientDriver &client, int width, int height)
    {
        auto *server = WaylandServer::instance();
        SurfaceWrapper *created = nullptr;
        QObject::connect(server->shellHandler(),
                         &ShellHandler::surfaceWrapperAdded,
                         server,
                         [&created](SurfaceWrapper *wrapper) {
                             if (wrapper->type() == SurfaceWrapper::Type::XdgToplevel)
                                 created = wrapper;
                         },
                         Qt::SingleShotConnection);

        if (!client.createWindow(width, height))
            return nullptr;

        QEventLoop waitLoop;
        QTimer pollTimer;
        QTimer timeoutTimer;
        timeoutTimer.setSingleShot(true);
        const auto isMapped = [&created] {
            return created && created->hasInitializeContainer()
                && !created->geometry().isEmpty();
        };
        QObject::connect(&pollTimer, &QTimer::timeout, &waitLoop, [&waitLoop, &isMapped] {
            if (isMapped())
                waitLoop.quit();
        });
        QObject::connect(&timeoutTimer, &QTimer::timeout, &waitLoop, &QEventLoop::quit);
        if (!isMapped()) {
            pollTimer.start(20);
            timeoutTimer.start(10000);
            waitLoop.exec();
        }
        return isMapped() ? created : nullptr;
    }
};

int main(int argc, char *argv[])
{
    qputenv("QML_DISABLE_DISK_CACHE", "1");
    qputenv("TREELAND_DISABLE_WALLPAPER", "1");

    TestDConfigService dconfigService;
    const auto stopDConfig = qScopeGuard([&dconfigService] { dconfigService.stop(); });
    if (!dconfigService.start())
        return 1;
    auto application = Treeland::preInit(argc, argv);
    Treeland::postInit();
    if (!dconfigService.waitForService())
        return 1;
    TestAccountsService accountsService;
    if (!accountsService.registerObjects())
        return 1;

    DConfigManager dConfigManager(application.get());
    Treeland::Treeland treeland;

    if (!WaylandServer::instance()) {
        QEventLoop loop;
        QTimer poller;
        QObject::connect(&poller, &QTimer::timeout, &loop, [&loop] {
            if (WaylandServer::instance())
                loop.quit();
        });
        poller.start(50);
        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        loop.exec();
    }
    if (!WaylandServer::instance())
        return 1;

    PlacementTrackerTest test;
    const int result = QTest::qExec(&test, argc, argv);
    dconfigService.stop();
    std::fflush(nullptr);
    std::_Exit(result);
}

#include "main.moc"
