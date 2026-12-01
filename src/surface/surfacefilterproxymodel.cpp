// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "surfacefilterproxymodel.h"
#include "workspace/workspacemodel.h"
#include "output/output.h"
#include "surface/surfacewrapper.h"

#include <utility>

SurfaceFilterProxyModel::SurfaceFilterProxyModel(QObject *parent)
    : QSortFilterProxyModel(parent)
{
    // A window mapped while the switcher is open must not cover it; the filter already
    // restricts the rows to the switching output.
    connect(this, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex &, int first, int last) {
        if (!m_surfacesHidden)
            return;

        for (int row = first; row <= last; ++row)
            hideSurface(surfaceAt(row));
    });
}

void SurfaceFilterProxyModel::setFilterAppId(const QString &appid)
{
    if (m_filterAppId == appid)
        return;

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    m_filterAppId = appid;
    endFilterChange();
#else
    m_filterAppId = appid;
    invalidateFilter();
#endif
}

QVariantList SurfaceFilterProxyModel::surfaceSnapshot() const
{
    QVariantList surfaces;
    surfaces.reserve(rowCount());

    for (int row = 0; row < rowCount(); ++row) {
        surfaces.append(data(index(row, 0), Qt::DisplayRole));
    }

    return surfaces;
}

void SurfaceFilterProxyModel::setFilterOutput(Output *output)
{
    if (m_filterOutput == output)
        return;

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    m_filterOutput = output;
    endFilterChange();
#else
    m_filterOutput = output;
    invalidateFilter();
#endif
}

void SurfaceFilterProxyModel::setSurfacesHidden(bool hidden)
{
    m_surfacesHidden = hidden;

    if (hidden) {
        for (int row = 0; row < rowCount(); ++row)
            hideSurface(surfaceAt(row));
        return;
    }

    // The filter may have changed since the surfaces were hidden (same-application
    // switching narrows it), so restore the remembered set instead of the current rows.
    for (const auto &surface : std::as_const(m_hiddenSurfaces)) {
        if (surface)
            surface->setOpacity(1.0);
    }
    m_hiddenSurfaces.clear();
}

SurfaceWrapper *SurfaceFilterProxyModel::surfaceAt(int row) const
{
    return data(index(row, 0)).value<SurfaceWrapper *>();
}

void SurfaceFilterProxyModel::hideSurface(SurfaceWrapper *surface)
{
    if (!surface)
        return;

    surface->setOpacity(0.0);
    if (!m_hiddenSurfaces.contains(surface))
        m_hiddenSurfaces.append(surface);
}

int SurfaceFilterProxyModel::activeIndex()
{
    return m_activeIndex;
}

void SurfaceFilterProxyModel::setActiveIndex(int index)
{
    if (m_activeIndex != index) {
        m_activeIndex = index;
        Q_EMIT activeIndexChanged();
    }
}

bool SurfaceFilterProxyModel::filterAcceptsRow(int source_row,
                                               const QModelIndex &source_parent) const
{
    QModelIndex index = sourceModel()->index(source_row, 0, source_parent);
    SurfaceWrapper *surface = sourceModel()->data(index).value<SurfaceWrapper *>();

    if (!surface || surface->skipSwitcher()) {
        return false;
    }

    if (m_filterOutput && surface->ownsOutput() != m_filterOutput) {
        return false;
    }

    if (m_filterAppId.isEmpty()) {
        return true;
    }

    return surface->appId() == m_filterAppId;
}


bool SurfaceFilterProxyModel::lessThan(const QModelIndex &source_left,
                                       const QModelIndex &source_right) const
{
    WorkspaceModel *model = dynamic_cast<WorkspaceModel *>(sourceModel());
    SurfaceWrapper *left = sourceModel()->data(source_left).value<SurfaceWrapper *>();
    SurfaceWrapper *right = sourceModel()->data(source_right).value<SurfaceWrapper *>();

    if (model && left && right) {
        if (model->laterActiveThan(left, right))
            return true;
        else
            return false;
    }

    return QSortFilterProxyModel::lessThan(source_left, source_right);
}
