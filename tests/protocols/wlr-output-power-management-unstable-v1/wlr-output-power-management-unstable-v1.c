// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "client-connection.h"
#include "server-bridge-api.h"
#include "wlr-output-power-management-unstable-v1-client-protocol.h"
#include "wlr-output-power-management-unstable-v1.h"
#include "xdg-toplevel-client.h"

#include <errno.h>
#include <string.h>
#include <stdio.h>

#define WAKE_INPUT_SURFACE_SIZE 200
#define WAKE_INPUT_PUMP_ROUNDTRIPS 20
#define WAKE_INPUT_BUTTON_LEFT 0x110u

struct power_events {
    int mode_count;
    int failed_count;
    uint32_t last_mode;
};

static void power_mode(void *data, struct zwlr_output_power_v1 *power, uint32_t mode)
{
    (void)power;
    struct power_events *events = data;
    events->mode_count++;
    events->last_mode = mode;
}

static void power_failed(void *data, struct zwlr_output_power_v1 *power)
{
    (void)power;
    ((struct power_events *)data)->failed_count++;
}

static const struct zwlr_output_power_v1_listener power_listener = {
    .mode = power_mode,
    .failed = power_failed,
};

struct pointer_probe {
    struct wl_surface *enter_surface;
    int enter_count;
    int button_count;
    uint32_t buttons[8];
    uint32_t states[8];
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
    (void)pointer;
    (void)serial;
    (void)time;
    struct pointer_probe *probe = data;
    if (probe->button_count < 8) {
        probe->buttons[probe->button_count] = button;
        probe->states[probe->button_count] = state;
    }
    probe->button_count++;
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

static int read_server_state(struct output_power_server_state *state)
{
    memset(state, 0, sizeof(*state));
    return invoke_on_server_thread(output_power_read_server_state, state);
}

static int wait_lit(struct output_power_server_state *state)
{
    memset(state, 0, sizeof(*state));
    if (!invoke_on_server_thread(output_power_wait_lit, state)) {
        TEST_ERROR("wlr-output-power: failed to wait for a lit output\n");
        return 0;
    }
    return 1;
}

static int read_geometry(struct output_power_geometry *geometry)
{
    memset(geometry, 0, sizeof(*geometry));
    return invoke_on_server_thread(output_power_read_geometry, geometry);
}

static int warp_cursor(int x, int y)
{
    struct output_power_point point = { .x = x, .y = y };
    return invoke_on_server_thread(output_power_warp_cursor, &point);
}

static int inject_click(uint32_t button, int click_count, struct output_power_click *click)
{
    memset(click, 0, sizeof(*click));
    click->button = button;
    click->click_count = click_count;
    return invoke_on_server_thread(output_power_inject_click, click);
}

/* Round-trip instead of sleeping: it gives the compositor a chance to flush
 * events and the client a chance to dispatch them. */
static void pump_until(struct wl_display *display, const int *counter, int target)
{
    for (int i = 0; i < WAKE_INPUT_PUMP_ROUNDTRIPS && *counter < target; ++i) {
        if (wl_display_roundtrip(display) < 0)
            return;
    }
}

static int invalid_mode_disconnects(const char *socket_name)
{
    struct client_connection connection;
    struct zwlr_output_power_manager_v1 *manager = NULL;
    struct zwlr_output_power_v1 *power = NULL;
    struct wl_output *output = NULL;
    struct power_events events = { 0 };
    int result = 1;

    if (!client_connect(&connection, socket_name))
        return 1;
    output = client_bind(&connection, "wl_output", &wl_output_interface, 1);
    manager = client_bind(&connection, "zwlr_output_power_manager_v1",
                                 &zwlr_output_power_manager_v1_interface, 1);
    if (!output || !manager)
        goto done;
    power = zwlr_output_power_manager_v1_get_output_power(manager, output);
    if (!power)
        goto done;
    zwlr_output_power_v1_add_listener(power, &power_listener, &events);
    if (wl_display_roundtrip(connection.display) < 0 || events.mode_count != 1
        || events.last_mode != ZWLR_OUTPUT_POWER_V1_MODE_ON)
        goto done;

    zwlr_output_power_v1_set_mode(power, 2);
    result = wl_display_roundtrip(connection.display) < 0 ? 0 : 1;

done:
    client_disconnect(&connection);
    return result;
}

int protocol_test_run(const char *socket_name)
{
    struct client_connection connection;
    struct zwlr_output_power_manager_v1 *manager = NULL;
    struct zwlr_output_power_v1 *power = NULL;
    struct zwlr_output_power_v1 *second_power = NULL;
    struct wl_output *output = NULL;
    struct client_pointer_seat pointer_seat = { 0 };
    struct xdg_toplevel_client toplevel = { 0 };
    struct pointer_probe probe = { 0 };
    struct power_events events = { 0 };
    struct power_events second_events = { 0 };
    struct output_power_server_state state;
    struct output_power_geometry geometry;
    struct output_power_click click;
    int have_toplevel = 0;
    int result = 1;
    int stage = 0;

    if (!client_connect(&connection, socket_name))
        return 1;

    output = client_bind(&connection, "wl_output", &wl_output_interface, 1);
    manager = client_bind(&connection, "zwlr_output_power_manager_v1",
                                 &zwlr_output_power_manager_v1_interface, 1);
    if (!output || !manager)
        goto done;
    if (!client_bind_pointer_seat(&connection, wl_seat_interface.version, &pointer_seat))
        goto done;
    wl_pointer_add_listener(pointer_seat.pointer, &pointer_listener, &probe);
    stage = 1;

    power = zwlr_output_power_manager_v1_get_output_power(manager, output);
    if (!power)
        goto done;
    zwlr_output_power_v1_add_listener(power, &power_listener, &events);
    if (wl_display_roundtrip(connection.display) < 0 || events.mode_count != 1
        || events.last_mode != ZWLR_OUTPUT_POWER_V1_MODE_ON || events.failed_count)
        goto done;

    second_power = zwlr_output_power_manager_v1_get_output_power(manager, output);
    if (!second_power)
        goto done;
    stage = 2;
    zwlr_output_power_v1_add_listener(second_power, &power_listener, &second_events);
    if (wl_display_roundtrip(connection.display) < 0 || second_events.failed_count != 1
        || second_events.mode_count)
        goto done;
    zwlr_output_power_v1_destroy(second_power);
    second_power = NULL;

    zwlr_output_power_manager_v1_destroy(manager);
    manager = NULL;
    zwlr_output_power_v1_set_mode(power, ZWLR_OUTPUT_POWER_V1_MODE_OFF);
    stage = 3;
    if (wl_display_roundtrip(connection.display) < 0 || events.mode_count != 2
        || events.last_mode != ZWLR_OUTPUT_POWER_V1_MODE_OFF || events.failed_count
        || !read_server_state(&state) || state.output_count != 1 || state.enabled
        || !state.active || !state.in_layout || state.lit)
        goto done;

    zwlr_output_power_v1_set_mode(power, ZWLR_OUTPUT_POWER_V1_MODE_ON);
    stage = 4;
    if (wl_display_roundtrip(connection.display) < 0 || events.mode_count != 3
        || events.last_mode != ZWLR_OUTPUT_POWER_V1_MODE_ON || events.failed_count
        || !read_server_state(&state) || state.output_count != 1 || !state.enabled
        || !state.active || !state.in_layout)
        goto done;

    /* Input on a dark screen only wakes it: the waking click and any click
     * dispatched before the first frame must be consumed, and normal delivery
     * resumes once a frame has been committed. */
    stage = 5;
    if (!wait_lit(&state) || state.output_count != 1 || !state.enabled || !state.active
        || !state.lit)
        goto done;

    stage = 6;
    if (!xdg_toplevel_client_create_with_solid_buffer(&connection, &toplevel,
                                                      WAKE_INPUT_SURFACE_SIZE,
                                                      WAKE_INPUT_SURFACE_SIZE,
                                                      0xff00ff00u))
        goto done;
    have_toplevel = 1;

    int have_geometry = 0;
    for (int i = 0; i < WAKE_INPUT_PUMP_ROUNDTRIPS; ++i) {
        if (!read_geometry(&geometry))
            goto done;
        if (geometry.valid) {
            have_geometry = 1;
            break;
        }
        if (wl_display_roundtrip(connection.display) < 0)
            goto done;
    }
    if (!have_geometry) {
        TEST_ERROR("wlr-output-power: no mapped XdgToplevel surface\n");
        goto done;
    }

    stage = 7;
    if (!warp_cursor(geometry.x, geometry.y))
        goto done;
    pump_until(connection.display, &probe.enter_count, 1);
    if (probe.enter_count < 1 || probe.enter_surface != toplevel.surface) {
        TEST_ERROR("wlr-output-power: pointer did not focus the toplevel (enter=%d)\n",
                   probe.enter_count);
        goto done;
    }

    /* Switch the output off through the production output-power protocol. */
    stage = 8;
    zwlr_output_power_v1_set_mode(power, ZWLR_OUTPUT_POWER_V1_MODE_OFF);
    if (wl_display_roundtrip(connection.display) < 0 || events.mode_count != 4
        || events.last_mode != ZWLR_OUTPUT_POWER_V1_MODE_OFF || events.failed_count
        || !read_server_state(&state) || state.output_count != 1 || state.enabled
        || !state.active || !state.in_layout || state.lit)
        goto done;

    stage = 9;
    if (!inject_click(WAKE_INPUT_BUTTON_LEFT, 2, &click)) {
        TEST_ERROR("wlr-output-power: failed to inject pointer button\n");
        goto done;
    }
    if (!click.enabled_after || !click.active_after || click.lit_after) {
        TEST_ERROR("wlr-output-power: wake click produced enabled=%d active=%d lit=%d\n",
                   click.enabled_after, click.active_after, click.lit_after);
        goto done;
    }
    for (int i = 0; i < 5; ++i) {
        if (wl_display_roundtrip(connection.display) < 0)
            goto done;
    }
    if (probe.button_count != 0) {
        TEST_ERROR("wlr-output-power: waking click reached the client (%d button events)\n",
                   probe.button_count);
        goto done;
    }

    stage = 10;
    if (!wait_lit(&state) || state.output_count != 1 || !state.enabled || !state.active
        || !state.lit)
        goto done;
    for (int i = 0; i < 5; ++i) {
        if (wl_display_roundtrip(connection.display) < 0)
            goto done;
    }
    if (probe.button_count != 0) {
        TEST_ERROR("wlr-output-power: consumed wake click arrived after the screen lit (%d)\n",
                   probe.button_count);
        goto done;
    }

    stage = 11;
    if (!inject_click(WAKE_INPUT_BUTTON_LEFT, 1, &click)) {
        TEST_ERROR("wlr-output-power: failed to inject pointer button\n");
        goto done;
    }
    if (!click.enabled_after || !click.active_after || !click.lit_after)
        goto done;
    pump_until(connection.display, &probe.button_count, 2);
    if (probe.button_count < 2 || probe.buttons[0] != WAKE_INPUT_BUTTON_LEFT
        || probe.states[0] != WL_POINTER_BUTTON_STATE_PRESSED
        || probe.buttons[1] != WAKE_INPUT_BUTTON_LEFT
        || probe.states[1] != WL_POINTER_BUTTON_STATE_RELEASED) {
        TEST_ERROR("wlr-output-power: click after lit was not delivered (count=%d)\n",
                   probe.button_count);
        goto done;
    }

    result = 0;

done:
    if (result) {
        read_server_state(&state);
        TEST_ERROR(
                "wlr-output-power failure at stage %d: events=(mode=%d last=%u failed=%d second-mode=%d second-failed=%d) server=(outputs=%d enabled=%d active=%d in-layout=%d lit=%d) pointer=(enters=%d buttons=%d)\n",
                stage, events.mode_count, events.last_mode, events.failed_count,
                second_events.mode_count, second_events.failed_count,
                state.output_count, state.enabled, state.active, state.in_layout, state.lit,
                probe.enter_count, probe.button_count);
    }
    if (have_toplevel)
        xdg_toplevel_client_destroy(&toplevel);
    if (second_power)
        zwlr_output_power_v1_destroy(second_power);
    if (power)
        zwlr_output_power_v1_destroy(power);
    if (manager)
        zwlr_output_power_manager_v1_destroy(manager);
    if (output)
        wl_output_destroy(output);
    if (pointer_seat.pointer || pointer_seat.seat)
        client_pointer_seat_destroy(&pointer_seat);
    client_disconnect(&connection);
    if (result)
        return result;
    return invalid_mode_disconnects(socket_name);
}
