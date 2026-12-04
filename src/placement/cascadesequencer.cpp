// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "cascadesequencer.h"

#include "placement.h"

namespace Placement {

namespace {

bool fitsInArea(const QSizeF &windowSize, const QRectF &area, const QPointF &pos)
{
    return pos.x() + windowSize.width() <= area.right()
        && pos.y() + windowSize.height() <= area.bottom();
}

// One link of the cascade: step down-right from origin, wrapping at the
// bottom and right edges of area (see CascadeSequencer's class comment).
QPointF cascadeStep(const QPointF &origin,
                    const QSizeF &windowSize,
                    const QRectF &area,
                    qreal step)
{
    const QPointF diagonal(origin.x() + step, origin.y() + step);
    if (fitsInArea(windowSize, area, diagonal))
        return diagonal;

    // Bottom edge reached: continue at the top of the area keeping the
    // horizontal advance. This starts a new column, so the cascade keeps
    // filling the screen vertically instead of sliding along the bottom edge.
    const QPointF newColumn(diagonal.x(), area.top());
    if (fitsInArea(windowSize, area, newColumn))
        return newColumn;

    // Right edge reached (newColumn already failed on x): continue at the left
    // of the area keeping the vertical advance, i.e. start a new row.
    const QPointF newRow(area.left(), diagonal.y());
    if (fitsInArea(windowSize, area, newRow))
        return newRow;

    // Neither wrap fits: the area is swept for a window of this size. Restart
    // one step into the area's top-left corner so it does not land exactly on
    // the first window of the previous sweep.
    return QPointF(area.left() + step, area.top() + step);
}

} // namespace

QPointF CascadeSequencer::next(const QSizeF &windowSize,
                               const QRectF &area,
                               qreal step,
                               const QRectF &anchor)
{
    // Chain off the caller's anchor, unless it has not moved since the last
    // call: then the caller has not picked up our previous result yet and
    // anchoring on it again would hand out the same slot twice.
    const QPointF origin = (m_hasLastPosition && anchor.topLeft() == m_lastAnchorTopLeft)
        ? m_lastPosition
        : anchor.topLeft();

    m_lastAnchorTopLeft = anchor.topLeft();
    // Bound the slot before storing it: m_lastPosition is both the return value
    // and the chain origin of the next call, so storing an off-screen slot
    // would make the following placement chain from a position no window ever
    // occupied (e.g. after the "area swept" restart for a window bigger than
    // the area).
    m_lastPosition =
        Placement::boundedTopLeft(cascadeStep(origin, windowSize, area, step), windowSize, area);
    m_hasLastPosition = true;
    return m_lastPosition;
}

} // namespace Placement
