// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "core/rootuiregistry.h"
#include "session/layershellarrange.h"

#include <QQuickItem>
#include <QSet>
#include <QTest>

#include <algorithm>
#include <memory>

class LayerShellArrangeTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testFullWidthOutranksNarrowRegardlessOfOrder();
    void testProtocolLayerDescendingOrder();
    void testSubBandDoesNotAffectProtocolLayerOrder();
    void testSameLayerSameWeightStableFallback();
    void testStrictWeakOrderingInvariants();
    void testTransactionUnblockedImmediateFlush();
    void testTransactionNestedBlockerCoalesces();
    void testTransactionReentrancyBounded();
    void testTransactionConsecutiveOverflowRetryCapped();
    void testTransactionOverflowCallbackClearedByShutdown();
    void testTransactionFlushDeferredWhileBlocked();
    void testTransactionDiscardOutputSkipsRemovedOutput();
    void testTransactionDestroyedPointerSkippedAndShutdown();
    void testRootUiSpecTableAndRegistry();
};

void LayerShellArrangeTest::testFullWidthOutranksNarrowRegardlessOfOrder()
{
    // Both in protocol layer Top(2): narrow panel vs full-width panel.
    const LayerArrangeKey narrow { .protocolLayerRank = 2,
                                   .anchorWeight = layerAnchorWeight(true, false),
                                   .stackingOrderIndex = 0,
                                   .insertionIndex = 0 };
    const LayerArrangeKey full { .protocolLayerRank = 2,
                                 .anchorWeight = layerAnchorWeight(true, true),
                                 .stackingOrderIndex = 5,
                                 .insertionIndex = 1 };
    QVERIFY(layerArrangeKeyLess(full, narrow));
    QVERIFY(!layerArrangeKeyLess(narrow, full));

    // Reversed insertion / stacking order produces the same relative order.
    const LayerArrangeKey fullFirst { .protocolLayerRank = 2,
                                      .anchorWeight = layerAnchorWeight(true, true),
                                      .stackingOrderIndex = 0,
                                      .insertionIndex = 0 };
    const LayerArrangeKey narrowSecond { .protocolLayerRank = 2,
                                         .anchorWeight = layerAnchorWeight(false, true),
                                         .stackingOrderIndex = 1,
                                         .insertionIndex = 1 };
    QVERIFY(layerArrangeKeyLess(fullFirst, narrowSecond));
    QVERIFY(!layerArrangeKeyLess(narrowSecond, fullFirst));
}

void LayerShellArrangeTest::testProtocolLayerDescendingOrder()
{
    QList<LayerArrangeKey> keys = {
        { .protocolLayerRank = 0, .anchorWeight = 1, .stackingOrderIndex = 0, .insertionIndex = 0 },
        { .protocolLayerRank = 1, .anchorWeight = 1, .stackingOrderIndex = 1, .insertionIndex = 1 },
        { .protocolLayerRank = 2, .anchorWeight = 0, .stackingOrderIndex = 2, .insertionIndex = 2 },
        { .protocolLayerRank = 3, .anchorWeight = 0, .stackingOrderIndex = 3, .insertionIndex = 3 },
        { .protocolLayerRank = -1, .anchorWeight = 1, .stackingOrderIndex = 4, .insertionIndex = 4 },
    };
    std::sort(keys.begin(), keys.end(), layerArrangeKeyLess);
    QCOMPARE(keys[0].protocolLayerRank, 3);
    QCOMPARE(keys[1].protocolLayerRank, 2);
    QCOMPARE(keys[2].protocolLayerRank, 1);
    QCOMPARE(keys[3].protocolLayerRank, 0);
    QCOMPARE(keys[4].protocolLayerRank, -1);
}

void LayerShellArrangeTest::testSubBandDoesNotAffectProtocolLayerOrder()
{
    // Both LayerTopLaunchpad (visual 800) and LayerTop (visual 900) share
    // protocol layer Top(2). Sorting uses protocolLayerRank, so a full-width
    // panel in Top(2) outranks a narrow panel in Top(2) regardless of visual band.
    const LayerArrangeKey launchpadFull { .protocolLayerRank = 2,
                                          .anchorWeight = layerAnchorWeight(true, true),
                                          .stackingOrderIndex = 10,
                                          .insertionIndex = 1 };
    const LayerArrangeKey topNarrow { .protocolLayerRank = 2,
                                      .anchorWeight = layerAnchorWeight(true, false),
                                      .stackingOrderIndex = 2,
                                      .insertionIndex = 0 };
    QVERIFY(layerArrangeKeyLess(launchpadFull, topNarrow));

    // Same for BackgroundDesktop(100) vs Background(0): both share rank 0.
    const LayerArrangeKey bgFull { .protocolLayerRank = 0,
                                   .anchorWeight = layerAnchorWeight(true, true),
                                   .stackingOrderIndex = 8,
                                   .insertionIndex = 1 };
    const LayerArrangeKey bgDesktopNarrow { .protocolLayerRank = 0,
                                            .anchorWeight = layerAnchorWeight(false, false),
                                            .stackingOrderIndex = 1,
                                            .insertionIndex = 0 };
    QVERIFY(layerArrangeKeyLess(bgFull, bgDesktopNarrow));
}

void LayerShellArrangeTest::testSameLayerSameWeightStableFallback()
{
    const LayerArrangeKey stackedFirst { .protocolLayerRank = 2,
                                         .anchorWeight = 0,
                                         .stackingOrderIndex = 1,
                                         .insertionIndex = 4 };
    const LayerArrangeKey stackedSecond { .protocolLayerRank = 2,
                                          .anchorWeight = 0,
                                          .stackingOrderIndex = 3,
                                          .insertionIndex = 0 };
    const LayerArrangeKey unregEarlier { .protocolLayerRank = 2,
                                         .anchorWeight = 0,
                                         .stackingOrderIndex = -1,
                                         .insertionIndex = 1 };
    const LayerArrangeKey unregLater { .protocolLayerRank = 2,
                                       .anchorWeight = 0,
                                       .stackingOrderIndex = -1,
                                       .insertionIndex = 2 };

    QList<LayerArrangeKey> keys = { unregLater, stackedSecond, unregEarlier, stackedFirst };
    std::sort(keys.begin(), keys.end(), layerArrangeKeyLess);
    QCOMPARE(keys[0].stackingOrderIndex, 1);
    QCOMPARE(keys[1].stackingOrderIndex, 3);
    QCOMPARE(keys[2].insertionIndex, 1);
    QCOMPARE(keys[3].insertionIndex, 2);
}

void LayerShellArrangeTest::testStrictWeakOrderingInvariants()
{
    const QList<LayerArrangeKey> samples = {
        { 3, 1, 0, 0 }, { 3, 0, -1, 1 }, { 2, 1, 2, 2 }, { 2, 0, 0, 3 },
        { 2, 0, -1, 4 }, { 2, 0, -1, 5 }, { 1, 1, -1, 6 }, { 0, 0, 1, 7 },
    };
    for (int i = 0; i < samples.size(); ++i) {
        QVERIFY(!layerArrangeKeyLess(samples[i], samples[i]));
        for (int j = 0; j < samples.size(); ++j) {
            if (layerArrangeKeyLess(samples[i], samples[j]))
                QVERIFY(!layerArrangeKeyLess(samples[j], samples[i]));
            for (int k = 0; k < samples.size(); ++k) {
                if (layerArrangeKeyLess(samples[i], samples[j])
                    && layerArrangeKeyLess(samples[j], samples[k])) {
                    QVERIFY(layerArrangeKeyLess(samples[i], samples[k]));
                }
            }
        }
    }
}

void LayerShellArrangeTest::testTransactionUnblockedImmediateFlush()
{
    int lastSoCount = 0;
    int lastOutCount = 0;
    LayerArrangeTransaction tx([&](const auto &sos, const auto &outs) {
        lastSoCount = sos.size();
        lastOutCount = outs.size();
    });
    QObject so;
    QObject out;
    tx.markSessionOutput(&so);
    QCOMPARE(tx.flushCount(), 1ULL);
    QCOMPARE(lastSoCount, 1);
    QCOMPARE(lastOutCount, 0);

    tx.markOutput(&out);
    QCOMPARE(tx.flushCount(), 2ULL);
    QCOMPARE(lastSoCount, 0);
    QCOMPARE(lastOutCount, 1);
}

void LayerShellArrangeTest::testTransactionNestedBlockerCoalesces()
{
    int flushedSessions = 0;
    int flushedOutputs = 0;
    LayerArrangeTransaction tx([&](const auto &sos, const auto &outs) {
        flushedSessions = sos.size();
        flushedOutputs = outs.size();
    });
    QObject so1;
    QObject so2;
    QObject out1;

    tx.begin();
    tx.markSessionOutput(&so1);
    tx.begin();
    tx.markSessionOutput(&so1); // duplicate
    tx.markSessionOutput(&so2);
    tx.markOutput(&out1);
    tx.markOutput(&out1); // duplicate
    tx.end();
    QCOMPARE(tx.flushCount(), 0ULL);
    tx.end();

    QCOMPARE(tx.flushCount(), 1ULL);
    QCOMPARE(flushedSessions, 2);
    QCOMPARE(flushedOutputs, 1);
    QVERIFY(!tx.hasPendingWork());
    QVERIFY(!tx.exceededMaxPasses());
}

void LayerShellArrangeTest::testTransactionReentrancyBounded()
{
    QObject out;
    int overflowCalls = 0;
    bool reenter = true;
    LayerArrangeTransaction tx;
    tx.setFlushCallback([&](const auto &, const auto &) {
        if (reenter)
            tx.markOutput(&out); // always re-dirtied
    });
    tx.setOverflowCallback([&] {
        ++overflowCalls;
        // The callback runs after m_inFlush was cleared, with the leftover
        // dirty entries still pending so a later flush can pick them up.
        QVERIFY(!tx.isFlushing());
        QVERIFY(tx.hasPendingWork());
    });

    tx.markOutput(&out);
    QCOMPARE(tx.flushCount(), static_cast<uint64_t>(LayerArrangeTransaction::kMaxFlushPasses));
    QVERIFY(tx.exceededMaxPasses());
    // Overflow must preserve the dirty entries: dropping them would leave the
    // per-output exclusive zone and the restore-rect migration permanently
    // stale, since no later signal would re-drive the arrange.
    QVERIFY(tx.hasPendingWork());
    QVERIFY(!tx.isFlushing());
    QCOMPARE(overflowCalls, 1);

    // Once the re-entrant marking stops, a later flush drains the leftovers.
    reenter = false;
    tx.flush();
    QCOMPARE(tx.flushCount(), static_cast<uint64_t>(LayerArrangeTransaction::kMaxFlushPasses) + 1);
    QVERIFY(!tx.exceededMaxPasses());
    QVERIFY(!tx.hasPendingWork());
    QCOMPARE(overflowCalls, 1);
}

void LayerShellArrangeTest::testTransactionConsecutiveOverflowRetryCapped()
{
    QObject out;
    int overflowCalls = 0;
    bool reenter = true;
    LayerArrangeTransaction tx;
    tx.setFlushCallback([&](const auto &, const auto &) {
        if (reenter)
            tx.markOutput(&out);
    });
    tx.setOverflowCallback([&] {
        ++overflowCalls;
    });

    tx.markOutput(&out);
    for (int i = 1; i < LayerArrangeTransaction::kMaxConsecutiveOverflows; ++i) {
        QVERIFY(!tx.retryBudgetExhausted());
        QCOMPARE(tx.consecutiveOverflows(), i);
        QCOMPARE(overflowCalls, i);
        tx.flush();
    }

    QCOMPARE(tx.consecutiveOverflows(), LayerArrangeTransaction::kMaxConsecutiveOverflows);
    QVERIFY(tx.retryBudgetExhausted());
    QVERIFY(tx.hasPendingWork());
    QCOMPARE(overflowCalls, LayerArrangeTransaction::kMaxConsecutiveOverflows - 1);

    // Further overflowing flushes stay capped and do not re-queue retries.
    tx.flush();
    QVERIFY(tx.retryBudgetExhausted());
    QVERIFY(tx.hasPendingWork());
    QCOMPARE(overflowCalls, LayerArrangeTransaction::kMaxConsecutiveOverflows - 1);

    // Once re-dirtying stops and a flush converges, the retry budget resets.
    reenter = false;
    tx.flush();
    QCOMPARE(tx.consecutiveOverflows(), 0);
    QVERIFY(!tx.retryBudgetExhausted());
    QVERIFY(!tx.hasPendingWork());
    QCOMPARE(overflowCalls, LayerArrangeTransaction::kMaxConsecutiveOverflows - 1);
}

void LayerShellArrangeTest::testTransactionOverflowCallbackClearedByShutdown()
{
    QObject out;
    int overflowCalls = 0;
    LayerArrangeTransaction tx;
    tx.setFlushCallback([&](const auto &, const auto &) {
        tx.markOutput(&out); // always re-dirtied
    });
    tx.setOverflowCallback([&] {
        ++overflowCalls;
    });

    tx.shutdown();
    QVERIFY(tx.isShutdown());
    QObject afterShutdown;
    tx.markOutput(&afterShutdown);
    tx.flush();
    QVERIFY(!tx.hasPendingWork());
    // A shut-down transaction must not fire the overflow callback: the
    // coordinator drops it before shutdown, and a queued retry would touch
    // torn-down SessionOutputs.
    QCOMPARE(overflowCalls, 0);
}

void LayerShellArrangeTest::testTransactionFlushDeferredWhileBlocked()
{
    int flushedOutputs = 0;
    LayerArrangeTransaction tx([&](const auto &, const auto &outs) {
        flushedOutputs = outs.size();
    });
    QObject out;

    tx.begin();
    tx.markOutput(&out);
    tx.flush(); // must be deferred while blocked
    QCOMPARE(tx.flushCount(), 0ULL);
    QVERIFY(tx.hasPendingWork());
    tx.end();

    QCOMPARE(tx.flushCount(), 1ULL);
    QCOMPARE(flushedOutputs, 1);
    QVERIFY(!tx.hasPendingWork());
}

void LayerShellArrangeTest::testTransactionDiscardOutputSkipsRemovedOutput()
{
    QList<QObject *> seenSessions;
    QList<QObject *> seenOutputs;
    LayerArrangeTransaction tx([&](const auto &sos, const auto &outs) {
        for (const auto &s : sos)
            seenSessions.append(s.data());
        for (const auto &o : outs)
            seenOutputs.append(o.data());
    });
    QObject oldSo;
    QObject newSo;
    QObject oldOut;
    QObject newOut;

    tx.begin();
    tx.markSessionOutput(&oldSo);
    tx.markOutput(&oldOut);
    tx.markSessionOutput(&newSo);
    tx.markOutput(&newOut);
    tx.removeSessionOutput(&oldSo);
    tx.removeOutput(&oldOut);
    tx.end();

    QCOMPARE(tx.flushCount(), 1ULL);
    QCOMPARE(seenSessions, QList<QObject *>({ &newSo }));
    QCOMPARE(seenOutputs, QList<QObject *>({ &newOut }));
}

void LayerShellArrangeTest::testTransactionDestroyedPointerSkippedAndShutdown()
{
    int liveSessionsSeen = 0;
    LayerArrangeTransaction tx([&](const auto &sos, const auto &) {
        for (const auto &ptr : sos) {
            if (ptr)
                ++liveSessionsSeen;
        }
    });

    tx.begin();
    {
        QObject transient;
        tx.markSessionOutput(&transient);
    } // transient destroyed before flush
    tx.end();
    QCOMPARE(tx.flushCount(), 1ULL);
    QCOMPARE(liveSessionsSeen, 0);

    tx.shutdown();
    QVERIFY(tx.isShutdown());
    QObject afterShutdown;
    tx.markSessionOutput(&afterShutdown);
    tx.markOutput(&afterShutdown);
    tx.flush();
    QCOMPARE(tx.flushCount(), 1ULL);
}

void LayerShellArrangeTest::testRootUiSpecTableAndRegistry()
{
    QSet<QString> names;
    int dynamicCount = 0;
    for (const auto &spec : rootUiSpecs()) {
        QVERIFY(spec.name && spec.name[0] != '\0');
        const QString name = QString::fromLatin1(spec.name);
        QVERIFY(!names.contains(name));
        names.insert(name);
        if (spec.dynamicZ) {
            ++dynamicCount;
            QVERIFY(spec.anchorNote && spec.anchorNote[0] != '\0');
        } else {
            QVERIFY(spec.layer != StackingLayer::Unset);
        }
    }
    QCOMPARE(names.size(), 9);
    QCOMPARE(dynamicCount, 1);

    RootUiRegistry registry;
    QQuickItem lockItem;
    QQuickItem previewA;
    QQuickItem previewB;
    QQuickItem edgePreview;
    edgePreview.setZ(456.0);

    registry.registerItem(RootUiRole::LockScreenLoginView, &lockItem);
    registry.registerItem(RootUiRole::DockPreview, &previewA, QStringLiteral("sessionA"));
    registry.registerItem(RootUiRole::DockPreview, &previewB, QStringLiteral("sessionB"));
    registry.registerItem(RootUiRole::EdgeTilePreview, &edgePreview);

    QCOMPARE(lockItem.z(), qreal(stackingZ(StackingLayer::LockScreen, LockScreenLoginViewZOffset)));
    QCOMPARE(previewA.z(), qreal(stackingZ(StackingLayer::Popup, DockPreviewZOffset)));
    QCOMPARE(previewB.z(), qreal(stackingZ(StackingLayer::Popup, DockPreviewZOffset)));
    QCOMPARE(edgePreview.z(), 456.0); // dynamic item z must not be overwritten

    // Re-registering same item deduplicates.
    registry.registerItem(RootUiRole::DockPreview, &previewA, QStringLiteral("sessionA-v2"));
    QCOMPARE(registry.liveCount(), 4);

    // Dynamic item reads live z and reports dynamic anchor note.
    edgePreview.setZ(789.0);
    bool foundEdge = false;
    bool foundUpdatedPreview = false;
    for (const auto &snap : registry.snapshot()) {
        if (snap.role == QLatin1String("edgeTilePreview")) {
            foundEdge = true;
            QVERIFY(snap.dynamic);
            QCOMPARE(snap.z, 789);
            QCOMPARE(snap.anchorNote, QStringLiteral("below draggedSurface"));
        } else if (snap.role == QLatin1String("dockPreview")
                   && snap.tag == QLatin1String("sessionA-v2")) {
            foundUpdatedPreview = true;
        }
    }
    QVERIFY(foundEdge);
    QVERIFY(foundUpdatedPreview);

    // Auto-prune destroyed items.
    {
        auto temp = std::make_unique<QQuickItem>();
        registry.registerItem(RootUiRole::TaskSwitcher, temp.get());
        QCOMPARE(registry.liveCount(), 5);
    }
    QCOMPARE(registry.liveCount(), 4);
}

QTEST_MAIN(LayerShellArrangeTest)
#include "main.moc"
