// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "surface/surfacelistmodel.h"

#include "core/rootsurfacecontainer.h"
#include "core/waylandserver.h"

SurfaceListModel::SurfaceListModel(QObject *parent)
    : ObjectListModel("surface", parent)
{
    bindStackingOrderNotifier();
}

SurfaceListModel::~SurfaceListModel() = default;

void SurfaceListModel::addSurface(SurfaceWrapper *surface)
{
    if (!m_boundRoot)
        bindStackingOrderNotifier();
    if (addObject(surface))
        Q_EMIT surfaceAdded(surface);
}

void SurfaceListModel::bindStackingOrderNotifier()
{
    auto *root = qobject_cast<RootSurfaceContainer *>(parent());
    if (!root) {
        if (auto *server = WaylandServer::instance())
            root = server->rootSurfaceContainer();
    }
    if (!root || root == m_boundRoot)
        return;

    if (m_boundRoot) {
        disconnect(m_boundRoot, &RootSurfaceContainer::stackingOrderChanged,
                   this, &SurfaceListModel::notifyOrderIndexChanged);
    }
    m_boundRoot = root;
    connect(root, &RootSurfaceContainer::stackingOrderChanged,
            this, &SurfaceListModel::notifyOrderIndexChanged);
}

void SurfaceListModel::notifyOrderIndexChanged()
{
    if (m_objects.isEmpty())
        return;
    Q_EMIT dataChanged(index(0), index(m_objects.size() - 1), { Qt::InitialSortOrderRole });
}

QHash<int, QByteArray> SurfaceListModel::roleNames() const
{
    auto roleMap = ObjectListModel::roleNames();
    roleMap.insert(Qt::InitialSortOrderRole, "orderIndex");

    return roleMap;
}

QMap<int, QVariant> SurfaceListModel::itemData(const QModelIndex &index) const
{
    auto datas = ObjectListModel::itemData(index);
    if (datas.isEmpty())
        return datas;

    auto surface = surfaces().at(index.row());
    const auto *root = WaylandServer::instance()
        ? WaylandServer::instance()->rootSurfaceContainer()
        : nullptr;
    const auto orderIndex = root ? root->stackingOrder().indexOf(surface) : -1;
    datas.insert(Qt::InitialSortOrderRole, orderIndex);

    return datas;
}

QVariant SurfaceListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_objects.count())
        return {};

    if (role == Qt::InitialSortOrderRole) {
        auto surface = surfaces().at(index.row());
        const auto *root = WaylandServer::instance()
            ? WaylandServer::instance()->rootSurfaceContainer()
            : nullptr;
        // A wrapper only leaves the stacking table when it is removed or while
        // its close animation runs; report -1 instead of asserting so QML z
        // bindings keep working in that window.
        const auto orderIndex = root ? root->stackingOrder().indexOf(surface) : -1;
        return orderIndex;
    }

    return ObjectListModel::data(index, role);
}

SurfaceFilterModel::SurfaceFilterModel(SurfaceListModel *parent)
    : SurfaceListModel(parent)
{
    connect(parent,
            &SurfaceListModel::surfaceAdded,
            this,
            &SurfaceFilterModel::initForSourceSurface);
    connect(parent,
            &SurfaceListModel::surfaceRemoved,
            this,
            &SurfaceFilterModel::onSourceSurfaceRemoved);
}

void SurfaceFilterModel::onSourceSurfaceRemoved(SurfaceWrapper *surface)
{
    removeSurface(surface);
    // The binding captures `surface` by pointer, so it must not outlive the
    // entry here; the source model only emits surfaceRemoved for surfaces it
    // still owns.
    m_properties.erase(surface);
}

void SurfaceFilterModel::setFilter(std::function<bool(SurfaceWrapper *)> filter)
{
    m_filter = filter;
    m_properties.clear();

    for (auto surface : std::as_const(parent()->surfaces())) {
        initForSourceSurface(surface);
    }
}

void SurfaceFilterModel::initForSourceSurface(SurfaceWrapper *surface)
{
    if (m_filter) {
        makeBindingForSourceSurface(surface);
    }
    updateSurfaceVisibility(surface);
}

void SurfaceFilterModel::makeBindingForSourceSurface(SurfaceWrapper *surface)
{
    Property &p = m_properties[surface];

    if (!p.init) {
        p.init = true;
        p.notifier = p.prop.addNotifier([this, surface] {
            updateSurfaceVisibility(surface);
        });
    }

    p.setBinding([this, surface] {
        return m_filter(surface);
    });
}

void SurfaceFilterModel::updateSurfaceVisibility(SurfaceWrapper *surface)
{
    if (!m_filter) {
        if (hasSurface(surface))
            return;
        addSurface(surface);
        return;
    }

    Q_ASSERT(m_properties.contains(surface));
    Q_ASSERT(parent()->hasSurface(surface));
    const Property &p = m_properties.at(surface);
    Q_ASSERT(p.init);
    if (p.prop.value()) {
        addSurface(surface);
    } else {
        removeSurface(surface);
    }
}

