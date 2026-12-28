// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "core/stackingorder.h"

#include <QElapsedTimer>
#include <QObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QTest>

class TestStackingOrder : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void insertKeepsLayerOrder();
    void raiseStaysInsideLayer();
    void lowerStaysInsideLayer();
    void crossLayerInsertIsNoop();
    void insertAboveSameLayer();
    void insertBelowSameLayer();
    void setLayerMovesToNewBand();
    void removeDropsEntryAndParentLinks();
    void childrenFollowParent();
    void childInsertsDirectlyAboveParent();
    void raiseChildToTopOfSiblings();
    void lowerChildToBottomOfSiblings();
    void crossLayerRaiseChildStaysInOwnBand();
    void crossLayerLowerChildStaysInOwnBand();
    void reinsertKeepsParentLink();
    void removeClearsParentLinks();
    void setLayerKeepsChildAboveParent();
    void globalZIsMonotonic();
    void nestedPopupStaysAboveParent();
    void popupInheritsHigherParentBand();
    void parentBandChangeCascades();
    void revokeOverrideRestoresModifier();
    void derivePriorityOrder();
    void removeCleansUpTable();
    void subSlotAuxiliaryOrder();
    void lockScreenBandOrdersWrapperBelowRootUi();
    void randomizedStressKeepsInvariants();
    void removeDetachesParentLinks();
    void setParentKeepsChildLinks();
    void pendingParentKeyIsPruned();
    void childCountTracksLinks();
    void parentCycleIsRejected();
    void prunePendingParentKeyAfterEntryRemoval();
    void deadEntriesStayFilteredWithoutWritePathPrune();
    void transactionFlushesImmediatelyWhenUnblocked();
    void transactionNestedBlockersCoalesceToSingleFlush();
    void transactionEmptyBlockDoesNotFlush();
    void transactionReentrantDirtyRunsFollowUpPass();
    void transactionBatchMatchesImmediateOrder();
    void derivedOrderDifferentialWithReferenceModel();
    void pendingConstraintAppliesOnInsertAndPrunesOnDestroy();
    void crossBandChildLowerThanParentKeepsBandMonotonicity();
    void directSiblingsInsertAboveAndBelow();
    void baseOrderAndConstraintsStandaloneApi();
    void stackingLayerIndexMatchesTable();
    void insertAboveAndBelowRejectNoOpAndCrossGroup();
    void transactionOverflowPreservesDirtyStateAndCallsOverflowCallback();
};

namespace {

bool isDescendantOf(const StackingOrder &order, QObject *item, QObject *ancestor)
{
    for (QObject *p = order.parentOf(item); p; p = order.parentOf(p)) {
        if (p == ancestor)
            return true;
    }
    return false;
}

void checkInvariants(const StackingOrder &order, const char *step)
{
    const auto items = order.ordered();
    const auto &entries = order.entries();

    // No duplicates, no dangling entries, and indexOf agrees with ordered().
    QSet<QObject *> seen;
    for (int i = 0; i < items.size(); ++i) {
        QObject *item = items.at(i);
        QVERIFY2(item, step);
        QVERIFY2(!seen.contains(item), step);
        seen.insert(item);
        QVERIFY2(order.indexOf(item) == i, step);
        QVERIFY2(entries.at(i).item.data() == item, step);
    }

    // Band ranks are monotonically non-decreasing.
    for (int i = 1; i < entries.size(); ++i) {
        QVERIFY2(StackingOrder::rank(entries.at(i - 1).layer)
                     <= StackingOrder::rank(entries.at(i).layer),
                 step);
    }

    // Cached direct-child counts must agree with the actual parent links.
    QHash<QObject *, int> actualCounts;
    for (QObject *candidate : items) {
        if (QObject *parent = order.parentOf(candidate))
            ++actualCounts[parent];
    }
    for (QObject *item : items)
        QVERIFY2(order.directChildCount(item) == actualCounts.value(item, 0), step);

    // Same-band parent/child chains stay contiguous: every entry between a
    // parent and its same-band child must be a descendant of that parent.
    for (int i = 0; i < entries.size(); ++i) {
        QObject *item = entries.at(i).item.data();
        QObject *parent = order.parentOf(item);
        if (!parent || !seen.contains(parent))
            continue;
        const int parentIndex = order.indexOf(parent);
        if (parentIndex < 0 || entries.at(parentIndex).layer != entries.at(i).layer)
            continue;
        QVERIFY2(parentIndex < i, step);
        for (int j = parentIndex + 1; j < i; ++j) {
            QVERIFY2(isDescendantOf(order, entries.at(j).item.data(), parent), step);
        }
    }
}

} // namespace

void TestStackingOrder::insertKeepsLayerOrder()
{
    StackingOrder order;
    QObject a, b, c, d;
    order.insert(&a, StackingLayer::Normal);
    order.insert(&b, StackingLayer::LayerTop);
    order.insert(&c, StackingLayer::Normal);
    order.insert(&d, StackingLayer::Background);

    const auto items = order.ordered();
    QCOMPARE(items.size(), 4);
    QCOMPARE(items.at(0), &d);
    QCOMPARE(items.at(1), &a);
    QCOMPARE(items.at(2), &c);
    QCOMPARE(items.at(3), &b);
}

void TestStackingOrder::raiseStaysInsideLayer()
{
    StackingOrder order;
    QObject a, b, c, top;
    order.insert(&a, StackingLayer::Normal);
    order.insert(&b, StackingLayer::Normal);
    order.insert(&c, StackingLayer::Normal);
    order.insert(&top, StackingLayer::LayerTop);

    order.raise(&a);
    const auto items = order.ordered();
    QCOMPARE(items.at(0), &b);
    QCOMPARE(items.at(1), &c);
    QCOMPARE(items.at(2), &a);
    // The higher layer still paints above the raised window.
    QCOMPARE(items.at(3), &top);
}

void TestStackingOrder::lowerStaysInsideLayer()
{
    StackingOrder order;
    QObject bottom, a, b, c;
    order.insert(&bottom, StackingLayer::Bottom);
    order.insert(&a, StackingLayer::Normal);
    order.insert(&b, StackingLayer::Normal);
    order.insert(&c, StackingLayer::Normal);

    order.lower(&c);
    const auto items = order.ordered();
    QCOMPARE(items.at(0), &bottom);
    QCOMPARE(items.at(1), &c);
    QCOMPARE(items.at(2), &a);
    QCOMPARE(items.at(3), &b);
}

void TestStackingOrder::crossLayerInsertIsNoop()
{
    StackingOrder order;
    QObject normal, top, normal2;
    order.insert(&normal, StackingLayer::Normal);
    order.insert(&top, StackingLayer::LayerTop);
    order.insert(&normal2, StackingLayer::Normal);

    QVERIFY(!order.insertAbove(&normal, &top));
    QVERIFY(!order.insertBelow(&top, &normal));
    const auto items = order.ordered();
    QCOMPARE(items.at(0), &normal);
    QCOMPARE(items.at(1), &normal2);
    QCOMPARE(items.at(2), &top);
}

void TestStackingOrder::insertAboveSameLayer()
{
    StackingOrder order;
    QObject a, b, c;
    order.insert(&a, StackingLayer::Normal);
    order.insert(&b, StackingLayer::Normal);
    order.insert(&c, StackingLayer::Normal);

    QVERIFY(order.insertAbove(&a, &c));
    const auto items = order.ordered();
    QCOMPARE(items.at(0), &b);
    QCOMPARE(items.at(1), &c);
    QCOMPARE(items.at(2), &a);
}

void TestStackingOrder::insertBelowSameLayer()
{
    StackingOrder order;
    QObject a, b, c;
    order.insert(&a, StackingLayer::Normal);
    order.insert(&b, StackingLayer::Normal);
    order.insert(&c, StackingLayer::Normal);

    QVERIFY(order.insertBelow(&c, &a));
    const auto items = order.ordered();
    QCOMPARE(items.at(0), &c);
    QCOMPARE(items.at(1), &a);
    QCOMPARE(items.at(2), &b);
}

void TestStackingOrder::setLayerMovesToNewBand()
{
    StackingOrder order;
    QObject a, b, c;
    order.insert(&a, StackingLayer::Background);
    order.insert(&b, StackingLayer::Normal);
    order.insert(&c, StackingLayer::Normal);

    order.setLayer(&a, StackingLayer::Normal);
    QCOMPARE(order.layer(&a), StackingLayer::Normal);
    const auto items = order.ordered();
    QCOMPARE(items.at(0), &b);
    QCOMPARE(items.at(1), &c);
    QCOMPARE(items.at(2), &a);
}

void TestStackingOrder::removeDropsEntryAndParentLinks()
{
    StackingOrder order;
    QObject parent, child, sibling;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&child, StackingLayer::Normal, &parent);
    order.insert(&sibling, StackingLayer::Normal);

    // Child was hoisted directly above the parent on insertion.
    QCOMPARE(order.ordered().indexOf(&child), order.ordered().indexOf(&parent) + 1);

    order.remove(&parent);
    QVERIFY(!order.contains(&parent));
    QVERIFY(order.contains(&child));
    QVERIFY(order.contains(&sibling));
    QVERIFY(order.insertAbove(&child, &sibling));
}

void TestStackingOrder::childrenFollowParent()
{
    StackingOrder order;
    QObject a, b, c, childA;
    order.insert(&a, StackingLayer::Normal);
    order.insert(&b, StackingLayer::Normal);
    order.insert(&c, StackingLayer::Normal);
    order.insert(&childA, StackingLayer::Normal, &a);

    order.raise(&a);
    const auto items = order.ordered();
    QCOMPARE(items.at(0), &b);
    QCOMPARE(items.at(1), &c);
    QCOMPARE(items.at(2), &a);
    QCOMPARE(items.at(3), &childA);

    order.lower(&a);
    const auto lowered = order.ordered();
    QCOMPARE(lowered.at(0), &a);
    QCOMPARE(lowered.at(1), &childA);
    QCOMPARE(lowered.at(2), &b);
    QCOMPARE(lowered.at(3), &c);
}

void TestStackingOrder::childInsertsDirectlyAboveParent()
{
    StackingOrder order;
    QObject parent, sibling, child;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&sibling, StackingLayer::Normal);
    // The parent is not the topmost entry in the band: the child must still
    // land directly above the parent, not above the sibling.
    order.insert(&child, StackingLayer::Normal, &parent);

    const auto items = order.ordered();
    QCOMPARE(items.at(0), &parent);
    QCOMPARE(items.at(1), &child);
    QCOMPARE(items.at(2), &sibling);
}

void TestStackingOrder::raiseChildToTopOfSiblings()
{
    StackingOrder order;
    QObject parent, first, second, third;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&first, StackingLayer::Normal, &parent);
    order.insert(&second, StackingLayer::Normal, &parent);
    order.insert(&third, StackingLayer::Normal, &parent);

    order.raiseChild(&first);
    const auto items = order.ordered();
    QCOMPARE(items.at(0), &parent);
    QCOMPARE(items.at(1), &second);
    QCOMPARE(items.at(2), &third);
    QCOMPARE(items.at(3), &first);

    order.lowerChild(&third);
    const auto lowered = order.ordered();
    QCOMPARE(lowered.at(0), &parent);
    QCOMPARE(lowered.at(1), &third);
    QCOMPARE(lowered.at(2), &second);
    QCOMPARE(lowered.at(3), &first);
}

void TestStackingOrder::lowerChildToBottomOfSiblings()
{
    StackingOrder order;
    QObject parent, a, b;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&a, StackingLayer::Normal, &parent);
    order.insert(&b, StackingLayer::Normal, &parent);

    order.lowerChild(&b);
    const auto items = order.ordered();
    QCOMPARE(items.at(0), &parent);
    QCOMPARE(items.at(1), &b);
    QCOMPARE(items.at(2), &a);
}

void TestStackingOrder::crossLayerRaiseChildStaysInOwnBand()
{
    StackingOrder order;
    QObject parent, child, other, popup;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&other, StackingLayer::Normal);
    order.insert(&child, StackingLayer::Popup, &parent);
    order.insert(&popup, StackingLayer::Popup);

    order.raiseChild(&child);

    QCOMPARE(order.layer(&child), StackingLayer::Popup);
    const auto items = order.ordered();
    QCOMPARE(items.indexOf(&child), items.size() - 1);
    for (int i = 1; i < items.size(); ++i) {
        QVERIFY(StackingOrder::rank(order.layer(items.at(i - 1)))
                <= StackingOrder::rank(order.layer(items.at(i))));
    }
}

void TestStackingOrder::crossLayerLowerChildStaysInOwnBand()
{
    StackingOrder order;
    QObject parent, child, other, popup;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&other, StackingLayer::Normal);
    order.insert(&popup, StackingLayer::Popup);
    order.insert(&child, StackingLayer::Popup, &parent);

    order.lowerChild(&child);

    QCOMPARE(order.layer(&child), StackingLayer::Popup);
    const auto items = order.ordered();
    QCOMPARE(items.indexOf(&child), items.indexOf(&popup) - 1);
    QCOMPARE(items.last(), &popup);
    for (int i = 1; i < items.size(); ++i) {
        QVERIFY(StackingOrder::rank(order.layer(items.at(i - 1)))
                <= StackingOrder::rank(order.layer(items.at(i))));
    }
}

void TestStackingOrder::reinsertKeepsParentLink()
{
    StackingOrder order;
    QObject parent, sibling, child;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&sibling, StackingLayer::Normal);
    order.insert(&child, StackingLayer::Normal, &parent);

    // Re-inserting without a parent must not silently drop the existing link.
    order.insert(&child, StackingLayer::Normal);
    order.raise(&parent);
    const auto items = order.ordered();
    QCOMPARE(items.indexOf(&child), items.indexOf(&parent) + 1);
}

void TestStackingOrder::removeClearsParentLinks()
{
    StackingOrder order;
    QObject parent, child;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&child, StackingLayer::Normal, &parent);
    order.setParent(&child, nullptr);
    order.remove(&parent);
    // After detaching, the child is independent and can be re-inserted above a
    // sibling without being hoisted back to the old parent.
    QObject sibling;
    order.insert(&sibling, StackingLayer::Normal);
    order.insertAbove(&child, &sibling);
    QCOMPARE(order.ordered().last(), &child);
}

void TestStackingOrder::setLayerKeepsChildAboveParent()
{
    StackingOrder order;
    QObject parent, child, other;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&child, StackingLayer::Normal, &parent);
    order.insert(&other, StackingLayer::Normal);

    order.setLayer(&child, StackingLayer::NormalAlwaysOnTop);
    QCOMPARE(order.layer(&child), StackingLayer::NormalAlwaysOnTop);
    // The child moved to a higher band, so it is above the parent and other.
    const auto items = order.ordered();
    QCOMPARE(items.indexOf(&child), items.size() - 1);

    order.setLayer(&child, StackingLayer::Normal);
    const auto back = order.ordered();
    QCOMPARE(back.indexOf(&child), back.indexOf(&parent) + 1);
}

void TestStackingOrder::globalZIsMonotonic()
{
    const QList<StackingLayer> order = {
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
    for (int i = 1; i < order.size(); ++i) {
        QVERIFY2(stackingZ(order.at(i - 1)) + 100 <= stackingZ(order.at(i)),
                 qPrintable(QStringLiteral("band %1 must be at least 100 above %2")
                                .arg(stackingLayerName(order.at(i)))
                                .arg(stackingLayerName(order.at(i - 1)))));
    }
    // Sub-slot offsets stay inside their band.
    QVERIFY(stackingZ(StackingLayer::Capture, CaptureMaskZOffset)
            < stackingZ(StackingLayer::LockScreen));
    QVERIFY(stackingZ(StackingLayer::LockScreen, LockScreenLoginViewZOffset)
            < stackingZ(StackingLayer::GlobalOverlay));
}

void TestStackingOrder::nestedPopupStaysAboveParent()
{
    StackingOrder order;
    QObject toplevel, popup, nested;
    order.insert(&toplevel, StackingLayer::Normal);
    order.insert(&popup, StackingLayer::Popup, &toplevel);
    order.insert(&nested, StackingLayer::Popup, &popup);

    const auto items = order.ordered();
    QCOMPARE(items.indexOf(&popup), items.indexOf(&toplevel) + 1);
    QCOMPARE(items.indexOf(&nested), items.indexOf(&popup) + 1);
}

void TestStackingOrder::popupInheritsHigherParentBand()
{
    // Popup band falls back to max(Popup, parent band).
    StackingLayerInputs in;
    in.base = StackingLayer::Popup;
    in.parent = StackingLayer::Normal;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::Popup);

    in.parent = StackingLayer::PrivilegedOverlay;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::PrivilegedOverlay);

    in.base = StackingLayer::Popup;
    in.parent = StackingLayer::NormalAlwaysOnTop;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::Popup);
}

void TestStackingOrder::parentBandChangeCascades()
{
    StackingOrder order;
    QObject toplevel, popup, nested, other;
    order.insert(&toplevel, StackingLayer::Normal);
    order.insert(&other, StackingLayer::NormalAlwaysOnTop);
    order.insert(&popup, StackingLayer::Popup, &toplevel);
    order.insert(&nested, StackingLayer::Popup, &popup);

    order.setLayer(&toplevel, StackingLayer::PrivilegedOverlay);
    order.setLayer(&popup, StackingLayer::PrivilegedOverlay);
    order.setLayer(&nested, StackingLayer::PrivilegedOverlay);

    const auto items = order.ordered();
    QCOMPARE(order.layer(&toplevel), StackingLayer::PrivilegedOverlay);
    QVERIFY(items.indexOf(&popup) > items.indexOf(&toplevel));
    QVERIFY(items.indexOf(&nested) > items.indexOf(&popup));
    QVERIFY(items.indexOf(&other) < items.indexOf(&toplevel));
}

void TestStackingOrder::revokeOverrideRestoresModifier()
{
    StackingLayerInputs in;
    in.base = StackingLayer::Normal;
    in.alwaysOnTop = true;
    in.captureMask = true;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::Capture);

    in.captureMask = false;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::NormalAlwaysOnTop);

    in.snapMask = true;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::SnapMask);
    in.privilegedOverlay = true;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::PrivilegedOverlay);
    in.privilegedOverlay = false;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::SnapMask);
    in.snapMask = false;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::NormalAlwaysOnTop);
}

void TestStackingOrder::derivePriorityOrder()
{
    StackingLayerInputs in;
    in.base = StackingLayer::Normal;
    in.imCandidatePanel = true;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::Popup);
    in.captureMask = true;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::Capture);
    in.snapMask = true;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::SnapMask);
    in.privilegedOverlay = true;
    QCOMPARE(deriveStackingLayer(in), StackingLayer::PrivilegedOverlay);

    // Parent overlay role is inherited only by a Normal child.
    StackingLayerInputs child;
    child.base = StackingLayer::Normal;
    child.parentOverlayRole = true;
    QCOMPARE(deriveStackingLayer(child), StackingLayer::NormalOverlay);
    child.overlayRole = true;
    QCOMPARE(deriveStackingLayer(child), StackingLayer::NormalOverlay);
    child.overlayRole = false;
    child.alwaysOnTop = true;
    QCOMPARE(deriveStackingLayer(child), StackingLayer::NormalAlwaysOnTop);
}

void TestStackingOrder::removeCleansUpTable()
{
    StackingOrder order;
    QObject a, b, child;
    order.insert(&a, StackingLayer::Normal);
    order.insert(&child, StackingLayer::Popup, &a);
    order.insert(&b, StackingLayer::NormalAlwaysOnTop);

    order.remove(&a);
    QVERIFY(!order.contains(&a));
    QVERIFY(order.contains(&child));
    // Child parent link is reset when the parent leaves.
    order.raise(&child);
    QCOMPARE(order.ordered().last(), &child);
    QVERIFY(order.indexOf(&b) < order.indexOf(&child));

    order.remove(&child);
    QVERIFY(!order.contains(&child));

    // Verify clear() drops base-order entries, live parent links, and pending
    // constraints (not just the derived ordered() cache).
    QObject pendingParent;
    QObject pendingChild;
    order.insert(&a, StackingLayer::Normal);
    order.insert(&child, StackingLayer::Normal, &a);
    order.setParent(&pendingChild, &pendingParent);
    QCOMPARE(order.parentOf(&child), &a);
    QCOMPARE(order.parentOf(&pendingChild), &pendingParent);

    order.clear();
    QVERIFY(order.ordered().isEmpty());
    QVERIFY(!order.contains(&a));
    QVERIFY(!order.contains(&b));
    QVERIFY(!order.contains(&child));
    QVERIFY(!order.parentOf(&child));
    QVERIFY(!order.parentOf(&pendingChild));
    QCOMPARE(order.directChildCount(&a), 0);

    // Re-inserting the formerly pending items must not resurrect old links.
    order.insert(&pendingParent, StackingLayer::Normal);
    order.insert(&pendingChild, StackingLayer::Normal);
    QVERIFY(!order.parentOf(&pendingChild));
    QCOMPARE(order.directChildCount(&pendingParent), 0);
}

void TestStackingOrder::subSlotAuxiliaryOrder()
{
    // Fixed same-band auxiliary ordering must stay strictly inside its band:
    // Capture mask > selector UI, LockScreen login view > lock surfaces,
    // DockPreview > popups, debug menu bar > LayerTop wrappers.
    QVERIFY(stackingZ(StackingLayer::Capture, CaptureMaskZOffset)
            > stackingZ(StackingLayer::Capture));
    QVERIFY(stackingZ(StackingLayer::LockScreen, LockScreenLoginViewZOffset)
            > stackingZ(StackingLayer::LockScreen));
    QVERIFY(stackingZ(StackingLayer::Popup, DockPreviewZOffset)
            > stackingZ(StackingLayer::Popup));
    QVERIFY(stackingZ(StackingLayer::LayerTop, LayerTopMenuBarZOffset)
            > stackingZ(StackingLayer::LayerTop));
    QVERIFY(stackingZ(StackingLayer::Capture, CaptureMaskZOffset)
            < stackingZ(StackingLayer::LockScreen));
    QVERIFY(stackingZ(StackingLayer::LockScreen, LockScreenLoginViewZOffset)
            < stackingZ(StackingLayer::GlobalOverlay));
}

void TestStackingOrder::lockScreenBandOrdersWrapperBelowRootUi()
{
    // Inside the LockScreen band the intended order is
    //   lock surface wrapper < lock-screen root UI host < login view host.
    // syncStackingBand() only reorders wrappers, so the wrapper must sit in its
    // own sub-slot: sharing z with the root UI host would leave the relative
    // order to childItems() insertion order, which nothing guarantees.
    const int wrapperZ = stackingZ(StackingLayer::LockScreen, LockScreenSurfaceZOffset);
    const int rootUiZ = stackingZ(StackingLayer::LockScreen);
    const int loginViewZ = stackingZ(StackingLayer::LockScreen, LockScreenLoginViewZOffset);

    QVERIFY2(wrapperZ < rootUiZ, "lock surface wrapper must paint below the lock-screen root UI host");
    QVERIFY2(rootUiZ < loginViewZ, "login view host must paint above the lock-screen root UI host");
    QVERIFY2(wrapperZ < loginViewZ, "login view host must paint above the lock surface wrapper");

    // The sub-slot must stay inside the LockScreen band: it has to clear every
    // lower band including the capture mask sub-slot, and stay below the next band.
    QVERIFY2(wrapperZ > stackingZ(StackingLayer::Capture, CaptureMaskZOffset),
             "lock surface wrapper must stay above the capture mask sub-slot");
    QVERIFY2(wrapperZ > stackingZ(StackingLayer::Capture),
             "lock surface wrapper must stay above the Capture band base");
    QVERIFY2(wrapperZ < stackingZ(StackingLayer::GlobalOverlay),
             "lock surface wrapper must stay below the next band");
}

void TestStackingOrder::randomizedStressKeepsInvariants()
{
    constexpr int ItemCount = 160;
    constexpr int Steps = 1500;

    StackingOrder order;
    std::vector<std::unique_ptr<QObject>> storage;
    storage.reserve(ItemCount);
    QList<QObject *> live;
    live.reserve(ItemCount);

    QRandomGenerator rng(20261222);
    const QList<StackingLayer> bands = {
        StackingLayer::Background,
        StackingLayer::Bottom,
        StackingLayer::Normal,
        StackingLayer::NormalAlwaysOnTop,
        StackingLayer::NormalOverlay,
        StackingLayer::LayerTop,
        StackingLayer::Popup,
        StackingLayer::LockScreen,
        StackingLayer::PrivilegedOverlay,
    };

    // Seed: 160 objects across the bands, with 3-level parent chains.
    for (int i = 0; i < ItemCount; ++i) {
        storage.push_back(std::make_unique<QObject>());
        QObject *item = storage.back().get();
        live.append(item);
        StackingLayer layer = bands.at(rng.bounded(bands.size()));
        QObject *parent = nullptr;
        if (i > 8 && rng.bounded(100) < 35) {
            // Prefer a parent in the same band so the child chain is exercised.
            for (int attempt = 0; attempt < 6; ++attempt) {
                QObject *candidate = live.at(rng.bounded(live.size()));
                if (candidate != item && order.layer(candidate) == layer) {
                    parent = candidate;
                    break;
                }
            }
        }
        order.insert(item, layer, parent);
    }
    checkInvariants(order, "seed");

    QElapsedTimer timer;
    timer.start();

    for (int step = 0; step < Steps; ++step) {
        QObject *item = live.at(rng.bounded(live.size()));
        QObject *sibling = live.at(rng.bounded(live.size()));
        const int op = rng.bounded(11);
        switch (op) {
        case 0:
            order.raise(item);
            break;
        case 1:
            order.lower(item);
            break;
        case 2:
            order.raiseChild(item);
            break;
        case 3:
            order.lowerChild(item);
            break;
        case 4:
            order.insertAbove(item, sibling);
            break;
        case 5:
            order.insertBelow(item, sibling);
            break;
        case 6:
            order.setLayer(item, bands.at(rng.bounded(bands.size())));
            break;
        case 7:
            order.setParent(item, sibling != item ? sibling : nullptr);
            break;
        case 8:
            order.insert(item, bands.at(rng.bounded(bands.size())),
                         sibling != item ? sibling : nullptr);
            break;
        case 9:
            order.remove(item);
            break;
        case 10: {
            // Destroy an object without remove(): exercises lazy QPointer pruning.
            const int victimIndex = rng.bounded(live.size());
            QObject *victim = live.at(victimIndex);
            auto it = std::find_if(storage.begin(), storage.end(),
                                   [victim](const auto &ptr) { return ptr.get() == victim; });
            if (it != storage.end() && storage.size() > ItemCount / 2) {
                storage.erase(it);
                live.removeAt(victimIndex);
            }
            break;
        }
        }
        // Re-randomize band placement for removed items so the table keeps
        // growing while the object pool shrinks.
        for (int refill = 0; refill < 2; ++refill) {
            if (live.size() >= ItemCount)
                break;
            storage.push_back(std::make_unique<QObject>());
            QObject *added = storage.back().get();
            live.append(added);
            order.insert(added, bands.at(rng.bounded(bands.size())));
        }
        order.prune();
        checkInvariants(order, "stress step");
    }

    // A generous bound catches accidental quadratic regressions without being
    // flaky on slow CI machines.
    QVERIFY2(timer.elapsed() < 5000, "StackingOrder stress test took too long");
}

void TestStackingOrder::removeDetachesParentLinks()
{
    StackingOrder order;
    QObject parent, child;
    // The parent has no parent of its own: remove() must still detach the
    // children pointing at it.
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&child, StackingLayer::Normal, &parent);
    QCOMPARE(order.parentOf(&child), &parent);

    order.remove(&parent);
    QCOMPARE(order.parentOf(&child), nullptr);
    QCOMPARE(order.directChildCount(&parent), 0);
    QVERIFY(order.contains(&child));
}

void TestStackingOrder::setParentKeepsChildLinks()
{
    StackingOrder order;
    QObject grandparent, parent, child, newParent, sibling;
    order.insert(&grandparent, StackingLayer::Normal);
    order.insert(&parent, StackingLayer::Normal, &grandparent);
    order.insert(&child, StackingLayer::Normal, &parent);
    order.insert(&newParent, StackingLayer::Normal);
    order.insert(&sibling, StackingLayer::Normal);

    // Re-parenting the parent must not drop the child's link to it.
    order.setParent(&parent, &newParent);
    QCOMPARE(order.parentOf(&parent), &newParent);
    QCOMPARE(order.parentOf(&child), &parent);
    QCOMPARE(order.directChildCount(&parent), 1);

    // The child still follows the parent when the parent is raised/lowered.
    order.raise(&parent);
    auto items = order.ordered();
    QCOMPARE(items.indexOf(&child), items.indexOf(&parent) + 1);
    order.lower(&parent);
    items = order.ordered();
    QCOMPARE(items.indexOf(&child), items.indexOf(&parent) + 1);
    QCOMPARE(order.directChildCount(&grandparent), 0);
}

void TestStackingOrder::pendingParentKeyIsPruned()
{
    StackingOrder order;
    QObject parent, orphan, sibling;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&sibling, StackingLayer::Normal);

    // setParent() on an item that was never inserted registers the key; when
    // that item is destroyed, prune() must drop the dangling link.
    auto *pending = new QObject;
    order.setParent(pending, &parent);
    QCOMPARE(order.parentOf(pending), &parent);
    // The pending item is not a registered child entry yet, so the registered
    // child count stays at 0 while its own parent link is live.
    QCOMPARE(order.directChildCount(&parent), 0);
    delete pending;
    order.prune();

    // A fresh object allocated at the same address must not inherit the link.
    QObject fresh;
    QCOMPARE(order.parentOf(&fresh), nullptr);
    QCOMPARE(order.directChildCount(&parent), 0);
    QVERIFY(order.ordered().contains(&parent));
    QVERIFY(order.ordered().contains(&sibling));
}

void TestStackingOrder::childCountTracksLinks()
{
    StackingOrder order;
    QObject parent, a, b, c;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&a, StackingLayer::Normal, &parent);
    order.insert(&b, StackingLayer::Normal, &parent);
    QCOMPARE(order.directChildCount(&parent), 2);

    order.setParent(&a, nullptr);
    QCOMPARE(order.directChildCount(&parent), 1);
    order.setParent(&a, &parent);
    QCOMPARE(order.directChildCount(&parent), 2);
    order.insert(&c, StackingLayer::Normal, &parent);
    QCOMPARE(order.directChildCount(&parent), 3);

    order.remove(&c);
    QCOMPARE(order.directChildCount(&parent), 2);
    order.remove(&parent);
    QCOMPARE(order.directChildCount(&parent), 0);
    QCOMPARE(order.parentOf(&a), nullptr);
    QCOMPARE(order.parentOf(&b), nullptr);
}

void TestStackingOrder::parentCycleIsRejected()
{
    StackingOrder order;
    QObject a, b, c;
    order.insert(&a, StackingLayer::Normal);
    order.insert(&b, StackingLayer::Normal, &a);
    order.insert(&c, StackingLayer::Normal, &b);

    // 2-node and 3-node cycles must be rejected without disturbing links.
    order.setParent(&a, &b);
    QCOMPARE(order.parentOf(&a), nullptr);
    order.setParent(&a, &c);
    QCOMPARE(order.parentOf(&a), nullptr);
    QCOMPARE(order.parentOf(&b), &a);
    QCOMPARE(order.parentOf(&c), &b);

    order.insert(&a, StackingLayer::Normal, &c);
    QCOMPARE(order.parentOf(&a), nullptr);
    checkInvariants(order, "parentCycleIsRejected");
}

void TestStackingOrder::prunePendingParentKeyAfterEntryRemoval()
{
    StackingOrder order;
    QObject parent;
    order.insert(&parent, StackingLayer::Normal);

    // Combine a destroyed registered entry with a live pending key and a
    // destroyed pending key so pruneParents() runs all branches together.
    auto *deadEntry = new QObject;
    order.insert(deadEntry, StackingLayer::Normal);
    auto *deadPending = new QObject;
    order.setParent(deadPending, &parent);
    auto *livePending = new QObject;
    order.setParent(livePending, &parent);

    delete deadEntry;
    delete deadPending;
    order.prune();

    QCOMPARE(order.parentOf(livePending), &parent);
    QVERIFY(order.ordered().contains(&parent));
    QCOMPARE(order.ordered().size(), 1);
    delete livePending;
    order.prune();
    QCOMPARE(order.directChildCount(&parent), 0);
}

void TestStackingOrder::deadEntriesStayFilteredWithoutWritePathPrune()
{
    // The write path (insert/remove/setLayer/setParent) no longer prunes: doing
    // so was an O(table) scan per mutation, so bulk-creating N windows cost
    // O(N^2). This pins the invariant that makes that safe: every read path
    // skips entries whose QPointer went null, so dead objects never surface in
    // the derived order, the index, the parent lookup or the child count.
    StackingOrder order;
    QObject live;
    order.insert(&live, StackingLayer::Normal);

    for (int i = 0; i < 500; ++i) {
        auto *dead = new QObject;
        order.insert(dead, StackingLayer::Normal);
        order.setParent(dead, &live);
        delete dead;
    }

    const auto items = order.ordered();
    QCOMPARE(items.size(), 1);
    QCOMPARE(items.first(), &live);
    QCOMPARE(order.indexOf(&live), 0);
    QCOMPARE(order.parentOf(&live), nullptr);
    QCOMPARE(order.directChildCount(&live), 0);

    // A dead entry must not resolve through the index either.
    QCOMPARE(order.indexOf(nullptr), -1);

    // entries() is what onFlushStackingUpdates() and lowestXWaylandSurfaceAbove()
    // walk, so it must not hand out dead entries to those callers.
    const auto &entries = order.entries();
    QCOMPARE(entries.size(), 1);
    QVERIFY(entries.first().item);
    QCOMPARE(entries.first().item.data(), &live);

    // prune() stays public with unchanged semantics for callers that want it, and
    // RootSurfaceContainer::onFlushStackingUpdates() calls it at the end of every
    // flush that changed the order so dead slots cannot accumulate forever.
    order.prune();
    QCOMPARE(order.ordered().size(), 1);
    QCOMPARE(order.directChildCount(&live), 0);

    // Reclaiming must not disturb the live entries or their index.
    const auto &afterPrune = order.entries();
    QCOMPARE(afterPrune.size(), 1);
    QVERIFY(afterPrune.first().item);
    QCOMPARE(afterPrune.first().item.data(), &live);
    QCOMPARE(order.indexOf(&live), 0);
}

void TestStackingOrder::transactionFlushesImmediatelyWhenUnblocked()
{
    QList<QSet<StackingLayer>> seenBands;
    QList<bool> seenFull;
    StackingUpdateTransaction tx([&](const QSet<StackingLayer> &bands, bool full) {
        seenBands.append(bands);
        seenFull.append(full);
    });

    tx.markBandDirty(StackingLayer::Unset);
    QCOMPARE(tx.flushCount(), 0u);
    QVERIFY(!tx.hasPendingWork());

    tx.markBandDirty(StackingLayer::Normal);
    QCOMPARE(tx.flushCount(), 1u);
    QCOMPARE(seenBands.size(), 1);
    QCOMPARE(seenBands.at(0), QSet<StackingLayer>({ StackingLayer::Normal }));
    QCOMPARE(seenFull.at(0), false);

    tx.markBandDirty(StackingLayer::Popup);
    QCOMPARE(tx.flushCount(), 2u);
    QCOMPARE(seenBands.at(1), QSet<StackingLayer>({ StackingLayer::Popup }));
    QCOMPARE(seenFull.at(1), false);

    tx.markFullDirty();
    QCOMPARE(tx.flushCount(), 3u);
    QCOMPARE(seenFull.at(2), true);
}

void TestStackingOrder::transactionNestedBlockersCoalesceToSingleFlush()
{
    QList<QSet<StackingLayer>> seenBands;
    StackingUpdateTransaction tx([&](const QSet<StackingLayer> &bands, bool) {
        seenBands.append(bands);
    });

    tx.begin();
    QCOMPARE(tx.blockDepth(), 1);
    tx.markBandDirty(StackingLayer::Normal);
    tx.begin();
    QCOMPARE(tx.blockDepth(), 2);
    tx.markBandDirty(StackingLayer::Popup);
    tx.markBandDirty(StackingLayer::Normal);
    tx.begin();
    QCOMPARE(tx.blockDepth(), 3);
    tx.markBandDirty(StackingLayer::LayerTop);
    QCOMPARE(tx.flushCount(), 0u);

    tx.end();
    QCOMPARE(tx.flushCount(), 0u);
    tx.end();
    QCOMPARE(tx.flushCount(), 0u);
    tx.end();
    QCOMPARE(tx.blockDepth(), 0);
    QCOMPARE(tx.flushCount(), 1u);
    QCOMPARE(seenBands.size(), 1);
    const QSet<StackingLayer> expected = {
        StackingLayer::Normal,
        StackingLayer::Popup,
        StackingLayer::LayerTop,
    };
    QCOMPARE(seenBands.at(0), expected);
}

void TestStackingOrder::transactionEmptyBlockDoesNotFlush()
{
    StackingUpdateTransaction tx([](const QSet<StackingLayer> &, bool) {});
    tx.begin();
    tx.begin();
    tx.end();
    tx.end();
    QCOMPARE(tx.flushCount(), 0u);
    QVERIFY(!tx.hasPendingWork());

    tx.flush();
    QCOMPARE(tx.flushCount(), 0u);
}

void TestStackingOrder::transactionReentrantDirtyRunsFollowUpPass()
{
    int depth = 0;
    int maxDepth = 0;
    QList<QSet<StackingLayer>> seenBands;
    StackingUpdateTransaction tx;
    tx.setFlushCallback([&](const QSet<StackingLayer> &bands, bool) {
        ++depth;
        maxDepth = qMax(maxDepth, depth);
        seenBands.append(bands);
        if (seenBands.size() == 1) {
            tx.markBandDirty(StackingLayer::Popup);
            tx.begin();
            tx.markBandDirty(StackingLayer::LockScreen);
            tx.end();
        }
        --depth;
    });

    tx.markBandDirty(StackingLayer::Normal);
    QCOMPARE(maxDepth, 1);
    QCOMPARE(tx.flushCount(), 2u);
    QCOMPARE(seenBands.size(), 2);
    QCOMPARE(seenBands.at(0), QSet<StackingLayer>({ StackingLayer::Normal }));
    const QSet<StackingLayer> expectedSecond = {
        StackingLayer::Popup,
        StackingLayer::LockScreen,
    };
    QCOMPARE(seenBands.at(1), expectedSecond);
    QVERIFY(!tx.hasPendingWork());
}

void TestStackingOrder::transactionBatchMatchesImmediateOrder()
{
    constexpr int ItemCount = 40;
    constexpr int Ops = 500;

    std::vector<std::unique_ptr<QObject>> storage;
    storage.reserve(ItemCount);
    QList<QObject *> items;
    items.reserve(ItemCount);
    for (int i = 0; i < ItemCount; ++i) {
        storage.push_back(std::make_unique<QObject>());
        items.append(storage.back().get());
    }

    const QList<StackingLayer> bands = {
        StackingLayer::Bottom,
        StackingLayer::Normal,
        StackingLayer::NormalAlwaysOnTop,
        StackingLayer::LayerTop,
        StackingLayer::Popup,
    };

    auto runOps = [&](StackingOrder &order, StackingUpdateTransaction &tx) {
        QRandomGenerator rng(20261223);
        for (int step = 0; step < Ops; ++step) {
            QObject *item = items.at(rng.bounded(items.size()));
            QObject *other = items.at(rng.bounded(items.size()));
            const StackingLayer targetBand = bands.at(rng.bounded(bands.size()));
            const StackingLayer oldLayer = order.layer(item);

            switch (rng.bounded(5)) {
            case 0:
                order.insert(item, targetBand);
                tx.markBandDirty(oldLayer);
                tx.markBandDirty(targetBand);
                break;
            case 1:
                order.setLayer(item, targetBand);
                tx.markBandDirty(oldLayer);
                tx.markBandDirty(targetBand);
                break;
            case 2:
                order.raise(item);
                tx.markBandDirty(oldLayer);
                break;
            case 3:
                order.setParent(item, other == item ? nullptr : other);
                tx.markBandDirty(oldLayer);
                break;
            case 4:
                order.remove(item);
                tx.markBandDirty(oldLayer);
                break;
            }
        }
    };

    StackingOrder immediateOrder;
    StackingUpdateTransaction immediateTx([](const QSet<StackingLayer> &, bool) {});
    runOps(immediateOrder, immediateTx);

    StackingOrder batchedOrder;
    StackingUpdateTransaction batchedTx([](const QSet<StackingLayer> &, bool) {});
    batchedTx.begin();
    runOps(batchedOrder, batchedTx);
    QCOMPARE(batchedTx.flushCount(), 0u);
    batchedTx.end();

    QCOMPARE(batchedTx.flushCount(), 1u);
    QVERIFY(immediateTx.flushCount() > 100u);
    QCOMPARE(batchedOrder.ordered(), immediateOrder.ordered());
    checkInvariants(batchedOrder, "transactionBatchMatchesImmediateOrder");
}

void TestStackingOrder::derivedOrderDifferentialWithReferenceModel()
{
    // Minimal independent reference model checking membership, band, parent
    // links, child counts, group roots, and structural invariants alongside
    // the production StackingOrder over 800 randomized operations.
    struct RefState
    {
        QHash<QObject *, StackingLayer> layers;
        QHash<QObject *, QPointer<QObject>> parents;
        QHash<QObject *, QPointer<QObject>> guards;

        void prune()
        {
            QList<QObject *> dead;
            for (auto it = guards.cbegin(); it != guards.cend(); ++it) {
                if (!it.value())
                    dead.append(it.key());
            }
            for (QObject *d : std::as_const(dead)) {
                layers.remove(d);
                parents.remove(d);
                guards.remove(d);
            }
            for (auto it = parents.begin(); it != parents.end();) {
                if (!guards.value(it.key()) || !it.value())
                    it = parents.erase(it);
                else
                    ++it;
            }
        }

        bool isDescendant(QObject *item, QObject *ancestor) const
        {
            const int limit = static_cast<int>(parents.size());
            QObject *cur = parents.value(item).data();
            for (int step = 0; cur && step <= limit; ++step) {
                if (cur == ancestor)
                    return true;
                cur = parents.value(cur).data();
            }
            return false;
        }

        void setParent(QObject *child, QObject *parent)
        {
            if (!child)
                return;
            if (!parent || parent == child) {
                parents.remove(child);
                return;
            }
            if (isDescendant(parent, child))
                return;
            guards.insert(child, child);
            guards.insert(parent, parent);
            parents.insert(child, parent);
        }

        QObject *groupRoot(QObject *item) const
        {
            QObject *root = item;
            while (root) {
                QObject *p = parents.value(root).data();
                if (!p || !layers.contains(p) || layers.value(p) != layers.value(root))
                    break;
                root = p;
            }
            return root;
        }
    };

    constexpr int SeedCount = 60;
    constexpr int Steps = 800;

    StackingOrder order;
    RefState ref;
    std::vector<std::unique_ptr<QObject>> storage;
    storage.reserve(SeedCount);
    QList<QObject *> live;
    live.reserve(SeedCount);

    const QList<StackingLayer> bands = {
        StackingLayer::Background,
        StackingLayer::Bottom,
        StackingLayer::Normal,
        StackingLayer::NormalAlwaysOnTop,
        StackingLayer::LayerTop,
        StackingLayer::Popup,
        StackingLayer::PrivilegedOverlay,
    };

    QRandomGenerator rng(20261224);
    for (int i = 0; i < SeedCount; ++i) {
        storage.push_back(std::make_unique<QObject>());
        QObject *item = storage.back().get();
        live.append(item);
        const StackingLayer layer = bands.at(rng.bounded(bands.size()));
        QObject *parent = (i > 4 && rng.bounded(100) < 40)
            ? live.at(rng.bounded(i))
            : nullptr;
        order.insert(item, layer, parent);
        ref.guards.insert(item, item);
        ref.layers.insert(item, layer);
        if (parent)
            ref.setParent(item, parent);
    }

    for (int step = 0; step < Steps; ++step) {
        QObject *item = live.at(rng.bounded(live.size()));
        QObject *other = live.at(rng.bounded(live.size()));
        const StackingLayer targetBand = bands.at(rng.bounded(bands.size()));
        switch (rng.bounded(11)) {
        case 0:
            order.raise(item);
            break;
        case 1:
            order.lower(item);
            break;
        case 2:
            order.raiseChild(item);
            break;
        case 3:
            order.lowerChild(item);
            break;
        case 4:
            order.insertAbove(item, other);
            break;
        case 5:
            order.insertBelow(item, other);
            break;
        case 6:
            order.setLayer(item, targetBand);
            if (ref.layers.contains(item))
                ref.layers.insert(item, targetBand);
            break;
        case 7:
            order.setParent(item, other == item ? nullptr : other);
            ref.setParent(item, other == item ? nullptr : other);
            break;
        case 8: {
            QObject *p = (other == item) ? nullptr : other;
            order.insert(item, targetBand, p);
            ref.guards.insert(item, item);
            ref.layers.insert(item, targetBand);
            if (p)
                ref.setParent(item, p);
            break;
        }
        case 9:
            order.remove(item);
            if (ref.layers.contains(item)) {
                ref.layers.remove(item);
                ref.parents.remove(item);
                for (auto it = ref.parents.begin(); it != ref.parents.end();) {
                    if (it.value().data() == item)
                        it = ref.parents.erase(it);
                    else
                        ++it;
                }
            }
            break;
        case 10:
            if (storage.size() > SeedCount / 2) {
                const int victimIdx = rng.bounded(live.size());
                QObject *victim = live.at(victimIdx);
                auto it = std::find_if(storage.begin(), storage.end(),
                                       [victim](const auto &ptr) { return ptr.get() == victim; });
                if (it != storage.end()) {
                    storage.erase(it);
                    live.removeAt(victimIdx);
                }
            }
            break;
        }

        order.prune();
        ref.prune();

        const auto orderedItems = order.ordered();
        QCOMPARE(orderedItems.size(), ref.layers.size());
        QHash<QObject *, int> refChildCounts;
        for (auto it = ref.layers.cbegin(); it != ref.layers.cend(); ++it) {
            QObject *obj = it.key();
            QVERIFY(order.contains(obj));
            QCOMPARE(order.layer(obj), it.value());
            QObject *expectedParent = ref.parents.value(obj).data();
            QCOMPARE(order.parentOf(obj), expectedParent);
            QCOMPARE(order.sameLayerGroupRoot(obj), ref.groupRoot(obj));
            if (expectedParent)
                ++refChildCounts[expectedParent];
        }
        for (QObject *obj : orderedItems)
            QCOMPARE(order.directChildCount(obj), refChildCounts.value(obj, 0));

        checkInvariants(order, "derivedOrderDifferentialWithReferenceModel");
    }

    // Deterministic multi-tree ordering check: roots preserve base order and
    // raise()/lower() move the whole same-band subtree together.
    StackingOrder det;
    QObject r1, r1a, r1b, r2, r2a;
    det.insert(&r1, StackingLayer::Normal);
    det.insert(&r2, StackingLayer::Normal);
    det.insert(&r1a, StackingLayer::Normal, &r1);
    det.insert(&r1b, StackingLayer::Normal, &r1);
    det.insert(&r2a, StackingLayer::Normal, &r2);
    QCOMPARE(det.ordered(), QList<QObject *>({ &r1, &r1a, &r1b, &r2, &r2a }));

    det.raise(&r1);
    QCOMPARE(det.ordered(), QList<QObject *>({ &r2, &r2a, &r1, &r1a, &r1b }));
    det.lower(&r1);
    QCOMPARE(det.ordered(), QList<QObject *>({ &r1, &r1a, &r1b, &r2, &r2a }));
}

void TestStackingOrder::pendingConstraintAppliesOnInsertAndPrunesOnDestroy()
{
    // Case 1: child linked before child is inserted.
    {
        StackingOrder order;
        QObject parent, sibling, child;
        order.insert(&parent, StackingLayer::Normal);
        order.insert(&sibling, StackingLayer::Normal);

        order.setParent(&child, &parent);
        QCOMPARE(order.parentOf(&child), &parent);
        QCOMPARE(order.directChildCount(&parent), 0);

        order.insert(&child, StackingLayer::Normal);
        QCOMPARE(order.ordered(), QList<QObject *>({ &parent, &child, &sibling }));
        QCOMPARE(order.directChildCount(&parent), 1);
    }

    // Case 2: child linked before parent is inserted.
    {
        StackingOrder order;
        QObject parent, sibling, child;
        order.insert(&child, StackingLayer::Normal);
        order.insert(&sibling, StackingLayer::Normal);

        order.setParent(&child, &parent);
        QCOMPARE(order.parentOf(&child), &parent);
        QCOMPARE(order.ordered(), QList<QObject *>({ &child, &sibling }));

        order.insert(&parent, StackingLayer::Normal);
        QCOMPARE(order.ordered(), QList<QObject *>({ &sibling, &parent, &child }));
        QCOMPARE(order.directChildCount(&parent), 1);
    }

    // Case 3: destroyed pending parent or child is pruned safely.
    {
        StackingOrder order;
        QObject liveChild, liveParent;
        order.insert(&liveChild, StackingLayer::Normal);
        order.insert(&liveParent, StackingLayer::Normal);

        auto *deadParent = new QObject;
        auto *deadChild = new QObject;
        order.setParent(&liveChild, deadParent);
        order.setParent(deadChild, &liveParent);
        QCOMPARE(order.parentOf(&liveChild), deadParent);
        QCOMPARE(order.parentOf(deadChild), &liveParent);

        delete deadParent;
        delete deadChild;
        order.prune();

        QCOMPARE(order.parentOf(&liveChild), nullptr);
        QCOMPARE(order.directChildCount(&liveParent), 0);
        QCOMPARE(order.ordered().size(), 2);
    }
}

void TestStackingOrder::crossBandChildLowerThanParentKeepsBandMonotonicity()
{
    StackingOrder order;
    QObject parent, normalSibling, child;
    order.insert(&parent, StackingLayer::LayerTop);
    order.insert(&normalSibling, StackingLayer::Normal);
    order.insert(&child, StackingLayer::Normal, &parent);

    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("lower band")));
    const auto derived = order.ordered();
    QCOMPARE(order.layer(&child), StackingLayer::Normal);
    QCOMPARE(order.layer(&parent), StackingLayer::LayerTop);
    QCOMPARE(order.parentOf(&child), &parent);
    QVERIFY(derived.indexOf(&child) < derived.indexOf(&parent));
    QCOMPARE(derived, QList<QObject *>({ &normalSibling, &child, &parent }));

    // Re-querying the cached derivation must not emit a duplicate warning.
    QCOMPARE(order.ordered(), derived);

    // Moving the child up to the parent's band restores same-band grouping.
    order.setLayer(&child, StackingLayer::LayerTop);
    QCOMPARE(order.ordered(), QList<QObject *>({ &normalSibling, &parent, &child }));
}

void TestStackingOrder::directSiblingsInsertAboveAndBelow()
{
    StackingOrder order;
    QObject parent, c1, c2, c3, outsider;
    order.insert(&parent, StackingLayer::Normal);
    order.insert(&c1, StackingLayer::Normal, &parent);
    order.insert(&c2, StackingLayer::Normal, &parent);
    order.insert(&c3, StackingLayer::Normal, &parent);
    order.insert(&outsider, StackingLayer::Normal);

    QVERIFY(order.insertAbove(&c1, &c2));
    QCOMPARE(order.ordered(), QList<QObject *>({ &parent, &c2, &c1, &c3, &outsider }));

    QVERIFY(order.insertBelow(&c3, &c2));
    QCOMPARE(order.ordered(), QList<QObject *>({ &parent, &c3, &c2, &c1, &outsider }));

    // Outsider inserted above/below any group member still wraps the full group.
    QVERIFY(order.insertBelow(&outsider, &c2));
    QCOMPARE(order.ordered(), QList<QObject *>({ &outsider, &parent, &c3, &c2, &c1 }));
    QVERIFY(order.insertAbove(&outsider, &c3));
    QCOMPARE(order.ordered(), QList<QObject *>({ &parent, &c3, &c2, &c1, &outsider }));
}

void TestStackingOrder::baseOrderAndConstraintsStandaloneApi()
{
    StackingBaseOrder base;
    StackingConstraints constraints;
    QObject r1, r2, c1, g1, orphan;

    base.insert(&r1, StackingLayer::Normal);
    base.insert(&r2, StackingLayer::Normal);
    base.insert(&c1, StackingLayer::Normal);
    base.insert(&g1, StackingLayer::Normal);
    base.insert(&orphan, StackingLayer::Popup);

    QVERIFY(constraints.setParent(&c1, &r1));
    QVERIFY(constraints.setParent(&g1, &c1));
    QVERIFY(!constraints.setParent(&r1, &g1)); // cycle rejected
    QVERIFY(!constraints.setParent(&r1, &r1)); // self-cycle rejected

    const auto derived = computeDerivedStackingOrder(base, constraints);
    QList<QObject *> items;
    for (const StackingEntry &entry : derived)
        items.append(entry.item.data());
    QCOMPARE(items, QList<QObject *>({ &r1, &c1, &g1, &r2, &orphan }));

    QVERIFY(constraints.clearChildrenOf(&c1));
    QCOMPARE(constraints.parentOf(&g1), nullptr);
    QCOMPARE(constraints.directChildCount(&r1, base), 1);
    QCOMPARE(constraints.directChildCount(&c1, base), 0);

    auto *ephemeral = new QObject;
    base.insert(ephemeral, StackingLayer::Normal);
    QVERIFY(constraints.setParent(ephemeral, &r2));
    delete ephemeral;
    QVERIFY(base.prune());
    QVERIFY(constraints.prune());
    QCOMPARE(constraints.directChildCount(&r2, base), 0);

    // Missing targets must fail without removing the item from its bucket.
    QObject missing;
    const auto itemsBefore = computeDerivedStackingOrder(base, constraints);
    QVERIFY(!base.moveAfter(&r1, &missing));
    QVERIFY(!base.moveBefore(&r1, &missing));
    const auto itemsAfter = computeDerivedStackingOrder(base, constraints);
    QCOMPARE(itemsAfter.size(), itemsBefore.size());
    for (int i = 0; i < itemsBefore.size(); ++i)
        QCOMPARE(itemsAfter.at(i).item.data(), itemsBefore.at(i).item.data());
}

void TestStackingOrder::stackingLayerIndexMatchesTable()
{
    QCOMPARE(static_cast<int>(kAllStackingLayers.size()),
             static_cast<int>(StackingLayer::PrivilegedOverlay) / 100 + 1);
    QCOMPARE(stackingLayerIndex(StackingLayer::Unset), -1);

    QSet<StackingLayer> seen;
    for (int i = 0; i < static_cast<int>(kAllStackingLayers.size()); ++i) {
        const StackingLayer layer = kAllStackingLayers.at(i);
        QVERIFY(!seen.contains(layer));
        seen.insert(layer);
        QCOMPARE(stackingLayerIndex(layer), i);
        QCOMPARE(stackingRank(layer), i * 100);
    }
    QCOMPARE(seen.size(), static_cast<int>(kAllStackingLayers.size()));
}

void TestStackingOrder::insertAboveAndBelowRejectNoOpAndCrossGroup()
{
    StackingOrder order;
    QObject parentA, childA, parentB, childB, outsider;
    order.insert(&parentA, StackingLayer::Normal);
    order.insert(&childA, StackingLayer::Normal, &parentA);
    order.insert(&parentB, StackingLayer::Normal);
    order.insert(&childB, StackingLayer::Normal, &parentB);
    order.insert(&outsider, StackingLayer::Normal);

    const auto before = order.ordered();
    // Moving a parent relative to its own same-band descendant is a no-op (anchor == item).
    QVERIFY(!order.insertAbove(&parentA, &childA));
    QVERIFY(!order.insertBelow(&parentA, &childA));
    // Moving a child relative to its own same-band parent is also rejected.
    QVERIFY(!order.insertAbove(&childA, &parentA));
    QVERIFY(!order.insertBelow(&childA, &parentA));
    // Moving a child across different same-band parent groups is rejected.
    QVERIFY(!order.insertAbove(&childA, &childB));
    QVERIFY(!order.insertBelow(&childA, &parentB));
    QVERIFY(!order.insertAbove(&childA, &outsider));
    QCOMPARE(order.ordered(), before);
}

void TestStackingOrder::transactionOverflowPreservesDirtyStateAndCallsOverflowCallback()
{
    int overflowCalls = 0;
    bool reenter = true;
    QList<QSet<StackingLayer>> seenBands;
    StackingUpdateTransaction tx;
    tx.setFlushCallback([&](const QSet<StackingLayer> &bands, bool) {
        seenBands.append(bands);
        if (reenter)
            tx.markBandDirty(StackingLayer::Popup);
    });
    tx.setOverflowCallback([&] {
        ++overflowCalls;
        QVERIFY(!tx.isFlushing());
        QVERIFY(tx.hasPendingWork());
    });

    QTest::ignoreMessage(QtWarningMsg,
                         QRegularExpression(QStringLiteral("exceeded maximum re-entrant flush passes")));
    tx.markBandDirty(StackingLayer::Normal);
    QCOMPARE(seenBands.size(), 8);
    QCOMPARE(overflowCalls, 1);
    QVERIFY(tx.exceededMaxPasses());
    QVERIFY(tx.hasPendingWork());

    reenter = false;
    tx.flush();
    QCOMPARE(seenBands.size(), 9);
    QCOMPARE(seenBands.last(), QSet<StackingLayer>({ StackingLayer::Popup }));
    QVERIFY(!tx.exceededMaxPasses());
    QVERIFY(!tx.hasPendingWork());
}

QTEST_MAIN(TestStackingOrder)
#include "main.moc"
