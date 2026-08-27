// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wsgdamagetracker_p.h"
#include "wsgviewport_p.h"

WAYLIB_SERVER_USE_NAMESPACE

#include <QMatrix4x4>
#include <QRegion>
#include <QTest>
#include <QTransform>
#include <QVector>
#include <QtMath>
#include <utility>

static QRegion toQRegion(const pixman_region32_t *region)
{
    QRegion result;
    if (!region)
        return result;
    int count = 0;
    const pixman_box32_t *boxes = pixman_region32_rectangles(region, &count);
    for (int i = 0; i < count; ++i) {
        result +=
            QRect(boxes[i].x1, boxes[i].y1, boxes[i].x2 - boxes[i].x1, boxes[i].y2 - boxes[i].y1);
    }
    return result;
}

static QRegion toQRegion(const WPixmanRegion &region)
{
    return toQRegion(region.native());
}

static QRegion toQRegion(const QRegion &region)
{
    return region;
}

static QString regionStr(const QRegion &r)
{
    if (r.isEmpty())
        return QStringLiteral("<empty>");
    QString s;
    for (const QRect &rect : r) {
        if (!s.isEmpty())
            s += QLatin1Char(' ');
        s += QStringLiteral("[%1,%2 %3x%4]")
                 .arg(rect.x())
                 .arg(rect.y())
                 .arg(rect.width())
                 .arg(rect.height());
    }
    return s;
}

static QMatrix4x4 sceneToBuffer(const WSGViewport &v, const QSize &buf, qreal dpr = 1.0)
{
    QTransform t;
    const auto outputSize = QSizeF(buf) / dpr;
    const QRectF sourceRect = v.sourceRect();
    const QRectF targetRect = v.targetRect();
    if (sourceRect.isValid())
        t.translate(-sourceRect.x(), -sourceRect.y());
    if (targetRect.isValid())
        t.translate(targetRect.x(), targetRect.y());
    if (sourceRect.isValid()) {
        t.scale(outputSize.width() / sourceRect.width(),
                outputSize.height() / sourceRect.height());
    }
    if (targetRect.isValid()) {
        t.scale(targetRect.width() / outputSize.width(),
                targetRect.height() / outputSize.height());
    }
    QMatrix4x4 scale;
    scale.scale(dpr, dpr);
    return scale * (QMatrix4x4(t) * v.renderMatrix());
}

static QRect targetSceneRectFor(const QMatrix4x4 &sceneToBuffer, const QRectF &sourceRect,
                                const QSize &pixelSize)
{
    QRect extent;
    if (sourceRect.isValid())
        extent = outerAligned(sourceRect);

    bool invertible = false;
    const QMatrix4x4 bufferToScene = sceneToBuffer.inverted(&invertible);
    if (invertible && !pixelSize.isEmpty()) {
        const QRectF bufferRect(QPointF(0, 0), QSizeF(pixelSize));
        const QRect mapped = outerAligned(bufferToScene.mapRect(bufferRect));
        if (!mapped.isEmpty())
            extent = extent.isEmpty() ? mapped : extent.united(mapped);
    }
    return extent;
}

// Independent test-side mapping for the native scissor contract. The batch
// renderer has its own implementation; this one only derives the expected
// device rect from the projection and target viewport.
static QRect sceneRectToNativeScissor(const QMatrix4x4 &projectionWithNativeNDC,
                                      const QRect &viewportRect, const QRectF &bbox)
{
    if (bbox.isEmpty())
        return { };

    const QMatrix4x4 &m = projectionWithNativeNDC;
    if (!qFuzzyIsNull(m(3, 0)) || !qFuzzyIsNull(m(3, 1)))
        return { };

    const bool noRotate = qFuzzyIsNull(m(0, 1)) && qFuzzyIsNull(m(1, 0));
    const bool isRotate90 = qFuzzyIsNull(m(0, 0)) && qFuzzyIsNull(m(1, 1));
    if (!noRotate && !isRotate90)
        return { };

    const qreal invW = qFuzzyIsNull(m(3, 3)) ? 1.0 : 1.0 / m(3, 3);
    qreal fx1, fy1, fx2, fy2;
    if (noRotate) {
        fx1 = (bbox.left() * m(0, 0) + m(0, 3)) * invW;
        fy1 = (bbox.bottom() * m(1, 1) + m(1, 3)) * invW;
        fx2 = (bbox.right() * m(0, 0) + m(0, 3)) * invW;
        fy2 = (bbox.top() * m(1, 1) + m(1, 3)) * invW;
    } else {
        fx1 = (bbox.bottom() * m(0, 1) + m(0, 3)) * invW;
        fy1 = (bbox.left() * m(1, 0) + m(1, 3)) * invW;
        fx2 = (bbox.top() * m(0, 1) + m(0, 3)) * invW;
        fy2 = (bbox.right() * m(1, 0) + m(1, 3)) * invW;
    }

    if (fx1 > fx2)
        qSwap(fx1, fx2);
    if (fy1 > fy2)
        qSwap(fy1, fy2);

    const qint32 ix1 = viewportRect.x() + qFloor((fx1 + 1) * viewportRect.width() * 0.5);
    const qint32 iy1 = viewportRect.y() + qFloor((fy1 + 1) * viewportRect.height() * 0.5);
    const qint32 ix2 = viewportRect.x() + qCeil((fx2 + 1) * viewportRect.width() * 0.5);
    const qint32 iy2 = viewportRect.y() + qCeil((fy2 + 1) * viewportRect.height() * 0.5);
    return QRect(ix1, iy1, ix2 - ix1, iy2 - iy1).intersected(viewportRect);
}

#define COMPARE_REGION(actual, expected)                                                \
    do {                                                                                \
        const QRegion _gdtActual = toQRegion(actual);                                   \
        const QRegion _gdtExpected = toQRegion(expected);                               \
        QVERIFY2((_gdtActual ^ _gdtExpected).isEmpty(),                                 \
                 qPrintable(QStringLiteral("actual=%1 expected=%2")                     \
                                .arg(regionStr(_gdtActual), regionStr(_gdtExpected)))); \
    } while (0)

// What the renderer repaints: the content damage widened by the backdrop
// samples the tracker reported. The widening changes nothing on screen, it is
// GPU work only, so the content damage itself stays untouched.
static WPixmanRegion redrawRegionForBackdropSamples(const WPixmanRegion &redraw,
                                                    const QList<QRect> &samples)
{
    if (redraw.isEmpty() || samples.isEmpty())
        return redraw;

    WPixmanRegion grown = redraw;
    bool added = true;
    while (added) {
        added = false;
        for (const QRect &sample : samples) {
            if (!grown.intersects(sample.adjusted(-1, -1, 1, 1)))
                continue;
            if ((WPixmanRegion(sample) - grown).isEmpty())
                continue;
            grown += sample;
            added = true;
        }
    }
    return grown;
}

static WPixmanRegion redrawRegion(const WSGDamageTracker &tracker, const WSGViewport *viewport)
{
    return redrawRegionForBackdropSamples(viewport->damageRegion().region,
                                          tracker.visibleBackdropSamples());
}

class TestTracker : public WSGDamageTracker
{
public:
    TestTracker(WSGDamageNode *root = nullptr)
        : WSGDamageTracker(root)
        , viewport(std::make_shared<WSGViewport>())
    {
        addViewport(viewport);
    }

    QRegion commit()
    {
        WSGDamageTracker::commit();
        const QRegion result = redrawRegion(*this, viewport.get()).toQRegion();
        viewport->finishFrame();
        return result;
    }

    std::shared_ptr<WSGViewport> viewport;
};

class WSGDamageGraphTest : public QObject
{
    Q_OBJECT

private slots:
    void regionBooleanParity();
    void regionCopyMoveAndNativeHandle();
    void regionTransformMapping();
    void regionMatrixMapping();
    void regionTransformParityWithQRegion();
    void emptyCommit();
    void addGeometry();
    void idempotentCommit();
    void settleWithoutViewportDamage();
    void fullViewportSkipsAccumulation();
    void removeGeometry();
    void addRemoveSameFrame();
    void moveGeometryRect();
    void resizeGeometry();
    void partialContentDamage();
    void contentDamageClippedToBounds();
    void clipIntersectsGeometryBounds();
    void clipScrollKeepsUnclippedLocalBounds();
    void clipResizeDamagesCrescent();
    void clipDoesNotOccludeOutside();
    void nestedClips();
    void emptyClipHidesContent();
    void clippedSubtreeContentChangesWakeWalk();
    void contentDirtyClippedToClipNode();
    void clipValidAndVisibleFollowClip();
    void clipBackdropVisibleStaysInsideClip();
    void nonRectangularClipClipsBoundsWithoutOpaque();
    void roundedClipInnerOmitsCorners();
    void waylandOpaqueRegionPunchesBehind();
    void hideShow();
    void hiddenSubtreeDefersChanges();
    void hiddenEmptyGeometryRevealsAfterShow();
    void clipExpansionRevealsGeometryThatGainedContent();
    void suppressedMatrixSurvivesUnrelatedVisibilityWalk();
    void viewportScissorMappingUsesViewportOriginAndSize();
    void clippedSubtreeChangesWakeWalk();
    void deferredTransformReplaysOnShow();
    void inactiveSubtreeFollowsMovedAncestor();
    void emptySubtreeIgnoresOwnChanges();
    void opacityBlockedSubtreeStaysLocal();
    void opacityBlockedDescendantChangesStayLocal();
    void clippedOutContentChangesWakeWalk();
    void clippedOutTransformChangesWakeWalk();
    void clippedOutContentAppearanceWakesWalk();
    void nestedClipContentAppearanceWakesWalk();
    void blockedSubtreeClipChangeStaysLocal();
    void occludedNodeKeepsValidWorldData();
    void clippedOutClipChangeReachesClip();
    void aggregateProxyIsOrdinaryGeometry();
    void hideShowSameFrame();
    void hideThenRemoveWithoutCommit();
    void translateTransform();
    void nestedTransforms();
    void scaleTransform();
    void rotate90();
    void rotate45Conservative();
    void ancestorScaleAnimationMarksOldAndNewEachFrame();
    void oneLogicalPixelAtOutputEdgeIsCovered();
    void sceneOutputRectForTranslatedOutput();
    void sceneOutputRectForHighDpi();
    void sceneOutputRectForRotatedOutput();
    void sceneOutputRectForSingularFallsBackToSource();
    void siblingOcclusionFullyCovered();
    void siblingOcclusionPartial();
    void transparentDoesNotOcclude();
    void parentGeometryBehindChildren();
    void occludedRegionReported();
    void insertBetweenSiblings();
    void reparent();
    void raiseLowersZOrder();
    void fullyOpaqueFlag();
    void opaqueRegionUpdate();
    void contentLocalDirtyFollowsBox();
    void multipleDirtyRegions();
    void destroySubtree();
    void basicNodeGrouping();
    void parentHideHidesChildren();
    void fractionalTranslationOverestimates();
    void moveOpaqueRevealsBehind();
    void movingFrontDoesNotDamageCleanBackWhole();
    void contentDamageUnderOpaqueSibling();
    void partiallyOccludedMoveAvoidsOpaqueFront();
    void fullyOccludedMoveProducesNoDamage();
    void zeroSizeGeometry();
    void negativeCoordinates();
    void deepTree();
    void setMatrixIdentityNoDamage();
    void geometryChildrenZOrder();
    void nonAxisAlignedDropsOpaque();
    void matrix4x4();
    void firstCommitAppearing();
    void contentDirtyOnNewNode();
    void removeUncommittedNode();
    void siblingOrderPaint();
    void nodeAccessorsUseSceneCoordinates();
    void nodeHasContentProperty();
    void worldVisiblePartialOpaqueRegion();
    void worldVisibleTwoOpaqueFronts();
    void worldVisibleLocalizedSubtreeComposition();
    void worldVisibleRaiseReveals();
    void worldVisibleHasContentOff();
    void worldVisibleParentHideClearsChild();
    void worldVisibleUnderTranslation();
    void worldVisibleNestedAndScale();
    void worldVisibleOverlappingOpaqueNodes();
    void worldVisibleNonAxisAlignedFront();
    void worldVisibleAfterGeometryMove();
    void worldVisibleZeroSizeEmpty();
    void worldVisibleRemoveFront();
    void worldVisibleIdempotentSecondCommit();
    void worldVisibleGroupHasNone();
    void worldVisiblePartialChildCover();
    void worldVisibleDeepNested();
    void worldVisibleInsertAndReparent();
    void worldVisibleHideShow();
    void worldVisibleNegativeCoords();
    void worldVisibleRotate90();
    void backdropBehindDamageMatchesAccumulator();
    void backdropUncoveredRegion();
    void backdropPromotesWholeRegion();
    void dirtyMarkReachesRootThroughCleanAncestors();
    void inactiveSubtree_keepsPendingMarkUntilShownAgain();
    void dirtyPropagationHasNoHeightLimit();
    void backdropPromotesWhilePartlyCovered();
    void coveredBackdropIsNotAVisibleSample();
    void backdropSampleReachesBackdropVisitedBefore();
    void backdropPromotionReportsSample();
    void backdropDamageStaysInsideItsBounds();
    void backdropPunchesFrontOpaque();
    void backdropDamagePromotesWholeSampleBounds();
    void backdropDamageOnItsTopRowPromotesItWhole();
    void backdropPromotesOnlyForDamageInsideTheItem_data();
    void backdropPromotesOnlyForDamageInsideTheItem();
    void stackedBackdropsVisibleRegions();
    void stackedBackdropsRecaptureOverlap();
    void stackedBackdropsExclusiveDirtySkipsFront();
    void backdropSeesRemovedSiblingHole();
    void backgroundDamageSurvivesRepeatedCommit();
    void multiOutputDisjointSceneMapping();
    void viewportDirtyUsesVisibleSourceRegion();
    void highDpiScaledOutputMapping();
    void rotatedOutputMapping();
    void singularOutputMapping();
    void viewportRegistrationLifecycle();
};

void WSGDamageGraphTest::regionBooleanParity()
{
    WPixmanRegion a;
    a += QRect(-10, -5, 20, 10);
    a += QRect(20, 5, 8, 12);
    WPixmanRegion b;
    b += QRect(0, -8, 24, 20);
    b += QRect(25, 10, 8, 8);

    const QRegion qa = QRegion(-10, -5, 20, 10) + QRegion(20, 5, 8, 12);
    const QRegion qb = QRegion(0, -8, 24, 20) + QRegion(25, 10, 8, 8);

    COMPARE_REGION(a + b, qa + qb);
    COMPARE_REGION(a & b, qa & qb);
    COMPARE_REGION(a - b, qa - qb);
    QCOMPARE(a.rectCount(), qa.rectCount());
    QCOMPARE(a.boundingRect(), qa.boundingRect());
}

void WSGDamageGraphTest::regionCopyMoveAndNativeHandle()
{
    WPixmanRegion original;
    original += QRect(-20, 3, 7, 9);
    original += QRect(4, 8, 11, 6);

    WPixmanRegion copy(original);
    COMPARE_REGION(copy, original);

    WPixmanRegion moved(std::move(copy));
    COMPARE_REGION(moved, original);
    COMPARE_REGION(copy, QRegion());
    QVERIFY(pixman_region32_equal(moved.native(), original.native()));

    WPixmanRegion assigned;
    assigned = moved;
    COMPARE_REGION(assigned, original);

    WPixmanRegion moveAssigned;
    moveAssigned = std::move(assigned);
    COMPARE_REGION(moveAssigned, original);
    COMPARE_REGION(assigned, QRegion());
}

void WSGDamageGraphTest::regionTransformMapping()
{
    WPixmanRegion region;
    region += QRect(0, 0, 4, 3);
    region += QRect(8, 2, 2, 2);

    COMPARE_REGION(region.mappedOuter(QTransform()), region);
    COMPARE_REGION(region.mappedInner(QTransform()), region);

    const QTransform translation = QTransform::fromTranslate(3, -2);
    const QRegion translated = QRegion(3, -2, 4, 3) + QRegion(11, 0, 2, 2);
    COMPARE_REGION(region.mappedOuter(translation), translated);
    COMPARE_REGION(region.mappedInner(translation), translated);

    const QTransform fractional = QTransform::fromTranslate(0.25, -0.5);
    COMPARE_REGION(region.mappedOuter(fractional), QRegion(0, -1, 5, 4) + QRegion(8, 1, 3, 3));
    COMPARE_REGION(region.mappedInner(fractional), QRegion(1, 0, 3, 2) + QRegion(9, 2, 1, 1));

    QTransform mirrored;
    mirrored.translate(20, 10);
    mirrored.scale(-2, 3);
    COMPARE_REGION(region.mappedOuter(mirrored), QRegion(12, 10, 8, 9) + QRegion(0, 16, 4, 6));
    COMPARE_REGION(region.mappedInner(mirrored), QRegion(12, 10, 8, 9) + QRegion(0, 16, 4, 6));

    QTransform quarterTurn;
    quarterTurn.rotate(90);
    COMPARE_REGION(region.mappedOuter(quarterTurn), QRegion(-3, 0, 3, 4) + QRegion(-4, 8, 2, 2));
    COMPARE_REGION(region.mappedInner(quarterTurn), QRegion(-3, 0, 3, 4) + QRegion(-4, 8, 2, 2));

    QTransform arbitrary;
    arbitrary.rotate(33);
    const WPixmanRegion arbitraryOuter = region.mappedOuter(arbitrary);
    COMPARE_REGION(arbitraryOuter,
                   QRegion(mapOuter(arbitrary, QRectF(0, 0, 4, 3)))
                       + QRegion(mapOuter(arbitrary, QRectF(8, 2, 2, 2))));
    QVERIFY(region.mappedInner(arbitrary).isEmpty());
}

void WSGDamageGraphTest::regionMatrixMapping()
{
    WPixmanRegion region;
    region += QRect(-3, 2, 7, 5);
    region += QRect(10, -4, 3, 6);

    QMatrix4x4 matrix;
    matrix.translate(3.25f, -1.5f);
    matrix.scale(1.5f, 0.5f);

    const QTransform transform = matrix.toTransform();
    COMPARE_REGION(region.mappedOuter(matrix), region.mappedOuter(transform));
    COMPARE_REGION(region.mappedInner(matrix), region.mappedInner(transform));

    matrix.setToIdentity();
    matrix.rotate(90, 0, 0, 1);
    COMPARE_REGION(region.mappedOuter(matrix), region.mappedOuter(matrix.toTransform()));
    COMPARE_REGION(region.mappedInner(matrix), region.mappedInner(matrix.toTransform()));
}

void WSGDamageGraphTest::regionTransformParityWithQRegion()
{
    WPixmanRegion region;
    region += QRect(-5, -7, 6, 9);
    region += QRect(0, 0, 4, 3);
    region += QRect(8, 2, 2, 2);
    const QRegion qtRegion = region.toQRegion();
    COMPARE_REGION(region, qtRegion);

    QList<QTransform> exactTransforms{
        QTransform(),
        QTransform::fromTranslate(3, -2),
        QTransform::fromScale(2, 3),
        QTransform::fromScale(-2, 1),
    };
    QTransform quarterTurn;
    quarterTurn.rotate(90);
    exactTransforms.append(quarterTurn);
    QTransform halfTurn;
    halfTurn.rotate(180);
    exactTransforms.append(halfTurn);
    for (const QTransform &t : std::as_const(exactTransforms)) {
        const QRegion expected = t.map(qtRegion);
        COMPARE_REGION(region.mappedOuter(t), expected);
        COMPARE_REGION(region.mappedInner(t), expected);
    }

    // Fractional/rotated transforms: Qt rounds to nearest; damage is an
    // over-approximation and opaque an under-approximation of it.
    QList<QTransform> fuzzyTransforms{
        QTransform::fromTranslate(0.25, -0.5),
        QTransform::fromScale(1.5, 0.5),
        quarterTurn * QTransform::fromScale(1.5, 2.0),
    };
    QTransform arbitrary;
    arbitrary.rotate(33);
    for (const QTransform &t : std::as_const(fuzzyTransforms)) {
        const QRegion qtMapped = t.map(qtRegion);
        QVERIFY2((qtMapped - toQRegion(region.mappedOuter(t))).isEmpty(),
                 qPrintable(
                     QStringLiteral("damage %1 misses Qt %2")
                         .arg(regionStr(region.mappedOuter(t).toQRegion()), regionStr(qtMapped))));
        QVERIFY2((toQRegion(region.mappedInner(t)) - qtMapped).isEmpty(),
                 qPrintable(
                     QStringLiteral("opaque %1 escapes Qt %2")
                         .arg(regionStr(region.mappedInner(t).toQRegion()), regionStr(qtMapped))));
    }

    // QMatrix4x4 has no map(QRegion); it must match its 2D projection and
    // cover the mapped bounding rect.
    QMatrix4x4 matrix;
    matrix.translate(3.25f, -1.5f);
    matrix.rotate(90, 0, 0, 1);
    matrix.scale(1.5f, 0.5f);
    COMPARE_REGION(region.mappedOuter(matrix), region.mappedOuter(matrix.toTransform()));
    COMPARE_REGION(region.mappedInner(matrix), region.mappedInner(matrix.toTransform()));
    QVERIFY((qtRegion.intersects(matrix.mapRect(region.boundingRect()))));
    QVERIFY(
        (toQRegion(region.mappedOuter(matrix)) - matrix.mapRect(region.boundingRect())).isEmpty());
}

void WSGDamageGraphTest::emptyCommit()
{
    WSGDamageNode root;
    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::addGeometry()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(10, 20, 30, 40));
    root.appendChild(g);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(10, 20, 30, 40));
    QCOMPARE(g->worldBounds(), QRect(10, 20, 30, 40));
}

void WSGDamageGraphTest::idempotentCommit()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 50, 50));
    root.appendChild(g);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 50, 50));
    COMPARE_REGION(tracker.commit(), QRegion());
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::settleWithoutViewportDamage()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(10, 20, 30, 40));
    root.appendChild(g);

    WSGDamageTracker tracker(&root);
    QVERIFY(g->isDirty());
    tracker.commit();
    QVERIFY(!g->isDirty());
    QCOMPARE(g->worldBounds(), QRect(10, 20, 30, 40));
}

void WSGDamageGraphTest::fullViewportSkipsAccumulation()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(10, 20, 30, 40));
    root.appendChild(g);

    auto viewport = std::make_shared<WSGViewport>();
    viewport->markFull();
    WSGDamageTracker tracker(&root);
    tracker.addViewport(viewport);
    tracker.commit();

    QVERIFY(viewport->isFull());
    QVERIFY(redrawRegion(tracker, viewport.get()).isEmpty());
    QVERIFY(viewport->isFull());

    // A skipped full viewport still establishes the scene baseline at frame end.
    viewport->finishFrame();
    tracker.commit();
    QVERIFY(!viewport->isFull());
    COMPARE_REGION(redrawRegion(tracker, viewport.get()), QRegion());
    viewport->finishFrame();

    g->setBoundingRect(QRectF(20, 20, 30, 40));
    tracker.commit();
    COMPARE_REGION(redrawRegion(tracker, viewport.get()), QRegion(10, 20, 40, 40));
}

void WSGDamageGraphTest::removeGeometry()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(5, 5, 10, 10));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();

    root.removeChild(g);
    COMPARE_REGION(tracker.commit(), QRegion(5, 5, 10, 10));
    delete g;
}

void WSGDamageGraphTest::addRemoveSameFrame()
{
    WSGDamageNode root;
    TestTracker tracker(&root);
    tracker.commit();

    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 40, 40));
    root.appendChild(g);
    root.removeChild(g);
    delete g;

    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::moveGeometryRect()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();

    g->setBoundingRect(QRectF(50, 50, 20, 20));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20) + QRegion(50, 50, 20, 20));
}

void WSGDamageGraphTest::resizeGeometry()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 10, 10));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();

    g->setBoundingRect(QRectF(0, 0, 30, 10));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 30, 10));
}

void WSGDamageGraphTest::partialContentDamage()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 100, 100));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(0, 0, 100, 100));

    g->markContentDirty(QRect(10, 15, 4, 5));
    COMPARE_REGION(tracker.commit(), QRegion(10, 15, 4, 5));
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(0, 0, 100, 100));
}

void WSGDamageGraphTest::contentDamageClippedToBounds()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();

    g->markContentDirty(QRect(-10, -10, 15, 15));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 5, 5));
}

void WSGDamageGraphTest::clipIntersectsGeometryBounds()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(0, 0, 40, 30));
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 100, 100));
    clip->appendChild(g);
    root.appendChild(clip);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 40, 30));
    QCOMPARE(g->boundingRect(), QRectF(0, 0, 100, 100));
    QCOMPARE(g->worldBounds(), QRect(0, 0, 40, 30));
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(0, 0, 40, 30));
    COMPARE_REGION(g->worldValidRegion(), QRegion(0, 0, 40, 30));
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::clipScrollKeepsUnclippedLocalBounds()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(0, 0, 100, 50));
    auto *tr = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    tr->appendChild(g);
    clip->appendChild(tr);
    root.appendChild(clip);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20));

    tr->setTranslation(0, 30);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20) + QRegion(0, 30, 20, 20));
    QCOMPARE(g->boundingRect(), QRectF(0, 0, 20, 20));
    QCOMPARE(g->worldBounds(), QRect(0, 30, 20, 20));

    tr->setTranslation(0, 80);
    COMPARE_REGION(tracker.commit(), QRegion(0, 30, 20, 20));
    // Clipped out: world data stays valid (bounds are clipped to empty), so
    // consumers can use it for culling; the unclipped local bounds stay
    // available for reveal accounting.
    QVERIFY(!g->isWorldDataDirty());
    QCOMPARE(g->worldBounds(), QRect());
    COMPARE_REGION(g->worldVisibleRegion(), QRegion());
    QCOMPARE(WSGDamageNodeTestAccess::localSubtreeBounds(g), QRect(0, 0, 20, 20));
}

void WSGDamageGraphTest::clipResizeDamagesCrescent()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(0, 0, 100, 100));
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 200, 200));
    clip->appendChild(g);
    root.appendChild(clip);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 100, 100));

    clip->setClipRect(QRectF(0, 0, 50, 50));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 100, 100));
    QCOMPARE(g->worldBounds(), QRect(0, 0, 50, 50));
}

void WSGDamageGraphTest::clipDoesNotOccludeOutside()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 100, 100));
    back->setFullyOpaque(true);
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(0, 0, 50, 50));
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 100, 100));
    front->setFullyOpaque(true);
    clip->appendChild(front);
    root.appendChild(back);
    root.appendChild(clip);

    TestTracker tracker(&root);
    tracker.commit();
    QCOMPARE(front->worldBounds(), QRect(0, 0, 50, 50));
    COMPARE_REGION(front->worldOpaqueRegion(), QRegion(0, 0, 50, 50));
    COMPARE_REGION(front->worldVisibleRegion(), QRegion(0, 0, 50, 50));
    COMPARE_REGION(front->worldValidRegion(), QRegion(0, 0, 50, 50));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(0, 0, 100, 100) - QRegion(0, 0, 50, 50));
    COMPARE_REGION(back->worldValidRegion(), QRegion(0, 0, 100, 100));

    back->markContentDirty(QRect(0, 0, 100, 100));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 100, 100) - QRegion(0, 0, 50, 50));
}

void WSGDamageGraphTest::nestedClips()
{
    WSGDamageNode root;
    auto *outer = new WSGDamageClipNode;
    outer->setClipRect(QRectF(0, 0, 100, 100));
    auto *inner = new WSGDamageClipNode;
    inner->setClipRect(QRectF(50, 50, 100, 100));
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 200, 200));
    inner->appendChild(g);
    outer->appendChild(inner);
    root.appendChild(outer);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(50, 50, 50, 50));
    QCOMPARE(g->worldBounds(), QRect(50, 50, 50, 50));
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(50, 50, 50, 50));
    COMPARE_REGION(g->worldValidRegion(), QRegion(50, 50, 50, 50));
}

void WSGDamageGraphTest::emptyClipHidesContent()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(0, 0, 40, 40));
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 80, 80));
    clip->appendChild(g);
    root.appendChild(clip);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 40, 40));

    clip->setClipRect(QRectF());
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 40, 40));
    QVERIFY(!g->isWorldDataDirty());
    QCOMPARE(g->worldBounds(), QRect());
    COMPARE_REGION(g->worldVisibleRegion(), QRegion());
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::clippedSubtreeContentChangesWakeWalk()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(0, 0, 40, 40));
    auto *group = new WSGDamageNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(80, 0, 20, 20));
    group->appendChild(g);
    clip->appendChild(group);
    root.appendChild(clip);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!g->isWorldDataDirty());
    QCOMPARE(g->worldBounds(), QRect());

    // Content changes wake the walk (the clip verdict is geometric and must
    // be re-tested); they still produce no damage outside the clip.
    g->markContentDirty(QRect(0, 0, 10, 10));
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!g->isDirty());
    QVERIFY(!g->isWorldDataDirty());

    g->setBoundingRect(QRectF(10, 10, 20, 20));
    COMPARE_REGION(tracker.commit(), QRegion(10, 10, 20, 20));
    QCOMPARE(g->worldBounds(), QRect(10, 10, 20, 20));
}

void WSGDamageGraphTest::contentDirtyClippedToClipNode()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(10, 10, 20, 20));
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 100, 100));
    clip->appendChild(g);
    root.appendChild(clip);

    TestTracker tracker(&root);
    tracker.commit();

    g->markContentDirty(QRect(0, 0, 100, 100));
    COMPARE_REGION(tracker.commit(), QRegion(10, 10, 20, 20));
}

void WSGDamageGraphTest::clipValidAndVisibleFollowClip()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(10, 20, 30, 40));
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 200, 200));
    g->setFullyOpaque(true);
    clip->appendChild(g);
    root.appendChild(clip);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(10, 20, 30, 40));
    COMPARE_REGION(g->worldValidRegion(), QRegion(10, 20, 30, 40));

    clip->setClipRect(QRectF(10, 20, 10, 10));
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(10, 20, 10, 10));
    COMPARE_REGION(g->worldValidRegion(), QRegion(10, 20, 10, 10));
}

void WSGDamageGraphTest::clipBackdropVisibleStaysInsideClip()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 100, 100));
    back->setFullyOpaque(true);
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(20, 20, 40, 40));
    auto *glass = new WSGDamageBackdropNode;
    glass->setBoundingRect(QRectF(0, 0, 100, 100));
    clip->appendChild(glass);
    root.appendChild(back);
    root.appendChild(clip);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(glass->worldVisibleRegion(), QRegion(20, 20, 40, 40));
    COMPARE_REGION(glass->worldValidRegion(), QRegion(20, 20, 40, 40));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(0, 0, 100, 100));
    COMPARE_REGION(back->worldValidRegion(), QRegion(0, 0, 100, 100) - QRegion(20, 20, 40, 40));
}

void WSGDamageGraphTest::nonRectangularClipClipsBoundsWithoutOpaque()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 100, 100));
    back->setFullyOpaque(true);
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(0, 0, 50, 50));
    clip->setIsRectangular(false);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 100, 100));
    front->setFullyOpaque(true);
    clip->appendChild(front);
    root.appendChild(back);
    root.appendChild(clip);

    TestTracker tracker(&root);
    tracker.commit();
    QCOMPARE(front->worldBounds(), QRect(0, 0, 50, 50));
    COMPARE_REGION(front->worldOpaqueRegion(), QRegion());
    COMPARE_REGION(front->worldVisibleRegion(), QRegion(0, 0, 50, 50));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(0, 0, 100, 100));

    back->markContentDirty(QRect(0, 0, 100, 100));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 100, 100));

    clip->setIsRectangular(true);
    tracker.commit();
    COMPARE_REGION(front->worldOpaqueRegion(), QRegion(0, 0, 50, 50));
    back->markContentDirty(QRect(0, 0, 100, 100));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 100, 100) - QRegion(0, 0, 50, 50));
}

void WSGDamageGraphTest::roundedClipInnerOmitsCorners()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 100, 100));
    back->setFullyOpaque(true);
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(0, 0, 50, 50));
    clip->setIsRectangular(false);
    clip->setRadius(10);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 100, 100));
    front->setFullyOpaque(true);
    clip->appendChild(front);
    root.appendChild(back);
    root.appendChild(clip);

    TestTracker tracker(&root);
    tracker.commit();
    QCOMPARE(front->worldBounds(), QRect(0, 0, 50, 50));
    const QRegion inner = QRegion(0, 0, 50, 50) - QRect(0, 0, 10, 10) - QRect(40, 0, 10, 10)
        - QRect(0, 40, 10, 10) - QRect(40, 40, 10, 10);
    COMPARE_REGION(front->worldOpaqueRegion(), inner);
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(0, 0, 100, 100) - inner);

    back->markContentDirty(QRect(0, 0, 100, 100));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 100, 100) - inner);
}

void WSGDamageGraphTest::waylandOpaqueRegionPunchesBehind()
{
    // Client opaque_region is (0,0,80,50) on a 100x50 surface placed at (10,20).
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 200, 200));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(10, 20, 100, 50));
    front->setOpaqueRegion(QRegion(0, 0, 80, 50));
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(front->worldOpaqueRegion(), QRegion(10, 20, 80, 50));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(0, 0, 200, 200) - QRegion(10, 20, 80, 50));

    back->markContentDirty(QRect(0, 0, 200, 200));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 200, 200) - QRegion(10, 20, 80, 50));
}

void WSGDamageGraphTest::hideShow()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(8, 8, 16, 16));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();

    g->setVisible(false);
    COMPARE_REGION(tracker.commit(), QRegion(8, 8, 16, 16));

    COMPARE_REGION(tracker.commit(), QRegion());

    g->setVisible(true);
    COMPARE_REGION(tracker.commit(), QRegion(8, 8, 16, 16));
}

void WSGDamageGraphTest::hiddenSubtreeDefersChanges()
{
    WSGDamageNode root;
    auto *group = new WSGDamageNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    group->appendChild(g);
    root.appendChild(group);

    TestTracker tracker(&root);
    tracker.commit();
    group->setVisible(false);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20));

    g->setBoundingRect(QRectF(100, 0, 20, 20));
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(g->isDirty());

    group->setVisible(true);
    COMPARE_REGION(tracker.commit(), QRegion(100, 0, 20, 20));
    QCOMPARE(g->worldBounds(), QRect(100, 0, 20, 20));
}

void WSGDamageGraphTest::hiddenEmptyGeometryRevealsAfterShow()
{
    // A hidden subtree caches "nothing below can show up" on the blocker and
    // on the intermediate grouping nodes. When a descendant's bounds go from
    // empty to content while hidden, the reveal must drop those caches all the
    // way up: otherwise the walk stops at the intermediate node and never
    // replays the geometry dirty bit retained below it.
    WSGDamageNode root;
    auto *blocker = new WSGDamageNode;
    auto *inner = new WSGDamageNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF());
    inner->appendChild(g);
    blocker->appendChild(inner);
    root.appendChild(blocker);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());

    blocker->setVisible(false);
    COMPARE_REGION(tracker.commit(), QRegion());

    g->setBoundingRect(QRectF(0, 0, 10, 10));
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(g->isDirty());

    blocker->setVisible(true);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));
    QCOMPARE(g->worldBounds(), QRect(0, 0, 10, 10));
}

void WSGDamageGraphTest::suppressedMatrixSurvivesUnrelatedVisibilityWalk()
{
    // A DirtyMatrix suppressed because the subtree cannot draw is kept on the
    // node for its next walk. A later, unrelated shape change runs the
    // visibility pass, which visits every node: committing a node the damage
    // walk did not process must not drop that retained bit, or the next reveal
    // uses a stale world transform.
    WSGDamageNode root;
    auto *unrelated = new WSGDamageGeometryNode;
    unrelated->setBoundingRect(QRectF(0, 0, 10, 10));
    root.appendChild(unrelated);

    auto *outer = new WSGDamageTransformNode;
    auto *inner = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 10, 10));
    inner->appendChild(g);
    outer->appendChild(inner);
    root.appendChild(outer);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));

    // Empty geometry: the inner branch is content-free but still visible.
    g->setBoundingRect(QRectF());
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));

    // Suppressed: nothing can draw below, so no walk is woken.
    inner->setTranslation(100, 0);
    COMPARE_REGION(tracker.commit(), QRegion());

    // An unrelated shape change runs the visibility walk over every node.
    unrelated->setBoundingRect(QRectF(1000, 1000, 20, 20));
    COMPARE_REGION(tracker.commit(),
                   QRegion(0, 0, 10, 10) + QRegion(1000, 1000, 20, 20));

    g->setBoundingRect(QRectF(0, 0, 10, 10));
    COMPARE_REGION(tracker.commit(), QRegion(100, 0, 10, 10));
    QCOMPARE(g->worldBounds(), QRect(100, 0, 10, 10));
}

void WSGDamageGraphTest::viewportScissorMappingUsesViewportOriginAndSize()
{
    // The projection maps the scene to full NDC and the viewport rect places it
    // in the target, so the damage scissor must use that rect's origin and
    // size, not the whole target.
    QMatrix4x4 projection;
    projection.ortho(0, 100, 100, 0, -1, 1);

    const QRect full = sceneRectToNativeScissor(projection, QRect(0, 0, 200, 100),
                                                QRectF(0, 0, 10, 10));
    const QRect viewport = sceneRectToNativeScissor(projection, QRect(100, 0, 100, 100),
                                                    QRectF(0, 0, 10, 10));
    QCOMPARE(full, QRect(0, 90, 20, 10));
    QCOMPARE(viewport, QRect(100, 90, 10, 10));
}

void WSGDamageGraphTest::clipExpansionRevealsGeometryThatGainedContent()
{
    // The same cache problem through an ancestor clip: while culled, a bounds
    // change below still has to drop the ancestors' caches so that expanding
    // the clip reaches the retained geometry instead of stopping at the
    // intermediate node.
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(100, 100, 40, 40));
    root.appendChild(clip);
    auto *mover = new WSGDamageTransformNode;
    mover->setTranslation(200, 200);
    clip->appendChild(mover);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF());
    mover->appendChild(g);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());

    g->setBoundingRect(QRectF(0, 0, 10, 10));
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!g->isDirty());
    QVERIFY(!g->isWorldDataDirty());
    QCOMPARE(g->worldBounds(), QRect());

    clip->setClipRect(QRectF(0, 0, 300, 300));
    COMPARE_REGION(tracker.commit(), QRegion(200, 200, 10, 10));
    QCOMPARE(g->worldBounds(), QRect(200, 200, 10, 10));
}

void WSGDamageGraphTest::clippedSubtreeChangesWakeWalk()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(200, 200, 40, 40));
    root.appendChild(clip);
    auto *group = new WSGDamageTransformNode;
    clip->appendChild(group);
    QVector<WSGDamageGeometryNode *> geos;
    for (int i = 0; i < 8; ++i) {
        auto *g = new WSGDamageGeometryNode;
        g->setBoundingRect(QRectF(0, i * 20, 20, 20));
        group->appendChild(g);
        geos.append(g);
    }

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());
    for (auto *g : std::as_const(geos)) {
        QVERIFY(!g->isWorldDataDirty());
        QCOMPARE(g->worldBounds(), QRect());
    }

    // A content change below a clipped-out subtree wakes the walk: the clip
    // verdict is geometric and must be re-tested, not carried across frames.
    for (int round = 0; round < 3; ++round) {
        geos.first()->markContentDirty(QRect(0, 0, 20, 20));
        QVERIFY(root.isDirty());
        COMPARE_REGION(tracker.commit(), QRegion());
        QVERIFY(!geos.first()->isDirty());
        QVERIFY(!geos.first()->isWorldDataDirty());
    }
    WSGDamageNodeTestAccess::resetWalkCount();
    geos.first()->markContentDirty(QRect(0, 0, 20, 20));
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(WSGDamageNodeTestAccess::walkCount() > 0);
}

void WSGDamageGraphTest::deferredTransformReplaysOnShow()
{
    WSGDamageNode root;
    auto *group = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 10, 10));
    group->appendChild(g);
    root.appendChild(group);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));

    group->setVisible(false);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));

    // The transform changed while hidden; showing the group must place the
    // child at the new position, not the cached one.
    group->setTranslation(50, 60);
    COMPARE_REGION(tracker.commit(), QRegion());

    group->setVisible(true);
    COMPARE_REGION(tracker.commit(), QRegion(50, 60, 10, 10));
    QCOMPARE(g->worldBounds(), QRect(50, 60, 10, 10));
}

void WSGDamageGraphTest::inactiveSubtreeFollowsMovedAncestor()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 10, 10));
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));

    // Hide the child: the erase damage covers its old area and its world data
    // becomes invalid for consumers.
    g->setVisible(false);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));
    QVERIFY(g->isWorldDataDirty());

    // The ancestor moves while the child is dormant and no walk delivers that
    // change to the subtree (what the compositor does when the lockscreen is
    // moved to another output while its caret blinks). A reveal that trusts
    // the cached ancestor transform damages the pre-move position.
    QMatrix4x4 moved;
    moved.translate(100, 0);
    WSGDamageNodeTestAccess::setTransformMatrixWithoutDirty(tr, moved);

    g->setVisible(true);
    COMPARE_REGION(tracker.commit(), QRegion(100, 0, 10, 10));
    QCOMPARE(g->worldBounds(), QRect(100, 0, 10, 10));
}

void WSGDamageGraphTest::emptySubtreeIgnoresOwnChanges()
{
    WSGDamageNode root;
    auto *group = new WSGDamageTransformNode;
    root.appendChild(group);
    auto *zero = new WSGDamageGeometryNode;
    zero->setBoundingRect(QRectF(0, 0, 0, 0));
    group->appendChild(zero);
    auto *hidden = new WSGDamageGeometryNode;
    hidden->setBoundingRect(QRectF(0, 0, 10, 10));
    hidden->setVisible(false);
    group->appendChild(hidden);

    TestTracker tracker(&root);
    QVERIFY(tracker.commit().isEmpty());

    // Nothing below the group can be seen: animating the group itself must
    // not wake the tree at all, let alone walk the (invisible) children.
    WSGDamageNodeTestAccess::resetWalkCount();
    for (int i = 1; i <= 3; ++i) {
        group->setTranslation(i * 10, 0);
        QVERIFY(!root.isDirty());
        QVERIFY(tracker.commit().isEmpty());
    }
    QCOMPARE(WSGDamageNodeTestAccess::walkCount(), quint64(0));

    // Giving the subtree content wakes the walk and paints it at the current
    // position.
    zero->setBoundingRect(QRectF(0, 0, 10, 10));
    COMPARE_REGION(tracker.commit(), QRegion(30, 0, 10, 10));
}

void WSGDamageGraphTest::opacityBlockedSubtreeStaysLocal()
{
    WSGDamageNode root;
    auto *blocker = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    blocker->appendChild(g);
    root.appendChild(blocker);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20));

    blocker->setVisible(false);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20));
    QVERIFY(!root.isDirty());

    // An opacity-blocked subtree draws nothing: edits inside it, and its own
    // transform, must not wake the damage walk at all.
    WSGDamageNodeTestAccess::resetWalkCount();
    g->markContentDirty(QRect(0, 0, 20, 20));
    blocker->setTranslation(40, 40);
    QVERIFY(!root.isDirty());
    COMPARE_REGION(tracker.commit(), QRegion());
    QCOMPARE(WSGDamageNodeTestAccess::walkCount(), quint64(0));

    // Unblocking replays the deferred work at the new position.
    blocker->setVisible(true);
    COMPARE_REGION(tracker.commit(), QRegion(40, 40, 20, 20));
}

void WSGDamageGraphTest::opacityBlockedDescendantChangesStayLocal()
{
    WSGDamageNode root;
    auto *blocker = new WSGDamageTransformNode;
    auto *inner = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 10, 10));
    inner->appendChild(g);
    blocker->appendChild(inner);
    root.appendChild(blocker);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));

    blocker->setVisible(false);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));
    QVERIFY(!root.isDirty());

    // A transform change deep inside a blocked subtree is the common case (a
    // hardware cursor's item moving under a hidden layer): it must be recorded
    // on the node and never reach the root.
    WSGDamageNodeTestAccess::resetWalkCount();
    for (int i = 1; i <= 3; ++i) {
        inner->setTranslation(i * 40, 0);
        QVERIFY(!root.isDirty());
        QVERIFY(tracker.commit().isEmpty());
    }
    QCOMPARE(WSGDamageNodeTestAccess::walkCount(), quint64(0));

    // Coming back refreshes the whole subtree at its current values.
    blocker->setVisible(true);
    COMPARE_REGION(tracker.commit(), QRegion(120, 0, 10, 10));

    // Once unblocked, the subtree damages normally again.
    inner->setTranslation(200, 0);
    COMPARE_REGION(tracker.commit(), QRegion(120, 0, 10, 10) + QRegion(200, 0, 10, 10));
}

void WSGDamageGraphTest::clippedOutContentChangesWakeWalk()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(100, 100, 40, 40));
    root.appendChild(clip);
    auto *group = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    group->appendChild(g);
    clip->appendChild(group);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!root.isDirty());

    // Content and opaque-region changes keep the world data valid and wake
    // the walk, but produce no damage while the node is outside the clip.
    WSGDamageNodeTestAccess::resetWalkCount();
    g->markContentDirty(QRect(0, 0, 20, 20));
    g->setOpaqueRegion(QRegion(0, 0, 20, 20));
    QVERIFY(root.isDirty());
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(WSGDamageNodeTestAccess::walkCount() > 0);
    QVERIFY(!g->isDirty());
    QVERIFY(!g->isWorldDataDirty());
    QCOMPARE(g->worldBounds(), QRect());

    // Geometry can move content into the clip: that still propagates.
    group->setTranslation(120, 120);
    COMPARE_REGION(tracker.commit(), QRegion(120, 120, 20, 20));
}

void WSGDamageGraphTest::clippedOutTransformChangesWakeWalk()
{
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(100, 100, 40, 40));
    root.appendChild(clip);
    auto *group = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    group->appendChild(g);
    clip->appendChild(group);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!root.isDirty());

    // Moving a clipped-out subtree around outside the clip is still invisible,
    // but the walk re-runs (clip is geometric, not a cached invisibility).
    WSGDamageNodeTestAccess::resetWalkCount();
    for (int i = 1; i <= 3; ++i) {
        group->setTranslation(i * 30, 0);
        QVERIFY(root.isDirty());
        QVERIFY(tracker.commit().isEmpty());
    }
    QVERIFY(WSGDamageNodeTestAccess::walkCount() > 0);

    // Moving it into the clip wakes the walk and paints the visible part.
    group->setTranslation(130, 110);
    COMPARE_REGION(tracker.commit(), QRegion(130, 110, 10, 20));

    // And a bounds change deep inside a culled subtree is tested the same way.
    WSGDamageNode root2;
    auto *clip2 = new WSGDamageClipNode;
    clip2->setClipRect(QRectF(100, 100, 40, 40));
    root2.appendChild(clip2);
    auto *g2 = new WSGDamageGeometryNode;
    g2->setBoundingRect(QRectF(0, 0, 20, 20));
    clip2->appendChild(g2);

    TestTracker tracker2(&root2);
    COMPARE_REGION(tracker2.commit(), QRegion());
    QVERIFY(!root2.isDirty());

    g2->markContentDirty(QRect(0, 0, 20, 20));
    g2->setBoundingRect(QRectF(0, 0, 20, 30));   // still outside
    QVERIFY(root2.isDirty());
    QVERIFY(tracker2.commit().isEmpty());
    QVERIFY(!g2->isWorldDataDirty());
    QCOMPARE(g2->worldBounds(), QRect());

    g2->setBoundingRect(QRectF(0, 0, 120, 120)); // reaches the clip
    COMPARE_REGION(tracker2.commit(), QRegion(100, 100, 20, 20));
}

void WSGDamageGraphTest::clippedOutClipChangeReachesClip()
{
    WSGDamageNode root;
    auto *outer = new WSGDamageClipNode;
    outer->setClipRect(QRectF(0, 0, 200, 200));
    root.appendChild(outer);
    auto *inner = new WSGDamageClipNode;
    inner->setClipRect(QRectF(1000, 1000, 40, 40));
    outer->appendChild(inner);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    inner->appendChild(g);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!root.isDirty());

    // The inner clip culled its whole subtree. Moving that same clip over the
    // content must wake the walk even though the content does not intersect
    // the old clip.
    inner->setClipRect(QRectF(0, 0, 40, 40));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20));
}

void WSGDamageGraphTest::clippedOutContentAppearanceWakesWalk()
{
    // hasContent() false -> true is the event the old clip cache suppressed:
    // the subtree had no drawable content while it was clipped out.
    WSGDamageNode root;
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(100, 100, 40, 40));
    root.appendChild(clip);
    auto *group = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setHasContent(false);
    group->appendChild(g);
    clip->appendChild(group);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!root.isDirty());
    QVERIFY(!g->isWorldDataDirty());
    QCOMPARE(g->worldBounds(), QRect());

    g->setBoundingRect(QRectF(0, 0, 20, 20));
    g->setHasContent(true);
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!g->isWorldDataDirty());
    QCOMPARE(g->worldBounds(), QRect());

    // The clip is re-tested with the new content: moving it in reveals.
    group->setTranslation(100, 100);
    COMPARE_REGION(tracker.commit(), QRegion(100, 100, 20, 20));
    QCOMPARE(g->worldBounds(), QRect(100, 100, 20, 20));
}

void WSGDamageGraphTest::nestedClipContentAppearanceWakesWalk()
{
    // The appearance must wake through both clip levels; an intermediate
    // clipped-out node must not stop the re-test.
    WSGDamageNode root;
    auto *outer = new WSGDamageClipNode;
    outer->setClipRect(QRectF(0, 0, 200, 200));
    root.appendChild(outer);
    auto *inner = new WSGDamageClipNode;
    inner->setClipRect(QRectF(1000, 1000, 40, 40));
    outer->appendChild(inner);
    auto *g = new WSGDamageGeometryNode;
    g->setHasContent(false);
    inner->appendChild(g);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!g->isWorldDataDirty());
    QCOMPARE(g->worldBounds(), QRect());

    g->setBoundingRect(QRectF(0, 0, 20, 20));
    g->setHasContent(true);
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(!g->isWorldDataDirty());
    QCOMPARE(g->worldBounds(), QRect());

    inner->setClipRect(QRectF(0, 0, 40, 40));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20));
    QCOMPARE(g->worldBounds(), QRect(0, 0, 20, 20));
}

void WSGDamageGraphTest::blockedSubtreeClipChangeStaysLocal()
{
    // Structural pruning (opacity) still suppresses clip geometry changes;
    // the retained DirtyGeometry is replayed when the gate opens.
    WSGDamageNode root;
    auto *blocker = new WSGDamageNode;
    blocker->setVisible(false);
    auto *clip = new WSGDamageClipNode;
    clip->setClipRect(QRectF(0, 0, 40, 40));
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(100, 100, 20, 20));
    clip->appendChild(g);
    blocker->appendChild(clip);
    root.appendChild(blocker);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());

    WSGDamageNodeTestAccess::resetWalkCount();
    clip->setClipRect(QRectF(0, 0, 200, 200));
    QVERIFY(!root.isDirty());
    COMPARE_REGION(tracker.commit(), QRegion());
    QCOMPARE(WSGDamageNodeTestAccess::walkCount(), quint64(0));

    blocker->setVisible(true);
    COMPARE_REGION(tracker.commit(), QRegion(100, 100, 20, 20));
    QCOMPARE(g->worldBounds(), QRect(100, 100, 20, 20));
}

void WSGDamageGraphTest::occludedNodeKeepsValidWorldData()
{
    // Occlusion is a coverage result: the world data stays valid and the walk
    // keeps running for covered content.
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 40, 40));
    auto *frontGroup = new WSGDamageTransformNode;
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 40, 40));
    front->setFullyOpaque(true);
    frontGroup->appendChild(front);
    root.appendChild(back);
    root.appendChild(frontGroup);

    TestTracker tracker(&root);
    tracker.commit();
    QCOMPARE(back->worldBounds(), QRect(0, 0, 40, 40));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion());
    QVERIFY(!back->isWorldDataDirty());

    WSGDamageNodeTestAccess::resetWalkCount();
    back->markContentDirty(QRect(0, 0, 40, 40));
    COMPARE_REGION(tracker.commit(), QRegion());
    QVERIFY(WSGDamageNodeTestAccess::walkCount() > 0);
    QVERIFY(!back->isWorldDataDirty());

    // Moving the occluder reveals the covered node.
    frontGroup->setTranslation(100, 0);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 40, 40) + QRegion(100, 0, 40, 40));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(0, 0, 40, 40));
}

void WSGDamageGraphTest::aggregateProxyIsOrdinaryGeometry()
{
    WSGDamageNode root;
    auto *group = new WSGDamageTransformNode;
    group->setTranslation(20, 30);
    auto *proxy = new WSGDamageGeometryNode;
    proxy->setBoundingRect(QRectF(0, 0, 100, 80));
    group->appendChild(proxy);
    root.appendChild(group);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(20, 30, 100, 80));
    QCOMPARE(proxy->worldBounds(), QRect(20, 30, 100, 80));

    proxy->markContentDirty(QRect(0, 0, 100, 80));
    COMPARE_REGION(tracker.commit(), QRegion(20, 30, 100, 80));

    group->setTranslation(200, 30);
    COMPARE_REGION(tracker.commit(), QRegion(20, 30, 100, 80) + QRegion(200, 30, 100, 80));
    QCOMPARE(proxy->worldBounds(), QRect(200, 30, 100, 80));
}

void WSGDamageGraphTest::hideShowSameFrame()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 12, 12));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();

    g->setVisible(false);
    g->setVisible(true);
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::hideThenRemoveWithoutCommit()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(1, 2, 3, 4));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();

    g->setVisible(false);
    root.removeChild(g);
    COMPARE_REGION(tracker.commit(), QRegion(1, 2, 3, 4));
    delete g;
}

void WSGDamageGraphTest::translateTransform()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    tr->setTranslation(10, 20);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 5, 6));
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(10, 20, 5, 6));

    tr->setTranslation(40, 20);
    COMPARE_REGION(tracker.commit(), QRegion(10, 20, 5, 6) + QRegion(40, 20, 5, 6));
}

void WSGDamageGraphTest::nestedTransforms()
{
    WSGDamageNode root;
    auto *a = new WSGDamageTransformNode;
    a->setTranslation(10, 0);
    auto *b = new WSGDamageTransformNode;
    b->setTranslation(0, 20);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(1, 2, 3, 4));
    b->appendChild(g);
    a->appendChild(b);
    root.appendChild(a);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(11, 22, 3, 4));
}

void WSGDamageGraphTest::scaleTransform()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    tr->setScale(2, 3);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(1, 1, 4, 2));
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(2, 3, 8, 6));
}

void WSGDamageGraphTest::rotate90()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    QTransform t;
    t.translate(50, 50);
    t.rotate(90);
    t.translate(-50, -50);
    tr->setMatrix(t);

    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(40, 40, 20, 10));
    g->setFullyOpaque(true);
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(g->worldBounds()));
    QVERIFY(isAxisAligned(g->worldTransform().toTransform()));
    COMPARE_REGION(g->worldOpaqueRegion(), QRegion(g->worldBounds()));
}

void WSGDamageGraphTest::rotate45Conservative()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    QTransform t;
    t.translate(100, 100);
    t.rotate(45);
    t.translate(-50, -50);
    tr->setMatrix(t);

    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 100, 100));
    g->setFullyOpaque(true);
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    const QRegion d = tracker.commit();
    const QRect aabb = g->worldBounds();
    COMPARE_REGION(d, QRegion(aabb));
    // Must not claim opacity under a non-axis-aligned transform.
    COMPARE_REGION(g->worldOpaqueRegion(), QRegion());
}

void WSGDamageGraphTest::ancestorScaleAnimationMarksOldAndNewEachFrame()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(10, 10, 20, 20));
    g->setFullyOpaque(true);
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(10, 10, 20, 20));

    // A scale animation on the ancestor repaints the child at both its old and
    // its new position on every frame; marking only the latest matrix would
    // leave the previous frame's pixels stale.
    tr->setScale(1.5, 1.5);
    {
        const QRegion damage = tracker.commit();
        const QString msg = QStringLiteral("scale 1.5 => %1").arg(regionStr(damage));
        QVERIFY2((QRegion(10, 10, 20, 20) - damage).isEmpty(), qPrintable(msg));
        QVERIFY2((QRegion(15, 15, 30, 30) - damage).isEmpty(), qPrintable(msg));
    }

    tr->setScale(2.0, 2.0);
    {
        const QRegion damage = tracker.commit();
        const QString msg = QStringLiteral("scale 2.0 => %1").arg(regionStr(damage));
        QVERIFY2((QRegion(15, 15, 30, 30) - damage).isEmpty(), qPrintable(msg));
        QVERIFY2((QRegion(20, 20, 40, 40) - damage).isEmpty(), qPrintable(msg));
    }

    tr->setScale(1.0, 1.0);
    {
        const QRegion damage = tracker.commit();
        const QString msg = QStringLiteral("scale 1.0 => %1").arg(regionStr(damage));
        QVERIFY2((QRegion(20, 20, 40, 40) - damage).isEmpty(), qPrintable(msg));
        QVERIFY2((QRegion(10, 10, 20, 20) - damage).isEmpty(), qPrintable(msg));
    }
}

void WSGDamageGraphTest::oneLogicalPixelAtOutputEdgeIsCovered()
{
    // eDP-1 on the target machine: 1440x960 logical, 2880x1920 buffer, DPR 2.
    // Go through the batch renderer's scissor mapping instead of
    // re-deriving it from the tracker: this is the scissor the batch renderer
    // clips the damage pass with.
    const QRect deviceRect(0, 0, 2880, 1920);
    QMatrix4x4 projection;
    projection.setToIdentity();
    projection(0, 0) = 2.0 / 1440.0;
    projection(0, 3) = -1.0;
    projection(1, 1) = 2.0 / 960.0;
    projection(1, 3) = -1.0;

    const QRect bottom = sceneRectToNativeScissor(projection, deviceRect,
                                                  QRectF(0, 959, 1440, 1));
    const QRect right = sceneRectToNativeScissor(projection, deviceRect,
                                                 QRectF(1439, 0, 1, 960));
    const QString msg = QStringLiteral("bottom=[%1,%2 %3x%4] right=[%5,%6 %7x%8]")
                            .arg(bottom.x())
                            .arg(bottom.y())
                            .arg(bottom.width())
                            .arg(bottom.height())
                            .arg(right.x())
                            .arg(right.y())
                            .arg(right.width())
                            .arg(right.height());

    // A 1 logical pixel row/column on the last edge must keep its physical
    // row/column in the native scissor; rounding it inward leaves a stale line.
    QVERIFY2(bottom.contains(QRect(0, deviceRect.height() - 1, deviceRect.width(), 1)),
             qPrintable(msg));
    QVERIFY2(right.contains(QRect(deviceRect.width() - 1, 0, 1, deviceRect.height())),
             qPrintable(msg));
}

void WSGDamageGraphTest::sceneOutputRectForTranslatedOutput()
{
    const QSize buffer(1920, 1080);

    WSGViewport primary;
    primary.setRenderParameters(QMatrix4x4(), QRectF(0, 0, 1920, 1080));
    QCOMPARE(targetSceneRectFor(sceneToBuffer(primary, buffer), primary.sourceRect(), buffer),
             QRect(0, 0, 1920, 1080));

    // The secondary output's damage rects live at x >= 1920 in scene
    // coordinates; clipping them against (0,0,pixelSize/dpr) drops them all.
    WSGViewport secondary;
    secondary.setRenderParameters(QMatrix4x4(), QRectF(1920, 0, 1920, 1080));
    QCOMPARE(targetSceneRectFor(sceneToBuffer(secondary, buffer), secondary.sourceRect(), buffer),
             QRect(1920, 0, 1920, 1080));
}

void WSGDamageGraphTest::sceneOutputRectForHighDpi()
{
    WSGViewport viewport;
    viewport.setRenderParameters(QMatrix4x4(), QRectF(0, 0, 1440, 960));
    const QSize buffer(2880, 1920);
    QCOMPARE(targetSceneRectFor(sceneToBuffer(viewport, buffer, 2.0), viewport.sourceRect(), buffer),
             QRect(0, 0, 1440, 960));
}

void WSGDamageGraphTest::sceneOutputRectForRotatedOutput()
{
    QMatrix4x4 rotation;
    rotation.rotate(90, 0, 0, 1);
    const QSize buffer(1920, 1080);

    // With a source rect it is the scene region the output displays, in scene
    // coordinates. Its union with the buffer inverse image must contain both;
    // either alone drops damage (the target or the blur panel) under rotation.
    WSGViewport sourced;
    sourced.setRenderParameters(rotation, QRectF(1920, 0, 1920, 1080));
    const QMatrix4x4 sourcedBuffer = sceneToBuffer(sourced, buffer);
    const QRect sourcedExtent = targetSceneRectFor(sourcedBuffer, sourced.sourceRect(), buffer);
    const QRect inverseExtent = targetSceneRectFor(sourcedBuffer, QRectF(), buffer);
    QVERIFY(sourcedExtent.contains(QRect(1920, 0, 1920, 1080)));
    QVERIFY(sourcedExtent.contains(inverseExtent));

    // Without one, fall back to the inverse image of the buffer: mapping the
    // extent through the same transform has to fill the buffer.
    WSGViewport unsourced;
    unsourced.setRenderParameters(rotation);
    const QMatrix4x4 sceneToBufferMatrix = sceneToBuffer(unsourced, buffer);
    const QRect extent = targetSceneRectFor(sceneToBufferMatrix, unsourced.sourceRect(), buffer);
    QVERIFY(extent.isValid());
    const QRect mapped = sceneToBufferMatrix.mapRect(QRectF(extent)).toAlignedRect();
    const QString msg = QStringLiteral("extent=[%1,%2 %3x%4] mapped=[%5,%6 %7x%8]")
                            .arg(extent.x())
                            .arg(extent.y())
                            .arg(extent.width())
                            .arg(extent.height())
                            .arg(mapped.x())
                            .arg(mapped.y())
                            .arg(mapped.width())
                            .arg(mapped.height());
    QVERIFY2(mapped.contains(QRect(QPoint(0, 0), buffer)), qPrintable(msg));
}

void WSGDamageGraphTest::sceneOutputRectForSingularFallsBackToSource()
{
    QMatrix4x4 singular;
    singular.scale(0, 0, 0);
    const QSize buffer(1920, 1080);
    const QRectF source(1920, 0, 1920, 1080);
    // A singular transform cannot map the buffer back; the viewport's own
    // source rect still is the scene extent, including for a secondary output.
    QCOMPARE(targetSceneRectFor(singular, source, buffer), QRect(1920, 0, 1920, 1080));
    QCOMPARE(targetSceneRectFor(singular, source, QSize()), QRect(1920, 0, 1920, 1080));
    // Without a source rect there is nothing correct to clip against; leave
    // the damage unclipped instead of inventing a scene extent.
    QCOMPARE(targetSceneRectFor(singular, QRectF(), buffer), QRect());
    QCOMPARE(targetSceneRectFor(QMatrix4x4(), QRectF(), QSize()), QRect());
}

void WSGDamageGraphTest::siblingOcclusionFullyCovered()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setName(QStringLiteral("back"));
    back->setBoundingRect(QRectF(0, 0, 100, 100));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setName(QStringLiteral("front"));
    front->setBoundingRect(QRectF(0, 0, 100, 100));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    back->markContentDirty(QRect(10, 10, 8, 8));
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::siblingOcclusionPartial()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 100, 100));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(25, 25, 50, 50));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    back->markContentDirty(QRect(0, 0, 10, 10));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10));

    back->markContentDirty(QRect(40, 40, 10, 10));
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::transparentDoesNotOcclude()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 40, 40));
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 40, 40));
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    back->markContentDirty(QRect(2, 2, 4, 4));
    COMPARE_REGION(tracker.commit(), QRegion(2, 2, 4, 4));
}

void WSGDamageGraphTest::parentGeometryBehindChildren()
{
    WSGDamageNode root;
    auto *parent = new WSGDamageGeometryNode;
    parent->setBoundingRect(QRectF(0, 0, 80, 80));
    parent->setFullyOpaque(true);
    auto *child = new WSGDamageGeometryNode;
    child->setBoundingRect(QRectF(0, 0, 80, 80));
    child->setFullyOpaque(true);
    parent->appendChild(child);
    root.appendChild(parent);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 80, 80));
    parent->markContentDirty(QRect(0, 0, 80, 80));
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::occludedRegionReported()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 30, 30));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(10, 0, 30, 30));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    COMPARE_REGION(front->worldVisibleRegion(), QRegion(10, 0, 30, 30));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(0, 0, 10, 30));
}

void WSGDamageGraphTest::insertBetweenSiblings()
{
    WSGDamageNode root;
    auto *a = new WSGDamageGeometryNode;
    a->setBoundingRect(QRectF(0, 0, 10, 10));
    auto *c = new WSGDamageGeometryNode;
    c->setBoundingRect(QRectF(20, 0, 10, 10));
    root.appendChild(a);
    root.appendChild(c);

    TestTracker tracker(&root);
    tracker.commit();

    auto *b = new WSGDamageGeometryNode;
    b->setBoundingRect(QRectF(10, 0, 10, 10));
    root.insertChildBefore(b, c);
    QCOMPARE(a->nextSibling(), b);
    QCOMPARE(b->nextSibling(), c);
    COMPARE_REGION(tracker.commit(), QRegion(10, 0, 10, 10));
}

void WSGDamageGraphTest::reparent()
{
    WSGDamageNode root;
    auto *t1 = new WSGDamageTransformNode;
    t1->setTranslation(0, 0);
    auto *t2 = new WSGDamageTransformNode;
    t2->setTranslation(80, 0);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 10, 10));
    t1->appendChild(g);
    root.appendChild(t1);
    root.appendChild(t2);

    TestTracker tracker(&root);
    tracker.commit();

    t2->appendChild(g);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 10, 10) + QRegion(80, 0, 10, 10));
}

void WSGDamageGraphTest::raiseLowersZOrder()
{
    WSGDamageNode root;
    auto *a = new WSGDamageGeometryNode;
    a->setBoundingRect(QRectF(0, 0, 40, 40));
    a->setFullyOpaque(true);
    auto *b = new WSGDamageGeometryNode;
    b->setBoundingRect(QRectF(0, 0, 40, 40));
    b->setFullyOpaque(true);
    root.appendChild(a);
    root.appendChild(b);

    TestTracker tracker(&root);
    tracker.commit();

    root.appendChild(a); // raise a
    QCOMPARE(static_cast<WSGDamageNode*>(root.lastChild()), static_cast<WSGDamageNode*>(a));
    QCOMPARE(static_cast<WSGDamageNode*>(root.firstChild()), static_cast<WSGDamageNode*>(b));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 40, 40));

    b->markContentDirty(QRect(5, 5, 10, 10));
    COMPARE_REGION(tracker.commit(), QRegion());

    a->markContentDirty(QRect(5, 5, 10, 10));
    COMPARE_REGION(tracker.commit(), QRegion(5, 5, 10, 10));
}

void WSGDamageGraphTest::fullyOpaqueFlag()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 16, 16));
    g->setFullyOpaque(true);
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldOpaqueRegion(), QRegion(0, 0, 16, 16));

    g->setBoundingRect(QRectF(80, 80, 32, 16));
    tracker.commit();
    COMPARE_REGION(g->worldOpaqueRegion(), QRegion(80, 80, 32, 16));
    COMPARE_REGION(g->opaqueRegion(), QRegion(0, 0, 32, 16));
}

void WSGDamageGraphTest::opaqueRegionUpdate()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 40, 40));
    const WPixmanRegion opaqueStrip(0, 0, 10, 40);
    g->setOpaqueRegion(opaqueStrip.native());
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 40, 40));
    root.appendChild(back);
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldOpaqueRegion(), QRegion(0, 0, 10, 40));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(10, 0, 30, 40));

    g->setBoundingRect(QRectF(80, 80, 40, 40));
    tracker.commit();
    COMPARE_REGION(g->worldOpaqueRegion(), QRegion(80, 80, 10, 40));
    COMPARE_REGION(g->opaqueRegion(), QRegion(0, 0, 10, 40));
}

void WSGDamageGraphTest::contentLocalDirtyFollowsBox()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(100, 110, 240, 150));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();

    g->markContentDirty(QRect(12, 24, 26, 20));
    COMPARE_REGION(tracker.commit(), QRegion(112, 134, 26, 20));

    g->setBoundingRect(QRectF(180, 150, 240, 150));
    tracker.commit();
    g->markContentDirty(QRect(12, 24, 26, 20));
    COMPARE_REGION(tracker.commit(), QRegion(192, 174, 26, 20));
}

void WSGDamageGraphTest::multipleDirtyRegions()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 200, 200));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();

    g->markContentDirty(QRect(0, 0, 2, 2));
    g->markContentDirty(QRect(50, 50, 3, 3));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 2, 2) + QRegion(50, 50, 3, 3));
}

void WSGDamageGraphTest::destroySubtree()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(3, 4, 5, 6));
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    tracker.commit();

    delete tr;
    COMPARE_REGION(tracker.commit(), QRegion(3, 4, 5, 6));
}

void WSGDamageGraphTest::basicNodeGrouping()
{
    WSGDamageNode root;
    auto *group = new WSGDamageNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(7, 8, 9, 10));
    group->appendChild(g);
    root.appendChild(group);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(7, 8, 9, 10));
}

void WSGDamageGraphTest::parentHideHidesChildren()
{
    WSGDamageNode root;
    auto *group = new WSGDamageNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    group->appendChild(g);
    root.appendChild(group);

    TestTracker tracker(&root);
    tracker.commit();

    group->setVisible(false);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20));
}

void WSGDamageGraphTest::fractionalTranslationOverestimates()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    QTransform t;
    t.translate(0.4, 0.4);
    tr->setMatrix(t);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 10, 10));
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 11, 11));
}

void WSGDamageGraphTest::moveOpaqueRevealsBehind()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 80, 80));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 80, 80));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    front->setBoundingRect(QRectF(100, 0, 80, 80));
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 80, 80) + QRegion(100, 0, 80, 80));
}

void WSGDamageGraphTest::movingFrontDoesNotDamageCleanBackWhole()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 100, 100));
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(25, 0, 50, 100));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    front->setBoundingRect(QRectF(35, 0, 50, 100));
    const QRegion damage = tracker.commit();
    COMPARE_REGION(WSGDamageNodeTestAccess::ownDamage(back), QRegion());
    COMPARE_REGION(damage, QRegion(25, 0, 60, 100));
}

void WSGDamageGraphTest::contentDamageUnderOpaqueSibling()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 60, 60));
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(20, 20, 20, 20));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    back->markContentDirty(QRect(22, 22, 4, 4));
    // Fully covered by the opaque front sibling: no scene damage escapes.
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::fullyOccludedMoveProducesNoDamage()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(20, 20, 20, 20));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 100, 100));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    back->setBoundingRect(QRectF(60, 20, 20, 20));
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::partiallyOccludedMoveAvoidsOpaqueFront()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(80, 80, 260, 200));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(160, 140, 220, 180));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    back->setBoundingRect(QRectF(100, 100, 260, 200));
    const QRegion expected =
        (QRegion(80, 80, 260, 200) + QRegion(100, 100, 260, 200)) - QRegion(front->worldBounds());
    COMPARE_REGION(tracker.commit(), expected);
}

void WSGDamageGraphTest::zeroSizeGeometry()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(10, 10, 0, 10));
    root.appendChild(g);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::negativeCoordinates()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(-30, -10, 20, 20));
    root.appendChild(g);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(-30, -10, 20, 20));
}

void WSGDamageGraphTest::deepTree()
{
    WSGDamageNode root;
    WSGDamageNode *cur = &root;
    for (int i = 0; i < 32; ++i) {
        auto *t = new WSGDamageTransformNode;
        t->setTranslation(1, 0);
        cur->appendChild(t);
        cur = t;
    }
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 2, 2));
    cur->appendChild(g);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(32, 0, 2, 2));
}

void WSGDamageGraphTest::setMatrixIdentityNoDamage()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    tr->setTranslation(0, 0);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 8, 8));
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    tracker.commit();

    tr->setTranslation(0, 0);
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::geometryChildrenZOrder()
{
    WSGDamageNode root;
    auto *parent = new WSGDamageGeometryNode;
    parent->setBoundingRect(QRectF(0, 0, 50, 50));
    auto *child = new WSGDamageGeometryNode;
    child->setBoundingRect(QRectF(10, 10, 10, 10));
    child->setFullyOpaque(true);
    parent->appendChild(child);
    root.appendChild(parent);

    TestTracker tracker(&root);
    tracker.commit();

    parent->markContentDirty(QRect(10, 10, 10, 10));
    // The opaque child covers the dirty spot: the parent emits nothing.
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::nonAxisAlignedDropsOpaque()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    QTransform t;
    t.rotate(33);
    tr->setMatrix(t);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 80, 80));
    front->setFullyOpaque(true);
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 80, 80));
    tr->appendChild(back);
    tr->appendChild(front);
    root.appendChild(tr);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(front->worldOpaqueRegion(), QRegion());
}

void WSGDamageGraphTest::matrix4x4()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    QMatrix4x4 m;
    m.translate(15, 25);
    tr->setMatrix(m);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 4, 4));
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(15, 25, 4, 4));
}

void WSGDamageGraphTest::siblingOrderPaint()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 40, 40));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 40, 40));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(front->worldVisibleRegion(), QRegion(0, 0, 40, 40));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion());
}

void WSGDamageGraphTest::firstCommitAppearing()
{
    WSGDamageNode root;
    auto *g1 = new WSGDamageGeometryNode;
    g1->setBoundingRect(QRectF(0, 0, 5, 5));
    auto *g2 = new WSGDamageGeometryNode;
    g2->setBoundingRect(QRectF(10, 0, 5, 5));
    root.appendChild(g1);
    root.appendChild(g2);

    TestTracker tracker(&root);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 5, 5) + QRegion(10, 0, 5, 5));
}

void WSGDamageGraphTest::contentDirtyOnNewNode()
{
    WSGDamageNode root;
    TestTracker tracker(&root);
    tracker.commit();

    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    g->markContentDirty(QRect(1, 1, 1, 1));
    root.appendChild(g);
    COMPARE_REGION(tracker.commit(), QRegion(0, 0, 20, 20));
}

void WSGDamageGraphTest::removeUncommittedNode()
{
    WSGDamageNode root;
    auto *keep = new WSGDamageGeometryNode;
    keep->setBoundingRect(QRectF(0, 0, 5, 5));
    root.appendChild(keep);

    TestTracker tracker(&root);
    tracker.commit();

    auto *tmp = new WSGDamageGeometryNode;
    tmp->setBoundingRect(QRectF(100, 100, 5, 5));
    root.appendChild(tmp);
    root.removeChild(tmp);
    delete tmp;
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::nodeAccessorsUseSceneCoordinates()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 10, 10));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(0, 0, 10, 10));
    QCOMPARE(g->worldBounds(), QRect(0, 0, 10, 10));
}

void WSGDamageGraphTest::nodeHasContentProperty()
{
    WSGDamageNode root;
    auto *container = new WSGDamageGeometryNode;
    container->setBoundingRect(QRectF(0, 0, 300, 300));
    container->setHasContent(false); // Acts as a structural container without drawing own pixels

    auto *child = new WSGDamageGeometryNode;
    child->setBoundingRect(QRectF(50, 50, 100, 100));
    container->appendChild(child);
    root.appendChild(container);

    TestTracker tracker(&root);
    // First commit: only child generates damage, container has no own damage
    const QRegion damage1 = tracker.commit();
    COMPARE_REGION(damage1, QRegion(50, 50, 100, 100));
    COMPARE_REGION(WSGDamageNodeTestAccess::ownDamage(container), QRegion());
    QCOMPARE(container->worldBounds(), QRect());
    COMPARE_REGION(container->worldOpaqueRegion(), QRegion());
    COMPARE_REGION(container->worldVisibleRegion(), QRegion());
    COMPARE_REGION(child->worldVisibleRegion(), QRegion(50, 50, 100, 100));

    container->setBoundingRect(QRectF(0, 0, 400, 400));
    const QRegion damage2 = tracker.commit();
    COMPARE_REGION(damage2, QRegion());
    COMPARE_REGION(container->worldVisibleRegion(), QRegion());

    container->setHasContent(true);
    QVERIFY(container->hasContent());
    container->setBoundingRect(QRectF(0, 0, 500, 500));
    const QRegion damage3 = tracker.commit();
    COMPARE_REGION(damage3, QRegion(0, 0, 500, 500));
    COMPARE_REGION(container->worldVisibleRegion(), QRegion(0, 0, 500, 500));
}

void WSGDamageGraphTest::worldVisiblePartialOpaqueRegion()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 40, 40));
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 40, 40));
    const WPixmanRegion opaqueStrip(0, 0, 10, 40);
    front->setOpaqueRegion(opaqueStrip.native());
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(front->worldVisibleRegion(), QRegion(0, 0, 40, 40));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(10, 0, 30, 40));
}

void WSGDamageGraphTest::worldVisibleTwoOpaqueFronts()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 100, 40));
    back->setFullyOpaque(true);
    auto *left = new WSGDamageGeometryNode;
    left->setBoundingRect(QRectF(0, 0, 20, 40));
    left->setFullyOpaque(true);
    auto *right = new WSGDamageGeometryNode;
    right->setBoundingRect(QRectF(80, 0, 20, 40));
    right->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(left);
    root.appendChild(right);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(right->worldVisibleRegion(), QRegion(80, 0, 20, 40));
    COMPARE_REGION(left->worldVisibleRegion(), QRegion(0, 0, 20, 40));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(20, 0, 60, 40));
}

void WSGDamageGraphTest::worldVisibleLocalizedSubtreeComposition()
{
    WSGDamageNode root;
    auto *probe = new WSGDamageGeometryNode;
    probe->setBoundingRect(QRectF(0, 0, 400, 40));

    auto *group = new WSGDamageNode;
    auto *groupBack = new WSGDamageGeometryNode;
    groupBack->setBoundingRect(QRectF(0, 0, 400, 40));
    const WPixmanRegion bottomOpaque(0, 20, 400, 20);
    groupBack->setOpaqueRegion(bottomOpaque.native());
    auto *glass = new WSGDamageBackdropNode;
    const QRect glassBounds(100, 0, 20, 20);
    glass->setBoundingRect(glassBounds);
    glass->setNeedsBackdrop(true);
    group->appendChild(groupBack);
    group->appendChild(glass);

    root.appendChild(probe);
    root.appendChild(group);

    QRegion frontOpaque;
    for (int i = 0; i < 17; ++i) {
        const QRect rect(i * 20, 0, 10, 10);
        auto *front = new WSGDamageGeometryNode;
        front->setBoundingRect(rect);
        front->setFullyOpaque(true);
        root.appendChild(front);
        frontOpaque += rect;
    }

    TestTracker tracker(&root);
    tracker.commit();

    const QRegion bounds(0, 0, 400, 40);
    const QRegion effectiveFront = frontOpaque - glassBounds;
    COMPARE_REGION(groupBack->worldVisibleRegion(), bounds - effectiveFront);
    COMPARE_REGION(groupBack->worldValidRegion(), bounds - glassBounds);
    COMPARE_REGION(probe->worldVisibleRegion(), bounds - effectiveFront - QRegion(0, 20, 400, 20));
    COMPARE_REGION(probe->worldValidRegion(), bounds - glassBounds);
}

void WSGDamageGraphTest::worldVisibleRaiseReveals()
{
    WSGDamageNode root;
    auto *a = new WSGDamageGeometryNode;
    a->setBoundingRect(QRectF(0, 0, 40, 40));
    a->setFullyOpaque(true);
    auto *b = new WSGDamageGeometryNode;
    b->setBoundingRect(QRectF(0, 0, 40, 40));
    b->setFullyOpaque(true);
    root.appendChild(a);
    root.appendChild(b);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(b->worldVisibleRegion(), QRegion(0, 0, 40, 40));
    COMPARE_REGION(a->worldVisibleRegion(), QRegion());

    root.appendChild(a);
    tracker.commit();
    COMPARE_REGION(a->worldVisibleRegion(), QRegion(0, 0, 40, 40));
    COMPARE_REGION(b->worldVisibleRegion(), QRegion());
}

void WSGDamageGraphTest::worldVisibleHasContentOff()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 30, 30));
    g->setFullyOpaque(true);
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(0, 0, 30, 30));

    g->setHasContent(false);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion());
    QCOMPARE(g->worldBounds(), QRect());
    COMPARE_REGION(g->worldOpaqueRegion(), QRegion());
}

void WSGDamageGraphTest::worldVisibleParentHideClearsChild()
{
    WSGDamageNode root;
    auto *group = new WSGDamageNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    group->appendChild(g);
    root.appendChild(group);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(0, 0, 20, 20));
    COMPARE_REGION(group->worldVisibleRegion(), QRegion());

    group->setVisible(false);
    tracker.commit();
    QVERIFY(g->isWorldDataDirty());
    QVERIFY(group->isWorldDataDirty());
}

void WSGDamageGraphTest::worldVisibleUnderTranslation()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    tr->setTranslation(10, 20);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 5, 6));
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(10, 20, 5, 6));

    tr->setTranslation(40, 20);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(40, 20, 5, 6));
}

void WSGDamageGraphTest::worldVisibleNestedAndScale()
{
    WSGDamageNode root;
    auto *a = new WSGDamageTransformNode;
    a->setTranslation(10, 0);
    auto *b = new WSGDamageTransformNode;
    b->setTranslation(0, 20);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(1, 2, 3, 4));
    b->appendChild(g);
    a->appendChild(b);
    root.appendChild(a);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(11, 22, 3, 4));

    WSGDamageNode root2;
    auto *tr = new WSGDamageTransformNode;
    tr->setScale(2, 3);
    auto *s = new WSGDamageGeometryNode;
    s->setBoundingRect(QRectF(1, 1, 4, 2));
    tr->appendChild(s);
    root2.appendChild(tr);
    TestTracker tracker2(&root2);
    tracker2.commit();
    COMPARE_REGION(s->worldVisibleRegion(), QRegion(2, 3, 8, 6));
}

void WSGDamageGraphTest::worldVisibleOverlappingOpaqueNodes()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(160, 140, 220, 180));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(80, 80, 260, 200));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();

    COMPARE_REGION(front->worldVisibleRegion(), QRegion(80, 80, 260, 200));
    COMPARE_REGION(back->worldVisibleRegion(),
                   QRegion(160, 140, 220, 180) - QRegion(80, 80, 260, 200));
}

void WSGDamageGraphTest::worldVisibleNonAxisAlignedFront()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    QTransform t;
    t.rotate(33);
    tr->setMatrix(t);
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 80, 80));
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 80, 80));
    front->setFullyOpaque(true);
    tr->appendChild(back);
    tr->appendChild(front);
    root.appendChild(tr);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(front->worldOpaqueRegion(), QRegion());
    COMPARE_REGION(front->worldVisibleRegion(), QRegion(front->worldBounds()));
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(back->worldBounds()));
}

void WSGDamageGraphTest::worldVisibleAfterGeometryMove()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 20, 20));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(0, 0, 20, 20));

    g->setBoundingRect(QRectF(50, 50, 20, 20));
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(50, 50, 20, 20));
}

void WSGDamageGraphTest::worldVisibleZeroSizeEmpty()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(10, 10, 0, 10));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion());
}

void WSGDamageGraphTest::worldVisibleRemoveFront()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 40, 40));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(0, 0, 40, 40));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(back->worldVisibleRegion(), QRegion());

    root.removeChild(front);
    delete front;
    tracker.commit();
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(0, 0, 40, 40));
}

void WSGDamageGraphTest::worldVisibleIdempotentSecondCommit()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 30, 30));
    back->setFullyOpaque(true);
    auto *front = new WSGDamageGeometryNode;
    front->setBoundingRect(QRectF(10, 0, 30, 30));
    front->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(front);

    TestTracker tracker(&root);
    tracker.commit();
    const QRegion firstFront = toQRegion(front->worldVisibleRegion());
    const QRegion firstBack = toQRegion(back->worldVisibleRegion());
    tracker.commit();
    COMPARE_REGION(front->worldVisibleRegion(), firstFront);
    COMPARE_REGION(back->worldVisibleRegion(), firstBack);
}

void WSGDamageGraphTest::worldVisibleGroupHasNone()
{
    WSGDamageNode root;
    auto *group = new WSGDamageNode;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(7, 8, 9, 10));
    group->appendChild(g);
    root.appendChild(group);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(7, 8, 9, 10));
    COMPARE_REGION(group->worldVisibleRegion(), QRegion());
}

void WSGDamageGraphTest::worldVisiblePartialChildCover()
{
    WSGDamageNode root;
    auto *parent = new WSGDamageGeometryNode;
    parent->setBoundingRect(QRectF(0, 0, 50, 50));
    parent->setFullyOpaque(true);
    auto *child = new WSGDamageGeometryNode;
    child->setBoundingRect(QRectF(10, 10, 10, 10));
    child->setFullyOpaque(true);
    parent->appendChild(child);
    root.appendChild(parent);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(child->worldVisibleRegion(), QRegion(10, 10, 10, 10));
    COMPARE_REGION(parent->worldVisibleRegion(), QRegion(0, 0, 50, 50) - QRegion(10, 10, 10, 10));
}

void WSGDamageGraphTest::worldVisibleDeepNested()
{
    WSGDamageNode root;
    WSGDamageNode *cur = &root;
    for (int i = 0; i < 32; ++i) {
        auto *t = new WSGDamageTransformNode;
        t->setTranslation(1, 0);
        cur->appendChild(t);
        cur = t;
    }
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(0, 0, 2, 2));
    cur->appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(32, 0, 2, 2));
}

void WSGDamageGraphTest::worldVisibleInsertAndReparent()
{
    WSGDamageNode root;
    auto *a = new WSGDamageGeometryNode;
    a->setBoundingRect(QRectF(0, 0, 30, 30));
    a->setFullyOpaque(true);
    auto *c = new WSGDamageGeometryNode;
    c->setBoundingRect(QRectF(0, 0, 30, 30));
    c->setFullyOpaque(true);
    root.appendChild(a);
    root.appendChild(c);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(c->worldVisibleRegion(), QRegion(0, 0, 30, 30));
    COMPARE_REGION(a->worldVisibleRegion(), QRegion());

    auto *b = new WSGDamageGeometryNode;
    b->setBoundingRect(QRectF(10, 0, 10, 30));
    b->setFullyOpaque(true);
    root.insertChildBefore(b, c);
    tracker.commit();
    COMPARE_REGION(c->worldVisibleRegion(), QRegion(0, 0, 30, 30));
    COMPARE_REGION(b->worldVisibleRegion(), QRegion());
    COMPARE_REGION(a->worldVisibleRegion(), QRegion());

    auto *t2 = new WSGDamageTransformNode;
    t2->setTranslation(80, 0);
    root.appendChild(t2);
    t2->appendChild(b);
    tracker.commit();
    COMPARE_REGION(b->worldVisibleRegion(), QRegion(90, 0, 10, 30));
    COMPARE_REGION(c->worldVisibleRegion(), QRegion(0, 0, 30, 30));
    COMPARE_REGION(a->worldVisibleRegion(), QRegion());
}

void WSGDamageGraphTest::worldVisibleHideShow()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(8, 8, 16, 16));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(8, 8, 16, 16));

    g->setVisible(false);
    tracker.commit();
    QVERIFY(g->isWorldDataDirty());

    g->setVisible(true);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(8, 8, 16, 16));
}

void WSGDamageGraphTest::worldVisibleNegativeCoords()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(-30, -10, 20, 20));
    root.appendChild(g);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(-30, -10, 20, 20));
}

void WSGDamageGraphTest::worldVisibleRotate90()
{
    WSGDamageNode root;
    auto *tr = new WSGDamageTransformNode;
    QTransform t;
    t.translate(50, 50);
    t.rotate(90);
    t.translate(-50, -50);
    tr->setMatrix(t);
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(40, 40, 20, 10));
    g->setFullyOpaque(true);
    tr->appendChild(g);
    root.appendChild(tr);

    TestTracker tracker(&root);
    tracker.commit();
    QVERIFY(isAxisAligned(g->worldTransform().toTransform()));
    COMPARE_REGION(g->worldOpaqueRegion(), QRegion(g->worldBounds()));
    COMPARE_REGION(g->worldVisibleRegion(), QRegion(g->worldBounds()));
}

void WSGDamageGraphTest::dirtyPropagationHasNoHeightLimit()
{
    // Dirty marks must reach the root no matter how deep the node sits: the
    // walk can only descend into branches whose ancestors carry DirtySubtree,
    // so any cap on the upward pass silently drops deep content.
    WSGDamageNode root;
    WSGDamageNode *parent = &root;
    WSGDamageGeometryNode *leaf = nullptr;
    constexpr int kDepth = 256;
    for (int i = 0; i < kDepth; ++i) {
        auto *n = new WSGDamageGeometryNode;
        n->setBoundingRect(QRectF(0, 0, 10, 10));
        parent->appendChild(n);
        parent = n;
        leaf = n;
    }
    QVERIFY(leaf);

    TestTracker tracker(&root);
    tracker.commit();

    leaf->markContentDirty(QRect(0, 0, 10, 10));

    int levels = 0;
    for (WSGDamageNode *p = leaf; p; p = p->parent()) {
        if (p != leaf)
            QVERIFY(p->dirty() & WSGDamageNode::DirtySubtree);
        ++levels;
    }
    QCOMPARE(levels, kDepth + 1); // leaf plus every ancestor up to the root

    const QRegion damage = tracker.commit();
    QVERIFY2(damage.contains(QRect(0, 0, 10, 10)),
             qPrintable(QStringLiteral("deep mark produced no damage: %1").arg(damage.isEmpty())));
}

void WSGDamageGraphTest::inactiveSubtree_keepsPendingMarkUntilShownAgain()
{
    // Same shape as the window menu: content sits under a container that can
    // be hidden. Hiding it makes the walk prune the whole subtree, so the
    // pending marks of its descendants survive while the nodes above are
    // cleared. Showing it again must still deliver their damage.
    WSGDamageNode root;
    auto *panel = new WSGDamageGeometryNode;
    panel->setBoundingRect(QRectF(0, 0, 100, 100));
    auto *group = new WSGDamageGeometryNode;
    group->setBoundingRect(QRectF(0, 0, 50, 50));
    auto *leaf = new WSGDamageGeometryNode;
    leaf->setBoundingRect(QRectF(0, 0, 10, 10));
    root.appendChild(panel);
    panel->appendChild(group);
    group->appendChild(leaf);

    TestTracker tracker(&root);
    tracker.commit();

    leaf->markContentDirty(QRect(0, 0, 10, 10));
    panel->setVisible(false);
    tracker.commit(); // prunes the subtree, clears the ancestors above it

    leaf->markContentDirty(QRect(0, 0, 10, 10));
    panel->setVisible(true);
    const QRegion damage = tracker.commit();
    QVERIFY2(damage.contains(QRect(0, 0, 10, 10)),
             qPrintable(QStringLiteral("pending mark lost across hide/show: damage %1")
                            .arg(damage.isEmpty())));
}

void WSGDamageGraphTest::dirtyMarkReachesRootThroughCleanAncestors()
{
    WSGDamageNode root;
    auto *group = new WSGDamageGeometryNode;
    group->setBoundingRect(QRectF(0, 0, 40, 40));
    auto *leaf = new WSGDamageGeometryNode;
    leaf->setBoundingRect(QRectF(0, 0, 10, 10));
    root.appendChild(group);
    group->appendChild(leaf);

    TestTracker tracker(&root);
    tracker.commit(); // settle the tree once

    // A partially consumed walk can leave a node dirty while everything above
    // it is clean (that is what the window menu hit: content marks stopped at
    // an already dirty ancestor and the root never walked the branch).
    WSGDamageNodeTestAccess::setDirty(group, WSGDamageNode::DirtySubtree);

    leaf->markContentDirty(QRect(0, 0, 10, 10));
    const QRegion damage = tracker.commit();
    QVERIFY2(damage.contains(QRect(0, 0, 10, 10)),
             qPrintable(QStringLiteral("damage %1 missing the deep node").arg(damage.isEmpty())));
}

void WSGDamageGraphTest::backdropPromotesWholeRegion()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(20, 20, 40, 40));
    back->setFullyOpaque(true);
    auto *backdrop = new WSGDamageBackdropNode;
    backdrop->setBoundingRect(QRectF(10, 10, 60, 60));
    auto *cover = new WSGDamageGeometryNode;
    cover->setBoundingRect(QRectF(0, 0, 40, 40));
    cover->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(backdrop);
    root.appendChild(cover);

    TestTracker tracker(&root);
    tracker.commit();

    back->markContentDirty(QRect(8, 8, 10, 10));
    // A blur repaints its whole region once anything in its reach changes: its
    // content is rendered offscreen, so a partial refresh cannot be trusted.
    // A cover that hides only part of it changes nothing: the blit still reads
    // the framebuffer, so it must not run on a partially repainted sample.
    COMPARE_REGION(tracker.commit(), QRegion(10, 10, 60, 60));
}

void WSGDamageGraphTest::backdropSampleReachesBackdropVisitedBefore()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 400, 400));
    auto *lower = new WSGDamageBackdropNode;
    lower->setBoundingRect(QRectF(0, 0, 200, 200));
    lower->setRecopyExpansion(QMargins(10, 10, 10, 10)); // copied region (0, 0, 200, 200)
    auto *upper = new WSGDamageBackdropNode;
    upper->setBoundingRect(QRectF(150, 0, 200, 200));
    upper->setRecopyExpansion(QMargins(10, 10, 10, 10)); // copied region (150, 0, 200, 200)
    root.appendChild(back);
    root.appendChild(lower);
    root.appendChild(upper);

    WSGDamageTracker tracker(&root);
    auto viewport = std::make_shared<WSGViewport>();
    tracker.addViewport(viewport);
    tracker.commit();
    viewport->finishFrame();

    // Damage inside the lower item. Promoting its copied region reaches into
    // the upper backdrop, which the front-to-back walk has already visited, so
    // the upper region has to be promoted by the new damage as well: it is
    // about to be redrawn partially and its copy would read the previous frame.
    back->markContentDirty(QRect(10, 10, 10, 10));
    tracker.commit();
    const QRegion damage = redrawRegion(tracker, viewport.get()).toQRegion();
    viewport->finishFrame();

    QVERIFY2((QRegion(0, 0, 200, 200) - damage).isEmpty(),
             qPrintable("lower item not promoted: " + regionStr(damage)));
    QVERIFY2((QRegion(150, 0, 200, 200) - damage).isEmpty(),
             qPrintable("upper item visited before the promotion: " + regionStr(damage)));
}

void WSGDamageGraphTest::backdropPromotionReportsSample()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 200, 200));
    back->setFullyOpaque(true);
    auto *glass = new WSGDamageBackdropNode;
    glass->setBoundingRect(QRectF(50, 50, 100, 100));
    glass->setRecopyExpansion(QMargins(10, 10, 10, 10)); // copied region (50, 50, 100, 100)
    root.appendChild(back);
    root.appendChild(glass);

    WSGDamageTracker tracker(&root);
    auto viewport = std::make_shared<WSGViewport>();
    tracker.addViewport(viewport);
    tracker.commit();
    viewport->finishFrame();

    back->markContentDirty(QRect(60, 60, 2, 2));
    tracker.commit();
    const WPixmanRegion content = viewport->damageRegion().region;
    const WPixmanRegion redraw = redrawRegion(tracker, viewport.get());
    viewport->finishFrame();

    // The blit copies the whole item region it draws, so the GPU has to
    // repaint all of it...
    QVERIFY2((WPixmanRegion(QRect(50, 50, 100, 100)) - redraw).isEmpty(),
             qPrintable("item region missing from the redraw region: " + regionStr(redraw.toQRegion())));
    // ...and the tracker also reports it, so the renderer can batch the
    // widening before it starts drawing instead of relying on the damage.
    QVERIFY2(tracker.visibleBackdropSamples().contains(QRect(50, 50, 100, 100)),
             qPrintable("item region missing from the tracker's list"));
}

void WSGDamageGraphTest::backdropDamageStaysInsideItsBounds()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 200, 200));
    back->setFullyOpaque(true);
    auto *glass = new WSGDamageBackdropNode;
    glass->setBoundingRect(QRectF(50, 50, 100, 100));
    glass->setRecopyExpansion(QMargins(10, 10, 10, 10)); // sample (40, 40, 120, 120)
    root.appendChild(back);
    root.appendChild(glass);

    WSGDamageTracker tracker(&root);
    auto viewport = std::make_shared<WSGViewport>();
    tracker.addViewport(viewport);
    tracker.commit();
    viewport->finishFrame();

    // Behind content changes inside the sampled margin but outside the glass.
    back->markContentDirty(QRect(45, 45, 2, 2));
    tracker.commit();
    const WDamageRegion damage = viewport->damageRegion();
    viewport->finishFrame();

    // The expansion only widens what the blur samples; the blit still paints
    // inside its own bounds. Outside the glass only the changed content is
    // damaged, not the dilated margin.
    const QRegion outside = damage.region.toQRegion() - QRect(50, 50, 100, 100);
    QVERIFY2(outside == QRegion(45, 45, 2, 2),
             qPrintable("backdrop damage escaped its bounds: " + regionStr(damage.region.toQRegion())));
}

void WSGDamageGraphTest::backdropPromotesWhilePartlyCovered()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 200, 200));
    back->setFullyOpaque(true);
    auto *glass = new WSGDamageBackdropNode;
    glass->setBoundingRect(QRectF(50, 50, 100, 100));
    glass->setRecopyExpansion(QMargins(10, 10, 10, 10)); // copied region: (50, 50, 100, 100)
    auto *cover = new WSGDamageGeometryNode;
    cover->setBoundingRect(QRectF(50, 50, 50, 100));
    cover->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(glass);
    root.appendChild(cover);

    WSGDamageTracker tracker(&root);
    auto viewport = std::make_shared<WSGViewport>();
    tracker.addViewport(viewport);
    tracker.commit();
    viewport->finishFrame();

    // The visible part is the right half, (100, 50, 50, 100); that is the
    // region the blit copies.
    const QRect visibleSample(100, 50, 50, 100);

    // A change under the cover only repaints the source the blur reads around
    // it ((60, 60) dilated by 10): the visible sample is outside that reach
    // and stays untouched.
    back->markContentDirty(QRect(60, 60, 2, 2));
    tracker.commit();
    QRegion damage = redrawRegion(tracker, viewport.get()).toQRegion();
    viewport->finishFrame();
    COMPARE_REGION(damage, QRegion(50, 50, 22, 22));

    // A change under the visible part repaints the visible region whole: the
    // blit copies the whole item region out of the framebuffer, so a partial
    // refresh would leave stale content in the rest of it.
    back->markContentDirty(QRect(102, 60, 2, 2));
    tracker.commit();
    damage = redrawRegion(tracker, viewport.get()).toQRegion();
    viewport->finishFrame();
    // The promoted item region plus the part of the change outside it.
    COMPARE_REGION(damage, QRegion(visibleSample) + QRegion(92, 50, 22, 22));
}

void WSGDamageGraphTest::coveredBackdropIsNotAVisibleSample()
{
    WSGDamageNode root;
    auto *wall = new WSGDamageGeometryNode;
    wall->setBoundingRect(QRectF(0, 0, 200, 200));
    wall->setFullyOpaque(true);
    auto *glass = new WSGDamageBackdropNode;
    glass->setBoundingRect(QRectF(50, 50, 100, 100));
    glass->setRecopyExpansion(QMargins(10, 10, 10, 10)); // copied region (50, 50, 100, 100)
    auto *cover = new WSGDamageGeometryNode;
    cover->setBoundingRect(QRectF(0, 0, 200, 200));
    cover->setFullyOpaque(true);
    root.appendChild(wall);
    root.appendChild(glass);
    root.appendChild(cover);

    WSGDamageTracker tracker(&root);
    auto viewport = std::make_shared<WSGViewport>();
    tracker.addViewport(viewport);
    tracker.commit();
    viewport->finishFrame();

    // The blur is fully covered by an opaque node in front: it cannot draw, so
    // it is not a visible backdrop and must not be refreshed.
    QVERIFY2(!tracker.visibleBackdropSamples().contains(QRect(50, 50, 100, 100)),
             qPrintable(QStringLiteral("covered backdrop reported as visible")));

    // Unrelated damage in front must not widen to the hidden region.
    cover->markContentDirty(QRect(60, 60, 2, 2));
    tracker.commit();
    const QRegion redraw = redrawRegion(tracker, viewport.get()).toQRegion();
    viewport->finishFrame();
    COMPARE_REGION(redraw, QRegion(60, 60, 2, 2));

    // Uncovering it brings the region back.
    cover->setVisible(false);
    tracker.commit();
    viewport->finishFrame();
    QVERIFY2(tracker.visibleBackdropSamples().contains(QRect(50, 50, 100, 100)),
             qPrintable(QStringLiteral("uncovered backdrop missing from the sample list")));
}

void WSGDamageGraphTest::backdropPunchesFrontOpaque()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(20, 20, 40, 40));
    back->setFullyOpaque(true);
    auto *backdrop = new WSGDamageBackdropNode;
    backdrop->setBoundingRect(QRectF(10, 10, 60, 60));
    backdrop->setNeedsBackdrop(true);
    auto *cover = new WSGDamageGeometryNode;
    cover->setBoundingRect(QRectF(0, 0, 80, 80));
    cover->setFullyOpaque(true);
    root.appendChild(back);
    root.appendChild(backdrop);
    root.appendChild(cover);

    TestTracker tracker(&root);
    tracker.commit();

    COMPARE_REGION(back->worldVisibleRegion(), QRegion(20, 20, 40, 40));
    COMPARE_REGION(cover->worldVisibleRegion(), QRegion(0, 0, 80, 80));

    backdrop->setFullyOpaque(true);
    tracker.commit();
    COMPARE_REGION(back->worldVisibleRegion(), QRegion(20, 20, 40, 40));

    auto *outside = new WSGDamageGeometryNode;
    outside->setBoundingRect(QRectF(90, 0, 10, 10));
    outside->setFullyOpaque(true);
    root.prependChild(outside);
    auto *outsideCover = new WSGDamageGeometryNode;
    outsideCover->setBoundingRect(QRectF(90, 0, 10, 10));
    outsideCover->setFullyOpaque(true);
    root.appendChild(outsideCover);
    tracker.commit();
    COMPARE_REGION(outside->worldVisibleRegion(), QRegion());
}

void WSGDamageGraphTest::backdropBehindDamageMatchesAccumulator()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 50, 50));
    auto *backdrop = new WSGDamageBackdropNode;
    backdrop->setBoundingRect(QRectF(10, 10, 40, 40));
    backdrop->setNeedsBackdrop(true);
    root.appendChild(back);
    root.appendChild(backdrop);

    TestTracker tracker(&root);
    tracker.commit();
    back->markContentDirty(QRect(5, 5, 8, 8));
    tracker.commit();

    COMPARE_REGION(backdrop->behindDamageRegion(), QRegion(5, 5, 8, 8));
    COMPARE_REGION(WPixmanRegion(backdrop->behindDamageRegion()) & backdrop->worldBounds(),
                   QRegion(10, 10, 3, 3));
}

void WSGDamageGraphTest::backdropUncoveredRegion()
{
    WSGDamageNode root;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(0, 0, 50, 50));
    auto *backdrop = new WSGDamageBackdropNode;
    backdrop->setBoundingRect(QRectF(10, 10, 40, 40));
    backdrop->setNeedsBackdrop(true);
    root.appendChild(back);
    root.appendChild(backdrop);

    TestTracker tracker(&root);
    tracker.commit();
    COMPARE_REGION(back->worldValidRegion(), QRegion(0, 0, 50, 50) - QRegion(10, 10, 40, 40));
    COMPARE_REGION(backdrop->worldValidRegion(), QRegion(10, 10, 40, 40));
}

void WSGDamageGraphTest::stackedBackdropsVisibleRegions()
{
    WSGDamageNode root;
    auto *wall = new WSGDamageGeometryNode;
    wall->setBoundingRect(QRectF(0, 0, 120, 120));
    wall->setFullyOpaque(true);
    auto *backGlass = new WSGDamageBackdropNode;
    backGlass->setBoundingRect(QRectF(0, 0, 80, 80));
    auto *frontGlass = new WSGDamageBackdropNode;
    frontGlass->setBoundingRect(QRectF(40, 40, 80, 80));
    root.appendChild(wall);
    root.appendChild(backGlass);
    root.appendChild(frontGlass);

    TestTracker tracker(&root);
    tracker.commit();

    COMPARE_REGION(backGlass->worldVisibleRegion(), QRegion(0, 0, 80, 80));
    COMPARE_REGION(frontGlass->worldVisibleRegion(), QRegion(40, 40, 80, 80));
    COMPARE_REGION(backGlass->worldValidRegion(),
                   QRegion(0, 0, 80, 80) - QRegion(40, 40, 80, 80));
    COMPARE_REGION(frontGlass->worldValidRegion(), QRegion(40, 40, 80, 80));
    COMPARE_REGION(wall->worldValidRegion(),
                   QRegion(0, 0, 120, 120) - QRegion(0, 0, 80, 80) - QRegion(40, 40, 80, 80));
}

void WSGDamageGraphTest::backdropDamagePromotesWholeSampleBounds()
{
    WSGDamageNode root;
    auto *wall = new WSGDamageGeometryNode;
    wall->setBoundingRect(QRectF(0, 0, 200, 200));
    auto *glass = new WSGDamageBackdropNode;
    glass->setBoundingRect(QRectF(50, 50, 100, 100));
    glass->setRecopyExpansion(QMargins(10, 10, 10, 10)); // copied region: (50, 50, 100, 100)
    root.appendChild(wall);
    root.appendChild(glass);

    WSGDamageTracker tracker(&root);
    auto viewport = std::make_shared<WSGViewport>();
    tracker.addViewport(viewport);

    tracker.commit();
    viewport->finishFrame();

    // Dirty region on wall partially outside the glass bounds. The blit copies
    // its whole item region, so any damage inside it repaints that region; the
    // source can then be copied without any cross-frame capture state.
    wall->markContentDirty(QRect(20, 50, 60, 50));
    tracker.commit();
    const QRegion damage = redrawRegion(tracker, viewport.get()).toQRegion();
    viewport->finishFrame();

    QVERIFY2((QRegion(50, 50, 100, 100) - damage).isEmpty(), qPrintable(regionStr(damage)));
    QVERIFY2((QRegion(20, 50, 60, 50) - damage).isEmpty(), qPrintable(regionStr(damage)));
}

void WSGDamageGraphTest::backdropDamageOnItsTopRowPromotesItWhole()
{
    WSGDamageNode root;
    auto *wall = new WSGDamageGeometryNode;
    wall->setBoundingRect(QRectF(0, 0, 200, 200));
    auto *glass = new WSGDamageBackdropNode;
    glass->setBoundingRect(QRectF(50, 50, 100, 100));
    glass->setRecopyExpansion(QMargins(10, 10, 10, 10)); // copied region: (50, 50, 100, 100)
    root.appendChild(wall);
    root.appendChild(glass);

    WSGDamageTracker tracker(&root);
    auto viewport = std::make_shared<WSGViewport>();
    tracker.addViewport(viewport);

    tracker.commit();
    viewport->finishFrame();

    // Damage covering the item's top row. The blit copies the whole item
    // region, so the region has to be promoted even though only a strip
    // changed: a partial repaint would let the blur read the previous frame.
    wall->markContentDirty(QRect(40, 50, 150, 10));
    tracker.commit();
    const QRegion damage = redrawRegion(tracker, viewport.get()).toQRegion();
    viewport->finishFrame();

    QVERIFY2((QRegion(50, 50, 100, 100) - damage).isEmpty(), qPrintable(regionStr(damage)));
    QVERIFY2((QRegion(40, 50, 150, 10) - damage).isEmpty(), qPrintable(regionStr(damage)));
}

void WSGDamageGraphTest::backdropPromotesOnlyForDamageInsideTheItem_data()
{
    QTest::addColumn<QRect>("damageRect");
    QTest::addColumn<bool>("promoted");

    // The glass copies (50, 50, 100, 100) out of the framebuffer; the recopy
    // margin only dilates the damage of a change inside that region. A change
    // touching the edge still promotes it (bilinear filtering reads one pixel
    // past it); a change outside the margin does not.
    QTest::newRow("inside-top") << QRect(60, 50, 80, 10) << true;
    QTest::newRow("above-touch") << QRect(60, 40, 80, 10) << true;
    QTest::newRow("above-gap-2px") << QRect(60, 38, 80, 10) << false;
    QTest::newRow("inside-bottom") << QRect(60, 140, 80, 10) << true;
    QTest::newRow("below-touch") << QRect(60, 150, 80, 10) << true;
    QTest::newRow("below-gap-2px") << QRect(60, 152, 80, 10) << false;
    QTest::newRow("inside-left") << QRect(50, 60, 10, 80) << true;
    QTest::newRow("left-touch") << QRect(40, 60, 10, 80) << true;
    QTest::newRow("left-gap-2px") << QRect(38, 60, 10, 80) << false;
    QTest::newRow("inside-right") << QRect(140, 60, 10, 80) << true;
    QTest::newRow("right-touch") << QRect(150, 60, 10, 80) << true;
    QTest::newRow("right-gap-2px") << QRect(152, 60, 10, 80) << false;
}

void WSGDamageGraphTest::backdropPromotesOnlyForDamageInsideTheItem()
{
    QFETCH(QRect, damageRect);
    QFETCH(bool, promoted);

    WSGDamageNode root;
    auto *wall = new WSGDamageGeometryNode;
    wall->setBoundingRect(QRectF(0, 0, 200, 200));
    auto *glass = new WSGDamageBackdropNode;
    glass->setBoundingRect(QRectF(50, 50, 100, 100));
    glass->setRecopyExpansion(QMargins(10, 10, 10, 10));
    root.appendChild(wall);
    root.appendChild(glass);

    TestTracker tracker(&root);
    tracker.commit();

    wall->markContentDirty(damageRect);
    const QRegion damage = tracker.commit();
    const QRect sample(50, 50, 100, 100);
    const QString msg = QStringLiteral("damage => %1").arg(regionStr(damage));

    QVERIFY2((QRegion(damageRect) - damage).isEmpty(), qPrintable(msg));
    if (promoted)
        QVERIFY2((QRegion(sample) - damage).isEmpty(), qPrintable(msg));
    else
        QVERIFY2(!damage.intersects(sample), qPrintable(msg));
}

void WSGDamageGraphTest::stackedBackdropsRecaptureOverlap()
{
    WSGDamageNode root;
    auto *wall = new WSGDamageGeometryNode;
    wall->setBoundingRect(QRectF(0, 0, 120, 120));
    wall->setFullyOpaque(true);
    auto *backGlass = new WSGDamageBackdropNode;
    backGlass->setBoundingRect(QRectF(0, 0, 80, 80));
    backGlass->setNeedsBackdrop(true);
    auto *frontGlass = new WSGDamageBackdropNode;
    frontGlass->setBoundingRect(QRectF(40, 40, 80, 80));
    frontGlass->setNeedsBackdrop(true);
    root.appendChild(wall);
    root.appendChild(backGlass);
    root.appendChild(frontGlass);

    TestTracker tracker(&root);
    tracker.commit();
    wall->markContentDirty(QRect(50, 50, 10, 10));
    tracker.commit();

    COMPARE_REGION(WPixmanRegion(backGlass->behindDamageRegion()) & backGlass->worldBounds(),
                   QRegion(50, 50, 10, 10));
    COMPARE_REGION(WPixmanRegion(frontGlass->behindDamageRegion()) & frontGlass->worldBounds(),
                   QRegion(50, 50, 10, 10));
}

void WSGDamageGraphTest::stackedBackdropsExclusiveDirtySkipsFront()
{
    WSGDamageNode root;
    auto *wall = new WSGDamageGeometryNode;
    wall->setBoundingRect(QRectF(0, 0, 120, 120));
    wall->setFullyOpaque(true);
    auto *backGlass = new WSGDamageBackdropNode;
    backGlass->setBoundingRect(QRectF(0, 0, 80, 80));
    backGlass->setNeedsBackdrop(true);
    auto *frontGlass = new WSGDamageBackdropNode;
    frontGlass->setBoundingRect(QRectF(40, 40, 80, 80));
    frontGlass->setNeedsBackdrop(true);
    root.appendChild(wall);
    root.appendChild(backGlass);
    root.appendChild(frontGlass);

    TestTracker tracker(&root);
    tracker.commit();
    wall->markContentDirty(QRect(5, 5, 10, 10));
    tracker.commit();

    COMPARE_REGION(WPixmanRegion(backGlass->behindDamageRegion()) & backGlass->worldBounds(),
                   QRegion(5, 5, 10, 10));
    COMPARE_REGION(WPixmanRegion(frontGlass->behindDamageRegion()) & frontGlass->worldBounds(),
                   QRegion());
}

void WSGDamageGraphTest::backdropSeesRemovedSiblingHole()
{
    // Regression: a node removed BEHIND a backdrop sibling leaves its hole on
    // the grouping parent. Grouping ownDamage must land before children so the
    // backdrop's copy source includes the hole; otherwise the blitter keeps
    // stale pixels of the removed content.
    WSGDamageNode root;
    auto *group = new WSGDamageNode;
    auto *back = new WSGDamageGeometryNode;
    back->setBoundingRect(QRectF(20, 20, 40, 40));
    auto *backdrop = new WSGDamageBackdropNode;
    backdrop->setBoundingRect(QRectF(10, 10, 60, 60));
    backdrop->setNeedsBackdrop(true);
    group->appendChild(back);
    group->appendChild(backdrop);
    root.appendChild(group);

    TestTracker tracker(&root);
    tracker.commit();

    group->removeChild(back);
    const QRegion damage = tracker.commit();
    QVERIFY2((QRegion(20, 20, 40, 40) - damage).isEmpty(), qPrintable(regionStr(damage)));
    COMPARE_REGION(tracker.commit(), QRegion());
}

void WSGDamageGraphTest::backgroundDamageSurvivesRepeatedCommit()
{
    WSGDamageNode root;
    // Simulated background node injected at the front of a downstream source tree
    auto *background = new WSGDamageGeometryNode;
    background->setBoundingRect(QRectF(0, 0, 800, 600));
    root.appendChild(background);

    // Opaque card occluding a portion of the background
    auto *opaqueCard = new WSGDamageGeometryNode;
    opaqueCard->setBoundingRect(QRectF(100, 100, 200, 200));
    opaqueCard->setFullyOpaque(true);
    root.appendChild(opaqueCard);

    // Backdrop/glass node sampling the background
    auto *glass = new WSGDamageBackdropNode;
    glass->setBoundingRect(QRectF(350, 100, 150, 150));
    glass->setRecopyExpansion(QMargins(10, 10, 10, 10));
    root.appendChild(glass);

    WSGDamageTracker tracker(&root);
    auto viewport = std::make_shared<WSGViewport>();
    tracker.addViewport(viewport);

    // Initial frame
    tracker.commit();
    viewport->finishFrame();
    // Dirty regions in the preceding source background:
    // Region A: (150, 150, 50, 50) wholly under opaque card
    // Region B: (380, 120, 40, 40) under the glass (350, 100, 150, 150)
    // Region C: (600, 400, 50, 50) in clear background
    const QRegion dirtA(150, 150, 50, 50);
    const QRegion dirtB(380, 120, 40, 40);
    const QRegion dirtC(600, 400, 50, 50);
    background->markContentDirty(dirtA + dirtB + dirtC);

    tracker.commit();
    const WPixmanRegion damage = redrawRegion(tracker, viewport.get());

    // 1. Occlusion: dirtA must NOT appear in damage
    QVERIFY((damage & WPixmanRegion(dirtA.boundingRect())).isEmpty());

    // 2. Clear background: dirtC must appear in damage
    COMPARE_REGION(damage & WPixmanRegion(dirtC.boundingRect()), dirtC);

    // 3. The glass copies its whole item region: dirtB promotes it.
    QVERIFY((WPixmanRegion(QRect(350, 100, 150, 150)) - damage).isEmpty());

    // 4. Repeated commit in the same frame is idempotent
    tracker.commit();
    COMPARE_REGION(redrawRegion(tracker, viewport.get()), damage);

    viewport->finishFrame();
    // Next idle frame produces no damage
    tracker.commit();
    const WPixmanRegion idleDamage = redrawRegion(tracker, viewport.get());
    viewport->finishFrame();
    QVERIFY(idleDamage.isEmpty());
}

void WSGDamageGraphTest::multiOutputDisjointSceneMapping()
{
    WSGDamageNode root;
    auto *itemScreen1 = new WSGDamageGeometryNode;
    itemScreen1->setBoundingRect(QRectF(100, 100, 80, 80));
    root.appendChild(itemScreen1);

    auto *itemScreen2 = new WSGDamageGeometryNode;
    itemScreen2->setBoundingRect(QRectF(2100, 100, 80, 80));
    root.appendChild(itemScreen2);

    WSGDamageTracker tracker(&root);
    const QSize buf(1920, 1080);
    auto viewport1 = std::make_shared<WSGViewport>();
    viewport1->setRenderParameters(QMatrix4x4(), QRectF(0, 0, 1920, 1080));
    auto viewport2 = std::make_shared<WSGViewport>();
    viewport2->setRenderParameters(QMatrix4x4(), QRectF(1920, 0, 1920, 1080));
    tracker.addViewport(viewport1);
    tracker.addViewport(viewport2);
    viewport1->finishFrame();
    viewport2->finishFrame();
    auto bufferDamage = [&](const WSGViewport &v) {
        WPixmanRegion r =
            v.damageRegion().region.mappedOuter(sceneToBuffer(v, buf));
        r &= QRect(QPoint(), buf);
        return r;
    };
    auto commitOutputs = [&] {
        tracker.commit();
    };

    commitOutputs();
    QVERIFY(viewport1->isDirty());
    QVERIFY(viewport2->isDirty());
    COMPARE_REGION(bufferDamage(*viewport1), QRegion(100, 100, 80, 80));
    COMPARE_REGION(bufferDamage(*viewport2), QRegion(180, 100, 80, 80));
    viewport1->finishFrame();

    itemScreen1->setBoundingRect(QRectF(150, 100, 80, 80));
    commitOutputs();
    QVERIFY(viewport1->isDirty());
    QVERIFY(viewport2->isDirty());
    COMPARE_REGION(bufferDamage(*viewport1), QRegion(100, 100, 130, 80));
    COMPARE_REGION(bufferDamage(*viewport2), QRegion(180, 100, 80, 80));
    viewport1->finishFrame();

    itemScreen2->setBoundingRect(QRectF(2200, 100, 80, 80));
    commitOutputs();
    QVERIFY(!viewport1->isDirty());
    QVERIFY(viewport2->isDirty());
    COMPARE_REGION(bufferDamage(*viewport2),
                   QRegion(180, 100, 80, 80) + QRegion(280, 100, 80, 80));
    viewport1->finishFrame();

    itemScreen2->setBoundingRect(QRectF(2300, 100, 80, 80));
    commitOutputs();
    QVERIFY(!viewport1->isDirty());
    QVERIFY(viewport2->isDirty());
    COMPARE_REGION(bufferDamage(*viewport2),
                   QRegion(180, 100, 80, 80) + QRegion(280, 100, 80, 80)
                       + QRegion(380, 100, 80, 80));
    viewport2->finishFrame();

    auto *straddle = new WSGDamageGeometryNode;
    straddle->setBoundingRect(QRectF(1900, 200, 40, 40));
    root.appendChild(straddle);
    commitOutputs();
    QVERIFY(viewport1->isDirty());
    QVERIFY(viewport2->isDirty());
    COMPARE_REGION(bufferDamage(*viewport1), QRegion(1900, 200, 20, 40));
    COMPARE_REGION(bufferDamage(*viewport2), QRegion(0, 200, 20, 40));
}

void WSGDamageGraphTest::viewportDirtyUsesVisibleSourceRegion()
{
    WSGViewport viewport;
    viewport.setRenderParameters(QMatrix4x4(), QRectF(50, 0, 50, 100),
                                 QRectF(-50, 0, 100, 100));
    viewport.finishFrame();

    viewport.addDamage(WDamageRegion(WPixmanRegion(QRect(10, 10, 10, 10)), false));
    QVERIFY(!viewport.isDirty());

    viewport.finishFrame();
    viewport.addDamage(WDamageRegion(WPixmanRegion(QRect(60, 10, 10, 10)), false));
    QVERIFY(viewport.isDirty());
}

void WSGDamageGraphTest::highDpiScaledOutputMapping()
{
    WSGDamageNode root;
    auto *item = new WSGDamageGeometryNode;
    item->setBoundingRect(QRectF(50, 60, 100, 80));
    root.appendChild(item);

    WSGDamageTracker tracker(&root);
    auto viewport = std::make_shared<WSGViewport>();
    tracker.addViewport(viewport);
    viewport->finishFrame();
    const QSize buf(3840, 2160);
    qreal dpr = 2.0;
    auto mapped = [&] {
        WPixmanRegion r =
            redrawRegion(tracker, viewport.get()).mappedOuter(sceneToBuffer(*viewport, buf, dpr));
        r &= QRect(QPoint(), buf);
        return r;
    };

    tracker.commit();
    QVERIFY(viewport->isDirty());
    COMPARE_REGION(redrawRegion(tracker, viewport.get()), QRegion(50, 60, 100, 80));
    COMPARE_REGION(mapped(), QRegion(100, 120, 200, 160));
    viewport->finishFrame();

    item->setBoundingRect(QRectF(100, 60, 100, 80));
    auto *edge = new WSGDamageGeometryNode;
    edge->setBoundingRect(QRectF(1900, 1040, 80, 80));
    root.appendChild(edge);
    auto *outside = new WSGDamageGeometryNode;
    outside->setBoundingRect(QRectF(2200, 1200, 80, 80));
    root.appendChild(outside);
    tracker.commit();
    QVERIFY(viewport->isDirty());
    COMPARE_REGION(mapped(), QRegion(100, 120, 300, 160) + QRegion(3800, 2080, 40, 80));
    viewport->finishFrame();

    dpr = 1.5;
    item->markContentDirty(QRect(0, 0, 100, 80));
    auto *fractionalEdge = new WSGDamageGeometryNode;
    fractionalEdge->setBoundingRect(QRectF(2550, 1430, 40, 40));
    root.appendChild(fractionalEdge);
    tracker.commit();
    QVERIFY(viewport->isDirty());
    COMPARE_REGION(mapped(), QRegion(150, 90, 150, 120) + QRegion(3825, 2145, 15, 15));
}

void WSGDamageGraphTest::rotatedOutputMapping()
{
    WSGDamageNode root;
    auto *item = new WSGDamageGeometryNode;
    item->setBoundingRect(QRectF(100, 200, 50, 60));
    root.appendChild(item);

    QMatrix4x4 rotation;
    rotation.translate(1920, 0);
    rotation.rotate(90, 0, 0, 1);
    auto viewport = std::make_shared<WSGViewport>();
    viewport->setRenderParameters(rotation);
    const QSize buf(1920, 1080);
    WSGDamageTracker tracker(&root);
    auto mapped = [&] {
        WPixmanRegion r =
            redrawRegion(tracker, viewport.get()).mappedOuter(sceneToBuffer(*viewport, buf));
        r &= QRect(QPoint(), buf);
        return r;
    };
    tracker.addViewport(viewport);
    viewport->finishFrame();

    tracker.commit();
    QVERIFY(viewport->isDirty());
    COMPARE_REGION(mapped(), QRegion(1660, 100, 60, 50));
    viewport->finishFrame();
    auto *lower = new WSGDamageGeometryNode;
    lower->setBoundingRect(QRectF(100, 1200, 50, 60));
    root.appendChild(lower);
    auto *edge = new WSGDamageGeometryNode;
    edge->setBoundingRect(QRectF(1060, 1900, 50, 60));
    root.appendChild(edge);
    auto *outside = new WSGDamageGeometryNode;
    outside->setBoundingRect(QRectF(1500, 100, 50, 60));
    root.appendChild(outside);
    tracker.commit();
    QVERIFY(viewport->isDirty());
    COMPARE_REGION(mapped(), QRegion(660, 100, 60, 50) + QRegion(0, 1060, 20, 20));
}

void WSGDamageGraphTest::singularOutputMapping()
{
    WSGDamageNode root;
    auto *item = new WSGDamageGeometryNode;
    item->setBoundingRect(QRectF(100, 100, 80, 80));
    root.appendChild(item);

    auto viewport = std::make_shared<WSGViewport>();
    QMatrix4x4 singular;
    singular.scale(0, 1);
    viewport->setRenderParameters(singular);
    const QSize buf(1920, 1080);
    WSGDamageTracker tracker(&root);
    tracker.addViewport(viewport);

    tracker.commit();
    QVERIFY(viewport->isFull());
    QVERIFY(viewport->isDirty());
    QVERIFY(viewport->isFull());
    viewport->finishFrame();

    viewport->setRenderParameters(QMatrix4x4());
    QVERIFY(viewport->isFull());
    QVERIFY(viewport->isDirty());
    tracker.commit();
    viewport->finishFrame();
    item->markContentDirty(QRect(10, 10, 10, 10));
    tracker.commit();
    QVERIFY(!viewport->isFull());
    QVERIFY(viewport->isDirty());
    COMPARE_REGION(redrawRegion(tracker, viewport.get()), QRegion(110, 110, 10, 10));
}

void WSGDamageGraphTest::viewportRegistrationLifecycle()
{
    WSGDamageNode root;
    auto *g = new WSGDamageGeometryNode;
    g->setBoundingRect(QRectF(10, 10, 20, 20));
    root.appendChild(g);

    WSGDamageTracker tracker(&root);

    auto vp1 = std::make_shared<WSGViewport>();
    auto vp2 = std::make_shared<WSGViewport>();

    // 1. Initial registration
    tracker.addViewport(vp1);
    tracker.addViewport(vp2);
    // Initial commit establishes the baseline with g at (10, 10, 20, 20)
    tracker.commit();
    vp1->finishFrame();
    vp2->finishFrame();

    // 2. Duplicate registration is a no-op
    tracker.addViewport(vp1);

    // 3. One commit distributes damage to all registered viewports
    g->setBoundingRect(QRectF(20, 20, 30, 30));
    tracker.commit();
    QVERIFY(vp1->isDirty());
    QVERIFY(vp2->isDirty());
    COMPARE_REGION(redrawRegion(tracker, vp1.get()), QRegion(10, 10, 20, 20) + QRegion(20, 20, 30, 30));
    COMPARE_REGION(redrawRegion(tracker, vp2.get()), QRegion(10, 10, 20, 20) + QRegion(20, 20, 30, 30));

    // 5. Idempotent commit within same frame
    tracker.commit();
    COMPARE_REGION(redrawRegion(tracker, vp1.get()), QRegion(10, 10, 20, 20) + QRegion(20, 20, 30, 30));

    // 7. Viewport removal
    tracker.removeViewport(vp2.get());
    vp1->finishFrame();
    vp2->finishFrame();

    g->markContentDirty(QRect(20, 20, 5, 5));
    tracker.commit();
    QVERIFY(vp1->isDirty());
    QVERIFY(!vp2->isDirty());

    // 8. Expired weak_ptr cleanup
    {
        auto vp3 = std::make_shared<WSGViewport>();
        tracker.addViewport(vp3);
        // vp3 goes out of scope and is destroyed
    }
    // commit should prune the expired viewport without crash
    tracker.commit();
}

QTEST_MAIN(WSGDamageGraphTest)
#include "tst_wdamagegraph.moc"
