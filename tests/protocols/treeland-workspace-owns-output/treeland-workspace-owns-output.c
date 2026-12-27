// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "client-connection.h"
#include "server-bridge-api.h"
#include "treeland-workspace-owns-output.h"
#include "xdg-toplevel-client.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct popup_surface_events {
    uint32_t serial;
    unsigned int configure;
};

static void on_popup_xdg_configure(void *data, struct xdg_surface *surface, uint32_t serial)
{
    (void)surface;
    struct popup_surface_events *ev = data;
    ev->serial = serial;
    ev->configure++;
}

static const struct xdg_surface_listener popup_xdg_cb = {
    .configure = on_popup_xdg_configure,
};

struct popup_events {
    int32_t x;
    int32_t y;
    unsigned int configure;
    unsigned int repositioned;
    uint32_t token;
};

static void on_popup_configure(void *data, struct xdg_popup *popup,
                               int32_t x, int32_t y, int32_t width, int32_t height)
{
    (void)popup;
    (void)width;
    (void)height;
    struct popup_events *ev = data;
    ev->x = x;
    ev->y = y;
    ev->configure++;
}

static void on_popup_done(void *data, struct xdg_popup *popup)
{
    (void)data;
    (void)popup;
}

static void on_popup_repositioned(void *data, struct xdg_popup *popup, uint32_t token)
{
    (void)popup;
    struct popup_events *ev = data;
    ev->repositioned++;
    ev->token = token;
}

static const struct xdg_popup_listener popup_cb = {
    .configure = on_popup_configure,
    .popup_done = on_popup_done,
    .repositioned = on_popup_repositioned,
};

static struct wl_buffer *create_popup_buffer(struct wl_shm *shm, int w, int h)
{
    char name[] = "/treeland-cross-popup-XXXXXX";
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return NULL;
    shm_unlink(name);
    const int stride = w * 4;
    const int size = stride * h;
    if (ftruncate(fd, size) < 0) {
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        close(fd);
        return NULL;
    }
    memset(p, 0xff, (size_t)size);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    struct wl_buffer *buf = pool
        ? wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888)
        : NULL;
    if (pool)
        wl_shm_pool_destroy(pool);
    munmap(p, (size_t)size);
    close(fd);
    return buf;
}

static struct xdg_positioner *make_popup_positioner(struct xdg_wm_base *wm_base,
                                                    int anchor_x, int anchor_y,
                                                    int offset_x, int offset_y)
{
    struct xdg_positioner *pos = xdg_wm_base_create_positioner(wm_base);
    if (!pos)
        return NULL;
    xdg_positioner_set_size(pos, 200, 160);
    xdg_positioner_set_anchor_rect(pos, anchor_x, anchor_y, 1, 1);
    xdg_positioner_set_offset(pos, offset_x, offset_y);
    xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
    xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(
        pos,
        XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
    return pos;
}

static int test_cross_output_popup(struct client_connection *conn,
                                   struct xdg_toplevel_client *tc,
                                   const struct workspace_owns_output_state *st)
{
    int failed = 1;
    struct xdg_wm_base *wm_base = client_bind(conn, "xdg_wm_base", &xdg_wm_base_interface, 3);
    struct wl_surface *surface = NULL;
    struct xdg_surface *xdg = NULL;
    struct xdg_popup *popup = NULL;
    struct wl_buffer *buffer = NULL;
    struct xdg_positioner *pos = NULL;
    struct popup_surface_events xdg_ev = { 0 };
    struct popup_events pop_ev = { 0 };
    struct workspace_owns_output_popup_state ps = { 0 };

    if (!wm_base) {
        TEST_ERROR("workspace-owns-output: missing xdg_wm_base v3 for popup test\n");
        goto cleanup;
    }

    /* Toplevel spans output 0 and output 1 while owning output 0. Open a popup
     * on the output 1 side via set_offset(): it must stay on output 1 instead
     * of being pulled back into output 0. */
    pos = make_popup_positioner(wm_base, 0, 0, 550, 40);
    surface = wl_compositor_create_surface(tc->compositor);
    xdg = (pos && surface) ? xdg_wm_base_get_xdg_surface(wm_base, surface) : NULL;
    popup = xdg ? xdg_surface_get_popup(xdg, tc->xdg_surface, pos) : NULL;
    if (!popup)
        goto cleanup;
    xdg_surface_add_listener(xdg, &popup_xdg_cb, &xdg_ev);
    xdg_popup_add_listener(popup, &popup_cb, &pop_ev);
    wl_surface_commit(surface);
    if (wl_display_roundtrip(conn->display) < 0 || !xdg_ev.configure || !pop_ev.configure)
        goto cleanup;
    if (pop_ev.x != 550) {
        TEST_ERROR("workspace-owns-output: cross-output popup pulled back: cfg.x=%d (expected 550)\n",
                   pop_ev.x);
        goto cleanup;
    }
    xdg_surface_ack_configure(xdg, xdg_ev.serial);
    buffer = create_popup_buffer(tc->shm, 200, 160);
    if (!buffer)
        goto cleanup;
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, 200, 160);
    wl_surface_commit(surface);
    if (wl_display_roundtrip(conn->display) < 0)
        goto cleanup;
    if (!invoke_on_server_thread(workspace_owns_output_read_popup, &ps)
        || !ps.valid || ps.owns != 1 || ps.x != st->geometry_x + 550) {
        TEST_ERROR("workspace-owns-output: initial cross-output popup state mismatch: "
                   "valid=%d owns=%d x=%d (expected owns=1 x=%d)\n",
                   ps.valid, ps.owns, ps.x, st->geometry_x + 550);
        goto cleanup;
    }

    /* Reposition the same popup onto the output 0 side and verify ownsOutput
     * migrates to output 0, then reposition back to output 1. */
    const int targets[2][4] = {
        { 0, 0, 100, 0 },   /* offset 100 -> output 0 */
        { 600, 40, 0, 1 },  /* anchor 600 -> output 1 */
    };
    for (int i = 0; i < 2; ++i) {
        xdg_positioner_destroy(pos);
        pos = make_popup_positioner(wm_base, targets[i][0], targets[i][1],
                                    targets[i][2], i == 0 ? 40 : 0);
        if (!pos)
            goto cleanup;
        const int expected_x = targets[i][0] + targets[i][2];
        const int expected_owns = targets[i][3];
        const uint32_t token = (uint32_t)(10 + i);
        const unsigned int prev_cfg = pop_ev.configure;
        xdg_popup_reposition(popup, pos, token);
        if (wl_display_roundtrip(conn->display) < 0
            || pop_ev.token != token || pop_ev.configure <= prev_cfg
            || pop_ev.x != expected_x) {
            TEST_ERROR("workspace-owns-output: reposition[%d] failed: token=%u cfg.x=%d (expected %d)\n",
                       i, pop_ev.token, pop_ev.x, expected_x);
            goto cleanup;
        }
        xdg_surface_ack_configure(xdg, xdg_ev.serial);
        wl_surface_commit(surface);
        if (wl_display_roundtrip(conn->display) < 0)
            goto cleanup;
        if (!invoke_on_server_thread(workspace_owns_output_read_popup, &ps)
            || !ps.valid || ps.owns != expected_owns || ps.x != st->geometry_x + expected_x) {
            TEST_ERROR("workspace-owns-output: reposition[%d] state mismatch: "
                       "valid=%d owns=%d x=%d (expected owns=%d x=%d)\n",
                       i, ps.valid, ps.owns, ps.x, expected_owns, st->geometry_x + expected_x);
            goto cleanup;
        }
    }

    failed = 0;

cleanup:
    if (pos)
        xdg_positioner_destroy(pos);
    if (popup)
        xdg_popup_destroy(popup);
    if (xdg)
        xdg_surface_destroy(xdg);
    if (buffer)
        wl_buffer_destroy(buffer);
    if (surface)
        wl_surface_destroy(surface);
    if (wm_base)
        xdg_wm_base_destroy(wm_base);
    (void)wl_display_roundtrip(conn->display);
    return failed;
}

struct test_popup {
    struct wl_surface *surface;
    struct xdg_surface *xdg;
    struct xdg_popup *popup;
    struct wl_buffer *buffer;
    struct popup_surface_events xdg_ev;
    struct popup_events pop_ev;
};

struct popup_case {
    const char *what;
    int anchor_x, anchor_y, anchor_width, anchor_height;
    enum xdg_positioner_anchor anchor;
    enum xdg_positioner_gravity gravity;
    int expected_x; /* relative to the parent */
    int expected_owns;
};

/* Opens and maps a 200x160 popup and checks where the compositor put it. */
static int open_popup(struct client_connection *conn, struct xdg_toplevel_client *tc,
                      struct xdg_wm_base *wm_base, struct xdg_surface *parent,
                      const struct popup_case *pc, struct test_popup *p)
{
    struct workspace_owns_output_popup_state ps = { 0 };
    struct xdg_positioner *pos = make_popup_positioner(wm_base, 0, 0, 0, 0);
    if (!pos)
        return 1;
    xdg_positioner_set_anchor_rect(pos, pc->anchor_x, pc->anchor_y,
                                   pc->anchor_width, pc->anchor_height);
    xdg_positioner_set_anchor(pos, pc->anchor);
    xdg_positioner_set_gravity(pos, pc->gravity);

    p->surface = wl_compositor_create_surface(tc->compositor);
    p->xdg = xdg_wm_base_get_xdg_surface(wm_base, p->surface);
    p->popup = xdg_surface_get_popup(p->xdg, parent, pos);
    xdg_positioner_destroy(pos);
    xdg_surface_add_listener(p->xdg, &popup_xdg_cb, &p->xdg_ev);
    xdg_popup_add_listener(p->popup, &popup_cb, &p->pop_ev);
    wl_surface_commit(p->surface);
    if (wl_display_roundtrip(conn->display) < 0 || !p->pop_ev.configure) {
        TEST_ERROR("workspace-owns-output: %s got no configure\n", pc->what);
        return 1;
    }

    p->buffer = create_popup_buffer(tc->shm, 200, 160);
    if (!p->buffer)
        return 1;
    xdg_surface_ack_configure(p->xdg, p->xdg_ev.serial);
    wl_surface_attach(p->surface, p->buffer, 0, 0);
    wl_surface_damage(p->surface, 0, 0, 200, 160);
    wl_surface_commit(p->surface);
    if (wl_display_roundtrip(conn->display) < 0
        || !invoke_on_server_thread(workspace_owns_output_read_popup, &ps)
        || !ps.valid || ps.owns != pc->expected_owns || p->pop_ev.x != pc->expected_x) {
        TEST_ERROR("workspace-owns-output: %s: valid=%d owns=%d cfg.x=%d "
                   "(expected owns=%d cfg.x=%d)\n",
                   pc->what, ps.valid, ps.owns, p->pop_ev.x,
                   pc->expected_owns, pc->expected_x);
        return 1;
    }
    return 0;
}

static void close_popup(struct client_connection *conn, struct test_popup *p)
{
    if (p->popup)
        xdg_popup_destroy(p->popup);
    if (p->xdg)
        xdg_surface_destroy(p->xdg);
    if (p->buffer)
        wl_buffer_destroy(p->buffer);
    if (p->surface)
        wl_surface_destroy(p->surface);
    (void)wl_display_roundtrip(conn->display);
}

/* The window ends exactly where output 0 ends, like a maximized one, and so do
 * the button that opens the menu and the menu itself. */
static int test_popup_at_output_edge(struct client_connection *conn,
                                     struct xdg_toplevel_client *tc,
                                     int content_width)
{
    const struct popup_case menu_case = {
        "menu at the output edge", content_width - 40, 40, 40, 30,
        XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT, XDG_POSITIONER_GRAVITY_BOTTOM_LEFT,
        content_width - 200, 0,
    };
    /* Has no room on the right of its item and flips to the left. */
    const struct popup_case submenu_case = {
        "submenu at the output edge", 0, 40, 200, 30,
        XDG_POSITIONER_ANCHOR_TOP_RIGHT, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT,
        -200, 0,
    };
    struct test_popup menu = { 0 };
    struct test_popup submenu = { 0 };
    struct xdg_wm_base *wm_base = client_bind(conn, "xdg_wm_base", &xdg_wm_base_interface, 3);
    if (!wm_base) {
        TEST_ERROR("workspace-owns-output: missing xdg_wm_base v3 for edge popup test\n");
        return 1;
    }

    int failed = open_popup(conn, tc, wm_base, tc->xdg_surface, &menu_case, &menu);
    if (menu.buffer) {
        failed |= open_popup(conn, tc, wm_base, menu.xdg, &submenu_case, &submenu);
        close_popup(conn, &submenu);
    }
    close_popup(conn, &menu);
    xdg_wm_base_destroy(wm_base);
    return failed;
}

/* The middle of the anchor rect is the first column of output 1. */
static int test_centered_popup_at_output_edge(struct client_connection *conn,
                                              struct xdg_toplevel_client *tc,
                                              int edge_x)
{
    const struct popup_case centered_case = {
        "centered popup at the output edge", edge_x - 20, 40, 40, 30,
        XDG_POSITIONER_ANCHOR_BOTTOM, XDG_POSITIONER_GRAVITY_BOTTOM,
        edge_x, 1,
    };
    struct test_popup popup = { 0 };
    struct xdg_wm_base *wm_base = client_bind(conn, "xdg_wm_base", &xdg_wm_base_interface, 3);
    if (!wm_base) {
        TEST_ERROR("workspace-owns-output: missing xdg_wm_base v3 for centered popup test\n");
        return 1;
    }

    const int failed = open_popup(conn, tc, wm_base, tc->xdg_surface, &centered_case, &popup);
    close_popup(conn, &popup);
    xdg_wm_base_destroy(wm_base);
    return failed;
}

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

    /* Flush with the right edge of the first output. */
    st.x = first.x + first.width - window_width;
    st.y = first.y + 100;
    failed |= expect_owner(&st, 0, "window flush with the edge of the first output");
    failed |= test_popup_at_output_edge(&conn, &tc, 800);

    /* Split exactly in half: the current owner must be kept. */
    st.x = first.x + first.width - window_width / 2;
    st.y = first.y + (first.height - window_height) / 2;
    failed |= expect_owner(&st, 0, "half/half split keeps the current output");

    /* With the window spanning output 0 and output 1 (owned by output 0), a
     * popup anchored on the output 1 side must constrain to and own output 1,
     * and migrate ownsOutput cleanly across cross-output repositions. */
    failed |= test_cross_output_popup(&conn, &tc, &st);
    failed |= test_centered_popup_at_output_edge(&conn, &tc,
                                                 second.x - st.geometry_x);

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
