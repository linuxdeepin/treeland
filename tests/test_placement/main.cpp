// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "placement/cascadesequencer.h"
#include "placement/placement.h"

#include <QSet>
#include <QTest>

namespace {

// 1000x800 screen starting at the origin, and a 400x40 titlebar on top of it.
const QRectF area()
{
    return QRectF(0, 0, 1000, 800);
}

const QRectF titlebar()
{
    return QRectF(0, 0, 400, 40);
}

// 4K work area and the 1080p one that replaces it: the ratio is exactly 1/2 in
// both axes, so the expected coordinates below stay readable.
const QRectF wideArea()
{
    return QRectF(0, 0, 4000, 2000);
}

const QRectF halfArea()
{
    return QRectF(0, 0, 2000, 1000);
}

// Cursor placement with the default 24x24 cursor and no client offset.
QPointF underCursorAt(const QPointF &cursorPos, const QSizeF &windowSize)
{
    return Placement::underCursor(cursorPos, QSizeF(24, 24), QPointF(), windowSize, area());
}

QRectF recover(const QRectF &geometry)
{
    return Placement::recoverVisibility(geometry, titlebar(), { area() });
}

} // namespace

class TestPlacement : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void centeredFits();
    void centeredShrinks();
    void underCursor();
    void underCursorClamps();
    void boundedTopLeftInsideUntouched();
    void boundedTopLeftPullsBackRightBottom();
    void boundedTopLeftPinsOversized();
    void boundedTopLeftKeepsPositionWithoutArea();
    void keepInAreaUnchangedWhenAlreadyInside();
    void keepInAreaShrinksOversized();
    void keepInAreaMovesOverflowing();
    void moveToAreaScalesIntoSmallerArea();
    void moveToAreaFitsOversizedWindow();
    void moveToAreaKeepsPartiallyOffscreenWindow();
    void moveToAreaTranslatesBetweenSameSizedAreas();
    void moveToAreaNoOpForUnchangedArea();
    void shouldMigrateRestoreRects_data();
    void shouldMigrateRestoreRects();
    void recoverVisibilityUnchangedWhenOnScreen();
    void recoverVisibilityFromRightOfScreen();
    void recoverVisibilityPastLeftEdge();
    void recoverVisibilityPushesTitlebarDown();
    void recoverVisibilityNoOpOnEmptyInput();
    void recoverVisibilityAcrossAreas_data();
    void recoverVisibilityAcrossAreas();
    void cascadeFollowsDiagonal();
    void cascadeWrapsToTopWhenBottomReached();
    void cascadeWrapsToLeftWhenRightReached();
    void cascadeRestartsWhenAreaIsSwept();
    void cascadeKeepsChainingWhenAnchorRepeats();
    void cascadeBoundsItsOwnOutput();
    void cascaded_data();
    void cascaded();
    void outputLayoutIdOrderIndependent();
    void outputLayoutIdDetectsChanges();
    void shouldRestorePlacementUnmodified();
    void shouldRestorePlacementBlocksUserMoveResize();
    void shouldRestorePlacementBlocksStateOrTileChange();
    void shouldRestorePlacementMatchesLastRestore();
    void shouldRestorePlacementAllowsEvacuatedOutputFallback();
};

void TestPlacement::centeredFits()
{
    QCOMPARE(Placement::centered(area(), QSizeF(200, 100)), QPointF(400, 350));
}

void TestPlacement::centeredShrinks()
{
    // Only the top-left corner can keep an oversized window inside the area.
    QCOMPARE(Placement::centered(area(), QSizeF(1200, 900)), QPointF(0, 0));
}

void TestPlacement::underCursor()
{
    // Cursor top-left (500,400), cursor 24x24, no client offset, window 200x100:
    // surface center on the cursor center, surface top at the cursor bottom.
    QCOMPARE(underCursorAt(QPointF(500, 400), QSizeF(200, 100)), QPointF(412, 424));
}

void TestPlacement::underCursorClamps()
{
    QCOMPARE(underCursorAt(QPointF(990, 790), QSizeF(200, 100)), QPointF(800, 700));
}

void TestPlacement::boundedTopLeftInsideUntouched()
{
    QCOMPARE(Placement::boundedTopLeft(QPointF(100, 100), QSizeF(200, 100), area()),
             QPointF(100, 100));
    // Exactly touching the right/bottom edges is already inside.
    QCOMPARE(Placement::boundedTopLeft(QPointF(800, 700), QSizeF(200, 100), area()),
             QPointF(800, 700));
}

void TestPlacement::boundedTopLeftPullsBackRightBottom()
{
    // Whole rect has to end up inside: right/bottom edges included, unlike
    // recoverVisibility().
    QCOMPARE(Placement::boundedTopLeft(QPointF(950, 750), QSizeF(200, 100), area()),
             QPointF(800, 700));
    QCOMPARE(Placement::boundedTopLeft(QPointF(-50, -50), QSizeF(200, 100), area()), QPointF(0, 0));
}

void TestPlacement::boundedTopLeftPinsOversized()
{
    // A window wider (or taller) than the area is pinned to the area's
    // top/left edge instead of being pushed off it; the other dimension keeps
    // its own bounds.
    QCOMPARE(Placement::boundedTopLeft(QPointF(0, 250), QSizeF(2000, 100), area()),
             QPointF(0, 250));
    QCOMPARE(Placement::boundedTopLeft(QPointF(500, 250), QSizeF(2000, 100), area()),
             QPointF(0, 250));
    QCOMPARE(Placement::boundedTopLeft(QPointF(500, 780), QSizeF(200, 2000), area()),
             QPointF(500, 0));
}

void TestPlacement::boundedTopLeftKeepsPositionWithoutArea()
{
    // An output whose exclusive zones cover it completely reports an empty
    // validGeometry(). There is no inside to pin the window to, and clamping
    // into the empty rect would move it to the rect's origin (0, 0 here) and
    // lose its position for good.
    QCOMPARE(Placement::boundedTopLeft(QPointF(500, 400), QSizeF(200, 100), QRectF()),
             QPointF(500, 400));
    QCOMPARE(Placement::boundedTopLeft(QPointF(500, 400), QSizeF(200, 100), QRectF(100, 200, 0, 0)),
             QPointF(500, 400));
}

void TestPlacement::keepInAreaUnchangedWhenAlreadyInside()
{
    const QRectF geometry(100, 100, 200, 100);
    QCOMPARE(Placement::keepInArea(geometry, area()), geometry);
}

void TestPlacement::keepInAreaShrinksOversized()
{
    // Shrinking is the part boundedTopLeft() cannot do: a restore rect larger
    // than the new work area comes back at the area's size, in its top-left
    // corner.
    QCOMPARE(Placement::keepInArea(QRectF(-50, -50, 1200, 900), area()),
             QRectF(0, 0, 1000, 800));
}

void TestPlacement::keepInAreaMovesOverflowing()
{
    // Fitting size, but hanging off the right/bottom: pushed inside without
    // resizing.
    QCOMPARE(Placement::keepInArea(QRectF(900, 700, 200, 100), area()),
             QRectF(800, 700, 200, 100));
}

void TestPlacement::moveToAreaScalesIntoSmallerArea()
{
    // A window sitting right-of-center on the old area keeps that relative
    // position instead of its absolute coordinates (which would land it
    // entirely off the new area).
    QCOMPARE(Placement::moveToArea(QRectF(2000, 1000, 1000, 600), wideArea(), halfArea()),
             QRectF(750, 350, 1000, 600));
}

void TestPlacement::moveToAreaFitsOversizedWindow()
{
    // Centered on the old area, but larger than the new one: the migration has
    // to shrink it, exactly like kwin's keepInArea() inside moveToArea().
    QCOMPARE(Placement::moveToArea(QRectF(500, 250, 3000, 1500), wideArea(), halfArea()),
             QRectF(0, 0, 2000, 1000));
}

void TestPlacement::moveToAreaKeepsPartiallyOffscreenWindow()
{
    // The window already hung off the old area's bottom-right corner, so it is
    // scaled like kwin does and not pulled back inside the new area; keeping the
    // size here is what makes the caller's boundedTopLeft() clamp to the edge
    // instead of shrinking it.
    QCOMPARE(Placement::moveToArea(QRectF(3500, 1500, 1000, 600), wideArea(), halfArea()),
             QRectF(1500, 600, 1000, 600));
}

void TestPlacement::moveToAreaTranslatesBetweenSameSizedAreas()
{
    // Equal sizes do not mean equal coordinates: an output of the same
    // resolution that sits elsewhere in the layout still has to translate.
    const QRectF moved = wideArea().translated(4000, 0);
    QCOMPARE(Placement::moveToArea(QRectF(100, 100, 400, 300), wideArea(), moved),
             QRectF(4100, 100, 400, 300));
}

void TestPlacement::moveToAreaNoOpForUnchangedArea()
{
    const QRectF geometry(5000, 5000, 100, 100);
    QCOMPARE(Placement::moveToArea(geometry, area(), area()), geometry);
    // Empty inputs carry no coordinates to map: keep the rect untouched.
    QCOMPARE(Placement::moveToArea(geometry, QRectF(), area()), geometry);
}

void TestPlacement::shouldMigrateRestoreRects_data()
{
    QTest::addColumn<QRectF>("previousItemGeometry");
    QTest::addColumn<QRectF>("itemGeometry");
    QTest::addColumn<bool>("contentMappingChanged");
    QTest::addColumn<bool>("expected");

    // Nothing arranged yet: there is no work area to migrate from.
    QTest::newRow("first-arrange") << QRectF() << QRectF(0, 0, 1920, 1080) << false << false;
    // A mode or transform change rescales the restore rects with the work area.
    QTest::newRow("mode-change") << QRectF(0, 0, 3840, 2160) << QRectF(0, 0, 1920, 1080) << true
                                 << true;
    // Same logical size, different mapping (e.g. a 180 degree flip): the item did
    // not change, so the work area did not either and migrating would move the
    // rects for nothing.
    QTest::newRow("flip-same-size") << QRectF(0, 0, 1920, 1080) << QRectF(0, 0, 1920, 1080) << true
                                    << false;
    // Layout-only move: translate the restore rects by the same delta.
    QTest::newRow("layout-move") << QRectF(0, 0, 1920, 1080) << QRectF(1920, 0, 1920, 1080)
                                 << false << true;
    // Scale-only resize: same mode and transform, so window sizes have to stay.
    QTest::newRow("scale-only") << QRectF(0, 0, 3840, 2160) << QRectF(0, 0, 1920, 1080) << false
                                << false;
    // Panel/exclusive-zone change or a desktop switch: the item did not move.
    QTest::newRow("unchanged") << QRectF(0, 0, 1920, 1080) << QRectF(0, 0, 1920, 1080) << false
                               << false;
}

void TestPlacement::shouldMigrateRestoreRects()
{
    QFETCH(QRectF, previousItemGeometry);
    QFETCH(QRectF, itemGeometry);
    QFETCH(bool, contentMappingChanged);
    QFETCH(bool, expected);

    QCOMPARE(Placement::shouldMigrateRestoreRects(previousItemGeometry,
                                                  itemGeometry,
                                                  contentMappingChanged),
             expected);
}

void TestPlacement::recoverVisibilityUnchangedWhenOnScreen()
{
    const QRectF geometry(100, 100, 400, 300);
    QCOMPARE(recover(geometry), geometry);
}

void TestPlacement::recoverVisibilityFromRightOfScreen()
{
    // Only the 20px must-visible point is brought back, so 20px stay visible
    // and the larger part of the window remains off-screen.
    QCOMPARE(recover(QRectF(1100, 0, 400, 300)), QRectF(980, 0, 400, 300));
}

void TestPlacement::recoverVisibilityPastLeftEdge()
{
    // Dragged fully past the left edge: the point 20px in from the *right*
    // edge is used, so a sliver of the right edge does not count as visible.
    QCOMPARE(recover(QRectF(-500, 100, 400, 300)), QRectF(-380, 100, 400, 300));
}

void TestPlacement::recoverVisibilityPushesTitlebarDown()
{
    const QRectF recovered = recover(QRectF(100, -100, 400, 300));

    QCOMPARE(recovered.top(), 0.0);
    QCOMPARE(recovered.left(), 100.0);

    // CSD window (invalid titlebarGeometry) must still be pushed below a top
    // exclusive zone instead of staying buried by 20px.
    const QRectF csdRecovered = Placement::recoverVisibility(
        QRectF(100, 20, 400, 300), QRectF(), { QRectF(0, 48, 1000, 752) });
    QCOMPARE(csdRecovered.top(), 48.0);
    QCOMPARE(csdRecovered.left(), 100.0);
}

void TestPlacement::recoverVisibilityNoOpOnEmptyInput()
{
    const QRectF geometry(100, 100, 400, 300);
    QCOMPARE(Placement::recoverVisibility(QRectF(), titlebar(), { area() }), QRectF());
    QCOMPARE(Placement::recoverVisibility(geometry, titlebar(), {}), geometry);
}

void TestPlacement::recoverVisibilityAcrossAreas_data()
{
    QTest::addColumn<QRectF>("geometry");
    QTest::addColumn<QList<QRectF>>("areas");
    QTest::addColumn<QRectF>("expected");

    // Two screens side by side, window straddling the gap: the nearest area
    // wins, so the window lands on the right-hand screen.
    QTest::newRow("nearestAreaWins")
        << QRectF(1100, 100, 400, 300)
        << QList<QRectF> { QRectF(0, 0, 1000, 800), QRectF(1200, 0, 1000, 800) }
        << QRectF(1180, 100, 400, 300);

    // An output whose whole area is taken by exclusive zones contributes an
    // empty rect; it must be ignored instead of dragging the window to (0,0).
    QTest::newRow("emptyAreaIgnored")
        << QRectF(1100, 0, 400, 300)
        << QList<QRectF> { QRectF(), QRectF(0, 0, 1000, 800) }
        << QRectF(980, 0, 400, 300);

    // No usable area at all: leave the geometry where it is.
    QTest::newRow("allAreasEmpty") << QRectF(100, 100, 400, 300)
                                    << QList<QRectF> { QRectF(), QRectF() }
                                    << QRectF(100, 100, 400, 300);

    // Vertically stacked screens: B above A, where A has a 48px top dock.
    // Dragging a window upward from A across A's top so its titlebar enters B
    // must keep it on B rather than pulling it back down to A.
    QTest::newRow("verticalDragAcrossDockIntoUpperScreen")
        << QRectF(100, 900, 400, 600)
        << QList<QRectF> { QRectF(0, 0, 1920, 1080), QRectF(0, 1128, 1920, 1032) }
        << QRectF(100, 900, 400, 600);

    // Titlebar straddling the boundary between upper screen B and lower screen A
    // (no dock or thin dock on A): the top edge is already visible on B, so it
    // must not be pulled down to A's top edge.
    QTest::newRow("verticalTitlebarStraddlingBoundary")
        << QRectF(100, 1065, 400, 600)
        << QList<QRectF> { QRectF(0, 0, 1920, 1080), QRectF(0, 1080, 1920, 1080) }
        << QRectF(100, 1065, 400, 600);

    // Titlebar buried inside lower screen A's 48px top dock (not visible on B):
    // must be pushed down flush below A's dock.
    QTest::newRow("verticalTitlebarUnderLowerDock")
        << QRectF(100, 1105, 400, 600)
        << QList<QRectF> { QRectF(0, 0, 1920, 1080), QRectF(0, 1128, 1920, 1032) }
        << QRectF(100, 1128, 400, 600);

    // Horizontally staggered screens (A lower than B): a window pushed above B
    // while intersecting both B and A must snap to B's top (smallest shift),
    // independent of output order.
    QTest::newRow("staggeredOutputsSmallestTopShift")
        << QRectF(1800, -20, 400, 700)
        << QList<QRectF> { QRectF(1920, 500, 1920, 1080), QRectF(0, 0, 1920, 1080) }
        << QRectF(1800, 0, 400, 700);

    // Half-off-left window whose visible extent is swallowed when a left dock
    // grows (48 -> 100): nudged just enough to keep MinVisibleExtent visible.
    QTest::newRow("leftDockSwallowsHalfOffscreenMargin")
        << QRectF(-732, 200, 800, 600)
        << QList<QRectF> { QRectF(100, 0, 1820, 1080) }
        << QRectF(-680, 200, 800, 600);

    // Half-off-left window with 200px visible when a left dock grows to 100:
    // still has 100px visible, so it stays untouched.
    QTest::newRow("leftDockLeavesHalfOffscreenReachable")
        << QRectF(-600, 200, 800, 600)
        << QList<QRectF> { QRectF(100, 0, 1820, 1080) }
        << QRectF(-600, 200, 800, 600);
}

void TestPlacement::recoverVisibilityAcrossAreas()
{
    QFETCH(QRectF, geometry);
    QFETCH(QList<QRectF>, areas);
    QFETCH(QRectF, expected);

    QCOMPARE(Placement::recoverVisibility(geometry, titlebar(), areas), expected);
}

void TestPlacement::cascadeFollowsDiagonal()
{
    Placement::CascadeSequencer state;

    // The chain steps down-right from the anchor while that slot fits.
    QCOMPARE(state.next(QSizeF(300, 200), area(), 40, QRectF(100, 100, 300, 200)),
             QPointF(140, 140));
}

void TestPlacement::cascadeWrapsToTopWhenBottomReached()
{
    Placement::CascadeSequencer state;
    const QSizeF windowSize(300, 400);

    // Walk the chain one slot at a time until it touches the bottom edge.
    QRectF anchor(100, 100, 300, 400);
    QPointF pos;
    for (int i = 0; i < 8; ++i) {
        pos = state.next(windowSize, area(), 40, anchor);
        anchor.moveTopLeft(pos);
    }

    // (380,380) is the last slot a 400px-high window fits in; the following
    // one has to wrap to the top of the area (a new column that still
    // advances to the right) instead of sliding along the bottom edge.
    QCOMPARE(pos, QPointF(420, 0));
}

void TestPlacement::cascadeWrapsToLeftWhenRightReached()
{
    Placement::CascadeSequencer state;

    // (760,140) overflows to the right and a new column at (760,0) overflows
    // too, so the chain starts a new row at the left edge keeping the
    // vertical advance.
    QCOMPARE(state.next(QSizeF(300, 200), area(), 40, QRectF(720, 100, 300, 200)),
             QPointF(0, 140));
}

void TestPlacement::cascadeRestartsWhenAreaIsSwept()
{
    Placement::CascadeSequencer state;

    // Anchor sits in the bottom-right corner: the diagonal, the new column and
    // the new row all overflow for a 300x200 window, so the cascade restarts
    // one step into the area.
    QCOMPARE(state.next(QSizeF(300, 200), area(), 40, QRectF(700, 600, 300, 200)),
             QPointF(40, 40));
}

void TestPlacement::cascadeKeepsChainingWhenAnchorRepeats()
{
    Placement::CascadeSequencer state;
    const QRectF anchor(100, 100, 300, 200);

    // Same anchor every call (the caller has not re-read the window we just
    // placed): the chain has to keep advancing, not hand out one slot again.
    QCOMPARE(state.next(QSizeF(300, 200), area(), 40, anchor), QPointF(140, 140));
    QCOMPARE(state.next(QSizeF(300, 200), area(), 40, anchor), QPointF(180, 180));
    QCOMPARE(state.next(QSizeF(300, 200), area(), 40, anchor), QPointF(220, 220));
}

void TestPlacement::cascadeBoundsItsOwnOutput()
{
    Placement::CascadeSequencer state;
    const QRectF anchor(700, 600, 300, 200);

    // A window bigger than the screen sweeps the area on the first call, so
    // the restart slot is off-screen: the sequencer has to bound the slot it
    // stores, not just the value it returns.
    QCOMPARE(state.next(QSizeF(1200, 900), area(), 40, anchor), QPointF(0, 0));

    // The next window chains from that bounded slot (one step from it), i.e.
    // the stored state and the value handed out agree. If the unbounded
    // restart slot had been stored, this would have landed at (80, 80).
    QCOMPARE(state.next(QSizeF(200, 100), area(), 40, anchor), QPointF(40, 40));
}

// Same-table coverage for the cases the hand-written slots above cannot express
// compactly: a valid area that does not start at the origin, and windows that
// are bigger than the area in one dimension.
void TestPlacement::cascaded_data()
{
    QTest::addColumn<QRectF>("area");
    QTest::addColumn<QSizeF>("windowSize");
    QTest::addColumn<QRectF>("anchor");
    QTest::addColumn<QPointF>("expected");

    QTest::newRow("diagonal") << area() << QSizeF(300, 200) << QRectF(100, 100, 300, 200)
                               << QPointF(140, 140);

    // Nothing special happens at a non-zero origin: the step stays relative to
    // the anchor and the clamp is expressed in area coordinates.
    QTest::newRow("areaOffsetFromOrigin")
        << QRectF(100, 50, 1000, 800) << QSizeF(300, 200) << QRectF(200, 150, 300, 200)
        << QPointF(240, 190);

    // Bottom wrap has to land on the area's own top edge, not on y == 0.
    QTest::newRow("wrapsToTopOfOffsetArea")
        << QRectF(100, 50, 1000, 800) << QSizeF(300, 400) << QRectF(200, 450, 300, 400)
        << QPointF(240, 50);

    // Wider than the area: no slot fits, so the clamp pins the window to the
    // left edge and the vertical step is what is left to keep windows apart.
    QTest::newRow("oversizedWidth") << QRectF(0, 0, 300, 300) << QSizeF(400, 200)
                                     << QRectF(0, 0, 400, 200) << QPointF(0, 40);

    // Taller than the area: the vertical step is pinned away instead.
    QTest::newRow("oversizedHeight") << QRectF(0, 0, 1000, 200) << QSizeF(300, 400)
                                      << QRectF(100, 100, 300, 400) << QPointF(40, 0);
}

void TestPlacement::cascaded()
{
    QFETCH(QRectF, area);
    QFETCH(QSizeF, windowSize);
    QFETCH(QRectF, anchor);
    QFETCH(QPointF, expected);

    Placement::CascadeSequencer state;
    QCOMPARE(Placement::cascaded(state, area, windowSize, anchor, 40), expected);
}

void TestPlacement::outputLayoutIdOrderIndependent()
{
    const Placement::OutputLayoutEntry a { QStringLiteral("MON-A"), QRectF(0, 0, 1920, 1080) };
    const Placement::OutputLayoutEntry b { QStringLiteral("MON-B"), QRectF(1920, 0, 2560, 1440) };

    const QString id1 = Placement::outputLayoutId({ a, b });
    const QString id2 = Placement::outputLayoutId({ b, a });

    QVERIFY(!id1.isEmpty());
    QVERIFY(id1.contains(QStringLiteral("MON-A@")));
    QVERIFY(id1.contains(QStringLiteral("MON-B@")));
    QCOMPARE(id1, id2);
}

void TestPlacement::outputLayoutIdDetectsChanges()
{
    QVERIFY(Placement::outputLayoutId({}).isEmpty());
    QVERIFY(Placement::outputLayoutId({ { QString(), QRectF(0, 0, 1920, 1080) } }).isEmpty());
    QVERIFY(Placement::outputLayoutId({ { QStringLiteral("MON-A"), QRectF(0, 0, 0, 0) } }).isEmpty());

    const Placement::OutputLayoutEntry a { QStringLiteral("MON-A"), QRectF(0.0, 0.0, 1920, 1080) };
    const Placement::OutputLayoutEntry aNegZero { QStringLiteral("MON-A"), QRectF(-0.0, -0.0, 1920, 1080) };
    const Placement::OutputLayoutEntry b { QStringLiteral("MON-B"), QRectF(1920, 0, 1920, 1080) };
    const Placement::OutputLayoutEntry bMoved { QStringLiteral("MON-B"), QRectF(1920, 100, 1920, 1080) };
    const Placement::OutputLayoutEntry bResized { QStringLiteral("MON-B"), QRectF(1920, 0, 2560, 1440) };
    const Placement::OutputLayoutEntry c { QStringLiteral("MON-C"), QRectF(1920, 0, 1920, 1080) };

    const Placement::OutputLayoutEntry bNoisy { QStringLiteral("MON-B"),
                                               QRectF(1920.0000000001, 0.0, 1920.0, 1080.0) };
    QCOMPARE(Placement::outputLayoutId({ a }), Placement::outputLayoutId({ aNegZero }));
    QCOMPARE(Placement::outputLayoutId({ a, b }), Placement::outputLayoutId({ a, bNoisy }));

    const QString base = Placement::outputLayoutId({ a, b });
    QVERIFY(base != Placement::outputLayoutId({ a }));
    QVERIFY(base != Placement::outputLayoutId({ a, bMoved }));
    QVERIFY(base != Placement::outputLayoutId({ a, bResized }));
    QVERIFY(base != Placement::outputLayoutId({ a, c }));
}

void TestPlacement::shouldRestorePlacementUnmodified()
{
    const Placement::PlacementSnapshotState target { QStringLiteral("MON-B"), 0, 0, 3 };
    const Placement::PlacementSnapshotState current { QStringLiteral("MON-A"), 0, 0, 3 };
    const Placement::PlacementSnapshotState prev { QStringLiteral("MON-A"), 0, 0, 3 };
    const QSet<QString> active { QStringLiteral("MON-A"), QStringLiteral("MON-B") };

    QVERIFY(Placement::shouldRestorePlacement(current, target, std::nullopt, prev, active));
}

void TestPlacement::shouldRestorePlacementBlocksUserMoveResize()
{
    const Placement::PlacementSnapshotState target { QStringLiteral("MON-B"), 0, 0, 3 };
    const Placement::PlacementSnapshotState current { QStringLiteral("MON-A"), 0, 0, 4 };
    const Placement::PlacementSnapshotState prev { QStringLiteral("MON-A"), 0, 0, 4 };
    const QSet<QString> active { QStringLiteral("MON-A"), QStringLiteral("MON-B") };

    QVERIFY(!Placement::shouldRestorePlacement(current, target, std::nullopt, prev, active));
}

void TestPlacement::shouldRestorePlacementBlocksStateOrTileChange()
{
    const Placement::PlacementSnapshotState target { QStringLiteral("MON-B"), 1, 0, 2 };
    const Placement::PlacementSnapshotState currentStateChanged { QStringLiteral("MON-A"), 0, 0, 2 };
    const Placement::PlacementSnapshotState currentTileChanged { QStringLiteral("MON-A"), 3, 2, 2 };
    const Placement::PlacementSnapshotState prev { QStringLiteral("MON-A"), 0, 0, 2 };
    const QSet<QString> active { QStringLiteral("MON-A"), QStringLiteral("MON-B") };

    QVERIFY(!Placement::shouldRestorePlacement(currentStateChanged, target, std::nullopt, prev, active));
    QVERIFY(!Placement::shouldRestorePlacement(currentTileChanged, target, std::nullopt, prev, active));
}

void TestPlacement::shouldRestorePlacementMatchesLastRestore()
{
    const Placement::PlacementSnapshotState target { QStringLiteral("MON-B"), 1, 0, 2 };
    const Placement::PlacementSnapshotState lastRestore { QStringLiteral("MON-A"), 0, 0, 2 };
    const Placement::PlacementSnapshotState current { QStringLiteral("MON-A"), 0, 0, 2 };
    const Placement::PlacementSnapshotState currentMovedOutput { QStringLiteral("MON-C"), 0, 0, 2 };
    const Placement::PlacementSnapshotState prev { QStringLiteral("MON-A"), 0, 0, 2 };
    const QSet<QString> active { QStringLiteral("MON-A"), QStringLiteral("MON-B"), QStringLiteral("MON-C") };

    QVERIFY(Placement::shouldRestorePlacement(current, target, lastRestore, prev, active));
    QVERIFY(!Placement::shouldRestorePlacement(currentMovedOutput, target, lastRestore, prev, active));
}

void TestPlacement::shouldRestorePlacementAllowsEvacuatedOutputFallback()
{
    const Placement::PlacementSnapshotState target { QStringLiteral("MON-B"), 0, 0, 2 };
    const Placement::PlacementSnapshotState current { QStringLiteral("MON-A"), 0, 0, 5 };
    const Placement::PlacementSnapshotState prev { QStringLiteral("MON-C"), 0, 0, 5 };
    const QSet<QString> active { QStringLiteral("MON-A"), QStringLiteral("MON-B") };

    QVERIFY(Placement::shouldRestorePlacement(current, target, std::nullopt, prev, active));
}

QTEST_GUILESS_MAIN(TestPlacement)

#include "main.moc"
