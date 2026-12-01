// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QList>
#include <QMetaObject>
#include <QPair>
#include <QPointer>
#include <QSortFilterProxyModel>

class Output;
class SurfaceWrapper;

class SurfaceFilterProxyModel : public QSortFilterProxyModel
{
    Q_OBJECT
    Q_PROPERTY(int activeIndex READ activeIndex WRITE setActiveIndex NOTIFY activeIndexChanged FINAL)

public:
    explicit SurfaceFilterProxyModel(QObject *parent = nullptr);

    Q_INVOKABLE void setFilterAppId(const QString &appid);
    Q_INVOKABLE QVariantList surfaceSnapshot() const;
    // Hides or restores the surfaces of this list. Used by the task switcher instead of
    // the workspace-wide opaque flag when only one output takes part in the switch, so
    // windows on the other outputs keep showing. Every window on the switching output is
    // hidden, including the ones the app-id filter keeps out of the list; restoring
    // covers exactly the surfaces that were hidden, whatever the filter accepts then.
    Q_INVOKABLE void setSurfacesHidden(bool hidden);

    // Restricts the list to the windows owned by `output`; nullptr lists every window.
    void setFilterOutput(Output *output);

    int activeIndex();
    void setActiveIndex(int index);

    // Row of `surface` in this list, or -1 when the filter keeps it out. The activation
    // history indexes the source model, so the switcher needs the row after filtering.
    int indexOf(SurfaceWrapper *surface) const;

    void setSourceModel(QAbstractItemModel *model) override;

Q_SIGNALS:
    void activeIndexChanged();

protected:
    bool filterAcceptsRow(int source_row, const QModelIndex &source_parent) const override;
    bool lessThan(const QModelIndex &source_left, const QModelIndex &source_right) const override;

private:
    void onSourceRowsInserted(const QModelIndex &parent, int first, int last);
    void onSurfaceOutputChanged();
    SurfaceWrapper *sourceSurfaceAt(int row) const;
    SurfaceWrapper *surfaceAt(int row) const;
    void hideSurface(SurfaceWrapper *surface);
    bool surfaceBelongsToFilterOutput(SurfaceWrapper *surface) const;

    QString m_filterAppId;
    QPointer<Output> m_filterOutput;
    // Set while setFilterOutput() restricts the list. A destroyed output clears
    // m_filterOutput, and a null pointer must not read as "every output".
    bool m_outputScoped = false;
    // Surface and the opacity it had before the switcher hid it.
    QList<QPair<QPointer<SurfaceWrapper>, qreal>> m_hiddenSurfaces;
    bool m_surfacesHidden = false;
    QMetaObject::Connection m_sourceRowsInserted;
    mutable int m_activeIndex = -1;
};
