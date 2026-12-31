// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include "core/surfacepolicy.h"
#include "core/surfacepolicyqueue.h"

#include <QObject>
#include <QPointer>
#include <cstdint>

class SurfaceWrapper;
class WaylandServer;
class WorkspaceModel;

class SurfacePolicyCoordinator : public QObject
{
    Q_OBJECT

public:
    class RefreshBlocker
    {
    public:
        explicit RefreshBlocker(SurfacePolicyCoordinator *coordinator);
        ~RefreshBlocker();
        RefreshBlocker(const RefreshBlocker &) = delete;
        RefreshBlocker &operator=(const RefreshBlocker &) = delete;
        RefreshBlocker(RefreshBlocker &&) = delete;
        RefreshBlocker &operator=(RefreshBlocker &&) = delete;

    private:
        QPointer<SurfacePolicyCoordinator> m_coordinator;
    };

    explicit SurfacePolicyCoordinator(WaylandServer *server);

    void shutdown();

    void refreshSurface(SurfaceWrapper *surface);
    void refreshWorkspaceModel(WorkspaceModel *model);
    void refreshAll();

    bool canActivateSurface(const SurfaceWrapper *surface) const;
    // Why activation of @p surface is refused, or ActivationRefusal::None when it
    // may be activated. For diagnostics: a refused unlock-time focus restore is
    // otherwise invisible. activationRefusalText() renders it for logs.
    ActivationRefusal activationRefusal(const SurfaceWrapper *surface) const;
    uint64_t refreshAllCount() const { return m_refreshAllCount; }
    // Consecutive overflowed runs; exposed for diagnostics and tests.
    int consecutiveOverflows() const { return m_queue.consecutiveOverflows(); }

private:
    void beginRefreshBlock();
    void endRefreshBlock();
    void applyRefreshSurface(SurfaceWrapper *surface);
    void queuePendingSurface(SurfaceWrapper *surface);
    void drainPendingRefreshes();
    void scheduleOverflowRetry();
    void flushDeferredRefreshes();

    SurfaceRefreshQueue m_queue;
    uint64_t m_refreshAllCount = 0;
    WaylandServer *m_server = nullptr;
};
