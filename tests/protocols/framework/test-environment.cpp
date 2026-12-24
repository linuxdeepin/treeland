// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "test-environment.h"

#include "core/treelandinit.h"
#include "core/waylandserver.h"
#include "session/sessionmanager.h"
#include "test-accounts-service.h"
#include "test-dconfig-service.h"
#include "test-logind-service.h"

#include <QDir>
#include <QEventLoop>
#include <QGuiApplication>
#include <QTimer>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
// The compositor runs until std::_Exit(), so these live for the whole process.
// The D-Bus mocks must outlive the registration they perform.
std::unique_ptr<QGuiApplication> g_application;
std::unique_ptr<TestAccountsService> g_accountsService;
std::unique_ptr<TestLogindService> g_logindService;
QByteArray g_privateRuntimeDir;

enum { SETUP_FAILURE_MAX = 512 };

// A helper that already named the failing step must not be followed by the
// generic "could not start ..." line: the concrete cause is the useful one.
bool g_setupFailureReported = false;

// Wayland socket locks, QStandardPaths state and other per-user files live
// under XDG_RUNTIME_DIR. A build container that runs the suite as root has no
// user session, so Qt falls back to one shared /tmp/runtime-root and parallel
// ctest jobs fight over wayland-0.lock. Reusing any inherited directory as-is
// hits the same problem as soon as more than one test process inherits it, so
// every test process gets its own private subdirectory instead -- created
// under the inherited XDG_RUNTIME_DIR when that is usable, otherwise under
// TMPDIR or /tmp. X11 sockets are not affected: Xwayland always places them
// in /tmp/.X11-unix, which is why the Debian test invocation runs ctest
// serially. The directory is removed by exitProcess().
void cleanupPrivateRuntimeDir()
{
    if (g_privateRuntimeDir.isEmpty())
        return;
    QDir(QString::fromLocal8Bit(g_privateRuntimeDir)).removeRecursively();
    g_privateRuntimeDir.clear();
}

bool prepareRuntimeDir()
{
    QByteArray base = qgetenv("XDG_RUNTIME_DIR");
    if (base.isEmpty() || ::access(base.constData(), W_OK | X_OK) != 0) {
        base = qgetenv("TMPDIR");
        if (base.isEmpty())
            base = "/tmp";
    }

    // mkdtemp() treats its template as relative to the current working
    // directory, so a relative TMPDIR (or XDG_RUNTIME_DIR) would silently
    // export a relative XDG_RUNTIME_DIR that breaks any code that chdir()s
    // before using it.
    if (QDir::isRelativePath(QString::fromLocal8Bit(base))) {
        base = QDir::current().absoluteFilePath(QString::fromLocal8Bit(base)).toLocal8Bit();
    }

    QByteArray path = base + "/treeland-test-XXXXXX";
    if (!::mkdtemp(path.data())) {
        TestEnvironment::reportSetupFailure(
            "could not create a private runtime directory under %s", base.constData());
        return false;
    }
    if (::chmod(path.constData(), 0700) != 0) {
        TestEnvironment::reportSetupFailure(
            "could not restrict permissions of private runtime directory %s", path.constData());
        QDir(QString::fromLocal8Bit(path)).removeRecursively();
        return false;
    }
    g_privateRuntimeDir = path;
    qputenv("XDG_RUNTIME_DIR", path);
    // Covers the early-return paths after startServices() that exit through
    // normal process teardown instead of exitProcess().
    std::atexit(cleanupPrivateRuntimeDir);
    return true;
}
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

void exitProcess(int code)
{
    std::fflush(nullptr);
    cleanupPrivateRuntimeDir();
    std::_Exit(code);
}

QGuiApplication *startServices(int &argc, char *argv[], TestDConfigService &dconfigService)
{
    g_setupFailureReported = false;
    if (!prepareRuntimeDir())
        return nullptr;
    if (!dconfigService.start()) {
        // start() names the step it failed at; keep that instead of a summary.
        if (!g_setupFailureReported)
            reportSetupFailure("could not start the test D-Bus and DConfig services");
        dconfigService.stop();
        return nullptr;
    }

    g_application = Treeland::preInit(argc, argv);
    Treeland::postInit();

    // The bootstrap desktop is created for the fixed "dde" system account (see
    // SessionManager::globalSession()), which a build container does not
    // provision. Only then supply a uid that resolves; the session keeps the
    // "dde" username every greeter/ddm/scene check matches on. It must also
    // differ from the running account, or SessionManager::sessionForUid(getuid())
    // would return the bootstrap Session instead of one a test created itself.
    if (!getpwnam("dde")) {
        const auto *account = protocolTestAccount();
        const auto *nobody = getpwnam("nobody");
        // Prefer an account whose uid differs from the running process so
        // SessionManager::sessionForUid(getuid()) still resolves the session
        // the test itself creates instead of this bootstrap one. If neither
        // candidate qualifies, still set the override from whichever account
        // is available: leaving it unset here makes SessionManager fall back
        // to getpwnam("dde"), which is also missing, and the compositor never
        // starts at all.
        if (account && account->pw_uid != getuid()) {
            SessionManager::setBootstrapUidOverrideForTesting(account->pw_uid);
        } else if (nobody && nobody->pw_uid != getuid()) {
            SessionManager::setBootstrapUidOverrideForTesting(nobody->pw_uid);
        } else if (account) {
            SessionManager::setBootstrapUidOverrideForTesting(account->pw_uid);
        } else if (nobody) {
            SessionManager::setBootstrapUidOverrideForTesting(nobody->pw_uid);
        }
    }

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

const passwd *protocolTestAccount()
{
    const auto *account = getpwuid(
        qEnvironmentVariableIsSet("TREELAND_PROTOCOL_TEST_USE_RUNNING_ACCOUNT") ? getuid() : 1000);
    if (!account)
        account = getpwuid(getuid());
    return account;
}

} // namespace TestEnvironment
