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
    bool hiddenByShowDesk = false;
    bool socketEnabled = true;
    bool confirmHideByLockScreen = false;
    bool hiddenByLockScreen = false;
    bool hasInputPopupParent = true;
    // Taskbar hover preview: show this surface temporarily even while it is
    // minimized, hidden by show-desktop or hidden by workspace. It bypasses
    // exactly those three terms; every other gate below must still hold,
    // otherwise a locked screen, an inactive session or a disabled socket would
    // leak a window through it.
    bool previewing = false;
};

inline constexpr bool computeSurfaceVisible(const SurfaceVisibilityInputs &in)
{
    if (in.aboutToRemove)
        return false;
    return in.renderingEnabled
        && (!in.hiddenByWorkspace || in.showOnAllWorkspace || in.previewing)
        && (!in.minimized || in.previewing)
        && (in.mapped || in.splashVisible)
        && in.socketEnabled && (!in.hiddenByShowDesk || in.previewing)
        && !in.confirmHideByLockScreen && !in.hiddenByLockScreen
        && in.hasInputPopupParent;
}

struct WorkspaceVisibilityInputs
{
    int workspaceId = -1;
    bool hasWorkspaceModel = false;
    bool workspaceModelVisible = true;
};

// Single source of truth for the preview flag is SurfaceWrapper::m_previewing,
// read by expectedVisible(). It deliberately does not take previewing here:
// computeSurfaceVisible() bypasses the workspace term itself, so a previewed
// surface stays visible even when this predicate would hide it.
inline constexpr bool computeHiddenByWorkspace(const WorkspaceVisibilityInputs &in)
{
    if (in.workspaceId == -1 || !in.hasWorkspaceModel)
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

// Whether a surface is exempt from the pure lock-screen flag, independent of the
// current lock state. SurfaceWrapper::isLockScreenExempt() and the channel
// routing in computeLockScreenPolicy() both derive from this, so they cannot
// drift; the lock-state-dependent `hide` value must not be reused for it.
inline constexpr bool isLockScreenPureFlagExempt(bool isLayerSurface, bool isPrivilegedOverlay)
{
    // Layer surfaces are hidden through the mapped channel instead, and a
    // privileged overlay is never hidden by the lock screen.
    return isLayerSurface || isPrivilegedOverlay;
}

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

// Why an activation was refused. Single source of truth: both
// computeSurfaceActivationAllowed() and the coordinator's diagnostics derive
// from computeActivationRefusal(), so the two verdicts cannot drift.
enum class ActivationRefusal
{
    None,
    // Coordinator state, never produced by computeActivationRefusal().
    ShuttingDown,
    NoServer,
    IMCandidatePanel,
    AboutToRemove,
    RenderingDisabled,
    LockScreenUiHidden,
    LockScreenActive,
};

// Reason for refusing activation of a surface described by @p in, or None when
// it may be activated.
inline constexpr ActivationRefusal computeActivationRefusal(const SurfaceInputPolicyInputs &in)
{
    if (in.isIMCandidatePanel)
        return ActivationRefusal::IMCandidatePanel;
    if (in.aboutToRemove)
        return ActivationRefusal::AboutToRemove;
    if (!in.renderingEnabled)
        return ActivationRefusal::RenderingDisabled;
    // A lock surface is allowed exactly when the lock UI is visible, a
    // privileged overlay always, and anything else only while the lock screen
    // is inactive.
    if (in.isLockScreenSurface)
        return in.lockScreenUiVisible ? ActivationRefusal::None
                                      : ActivationRefusal::LockScreenUiHidden;
    if (in.isPrivilegedOverlay)
        return ActivationRefusal::None;
    if (in.lockScreenActive)
        return ActivationRefusal::LockScreenActive;
    return ActivationRefusal::None;
}

inline constexpr bool computeSurfaceActivationAllowed(const SurfaceInputPolicyInputs &in)
{
    return computeActivationRefusal(in) == ActivationRefusal::None;
}

// Human-readable form of @p refusal, for diagnostics. Returns nullptr for
// ActivationRefusal::None so callers can test the return value itself.
inline constexpr const char *activationRefusalText(ActivationRefusal refusal)
{
    switch (refusal) {
    case ActivationRefusal::None:
        return nullptr;
    case ActivationRefusal::ShuttingDown:
        return "policy coordinator shutting down";
    case ActivationRefusal::NoServer:
        return "no server";
    case ActivationRefusal::IMCandidatePanel:
        return "IM candidate panel";
    case ActivationRefusal::AboutToRemove:
        return "surface about to be removed";
    case ActivationRefusal::RenderingDisabled:
        return "rendering disabled (inactive session)";
    case ActivationRefusal::LockScreenUiHidden:
        return "lock surface while lock UI is hidden";
    case ActivationRefusal::LockScreenActive:
        return "lock screen active";
    }
    return "unknown refusal";
}

inline constexpr bool computeSurfaceEffectiveEnabled(bool renderingEnabled, bool inputAllowed)
{
    return renderingEnabled && inputAllowed;
}
