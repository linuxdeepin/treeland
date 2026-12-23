// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "core/surfacepolicy.h"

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
    in.hideByShowDesk = false;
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

    in.workspaceId = 1;
    in.previewing = true;
    QVERIFY(!computeHiddenByWorkspace(in));

    in.previewing = false;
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

QTEST_MAIN(TestSurfacePolicy)
#include "main.moc"
