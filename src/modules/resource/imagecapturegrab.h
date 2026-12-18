// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-3.0-only

#pragma once

#include <QFutureWatcher>
#include <QImage>

// QFutureWatcher::result() rethrows a stored exception, and letting it escape a
// queued slot terminates the compositor. A failed grab (the output's texture is
// not ready yet, the surface went away mid-capture) is a normal outcome: report
// no image instead of crashing.
inline QImage takeGrabImage(QFutureWatcher<QImage> *watcher)
{
    const QFuture<QImage> future = watcher->future();
    if (future.resultCount() < 1)
        return { };
    return future.result();
}
