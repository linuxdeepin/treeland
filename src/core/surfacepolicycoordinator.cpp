// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "surfacepolicycoordinator.h"

#include "common/treelandlogging.h"
#include "core/rootsurfacecontainer.h"
#include "core/surfacepolicy.h"
#include "core/surfacepolicyqueue.h"
#include "core/waylandserver.h"
#include "lockscreen/lockscreenmanager.h"
#include "session/session.h"
#include "surface/surfacewrapper.h"
#include "workspace/workspace.h"
#include "workspace/workspacemodel.h"

#include <QList>
#include <QPointer>
#include <QScopeGuard>

namespace {

SurfaceInputPolicyInputs makeInputInputs(const SurfaceWrapper *surface,
                                         const WaylandServer *server)
{
    const bool lockActive = !server->isWorkspaceVisible()
        || server->currentMode() == WaylandServer::CurrentMode::LockScreen;
    const bool lockUiVisible = server->lockScreenManager()
        && server->lockScreenManager()->isLockScreenUiVisible();

    SurfaceInputPolicyInputs in;
    in.aboutToRemove = surface->isAboutToRemove();
    in.renderingEnabled = surface->renderingEnabled();
    in.lockScreenActive = lockActive;
    in.lockScreenUiVisible = lockUiVisible;
    in.isLockScreenSurface = (surface->type() == SurfaceWrapper::Type::LockScreen);
    in.isPrivilegedOverlay =
        (surface->surfaceRole() == SurfaceWrapper::SurfaceRole::PrivilegedOverlay);
    in.isIMCandidatePanel = surface->isIMCandidatePanel();
    return in;
}

} // namespace

SurfacePolicyCoordinator::SurfacePolicyCoordinator(WaylandServer *server)
    : QObject(server)
    , m_server(server)
{
    Q_ASSERT(m_server);
    connect(m_server, &WaylandServer::currentModeChanged,
            this, &SurfacePolicyCoordinator::refreshAll);
    connect(m_server, &WaylandServer::activeSessionChanged,
            this, &SurfacePolicyCoordinator::refreshAll);
    if (auto *lockManager = m_server->lockScreenManager()) {
        connect(lockManager, &LockScreenManager::lockScreenAvailableChanged,
                this, &SurfacePolicyCoordinator::refreshAll);
        connect(lockManager, &LockScreenManager::lockScreenUiVisibleChanged,
                this, &SurfacePolicyCoordinator::refreshAll);
    }
}

SurfacePolicyCoordinator::RefreshBlocker::RefreshBlocker(SurfacePolicyCoordinator *coordinator)
    : m_coordinator(coordinator)
{
    if (m_coordinator)
        m_coordinator->beginRefreshBlock();
}

SurfacePolicyCoordinator::RefreshBlocker::~RefreshBlocker()
{
    if (m_coordinator)
        m_coordinator->endRefreshBlock();
}

void SurfacePolicyCoordinator::shutdown()
{
    // Drop everything queued and refuse further work: teardown destroys the
    // surfaces and the root container, so a late refresh would touch dead state.
    m_queue.shutdown();
}

void SurfacePolicyCoordinator::beginRefreshBlock()
{
    m_queue.beginBlock();
}

void SurfacePolicyCoordinator::endRefreshBlock()
{
    // endBlock() reports false for an unbalanced end as well as for a nested one,
    // so assert the depth explicitly before draining.
    Q_ASSERT(m_queue.isBlocked());
    const bool outermostClosed = m_queue.endBlock();
    if (outermostClosed && !m_queue.isShuttingDown() && !m_queue.isReentrant())
        drainPendingRefreshes();
}

void SurfacePolicyCoordinator::queuePendingSurface(SurfaceWrapper *surface)
{
    m_queue.queueSurface(surface);
}

void SurfacePolicyCoordinator::drainPendingRefreshes()
{
    if (m_queue.isShuttingDown() || m_queue.isBlocked() || m_queue.isReentrant() || !m_server
        || !m_server->rootContainer())
        return;
    if (m_queue.hasPendingRefreshAll()) {
        // Stay synchronous: RefreshBlocker callers rely on the policy being
        // applied when the block closes. refreshAll() clears the request itself
        // and its pass budget bounds this hand-off, so leaving the flag set here
        // loses nothing if refreshAll() has to bail out early.
        refreshAll();
        return;
    }
    if (!m_queue.hasPendingSurfaces())
        return;

    // Applying a queued surface can queue more (a policy write flips a role or
    // mask whose setter calls back in), so drain until stable. Bounded like the
    // other transactions, and leftovers are kept rather than dropped.
    m_queue.resetPasses();
    while (!m_queue.isShuttingDown() && !m_queue.isBlocked() && !m_queue.isInApply()
           && !m_queue.hasPendingRefreshAll() && m_queue.hasPendingSurfaces()) {
        if (!m_queue.nextPass()) {
            qCWarning(lcTlCore)
                << "SurfacePolicyCoordinator::drainPendingRefreshes: exceeded maximum passes ("
                << SurfaceRefreshQueue::kMaxPasses << "); keeping pending surfaces for retry";
            m_queue.noteOverflow();
            scheduleOverflowRetry();
            return;
        }

        const auto pending = m_queue.takePendingSurfaces();
        RootSurfaceContainer::StackingUpdateBlocker blocker(m_server->rootContainer());
        for (const auto &guard : pending) {
            if (SurfaceWrapper *surface = qobject_cast<SurfaceWrapper *>(guard.data()))
                applyRefreshSurface(surface);
        }
    }

    if (!m_queue.hasPendingSurfaces() && !m_queue.hasPendingRefreshAll())
        m_queue.noteConverged();

    // A policy write during the drain can request a full refresh; it was
    // deferred while inApply was set, so run it now instead of leaving the
    // request stranded. This stays synchronous on purpose: RefreshBlocker
    // callers (LockScreenManager) rely on the policy being applied by the time
    // the block closes. refreshAll()'s own pass budget bounds the hand-off.
    if (!m_queue.isShuttingDown() && !m_queue.isBlocked() && m_queue.hasPendingRefreshAll())
        refreshAll();
}

void SurfacePolicyCoordinator::refreshSurface(SurfaceWrapper *surface)
{
    if (m_queue.isShuttingDown() || !m_server || !surface || surface->isAboutToRemove())
        return;
    if (m_queue.isBlocked() || m_queue.isReentrant()) {
        queuePendingSurface(surface);
        return;
    }
    if (!m_server->rootContainer())
        return;

    // The direct path used to bypass the stacking blocker, so any stacking
    // change on the policy-write chain (setHideByLockScreen -> suspendAnimations
    // -> onMappedChanged -> createNewOrClose) flushed per surface and defeated
    // the dirty-band coalescing. Keep it inside one block, and drain whatever
    // the policy writes queued re-entrantly before the block closes.
    RootSurfaceContainer::StackingUpdateBlocker blocker(m_server->rootContainer());
    applyRefreshSurface(surface);
    drainPendingRefreshes();
}

void SurfacePolicyCoordinator::applyRefreshSurface(SurfaceWrapper *surface)
{
    if (m_queue.isShuttingDown() || !m_server || !surface || surface->isAboutToRemove())
        return;

    // A policy write can flip a role or mask, whose setter calls back into
    // refreshSurface(); queue that instead of recursing into another apply pass.
    m_queue.setInApply(true);
    [[maybe_unused]] auto resetInApply = qScopeGuard([this] {
        m_queue.setInApply(false);
    });

    // 1. Workspace visibility
    Workspace *ws = surface->session() ? surface->session()->workspace() : m_server->workspace();
    const int wsId = surface->workspaceId();
    WorkspaceModel *model = (ws && wsId != -1) ? ws->modelFromId(wsId) : nullptr;
    WorkspaceVisibilityInputs wsIn;
    wsIn.workspaceId = wsId;
    wsIn.previewing = (ws && ws->previewingSurface() == surface);
    wsIn.hasWorkspaceModel = (model != nullptr);
    wsIn.workspaceModelVisible = model ? model->visible() : true;
    surface->setHideByWorkspace(computeHiddenByWorkspace(wsIn));

    // 2. Lock-screen visibility (preserving Layer mapped channel vs pure flag)
    const bool lockActive = !m_server->isWorkspaceVisible()
        || m_server->currentMode() == WaylandServer::CurrentMode::LockScreen;
    const bool lockUiVisible = m_server->lockScreenManager()
        && m_server->lockScreenManager()->isLockScreenUiVisible();

    LockScreenPolicyInputs lockIn;
    lockIn.lockScreenActive = lockActive;
    lockIn.lockScreenUiVisible = lockUiVisible;
    lockIn.isLayerSurface = (surface->type() == SurfaceWrapper::Type::Layer);
    lockIn.isLockScreenSurface = (surface->type() == SurfaceWrapper::Type::LockScreen);
    lockIn.isPrivilegedOverlay =
        (surface->surfaceRole() == SurfaceWrapper::SurfaceRole::PrivilegedOverlay);
    const LockScreenPolicyDecision lockDecision = computeLockScreenPolicy(lockIn);
    if (lockDecision.channel == LockScreenHideChannel::LayerMappedChannel)
        surface->setHideByLockScreen(lockDecision.hide);
    else if (lockDecision.channel == LockScreenHideChannel::PureFlag)
        surface->setHiddenByLockScreen(lockDecision.hide);

    // 3. Mode-driven input gate (combined with m_renderingEnabled inside SurfaceWrapper)
    const SurfaceInputPolicyInputs inputIn = makeInputInputs(surface, m_server);
    surface->setInputAllowed(computeSurfaceModeInputAllowed(inputIn));
}

void SurfacePolicyCoordinator::refreshWorkspaceModel(WorkspaceModel *model)
{
    if (m_queue.isShuttingDown() || !m_server || !model || !m_server->rootContainer())
        return;

    const auto &raw = model->surfaces();
    if (m_queue.isBlocked() || m_queue.isReentrant()) {
        for (SurfaceWrapper *surface : raw)
            queuePendingSurface(surface);
        return;
    }

    RootSurfaceContainer::StackingUpdateBlocker blocker(m_server->rootContainer());
    QList<QPointer<SurfaceWrapper>> snapshot;
    snapshot.reserve(raw.size());
    for (SurfaceWrapper *surface : raw)
        snapshot.append(surface);

    for (const QPointer<SurfaceWrapper> &guard : std::as_const(snapshot)) {
        if (SurfaceWrapper *surface = guard.data())
            applyRefreshSurface(surface);
    }
    drainPendingRefreshes();
}

void SurfacePolicyCoordinator::refreshAll()
{
    if (m_queue.isShuttingDown() || !m_server || !m_server->rootContainer())
        return;
    if (m_queue.isBlocked() || m_queue.isReentrant()) {
        m_queue.requestRefreshAll();
        return;
    }

    bool overflowed = false;
    {
        m_queue.setInRefreshAll(true);
        [[maybe_unused]] auto resetInRefresh = qScopeGuard([this] {
            m_queue.setInRefreshAll(false);
        });

        m_queue.resetPasses();
        do {
            if (!m_queue.nextPass()) {
                // Keep the pending request: dropping it would leave
                // hiddenByWorkspace / hiddenByLockScreen / inputAllowed stuck in
                // an intermediate state (window permanently invisible, or still
                // accepting input after locking). The queued retry re-drives it.
                qCWarning(lcTlCore)
                    << "SurfacePolicyCoordinator::refreshAll: exceeded maximum re-entrant passes ("
                    << SurfaceRefreshQueue::kMaxPasses << "); deferring pending refresh";
                overflowed = true;
                break;
            }
            m_queue.clearPendingRefreshAll();
            ++m_refreshAllCount;

            RootSurfaceContainer::StackingUpdateBlocker blocker(m_server->rootContainer());
            const auto &raw = m_server->rootContainer()->surfaces();
            QList<QPointer<SurfaceWrapper>> snapshot;
            snapshot.reserve(raw.size());
            for (SurfaceWrapper *surface : raw)
                snapshot.append(surface);

            for (const QPointer<SurfaceWrapper> &guard : std::as_const(snapshot)) {
                if (SurfaceWrapper *surface = guard.data())
                    applyRefreshSurface(surface);
            }
        } while (!m_queue.isShuttingDown() && !m_queue.isBlocked()
                 && m_queue.hasPendingRefreshAll());
    }

    if (m_queue.isShuttingDown())
        return;

    if (overflowed) {
        m_queue.noteOverflow();
        scheduleOverflowRetry();
        return;
    }

    m_queue.noteConverged();
    if (!m_queue.isBlocked() && m_queue.hasPendingWork())
        drainPendingRefreshes();
}

void SurfacePolicyCoordinator::scheduleOverflowRetry()
{
    if (!m_queue.canQueueOverflowRetry()) {
        // Retries are capped: a policy write that unconditionally re-dirties the
        // queue would otherwise re-queue on every event-loop turn and never
        // converge. Pending work stays queued for the next real trigger.
        if (!m_queue.isShuttingDown() && m_queue.retryBudgetExhausted()) {
            qCCritical(lcTlCore)
                << "SurfacePolicyCoordinator: stopped retrying after"
                << m_queue.consecutiveOverflows()
                << "consecutive overflowed refreshes; pending policy work waits for the next"
                   " trigger";
        }
        return;
    }
    m_queue.markOverflowRetryQueued();
    QMetaObject::invokeMethod(this,
                              &SurfacePolicyCoordinator::flushDeferredRefreshes,
                              Qt::QueuedConnection);
}

void SurfacePolicyCoordinator::flushDeferredRefreshes()
{
    m_queue.clearOverflowRetryQueued();
    if (m_queue.isShuttingDown())
        return;
    if (m_queue.retryBudgetExhausted())
        return;
    if (m_queue.hasPendingRefreshAll()) {
        refreshAll();
        return;
    }
    drainPendingRefreshes();
}

const char *SurfacePolicyCoordinator::activationRefusalReason(const SurfaceWrapper *surface) const
{
    if (!surface)
        return nullptr;
    if (m_queue.isShuttingDown())
        return "policy coordinator shutting down";
    if (!m_server)
        return "no server";
    const SurfaceInputPolicyInputs in = makeInputInputs(surface, m_server);
    return computeSurfaceActivationAllowed(in) ? nullptr : surfaceActivationRefusalReason(in);
}

bool SurfacePolicyCoordinator::canActivateSurface(const SurfaceWrapper *surface) const
{
    return activationRefusalReason(surface) == nullptr;
}
