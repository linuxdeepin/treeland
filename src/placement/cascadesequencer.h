// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <QPointF>
#include <QRectF>
#include <QSizeF>

namespace Placement {

// Cascade state for automatic window placement (see Output::placeSmartCascaded).
//
// Pure data + algorithm: no dependency on SurfaceWrapper/Output, so this can
// be unit tested in isolation. Owned as a private member of WorkspaceModel
// (same lifetime precedent as m_activedSurfaceHistory), so it resets
// naturally whenever the workspace itself is torn down; nothing else needs
// to reset it explicitly.
//
// Unlike kwin's placeCascaded() (a per-desktop column/row grid that ignores
// which window is currently active), this re-anchors on the caller-supplied
// anchor every call -- the most recently activated window -- matching
// treeland's original behaviour: each new window offsets from whichever
// window was just active, forming a natural chain. What it takes from kwin is
// the wrap handling: the chain moves in two dimensions instead of sliding
// along whichever edge it last touched.
//
// next() walks the chain as follows:
//  - step diagonally down-right from the anchor while the candidate fits;
//  - at the bottom edge, wrap back to the top of the area and keep the
//    horizontal advance, i.e. start a new column;
//  - at the right edge, wrap back to the left of the area and keep the
//    vertical advance, i.e. start a new row;
//  - when neither wrapped candidate fits, the area has been swept for a
//    window of that size, so restart from the area's top-left corner offset
//    by one step.
struct CascadeSequencer
{
    // Returns the next position, cascading from anchor.
    //  - windowSize: size of the window being placed.
    //  - area: valid area to cascade within (already clamped to the screen).
    //  - step: offset applied to the anchor in both axes (the caller scales
    //    the titlebar height).
    //  - anchor: geometry of the window to offset from. Unlike a seeded
    //    grid, this is read every call -- the caller is expected to pass the
    //    currently-latest-active window's geometry each time.
    //
    // The result is always inside area: the "area swept" fallback is bounds
    // checked here with the same rule as Placement::boundedTopLeft(), so the
    // slot handed out and the slot stored for the next call can never
    // disagree (they used to: the caller clamped only the return value, and a
    // clamped slot chained from the unbounded one).
    QPointF next(const QSizeF &windowSize,
                 const QRectF &area,
                 qreal step,
                 const QRectF &anchor);

private:
    // Anchor and result of the previous call. Normally the caller's next
    // anchor *is* that result (it re-reads the window we just placed), so the
    // bookkeeping is not needed; when it is not -- two windows of an app
    // mapping before the activation history catches up -- chaining off the
    // repeated anchor would put every window on the same slot, so we continue
    // from our own result instead. See next().
    QPointF m_lastAnchorTopLeft;
    QPointF m_lastPosition;
    bool m_hasLastPosition = false;
};

} // namespace Placement
