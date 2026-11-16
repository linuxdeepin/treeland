// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-3.0-only

#pragma once

#include <QObject>
#include <QSocketNotifier>

#include <csignal>
#include <iterator>

// RAII guard that, while alive, routes termination signals (SIGINT, SIGTERM,
// SIGHUP) to QCoreApplication::quit() instead of terminating the process. Used
// in the shell so live commands (top/events/watch) can be interrupted back to
// the REPL, and by `damage record` so a `timeout`/`kill`/logout still stops the
// recording on the compositor instead of leaving it to the idle timeout. Uses
// the self-pipe trick so the signal handler stays async-signal-safe.
class SigIntInterrupt
{
    SigIntInterrupt(const SigIntInterrupt &) = delete;
    SigIntInterrupt &operator=(const SigIntInterrupt &) = delete;

public:
    SigIntInterrupt() = default;
    ~SigIntInterrupt() { restore(); }

    bool install();
    void restore();

private:
    static constexpr int kSignals[] = {SIGINT, SIGTERM, SIGHUP};
    static constexpr int kSignalCount = int(std::size(kSignals));

    int m_pipe[2] = {-1, -1};
    QSocketNotifier *m_notifier = nullptr;
    struct sigaction m_oldAction[kSignalCount] {};
    bool m_installed[kSignalCount] = {};
    QObject m_context;
};
