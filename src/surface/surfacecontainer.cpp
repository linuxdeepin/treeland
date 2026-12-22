// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "surface/surfacecontainer.h"

#include "output/output.h"
#include "core/rootsurfacecontainer.h"
#include "core/waylandserver.h"
#include "common/treelandlogging.h"

SurfaceListModel::SurfaceListModel(QObject *parent)
    : ObjectListModel("surface", parent)
{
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
    Q_ASSERT(orderIndex >= 0);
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
        const auto orderIndex = root ? root->stackingOrder().indexOf(surface) : -1;
        Q_ASSERT(orderIndex >= 0);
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
    connect(parent, &SurfaceListModel::surfaceRemoved, this, [this](SurfaceWrapper *surface) {
        removeSurface(surface);
        m_properties.erase(surface);
    });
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

SurfaceContainer::SurfaceContainer(QQuickItem *parent)
    : QQuickItem(parent)
    , m_model(new SurfaceListModel(this))
{
}

SurfaceContainer::~SurfaceContainer()
{
    if (!m_model->surfaces().isEmpty()) {
        qCCritical(lcTlSurface)
            << "SurfaceContainer destroyed with surfaces still attached:" << m_model->surfaces();
    }
}

RootSurfaceContainer *SurfaceContainer::rootContainer() const
{
    return qobject_cast<RootSurfaceContainer *>(const_cast<SurfaceContainer *>(this));
}

void SurfaceContainer::setQmlEngine(QQmlEngine *engine)
{
    const auto *context = engine->contextForObject(this);
    if (!context) {
        engine->setContextForObject(this, engine->rootContext());
    }
}

void SurfaceContainer::addSurface(SurfaceWrapper *surface)
{
    if (m_model->hasSurface(surface))
        return;
    m_model->addSurface(surface);
    Q_EMIT surfaceAdded(surface);
}

void SurfaceContainer::removeSurface(SurfaceWrapper *surface)
{
    if (!m_model->hasSurface(surface))
        return;
    m_model->removeSurface(surface);
    Q_EMIT surfaceRemoved(surface);
}

void SurfaceContainer::addOutput(Output *output)
{
    Q_UNUSED(output)
}

void SurfaceContainer::removeOutput(Output *output)
{
    Q_UNUSED(output)
}

void SurfaceContainer::ensureQmlContext()
{
    if (QQmlEngine *engine = qmlEngine(parentItem()))
        setQmlEngine(engine);
}

