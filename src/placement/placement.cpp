// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "placement.h"

#include "cascadesequencer.h"

#include <QStringList>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace Placement {

namespace {

// Distance from pos to the nearest edge of rect; 0 if pos is inside rect.
// Ported as-is from RootSurfaceContainer's local helper.
qreal pointToRectMinDistance(const QPointF &pos, const QRectF &rect)
{
    if (rect.contains(pos))
        return 0;
    return (std::min)({ std::abs(rect.x() - pos.x()),
                        std::abs(rect.y() - pos.y()),
                        std::abs(rect.right() - pos.x()),
                        std::abs(rect.bottom() - pos.y()) });
}

// Translate inputRect (which must contain absolutePoint) by the minimum
// amount needed to bring absolutePoint inside the nearest of visibleAreas.
// Ported as-is from RootSurfaceContainer's local helper.
QRectF adjustRectToMakePointVisible(const QRectF &inputRect,
                                    const QPointF &absolutePoint,
                                    const QList<QRectF> &visibleAreas)
{
    Q_ASSERT(inputRect.contains(absolutePoint));
    QRectF adjustedRect = inputRect;

    QRectF targetRect;
    qreal distanceToTargetRect = (std::numeric_limits<qreal>::max)();
    for (const QRectF &area : visibleAreas) {
        Q_ASSERT(!area.isEmpty());
        if (area.contains(absolutePoint))
            return adjustedRect;
        const auto distance = pointToRectMinDistance(absolutePoint, area);
        if (distance < distanceToTargetRect) {
            distanceToTargetRect = distance;
            targetRect = area;
        }
    }
    Q_ASSERT(!targetRect.isEmpty());

    if (absolutePoint.x() < targetRect.x())
        adjustedRect.moveLeft(adjustedRect.x() + targetRect.x() - absolutePoint.x());
    else if (absolutePoint.x() > targetRect.right())
        adjustedRect.moveRight(adjustedRect.right() + targetRect.right() - absolutePoint.x());

    if (absolutePoint.y() < targetRect.y())
        adjustedRect.moveTop(adjustedRect.y() + targetRect.y() - absolutePoint.y());
    else if (absolutePoint.y() > targetRect.bottom())
        adjustedRect.moveBottom(adjustedRect.bottom() + targetRect.bottom() - absolutePoint.y());

    return adjustedRect;
}

} // namespace

QPointF boundedTopLeft(const QPointF &pos, const QSizeF &windowSize, const QRectF &validArea)
{
    // An output can report an empty validGeometry() (exclusive zones covering it
    // completely, or a hotplug frame before the mode is known). "Inside" does not
    // exist then, and clamping into the empty rect would walk every window to the
    // area's origin -- and write that position into the restore rect, so the
    // windows would stay there once the panel goes away. Keep the position.
    if (validArea.isEmpty())
        return pos;

    const QSizeF bounded = windowSize.boundedTo(validArea.size());
    QPointF result = pos;
    result.setX(std::clamp(result.x(), validArea.left(), validArea.right() - bounded.width()));
    result.setY(std::clamp(result.y(), validArea.top(), validArea.bottom() - bounded.height()));
    return result;
}

QRectF keepInArea(QRectF geometry, const QRectF &area)
{
    if (geometry.isEmpty() || area.isEmpty())
        return geometry;

    // setSize() keeps the top-left, so the moves below are the only placement
    // step for a window that turned out to be too large.
    geometry.setSize(geometry.size().boundedTo(area.size()));
    if (geometry.right() > area.right())
        geometry.moveRight(area.right());
    if (geometry.bottom() > area.bottom())
        geometry.moveBottom(area.bottom());
    if (geometry.left() < area.left())
        geometry.moveLeft(area.left());
    if (geometry.top() < area.top())
        geometry.moveTop(area.top());
    return geometry;
}

QRectF moveToArea(const QRectF &geometry, const QRectF &oldArea, const QRectF &newArea)
{
    // An identical area means nothing to migrate, and an empty one carries no
    // coordinates to map from (or to): keep the rect as it is rather than
    // dividing by zero. Equal sizes are not enough to skip the mapping -- two
    // outputs of the same resolution still differ by their position.
    if (geometry.isEmpty() || oldArea.isEmpty() || newArea.isEmpty() || oldArea == newArea)
        return geometry;

    QRectF moved = geometry;
    QPointF offset = geometry.center() - oldArea.center();
    offset.setX(offset.x() * (newArea.width() / oldArea.width()));
    offset.setY(offset.y() * (newArea.height() / oldArea.height()));
    moved.moveCenter(newArea.center() + offset);

    // Only a window that used to fit its area is pulled back inside the new
    // one, exactly like kwin: a window that was already hanging off the old
    // area keeps the scaled position, so the result can still be outside
    // newArea. What this branch decides is the size, not the final place --
    // callers that need the whole window inside apply boundedTopLeft() to the
    // returned rect (treeland always does), which then pulls such a window to
    // the edge instead of shrinking it. That is also what decides
    // whether the size gets shrunk here or only the position gets clamped by the
    // caller's boundedTopLeft() (see the header).
    return oldArea.contains(geometry) ? keepInArea(moved, newArea) : moved;
}

QRectF recoverVisibility(QRectF geometry,
                         const QRectF &titlebarGeometry,
                         const QList<QRectF> &candidateAreas)
{
    if (geometry.size().isEmpty())
        return geometry;

    // An empty candidate carries no screen space at all (e.g. an output whose
    // whole area is taken up by exclusive zones). Keeping it in the list would
    // make the must-visible point chase that rectangle's own corner and drag the
    // window to (0, 0); drop them, and treat "no usable area" like "no area".
    QList<QRectF> visibleAreas;
    visibleAreas.reserve(candidateAreas.size());
    for (const QRectF &area : candidateAreas) {
        if (!area.isEmpty())
            visibleAreas << area;
    }
    if (visibleAreas.isEmpty())
        return geometry;

    qreal minScreenX = (std::numeric_limits<qreal>::max)();
    for (const auto &area : visibleAreas)
        minScreenX = (std::min)(minScreenX, area.left());

    // Ensure window is not outside the screen. Pick a point 20px in from the
    // top-left corner by default; if the window has drifted off the leftmost
    // screen edge, use a point 20px in from the top-right corner instead so
    // a window dragged fully past the left edge isn't "visible" merely
    // because a sliver of its right edge pokes back in.
    QPointF mustVisiblePos((std::min)(geometry.right(), geometry.x() + MinVisibleExtent),
                           (std::min)(geometry.bottom(), geometry.y() + MinVisibleExtent));
    if (geometry.x() < minScreenX)
        mustVisiblePos.setX((std::max)(geometry.left(), geometry.right() - MinVisibleExtent));

    geometry = adjustRectToMakePointVisible(geometry, mustVisiblePos, visibleAreas);

    // Keep the titlebar below the top edge/panel unless its top edge is
    // already visible on another screen.
    const qreal titlebarTop = titlebarGeometry.isValid()
        ? geometry.top() + titlebarGeometry.top()
        : geometry.top();
    std::optional<qreal> minAreaTop;
    for (const auto &area : visibleAreas) {
        if ((area & geometry).isEmpty())
            continue;
        if (titlebarTop >= area.top())
            return geometry;
        if (!minAreaTop || area.top() < *minAreaTop)
            minAreaTop = area.top();
    }
    if (minAreaTop)
        geometry.moveTop(geometry.top() + *minAreaTop - titlebarTop);

    return geometry;
}

bool shouldMigrateRestoreRects(const QRectF &previousItemGeometry,
                               const QRectF &itemGeometry,
                               bool contentMappingChanged)
{
    // First arrange, no output item yet, or an item that did not change at all
    // (panel/exclusive-zone change, desktop switch): there is no work area move
    // to migrate, whatever the mapping says -- the work area is derived from the
    // item geometry, so an unchanged item cannot have moved it.
    if (previousItemGeometry.isNull() || itemGeometry.isNull()
        || previousItemGeometry == itemGeometry) {
        return false;
    }

    // A mode or transform change maps the content into a different work area,
    // even when the logical size happens to stay the same.
    if (contentMappingChanged)
        return true;

    // Same mapping, different size: only the scale changed, the logical layout
    // (and therefore every window size) stays.
    if (previousItemGeometry.size() != itemGeometry.size())
        return false;

    // Same mapping and same size but a different position: the output was moved
    // in the layout.
    return true;
}

QPointF centered(const QRectF &validArea, const QSizeF &windowSize)
{
    QRectF geometry(QPointF(), windowSize.boundedTo(validArea.size()));
    geometry.moveCenter(validArea.center());
    return boundedTopLeft(geometry.topLeft(), geometry.size(), validArea);
}

QPointF underCursor(const QPointF &cursorPos,
                    const QSizeF &cursorSize,
                    const QPointF &clientOffset,
                    const QSizeF &windowSize,
                    const QRectF &validArea)
{
    // Surface center sits at the cursor center plus the x offset; the
    // surface top sits at the cursor bottom plus the y offset.
    const QPointF pos(cursorPos.x() + cursorSize.width() / 2 + clientOffset.x()
                          - windowSize.width() / 2,
                      cursorPos.y() + cursorSize.height() + clientOffset.y());

    return boundedTopLeft(pos, windowSize, validArea);
}

QPointF cascaded(CascadeSequencer &state,
                 const QRectF &validArea,
                 const QSizeF &windowSize,
                 const QRectF &activeWindowAnchor,
                 qreal step)
{
    return state.next(windowSize, validArea, step, activeWindowAnchor);
}

QString outputLayoutId(const QList<OutputLayoutEntry> &outputs)
{
    QStringList parts;
    parts.reserve(outputs.size());

    const auto formatCoord = [](qreal v) -> QString {
        const double quantized = static_cast<double>(std::llround(v * 100.0)) / 100.0;
        return QString::number(quantized == 0.0 ? 0.0 : quantized, 'f', 2);
    };

    for (const OutputLayoutEntry &entry : outputs) {
        if (entry.id.isEmpty() || entry.geometry.isEmpty())
            continue;

        parts.append(QStringLiteral("%1@%2,%3,%4x%5")
                         .arg(entry.id,
                              formatCoord(entry.geometry.x()),
                              formatCoord(entry.geometry.y()),
                              formatCoord(entry.geometry.width()),
                              formatCoord(entry.geometry.height())));
    }

    if (parts.isEmpty())
        return QString();

    std::sort(parts.begin(), parts.end());
    return parts.join(QLatin1Char('|'));
}

bool shouldRestorePlacement(const PlacementSnapshotState &current,
                            const PlacementSnapshotState &target,
                            const std::optional<PlacementSnapshotState> &lastRestore,
                            const std::optional<PlacementSnapshotState> &previous,
                            const QSet<QString> &activeOutputIds)
{
    // outputId is intentionally excluded: target.outputId is where the window belongs,
    // while matches() only tests whether the user modified state, tiling, or geometry.
    const auto matches = [](const PlacementSnapshotState &a, const PlacementSnapshotState &b) {
        return a.interactiveMoveResizeCount == b.interactiveMoveResizeCount
            && a.state == b.state
            && a.tileMode == b.tileMode;
    };

    if (matches(current, target))
        return true;

    if (lastRestore && matches(current, *lastRestore) && !lastRestore->outputId.isEmpty()
        && current.outputId == lastRestore->outputId) {
        return true;
    }

    if (previous && !previous->outputId.isEmpty() && !activeOutputIds.contains(previous->outputId))
        return true;

    return false;
}

} // namespace Placement
