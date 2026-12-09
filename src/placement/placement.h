// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QSizeF>
#include <QString>

#include <optional>

// Pure geometry helpers for placing windows on screen and for keeping them
// reachable afterwards. No dependency on SurfaceWrapper/Output/
// RootSurfaceContainer, so everything here is independently unit-testable
// (tests/test_placement).
namespace Placement {

// Minimum logical-pixel extent kept inside a usable screen area by
// recoverVisibility() so a dragged window remains reachable.
inline constexpr qreal MinVisibleExtent = 20.0;

// Cascade state is caller-owned (see WorkspaceModel); cascaded() below only
// forwards to it, so the header does not need its definition.
class CascadeSequencer;

// Bound pos so that a window of windowSize placed at pos has all four edges
// inside validArea (a window larger than the area is pinned to the area's
// top-left instead of overflowing it, per dimension). Equivalent to the previous
// Output::constrainToValidArea, and to the non-"partial" branch of kwin's
// Window::keepInArea. An empty validArea has no inside to pin the window to, so
// pos is returned unchanged.
//
// Returns a position rather than a rect on purpose: every caller constrains a
// placement, and none of them consumes the shrunk size (the size is either
// clamped by the caller already or has to stay what the client asked for).
//
// This is the "whole window must be inside" guarantee; recoverVisibility()
// below is the weaker, kwin checkOffscreenPosition-style one. Pick explicitly,
// they are not interchangeable.
QPointF boundedTopLeft(const QPointF &pos, const QSizeF &windowSize, const QRectF &validArea);

// Fit geometry into area: shrink it (per dimension) to at most the area's
// size, then move it inside the area. Equivalent to the non-"partial" branch of
// kwin's Window::keepInArea, including the shrink that boundedTopLeft() above
// deliberately does not do: use this one when the size is negotiable (a restore
// rect) and boundedTopLeft() when the client's size must be kept.
QRectF keepInArea(QRectF geometry, const QRectF &area);

// Move geometry from the coordinate space of oldArea into newArea, following
// kwin's Window::moveToArea: the offset from the old area's center is scaled by
// the ratio of the areas' sizes, so a window keeps its relative position when a
// 4K output is replaced by a 1080p one instead of keeping its absolute
// coordinates. A window that used to fit entirely inside oldArea is then fitted
// into newArea with keepInArea(); one that was already hanging off the old area
// keeps the scaled position, so the result can still be outside newArea. That is
// the kwin contract and it is what decides whether the size gets shrunk or only
// the position gets clamped -- a caller that needs the "whole window inside"
// guarantee (treeland always does, see boundedTopLeft()) has to apply it to the
// returned rect, which then re-clamps a deliberately half-off-screen window too.
//
// This is the topology-change counterpart of boundedTopLeft(): boundedTopLeft()
// answers "where can this window live on the current area" and is idempotent,
// this one answers "where should this window live now that its area changed" and
// depends on the old area, so it must be called exactly once per change.
QRectF moveToArea(const QRectF &geometry, const QRectF &oldArea, const QRectF &newArea);

// Whether an output whose item geometry changed has to migrate its surfaces'
// restore rects (see SurfaceWrapper::moveToArea()). The item rects decide first,
// the mode/transform change only refines the answer:
//
//  - no item rect yet, or an item rect that did not change: whatever else moved,
//    the work area is derived from that rect, so it cannot have moved either --
//    a panel/exclusive-zone change and a desktop switch end up here, and there is
//    nothing to migrate;
//  - the item rect moved and the mode or transform changed with it: the content
//    is mapped differently, so the restore rects have to move (and be rescaled)
//    along with the area. When the logical area happens to stay the same, the
//    per-surface call compares the recorded area and does nothing;
//  - the item rect only changed size (scale-only resize): same mode and
//    transform, so the logical layout is what stays, and every window size stays
//    with it (as in kwin) -- re-clamping is enough;
//  - otherwise only the position changed (the output moved in the layout): the
//    restore rects are translated by the same delta.
//
// Taking the item rects instead of a state flag is what makes a missed arrange
// harmless: nothing has to be "consumed", because no change can be left pending.
bool shouldMigrateRestoreRects(const QRectF &previousItemGeometry,
                               const QRectF &itemGeometry,
                               bool contentMappingChanged);

// Nudge geometry back onto one of candidateAreas just enough that a
// representative "must stay visible" point of the window (and its titlebar)
// land inside a legitimate screen area again. Equivalent to kwin's
// Window::checkOffscreenPosition, generalized to a list of output rects
// (treeland has to deal with multiple, possibly disjoint, outputs, where
// kwin only has to deal with one screen area at a time).
//
// Only the top-left-ish 20px point and the titlebar are kept on screen, so the
// right/bottom edges may stay outside: use boundedTopLeft() when the whole
// window has to end up inside one area (e.g. re-placing on a smaller output
// after a topology change).
//
// titlebarGeometry is in geometry-local coordinates (not yet translated); if
// invalid (e.g. CSD windows), geometry.top() is used. Top-edge clamping is
// skipped when the top edge is already inside another candidate area; otherwise
// the smallest downward shift across intersected areas is applied.
//
// Returns geometry unchanged if it is empty or no candidate area is usable.
QRectF recoverVisibility(QRectF geometry,
                         const QRectF &titlebarGeometry,
                         const QList<QRectF> &candidateAreas);

// Position functions: given geometry inputs, return a top-left position in the
// same coordinate space as validArea. Every one of them returns a position
// already bounded into validArea (see boundedTopLeft()) — callers do not need
// to clamp the result again (this fixes a gap in the previous
// Output::placeUnderCursor(), which only clamped the titlebar, not the whole
// window).
QPointF centered(const QRectF &validArea, const QSizeF &windowSize);

QPointF underCursor(const QPointF &cursorPos,
                    const QSizeF &cursorSize,
                    const QPointF &clientOffset,
                    const QSizeF &windowSize,
                    const QRectF &validArea);

// state is the caller-owned CascadeSequencer for the current workspace
// (passed by reference so the sequence persists across calls). step is the
// per-cell advance in both axes (titlebar height, already scaled by the
// caller); activeWindowAnchor is the geometry of the window to offset from,
// re-read on every call. The cascade wraps at the bottom edge (new column) and
// at the right edge (new row), see CascadeSequencer::next().
//
// A thin forward to CascadeSequencer::next(), which bounds and stores the
// result itself: keeping every placement entry point on this header is what
// makes the geometry rules reviewable in one place.
//
// Named cascaded() rather than kwin's smart(): treeland always cascades from a
// sibling of the same app and centers when there is none, while kwin's
// placeSmart() is an overlap-minimizing search over every window in stacking
// order.
QPointF cascaded(CascadeSequencer &state,
                 const QRectF &validArea,
                 const QSizeF &windowSize,
                 const QRectF &activeWindowAnchor,
                 qreal step);

struct OutputLayoutEntry
{
    QString id;
    QRectF geometry;
};

// Order-independent fingerprint of the active output topology formatted as
// sorted "id@x,y,wxh" entries (quantized to 0.01 logical pixels) joined by '|'.
// Returns an empty string when there are no valid active outputs.
QString outputLayoutId(const QList<OutputLayoutEntry> &outputs);

struct PlacementSnapshotState
{
    QString outputId;
    int state = 0;
    int tileMode = 0;
    quint64 interactiveMoveResizeCount = 0;
};

// KWin PlacementTracker::restore() intent-protection rule:
// 1. Restore if the window's interaction counter, state, and tile mode still
//    match the target layout's saved snapshot;
// 2. Or if they still match the last restore PlacementTracker itself performed
//    on the same output (avoids false negatives when a previous restore changed state);
// 3. Or if the output the window was sitting on in the previous layout is no
//    longer active.
bool shouldRestorePlacement(const PlacementSnapshotState &current,
                            const PlacementSnapshotState &target,
                            const std::optional<PlacementSnapshotState> &lastRestore,
                            const std::optional<PlacementSnapshotState> &previous,
                            const QSet<QString> &activeOutputIds);

} // namespace Placement
