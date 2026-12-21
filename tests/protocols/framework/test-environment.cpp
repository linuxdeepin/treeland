// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "test-environment.h"

#include "core/treelandinit.h"
#include "core/waylandserver.h"
#include "test-accounts-service.h"
#include "test-dconfig-service.h"
#include "test-logind-service.h"

#include <QEventLoop>
#include <QGuiApplication>
#include <QTimer>

#include <cstdarg>
#include <cstdio>
#include <memory>

namespace {
// The compositor runs until std::_Exit(), so these live for the whole process.
// The D-Bus mocks must outlive the registration they perform.
std::unique_ptr<QGuiApplication> g_application;
std::unique_ptr<TestAccountsService> g_accountsService;
std::unique_ptr<TestLogindService> g_logindService;

enum { SETUP_FAILURE_MAX = 512 };

// A helper that already named the failing step must not be followed by the
// generic "could not start ..." line: the concrete cause is the useful one.
bool g_setupFailureReported = false;
}

namespace TestEnvironment {

bool verbose()
{
    return qEnvironmentVariableIntValue("TREELAND_TEST_VERBOSE") != 0;
}

void quietLogging()
{
    if (verbose() || qEnvironmentVariableIsSet("QT_LOGGING_RULES"))
        return;
    qputenv("QT_LOGGING_RULES", "*.debug=false;*.info=false");
}

void reportSetupFailure(const char *format, ...)
{
    char step[SETUP_FAILURE_MAX];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(step, sizeof(step), format, arguments);
    va_end(arguments);

    g_setupFailureReported = true;
    std::fprintf(stderr, "SETUP FAIL: %s\n", step);
    std::fflush(stderr);
}

QGuiApplication *startServices(int &argc, char *argv[], TestDConfigService &dconfigService)
{
    g_setupFailureReported = false;
    if (!dconfigService.start()) {
        // start() names the step it failed at; keep that instead of a summary.
        if (!g_setupFailureReported)
            reportSetupFailure("could not start the test D-Bus and DConfig services");
        dconfigService.stop();
        return nullptr;
    }

    g_application = Treeland::preInit(argc, argv);
    Treeland::postInit();

    if (!dconfigService.waitForService()) {
        reportSetupFailure("org.desktopspec.ConfigManager did not appear on the test bus");
        dconfigService.stop();
        return nullptr;
    }

    return g_application.get();
}

bool registerServices(bool withLogind)
{
    const char *failure = withLogind ? "could not register the Accounts or logind test services"
                                     : "could not register the Accounts test service";

    g_accountsService = std::make_unique<TestAccountsService>();
    if (!g_accountsService->registerObjects()) {
        reportSetupFailure("%s", failure);
        return false;
    }

    if (withLogind) {
        g_logindService = std::make_unique<TestLogindService>();
        if (!g_logindService->registerObjects()) {
            reportSetupFailure("%s", failure);
            return false;
        }
    }

    return true;
}

WaylandServer *waitForWaylandServer()
{
    if (auto *server = WaylandServer::instance())
        return server;

    QEventLoop loop;
    QTimer poller;
    QObject::connect(&poller, &QTimer::timeout, &loop, [&loop] {
        if (WaylandServer::instance())
            loop.quit();
    });
    poller.start(50);
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    loop.exec();

    auto *server = WaylandServer::instance();
    if (!server)
        reportSetupFailure("WaylandServer was not created within 15 s");
    return server;
}

} // namespace TestEnvironment
