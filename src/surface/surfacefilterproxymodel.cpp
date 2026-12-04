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
}

void SurfaceFilterProxyModel::setSourceModel(QAbstractItemModel *model)
{
    if (m_sourceRowsInserted)
        disconnect(m_sourceRowsInserted);

    QSortFilterProxyModel::setSourceModel(model);

    if (model) {
        m_sourceRowsInserted = connect(model,
                                       &QAbstractItemModel::rowsInserted,
                                       this,
                                       &SurfaceFilterProxyModel::onSourceRowsInserted);
    }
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
    const bool scoped = output != nullptr;
    if (m_outputScoped == scoped && m_filterOutput == output)
        return;

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    m_outputScoped = scoped;
    m_filterOutput = output;
    endFilterChange();
#else
    m_outputScoped = scoped;
    m_filterOutput = output;
    invalidateFilter();
#endif

    if (!scoped)
        return;

    // The source model reports a surface changing outputs as ownsOutputChanged, not as a
    // data change, so the filter would keep it in the list of its previous output.
    auto *model = sourceModel();
    const int count = model ? model->rowCount() : 0;
    for (int row = 0; row < count; ++row) {
        if (auto *surface = sourceSurfaceAt(row)) {
            connect(surface,
                    &SurfaceWrapper::ownsOutputChanged,
                    this,
                    &SurfaceFilterProxyModel::onSurfaceOutputChanged,
                    Qt::UniqueConnection);
        }
    }
}

void SurfaceFilterProxyModel::onSurfaceOutputChanged()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    endFilterChange();
#else
    invalidateFilter();
#endif
}

void SurfaceFilterProxyModel::onSourceRowsInserted(const QModelIndex &parent, int first, int last)
{
    if (!m_surfacesHidden || parent.isValid())
        return;

    // A window mapped while the switcher is open must not cover it, whether or not the
    // app-id filter lists it.
    for (int row = first; row <= last; ++row) {
        auto *surface = sourceSurfaceAt(row);
        if (surface && surfaceBelongsToFilterOutput(surface))
            hideSurface(surface);
    }
}

void SurfaceFilterProxyModel::setSurfacesHidden(bool hidden)
{
    m_surfacesHidden = hidden;

    if (hidden) {
        // Hide every window on the switching output, not only the rows the app-id filter
        // accepts: a window the switcher does not list must not cover it either.
        auto *model = sourceModel();
        const int count = model ? model->rowCount() : 0;
        for (int row = 0; row < count; ++row) {
            auto *surface = sourceSurfaceAt(row);
            if (surface && surfaceBelongsToFilterOutput(surface))
                hideSurface(surface);
        }
        return;
    }

    // The filter may have changed since the surfaces were hidden (same-application
    // switching narrows it), so restore the remembered set instead of the current rows.
    for (const auto &entry : std::as_const(m_hiddenSurfaces)) {
        if (entry.first)
            entry.first->setOpacity(entry.second);
    }
    m_hiddenSurfaces.clear();
}

SurfaceWrapper *SurfaceFilterProxyModel::sourceSurfaceAt(int row) const
{
    auto *model = sourceModel();
    if (!model || row < 0 || row >= model->rowCount())
        return nullptr;

    return model->data(model->index(row, 0)).value<SurfaceWrapper *>();
}

SurfaceWrapper *SurfaceFilterProxyModel::surfaceAt(int row) const
{
    return data(index(row, 0)).value<SurfaceWrapper *>();
}

void SurfaceFilterProxyModel::hideSurface(SurfaceWrapper *surface)
{
    if (!surface)
        return;

    for (const auto &entry : std::as_const(m_hiddenSurfaces)) {
        if (entry.first == surface)
            return;
    }

    // Remember the opacity the surface had before the switcher hid it, so a window that
    // was fading or already transparent does not come back fully visible.
    m_hiddenSurfaces.append({ surface, surface->opacity() });
    surface->setOpacity(0.0);
}

bool SurfaceFilterProxyModel::surfaceBelongsToFilterOutput(SurfaceWrapper *surface) const
{
    return surface && (!m_outputScoped || surface->ownsOutput() == m_filterOutput);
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

int SurfaceFilterProxyModel::indexOf(SurfaceWrapper *surface) const
{
    if (!surface)
        return -1;

    for (int row = 0; row < rowCount(); ++row) {
        if (surfaceAt(row) == surface)
            return row;
    }

    return -1;
}

bool SurfaceFilterProxyModel::filterAcceptsRow(int source_row,
                                               const QModelIndex &source_parent) const
{
    QModelIndex index = sourceModel()->index(source_row, 0, source_parent);
    SurfaceWrapper *surface = sourceModel()->data(index).value<SurfaceWrapper *>();

    if (!surface || surface->skipSwitcher()) {
        return false;
    }

    if (!surfaceBelongsToFilterOutput(surface)) {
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
