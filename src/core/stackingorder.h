// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>

// Explicit visual band of a surface. Values are ordered: a higher value paints
// above every lower one, regardless of which QtQuick parent hosts the item.
// Stage 1 has no flattening yet, so stackingLocalZ() keeps the per-container
// QtQuick z values identical to the old ContainerZOrder/role scheme.
enum class StackingLayer : int
{
    Unset = -1,
    Background = 0,
    BackgroundDesktop,
    Bottom,
    NormalAlwaysOnBottom,
    Normal,
    NormalAlwaysOnTop,
    NormalOverlay,
    LayerTopLaunchpad,
    LayerTop,
    LayerOverlay,
    Popup,
    Capture,
    LockScreen,
    SnapMask,
    PrivilegedOverlay,
};

// QtQuick z to apply inside the owning container for a layer. Values preserve
// the pre-existing per-container z (normal 0/1/2/3, below -1, desktop 1,
// launchpad -1, popup 5).
inline int stackingLocalZ(StackingLayer layer)
{
    switch (layer) {
    case StackingLayer::BackgroundDesktop:
        return 1;
    case StackingLayer::NormalAlwaysOnBottom:
    case StackingLayer::LayerTopLaunchpad:
        return -1;
    case StackingLayer::NormalAlwaysOnTop:
        return 1;
    case StackingLayer::NormalOverlay:
        return 2;
    case StackingLayer::PrivilegedOverlay:
        return 3;
    case StackingLayer::Popup:
        return 5;
    default:
        return 0;
    }
}

// Ordered stacking table shared by every top-level surface. Operations are
// expressed in terms of layers, so a raise/lower only moves a surface inside
// its own band; cross-band requests are no-ops.
//
// Besides the linear order it remembers parent/child links (popups and X11
// transient windows) so raising a parent keeps its children immediately above.
class StackingOrder
{
public:
    struct Entry
    {
        QPointer<QObject> item;
        StackingLayer layer = StackingLayer::Normal;
    };

    void insert(QObject *item, StackingLayer layer, QObject *parent = nullptr);
    void remove(QObject *item);
    void clear();

    bool contains(QObject *item) const;
    StackingLayer layer(QObject *item) const;
    void setLayer(QObject *item, StackingLayer layer);
    void setParent(QObject *item, QObject *parent);

    void raise(QObject *item);
    void lower(QObject *item);
    // Move a child to the top/bottom of its parent's direct-children group
    // (stackToLast/stackToFirst on a transient window).
    void raiseChild(QObject *item);
    void lowerChild(QObject *item);
    // Return false when the two items live in different layers: a lower-band
    // item can never be placed above a higher-band one.
    bool insertAbove(QObject *item, QObject *sibling);
    bool insertBelow(QObject *item, QObject *sibling);

    const QList<Entry> &entries() const { return m_entries; }
    int indexOf(const QObject *item) const;
    QList<QObject *> ordered() const;
    QList<QObject *> orderedInLayer(StackingLayer layer) const;
    void prune();

    static int rank(StackingLayer layer) { return static_cast<int>(layer); }

private:
    int layerEndInsertIndex(StackingLayer layer) const;
    int layerBeginInsertIndex(StackingLayer layer) const;
    int childrenGroupEndIndex(QObject *parent) const;
    bool isDirectChild(QObject *item, QObject *parent) const;
    void hoistChildrenAfter(QObject *item);
    void resetParentOf(QObject *item);
    void pruneParents();

    QList<Entry> m_entries;
    QHash<QObject *, QPointer<QObject>> m_parents;
};
