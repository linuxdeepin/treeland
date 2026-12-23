// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

// Pure policy functions for surface visibility, workspace hiding, lock-screen
// routing, input enablement, and activation admission. Kept header-only with
// zero QtQuick/Wayland dependencies so every branch can be unit tested.

struct SurfaceVisibilityInputs
{
    bool aboutToRemove = false;
    bool renderingEnabled = false;
    bool mapped = false;
    bool splashVisible = false;
    bool minimized = false;
    bool hiddenByWorkspace = false;
    bool showOnAllWorkspace = false;
    bool hideByShowDesk = true;
    bool socketEnabled = true;
    bool confirmHideByLockScreen = false;
    bool hiddenByLockScreen = false;
    bool hasInputPopupParent = true;
};

inline constexpr bool computeSurfaceVisible(const SurfaceVisibilityInputs &in)
{
    if (in.aboutToRemove)
        return false;
    return in.renderingEnabled && !(in.hiddenByWorkspace && !in.showOnAllWorkspace)
        && !in.minimized && (in.mapped || in.splashVisible)
        && in.socketEnabled && in.hideByShowDesk && !in.confirmHideByLockScreen
        && !in.hiddenByLockScreen && in.hasInputPopupParent;
}

struct WorkspaceVisibilityInputs
{
    int workspaceId = -1;
    bool previewing = false;
    bool hasWorkspaceModel = false;
    bool workspaceModelVisible = true;
};

inline constexpr bool computeHiddenByWorkspace(const WorkspaceVisibilityInputs &in)
{
    if (in.workspaceId == -1 || in.previewing || !in.hasWorkspaceModel)
        return false;
    return !in.workspaceModelVisible;
}

enum class LockScreenHideChannel
{
    None,
    PureFlag,
    LayerMappedChannel,
};

struct LockScreenPolicyDecision
{
    LockScreenHideChannel channel = LockScreenHideChannel::None;
    bool hide = false;
};

struct LockScreenPolicyInputs
{
    bool lockScreenActive = false;
    bool lockScreenUiVisible = false;
    bool isLayerSurface = false;
    bool isLockScreenSurface = false;
    bool isPrivilegedOverlay = false;
};

inline constexpr LockScreenPolicyDecision computeLockScreenPolicy(const LockScreenPolicyInputs &in)
{
    if (in.isLayerSurface)
        return LockScreenPolicyDecision{ LockScreenHideChannel::LayerMappedChannel, in.lockScreenActive };
    if (in.isLockScreenSurface)
        return LockScreenPolicyDecision{ LockScreenHideChannel::PureFlag, !in.lockScreenUiVisible };
    if (in.isPrivilegedOverlay)
        return LockScreenPolicyDecision{ LockScreenHideChannel::PureFlag, false };
    return LockScreenPolicyDecision{ LockScreenHideChannel::PureFlag, in.lockScreenActive };
}

struct SurfaceInputPolicyInputs
{
    bool aboutToRemove = false;
    bool renderingEnabled = false;
    bool lockScreenActive = false;
    bool lockScreenUiVisible = false;
    bool isLockScreenSurface = false;
    bool isPrivilegedOverlay = false;
    bool isIMCandidatePanel = false;
};

// Mode-driven input gate stored in SurfaceWrapper::m_inputAllowed. Kept
// orthogonal to renderingEnabled so switching sessions never leaves a stale
// inputAllowed == false on an otherwise usable surface.
inline constexpr bool computeSurfaceModeInputAllowed(const SurfaceInputPolicyInputs &in)
{
    if (in.aboutToRemove)
        return false;
    if (in.isLockScreenSurface)
        return in.lockScreenUiVisible;
    if (in.isPrivilegedOverlay)
        return true;
    if (in.lockScreenActive)
        return false;
    return true;
}

inline constexpr bool computeSurfaceInputAllowed(const SurfaceInputPolicyInputs &in)
{
    return in.renderingEnabled && computeSurfaceModeInputAllowed(in);
}

inline constexpr bool computeSurfaceActivationAllowed(const SurfaceInputPolicyInputs &in)
{
    return !in.isIMCandidatePanel && computeSurfaceInputAllowed(in);
}

inline constexpr bool computeSurfaceEffectiveEnabled(bool renderingEnabled, bool inputAllowed)
{
    return renderingEnabled && inputAllowed;
}
