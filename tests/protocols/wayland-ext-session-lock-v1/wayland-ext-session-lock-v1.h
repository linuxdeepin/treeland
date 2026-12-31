/*
 * Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
 */
#ifndef WAYLAND_EXT_SESSION_LOCK_TEST_H
#define WAYLAND_EXT_SESSION_LOCK_TEST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Snapshot of the real WSessionLock state, read on the compositor (Qt) thread.
 * Treeland's WaylandServer::onExtSessionLock starts a 300 ms grace timer and then
 * calls WSessionLock::lock(), which sends the `locked` event to the client and
 * flips the production WSessionLock to the Locked state.  An E-level test
 * verifies that WSessionLock::isLocked() returns true after the client receives
 * the `locked` event, proving the lock reached the real compositor session-lock
 * object rather than merely surviving without a protocol error.
 *
 * The output geometry fields make the surface-size expectation explicit: a lock
 * surface must cover the whole output (geometry), not just the work area
 * (validGeometry, i.e. the output with exclusive zones removed).
 */
struct session_lock_server_state {
	int valid; /* a WSessionLock was captured from lockCreated */
	int locked; /* WSessionLock::isLocked() */
	int output_width; /* Output::geometry() */
	int output_height;
	int output_x; /* Output::geometry() top-left */
	int output_y;
	int valid_area_height; /* Output::validGeometry() height */
	int wrapper_valid; /* a Type::LockScreen SurfaceWrapper was captured */
	int wrapper_x; /* geometry of that wrapper */
	int wrapper_y;
	int wrapper_width;
	int wrapper_height;
	int wrapper_visible; /* wrapper is currently visible (not hidden by lock screen) */
	int wrapper_z; /* wrapper root z */
	int lock_ui_top_z; /* highest LockScreen-band non-wrapper UI z */
	int lock_ui_login_z; /* LoginView host z, 0 when absent */
	int window_valid;    /* a mapped ordinary window wrapper was seen */
	int window_hidden;   /* that window is hidden while the lock screen is up */
	int window_aux_items; /* auxiliary items left on that window while locked */
	int lock_surface_count; /* number of Type::LockScreen wrappers */
	int lock_screen_ui_visible; /* LockScreen UI layer currently visible */
};

struct session_lock_policy_check {
	int atomic_mode_invariant_ok; /* LockScreen=>!wsVisible, Normal=>wsVisible */
	int lock_refresh_delta; /* refreshAll() calls between stage 3 snapshot and stage 6 */
	int lock_surface_enabled_ok; /* lockWrapper->isEnabled() */
	int panel_disabled_before_refresh; /* !panel.isEnabled() */
	int panel_disabled_after_scene_refresh; /* stays !isEnabled() after SessionScene::refresh */
	int opaque_false_add_refreshes_policy; /* !m_opaque addSurface applies opacity+lock+input */
	int can_activate_lock_ok; /* canActivateSurface(lockWrapper) == true */
	int can_activate_panel_blocked; /* canActivateSurface(panel) == false */
	int request_focus_panel_blocked; /* requestKeyboardFocus(panel) does not steal focus */
};

struct session_lock_unlock_policy_check {
	int atomic_mode_invariant_ok; /* LockScreen=>!wsVisible, Normal=>wsVisible */
	int unlock_refresh_delta; /* refreshAll() calls across unlock, expected == 1 */
	int window_visible_after_unlock; /* real mapped XdgToplevel visible && enabled */
	int hidden_ws_show_on_all_restored; /* revoking showOnAll re-hides on hidden workspace */
};

/* Auxiliary items (window/geometry/minimize/show-desktop animation, launchpad
 * cover) are direct children of root, not of the wrapper, so the pure
 * lock-screen flag hiding the wrapper does not hide them. */
struct session_lock_aux_check {
	int scanned;        /* the root registry was reachable */
	int toplevels;      /* XdgToplevel wrappers seen */
	int live_aux_items; /* of those, how many still own an auxiliary item */
	int hidden_windows; /* of those, how many are hidden by the pure flag */
	int no_animation;   /* noAnimation() during the lock, for diagnostics */
};

/* Defined in setup.cpp; runs on the compositor thread via
 * invoke_on_server_thread() and fills *data with the lock state. */
void session_lock_read_server_state(void *data);
void session_lock_read_window_state(void *data);
void session_lock_begin_policy_snapshot(void *data);
void session_lock_verify_policy_runtime(void *data);
void session_lock_verify_unlock_policy(void *data);
void session_lock_verify_aux_retired(void *data);

#ifdef __cplusplus
}
#endif

#endif /* WAYLAND_EXT_SESSION_LOCK_TEST_H */
