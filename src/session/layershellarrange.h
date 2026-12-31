// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QScopeGuard>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <functional>
#include <utility>

// Pure sorting key for layer-shell arrangement inside a single SessionOutput.
// Primary order follows the Wayland protocol layer (Overlay > Top > Bottom >
// Background) rather than visual StackingLayer sub-bands, so sub-bands such as
// LayerTopLaunchpad or BackgroundDesktop do not distort exclusive-zone order.
struct LayerArrangeKey
{
    int protocolLayerRank = -1; // Overlay=3, Top=2, Bottom=1, Background=0, unknown=-1
    int anchorWeight = 0;       // Full-width (Left|Right) = 1, otherwise 0
    int stackingOrderIndex = -1; // StackingOrder::indexOf(), -1 when unregistered
    int insertionIndex = 0;     // Original index in SessionOutput::m_layers snapshot
};

inline constexpr int layerAnchorWeight(bool anchoredLeft, bool anchoredRight)
{
    return (anchoredLeft && anchoredRight) ? 1 : 0;
}

inline constexpr bool layerArrangeKeyLess(const LayerArrangeKey &a, const LayerArrangeKey &b)
{
    if (a.protocolLayerRank != b.protocolLayerRank)
        return a.protocolLayerRank > b.protocolLayerRank;
    if (a.anchorWeight != b.anchorWeight)
        return a.anchorWeight > b.anchorWeight;
    const int aIdx = a.stackingOrderIndex >= 0 ? a.stackingOrderIndex : INT_MAX;
    const int bIdx = b.stackingOrderIndex >= 0 ? b.stackingOrderIndex : INT_MAX;
    if (aIdx != bIdx)
        return aIdx < bIdx;
    return a.insertionIndex < b.insertionIndex;
}

// Pure synchronous RAII transaction state machine for coalescing layer-shell
// arrangement across SessionOutputs and physical Outputs. Kept free of Wayland
// and wlroots dependencies so it can be unit-tested directly.
class LayerArrangeTransaction
{
public:
    static constexpr int kMaxFlushPasses = 8;
    static constexpr int kMaxConsecutiveOverflows = 8;

    using FlushCallback = std::function<void(const QList<QPointer<QObject>> &dirtySessionOutputs,
                                             const QList<QPointer<QObject>> &dirtyOutputs)>;
    using OverflowCallback = std::function<void()>;

    explicit LayerArrangeTransaction(FlushCallback callback = {})
        : m_flushCallback(std::move(callback))
    {
    }

    void setFlushCallback(FlushCallback callback)
    {
        m_flushCallback = std::move(callback);
    }

    void setOverflowCallback(OverflowCallback callback)
    {
        m_overflowCallback = std::move(callback);
    }

    void begin()
    {
        ++m_blockDepth;
    }

    void end()
    {
        if (m_blockDepth == 0)
            return;
        --m_blockDepth;
        if (m_blockDepth == 0 && !m_inFlush && hasPendingWork())
            flush();
    }

    void shutdown()
    {
        m_shutdown = true;
        m_dirtySessionOutputs.clear();
        m_dirtyOutputs.clear();
        m_consecutiveOverflows = 0;
    }

    bool isBlocked() const { return m_blockDepth > 0; }
    bool isFlushing() const { return m_inFlush; }
    bool isShutdown() const { return m_shutdown; }
    int blockDepth() const { return m_blockDepth; }
    bool hasPendingWork() const
    {
        return !m_dirtySessionOutputs.isEmpty() || !m_dirtyOutputs.isEmpty();
    }
    uint64_t flushCount() const { return m_flushCount; }
    bool exceededMaxPasses() const { return m_exceededMaxPasses; }
    int consecutiveOverflows() const { return m_consecutiveOverflows; }
    bool retryBudgetExhausted() const
    {
        return m_consecutiveOverflows >= kMaxConsecutiveOverflows;
    }

    void markSessionOutput(QObject *sessionOutput)
    {
        if (m_shutdown || !sessionOutput)
            return;
        if (!containsObject(m_dirtySessionOutputs, sessionOutput))
            m_dirtySessionOutputs.append(QPointer<QObject>(sessionOutput));
        if (m_blockDepth == 0 && !m_inFlush)
            flush();
    }

    void markOutput(QObject *out)
    {
        if (m_shutdown || !out)
            return;
        if (!containsObject(m_dirtyOutputs, out))
            m_dirtyOutputs.append(QPointer<QObject>(out));
        if (m_blockDepth == 0 && !m_inFlush)
            flush();
    }

    void removeSessionOutput(const QObject *sessionOutput)
    {
        removeObject(m_dirtySessionOutputs, sessionOutput);
    }

    void removeOutput(const QObject *out)
    {
        removeObject(m_dirtyOutputs, out);
    }

    void flush()
    {
        if (m_shutdown || m_inFlush || m_blockDepth > 0 || !hasPendingWork())
            return;

        bool overflowed = false;
        OverflowCallback overflowCallback;
        {
            m_inFlush = true;
            m_exceededMaxPasses = false;
            [[maybe_unused]] auto resetInFlush = qScopeGuard([this] {
                m_inFlush = false;
            });

            int pass = 0;
            while (!m_shutdown && hasPendingWork() && pass < kMaxFlushPasses) {
                ++pass;
                const auto sessionSnapshot = std::exchange(m_dirtySessionOutputs, {});
                const auto outputSnapshot = std::exchange(m_dirtyOutputs, {});
                ++m_flushCount;
                if (m_flushCallback)
                    m_flushCallback(sessionSnapshot, outputSnapshot);
            }

            // Keep the remaining dirty entries: dropping them would leave the
            // per-output exclusive zone and the restore-rect migration
            // permanently stale. The overflow callback re-drives flush() later,
            // capped at kMaxConsecutiveOverflows so a stuck callback cannot
            // spin the event loop forever.
            if (!m_shutdown && hasPendingWork()) {
                m_exceededMaxPasses = true;
                ++m_consecutiveOverflows;
                if (!retryBudgetExhausted()) {
                    overflowed = true;
                    overflowCallback = m_overflowCallback;
                }
            } else if (!m_shutdown) {
                m_consecutiveOverflows = 0;
            }
        }

        if (overflowed && !m_shutdown && hasPendingWork() && overflowCallback)
            overflowCallback();
    }

private:
    static bool containsObject(const QList<QPointer<QObject>> &list, const QObject *obj)
    {
        for (const auto &entry : list) {
            if (entry.data() == obj)
                return true;
        }
        return false;
    }

    static void removeObject(QList<QPointer<QObject>> &list, const QObject *obj)
    {
        list.erase(std::remove_if(list.begin(),
                                  list.end(),
                                  [obj](const QPointer<QObject> &entry) {
                                      return !entry || entry.data() == obj;
                                  }),
                   list.end());
    }

    FlushCallback m_flushCallback;
    OverflowCallback m_overflowCallback;
    QList<QPointer<QObject>> m_dirtySessionOutputs;
    QList<QPointer<QObject>> m_dirtyOutputs;
    int m_blockDepth = 0;
    int m_consecutiveOverflows = 0;
    bool m_inFlush = false;
    bool m_shutdown = false;
    bool m_exceededMaxPasses = false;
    uint64_t m_flushCount = 0;
};
