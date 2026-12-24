// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "dconfig/dconfigmanager.h"
#include "session/sessionmanager.h"
#include "core/treeland.h"
#include "core/rootsurfacecontainer.h"
#include "output/output.h"
#include "output/outputmanager.h"
#include "server-bridge-api.h"
#include "test-dconfig-service.h"
#include "test-environment.h"
#include "core/waylandserver.h"
#include "session/session.h"

#include <QEventLoop>
#include <QMetaObject>
#include <QSemaphore>
#include <QtTest>
#include <wbackend.h>
#include <woutput.h>
#include <woutputlayout.h>
#include <woutputrenderwindow.h>
#include <woutputviewport.h>
#include <wsocket.h>

#include <wlr_all.h>

#include <cstdio>
#include <cstdlib>
#include <pthread.h>

void protocol_test_setup(WaylandServer *server);
extern "C" int protocol_test_run(const char *socketName);
extern "C" const char *test_failure_message(void);
extern "C" bool protocol_test_ready(WaylandServer *server) __attribute__((weak));
extern "C" bool protocol_test_preflight() __attribute__((weak));
extern "C" bool protocol_test_skip() __attribute__((weak));

namespace {
class ProtocolTestRunner : public QObject
{
public:
    int invoke(server_thread_callback callback, void *data)
    {
        QSemaphore done;
        if (!QMetaObject::invokeMethod(this, [callback, data, &done] {
                callback(data);
                done.release();
            }, Qt::QueuedConnection))
            return 0;
        done.acquire();
        return 1;
    }
};

ProtocolTestRunner *g_runner = nullptr;
bool g_clientSkipped = false;

class ProtocolTest;
struct ClientThreadContext {
    const char *socketName = nullptr;
    ProtocolTest *test = nullptr;
    int result = 1;
};

class ProtocolTest final : public QObject
{
    Q_OBJECT

public:
    ProtocolTest(WaylandServer *server, const QByteArray &socketName)
        : m_server(server)
        , m_socketName(socketName)
        , m_context { .socketName = m_socketName.constData(), .test = this }
    {
    }

public Q_SLOTS:
    void notifyClientFinished() { Q_EMIT clientFinished(); }

private Q_SLOTS:
    void initTestCase()
    {
        auto ensureOutputInLayout = [this](WOutput *output) {
            if (!output)
                return;

            if (!output->renderer()) {
                auto *window = m_server->window();
                if (window->renderer() && window->allocator()) {
                    wlr_output_init_render(output->handle(),
                                           window->allocator(),
                                           window->renderer());
                }
            }

            if (!output->isEnabled() || !m_server->getOutput(output))
                return;

            auto *layout = m_server->rootSurfaceContainer()->outputLayout();
            if (output->renderer() && layout
                && !layout->outputs().contains(output)) {
                layout->autoAdd(output);
            }
        };
        connect(m_server->window(),
                &WOutputRenderWindow::outputViewportInitialized,
                this,
                [ensureOutputInLayout](WOutputViewport *viewport) {
                    ensureOutputInLayout(viewport->output());
                });
        connect(m_server->backend(),
                &WBackend::outputAdded,
                this,
                [this, ensureOutputInLayout](WOutput *output) {
                    connect(output,
                            &WOutput::enabledChanged,
                            this,
                            [ensureOutputInLayout, output] { ensureOutputInLayout(output); });
                    ensureOutputInLayout(output);
                });
        protocol_test_setup(m_server);
        if (protocol_test_skip && protocol_test_skip())
            QSKIP("protocol fixture requested skip");
    }

    void protocol()
    {
        // Readiness depends on several asynchronous startup steps (output
        // registered in the layout, primary output resolved, lock screen plugin
        // loaded, per-user DConfig ready) and not all of them announce
        // themselves, so poll the fixture instead of waiting for a signal that
        // may never come. QTRY_* keeps the wait bounded and fails with the
        // elapsed-time hint instead of being killed by the ctest timeout.
        QTRY_VERIFY2_WITH_TIMEOUT(fixtureReady(), "protocol fixture did not become ready", 20s);
        QEventLoop loop;
        connect(this, &ProtocolTest::clientFinished, &loop, &QEventLoop::quit);
        QVERIFY2(pthread_create(&m_thread, nullptr, runClient, &m_context) == 0,
                 "failed to start protocol client");
        loop.exec();

        pthread_join(m_thread, nullptr);
        if (m_context.result == 77) {
            g_clientSkipped = true;
            QSKIP("protocol client requested skip");
        }
        if (m_context.result != 0)
            QFAIL(clientFailure(m_context.result).constData());
    }

Q_SIGNALS:
    void clientFinished();

private:
    // The client's own reports name the failing check and where it is; the
    // exit code alone only says that something failed.
    static QByteArray clientFailure(int result)
    {
        QByteArray failure = "protocol client returned " + QByteArray::number(result);
        const char *reports = test_failure_message();
        if (reports && *reports)
            return failure + ":\n" + reports;
        return failure + " without a report; use TEST_CHECK() or TEST_ERROR() in the client";
    }

    static void *runClient(void *data)
    {
        auto *context = static_cast<ClientThreadContext *>(data);
        context->result = protocol_test_run(context->socketName);
        QMetaObject::invokeMethod(context->test,
                                  [test = context->test] { test->notifyClientFinished(); },
                                  Qt::QueuedConnection);
        return nullptr;
    }

    bool fixtureReady() const
    {
        auto *outputManager = m_server->outputHardware();
        auto *root = m_server->rootSurfaceContainer();
        auto *layout = root ? root->outputLayout() : nullptr;
        if (!outputManager || !outputManager->initialOutputScanFinished() || !layout)
            return false;

        const auto backendOutputs = m_server->backend()->outputList();
        const auto &rootOutputs = root->outputs();
        if (backendOutputs.isEmpty() || rootOutputs.size() < backendOutputs.size())
            return false;

        for (auto *woutput : backendOutputs) {
            auto *output = m_server->getOutput(woutput);
            if (!output || !rootOutputs.contains(output))
                return false;
            if (woutput->isEnabled() && !layout->outputs().contains(woutput))
                return false;
            // Input is only delivered once a lit output exists (see
            // Output::isLit()), so wait for the first rendered frame of every
            // enabled output before letting the client start injecting events.
            if (output->isEnabled() && !output->isLit())
                return false;
        }

        return !protocol_test_ready || protocol_test_ready(m_server);
    }

    WaylandServer *m_server = nullptr;
    QByteArray m_socketName;
    ClientThreadContext m_context;
    pthread_t m_thread {};
};
}

extern "C" int invoke_on_server_thread(server_thread_callback callback, void *data)
{
    return g_runner && callback ? g_runner->invoke(callback, data) : 0;
}

int main(int argc, char *argv[])
{
    // QML resources use stable qrc URLs, so a stale user disk cache can be
    // reused after rebuilding a plugin and make protocol tests run old QML.
    qputenv("QML_DISABLE_DISK_CACHE", "1");
    // The compositor exits via std::_Exit(), so no destructor would ever stop a
    // wallpaper factory child; simply do not start one.
    qputenv("TREELAND_DISABLE_WALLPAPER", "1");
    TestEnvironment::quietLogging();
    if (protocol_test_preflight && !protocol_test_preflight()) {
        std::fflush(nullptr);
        std::_Exit(77);
    }
    TestDConfigService dconfigService;
    auto *application = TestEnvironment::startServices(argc, argv, dconfigService);
    if (!application)
        return 1;
    if (!TestEnvironment::registerServices(true)) {
        dconfigService.stop();
        return 1;
    }

    DConfigManager dConfigManager(application);
    Treeland::Treeland treeland;

    WaylandServer *server = TestEnvironment::waitForWaylandServer();
    if (!server) {
        dconfigService.stop();
        std::fflush(nullptr);
        std::_Exit(1);
    }

    const auto session = server->sessionManager()->globalSession();
    if (!session || !session->socket() || !session->socket()->isValid()) {
        TestEnvironment::reportSetupFailure("the global session has no valid Wayland socket");
        dconfigService.stop();
        std::fflush(nullptr);
        std::_Exit(1);
    }

    const QByteArray socketName = session->socket()->fullServerName().toUtf8();
    ProtocolTestRunner runner;
    g_runner = &runner;
    ProtocolTest test(server, socketName);
    int result = QTest::qExec(&test, argc, argv);
    if (g_clientSkipped && result == 0)
        result = 77;
    g_runner = nullptr;

    // Treeland owns process-lifetime QML singletons whose shutdown ordering is
    // only exercised by a compositor process exit.  Letting the stack object
    // destruct here tears down WaylandServer after its seat event filter and currently
    // reaches an invalid SeatManager during that production-only shutdown.
    // The protocol client has already completed and been joined, so terminate
    // without running the unrelated compositor shutdown sequence.
    dconfigService.stop();
    std::fflush(nullptr);
    std::_Exit(result);
}

#include "protocol-test-entry.moc"
