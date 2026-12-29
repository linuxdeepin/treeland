/*
 * Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
 *
 * A client may commit its cursor surface right after the compositor stopped
 * showing it.
 *
 * Coverage level E (end-to-end): a mapped toplevel sets a cursor surface with
 * the serial of a real wl_pointer.enter. The pointer then leaves the toplevel,
 * so the compositor shows its own cursor, and a commit that moves the buffer of
 * the cursor surface is handled before the event loop deletes the item that
 * displayed it. The compositor used to dereference a null pointer there.
 */

#include "pointer-cursor-surface-commit.h"
#include "client-connection.h"
#include "server-bridge-api.h"
#include "xdg-toplevel-client.h"

#define PUMP_ROUNDTRIPS 20
#define SURFACE_SIZE 200
#define RACES 3

struct pointer_probe {
	unsigned enter_count;
	uint32_t enter_serial;
};

struct cursor_client {
	struct wl_display *display;
	struct wl_surface *surface;
	struct wl_buffer *buffer;
};

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
			  struct wl_surface *surface, wl_fixed_t surface_x, wl_fixed_t surface_y)
{
	(void)pointer;
	(void)surface;
	(void)surface_x;
	(void)surface_y;
	struct pointer_probe *probe = data;
	probe->enter_count++;
	probe->enter_serial = serial;
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
			  struct wl_surface *surface)
{
	(void)data;
	(void)pointer;
	(void)serial;
	(void)surface;
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
			   wl_fixed_t surface_x, wl_fixed_t surface_y)
{
	(void)data;
	(void)pointer;
	(void)time;
	(void)surface_x;
	(void)surface_y;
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
	(void)data;
	(void)pointer;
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

static int read_state(struct cursor_commit_state *state)
{
	return TEST_READ_SERVER(cursor_commit_read_state, state,
				"cursor-surface-commit: failed to read the compositor state");
}

/* Called on the compositor thread while this thread waits for it. */
static void send_commit(void *data)
{
	struct cursor_client *client = data;
	/* The surface has version 1, where attach carries the buffer offset. */
	wl_surface_attach(client->surface, client->buffer, 3, 5);
	wl_surface_damage(client->surface, 0, 0, SURFACE_SIZE, SURFACE_SIZE);
	wl_surface_commit(client->surface);
	wl_display_flush(client->display);
}

static int run_race(struct wl_pointer *pointer, struct pointer_probe *probe,
		    struct cursor_client *client, struct cursor_commit_state *state)
{
	/* The cursor may already be over the toplevel: both are centered on the
	 * primary output, for example. Move it off first so that the warp back
	 * in produces a fresh wl_pointer.enter. */
	if (!invoke_on_server_thread(cursor_commit_warp_outside, state)) {
		TEST_ERROR("cursor-surface-commit: failed to move the pointer out\n");
		return 1;
	}
	if (!TEST_CHECK(wl_display_roundtrip(client->display) >= 0))
		return 1;
	const unsigned enters_before = probe->enter_count;
	if (!invoke_on_server_thread(cursor_commit_warp_inside, state)) {
		TEST_ERROR("cursor-surface-commit: failed to move the pointer\n");
		return 1;
	}
	for (int i = 0; i < PUMP_ROUNDTRIPS && probe->enter_count == enters_before; ++i) {
		if (!TEST_CHECK(wl_display_roundtrip(client->display) >= 0))
			return 1;
	}
	if (!TEST_CHECK(probe->enter_count > enters_before))
		return 1;

	wl_surface_attach(client->surface, client->buffer, 0, 0);
	wl_surface_damage(client->surface, 0, 0, SURFACE_SIZE, SURFACE_SIZE);
	wl_surface_commit(client->surface);
	wl_pointer_set_cursor(pointer, probe->enter_serial, client->surface, 1, 1);
	for (int i = 0; i < PUMP_ROUNDTRIPS && !state->shows_client_cursor; ++i) {
		if (!TEST_CHECK(wl_display_roundtrip(client->display) >= 0) || read_state(state))
			return 1;
	}
	if (!TEST_CHECK(state->shows_client_cursor))
		return 1;

	struct cursor_commit_race race = {
		.outside_x = state->outside_x,
		.outside_y = state->outside_y,
		.send_commit = send_commit,
		.data = client,
	};
	if (!invoke_on_server_thread(cursor_commit_run_race, &race)) {
		TEST_ERROR("cursor-surface-commit: failed to run the race\n");
		return 1;
	}
	if (!TEST_CHECK(race.had_client_cursor) || !TEST_CHECK(race.left_client_cursor)
	    || !TEST_CHECK(race.committed))
		return 1;

	/* The compositor is alive and let go of the surface. */
	if (!TEST_CHECK(wl_display_roundtrip(client->display) >= 0) || read_state(state))
		return 1;
	return TEST_CHECK(!state->shows_client_cursor) ? 0 : 1;
}

int protocol_test_run(const char *socket_name)
{
	struct client_connection conn;
	if (!client_connect(&conn, socket_name)) {
		TEST_ERROR("cursor-surface-commit: connect failed\n");
		return 1;
	}

	struct client_pointer_seat pointer_seat = { 0 };
	if (!client_bind_pointer_seat(&conn, wl_seat_interface.version, &pointer_seat)) {
		TEST_ERROR("cursor-surface-commit: no pointer-capable wl_seat\n");
		client_disconnect(&conn);
		return 1;
	}
	struct pointer_probe probe = { 0 };
	wl_pointer_add_listener(pointer_seat.pointer, &pointer_listener, &probe);

	struct xdg_toplevel_client tc;
	if (!xdg_toplevel_client_create_with_solid_buffer(&conn, &tc, SURFACE_SIZE, SURFACE_SIZE,
							  0xff00ff00u)) {
		TEST_ERROR("cursor-surface-commit: failed to map toplevel\n");
		client_pointer_seat_destroy(&pointer_seat);
		client_disconnect(&conn);
		return 1;
	}

	struct cursor_client client = {
		.display = conn.display,
		.surface = wl_compositor_create_surface(tc.compositor),
		.buffer = tc.buffer,
	};
	struct cursor_commit_state state = { 0 };
	int failed = !TEST_CHECK(client.surface != NULL);
	for (int i = 0; !failed && i < PUMP_ROUNDTRIPS && !state.valid; ++i) {
		failed = read_state(&state)
			 || !TEST_CHECK(wl_display_roundtrip(conn.display) >= 0);
	}
	if (!failed)
		failed = !TEST_CHECK(state.valid);

	for (int i = 0; !failed && i < RACES; ++i)
		failed = run_race(pointer_seat.pointer, &probe, &client, &state);

	if (client.surface)
		wl_surface_destroy(client.surface);
	xdg_toplevel_client_destroy(&tc);
	client_pointer_seat_destroy(&pointer_seat);
	client_disconnect(&conn);
	return failed;
}
