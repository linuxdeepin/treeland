// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <QList>
#include <QObject>
#include <QPointer>

#include <utility>

// Pure bookkeeping for SurfacePolicyCoordinator's pending work: block nesting,
// re-entrancy markers, the pending refresh-all flag, the pending surface queue,
// and overflow-retry accounting.
//
// It owns no server, surface or policy state, so every rule that decides
// whether a refresh is dropped, deferred or retried can be unit tested without
// a compositor. SurfacePolicyCoordinator keeps the control flow and calls into
// this class; the two sibling transactions (StackingUpdateTransaction,
// LayerArrangeTransaction) are pure for the same reason.
class SurfaceRefreshQueue
{
public:
    // Pass budget for one drain / refreshAll run. Reaching it is an overflow:
    // pending work is kept, never dropped, and retried through the queued path.
    static constexpr int kMaxPasses = 8;
    // Consecutive overflows after which no further retry is queued. Without a
    // cap, a policy write that unconditionally re-dirties the queue would
    // re-queue a retry on every event-loop turn and never converge.
    static constexpr int kMaxConsecutiveOverflows = 8;

    void shutdown()
    {
        m_shuttingDown = true;
        clearPending();
        m_pendingOverflowRetry = false;
    }
    bool isShuttingDown() const { return m_shuttingDown; }

    void beginBlock() { ++m_blockDepth; }
    // True when the outermost block just closed, i.e. the caller should drain.
    bool endBlock()
    {
        if (m_blockDepth == 0)
            return false;
        --m_blockDepth;
        return m_blockDepth == 0;
    }
    bool isBlocked() const { return m_blockDepth > 0; }

    // Scoped markers owned by the caller (they bracket real work).
    void setInRefreshAll(bool active) { m_inRefreshAll = active; }
    void setInApply(bool active) { m_inApply = active; }
    bool isInRefreshAll() const { return m_inRefreshAll; }
    bool isInApply() const { return m_inApply; }
    // True while a refresh is already running, so a new request must be queued
    // instead of recursing.
    bool isReentrant() const { return m_inRefreshAll || m_inApply; }

    // A full refresh supersedes the individually queued surfaces: refreshAll()
    // walks every surface itself.
    void requestRefreshAll()
    {
        if (m_shuttingDown)
            return;
        m_pendingRefreshAll = true;
        m_pendingSurfaces.clear();
    }
    // Returns false when the surface is not queued, because a full refresh is
    // already pending (it covers this surface too) or it is already queued.
    bool queueSurface(QObject *surface)
    {
        if (m_shuttingDown || !surface || m_pendingRefreshAll)
            return false;
        for (const auto &existing : m_pendingSurfaces) {
            if (existing.data() == surface)
                return false;
        }
        m_pendingSurfaces.append(QPointer<QObject>(surface));
        return true;
    }

    bool hasPendingRefreshAll() const { return m_pendingRefreshAll; }
    bool hasPendingSurfaces() const { return !m_pendingSurfaces.isEmpty(); }
    bool hasPendingWork() const { return m_pendingRefreshAll || !m_pendingSurfaces.isEmpty(); }

    // Hands the queued surfaces to the caller and empties the queue. Surfaces
    // destroyed in the meantime arrive as null and must be skipped.
    QList<QPointer<QObject>> takePendingSurfaces()
    {
        return std::exchange(m_pendingSurfaces, {});
    }
    // Consumed by refreshAll() once it starts walking every surface.
    void clearPendingRefreshAll() { m_pendingRefreshAll = false; }
    void clearPending()
    {
        m_pendingRefreshAll = false;
        m_pendingSurfaces.clear();
    }

    // Pass budget for one run; resetPasses() starts a new run.
    void resetPasses() { m_passes = 0; }
    // False when the budget is exhausted: the caller must stop and treat the
    // run as overflowed.
    bool nextPass() { return m_passes++ < kMaxPasses; }

    void noteOverflow() { ++m_consecutiveOverflows; }
    // A run that finished within budget resets the retry budget.
    void noteConverged() { m_consecutiveOverflows = 0; }
    int consecutiveOverflows() const { return m_consecutiveOverflows; }
    bool retryBudgetExhausted() const { return m_consecutiveOverflows >= kMaxConsecutiveOverflows; }

    // Coalesces retries: while one is queued no further invoke is needed, and
    // once the budget is exhausted no retry is queued at all.
    bool canQueueOverflowRetry() const
    {
        return !m_shuttingDown && !m_pendingOverflowRetry && !retryBudgetExhausted();
    }
    void markOverflowRetryQueued() { m_pendingOverflowRetry = true; }
    void clearOverflowRetryQueued() { m_pendingOverflowRetry = false; }
    bool isOverflowRetryQueued() const { return m_pendingOverflowRetry; }

private:
    QList<QPointer<QObject>> m_pendingSurfaces;
    int m_blockDepth = 0;
    int m_passes = 0;
    int m_consecutiveOverflows = 0;
    bool m_shuttingDown = false;
    bool m_inRefreshAll = false;
    bool m_inApply = false;
    bool m_pendingRefreshAll = false;
    bool m_pendingOverflowRetry = false;
};
