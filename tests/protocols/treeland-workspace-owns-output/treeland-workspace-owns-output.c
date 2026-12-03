// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "client-connection.h"
#include "server-bridge-api.h"
#include "treeland-workspace-owns-output.h"
#include "xdg-toplevel-client.h"

#include <stdio.h>
#include <string.h>

static int apply(struct workspace_owns_output_state *state)
{
    if (!invoke_on_server_thread(workspace_owns_output_apply, state)) {
        TEST_ERROR("workspace-owns-output: server bridge failed\n");
        return 1;
    }
    return 0;
}

static int expect_owner(struct workspace_owns_output_state *state, int expected,
                        const char *what)
{
    if (apply(state))
        return 1;
    if (!state->valid) {
        TEST_ERROR("workspace-owns-output: no mapped SurfaceWrapper captured\n");
        return 1;
    }
    if (state->owns != expected) {
        TEST_ERROR("workspace-owns-output: %s expected output %d, got %d "
                   "(window %d,%d %dx%d)\n",
                   what, expected, state->owns,
                   state->x, state->y, state->geometry_width, state->geometry_height);
        return 1;
    }
    return 0;
}

int protocol_test_run(const char *socket_name)
{
    struct client_connection conn;
    if (!client_connect(&conn, socket_name)) {
        TEST_ERROR("workspace-owns-output: connect failed\n");
        return 1;
    }

    struct xdg_toplevel_client tc;
    if (!xdg_toplevel_client_create_with_solid_buffer(&conn, &tc, 800, 600, 0xff808080u)) {
        TEST_ERROR("workspace-owns-output: toplevel creation failed\n");
        client_disconnect(&conn);
        return 1;
    }
    wl_display_roundtrip(conn.display);

    int failed = 0;
    struct workspace_owns_output_state st = { 0 };
    if (apply(&st)) {
        xdg_toplevel_client_destroy(&tc);
        client_disconnect(&conn);
        return 1;
    }
    if (!st.valid || st.output_count < WORKSPACE_OWNS_OUTPUT_MAX_OUTPUTS) {
        TEST_ERROR("workspace-owns-output: expected a mapped wrapper on at least %d "
                   "outputs, got valid=%d outputs=%d\n",
                   WORKSPACE_OWNS_OUTPUT_MAX_OUTPUTS, st.valid, st.output_count);
        xdg_toplevel_client_destroy(&tc);
        client_disconnect(&conn);
        return 1;
    }

    const struct workspace_owns_output_output first = st.outputs[0];
    const struct workspace_owns_output_output second = st.outputs[1];
    /* Use the real wrapper size: server-side decorations can extend it. */
    const int window_width = st.geometry_width;
    const int window_height = st.geometry_height;

    /* Placed entirely inside the first output. */
    st.x = first.x + 100;
    st.y = first.y + 100;
    failed |= expect_owner(&st, 0, "window fully inside the first output");

    /* Split exactly in half: the current owner must be kept. */
    st.x = first.x + first.width - window_width / 2;
    st.y = first.y + (first.height - window_height) / 2;
    failed |= expect_owner(&st, 0, "half/half split keeps the current output");

    /* Majority on the second output while still intersecting the first: the
     * window must follow the larger area, not stay on the previous output. */
    st.x = second.x - window_width / 2 + 50;
    st.y = first.y + (first.height - window_height) / 2;
    if (window_width / 2 - 50 <= 0 || window_width / 2 + 50 > second.width) {
        TEST_ERROR("workspace-owns-output: window %dpx does not fit the split setup\n",
                   window_width);
        failed = 1;
    } else {
        failed |= expect_owner(&st, 1, "majority on the second output");
    }

    /* Entirely off screen: no overlap may win, but an enabled output must
     * still own the window. */
    st.x = first.x + 100;
    st.y = first.y - window_height - 1000;
    if (apply(&st)) {
        failed = 1;
    } else if (!st.valid || st.owns < 0) {
        TEST_ERROR("workspace-owns-output: off-screen window has no owner "
                   "(valid=%d owns=%d)\n",
                   st.valid, st.owns);
        failed = 1;
    }

    xdg_toplevel_client_destroy(&tc);
    client_disconnect(&conn);
    return failed;
}
