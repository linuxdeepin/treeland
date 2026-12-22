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
	int lock_surface_count; /* number of Type::LockScreen wrappers */
	int lock_screen_ui_visible; /* LockScreen UI layer currently visible */
};

/* Defined in setup.cpp; runs on the compositor thread via
 * invoke_on_server_thread() and fills *data with the lock state. */
void session_lock_read_server_state(void *data);
void session_lock_read_window_state(void *data);

#ifdef __cplusplus
}
#endif

#endif /* WAYLAND_EXT_SESSION_LOCK_TEST_H */
