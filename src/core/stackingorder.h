// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>

#include <cstdint>
#include <functional>

// Explicit visual band of a surface. The enum values are the global step-based
// QtQuick z (band * 100) so a higher band always paints above every lower one,
// regardless of which item hosts it. Same-band auxiliary items use the band z
// plus a small sub-slot offset (Capture mask, LockScreen login view).
enum class StackingLayer : int
{
    Unset = -1,
    Background = 0,
    BackgroundDesktop = 100,
    Bottom = 200,
    NormalAlwaysOnBottom = 300,
    Normal = 400,
    NormalAlwaysOnTop = 500,
    NormalOverlay = 600,
    DesktopUi = 700,
    LayerTopLaunchpad = 800,
    LayerTop = 900,
    LayerOverlay = 1000,
    Popup = 1100,
    Capture = 1200,
    LockScreen = 1300,
    GlobalOverlay = 1400,
    SnapMask = 1500,
    PrivilegedOverlay = 1600,
};

// Sub-slot offsets inside a band.
inline constexpr int CaptureMaskZOffset = 10;
inline constexpr int LockScreenLoginViewZOffset = 10;
inline constexpr int DockPreviewZOffset = 10;
inline constexpr int LayerTopMenuBarZOffset = 10;

// Global QtQuick z for a layer, optionally shifted into a band sub-slot.
inline int stackingZ(StackingLayer layer, int subOffset = 0)
{
    if (layer == StackingLayer::Unset)
        return 0;
    return static_cast<int>(layer) + subOffset;
}

inline int stackingRank(StackingLayer layer)
{
    return static_cast<int>(layer);
}

inline const char *stackingLayerName(StackingLayer layer)
{
    switch (layer) {
    case StackingLayer::Unset:
        return "unset";
    case StackingLayer::Background:
        return "background";
    case StackingLayer::BackgroundDesktop:
        return "backgroundDesktop";
    case StackingLayer::Bottom:
        return "bottom";
    case StackingLayer::NormalAlwaysOnBottom:
        return "normalAlwaysOnBottom";
    case StackingLayer::Normal:
        return "normal";
    case StackingLayer::NormalAlwaysOnTop:
        return "normalAlwaysOnTop";
    case StackingLayer::NormalOverlay:
        return "normalOverlay";
    case StackingLayer::DesktopUi:
        return "desktopUi";
    case StackingLayer::LayerTopLaunchpad:
        return "layerTopLaunchpad";
    case StackingLayer::LayerTop:
        return "layerTop";
    case StackingLayer::LayerOverlay:
        return "layerOverlay";
    case StackingLayer::Popup:
        return "popup";
    case StackingLayer::Capture:
        return "capture";
    case StackingLayer::LockScreen:
        return "lockScreen";
    case StackingLayer::GlobalOverlay:
        return "globalOverlay";
    case StackingLayer::SnapMask:
        return "snapMask";
    case StackingLayer::PrivilegedOverlay:
        return "privilegedOverlay";
    }
    return "unknown";
}

// Orthogonal inputs of SurfaceWrapper::stackingLayer(). Kept as a plain value
// struct so the derivation is a pure function and can be unit tested.
struct StackingLayerInputs
{
    StackingLayer base = StackingLayer::Normal;
    StackingLayer parent = StackingLayer::Unset;
    bool isDesktop = false;
    bool isLaunchpad = false;
    bool privilegedOverlay = false;
    bool snapMask = false;
    bool captureMask = false;
    bool imCandidatePanel = false;
    bool overlayRole = false;
    bool alwaysOnTop = false;
    bool alwaysOnBottom = false;
    bool parentOverlayRole = false;
    bool parentPrivilegedOverlayRole = false;
};

// Derive the effective band from orthogonal state. Temporary scene overrides
// win in the priority order PrivilegedOverlay > SnapMask > Capture >
// IMCandidatePanel, then popup inherits max(Popup, parent), then the role
// modifiers apply to normal surfaces, then the source base wins.
inline StackingLayer deriveStackingLayer(const StackingLayerInputs &in)
{
    if (in.privilegedOverlay)
        return StackingLayer::PrivilegedOverlay;
    if (in.snapMask)
        return StackingLayer::SnapMask;
    if (in.captureMask)
        return StackingLayer::Capture;
    if (in.imCandidatePanel) {
        StackingLayer layer = StackingLayer::Popup;
        if (in.parent != StackingLayer::Unset
            && stackingRank(in.parent) > stackingRank(layer)) {
            layer = in.parent;
        }
        return layer;
    }

    if (in.base == StackingLayer::Popup) {
        if (in.parent != StackingLayer::Unset
            && stackingRank(in.parent) > stackingRank(StackingLayer::Popup)) {
            return in.parent;
        }
        return StackingLayer::Popup;
    }

    if (in.base == StackingLayer::Background && in.isDesktop)
        return StackingLayer::BackgroundDesktop;
    if (in.base == StackingLayer::LayerTop && in.isLaunchpad)
        return StackingLayer::LayerTopLaunchpad;

    if (in.base == StackingLayer::Normal) {
        // Parent role is inherited only while the child itself is Normal.
        if (!in.overlayRole && !in.alwaysOnTop && !in.alwaysOnBottom) {
            if (in.parentPrivilegedOverlayRole)
                return StackingLayer::PrivilegedOverlay;
            if (in.parentOverlayRole)
                return StackingLayer::NormalOverlay;
        }
        if (in.overlayRole)
            return StackingLayer::NormalOverlay;
        if (in.alwaysOnTop)
            return StackingLayer::NormalAlwaysOnTop;
        if (in.alwaysOnBottom)
            return StackingLayer::NormalAlwaysOnBottom;
    }
    return in.base;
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
    QObject *parentOf(const QObject *item) const;
    bool isDirectChild(QObject *item, QObject *parent) const;
    bool isDescendantOf(QObject *item, QObject *ancestor) const;
    // Number of direct children registered for `item` (diagnostics/tests).
    int directChildCount(const QObject *item) const;
    QObject *sameLayerGroupRoot(QObject *item) const;
    QList<QObject *> ordered() const;
    QList<QObject *> orderedInLayer(StackingLayer layer) const;
    void prune();

    static int rank(StackingLayer layer) { return stackingRank(layer); }

private:
    int layerEndInsertIndex(StackingLayer layer) const;
    int layerBeginInsertIndex(StackingLayer layer) const;
    int childrenGroupEndIndex(QObject *parent) const;
    void hoistChildrenAfter(QObject *item);
    void hoistParentGroupOf(QObject *item);
    // Detach only `item` from its own parent link.
    void detachOwnParent(QObject *item);
    // Drop every link whose parent is `item`; its children become independent.
    void clearChildLinks(QObject *item);
    void recordPendingParentKey(QObject *item);
    void untrackPendingParentKey(QObject *item);
    void pruneParents();
    // Rebuild the position index after a structural change.
    void reindex();

    struct PendingParentKey
    {
        QObject *item = nullptr;
        QPointer<QObject> guard;
    };

    QList<Entry> m_entries;
    QHash<QObject *, QPointer<QObject>> m_parents;
    // Keys of m_parents inserted before the item entered m_entries (setParent()
    // on an unregistered item). prune() watches their guards so a destroyed
    // pending key cannot leave a dangling parent link behind.
    QList<PendingParentKey> m_pendingParentKeys;
    // Positions of live entries in m_entries, kept in sync by reindex().
    QHash<const QObject *, int> m_index;
    // Number of registered direct children per parent; lets childless items
    // skip the childrenGroupEndIndex()/hoistChildrenAfter() scans. Rebuilt
    // lazily after any parent-link change so raw-pointer keys can never go
    // stale across object destruction and address reuse.
    mutable QHash<const QObject *, int> m_childCount;
    mutable bool m_childCountDirty = true;
    void markChildCountDirty() const { m_childCountDirty = true; }
    void ensureChildCount() const;
};

enum class StackingDirtyReason
{
    LayerChanged,
    OrderChanged,
    ParentChanged,
    SurfaceAdded,
    SurfaceRemoved,
};

// Nested RAII-friendly transaction state machine that coalesces dirty stacking
// bands and flushes synchronously when the outermost block closes.
class StackingUpdateTransaction
{
public:
    using FlushCallback = std::function<void(const QSet<StackingLayer> &dirtyBands, bool fullDirty)>;

    explicit StackingUpdateTransaction(FlushCallback callback = {});

    void setFlushCallback(FlushCallback callback);

    void begin();
    void end();

    bool isBlocked() const { return m_blockCount > 0; }
    bool isFlushing() const { return m_flushing; }
    int blockDepth() const { return m_blockCount; }
    bool hasPendingWork() const { return m_fullDirty || !m_dirtyBands.isEmpty(); }
    uint64_t flushCount() const { return m_flushCount; }

    void markBandDirty(StackingLayer layer);
    void markFullDirty();
    void flush();

private:
    FlushCallback m_flushCallback;
    QSet<StackingLayer> m_dirtyBands;
    int m_blockCount = 0;
    bool m_fullDirty = false;
    bool m_flushing = false;
    uint64_t m_flushCount = 0;
};
