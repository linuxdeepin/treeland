// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "xwayland-placement.h"

#include "server-bridge-api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <xcb/xcb.h>

#define POLL_TIMEOUT_MS 8000
#define SETTLE_TIMEOUT_MS 500
#define POLL_INTERVAL_US (10 * 1000)

// Xwayland requires an authorization cookie, and the compositor writes it to the
// same place it hands to its children.
static xcb_connection_t *x11_connect(void)
{
    struct xwayland_placement_display display;
    memset(&display, 0, sizeof(display));

    for (int elapsed = 0; elapsed < POLL_TIMEOUT_MS; elapsed += POLL_INTERVAL_US / 1000) {
        if (!invoke_on_server_thread(xwayland_placement_query_display, &display)) {
            fprintf(stderr, "cannot reach the compositor thread\n");
            return NULL;
        }
        if (display.ready)
            break;
        usleep(POLL_INTERVAL_US);
    }

    if (!display.ready) {
        fprintf(stderr, "Xwayland is not running\n");
        return NULL;
    }

    char authFile[sizeof("/tmp/.xauth_") + XWAYLAND_PLACEMENT_DISPLAY_MAX];
    snprintf(authFile, sizeof(authFile), "/tmp/.xauth_%s", display.name);
    setenv("XAUTHORITY", authFile, 1);

    xcb_connection_t *connection = xcb_connect(display.name, NULL);
    if (!connection || xcb_connection_has_error(connection)) {
        fprintf(stderr, "cannot connect to the X11 display %s\n", display.name);
        if (connection)
            xcb_disconnect(connection);
        return NULL;
    }

    return connection;
}

static xcb_window_t create_window(xcb_connection_t *connection,
                                 const xcb_screen_t *screen,
                                 int x,
                                 int y,
                                 int width,
                                 int height)
{
    const xcb_window_t window = xcb_generate_id(connection);
    const uint32_t eventMask = XCB_EVENT_MASK_EXPOSURE;

    xcb_create_window(connection,
                      XCB_COPY_FROM_PARENT,
                      window,
                      screen->root,
                      (int16_t)x,
                      (int16_t)y,
                      (uint16_t)width,
                      (uint16_t)height,
                      0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      screen->root_visual,
                      XCB_CW_EVENT_MASK,
                      &eventMask);
    xcb_map_window(connection, window);
    xcb_flush(connection);

    return window;
}

// An override-redirect window is not managed by the compositor: it keeps the
// position the X11 client gave it, which is how X11 popups and menus work.
static xcb_window_t create_override_redirect_window(xcb_connection_t *connection,
                                                   const xcb_screen_t *screen,
                                                   int x,
                                                   int y,
                                                   int width,
                                                   int height)
{
    const xcb_window_t window = xcb_generate_id(connection);
    const uint32_t values[2] = {1, XCB_EVENT_MASK_EXPOSURE};

    xcb_create_window(connection,
                      XCB_COPY_FROM_PARENT,
                      window,
                      screen->root,
                      (int16_t)x,
                      (int16_t)y,
                      (uint16_t)width,
                      (uint16_t)height,
                      0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      screen->root_visual,
                      XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK,
                      values);
    xcb_map_window(connection, window);
    xcb_flush(connection);

    return window;
}

static int query_surface(xcb_window_t window, struct xwayland_placement_state *state)
{
    memset(state, 0, sizeof(*state));
    state->window = window;

    if (!invoke_on_server_thread(xwayland_placement_query_surface, state))
        return 1;

    return state->wrapper_found ? 0 : 1;
}

static void report(const char *label, const struct xwayland_placement_state *state)
{
    fprintf(stderr,
            "[FAIL] %s: placed=(%d,%d %dx%d) titlebar=%d valid=(%d,%d %dx%d)\n",
            label,
            state->placed_x,
            state->placed_y,
            state->placed_w,
            state->placed_h,
            state->titlebar_h,
            state->valid_x,
            state->valid_y,
            state->valid_w,
            state->valid_h);
}

static int wait_for_size(xcb_window_t window,
                        struct xwayland_placement_state *state,
                        int width,
                        int height)
{
    for (int elapsed = 0; elapsed < POLL_TIMEOUT_MS; elapsed += POLL_INTERVAL_US / 1000) {
        if (!query_surface(window, state) && state->placed_w == width && state->placed_h == height)
            return 0;
        usleep(POLL_INTERVAL_US);
    }

    return 1;
}

// The window ends up in the bottom right corner of the valid area: as far as the
// requested position is concerned, and with its titlebar inside.
static int check_bottom_right(const char *label, const struct xwayland_placement_state *state)
{
    const int expectedX = state->valid_x + state->valid_w - state->placed_w;
    const int expectedY = state->valid_y + state->valid_h - state->placed_h;

    if (state->placed_x != expectedX || state->placed_y != expectedY
        || state->placed_y - state->titlebar_h < state->valid_y) {
        report(label, state);
        fprintf(stderr, "       expected=(%d,%d)\n", expectedX, expectedY);
        return 1;
    }

    printf("[PASS] %s\n", label);
    return 0;
}

// The window asks for a position outside the output while it is mapped: it has to
// show up fully inside the valid area.
static int test_initial_position_clamped(xcb_connection_t *connection, const xcb_screen_t *screen)
{
    struct xwayland_placement_state state;
    const xcb_window_t window = create_window(connection, screen, 5000, 5000, 800, 600);

    if (wait_for_size(window, &state, 800, 600)) {
        report("x11.initial_position_clamped", &state);
        return 1;
    }

    return check_bottom_right("x11.initial_position_clamped", &state);
}

// Waits until the compositor placed the client area at the given position.
static int wait_for_position(xcb_window_t window,
                             struct xwayland_placement_state *state,
                             int x,
                             int y)
{
    for (int elapsed = 0; elapsed < POLL_TIMEOUT_MS; elapsed += POLL_INTERVAL_US / 1000) {
        if (!query_surface(window, state) && state->placed_x == x && state->placed_y == y)
            return 0;
        usleep(POLL_INTERVAL_US);
    }

    return 1;
}

// A window asking for a position inside the valid area has to keep exactly that
// position: the titlebar the compositor draws above the client area must not
// shift the window.
static int test_initial_position_kept(xcb_connection_t *connection, const xcb_screen_t *screen)
{
    struct xwayland_placement_state state;
    const xcb_window_t window = create_window(connection, screen, 100, 100, 400, 300);

    if (wait_for_size(window, &state, 400, 300)
        || wait_for_position(window, &state, state.valid_x + 100, state.valid_y + 100)) {
        report("x11.initial_position_kept", &state);
        fprintf(stderr, "       expected=(%d,%d)\n", state.valid_x + 100, state.valid_y + 100);
        return 1;
    }

    printf("[PASS] x11.initial_position_kept (%d,%d)\n", state.placed_x, state.placed_y);
    return 0;
}

// A managed window states its position once, for the initial placement. A later
// request must not move it: the compositor owns the position from then on, which
// is what keeps a window where the user dragged it. The headless fixture cannot
// observe the compositor side of such a late request (Xwayland applies it itself
// here), so this case only pins the placement-once contract.
// An override-redirect window moves itself: not only the position it had when it
// was mapped has to be clamped, but every position it takes afterwards. Such a
// move is the only one the fixture can drive after the first placement, because
// Xwayland applies it itself and reports the new geometry to the compositor.
static int test_override_redirect_move_clamped(xcb_connection_t *connection,
                                               const xcb_screen_t *screen)
{
    struct xwayland_placement_state state;
    const xcb_window_t window = create_override_redirect_window(connection, screen, 100, 100, 300, 200);

    if (wait_for_size(window, &state, 300, 200)
        || wait_for_position(window, &state, state.valid_x + 100, state.valid_y + 100)) {
        report("x11.override_redirect_move_clamped", &state);
        fprintf(stderr, "       expected=(%d,%d)\n", state.valid_x + 100, state.valid_y + 100);
        return 1;
    }

    const uint32_t values[2] = {5000, 5000};
    xcb_configure_window(connection, window, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, values);
    xcb_flush(connection);

    const int expectedX = state.valid_x + state.valid_w - state.placed_w;
    const int expectedY = state.valid_y + state.valid_h - state.placed_h;
    if (wait_for_position(window, &state, expectedX, expectedY))
        return check_bottom_right("x11.override_redirect_move_clamped", &state);

    printf("[PASS] x11.override_redirect_move_clamped (%d,%d)\n", state.placed_x, state.placed_y);
    return 0;
}

// An override-redirect X11 window keeps the position its client asked for: the
// compositor has to clamp it on its own, when it learns about that position.
static int test_override_redirect_clamped(xcb_connection_t *connection, const xcb_screen_t *screen)
{
    struct xwayland_placement_state state;
    const xcb_window_t window = create_override_redirect_window(connection, screen, 5000, 5000, 300, 200);

    if (wait_for_size(window, &state, 300, 200)) {
        report("x11.override_redirect_clamped", &state);
        return 1;
    }

    return check_bottom_right("x11.override_redirect_clamped", &state);
}

int protocol_test_run(const char *socket_name)
{
    (void)socket_name;

    xcb_connection_t *connection = x11_connect();
    if (!connection) {
        fprintf(stderr, "SKIP   : no X11 display available for this test\n");
        return 77;
    }

    const xcb_setup_t *setup = xcb_get_setup(connection);
    const xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(setup);
    if (!iterator.rem) {
        fprintf(stderr, "SKIP   : the X11 display has no screen\n");
        xcb_disconnect(connection);
        return 77;
    }

    int result = 1;
    if (!test_initial_position_clamped(connection, iterator.data)
        && !test_initial_position_kept(connection, iterator.data)
        && !test_override_redirect_move_clamped(connection, iterator.data)
        && !test_override_redirect_clamped(connection, iterator.data))
        result = 0;

    xcb_disconnect(connection);
    return result;
}
