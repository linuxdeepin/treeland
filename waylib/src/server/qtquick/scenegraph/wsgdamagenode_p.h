// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wpixmanregion.h"

#include <wglobal.h>

#include <QFlags>
#include <QMatrix4x4>
#include <QMap>
#include <QMargins>

#include <QRect>
#include <QRectF>
#include <QRegion>
#include <QString>
#include <QTransform>
#include <QVarLengthArray>

WAYLIB_SERVER_BEGIN_NAMESPACE

class WSGDamageNode;
class WSGDamageTracker;
class WSGDamageTransformNode;
class WSGDamageClipNode;
class WSGDamageGeometryNode;
class WSGDamageBackdropNode;
// Scene-graph node used for GUI damage precomputation.
//
// Tree shape matches QSG: first child is behind later siblings; a node's own
// geometry (if any) is behind its descendants.
//
// Parent owns children. Removing a child does not delete it. Destroying a
// parent deletes remaining children. Not thread-safe.
class WAYLIB_SERVER_EXPORT WSGDamageNode
{
public:
    enum class Type
    {
        Basic = 0,
        Transform,
        Clip,
        Geometry,
    };

    enum DirtyBit
    {
        DirtyMatrix = 1 << 0,
        DirtyGeometry = 1 << 1,
        DirtyContent = 1 << 2,
        DirtyAdded = 1 << 3,
        DirtyStructure = 1 << 4,
        DirtyVisibility = 1 << 5,
        DirtyOpaque = 1 << 6,
        DirtySubtree = 1 << 7,
        DirtySubtreeGeometry = 1 << 8
    };
    Q_DECLARE_FLAGS(DirtyBits, DirtyBit)

    explicit WSGDamageNode();
    virtual ~WSGDamageNode();

    WSGDamageNode(const WSGDamageNode &) = delete;
    WSGDamageNode &operator=(const WSGDamageNode &) = delete;

    Type type() const
    {
        return m_type;
    }

    bool hasContent() const
    {
        return m_hasContent;
    }

    void setHasContent(bool hasContent);

    WSGDamageTransformNode *toTransform();
    WSGDamageClipNode *toClip();
    WSGDamageGeometryNode *toGeometry();
    const WSGDamageTransformNode *toTransform() const;
    const WSGDamageClipNode *toClip() const;
    const WSGDamageGeometryNode *toGeometry() const;
    WSGDamageBackdropNode *toBackdrop();
    const WSGDamageBackdropNode *toBackdrop() const;

    void setName(const QString &name)
    {
        m_name = name;
    }

    QString name() const
    {
        return m_name;
    }

    quint64 id() const
    {
        return m_id;
    }

    bool isVisible() const
    {
        return m_visible;
    }

    void setVisible(bool visible);
    void setNeedsBackdrop(bool needsBackdrop);

    bool needsBackdrop() const
    {
        return m_needsBackdrop;
    }

    // Derived, never stored: this node's own pixels are part of the drawable
    // world. Keeping it a function removes the "two variables can disagree"
    // failure mode; the committed counterpart (m_committed.visible) is a
    // snapshot of this value at commitState() time and cannot be derived.
    bool effectiveVisible() const
    {
        // "Eligible to paint": this node has its own pixels and no opacity
        // gate above it. Clip and occlusion are per-frame coverage results
        // (world().bounds / world().visibleRegion), not content state.
        return m_hasContent && !m_subtree.blocked;
    }

    WSGDamageNode *parent() const
    {
        return m_parent;
    }

    WSGDamageNode *firstChild() const
    {
        return m_firstChild;
    }

    WSGDamageNode *lastChild() const
    {
        return m_lastChild;
    }

    WSGDamageNode *nextSibling() const
    {
        return m_next;
    }

    WSGDamageNode *previousSibling() const
    {
        return m_prev;
    }

    int childCount() const
    {
        return m_childCount;
    }

    void prependChild(WSGDamageNode *child);
    void appendChild(WSGDamageNode *child);
    void insertChildBefore(WSGDamageNode *child, WSGDamageNode *before);
    void insertChildAfter(WSGDamageNode *child, WSGDamageNode *after);
    void removeChild(WSGDamageNode *child);
    void removeAllChildren(); // does not delete

    // World-space data derived from the current visibility state. When the
    // node is out of the world (blocked/clipped/deactivated) the values are
    // stale: `dirty` is set and every consumer must check isWorldDataDirty()
    // before using any field (or refresh the chain and re-walk).
    struct WorldData
    {
        QMatrix4x4 transform;
        QRect bounds;
        QRect subtreeAABB;
        WPixmanRegion opaque;
        WPixmanRegion subtreeOpaque;
        WPixmanRegion validRegion;
        WPixmanRegion visibleRegion;
        WPixmanRegion frontOpaque;
        WPixmanRegion frontBackdrop;
        bool dirty = true;
    };

    // World-space geometry captured by commitState() at the end of the last
    // walk. Unlike WorldData this is the diff base for the next walk, not live
    // data: the dirty flag does not apply. commitState() clears it when the
    // node was out of the world, so a node hidden at the last commit has empty
    // values and contributes no erase damage; deactivateWorld() consumes the
    // previous values just before that clearing (one-shot for the hide path).
    // The appearing/hide/shape diffs keep them until the next commit, so they
    // must not be cleared after a single use: without a base every walk would
    // look like a fresh appearance.
    struct CommittedState
    {
        // Set by commitState(): the node was walked in the world, so bounds
        // and subtreeAABB are a meaningful diff base. Never set for a node
        // that has not been committed yet: its committed geometry must not be
        // consumed (use committed() only after checking valid, or rely on the
        // appearing path which is exactly !valid).
        bool valid = false;
        bool visible = false;
        QRect bounds;
        QRect subtreeAABB;
    };

    // Subtree aggregates, recomputed by every updateWorld() walk and kept on
    // dormant descendants so markDirty() can decide whether a change can be
    // seen. Only structural invisibility (blocked / no content) stops the
    // walk; clip and occlusion are coverage results in WorldData.
    struct SubtreeState
    {
        QRect localBounds;              // unclipped local AABB of the subtree
        int backdropCount = 0;          // backdrop nodes in the subtree
        uint blocked : 1 = 0;           // this node or an ancestor has visible == false
        uint effectiveVisible : 1 = 0;  // effectiveVisible() somewhere below (incl. this)
        uint hasContent : 1 = 0;        // content somewhere below (incl. this)
    };

    bool isWorldDataDirty() const
    {
        return m_world.dirty;
    }

    // Live world data. The walk itself writes m_world directly; every other
    // consumer reads through this accessor, which asserts the data was
    // recomputed for the current visibility state.
    const WorldData &world() const
    {
        Q_ASSERT(!m_world.dirty);
        return m_world;
    }

    // Geometry of the last commitState() run. Never call this for a node that
    // was not committed in the world; callers that can see such a node (e.g.
    // removing a child before its first commit) must test m_committed.valid.
    const CommittedState &committed() const
    {
        Q_ASSERT(m_committed.valid);
        return m_committed;
    }

    // Convenience accessors for world(). They all go through the checked
    // accessor, so reading world data of a node that is out of the world
    // asserts instead of silently returning stale values.
    QMatrix4x4 worldTransform() const
    {
        return world().transform;
    }

    QRect worldBounds() const
    {
        return world().bounds;
    }

    QRect worldSubtreeBounds() const
    {
        return world().subtreeAABB;
    }

    const pixman_region32_t *worldOpaqueRegion() const
    {
        return world().opaque.native();
    }

    // Bounds minus front opaque coverage: the pixels of this node that actually
    // show on screen (an opaque front hides them). Ancestor clips are already
    // applied to worldBounds, so this stays inside the clip. Occlusion is a
    // coverage result, not a visibility state: an empty region must not
    // suppress waking.
    const pixman_region32_t *worldVisibleRegion() const
    {
        return world().visibleRegion.native();
    }

    // Bounds minus front backdrop (glass/blur) coverage: pixels under a front
    // glass are not directly visible, but they are still the glass's input, so
    // the data remains valid for sampling/cache. Same clip inheritance as
    // worldVisibleRegion.
    const pixman_region32_t *worldValidRegion() const
    {
        return world().validRegion.native();
    }

    const pixman_region32_t *behindDamageRegion() const
    {
        return m_behindDamage.native();
    }

    // Dirty bits from setters, not "content dirty for this viewport frame".
    DirtyBits dirty() const
    {
        return m_dirty;
    }

    bool isDirty() const
    {
        return m_dirty != 0;
    }

protected:
    explicit WSGDamageNode(Type type);
    void markDirty(DirtyBits bits);
    friend class WSGDamageTracker;
    friend class WSGDamageNodeTestAccess;
    friend class WSGDamageClipNode;
    friend class WSGDamageGeometryNode;
    void attach(WSGDamageNode *child, WSGDamageNode *prev, WSGDamageNode *next);
    void unlink(WSGDamageNode *child);
    void adopt(WSGDamageNode *child);
    // clipOuter is the world AABB of ancestor clips (damage/bounds; ignores
    // radius). clipInner is the world opaque mask: rectangular clips use the
    // inner AABB, rounded clips use the AABB minus corner squares. Null means
    // unbounded. Empty (non-null) means nothing is visible / opaque.
    void updateWorld(const QMatrix4x4 &parentWorld,
                     bool parentWorldChanged,
                     WPixmanRegion &worldDamage,
                     WPixmanRegion &backdropDamage,
                     const QRect *clipOuter = nullptr,
                     const WPixmanRegion *clipInner = nullptr,
                     WSGDamageTracker *tracker = nullptr,
                     bool parentBlocked = false);
    void deactivateWorld(WPixmanRegion &worldDamage);
    // Rebuild the cached world transforms from the local matrices that
    // nodeChanged() kept in sync. A dormant subtree skipped these updates
    // while an ancestor moved; the first reveal calls this once so its
    // reveal/hide damage lands in the current world.
    void refreshWorldTransformChain();
    void blockSubtreeRecursive();
    // AABB this node's subtree contributes to its parent's local space.
    QRect parentSpaceBounds() const;
    void clearBehindDamageRecursive();
    // @p backdropSamples is TEMPORARY: when given, the walk collects the sample
    // rects of the visible backdrops so the renderer can repaint whole samples
    // before a blit copies them. A future backdrop pass is expected to drop it.
    void computeWorldVisibility(WPixmanRegion &worldFrontOpaque,
                                WPixmanRegion &worldFrontBackdrop,
                                QList<QRect> *backdropSamples = nullptr);
    void computeWorldVisibilityImpl(WPixmanRegion &worldFrontOpaque,
                                    WPixmanRegion &worldFrontBackdrop,
                                    QList<QRect> *backdropSamples);
    void resetWorldVisibleRecursive();
    void invalidateCommittedStateRecursive();
    void commitState();
    void commitStateRecursive();
    Type m_type;
    quint64 m_id = 0;
    QString m_name;

    WSGDamageNode *m_parent = nullptr;
    WSGDamageNode *m_firstChild = nullptr;
    WSGDamageNode *m_lastChild = nullptr;
    WSGDamageNode *m_prev = nullptr;
    WSGDamageNode *m_next = nullptr;
    int m_childCount = 0;

    DirtyBits m_dirty = DirtyAdded;

    WorldData m_world;
    CommittedState m_committed;
    SubtreeState m_subtree;
    WPixmanRegion m_ownDamage;
    WPixmanRegion m_behindDamage;
    WPixmanRegion m_pendingRemovedDamage;
    // Structural state: only an opacity gate or a content-free subtree stops
    // the walk. Clip and occlusion do not: those nodes still compute world
    // transform/bounds (bounds intersected with the clip), so their data stays
    // valid and an empty world().bounds / visibleRegion means "no pixels this
    // frame", not "data missing". See m_subtree for the aggregates.
    uint m_visible : 1 = true;                  // own gate (QSG opacity blocked)
    uint m_hasContent : 1 = false;              // paints pixels (or samples a backdrop)
    uint m_needsBackdrop : 1 = false;           // glass/blur: sample behind
    // The subtree was structurally inactive and its cached world data may
    // predate an ancestor move: the first reveal rebuilds the chain once.
    uint m_commitPending : 1 = false;           // commitState has not walked this node yet

    static quint64 s_nextId;
    // Diagnostics for tests/benchmarks: number of nodes the world walk
    // visited. Not part of the rendering contract.
    static quint64 s_worldWalkCount;
};

class WAYLIB_SERVER_EXPORT WSGDamageTransformNode : public WSGDamageNode
{
public:
    WSGDamageTransformNode();

    void setMatrix(const QTransform &matrix);
    void setMatrix(const QMatrix4x4 &matrix);

    QMatrix4x4 matrix() const
    {
        return m_matrix;
    }

    void setTranslation(qreal x, qreal y);
    void setScale(qreal sx, qreal sy);
    void setRotation(qreal degrees, Qt::Axis axis = Qt::ZAxis);

private:
    friend class WSGDamageNode;
    friend class WSGDamageTracker;
    friend class WSGDamageNodeTestAccess;
    QMatrix4x4 m_matrix;
};

class WAYLIB_SERVER_EXPORT WSGDamageClipNode : public WSGDamageNode
{
public:
    WSGDamageClipNode();

    // Local clip rectangle. Same meaning as QSGClipNode::clipRect(): the
    // scissor when rectangular, otherwise the AABB of the stencil geometry.
    // Damage/bounds use this AABB even when radius() > 0.
    void setClipRect(const QRectF &rect);

    QRectF clipRect() const
    {
        return m_clipRect;
    }

    // Same as QSGClipNode::isRectangular(). Unknown stencil clips
    // (!rectangular && radius == 0) contribute no descendant opaque.
    void setIsRectangular(bool rectangular);

    bool isRectangular() const
    {
        return m_rectangular;
    }

    // Corner radius from QQuickDefaultClipNode. Outer clip ignores it;
    // opaque is the AABB minus ceil(radius) corner squares.
    void setRadius(qreal radius);

    qreal radius() const
    {
        return m_radius;
    }

private:
    friend class WSGDamageNode;
    friend class WSGDamageTracker;
    QRectF m_clipRect;
    qreal m_radius = 0;
    bool m_rectangular = true;
};

class WAYLIB_SERVER_EXPORT WSGDamageGeometryNode : public WSGDamageNode
{
public:
    WSGDamageGeometryNode();

    void setBoundingRect(const QRectF &rect);

    QRectF boundingRect() const
    {
        return m_boundingRect;
    }

    // Content-local opaque pixels. Origin is boundingRect top-left.
    void setOpaqueRegion(const pixman_region32_t *localOpaque);

    void setOpaqueRegion(const WPixmanRegion &localOpaque)
    {
        setOpaqueRegion(localOpaque.native());
    }

    const pixman_region32_t *opaqueRegion() const
    {
        return m_opaqueRegion.native();
    }

    // Marks every pixel inside the (inner-aligned) content box as opaque.
    // Recomputed when the bounding rect changes.
    void setFullyOpaque(bool fullyOpaque);

    bool isFullyOpaque() const
    {
        return m_fullyOpaque;
    }

    // Content-local dirty pixels. Origin is boundingRect top-left.
    // Clipped to the content box on commit.
    void setOpaqueRegion(const QRegion &localOpaque);
    void markContentDirty(const pixman_region32_t *localRegion);
    void markContentDirty(const QRect &localRect);
    void markContentDirty(const QRegion &localRegion);

protected:
    explicit WSGDamageGeometryNode(Type type);

private:
    friend class WSGDamageNode;
    friend class WSGDamageTracker;
    void syncFullyOpaqueRegion();

    QRectF m_boundingRect;
    WPixmanRegion m_opaqueRegion;
    WPixmanRegion m_pendingContentDamage;
    bool m_fullyOpaque = false; // local opaque region covers the whole content box
};

// Damage node for glass/blur content. Its renderer samples the compositor
// output beyond its own quad (blur kernel etc.), so the damage walk promotes
// any damage inside that sample region to the whole region.
class WAYLIB_SERVER_EXPORT WSGDamageBackdropNode : public WSGDamageGeometryNode
{
public:
    WSGDamageBackdropNode();
    ~WSGDamageBackdropNode() override;

    // The blur's kernel spread, in item pixels. Mirrors
    // WRenderBufferNode::damageExpansion(). It only dilates the damage of a
    // change (clipped to the item's bounds); the copied region is the item
    // itself, so changing it invalidates nothing.
    void setRecopyExpansion(const QMargins &expansion)
    {
        m_recopyExpansion = expansion;
    }

    const QMargins &recopyExpansion() const
    {
        return m_recopyExpansion;
    }
private:
    friend class WSGDamageTracker;
    friend class WSGDamageNodeTestAccess;
    QMargins m_recopyExpansion;
};

class WSGDamageNodeTestAccess
{
public:
    static const pixman_region32_t *ownDamage(const WSGDamageNode *n)
    {
        return n->m_ownDamage.native();
    }

    // Test-only: put a node into the state a partially consumed walk leaves
    // behind (an ancestor dirty while everything above it is clean).
    static void setDirty(WSGDamageNode *n, WSGDamageNode::DirtyBits bits)
    {
        n->m_dirty |= bits;
    }

    // Test-only: how many nodes the world walk visited since the last reset.
    static quint64 walkCount()
    {
        return WSGDamageNode::s_worldWalkCount;
    }

    // Test-only: unclipped local AABB of the subtree (kept while dormant).
    static QRect localSubtreeBounds(const WSGDamageNode *n)
    {
        return n->m_subtree.localBounds;
    }

    // Test-only: update a transform node's matrix without marking it dirty.
    // Reproduces an ancestor move that no walk delivered to a dormant subtree
    // (the compositor re-layout / output-switch case).
    static void setTransformMatrixWithoutDirty(WSGDamageTransformNode *n,
                                               const QMatrix4x4 &matrix)
    {
        n->m_matrix = matrix;
    }

    static void resetWalkCount()
    {
        WSGDamageNode::s_worldWalkCount = 0;
    }
};

WAYLIB_SERVER_END_NAMESPACE

Q_DECLARE_OPERATORS_FOR_FLAGS(WAYLIB_SERVER_NAMESPACE::WSGDamageNode::DirtyBits)
