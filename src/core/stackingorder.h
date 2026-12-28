// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>

#include <array>
#include <cstdint>
#include <functional>
#include <utility>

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
// Lock surface wrappers sit below the lock-screen root UI host, which shares the
// LockScreen band. syncStackingBand() only reorders wrappers, so two items at
// the same z would otherwise fall back to childItems() insertion order, which
// nothing guarantees: the host is created with the LockScreen object, the
// wrapper later from onLockSurfaceAdded().
inline constexpr int LockScreenSurfaceZOffset = -10;

// Global QtQuick z for a layer, optionally shifted into a band sub-slot.
inline int stackingZ(StackingLayer layer, int subOffset = 0)
{
    if (layer == StackingLayer::Unset)
        return 0;
    return static_cast<int>(layer) + subOffset;
}

inline constexpr int stackingRank(StackingLayer layer)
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
// Internally, requested order (StackingBaseOrder) and declarative parent links
// (StackingConstraints) are stored separately, and the final linear order is
// derived lazily by computeDerivedStackingOrder() (per-band forest pre-order).
inline constexpr std::array<StackingLayer, 17> kAllStackingLayers = {
    StackingLayer::Background,
    StackingLayer::BackgroundDesktop,
    StackingLayer::Bottom,
    StackingLayer::NormalAlwaysOnBottom,
    StackingLayer::Normal,
    StackingLayer::NormalAlwaysOnTop,
    StackingLayer::NormalOverlay,
    StackingLayer::DesktopUi,
    StackingLayer::LayerTopLaunchpad,
    StackingLayer::LayerTop,
    StackingLayer::LayerOverlay,
    StackingLayer::Popup,
    StackingLayer::Capture,
    StackingLayer::LockScreen,
    StackingLayer::GlobalOverlay,
    StackingLayer::SnapMask,
    StackingLayer::PrivilegedOverlay,
};

inline constexpr bool stackingLayerTableIsValid()
{
    for (std::size_t i = 0; i < kAllStackingLayers.size(); ++i) {
        // The table must be strictly ordered by the step-based enum value.
        if (stackingRank(kAllStackingLayers[i]) != static_cast<int>(i) * 100)
            return false;
        for (std::size_t j = i + 1; j < kAllStackingLayers.size(); ++j) {
            if (kAllStackingLayers[i] == kAllStackingLayers[j])
                return false;
        }
    }
    return true;
}

static_assert(stackingLayerTableIsValid(), "kAllStackingLayers must be unique and ordered by stackingRank");
static_assert(kAllStackingLayers.size()
                  == static_cast<std::size_t>(static_cast<int>(StackingLayer::PrivilegedOverlay) / 100 + 1),
              "kAllStackingLayers must cover every StackingLayer value");

// Derive the dense index from kAllStackingLayers so the enumeration order and
// per-band bucket index cannot drift apart.
inline constexpr int stackingLayerIndex(StackingLayer layer)
{
    // stackingLayerTableIsValid() static_asserts that kAllStackingLayers[i] has
    // rank i * 100, so the dense index is rank / 100 and no lookup is needed.
    if (layer == StackingLayer::Unset)
        return -1;
    const int rank = stackingRank(layer);
    if (rank < 0 || rank % 100 != 0)
        return -1;
    const int index = rank / 100;
    return index < static_cast<int>(kAllStackingLayers.size()) ? index : -1;
}

struct StackingEntry
{
    QPointer<QObject> item;
    StackingLayer layer = StackingLayer::Normal;
};

// Per-band requested stacking order (bottom to top) before parent/child
// grouping constraints are expanded.
class StackingBaseOrder
{
public:
    static constexpr int BandCount = static_cast<int>(kAllStackingLayers.size());

    void insert(QObject *item, StackingLayer layer);
    void remove(QObject *item);
    void clear();

    bool contains(const QObject *item) const;
    StackingLayer layer(const QObject *item) const;
    void setLayer(QObject *item, StackingLayer newLayer);

    void raise(QObject *item);
    void lower(QObject *item);
    bool moveAfter(QObject *item, QObject *target);
    bool moveBefore(QObject *item, QObject *target);

    const QList<QPointer<QObject>> &bucket(StackingLayer layer) const;
    bool prune();

private:
    struct LayerRecord
    {
        QPointer<QObject> guard;
        StackingLayer layer = StackingLayer::Unset;
    };

    std::array<QList<QPointer<QObject>>, BandCount> m_buckets;
    QHash<const QObject *, LayerRecord> m_layers;
};

// Declarative parent < child constraints. Links registered before either side
// enters StackingBaseOrder are kept safely with QPointer guards and take effect
// once both sides are inserted; prune() drops links to destroyed objects.
class StackingConstraints
{
public:
    bool setParent(QObject *child, QObject *parent);
    bool clearParent(QObject *child);
    bool clearChildrenOf(QObject *parent);
    void clear();

    QObject *parentOf(const QObject *child) const;
    bool isDirectChild(const QObject *item, const QObject *parent) const;
    bool isDescendantOf(const QObject *item, const QObject *ancestor) const;
    int directChildCount(const QObject *parent, const StackingBaseOrder &base) const;
    // Upper bound for walking the parent chain; also used as the cycle guard in
    // StackingOrder::sameLayerGroupRoot(). Includes links to destroyed objects
    // until prune() runs, so it also bounds the dead-link accumulation.
    int linkCount() const { return static_cast<int>(m_links.size()); }
    bool prune();

private:
    struct Link
    {
        QPointer<QObject> child;
        QPointer<QObject> parent;
    };

    QHash<const QObject *, Link> m_links;
};

struct LowerBandParentInversion
{
    QObject *child = nullptr;
    StackingLayer childLayer = StackingLayer::Unset;
    QObject *parent = nullptr;
    StackingLayer parentLayer = StackingLayer::Unset;
};

// Pure derivation: emit bands in ascending order and perform a pre-order
// traversal of each band's parent/child forest following base order.
QList<StackingEntry> computeDerivedStackingOrder(
    const StackingBaseOrder &base,
    const StackingConstraints &constraints,
    QList<LowerBandParentInversion> *inversionsOut = nullptr);

class StackingOrder
{
public:
    using Entry = StackingEntry;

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
    // (stackToLast/stackToFirst on a transient window). Falls back to
    // raise()/lower() in the child's own band when unparented or cross-band.
    void raiseChild(QObject *item);
    void lowerChild(QObject *item);
    // Return false when the two items live in different layers: a lower-band
    // item can never be placed above a higher-band one.
    bool insertAbove(QObject *item, QObject *sibling);
    bool insertBelow(QObject *item, QObject *sibling);

    const QList<Entry> &entries() const;
    int indexOf(const QObject *item) const;
    QObject *parentOf(const QObject *item) const;
    bool isDirectChild(const QObject *item, const QObject *parent) const;
    bool isDescendantOf(const QObject *item, const QObject *ancestor) const;
    // Number of direct children registered for `item` (diagnostics/tests).
    int directChildCount(const QObject *item) const;
    QObject *sameLayerGroupRoot(QObject *item) const;
    QList<QObject *> ordered() const;
    QList<QObject *> orderedInLayer(StackingLayer layer) const;
    void prune();

    const StackingBaseOrder &baseOrder() const { return m_baseOrder; }
    const StackingConstraints &constraints() const { return m_constraints; }

    static int rank(StackingLayer layer) { return stackingRank(layer); }

private:
    void markDerivedDirty() { m_derivedDirty = true; }
    void ensureDerived() const;
    QObject *sameBandParent(const QObject *item) const;

    StackingBaseOrder m_baseOrder;
    StackingConstraints m_constraints;

    mutable QList<Entry> m_derivedEntries;
    mutable QHash<const QObject *, int> m_derivedIndex;
    mutable QHash<const QObject *, int> m_derivedChildCounts;
    mutable bool m_derivedDirty = false;
    mutable QHash<const QObject *, std::pair<StackingLayer, const QObject *>> m_warnedInversions;
};

// Nested RAII-friendly transaction state machine that coalesces dirty stacking
// bands and flushes synchronously when the outermost block closes.
class StackingUpdateTransaction
{
public:
    using FlushCallback = std::function<void(const QSet<StackingLayer> &dirtyBands, bool fullDirty)>;
    using OverflowCallback = std::function<void()>;

    explicit StackingUpdateTransaction(FlushCallback callback = {});

    void setFlushCallback(FlushCallback callback);
    void setOverflowCallback(OverflowCallback callback);

    void begin();
    void end();

    bool isBlocked() const { return m_blockCount > 0; }
    bool isFlushing() const { return m_flushing; }
    int blockDepth() const { return m_blockCount; }
    bool hasPendingWork() const { return m_fullDirty || !m_dirtyBands.isEmpty(); }
    bool exceededMaxPasses() const { return m_exceededMaxPasses; }
    uint64_t flushCount() const { return m_flushCount; }

    void markBandDirty(StackingLayer layer);
    void markFullDirty();
    void flush();

private:
    FlushCallback m_flushCallback;
    OverflowCallback m_overflowCallback;
    QSet<StackingLayer> m_dirtyBands;
    int m_blockCount = 0;
    bool m_fullDirty = false;
    bool m_flushing = false;
    bool m_exceededMaxPasses = false;
    uint64_t m_flushCount = 0;
};
