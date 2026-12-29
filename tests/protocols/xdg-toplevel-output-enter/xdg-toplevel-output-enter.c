// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
// A window is on an output once it is mapped, so wl_surface.enter must not
// arrive before that. GTK 3 loses the size of a new window when it does. The
// preferred scale is different: the client needs it for its first frame.
#include "xdg-toplevel-output-enter.h"
#include "client-connection.h"
#include "server-bridge-api.h"
#include "xdg-toplevel-client.h"
#include "fractional-scale-v1-client-protocol.h"

#include <string.h>

enum { MAX_OUTPUTS = 4 };

struct window {
    struct xdg_toplevel_client client;
    struct wp_fractional_scale_v1 *scale;
    int enter_count;
    int leave_count;
    int scale_count;
};

static void surface_enter(void *data, struct wl_surface *surface, struct wl_output *output)
{
    (void)surface;
    (void)output;
    ((struct window *)data)->enter_count++;
}

static void surface_leave(void *data, struct wl_surface *surface, struct wl_output *output)
{
    (void)surface;
    (void)output;
    ((struct window *)data)->leave_count++;
}

static const struct wl_surface_listener surface_listener = {
    .enter = surface_enter,
    .leave = surface_leave,
};

static void preferred_scale(void *data, struct wp_fractional_scale_v1 *object, uint32_t scale)
{
    (void)object;
    (void)scale;
    ((struct window *)data)->scale_count++;
}

static const struct wp_fractional_scale_v1_listener scale_listener = {
    .preferred_scale = preferred_scale,
};

// Creates a window and waits for its first configure, but attaches no buffer.
static int open_pending(struct client_connection *connection,
                        struct wp_fractional_scale_manager_v1 *manager,
                        struct window *window)
{
    memset(window, 0, sizeof(*window));
    if (!TEST_CHECK(xdg_toplevel_client_create_pending(connection, &window->client)))
        return 0;
    wl_surface_add_listener(window->client.surface, &surface_listener, window);
    window->scale = wp_fractional_scale_manager_v1_get_fractional_scale(manager,
                                                                      window->client.surface);
    wp_fractional_scale_v1_add_listener(window->scale, &scale_listener, window);
    for (int i = 0; i < 3; ++i) {
        if (!TEST_CHECK(wl_display_roundtrip(connection->display) >= 0))
            return 0;
    }
    return TEST_CHECK(window->client.configured) && TEST_CHECK(window->enter_count == 0)
        && TEST_CHECK(window->leave_count == 0) && TEST_CHECK(window->scale_count > 0);
}

static void close_window(struct client_connection *connection, struct window *window)
{
    if (window->scale)
        wp_fractional_scale_v1_destroy(window->scale);
    window->scale = NULL;
    xdg_toplevel_client_destroy(&window->client);
    wl_display_roundtrip(connection->display);
}

static int map_and_check(struct client_connection *connection, struct window *window)
{
    if (!TEST_CHECK(xdg_toplevel_client_complete_map(connection, &window->client)))
        return 0;
    wl_display_roundtrip(connection->display);
    return TEST_CHECK(window->enter_count > 0)
        && TEST_CHECK(window->enter_count - window->leave_count == 1);
}

int protocol_test_run(const char *socket_name)
{
    struct client_connection connection;
    if (!TEST_CHECK(client_connect(&connection, socket_name)))
        return 1;

    int failed = 1;
    struct window window = { 0 };
    struct output_enter_removal removal;
    struct wl_output *outputs[MAX_OUTPUTS];
    int output_count = 0;
    // The compositor can only send enter for outputs that the client has bound.
    for (uint32_t i = 0; i < connection.global_count && output_count < MAX_OUTPUTS; ++i) {
        if (strcmp(connection.globals[i].interface, wl_output_interface.name) == 0)
            outputs[output_count++] = client_bind_global(&connection, connection.globals[i].name,
                                                         &wl_output_interface, 1);
    }
    struct wp_fractional_scale_manager_v1 *manager =
        client_bind(&connection, wp_fractional_scale_manager_v1_interface.name,
                    &wp_fractional_scale_manager_v1_interface, 1);
    if (!TEST_CHECK(output_count == 2) || !TEST_CHECK(manager != NULL))
        goto cleanup;

    // A window that is mapped, and one that is closed before it is.
    if (!open_pending(&connection, manager, &window) || !map_and_check(&connection, &window))
        goto cleanup;
    close_window(&connection, &window);
    if (!open_pending(&connection, manager, &window))
        goto cleanup;
    close_window(&connection, &window);

    // The output goes away while the client does not know about it yet.
    if (!open_pending(&connection, manager, &window))
        goto cleanup;
    if (TEST_READ_SERVER(output_enter_unplug_window_output, &removal, "unplug failed"))
        goto cleanup;
    if (!TEST_CHECK(removal.removed == 1) || !TEST_CHECK(removal.remaining == 1))
        goto cleanup;
    wl_display_roundtrip(connection.display);
    if (!TEST_CHECK(window.enter_count == 0) || !TEST_CHECK(window.leave_count == 0))
        goto cleanup;
    if (!map_and_check(&connection, &window))
        goto cleanup;
    failed = 0;

cleanup:
    close_window(&connection, &window);
    if (manager)
        wp_fractional_scale_manager_v1_destroy(manager);
    for (int i = 0; i < output_count; ++i)
        wl_output_destroy(outputs[i]);
    client_disconnect(&connection);
    return failed;
}
