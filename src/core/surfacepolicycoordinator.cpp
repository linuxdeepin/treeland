// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "surfacepolicycoordinator.h"

#include "common/treelandlogging.h"
#include "core/rootsurfacecontainer.h"
#include "core/surfacepolicy.h"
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
    m_shuttingDown = true;
    m_pendingRefreshAll = false;
    m_pendingOverflowRetry = false;
    m_pendingSurfaces.clear();
}

void SurfacePolicyCoordinator::beginRefreshBlock()
{
    ++m_blockCount;
}

void SurfacePolicyCoordinator::endRefreshBlock()
{
    Q_ASSERT(m_blockCount > 0);
    if (m_blockCount == 0)
        return;
    if (--m_blockCount == 0 && !m_shuttingDown && !m_inRefreshAll && !m_inApply)
        drainPendingRefreshes();
}

void SurfacePolicyCoordinator::queuePendingSurface(SurfaceWrapper *surface)
{
    if (!surface || m_pendingRefreshAll)
        return;
    for (const auto &existing : std::as_const(m_pendingSurfaces)) {
        if (existing.data() == surface)
            return;
    }
    m_pendingSurfaces.append(QPointer<SurfaceWrapper>(surface));
}

void SurfacePolicyCoordinator::drainPendingRefreshes()
{
    if (m_shuttingDown || m_blockCount > 0 || m_inRefreshAll || m_inApply || !m_server
        || !m_server->rootContainer())
        return;
    if (m_pendingRefreshAll) {
        m_pendingRefreshAll = false;
        m_pendingSurfaces.clear();
        refreshAll();
        return;
    }
    if (m_pendingSurfaces.isEmpty())
        return;

    // Applying a queued surface can queue more (a policy write flips a role or
    // mask whose setter calls back in), so drain until stable. Bounded like the
    // other transactions, and leftovers are kept rather than dropped.
    constexpr int MaxDrainPasses = 8;
    int pass = 0;
    while (!m_shuttingDown && m_blockCount == 0 && !m_inApply && !m_pendingRefreshAll
           && !m_pendingSurfaces.isEmpty()) {
        if (pass >= MaxDrainPasses) {
            qCWarning(lcTlCore)
                << "SurfacePolicyCoordinator::drainPendingRefreshes: exceeded maximum passes ("
                << MaxDrainPasses << "); keeping" << m_pendingSurfaces.size()
                << "pending surfaces for the next drain";
            scheduleOverflowRetry();
            return;
        }
        ++pass;

        const auto pending = std::exchange(m_pendingSurfaces, {});
        RootSurfaceContainer::StackingUpdateBlocker blocker(m_server->rootContainer());
        for (const auto &guard : pending) {
            if (SurfaceWrapper *surface = guard.data())
                applyRefreshSurface(surface);
        }
    }

    // A policy write during the drain can request a full refresh; it was
    // deferred while m_inApply was set, so run it now instead of leaving
    // m_pendingRefreshAll stranded.
    if (!m_shuttingDown && m_blockCount == 0 && m_pendingRefreshAll)
        refreshAll();
}

void SurfacePolicyCoordinator::refreshSurface(SurfaceWrapper *surface)
{
    if (m_shuttingDown || !m_server || !surface || surface->isAboutToRemove())
        return;
    if (m_blockCount > 0 || m_inRefreshAll || m_inApply) {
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
    if (m_shuttingDown || !m_server || !surface || surface->isAboutToRemove())
        return;

    // A policy write can flip a role or mask, whose setter calls back into
    // refreshSurface(); queue that instead of recursing into another apply pass.
    m_inApply = true;
    [[maybe_unused]] auto resetInApply = qScopeGuard([this] {
        m_inApply = false;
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
    if (m_shuttingDown || !m_server || !model || !m_server->rootContainer())
        return;

    const auto &raw = model->surfaces();
    if (m_blockCount > 0 || m_inRefreshAll || m_inApply) {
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
    if (m_shuttingDown || !m_server || !m_server->rootContainer())
        return;
    if (m_blockCount > 0 || m_inRefreshAll || m_inApply) {
        m_pendingRefreshAll = true;
        m_pendingSurfaces.clear();
        return;
    }

    bool overflowed = false;
    {
        m_inRefreshAll = true;
        [[maybe_unused]] auto resetInRefresh = qScopeGuard([this] {
            m_inRefreshAll = false;
        });

        constexpr int MaxReenterPasses = 8;
        int pass = 0;
        do {
            if (pass >= MaxReenterPasses) {
                // Keep m_pendingRefreshAll set: dropping it would leave
                // hiddenByWorkspace / hiddenByLockScreen / inputAllowed stuck in
                // an intermediate state (window permanently invisible, or still
                // accepting input after locking). The queued retry re-drives it.
                qCWarning(lcTlCore)
                    << "SurfacePolicyCoordinator::refreshAll: exceeded maximum re-entrant passes ("
                    << MaxReenterPasses << "); deferring pending refresh";
                overflowed = true;
                break;
            }
            ++pass;
            m_pendingRefreshAll = false;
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
        } while (!m_shuttingDown && m_blockCount == 0 && m_pendingRefreshAll);
    }

    if (m_shuttingDown)
        return;

    if (overflowed) {
        scheduleOverflowRetry();
        return;
    }

    if (m_blockCount == 0 && (m_pendingRefreshAll || !m_pendingSurfaces.isEmpty()))
        drainPendingRefreshes();
}

void SurfacePolicyCoordinator::scheduleOverflowRetry()
{
    if (m_shuttingDown || m_pendingOverflowRetry)
        return;
    m_pendingOverflowRetry = true;
    QMetaObject::invokeMethod(this,
                              &SurfacePolicyCoordinator::flushDeferredRefreshes,
                              Qt::QueuedConnection);
}

void SurfacePolicyCoordinator::flushDeferredRefreshes()
{
    m_pendingOverflowRetry = false;
    if (m_shuttingDown)
        return;
    if (m_pendingRefreshAll) {
        refreshAll();
        return;
    }
    drainPendingRefreshes();
}

bool SurfacePolicyCoordinator::canActivateSurface(const SurfaceWrapper *surface) const
{
    if (!surface)
        return true;
    if (m_shuttingDown || !m_server)
        return false;
    return computeSurfaceActivationAllowed(makeInputInputs(surface, m_server));
}
