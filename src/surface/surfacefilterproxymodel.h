// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QList>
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
    // windows on the other outputs keep showing. Restoring covers exactly the surfaces
    // that were hidden, whatever the filter accepts at that moment.
    Q_INVOKABLE void setSurfacesHidden(bool hidden);

    // Restricts the list to the windows owned by `output`; nullptr lists every window.
    void setFilterOutput(Output *output);

    int activeIndex();
    void setActiveIndex(int index);

Q_SIGNALS:
    void activeIndexChanged();

protected:
    bool filterAcceptsRow(int source_row, const QModelIndex &source_parent) const override;
    bool lessThan(const QModelIndex &source_left, const QModelIndex &source_right) const override;

private:
    SurfaceWrapper *surfaceAt(int row) const;
    void hideSurface(SurfaceWrapper *surface);

    QString m_filterAppId;
    QPointer<Output> m_filterOutput;
    QList<QPointer<SurfaceWrapper>> m_hiddenSurfaces;
    bool m_surfacesHidden = false;
    mutable int m_activeIndex = -1;
};
