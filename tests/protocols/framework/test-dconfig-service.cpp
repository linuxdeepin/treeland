// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "test-dconfig-service.h"
#include "test-environment.h"

#include <QByteArray>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDir>

#include <csignal>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
constexpr auto dconfigService = "org.desktopspec.ConfigManager";
enum { TEST_EXEC_FAILURE_MAX = 256 };

// SIGKILL leaves the bus socket behind: only a graceful shutdown unlinks it.
// A child that outlives its parent would also stay resident until it is reaped
// by init, so make every helper die with this process.
void exitWithParent(pid_t parent)
{
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    // The parent may already be gone; the handler would then belong to the
    // process that adopted us and never fire for the parent we care about.
    if (getppid() != parent)
        _exit(0);
}

// A helper leads its own process group, which then also covers services that
// D-Bus activates on its bus: they are reparented to a babysitter, so an
// exit-time PPID walk misses them while the process group still holds them.
// Without this the helper would inherit the test's group, which also holds
// ctest, so the group could never be signalled as a unit.
void leadOwnProcessGroup()
{
    setpgid(0, 0);
}

// The daemons log every request at info level into the test's own output,
// where they bury the failure. Keep them only when asked to be verbose; the
// returned descriptor still reaches the test's stderr for exec errors.
int silenceUnlessVerbose(bool verbose)
{
    const int stderrCopy = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
    if (verbose)
        return stderrCopy;
    const int null = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (null >= 0) {
        dup2(null, STDOUT_FILENO);
        dup2(null, STDERR_FILENO);
        close(null);
    }
    return stderrCopy;
}

// The helper daemons run with their stderr on /dev/null, so an exec failure is
// written to the status pipe instead and reported by the parent.
[[noreturn]] void execFailed(int stderrCopy, int statusFd, const char *program)
{
    dprintf(statusFd >= 0 ? statusFd : (stderrCopy >= 0 ? stderrCopy : STDERR_FILENO),
            "cannot run %s: %s", program, strerror(errno));
    _exit(127);
}

// Reads the message execFailed() wrote, or an empty string when the exec
// succeeded and the write end of the pipe was closed instead.
QByteArray readExecFailure(int statusFd)
{
    char message[TEST_EXEC_FAILURE_MAX];
    size_t length = 0;
    while (length < sizeof(message) - 1) {
        const ssize_t count = read(statusFd, message + length, sizeof(message) - 1 - length);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        length += (size_t)count;
    }
    message[length] = '\0';
    return QByteArray(message, int(length));
}

void stopProcess(pid_t &pid)
{
    if (pid <= 0)
        return;

    kill(-pid, SIGTERM);
    for (int attempt = 0; attempt != 100; ++attempt) {
        if (waitpid(pid, nullptr, WNOHANG) == pid) {
            // Activated services are not our children and cannot be reaped
            // here; one group-wide SIGKILL cleans up any stragglers.
            kill(-pid, SIGKILL);
            pid = -1;
            return;
        }
        usleep(10'000);
    }

    kill(-pid, SIGKILL);
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
    }
    pid = -1;
}
}

bool TestDConfigService::start()
{
    const pid_t parent = getpid();

    int addressPipe[2];
    int statusPipe[2];
    if (pipe(addressPipe) != 0) {
        TestEnvironment::reportSetupFailure("could not create the D-Bus address pipe: %s", strerror(errno));
        return false;
    }
    if (pipe(statusPipe) != 0) {
        TestEnvironment::reportSetupFailure("could not create the exec status pipe: %s", strerror(errno));
        close(addressPipe[0]);
        close(addressPipe[1]);
        return false;
    }

    // A Linux abstract socket lives only in the kernel: unlike a /tmp socket it
    // cannot be left behind when this process is killed by CTest.
    static int instance = 0;
    const QByteArray address = "unix:abstract=treeland-protocol-test-"
        + QByteArray::number(parent) + '-' + QByteArray::number(++instance);
    const QByteArray addressArgument = "--address=" + address;

    const bool verbose = TestEnvironment::verbose();
    m_busPid = fork();
    if (m_busPid == 0) {
        leadOwnProcessGroup();
        exitWithParent(parent);
        const int stderrCopy = silenceUnlessVerbose(verbose);
        close(addressPipe[0]);
        close(statusPipe[0]);
        // Close on a successful exec, so the parent reads EOF instead of waiting
        // for a message this daemon will never send.
        fcntl(statusPipe[1], F_SETFD, FD_CLOEXEC);
        dup2(addressPipe[1], STDOUT_FILENO);
        close(addressPipe[1]);
        execlp("dbus-daemon",
               "dbus-daemon",
               "--session",
               "--nofork",
               "--print-address=1",
               "--nopidfile",
               addressArgument.constData(),
               nullptr);
        execFailed(stderrCopy, statusPipe[1], "dbus-daemon");
    }
    close(addressPipe[1]);
    close(statusPipe[1]);
    const QByteArray busFailure = readExecFailure(statusPipe[0]);
    close(statusPipe[0]);
    if (m_busPid < 0) {
        close(addressPipe[0]);
        TestEnvironment::reportSetupFailure("could not fork the test D-Bus daemon");
        return false;
    }
    // Close the window where the parent signals the group before the child
    // has moved itself into it.
    setpgid(m_busPid, m_busPid);

    QByteArray printedAddress;
    char character;
    while (printedAddress.size() < 4096 && read(addressPipe[0], &character, 1) == 1) {
        if (character == '\n')
            break;
        printedAddress.append(character);
    }
    close(addressPipe[0]);
    if (printedAddress.isEmpty()) {
        stop();
        TestEnvironment::reportSetupFailure("%s",
            busFailure.isEmpty() ? "the test D-Bus daemon printed no address" : busFailure.constData());
        return false;
    }
    qputenv("DBUS_SYSTEM_BUS_ADDRESS", printedAddress);
    qputenv("DBUS_SESSION_BUS_ADDRESS", printedAddress);
    return startDConfigService();
}

bool TestDConfigService::waitForService()
{
    const auto connection = QDBusConnection::systemBus();
    return connection.isConnected() && waitForService(connection, dconfigService);
}

void TestDConfigService::stop()
{
    // The helpers lead their own process groups, so stopping each group also
    // takes down any service the bus activated.
    stopProcess(m_dconfigPid);
    stopProcess(m_busPid);
    if (!m_dconfigPrefix.isEmpty())
        QDir(m_dconfigPrefix).removeRecursively();
}

bool TestDConfigService::startDConfigService()
{
    const pid_t parent = getpid();

    char prefix[] = "/tmp/treeland-protocol-dconfig-XXXXXX";
    if (!mkdtemp(prefix)) {
        TestEnvironment::reportSetupFailure("could not create the DConfig prefix: %s", strerror(errno));
        return false;
    }
    m_dconfigPrefix = QString::fromLocal8Bit(prefix);
    const QByteArray dsgDir = qgetenv("TREELAND_PROTOCOL_TEST_DSG_DIR");
    if (dsgDir.isEmpty()) {
        // Only CTest sets it; running the binary by hand would otherwise look
        // like a DConfig failure.
        TestEnvironment::reportSetupFailure(
            "TREELAND_PROTOCOL_TEST_DSG_DIR is unset; run the test through ctest");
        return false;
    }
    if (!QDir().mkpath(m_dconfigPrefix + "/usr/share")) {
        TestEnvironment::reportSetupFailure("could not create %s/usr/share", prefix);
        return false;
    }
    const QByteArray dsgLink = (m_dconfigPrefix + "/usr/share/dsg").toLocal8Bit();
    if (symlink(dsgDir.constData(), dsgLink.constData()) != 0) {
        TestEnvironment::reportSetupFailure("could not link %s to %s: %s",
                                            dsgDir.constData(), dsgLink.constData(), strerror(errno));
        return false;
    }

    int statusPipe[2];
    if (pipe(statusPipe) != 0) {
        TestEnvironment::reportSetupFailure("could not create the exec status pipe: %s", strerror(errno));
        return false;
    }

    const bool verbose = TestEnvironment::verbose();
    m_dconfigPid = fork();
    if (m_dconfigPid == 0) {
        leadOwnProcessGroup();
        exitWithParent(parent);
        const int stderrCopy = silenceUnlessVerbose(verbose);
        close(statusPipe[0]);
        fcntl(statusPipe[1], F_SETFD, FD_CLOEXEC);
        execlp("dde-dconfig-daemon",
               "dde-dconfig-daemon",
               "-p",
               prefix,
               nullptr);
        execFailed(stderrCopy, statusPipe[1], "dde-dconfig-daemon");
    }
    close(statusPipe[1]);
    const QByteArray dconfigFailure = readExecFailure(statusPipe[0]);
    close(statusPipe[0]);
    if (m_dconfigPid > 0)
        setpgid(m_dconfigPid, m_dconfigPid);
    if (!dconfigFailure.isEmpty()) {
        TestEnvironment::reportSetupFailure("%s", dconfigFailure.constData());
        // The helper wrote the failure and exited 127; reap it instead of
        // letting the caller wait for a service that will never appear.
        stopProcess(m_dconfigPid);
        return false;
    }
    if (m_dconfigPid < 0) {
        TestEnvironment::reportSetupFailure("could not fork the DConfig daemon: %s", strerror(errno));
        return false;
    }
    return true;
}

bool TestDConfigService::waitForService(const QDBusConnection &connection,
                                                 const QString &service)
{
    auto *interface = connection.interface();
    if (!interface)
        return false;
    for (int attempt = 0; attempt != 100; ++attempt) {
        const auto registered = interface->isServiceRegistered(service);
        if (registered.isValid() && registered.value())
            return true;
        usleep(10'000);
    }
    return false;
}
