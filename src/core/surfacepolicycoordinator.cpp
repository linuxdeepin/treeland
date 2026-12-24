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
    if (--m_blockCount == 0 && !m_shuttingDown && !m_inRefreshAll)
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
    if (m_shuttingDown || m_blockCount > 0 || m_inRefreshAll || !m_server || !m_server->rootContainer())
        return;
    if (m_pendingRefreshAll) {
        m_pendingRefreshAll = false;
        m_pendingSurfaces.clear();
        refreshAll();
        return;
    }
    if (m_pendingSurfaces.isEmpty())
        return;

    const auto pending = std::exchange(m_pendingSurfaces, {});
    RootSurfaceContainer::StackingUpdateBlocker blocker(m_server->rootContainer());
    for (const auto &guard : pending) {
        if (SurfaceWrapper *surface = guard.data())
            applyRefreshSurface(surface);
    }
}

void SurfacePolicyCoordinator::refreshSurface(SurfaceWrapper *surface)
{
    if (m_shuttingDown || !m_server || !surface || surface->isAboutToRemove())
        return;
    if (m_blockCount > 0 || m_inRefreshAll) {
        queuePendingSurface(surface);
        return;
    }
    applyRefreshSurface(surface);
}

void SurfacePolicyCoordinator::applyRefreshSurface(SurfaceWrapper *surface)
{
    if (m_shuttingDown || !m_server || !surface || surface->isAboutToRemove())
        return;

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
    if (m_blockCount > 0 || m_inRefreshAll) {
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
}

void SurfacePolicyCoordinator::refreshAll()
{
    if (m_shuttingDown || !m_server || !m_server->rootContainer())
        return;
    if (m_blockCount > 0 || m_inRefreshAll) {
        m_pendingRefreshAll = true;
        m_pendingSurfaces.clear();
        return;
    }

    {
        m_inRefreshAll = true;
        [[maybe_unused]] auto resetInRefresh = qScopeGuard([this] {
            m_inRefreshAll = false;
        });

        constexpr int MaxReenterPasses = 8;
        int pass = 0;
        do {
            if (pass >= MaxReenterPasses) {
                qCWarning(lcTlCore)
                    << "SurfacePolicyCoordinator::refreshAll: exceeded maximum re-entrant passes ("
                    << MaxReenterPasses << "); dropping pending refresh";
                m_pendingRefreshAll = false;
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

    if (!m_shuttingDown && m_blockCount == 0 && (m_pendingRefreshAll || !m_pendingSurfaces.isEmpty()))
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
