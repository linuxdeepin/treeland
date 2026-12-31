// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "core/surfacepolicy.h"
#include "core/surfacepolicyqueue.h"

#include <QObject>
#include <QTest>

class TestSurfacePolicy : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void visibilityMatrix();
    void workspaceHidingDerivation();
    void lockScreenPolicyChannels();
    void inputAndActivationPolicyMatrix();
    void effectiveEnabledCombinesRenderingAndInput();
    void queueNestingAndReentrancy();
    void queuePendingSupersedeAndDedup();
    void queuePassBudgetOverflowsAndKeepsPending();
    void queueOverflowRetryCoalescesAndIsCapped();
    void queueShutdownRefusesEverything();
    void activationRefusalMatchesPredicate();
    void previewingBypassesOnlyTheThreeHidingTerms();
};

void TestSurfacePolicy::visibilityMatrix()
{
    SurfaceVisibilityInputs base;
    base.renderingEnabled = true;
    base.mapped = true;
    QVERIFY(computeSurfaceVisible(base));

    auto in = base;
    in.aboutToRemove = true;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.renderingEnabled = false;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.mapped = false;
    in.splashVisible = false;
    QVERIFY(!computeSurfaceVisible(in));
    in.splashVisible = true;
    QVERIFY(computeSurfaceVisible(in));

    in = base;
    in.minimized = true;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.hiddenByWorkspace = true;
    QVERIFY(!computeSurfaceVisible(in));
    in.showOnAllWorkspace = true;
    QVERIFY(computeSurfaceVisible(in));

    in = base;
    in.hiddenByShowDesk = true;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.socketEnabled = false;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.confirmHideByLockScreen = true;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.hiddenByLockScreen = true;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.hasInputPopupParent = false;
    QVERIFY(!computeSurfaceVisible(in));
}

void TestSurfacePolicy::workspaceHidingDerivation()
{
    WorkspaceVisibilityInputs in;
    in.workspaceId = 1;
    in.hasWorkspaceModel = true;
    in.workspaceModelVisible = false;
    QVERIFY(computeHiddenByWorkspace(in));

    in.workspaceModelVisible = true;
    QVERIFY(!computeHiddenByWorkspace(in));

    in.workspaceModelVisible = false;
    QVERIFY(computeHiddenByWorkspace(in));

    // Keeping hiddenByWorkspace == true while showOnAllWorkspace is enabled
    // ensures revoking temporary showOnAllWorkspace immediately re-hides the
    // surface on an inactive workspace.
    SurfaceVisibilityInputs vis;
    vis.renderingEnabled = true;
    vis.mapped = true;
    vis.hiddenByWorkspace = computeHiddenByWorkspace(in);
    vis.showOnAllWorkspace = true;
    QVERIFY(computeSurfaceVisible(vis));
    vis.showOnAllWorkspace = false;
    QVERIFY(!computeSurfaceVisible(vis));

    in.workspaceId = -1;
    QVERIFY(!computeHiddenByWorkspace(in));

    // No previewing input here on purpose: computeSurfaceVisible() bypasses the
    // workspace term itself, so this predicate must stay independent of it and
    // SurfaceWrapper::m_previewing remains the single source of truth.
    in.hasWorkspaceModel = false;
    QVERIFY(!computeHiddenByWorkspace(in));
}

void TestSurfacePolicy::lockScreenPolicyChannels()
{
    // Normal surface: pure flag follows lockScreenActive.
    LockScreenPolicyInputs normal;
    normal.lockScreenActive = false;
    auto decision = computeLockScreenPolicy(normal);
    QCOMPARE(decision.channel, LockScreenHideChannel::PureFlag);
    QVERIFY(!decision.hide);

    normal.lockScreenActive = true;
    decision = computeLockScreenPolicy(normal);
    QCOMPARE(decision.channel, LockScreenHideChannel::PureFlag);
    QVERIFY(decision.hide);

    // Layer surface: routed through setHideByLockScreen() mapped channel.
    LockScreenPolicyInputs layer;
    layer.isLayerSurface = true;
    layer.lockScreenActive = true;
    decision = computeLockScreenPolicy(layer);
    QCOMPARE(decision.channel, LockScreenHideChannel::LayerMappedChannel);
    QVERIFY(decision.hide);

    layer.lockScreenActive = false;
    decision = computeLockScreenPolicy(layer);
    QCOMPARE(decision.channel, LockScreenHideChannel::LayerMappedChannel);
    QVERIFY(!decision.hide);

    // LockScreen surface: follows lockScreenUiVisible.
    LockScreenPolicyInputs lockSurface;
    lockSurface.isLockScreenSurface = true;
    lockSurface.lockScreenActive = true;
    lockSurface.lockScreenUiVisible = true;
    decision = computeLockScreenPolicy(lockSurface);
    QCOMPARE(decision.channel, LockScreenHideChannel::PureFlag);
    QVERIFY(!decision.hide);

    lockSurface.lockScreenUiVisible = false;
    decision = computeLockScreenPolicy(lockSurface);
    QCOMPARE(decision.channel, LockScreenHideChannel::PureFlag);
    QVERIFY(decision.hide);

    // Privileged overlay: always exempt from lock-screen pure flag hiding.
    LockScreenPolicyInputs overlay;
    overlay.isPrivilegedOverlay = true;
    overlay.lockScreenActive = true;
    decision = computeLockScreenPolicy(overlay);
    QCOMPARE(decision.channel, LockScreenHideChannel::PureFlag);
    QVERIFY(!decision.hide);

    // Consistency between isLockScreenPureFlagExempt() and
    // computeLockScreenPolicy() over every combination reachable in production.
    // A lock surface never carries the PrivilegedOverlay role: that role is only
    // applied through WXdgToplevelSurface::tag(), while lock surfaces are
    // WSessionLockSurface, so those combinations are asserted separately below.
    for (int mask = 0; mask < 32; ++mask) {
        LockScreenPolicyInputs in;
        in.lockScreenActive = mask & 1;
        in.lockScreenUiVisible = mask & 2;
        in.isLayerSurface = mask & 4;
        in.isLockScreenSurface = mask & 8;
        in.isPrivilegedOverlay = mask & 16;

        const bool exempt = isLockScreenPureFlagExempt(in.isLayerSurface, in.isPrivilegedOverlay);
        const auto res = computeLockScreenPolicy(in);
        if (in.isLayerSurface) {
            QVERIFY(exempt);
            QCOMPARE(res.channel, LockScreenHideChannel::LayerMappedChannel);
        } else if (in.isPrivilegedOverlay && !in.isLockScreenSurface) {
            QVERIFY(exempt);
            QCOMPARE(res.channel, LockScreenHideChannel::PureFlag);
            QVERIFY(!res.hide);
        } else if (!in.isLockScreenSurface) {
            QVERIFY(!exempt);
            QCOMPARE(res.channel, LockScreenHideChannel::PureFlag);
            QCOMPARE(res.hide, in.lockScreenActive);
        } else {
            // Unreachable: a lock surface with the privileged-overlay role. The
            // two predicates deliberately disagree here -- computeLockScreenPolicy()
            // checks isLockScreenSurface before isPrivilegedOverlay, so it hides
            // the surface when the lock UI is hidden while isLockScreenPureFlagExempt()
            // still reports exempt. Pinned so the divergence stays visible if the
            // role ever becomes reachable for lock surfaces.
            QCOMPARE(res.channel, LockScreenHideChannel::PureFlag);
            QCOMPARE(res.hide, !in.lockScreenUiVisible);
            QCOMPARE(exempt, in.isPrivilegedOverlay);
        }
    }
}

void TestSurfacePolicy::inputAndActivationPolicyMatrix()
{
    SurfaceInputPolicyInputs normal;
    normal.renderingEnabled = true;
    QVERIFY(computeSurfaceModeInputAllowed(normal));
    QVERIFY(computeSurfaceInputAllowed(normal));
    QVERIFY(computeSurfaceActivationAllowed(normal));

    // Mode gate stays orthogonal to renderingEnabled so switching sessions
    // never leaves a stale m_inputAllowed == false.
    normal.renderingEnabled = false;
    QVERIFY(computeSurfaceModeInputAllowed(normal));
    QVERIFY(!computeSurfaceInputAllowed(normal));
    QVERIFY(!computeSurfaceActivationAllowed(normal));

    // Lock screen blocks normal and layer surfaces.
    normal.renderingEnabled = true;
    normal.lockScreenActive = true;
    QVERIFY(!computeSurfaceModeInputAllowed(normal));
    QVERIFY(!computeSurfaceInputAllowed(normal));
    QVERIFY(!computeSurfaceActivationAllowed(normal));

    SurfaceInputPolicyInputs layer = normal;
    QVERIFY(!computeSurfaceModeInputAllowed(layer));
    QVERIFY(!computeSurfaceActivationAllowed(layer));

    // LockScreen surface follows lockScreenUiVisible.
    SurfaceInputPolicyInputs lockSurface;
    lockSurface.renderingEnabled = true;
    lockSurface.lockScreenActive = true;
    lockSurface.isLockScreenSurface = true;
    lockSurface.lockScreenUiVisible = true;
    QVERIFY(computeSurfaceModeInputAllowed(lockSurface));
    QVERIFY(computeSurfaceActivationAllowed(lockSurface));
    lockSurface.lockScreenUiVisible = false;
    QVERIFY(!computeSurfaceModeInputAllowed(lockSurface));
    QVERIFY(!computeSurfaceActivationAllowed(lockSurface));

    // Privileged overlay bypasses lock screen.
    SurfaceInputPolicyInputs overlay;
    overlay.renderingEnabled = true;
    overlay.lockScreenActive = true;
    overlay.isPrivilegedOverlay = true;
    QVERIFY(computeSurfaceModeInputAllowed(overlay));
    QVERIFY(computeSurfaceActivationAllowed(overlay));

    // IMCandidatePanel allows pointer input when unlocked, never activates.
    SurfaceInputPolicyInputs imPanel;
    imPanel.renderingEnabled = true;
    imPanel.isIMCandidatePanel = true;
    QVERIFY(computeSurfaceModeInputAllowed(imPanel));
    QVERIFY(computeSurfaceInputAllowed(imPanel));
    QVERIFY(!computeSurfaceActivationAllowed(imPanel));

    imPanel.lockScreenActive = true;
    QVERIFY(!computeSurfaceModeInputAllowed(imPanel));
    QVERIFY(!computeSurfaceActivationAllowed(imPanel));

    // Removing surface is always disallowed.
    SurfaceInputPolicyInputs removing;
    removing.renderingEnabled = true;
    removing.isPrivilegedOverlay = true;
    removing.aboutToRemove = true;
    QVERIFY(!computeSurfaceModeInputAllowed(removing));
    QVERIFY(!computeSurfaceInputAllowed(removing));
    QVERIFY(!computeSurfaceActivationAllowed(removing));
}

void TestSurfacePolicy::effectiveEnabledCombinesRenderingAndInput()
{
    // Inactive session (renderingEnabled == false) must stay disabled even when
    // inputAllowed == true.
    QVERIFY(!computeSurfaceEffectiveEnabled(false, true));
    // Locked (inputAllowed == false) must stay disabled even when rendering.
    QVERIFY(!computeSurfaceEffectiveEnabled(true, false));
    QVERIFY(!computeSurfaceEffectiveEnabled(false, false));
    QVERIFY(computeSurfaceEffectiveEnabled(true, true));
}

void TestSurfacePolicy::queueNestingAndReentrancy()
{
    SurfaceRefreshQueue q;
    QVERIFY(!q.isBlocked());
    QVERIFY(!q.isReentrant());

    // Only the outermost endBlock() reports true, so nested RefreshBlockers
    // drain once.
    q.beginBlock();
    QVERIFY(q.isBlocked());
    q.beginBlock();
    QVERIFY(!q.endBlock());
    QVERIFY(q.isBlocked());
    QVERIFY(q.endBlock());
    QVERIFY(!q.isBlocked());

    // An unbalanced end must not claim the outermost block closed.
    QVERIFY(!q.endBlock());

    // Either scoped marker makes a new request queue instead of recursing.
    q.setInApply(true);
    QVERIFY(q.isReentrant());
    q.setInApply(false);
    q.setInRefreshAll(true);
    QVERIFY(q.isReentrant());
    q.setInRefreshAll(false);
    QVERIFY(!q.isReentrant());
}

void TestSurfacePolicy::queuePendingSupersedeAndDedup()
{
    SurfaceRefreshQueue q;
    QObject a;
    QObject b;

    QVERIFY(q.queueSurface(&a));
    QVERIFY(q.hasPendingSurfaces());
    // Queuing the same surface twice must not duplicate it.
    QVERIFY(!q.queueSurface(&a));
    QVERIFY(q.queueSurface(&b));
    QCOMPARE(q.takePendingSurfaces().size(), 2);
    QVERIFY(!q.hasPendingSurfaces());

    // A full refresh supersedes the individually queued surfaces: refreshAll()
    // walks every surface itself, so keeping them would apply them twice.
    QVERIFY(q.queueSurface(&a));
    q.requestRefreshAll();
    QVERIFY(q.hasPendingRefreshAll());
    QVERIFY(!q.hasPendingSurfaces());
    // And while it is pending, queueing a surface is refused for the same reason.
    QVERIFY(!q.queueSurface(&b));

    q.clearPendingRefreshAll();
    QVERIFY(!q.hasPendingWork());
    // Null is never queued.
    QVERIFY(!q.queueSurface(nullptr));
}

void TestSurfacePolicy::queuePassBudgetOverflowsAndKeepsPending()
{
    SurfaceRefreshQueue q;
    QObject surface;
    QVERIFY(q.queueSurface(&surface));

    q.resetPasses();
    for (int i = 0; i < SurfaceRefreshQueue::kMaxPasses; ++i)
        QVERIFY(q.nextPass());
    // The budget is exhausted: the caller must stop and treat this as overflow.
    QVERIFY(!q.nextPass());

    // Overflow keeps the pending work. Dropping it is what left
    // hiddenByWorkspace / hiddenByLockScreen / inputAllowed permanently stale.
    QVERIFY(q.hasPendingSurfaces());
    QVERIFY(q.hasPendingWork());

    q.noteOverflow();
    QCOMPARE(q.consecutiveOverflows(), 1);
    QVERIFY(!q.retryBudgetExhausted());
}

void TestSurfacePolicy::queueOverflowRetryCoalescesAndIsCapped()
{
    SurfaceRefreshQueue q;

    // One queued retry is enough; a second overflow must not queue another.
    QVERIFY(q.canQueueOverflowRetry());
    q.markOverflowRetryQueued();
    QVERIFY(q.isOverflowRetryQueued());
    QVERIFY(!q.canQueueOverflowRetry());
    // The queued slot is released when the retry runs.
    q.clearOverflowRetryQueued();
    QVERIFY(q.canQueueOverflowRetry());

    // A run that finishes within budget resets the retry budget.
    q.noteOverflow();
    q.noteOverflow();
    QCOMPARE(q.consecutiveOverflows(), 2);
    q.noteConverged();
    QCOMPARE(q.consecutiveOverflows(), 0);

    // A policy write that unconditionally re-dirties the queue must not spin
    // forever: past the cap no further retry is queued.
    for (int i = 0; i < SurfaceRefreshQueue::kMaxConsecutiveOverflows; ++i)
        q.noteOverflow();
    QCOMPARE(q.consecutiveOverflows(), SurfaceRefreshQueue::kMaxConsecutiveOverflows);
    QVERIFY(q.retryBudgetExhausted());
    QVERIFY(!q.canQueueOverflowRetry());

    // Pending work is still retained for the next real trigger.
    QObject surface;
    QVERIFY(q.queueSurface(&surface));
    QVERIFY(q.hasPendingWork());
}

void TestSurfacePolicy::queueShutdownRefusesEverything()
{
    SurfaceRefreshQueue q;
    QObject surface;
    QVERIFY(q.queueSurface(&surface));
    q.markOverflowRetryQueued();

    q.shutdown();
    QVERIFY(q.isShuttingDown());
    // Shutdown drops pending work and refuses everything new: teardown destroys
    // the surfaces and the root container, so a late refresh would touch dead
    // state.
    QVERIFY(!q.hasPendingSurfaces());
    QVERIFY(!q.hasPendingRefreshAll());
    QVERIFY(!q.isOverflowRetryQueued());
    QVERIFY(!q.canQueueOverflowRetry());
    QVERIFY(!q.queueSurface(&surface));
    q.requestRefreshAll();
    QVERIFY(!q.hasPendingRefreshAll());
}

void TestSurfacePolicy::activationRefusalMatchesPredicate()
{
    // computeActivationRefusal() is the single source of truth; the boolean
    // predicate must be its projection for every input combination.
    for (int mask = 0; mask < 128; ++mask) {
        SurfaceInputPolicyInputs in;
        in.aboutToRemove = mask & 1;
        in.renderingEnabled = mask & 2;
        in.lockScreenActive = mask & 4;
        in.lockScreenUiVisible = mask & 8;
        in.isLockScreenSurface = mask & 16;
        in.isPrivilegedOverlay = mask & 32;
        in.isIMCandidatePanel = mask & 64;

        const ActivationRefusal refusal = computeActivationRefusal(in);
        const bool allowed = computeSurfaceActivationAllowed(in);
        QVERIFY2(allowed == (refusal == ActivationRefusal::None),
                 qPrintable(QStringLiteral("mask %1: allowed=%2 refusal=%3")
                                .arg(mask)
                                .arg(allowed)
                                .arg(static_cast<int>(refusal))));

        // Every refusal must render to a non-empty string, and None to null.
        const char *text = activationRefusalText(refusal);
        if (refusal == ActivationRefusal::None) {
            QVERIFY(!text);
        } else {
            QVERIFY2(text && text[0] != '\0',
                     qPrintable(QStringLiteral("mask %1: empty text").arg(mask)));
        }
    }

    // Coordinator-level refusals (never produced by computeActivationRefusal())
    // must also render.
    for (ActivationRefusal r :
         { ActivationRefusal::ShuttingDown, ActivationRefusal::NoServer }) {
        const char *text = activationRefusalText(r);
        QVERIFY(text && text[0] != '\0');
    }
}

void TestSurfacePolicy::previewingBypassesOnlyTheThreeHidingTerms()
{
    SurfaceVisibilityInputs base;
    base.renderingEnabled = true;
    base.mapped = true;
    QVERIFY(computeSurfaceVisible(base));

    // A previewed surface must show through the three hiding terms a taskbar
    // hover is meant to peek past: minimized, show-desktop and workspace.
    auto in = base;
    in.previewing = true;
    in.minimized = true;
    QVERIFY(computeSurfaceVisible(in));

    in = base;
    in.previewing = true;
    in.hiddenByShowDesk = true;
    QVERIFY(computeSurfaceVisible(in));

    in = base;
    in.previewing = true;
    in.minimized = true;
    in.hiddenByShowDesk = true;
    QVERIFY(computeSurfaceVisible(in));

    // ...but nothing else. Each of these must still win over the preview,
    // otherwise a locked screen, an inactive session or a disabled socket would
    // leak a window through it.
    in = base;
    in.previewing = true;
    in.aboutToRemove = true;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.previewing = true;
    in.renderingEnabled = false;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.previewing = true;
    in.mapped = false;
    in.splashVisible = false;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.previewing = true;
    in.socketEnabled = false;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.previewing = true;
    in.confirmHideByLockScreen = true;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.previewing = true;
    in.hiddenByLockScreen = true;
    QVERIFY(!computeSurfaceVisible(in));

    in = base;
    in.previewing = true;
    in.hasInputPopupParent = false;
    QVERIFY(!computeSurfaceVisible(in));

    // Workspace hiding is bypassed too, so the preview flag is the single source
    // of truth: expectedVisible() reads m_previewing and does not depend on
    // computeHiddenByWorkspace() having cleared the workspace term first.
    in = base;
    in.previewing = true;
    in.hiddenByWorkspace = true;
    QVERIFY(computeSurfaceVisible(in));
    in.showOnAllWorkspace = false;
    QVERIFY(computeSurfaceVisible(in));
    in.previewing = false;
    QVERIFY(!computeSurfaceVisible(in));

    // Leaving the preview must restore the original verdict.
    in = base;
    in.minimized = true;
    QVERIFY(!computeSurfaceVisible(in));
    in.previewing = true;
    QVERIFY(computeSurfaceVisible(in));
    in.previewing = false;
    QVERIFY(!computeSurfaceVisible(in));
}

QTEST_MAIN(TestSurfacePolicy)
#include "main.moc"
