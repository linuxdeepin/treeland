// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "workspacemodel.h"
#include "workspace.h"

#include "core/surfacepolicycoordinator.h"
#include "core/waylandserver.h"
#include "surface/surfacewrapper.h"

WorkspaceModel::WorkspaceModel(QObject *parent,
                               int id,
                               std::forward_list<SurfaceWrapper *> activedSurfaceHistory)
    : SurfaceListModel(parent)
    , m_id(id)
    , m_activedSurfaceHistory(activedSurfaceHistory)
{
}

QString WorkspaceModel::name() const
{
    return m_name;
}

void WorkspaceModel::setName(const QString &newName)
{
    if (m_name == newName)
        return;
    m_name = newName;
    Q_EMIT nameChanged();
}

int WorkspaceModel::id() const
{
    return m_id;
}

bool WorkspaceModel::visible() const
{
    return m_visible;
}

void WorkspaceModel::setVisible(bool visible)
{
    if (m_visible == visible)
        return;
    m_visible = visible;
    if (auto *server = WaylandServer::instance(); server && server->policyCoordinator()) {
        server->policyCoordinator()->refreshWorkspaceModel(this);
    } else {
        for (auto surface : std::as_const(surfaces()))
            surface->setHideByWorkspace(!visible);
    }
    Q_EMIT visibleChanged();
}

bool WorkspaceModel::opaque() const
{
    return m_opaque;
}

void WorkspaceModel::setOpaque(bool opaque)
{
    if (m_opaque == opaque)
        return;
    m_opaque = opaque;
    for (auto surface : std::as_const(surfaces()))
        surface->setOpacity(opaque ? 1.0 : 0.0);
    Q_EMIT opaqueChanged();
}

void WorkspaceModel::addSurface(SurfaceWrapper *surface)
{
    SurfaceListModel::addSurface(surface);
    surface->setWorkspaceId(m_id);
    if (!m_opaque)
        surface->setOpacity(0.0);
    if (auto *server = WaylandServer::instance(); server && server->policyCoordinator())
        server->policyCoordinator()->refreshSurface(surface);
    else
        surface->setHideByWorkspace(!m_visible);
}

void WorkspaceModel::removeSurface(SurfaceWrapper *surface)
{
    surface->disconnect(this);
    SurfaceListModel::removeSurface(surface);
    surface->setWorkspaceId(-1);
    if (auto *server = WaylandServer::instance(); server && server->policyCoordinator())
        server->policyCoordinator()->refreshSurface(surface);
    else
        surface->setHideByWorkspace(false);
    m_activedSurfaceHistory.remove(surface);
}

SurfaceWrapper *WorkspaceModel::latestActiveSurface() const
{
    if (m_activedSurfaceHistory.empty())
        return nullptr;
    return m_activedSurfaceHistory.front();
}

SurfaceWrapper *WorkspaceModel::activePenultimateWindow() const
{
    if (m_activedSurfaceHistory.empty())
        return nullptr;

    auto first = m_activedSurfaceHistory.begin();
    auto second = std::next(first);
    if (second == m_activedSurfaceHistory.end()) {
        return nullptr;
    }

    return *second;
}

SurfaceWrapper *WorkspaceModel::latestActiveSurfaceOfApp(const QString &appId,
                                                        SurfaceWrapper *exclude) const
{
    // An empty appId means "unknown" (an X11 window without WM_CLASS, or a client
    // that has not set app_id yet), not one shared app: two such windows are
    // unrelated, so there is no sibling to place next to.
    if (appId.isEmpty())
        return nullptr;

    for (auto *s : m_activedSurfaceHistory) {
        if (s == exclude)
            continue;
        if (s->isMinimized())
            continue;
        if (s->appId() == appId)
            return s;
    }
    return nullptr;
}

SurfaceWrapper *WorkspaceModel::findNextActivedSurface() const
{
    auto it = m_activedSurfaceHistory.begin();
    if (it == m_activedSurfaceHistory.end() || ++it == m_activedSurfaceHistory.end())
        return nullptr;
    return *it;
}

void WorkspaceModel::pushActivedSurface(SurfaceWrapper *surface)
{
    m_activedSurfaceHistory.remove(surface);
    m_activedSurfaceHistory.push_front(surface);
}

bool WorkspaceModel::removeActivedSurface(SurfaceWrapper *surface)
{
    const auto sizeBefore = std::distance(m_activedSurfaceHistory.begin(),
                                          m_activedSurfaceHistory.end());
    m_activedSurfaceHistory.remove(surface);
    const auto sizeAfter = std::distance(m_activedSurfaceHistory.begin(),
                                         m_activedSurfaceHistory.end());
    return sizeBefore != sizeAfter;
}

void WorkspaceModel::clearActivedSurface()
{
    m_activedSurfaceHistory.clear();
}

int WorkspaceModel::activeHistoryIndex(SurfaceWrapper *surface) const
{
    auto it = std::find(m_activedSurfaceHistory.begin(), m_activedSurfaceHistory.end(), surface);
    return static_cast<int>(std::distance(m_activedSurfaceHistory.begin(), it));
}

bool WorkspaceModel::laterActiveThan(SurfaceWrapper *a, SurfaceWrapper *b)
{
    return activeHistoryIndex(a) < activeHistoryIndex(b);
}

Workspace *WorkspaceModel::workspaceManager() const
{
    return qobject_cast<Workspace *>(parent());
}

Placement::CascadeSequencer &WorkspaceModel::cascadeSequencer()
{
    return m_cascadeSequencer;
}
