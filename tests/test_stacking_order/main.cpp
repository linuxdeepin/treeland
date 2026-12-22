// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "core/stackingorder.h"

#include <QObject>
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
    void layerRoundTrip();
};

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

void TestStackingOrder::layerRoundTrip()
{
    // Local z keeps the historical per-container values so the existing
    // behavior is preserved in stage 1.
    QCOMPARE(stackingLocalZ(StackingLayer::Normal), 0);
    QCOMPARE(stackingLocalZ(StackingLayer::NormalAlwaysOnTop), 1);
    QCOMPARE(stackingLocalZ(StackingLayer::NormalOverlay), 2);
    QCOMPARE(stackingLocalZ(StackingLayer::PrivilegedOverlay), 3);
    QCOMPARE(stackingLocalZ(StackingLayer::NormalAlwaysOnBottom), -1);
    QCOMPARE(stackingLocalZ(StackingLayer::BackgroundDesktop), 1);
    QCOMPARE(stackingLocalZ(StackingLayer::LayerTopLaunchpad), -1);
    QCOMPARE(stackingLocalZ(StackingLayer::Popup), 5);
}

QTEST_MAIN(TestStackingOrder)
#include "main.moc"
