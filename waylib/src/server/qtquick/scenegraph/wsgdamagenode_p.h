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

    // After WSGDamageTracker::commit(). World fields are viewport-independent.
    QMatrix4x4 worldTransform() const
    {
        return m_worldTransform;
    }

    QRect worldBounds() const
    {
        return m_worldBounds;
    }

    QRect subtreeBounds() const
    {
        return m_subtreeAABB;
    }

    const pixman_region32_t *worldOpaqueRegion() const
    {
        return m_worldOpaque.native();
    }

    // Bounds minus front opaque. Backdrop punches this so sampled-behind
    // stays valid for cache; not "on-screen visible". Ancestor clips are
    // already applied to worldBounds, so this stays inside the clip.
    const pixman_region32_t *worldValidRegion() const
    {
        return m_worldValidRegion.native();
    }

    // Bounds minus front needsBackdrop coverage. On-screen draw of this node.
    // Clean nodes only redraw this; dirty nodes also draw the sampled part.
    // Same clip inheritance as worldValidRegion.
    const pixman_region32_t *worldVisibleRegion() const
    {
        return m_worldVisibleRegion.native();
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
    bool m_hasContent = false;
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
                     WSGDamageTracker *tracker = nullptr);
    void deactivateWorld(WPixmanRegion &worldDamage);
    void blockSubtreeRecursive();
    // AABB this node's subtree contributes to its parent's local space.
    QRect parentSpaceBounds() const;
    // Growth-only refresh of the unclipped bounds along the ancestor chain,
    // then the cheapest test of whether the changed subtree can still reach
    // the clip that culled it. False keeps the change local.
    bool inactiveChangeReachesClip();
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
    int m_subtreeBackdropCount = 0;

    bool m_visible = true;          // this node participates in the world walk
    bool m_needsBackdrop = false;   // glass/blur: sample behind, not just own pixels

    DirtyBits m_dirty = DirtyAdded;
    DirtyBits m_deferredDirty;

    QMatrix4x4 m_worldTransform;
    QRect m_worldBounds;
    QRect m_subtreeAABB;
    WPixmanRegion m_worldOpaque;
    WPixmanRegion m_subtreeWorldOpaque;
    WPixmanRegion m_ownDamage;
    WPixmanRegion m_behindDamage;
    WPixmanRegion m_pendingRemovedDamage;
    WPixmanRegion m_worldValidRegion;
    WPixmanRegion m_worldFrontOpaque;
    WPixmanRegion m_worldVisibleRegion;
    WPixmanRegion m_worldFrontBackdrop;
    QRect m_committedWorldBounds;
    QRect m_committedSubtreeAABB;
    // Unclipped AABB of this node's subtree in its own local space (the space
    // m_worldTransform maps from). It is a superset of everything the subtree
    // can draw and is maintained with growth-only updates while the subtree is
    // outside the world, so a change there can be tested against the clip that
    // culled it without walking the subtree.
    QRect m_localSubtreeBounds;
    // The clip that culled this node (valid while m_clipCulled): changes below
    // are compared against it instead of waking the walk.
    QRect m_inactiveClipOuter;
    // Visibility bookkeeping for the current walk vs the last commit. Packed.
    uint m_committedVisible : 1 = false;        // visible when commitState last ran
    uint m_effectiveVisible : 1 = false;        // visible in this updateWorld pass
    uint m_subtreeVisibilityEmpty : 1 = true;   // no visible content under this node
    // No drawable content anywhere below (clips ignored) and not blocked by an
    // ancestor opacity: no property change except visibility/structure can
    // ever make this subtree draw, so the walk can stop here.
    uint m_subtreeContentFree : 1 = true;
    // An ancestor (or this node) is opacity-blocked: nothing here is drawn, so
    // its changes are only recorded and cannot wake the walk until it returns.
    uint m_opacityBlocked : 1 = false;
    // Culled by an ancestor clip (m_inactiveClipOuter holds it): its changes
    // are only recorded and tested against that clip, never walked blindly.
    uint m_clipCulled : 1 = false;
    uint m_deferDirtyWhileInactive : 1 = false; // hold content dirty until shown again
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

    static void resetWalkCount()
    {
        WSGDamageNode::s_worldWalkCount = 0;
    }
};

WAYLIB_SERVER_END_NAMESPACE

Q_DECLARE_OPERATORS_FOR_FLAGS(WAYLIB_SERVER_NAMESPACE::WSGDamageNode::DirtyBits)
