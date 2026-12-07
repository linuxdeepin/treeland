/*
 * Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
 *
 * Injected cursor motion must behave like real pointer motion.
 *
 * Coverage level E (end-to-end): the client maps a real xdg_toplevel and asks
 * the compositor to warp the cursor into the middle of its surface through the
 * production path used by treeland-debug's move-cursor / event motion commands
 * (WaylandServer::setCursorPosition -> WSeat::setCursorPosition).  A cursor warp
 * only changes wlr_cursor's position, so the compositor has to synthesize the
 * pointer focus itself; the client must still receive wl_pointer.enter, then
 * motion, then frame, and wl_pointer.leave once the cursor leaves the surface
 * again.  Before the fix the warp moved the cursor without ever notifying the
 * focused client.
 */

#include "pointer-injected-motion.h"
#include "client-connection.h"
#include "server-bridge-api.h"
#include "xdg-toplevel-client.h"

#include <errno.h>
#include <string.h>

#define POINTER_INJECTED_MOTION_PUMP_ROUNDTRIPS 20
#define POINTER_INJECTED_MOTION_SURFACE_SIZE 200

struct pointer_probe {
	struct wl_surface *enter_surface;
	struct wl_surface *leave_surface;
	int enter_count;
	int leave_count;
	int motion_count;
	int frame_count;
	int motion_x;
	int motion_y;
};

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
			  struct wl_surface *surface, wl_fixed_t surface_x, wl_fixed_t surface_y)
{
	(void)pointer;
	(void)serial;
	(void)surface_x;
	(void)surface_y;
	struct pointer_probe *probe = data;
	probe->enter_count++;
	probe->enter_surface = surface;
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
			  struct wl_surface *surface)
{
	(void)pointer;
	(void)serial;
	struct pointer_probe *probe = data;
	probe->leave_count++;
	probe->leave_surface = surface;
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
			   wl_fixed_t surface_x, wl_fixed_t surface_y)
{
	(void)pointer;
	(void)time;
	struct pointer_probe *probe = data;
	probe->motion_count++;
	probe->motion_x = wl_fixed_to_int(surface_x);
	probe->motion_y = wl_fixed_to_int(surface_y);
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
			   uint32_t time, uint32_t button, uint32_t state)
{
	(void)data;
	(void)pointer;
	(void)serial;
	(void)time;
	(void)button;
	(void)state;
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
			 uint32_t axis, wl_fixed_t value)
{
	(void)data;
	(void)pointer;
	(void)time;
	(void)axis;
	(void)value;
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
	(void)pointer;
	struct pointer_probe *probe = data;
	probe->frame_count++;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t axis_source)
{
	(void)data;
	(void)pointer;
	(void)axis_source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis)
{
	(void)data;
	(void)pointer;
	(void)time;
	(void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis,
				  int32_t discrete)
{
	(void)data;
	(void)pointer;
	(void)axis;
	(void)discrete;
}

static void pointer_axis_value120(void *data, struct wl_pointer *pointer, uint32_t axis,
				  int32_t value120)
{
	(void)data;
	(void)pointer;
	(void)axis;
	(void)value120;
}

static void pointer_axis_relative_direction(void *data, struct wl_pointer *pointer,
					    uint32_t axis, uint32_t direction)
{
	(void)data;
	(void)pointer;
	(void)axis;
	(void)direction;
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
	.frame = pointer_frame,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_discrete = pointer_axis_discrete,
	.axis_value120 = pointer_axis_value120,
	.axis_relative_direction = pointer_axis_relative_direction,
};

static int read_geometry(struct pointer_injected_motion_geometry *state)
{
	return TEST_READ_SERVER(pointer_injected_motion_read_geometry, state,
				"pointer-injected-motion: failed to read the mapped toplevel geometry");
}

static int warp_cursor(int x, int y)
{
	struct pointer_injected_motion_warp warp = { .x = x, .y = y };
	if (!invoke_on_server_thread(pointer_injected_motion_warp, &warp)) {
		TEST_ERROR("pointer-injected-motion: failed to inject cursor position\n");
		return 1;
	}
	return 0;
}

/* Round-trip instead of sleeping: it gives the compositor a chance to flush the
 * synthesized pointer events and the client a chance to dispatch them. */
static void pump_until(struct wl_display *display, const int *counter, int target)
{
	for (int i = 0; i < POINTER_INJECTED_MOTION_PUMP_ROUNDTRIPS && *counter < target; ++i) {
		if (wl_display_roundtrip(display) < 0)
			return;
	}
}

int protocol_test_run(const char *socket_name)
{
	struct client_connection conn;
	if (!client_connect(&conn, socket_name)) {
		TEST_ERROR("pointer-injected-motion: connect failed: %s\n", strerror(errno));
		return 1;
	}

	struct client_pointer_seat pointer_seat = { 0 };
	if (!client_bind_pointer_seat(&conn, wl_seat_interface.version, &pointer_seat)) {
		TEST_ERROR("pointer-injected-motion: no pointer-capable wl_seat\n");
		client_disconnect(&conn);
		return 1;
	}

	struct pointer_probe probe = { 0 };
	wl_pointer_add_listener(pointer_seat.pointer, &pointer_listener, &probe);

	struct xdg_toplevel_client tc;
	if (!xdg_toplevel_client_create_with_solid_buffer(&conn, &tc,
							  POINTER_INJECTED_MOTION_SURFACE_SIZE,
							  POINTER_INJECTED_MOTION_SURFACE_SIZE,
							  0xff00ff00u)) {
		TEST_ERROR("pointer-injected-motion: create toplevel failed\n");
		client_pointer_seat_destroy(&pointer_seat);
		client_disconnect(&conn);
		return 1;
	}

	/* The compositor reports the mapped wrapper asynchronously, so keep asking
	 * for its geometry while pumping the connection. */
	struct pointer_injected_motion_geometry geometry;
	int failed = 0;
	int have_geometry = 0;
	for (int i = 0; i < POINTER_INJECTED_MOTION_PUMP_ROUNDTRIPS; ++i) {
		if (read_geometry(&geometry)) {
			failed = 1;
			break;
		}
		if (geometry.valid) {
			have_geometry = 1;
			break;
		}
		if (wl_display_roundtrip(conn.display) < 0) {
			TEST_ERROR("pointer-injected-motion: roundtrip failed: %s\n", strerror(errno));
			failed = 1;
			break;
		}
	}

	if (!failed && !have_geometry) {
		TEST_ERROR("pointer-injected-motion: no mapped XdgToplevel surface\n");
		failed = 1;
	}

	if (!failed && warp_cursor(geometry.x, geometry.y)) {
		failed = 1;
	}

	/* The warp into the surface must focus it: the client gets the enter and the
	 * frame that lets it apply the enter. */
	if (!failed) {
		pump_until(conn.display, &probe.enter_count, 1);

		if (probe.enter_count < 1) {
			TEST_ERROR("pointer-injected-motion: injected motion produced no wl_pointer.enter (frame=%d)\n",
				   probe.frame_count);
			failed = 1;
		} else if (probe.enter_surface != tc.surface) {
			TEST_ERROR("pointer-injected-motion: pointer entered an unexpected surface\n");
			failed = 1;
		} else if (probe.frame_count < 1) {
			TEST_ERROR("pointer-injected-motion: injected motion produced no wl_pointer.frame\n");
			failed = 1;
		}
	}

	/* A second warp inside the same surface has to reach the client as motion:
	 * that is what drives hover and cursor shape on the client side. */
	if (!failed) {
		const int frames_before = probe.frame_count;
		if (warp_cursor(geometry.x2, geometry.y2)) {
			failed = 1;
		} else {
			pump_until(conn.display, &probe.motion_count, 1);
			pump_until(conn.display, &probe.frame_count, frames_before + 1);

			if (probe.motion_count < 1) {
				TEST_ERROR("pointer-injected-motion: injected motion produced no wl_pointer.motion\n");
				failed = 1;
			} else if (probe.motion_x < 0 || probe.motion_x >= geometry.width
				   || probe.motion_y < 0 || probe.motion_y >= geometry.height) {
				TEST_ERROR("pointer-injected-motion: motion at %d,%d is outside the %dx%d surface\n",
					   probe.motion_x, probe.motion_y, geometry.width, geometry.height);
				failed = 1;
			} else if (probe.frame_count <= frames_before) {
				TEST_ERROR("pointer-injected-motion: injected motion produced no wl_pointer.frame\n");
				failed = 1;
			}
		}
	}

	/* Moving inside one surface must not restart the pointer focus. */
	if (!failed && probe.enter_count != 1) {
		TEST_ERROR("pointer-injected-motion: injected motion entered %d times in one surface\n",
			   probe.enter_count);
		failed = 1;
	}

	/* Compositor QML hover: the same injected motion has to reach the scene, not
	 * only the clients -- the lockscreen text field is compositor QML. */
	if (!failed) {
		struct pointer_injected_motion_hover hover = { 0 };
		if (warp_cursor(geometry.probe_x, geometry.probe_y)) {
			failed = 1;
		} else if (!invoke_on_server_thread(pointer_injected_motion_read_hover, &hover)) {
			TEST_ERROR("pointer-injected-motion: failed to read the QML hover probe\n");
			failed = 1;
		} else if (hover.enter < 1) {
			TEST_ERROR("pointer-injected-motion: injected motion never hovered compositor QML (enter=%d move=%d)\n",
				   hover.enter, hover.move);
			failed = 1;
		}
	}

	/* Moving the cursor off the surface must give the client its leave. */
	if (!failed) {
		if (warp_cursor(geometry.outside_x, geometry.outside_y)) {
			failed = 1;
		} else {
			pump_until(conn.display, &probe.leave_count, 1);
			if (probe.leave_count < 1) {
				TEST_ERROR("pointer-injected-motion: injected motion produced no wl_pointer.leave\n");
				failed = 1;
			} else if (probe.leave_surface != tc.surface) {
				TEST_ERROR("pointer-injected-motion: pointer left an unexpected surface\n");
				failed = 1;
			}
		}
	}

	/* High frequency injection must not corrupt the pointer focus: 400 warps in
	 * and out of the surface, then a final warp out of it, still have to give the
	 * client its normal enter/leave sequence. */
	if (!failed) {
		const int enters_before = probe.enter_count;
		const int leaves_before = probe.leave_count;

		if (!invoke_on_server_thread(pointer_injected_motion_burst, &geometry)) {
			TEST_ERROR("pointer-injected-motion: burst injection failed\n");
			failed = 1;
		} else if (warp_cursor(geometry.outside_x, geometry.outside_y)) {
			failed = 1;
		} else {
			pump_until(conn.display, &probe.leave_count, leaves_before + 1);

			if (probe.enter_count <= enters_before) {
				TEST_ERROR("pointer-injected-motion: burst injection produced no wl_pointer.enter\n");
				failed = 1;
			} else if (probe.leave_count <= leaves_before) {
				TEST_ERROR("pointer-injected-motion: burst injection left the pointer focus stuck\n");
				failed = 1;
			}
		}
	}

	/* The QML item under the cursor must also see the pointer leave again. */
	if (!failed) {
		struct pointer_injected_motion_hover hover = { 0 };
		if (!invoke_on_server_thread(pointer_injected_motion_read_hover, &hover)) {
			TEST_ERROR("pointer-injected-motion: failed to read the QML hover probe\n");
			failed = 1;
		} else if (hover.leave < 1) {
			TEST_ERROR("pointer-injected-motion: compositor QML item never got a hover leave\n");
			failed = 1;
		}
	}

	xdg_toplevel_client_destroy(&tc);
	client_pointer_seat_destroy(&pointer_seat);
	client_disconnect(&conn);
	return failed;
}
