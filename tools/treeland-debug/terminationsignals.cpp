// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-3.0-only

#include "terminationsignals.h"


// Declared in debugsession.h as well; repeated here so this unit (and its
// test) does not need the RemoteObjects headers.
extern volatile sig_atomic_t g_debugInterrupted;

#include <QCoreApplication>

#include <fcntl.h>
#include <unistd.h>


// Set by the handler and consumed by waitSlot() in live commands. Declared in
// debugsession.h so the wait loop can break out promptly.
volatile sig_atomic_t g_debugInterrupted = 0;

namespace {

// Write-end of the self-pipe. The handler writes one byte so the Qt event loop
// (through QSocketNotifier) can react safely; it must never block, so the pipe
// is created non-blocking in addition to being drained that way.
int g_writeFd = -1;

void terminationHandler(int)
{
    g_debugInterrupted = 1;
    if (g_writeFd >= 0) {
        char c = 0;
        const ssize_t r = ::write(g_writeFd, &c, 1);
        (void)r;
    }
}

} // namespace

bool SigIntInterrupt::install()
{
    g_debugInterrupted = 0;
    if (::pipe(m_pipe) != 0)
        return false;
    // The drain loop must see EAGAIN instead of blocking on an empty pipe, and
    // the fds must not leak into child processes.
    for (int fd : m_pipe) {
        ::fcntl(fd, F_SETFD, ::fcntl(fd, F_GETFD) | FD_CLOEXEC);
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    }
    g_writeFd = m_pipe[1];

    m_notifier = new QSocketNotifier(m_pipe[0], QSocketNotifier::Read, &m_context);
    QObject::connect(m_notifier, &QSocketNotifier::activated, &m_context, [this]() {
        char buf[16];
        while (::read(m_pipe[0], buf, sizeof(buf)) > 0) { }
        QCoreApplication::quit();
    });

    struct sigaction sa {};
    sa.sa_handler = &terminationHandler;
    sa.sa_flags = SA_RESTART;
    sigemptyset(&sa.sa_mask);
    for (int i = 0; i < kSignalCount; ++i)
        m_installed[i] = (::sigaction(kSignals[i], &sa, &m_oldAction[i]) == 0);
    // SIGINT is the one every caller relies on; the others only make the exit
    // path clean when they happen to be available.
    return m_installed[0];
}

void SigIntInterrupt::restore()
{
    g_debugInterrupted = 0;
    for (int i = 0; i < kSignalCount; ++i) {
        if (m_installed[i]) {
            ::sigaction(kSignals[i], &m_oldAction[i], nullptr);
            m_installed[i] = false;
        }
    }
    g_writeFd = -1;
    if (m_notifier)
        m_notifier->setEnabled(false);
    if (m_pipe[0] >= 0) {
        ::close(m_pipe[0]);
        m_pipe[0] = -1;
    }
    if (m_pipe[1] >= 0) {
        ::close(m_pipe[1]);
        m_pipe[1] = -1;
    }
}
