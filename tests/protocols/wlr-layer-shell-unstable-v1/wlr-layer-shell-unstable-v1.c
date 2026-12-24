// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#define _POSIX_C_SOURCE 200809L
#include "client-connection.h"
#include "server-bridge-api.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1.h"
#include "xdg-toplevel-client.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
extern void layer_shell_read_state(void *data);
extern void layer_shell_remove_primary_output(void *data);
extern void layer_shell_add_output(void *data);
extern void layer_shell_read_window_state(void *data);
extern void layer_shell_read_band_state(void *data);
extern void layer_shell_simulate_drag_near_top(void *data);
extern void layer_shell_read_exclusive_zone_state(void *data);
extern void layer_shell_read_popup_state(void *data);
extern void layer_shell_read_panel_state(void *data);
extern void layer_shell_test_move_surfaces_coalesce(void *data);
extern void layer_shell_test_show_desktop(void *data);
struct events { uint32_t serial, width, height; unsigned int configure, closed; };
static void configure(void *d, struct zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t width, uint32_t height) { (void)s; struct events *e=d; e->serial=serial; e->width=width; e->height=height; e->configure++; }
static void closed(void *d, struct zwlr_layer_surface_v1 *s) { (void)s; ((struct events*)d)->closed++; }
static const struct zwlr_layer_surface_v1_listener listener = { .configure=configure, .closed=closed };

struct xdg_surface_events {
    uint32_t serial;
    unsigned int configure;
};

static void on_xdg_surface_configure(void *d, struct xdg_surface *s, uint32_t serial) {
    (void)s;
    struct xdg_surface_events *e = d;
    e->serial = serial;
    e->configure++;
}

static const struct xdg_surface_listener xdg_surface_cb = {
    .configure = on_xdg_surface_configure,
};

struct popup_events {
    int32_t x, y, width, height;
    unsigned int configure;
    unsigned int repositioned;
    uint32_t reposition_token;
};

static void on_popup_configure(void *d, struct xdg_popup *p,
                               int32_t x, int32_t y, int32_t width, int32_t height) {
    (void)p;
    struct popup_events *e = d;
    e->x = x;
    e->y = y;
    e->width = width;
    e->height = height;
    e->configure++;
}

static void on_popup_done(void *d, struct xdg_popup *p) {
    (void)d;
    (void)p;
}

static void on_popup_repositioned(void *d, struct xdg_popup *p, uint32_t token) {
    (void)p;
    struct popup_events *e = d;
    e->repositioned++;
    e->reposition_token = token;
}

static const struct xdg_popup_listener popup_cb = {
    .configure = on_popup_configure,
    .popup_done = on_popup_done,
    .repositioned = on_popup_repositioned,
};

static void on_wm_base_ping(void *d, struct xdg_wm_base *base, uint32_t serial) {
    (void)d;
    xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener wm_base_cb = {
    .ping = on_wm_base_ping,
};

static int make_sized_buffer(struct wl_shm *shm, int w, int h, struct wl_buffer **buffer) {
    char name[] = "/treeland-layer-XXXXXX";
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return 0;
    shm_unlink(name);
    const int stride = w * 4;
    const int size = stride * h;
    if (ftruncate(fd, size) < 0) {
        close(fd);
        return 0;
    }
    void *p = mmap(NULL, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        close(fd);
        return 0;
    }
    memset(p, 0xff, (size_t)size);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    *buffer = pool ? wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888) : NULL;
    if (pool)
        wl_shm_pool_destroy(pool);
    munmap(p, (size_t)size);
    close(fd);
    return *buffer != NULL;
}

static int make_buffer(struct wl_shm *shm, struct wl_buffer **buffer) {
    return make_sized_buffer(shm, 1920, 40, buffer);
}

static int test_right_dock_submenu_flip(struct client_connection *c,
                                        struct wl_compositor *compositor,
                                        struct wl_shm *shm,
                                        struct wl_output *output,
                                        struct zwlr_layer_shell_v1 *shell) {
    int ok = 0;
    struct xdg_wm_base *wm_base = client_bind(c, "xdg_wm_base", &xdg_wm_base_interface, 3);
    struct wl_surface *dock_surface = NULL;
    struct zwlr_layer_surface_v1 *dock_layer = NULL;
    struct wl_buffer *dock_buffer = NULL;
    struct wl_surface *parent_surface = NULL;
    struct xdg_surface *parent_xdg = NULL;
    struct xdg_popup *parent_popup = NULL;
    struct wl_buffer *parent_buffer = NULL;
    struct wl_surface *child_surface = NULL;
    struct xdg_surface *child_xdg = NULL;
    struct xdg_popup *child_popup = NULL;
    struct wl_buffer *child_buffer = NULL;
    struct xdg_positioner *pos1 = NULL;
    struct xdg_positioner *pos2 = NULL;
    struct xdg_positioner *pos3 = NULL;
    struct events dock_ev = {0};
    struct xdg_surface_events parent_xdg_ev = {0};
    struct popup_events parent_pop_ev = {0};
    struct xdg_surface_events child_xdg_ev = {0};
    struct popup_events child_pop_ev = {0};
    struct layer_shell_popup_state ps = {0};

    if (!wm_base) {
        TEST_ERROR("right-dock-submenu: missing xdg_wm_base v3\n");
        goto cleanup;
    }
    xdg_wm_base_add_listener(wm_base, &wm_base_cb, NULL);

    // 1. Right-anchored dock layer surface (60px wide, full height).
    dock_surface = wl_compositor_create_surface(compositor);
    dock_layer = dock_surface
        ? zwlr_layer_shell_v1_get_layer_surface(shell, dock_surface, output,
                                                ZWLR_LAYER_SHELL_V1_LAYER_TOP,
                                                "protocol-test-right-dock")
        : NULL;
    if (!dock_layer)
        goto cleanup;
    zwlr_layer_surface_v1_add_listener(dock_layer, &listener, &dock_ev);
    zwlr_layer_surface_v1_set_size(dock_layer, 60, 0);
    zwlr_layer_surface_v1_set_anchor(dock_layer,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT
                                         | ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
                                         | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    zwlr_layer_surface_v1_set_exclusive_zone(dock_layer, 60);
    wl_surface_commit(dock_surface);
    if (wl_display_roundtrip(c->display) < 0 || !dock_ev.configure || !dock_ev.width || !dock_ev.height)
        goto cleanup;
    zwlr_layer_surface_v1_ack_configure(dock_layer, dock_ev.serial);
    if (!make_sized_buffer(shm, (int)dock_ev.width, (int)dock_ev.height, &dock_buffer))
        goto cleanup;
    wl_surface_attach(dock_surface, dock_buffer, 0, 0);
    wl_surface_damage(dock_surface, 0, 0, (int)dock_ev.width, (int)dock_ev.height);
    wl_surface_commit(dock_surface);
    if (wl_display_roundtrip(c->display) < 0)
        goto cleanup;

    // 2. Parent menu attached to the right dock, placed on the left of the dock.
    pos1 = xdg_wm_base_create_positioner(wm_base);
    if (!pos1)
        goto cleanup;
    xdg_positioner_set_size(pos1, 200, 300);
    xdg_positioner_set_anchor_rect(pos1, 0, 100, 60, 40);
    xdg_positioner_set_anchor(pos1, XDG_POSITIONER_ANCHOR_TOP_LEFT);
    xdg_positioner_set_gravity(pos1, XDG_POSITIONER_GRAVITY_BOTTOM_LEFT);
    xdg_positioner_set_constraint_adjustment(
        pos1,
        XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);

    parent_surface = wl_compositor_create_surface(compositor);
    parent_xdg = parent_surface ? xdg_wm_base_get_xdg_surface(wm_base, parent_surface) : NULL;
    parent_popup = parent_xdg ? xdg_surface_get_popup(parent_xdg, NULL, pos1) : NULL;
    if (!parent_popup)
        goto cleanup;
    xdg_surface_add_listener(parent_xdg, &xdg_surface_cb, &parent_xdg_ev);
    xdg_popup_add_listener(parent_popup, &popup_cb, &parent_pop_ev);
    zwlr_layer_surface_v1_get_popup(dock_layer, parent_popup);
    wl_surface_commit(parent_surface);
    if (wl_display_roundtrip(c->display) < 0 || !parent_xdg_ev.configure || !parent_pop_ev.configure)
        goto cleanup;
    if (parent_pop_ev.x != -200 || parent_pop_ev.y != 100) {
        TEST_ERROR("right-dock-submenu: unexpected parent popup configure (%d,%d)\n",
                parent_pop_ev.x, parent_pop_ev.y);
        goto cleanup;
    }
    xdg_surface_ack_configure(parent_xdg, parent_xdg_ev.serial);
    if (!make_sized_buffer(shm, 200, 300, &parent_buffer))
        goto cleanup;
    wl_surface_attach(parent_surface, parent_buffer, 0, 0);
    wl_surface_damage(parent_surface, 0, 0, 200, 300);
    wl_surface_commit(parent_surface);
    if (wl_display_roundtrip(c->display) < 0)
        goto cleanup;

    // 3. Submenu anchored to the right side of the parent menu with FLIP_X.
    // Because the parent menu sits beside the right dock, placing the 200px
    // submenu on the right overflows the output; the compositor must flip it to
    // the left of the parent menu (x == -200) instead of clamping it on top.
    pos2 = xdg_wm_base_create_positioner(wm_base);
    if (!pos2)
        goto cleanup;
    xdg_positioner_set_size(pos2, 200, 150);
    xdg_positioner_set_anchor_rect(pos2, 0, 20, 200, 30);
    xdg_positioner_set_anchor(pos2, XDG_POSITIONER_ANCHOR_TOP_RIGHT);
    xdg_positioner_set_gravity(pos2, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(
        pos2,
        XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);

    child_surface = wl_compositor_create_surface(compositor);
    child_xdg = child_surface ? xdg_wm_base_get_xdg_surface(wm_base, child_surface) : NULL;
    child_popup = child_xdg ? xdg_surface_get_popup(child_xdg, parent_xdg, pos2) : NULL;
    if (!child_popup)
        goto cleanup;
    xdg_surface_add_listener(child_xdg, &xdg_surface_cb, &child_xdg_ev);
    xdg_popup_add_listener(child_popup, &popup_cb, &child_pop_ev);
    wl_surface_commit(child_surface);
    if (wl_display_roundtrip(c->display) < 0 || !child_xdg_ev.configure || !child_pop_ev.configure)
        goto cleanup;
    if (child_pop_ev.x != -200 || child_pop_ev.y != 20) {
        TEST_ERROR("right-dock-submenu: submenu was not flipped to left: configure=(%d,%d)\n",
                child_pop_ev.x, child_pop_ev.y);
        goto cleanup;
    }
    xdg_surface_ack_configure(child_xdg, child_xdg_ev.serial);
    if (!make_sized_buffer(shm, 200, 150, &child_buffer))
        goto cleanup;
    wl_surface_attach(child_surface, child_buffer, 0, 0);
    wl_surface_damage(child_surface, 0, 0, 200, 150);
    wl_surface_commit(child_surface);
    if (wl_display_roundtrip(c->display) < 0)
        goto cleanup;

    if (!invoke_on_server_thread(layer_shell_read_popup_state, &ps) || !ps.ready || !ps.child_ready
        || ps.child_x < ps.output_x
        || ps.child_x + ps.child_w > ps.output_x + ps.output_w
        || ps.child_x + ps.child_w > ps.parent_x
        || ps.child_y != ps.parent_y + 20) {
        TEST_ERROR(
                "right-dock-submenu: server geometry overlap/out-of-bounds: "
                "ready=%d out=(%d,%d %dx%d) layer=(%d,%d %dx%d) parent=(%d,%d %dx%d) child=(%d,%d %dx%d)\n",
                ps.ready, ps.output_x, ps.output_y, ps.output_w, ps.output_h,
                ps.layer_x, ps.layer_y, ps.layer_w, ps.layer_h,
                ps.parent_x, ps.parent_y, ps.parent_w, ps.parent_h,
                ps.child_x, ps.child_y, ps.child_w, ps.child_h);
        goto cleanup;
    }

    // 4. Repositioning the submenu to another parent menu item with FLIP_X must
    // re-run unconstraining and keep it flipped to the left of the parent.
    pos3 = xdg_wm_base_create_positioner(wm_base);
    if (!pos3)
        goto cleanup;
    xdg_positioner_set_size(pos3, 200, 150);
    xdg_positioner_set_anchor_rect(pos3, 0, 60, 200, 30);
    xdg_positioner_set_anchor(pos3, XDG_POSITIONER_ANCHOR_TOP_RIGHT);
    xdg_positioner_set_gravity(pos3, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(
        pos3,
        XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
    const unsigned int prev_cfg = child_pop_ev.configure;
    xdg_popup_reposition(child_popup, pos3, 42);
    if (wl_display_roundtrip(c->display) < 0
        || child_pop_ev.repositioned != 1 || child_pop_ev.reposition_token != 42
        || child_pop_ev.configure <= prev_cfg
        || child_pop_ev.x != -200 || child_pop_ev.y != 60) {
        TEST_ERROR(
                "right-dock-submenu: reposition failed: repos=%u token=%u cfg=(%d,%d)\n",
                child_pop_ev.repositioned, child_pop_ev.reposition_token,
                child_pop_ev.x, child_pop_ev.y);
        goto cleanup;
    }
    xdg_surface_ack_configure(child_xdg, child_xdg_ev.serial);
    wl_surface_commit(child_surface);
    if (wl_display_roundtrip(c->display) < 0)
        goto cleanup;
    if (!invoke_on_server_thread(layer_shell_read_popup_state, &ps) || !ps.ready || !ps.child_ready
        || ps.child_x + ps.child_w > ps.parent_x
        || ps.child_y != ps.parent_y + 60) {
        TEST_ERROR(
                "right-dock-submenu: repositioned server geometry mismatch: parent=(%d,%d) child=(%d,%d %dx%d)\n",
                ps.parent_x, ps.parent_y, ps.child_x, ps.child_y, ps.child_w, ps.child_h);
        goto cleanup;
    }

    ok = 1;

cleanup:
    if (pos3)
        xdg_positioner_destroy(pos3);
    if (pos2)
        xdg_positioner_destroy(pos2);
    if (pos1)
        xdg_positioner_destroy(pos1);
    if (child_popup)
        xdg_popup_destroy(child_popup);
    if (child_xdg)
        xdg_surface_destroy(child_xdg);
    if (child_buffer)
        wl_buffer_destroy(child_buffer);
    if (child_surface)
        wl_surface_destroy(child_surface);
    if (parent_popup)
        xdg_popup_destroy(parent_popup);
    if (parent_xdg)
        xdg_surface_destroy(parent_xdg);
    if (parent_buffer)
        wl_buffer_destroy(parent_buffer);
    if (parent_surface)
        wl_surface_destroy(parent_surface);
    if (dock_layer)
        zwlr_layer_surface_v1_destroy(dock_layer);
    if (dock_buffer)
        wl_buffer_destroy(dock_buffer);
    if (dock_surface)
        wl_surface_destroy(dock_surface);
    if (wm_base)
        xdg_wm_base_destroy(wm_base);
    (void)wl_display_roundtrip(c->display);
    return ok;
}

static int test_bottom_dock_popup_flip_y(struct client_connection *c,
                                         struct wl_compositor *compositor,
                                         struct wl_shm *shm,
                                         struct wl_output *output,
                                         struct zwlr_layer_shell_v1 *shell) {
    int ok = 0;
    struct xdg_wm_base *wm_base = client_bind(c, "xdg_wm_base", &xdg_wm_base_interface, 3);
    struct wl_surface *dock_surface = NULL;
    struct zwlr_layer_surface_v1 *dock_layer = NULL;
    struct wl_buffer *dock_buffer = NULL;
    struct wl_surface *popup_surface = NULL;
    struct xdg_surface *popup_xdg = NULL;
    struct xdg_popup *popup = NULL;
    struct wl_buffer *popup_buffer = NULL;
    struct xdg_positioner *pos1 = NULL;
    struct xdg_positioner *pos2 = NULL;
    struct events dock_ev = {0};
    struct xdg_surface_events popup_xdg_ev = {0};
    struct popup_events pop_ev = {0};
    struct layer_shell_popup_state ps = {0};

    if (!wm_base) {
        TEST_ERROR("bottom-dock-flip-y: missing xdg_wm_base v3\n");
        goto cleanup;
    }
    xdg_wm_base_add_listener(wm_base, &wm_base_cb, NULL);

    // 1. Bottom-anchored dock layer surface (full width, 60px tall).
    dock_surface = wl_compositor_create_surface(compositor);
    dock_layer = dock_surface
        ? zwlr_layer_shell_v1_get_layer_surface(shell, dock_surface, output,
                                                ZWLR_LAYER_SHELL_V1_LAYER_TOP,
                                                "protocol-test-bottom-dock")
        : NULL;
    if (!dock_layer)
        goto cleanup;
    zwlr_layer_surface_v1_add_listener(dock_layer, &listener, &dock_ev);
    zwlr_layer_surface_v1_set_size(dock_layer, 0, 60);
    zwlr_layer_surface_v1_set_anchor(dock_layer,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
                                         | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT
                                         | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(dock_layer, 60);
    wl_surface_commit(dock_surface);
    if (wl_display_roundtrip(c->display) < 0 || !dock_ev.configure || !dock_ev.width || !dock_ev.height)
        goto cleanup;
    zwlr_layer_surface_v1_ack_configure(dock_layer, dock_ev.serial);
    if (!make_sized_buffer(shm, (int)dock_ev.width, (int)dock_ev.height, &dock_buffer))
        goto cleanup;
    wl_surface_attach(dock_surface, dock_buffer, 0, 0);
    wl_surface_damage(dock_surface, 0, 0, (int)dock_ev.width, (int)dock_ev.height);
    wl_surface_commit(dock_surface);
    if (wl_display_roundtrip(c->display) < 0)
        goto cleanup;

    // 2. Context menu popup anchored at a 1x1 cursor point (300, 12) inside the
    // bottom dock with FLIP_Y and a non-zero CSD window geometry offset (16, 16).
    // Extending downward overflows the output bottom, so wlroots must flip it
    // upward to y == 12 + 1 - 240 == -227 (bottom at cursor y + 1, not glued to
    // the screen bottom), and the compositor must not add an extra +16 CSD offset.
    pos1 = xdg_wm_base_create_positioner(wm_base);
    if (!pos1)
        goto cleanup;
    xdg_positioner_set_size(pos1, 200, 240);
    xdg_positioner_set_anchor_rect(pos1, 300, 12, 1, 1);
    xdg_positioner_set_anchor(pos1, XDG_POSITIONER_ANCHOR_TOP_LEFT);
    xdg_positioner_set_gravity(pos1, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(
        pos1,
        XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);

    popup_surface = wl_compositor_create_surface(compositor);
    popup_xdg = popup_surface ? xdg_wm_base_get_xdg_surface(wm_base, popup_surface) : NULL;
    popup = popup_xdg ? xdg_surface_get_popup(popup_xdg, NULL, pos1) : NULL;
    if (!popup)
        goto cleanup;
    xdg_surface_add_listener(popup_xdg, &xdg_surface_cb, &popup_xdg_ev);
    xdg_popup_add_listener(popup, &popup_cb, &pop_ev);
    zwlr_layer_surface_v1_get_popup(dock_layer, popup);
    wl_surface_commit(popup_surface);
    if (wl_display_roundtrip(c->display) < 0 || !popup_xdg_ev.configure || !pop_ev.configure)
        goto cleanup;
    if (pop_ev.x != 300 || pop_ev.y != -227) {
        TEST_ERROR("bottom-dock-flip-y: expected flipped configure (300,-227), got (%d,%d)\n",
                   pop_ev.x, pop_ev.y);
        goto cleanup;
    }
    xdg_surface_ack_configure(popup_xdg, popup_xdg_ev.serial);
    if (!make_sized_buffer(shm, 232, 272, &popup_buffer))
        goto cleanup;
    xdg_surface_set_window_geometry(popup_xdg, 16, 16, 200, 240);
    wl_surface_attach(popup_surface, popup_buffer, 0, 0);
    wl_surface_damage(popup_surface, 0, 0, 232, 272);
    wl_surface_commit(popup_surface);
    if (wl_display_roundtrip(c->display) < 0)
        goto cleanup;

    if (!invoke_on_server_thread(layer_shell_read_popup_state, &ps) || !ps.ready
        || ps.parent_x != ps.layer_x + 300
        || ps.parent_y != ps.layer_y - 227
        || ps.parent_y + ps.parent_h != ps.layer_y + 13
        || ps.parent_y + ps.parent_h >= ps.output_y + ps.output_h) {
        TEST_ERROR("bottom-dock-flip-y: unexpected server geometry: "
                   "ready=%d out=(%d,%d %dx%d) layer=(%d,%d %dx%d) popup=(%d,%d %dx%d)\n",
                   ps.ready, ps.output_x, ps.output_y, ps.output_w, ps.output_h,
                   ps.layer_x, ps.layer_y, ps.layer_w, ps.layer_h,
                   ps.parent_x, ps.parent_y, ps.parent_w, ps.parent_h);
        goto cleanup;
    }

    // 3. Reposition to a lower cursor point (300, 42) inside the dock; the
    // flipped popup must follow the new cursor Y (y == 42 + 1 - 240 == -197).
    pos2 = xdg_wm_base_create_positioner(wm_base);
    if (!pos2)
        goto cleanup;
    xdg_positioner_set_size(pos2, 200, 240);
    xdg_positioner_set_anchor_rect(pos2, 300, 42, 1, 1);
    xdg_positioner_set_anchor(pos2, XDG_POSITIONER_ANCHOR_TOP_LEFT);
    xdg_positioner_set_gravity(pos2, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    xdg_positioner_set_constraint_adjustment(
        pos2,
        XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y
            | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
    const unsigned int prev_cfg = pop_ev.configure;
    xdg_popup_reposition(popup, pos2, 77);
    if (wl_display_roundtrip(c->display) < 0
        || pop_ev.repositioned != 1 || pop_ev.reposition_token != 77
        || pop_ev.configure <= prev_cfg
        || pop_ev.x != 300 || pop_ev.y != -197) {
        TEST_ERROR("bottom-dock-flip-y: reposition failed: repos=%u token=%u cfg=(%d,%d)\n",
                   pop_ev.repositioned, pop_ev.reposition_token, pop_ev.x, pop_ev.y);
        goto cleanup;
    }
    xdg_surface_ack_configure(popup_xdg, popup_xdg_ev.serial);
    wl_surface_commit(popup_surface);
    if (wl_display_roundtrip(c->display) < 0)
        goto cleanup;
    if (!invoke_on_server_thread(layer_shell_read_popup_state, &ps) || !ps.ready
        || ps.parent_x != ps.layer_x + 300
        || ps.parent_y != ps.layer_y - 197
        || ps.parent_y + ps.parent_h != ps.layer_y + 43) {
        TEST_ERROR("bottom-dock-flip-y: repositioned server geometry mismatch: "
                   "layer=(%d,%d) popup=(%d,%d %dx%d)\n",
                   ps.layer_x, ps.layer_y, ps.parent_x, ps.parent_y, ps.parent_w, ps.parent_h);
        goto cleanup;
    }

    ok = 1;

cleanup:
    if (pos2)
        xdg_positioner_destroy(pos2);
    if (pos1)
        xdg_positioner_destroy(pos1);
    if (popup)
        xdg_popup_destroy(popup);
    if (popup_xdg)
        xdg_surface_destroy(popup_xdg);
    if (popup_buffer)
        wl_buffer_destroy(popup_buffer);
    if (popup_surface)
        wl_surface_destroy(popup_surface);
    if (dock_layer)
        zwlr_layer_surface_v1_destroy(dock_layer);
    if (dock_buffer)
        wl_buffer_destroy(dock_buffer);
    if (dock_surface)
        wl_surface_destroy(dock_surface);
    if (wm_base)
        xdg_wm_base_destroy(wm_base);
    (void)wl_display_roundtrip(c->display);
    return ok;
}
struct p4_panel {
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer;
    struct wl_buffer *buffer;
    struct events ev;
};

static int p4_create_panel(struct client_connection *c,
                           struct wl_compositor *compositor,
                           struct wl_shm *shm,
                           struct wl_output *output,
                           struct zwlr_layer_shell_v1 *shell,
                           uint32_t layer_type,
                           const char *scope,
                           uint32_t anchor,
                           int w,
                           int h,
                           int ez,
                           struct p4_panel *out) {
    memset(out, 0, sizeof(*out));
    out->surface = wl_compositor_create_surface(compositor);
    out->layer = out->surface
        ? zwlr_layer_shell_v1_get_layer_surface(shell, out->surface, output, layer_type, scope)
        : NULL;
    if (!out->layer)
        return 0;
    zwlr_layer_surface_v1_add_listener(out->layer, &listener, &out->ev);
    zwlr_layer_surface_v1_set_anchor(out->layer, anchor);
    zwlr_layer_surface_v1_set_size(out->layer, (uint32_t)w, (uint32_t)h);
    zwlr_layer_surface_v1_set_exclusive_zone(out->layer, ez);
    wl_surface_commit(out->surface);
    if (wl_display_roundtrip(c->display) < 0 || !out->ev.configure || !out->ev.serial)
        return 0;
    zwlr_layer_surface_v1_ack_configure(out->layer, out->ev.serial);
    int buf_w = out->ev.width > 0 ? (int)out->ev.width : (w > 0 ? w : 64);
    int buf_h = out->ev.height > 0 ? (int)out->ev.height : (h > 0 ? h : 64);
    if (!make_sized_buffer(shm, buf_w, buf_h, &out->buffer))
        return 0;
    wl_surface_attach(out->surface, out->buffer, 0, 0);
    wl_surface_damage(out->surface, 0, 0, buf_w, buf_h);
    wl_surface_commit(out->surface);
    return wl_display_roundtrip(c->display) >= 0;
}

static void p4_destroy_panel(struct p4_panel *p) {
    if (p->layer) zwlr_layer_surface_v1_destroy(p->layer);
    if (p->buffer) wl_buffer_destroy(p->buffer);
    if (p->surface) wl_surface_destroy(p->surface);
    memset(p, 0, sizeof(*p));
}

static int p4_query_panel(const char *scope, struct layer_shell_panel_query *q) {
    memset(q, 0, sizeof(*q));
    strncpy(q->scope, scope, sizeof(q->scope) - 1);
    return invoke_on_server_thread(layer_shell_read_panel_state, q) != 0;
}

static int test_p4_deterministic_arrange(struct client_connection *c,
                                         struct wl_compositor *compositor,
                                         struct wl_shm *shm,
                                         struct wl_output *output,
                                         struct zwlr_layer_shell_v1 *shell) {
    int ok = 0;
    struct p4_panel p1 = {0}, p2 = {0}, p3 = {0};
    struct wl_surface *uninit_surf = NULL;
    struct zwlr_layer_surface_v1 *uninit_layer = NULL;
    struct events uninit_ev = {0};
    struct layer_shell_panel_query q_full1 = {0}, q_narrow1 = {0};
    struct layer_shell_panel_query q_full2 = {0}, q_narrow2 = {0};
    struct layer_shell_panel_query q_ov = {0}, q_top = {0}, q_bot = {0};

    const uint32_t full_top = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
        | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
    const uint32_t narrow_left = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT
        | ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;

    // Case 1a: narrow first, then full-width (both protocol layer TOP).
    if (!p4_create_panel(c, compositor, shm, output, shell,
                         ZWLR_LAYER_SHELL_V1_LAYER_TOP, "p4-narrow",
                         narrow_left, 60, 0, 60, &p1)
        || !p4_create_panel(c, compositor, shm, output, shell,
                            ZWLR_LAYER_SHELL_V1_LAYER_TOP, "p4-full",
                            full_top, 0, 50, 50, &p2)) {
        fprintf(stderr, "p4-arrange: case 1a create failed\n");
        goto cleanup;
    }
    if (!p4_query_panel("p4-full", &q_full1) || !q_full1.found
        || !p4_query_panel("p4-narrow", &q_narrow1) || !q_narrow1.found) {
        fprintf(stderr, "p4-arrange: case 1a query failed\n");
        goto cleanup;
    }
    p4_destroy_panel(&p1);
    p4_destroy_panel(&p2);
    if (wl_display_roundtrip(c->display) < 0)
        goto cleanup;

    // Case 1b: reversed order (full-width first, then narrow).
    if (!p4_create_panel(c, compositor, shm, output, shell,
                         ZWLR_LAYER_SHELL_V1_LAYER_TOP, "p4-full",
                         full_top, 0, 50, 50, &p1)
        || !p4_create_panel(c, compositor, shm, output, shell,
                            ZWLR_LAYER_SHELL_V1_LAYER_TOP, "p4-narrow",
                            narrow_left, 60, 0, 60, &p2)) {
        fprintf(stderr, "p4-arrange: case 1b create failed\n");
        goto cleanup;
    }
    if (!p4_query_panel("p4-full", &q_full2) || !q_full2.found
        || !p4_query_panel("p4-narrow", &q_narrow2) || !q_narrow2.found) {
        fprintf(stderr, "p4-arrange: case 1b query failed\n");
        goto cleanup;
    }
    p4_destroy_panel(&p1);
    p4_destroy_panel(&p2);
    if (wl_display_roundtrip(c->display) < 0)
        goto cleanup;

    if (q_full1.x != 0 || q_full1.y != 0 || q_full1.w != q_full1.output_w || q_full1.h != 50
        || q_narrow1.x != 0 || q_narrow1.y != 50 || q_narrow1.h != q_narrow1.output_h - 50
        || q_full1.x != q_full2.x || q_full1.y != q_full2.y
        || q_full1.w != q_full2.w || q_full1.h != q_full2.h
        || q_narrow1.x != q_narrow2.x || q_narrow1.y != q_narrow2.y
        || q_narrow1.w != q_narrow2.w || q_narrow1.h != q_narrow2.h
        || q_full1.ez_top != 50 || q_full1.ez_left != 60
        || q_full2.ez_top != 50 || q_full2.ez_left != 60) {
        fprintf(stderr,
                "p4-arrange case 1 mismatch: "
                "full1=(%d,%d %dx%d ez=%d,%d) full2=(%d,%d %dx%d ez=%d,%d) "
                "narrow1=(%d,%d %dx%d) narrow2=(%d,%d %dx%d) out=%dx%d\n",
                q_full1.x, q_full1.y, q_full1.w, q_full1.h, q_full1.ez_top, q_full1.ez_left,
                q_full2.x, q_full2.y, q_full2.w, q_full2.h, q_full2.ez_top, q_full2.ez_left,
                q_narrow1.x, q_narrow1.y, q_narrow1.w, q_narrow1.h,
                q_narrow2.x, q_narrow2.y, q_narrow2.w, q_narrow2.h,
                q_full1.output_w, q_full1.output_h);
        goto cleanup;
    }

    // Case 2: multi-protocol-layer exclusive order (mapped Bottom -> Top -> Overlay)
    // plus an uninitialized surface that must not affect exclusive zone.
    uninit_surf = wl_compositor_create_surface(compositor);
    uninit_layer = uninit_surf
        ? zwlr_layer_shell_v1_get_layer_surface(shell, uninit_surf, output,
                                                ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "p4-uninit")
        : NULL;
    if (!uninit_layer)
        goto cleanup;
    zwlr_layer_surface_v1_add_listener(uninit_layer, &listener, &uninit_ev);
    zwlr_layer_surface_v1_set_anchor(uninit_layer, full_top);
    zwlr_layer_surface_v1_set_size(uninit_layer, 0, 99);
    zwlr_layer_surface_v1_set_exclusive_zone(uninit_layer, 99);
    // Intentionally do not commit a buffer so initialized remains false.

    if (!p4_create_panel(c, compositor, shm, output, shell,
                         ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "p4-bottom",
                         full_top, 0, 20, 20, &p1)
        || !p4_create_panel(c, compositor, shm, output, shell,
                            ZWLR_LAYER_SHELL_V1_LAYER_TOP, "p4-top-left",
                            narrow_left, 40, 0, 40, &p2)
        || !p4_create_panel(c, compositor, shm, output, shell,
                            ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "p4-overlay",
                            full_top, 0, 30, 30, &p3)) {
        fprintf(stderr, "p4-arrange: case 2 create failed\n");
        goto cleanup;
    }
    if (!p4_query_panel("p4-overlay", &q_ov) || !q_ov.found
        || !p4_query_panel("p4-top-left", &q_top) || !q_top.found
        || !p4_query_panel("p4-bottom", &q_bot) || !q_bot.found) {
        fprintf(stderr, "p4-arrange: case 2 query failed\n");
        goto cleanup;
    }

    if (q_ov.y != 0 || q_ov.w != q_ov.output_w || q_ov.h != 30
        || q_top.x != 0 || q_top.y != 30
        || q_bot.x != 40 || q_bot.y != 30 || q_bot.w != q_bot.output_w - 40 || q_bot.h != 20
        || q_ov.ez_top != 50 || q_ov.ez_left != 40) {
        fprintf(stderr,
                "p4-arrange case 2 mismatch: ov=(%d,%d %dx%d) top=(%d,%d %dx%d) "
                "bot=(%d,%d %dx%d) ez=(top=%d left=%d) out=%dx%d\n",
                q_ov.x, q_ov.y, q_ov.w, q_ov.h,
                q_top.x, q_top.y, q_top.w, q_top.h,
                q_bot.x, q_bot.y, q_bot.w, q_bot.h,
                q_ov.ez_top, q_ov.ez_left, q_ov.output_w, q_ov.output_h);
        goto cleanup;
    }

    ok = 1;

cleanup:
    p4_destroy_panel(&p3);
    p4_destroy_panel(&p2);
    p4_destroy_panel(&p1);
    if (uninit_layer) zwlr_layer_surface_v1_destroy(uninit_layer);
    if (uninit_surf) wl_surface_destroy(uninit_surf);
    wl_display_roundtrip(c->display);
    return ok;
}

int protocol_test_run(const char *socket) {
    struct client_connection c; struct wl_surface *surface=NULL; struct wl_buffer *buffer=NULL; unsigned int stage = 0; if(!client_connect(&c,socket))return 1;
    struct wl_compositor *compositor=client_bind(&c,"wl_compositor",&wl_compositor_interface,1); struct wl_shm *shm=client_bind(&c,"wl_shm",&wl_shm_interface,1); struct wl_output *output=client_bind(&c,"wl_output",&wl_output_interface,1); struct zwlr_layer_shell_v1 *shell=client_bind(&c,"zwlr_layer_shell_v1",&zwlr_layer_shell_v1_interface,5);
    if (!compositor || !shm || !output || !shell)
        goto fail;

    stage = 1;
    if (!test_p4_deterministic_arrange(&c, compositor, shm, output, shell))
        goto fail;
    surface = wl_compositor_create_surface(compositor);
    if (!surface)
        goto fail;
    struct zwlr_layer_surface_v1 *layer=zwlr_layer_shell_v1_get_layer_surface(shell,surface,output,ZWLR_LAYER_SHELL_V1_LAYER_TOP,"protocol-test"); struct events e={0}; if(!layer)goto fail; zwlr_layer_surface_v1_add_listener(layer,&listener,&e);
    zwlr_layer_surface_v1_set_size(layer,1920,40); zwlr_layer_surface_v1_set_anchor(layer,ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP|ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT|ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT); zwlr_layer_surface_v1_set_exclusive_zone(layer,40); zwlr_layer_surface_v1_set_margin(layer,2,0,0,0); zwlr_layer_surface_v1_set_keyboard_interactivity(layer,ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE); zwlr_layer_surface_v1_set_exclusive_edge(layer,ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP); wl_surface_commit(surface);
    // A layer arrange can legitimately issue a replacement configure before
    // the client processes the first one. Acknowledge the newest serial.
    stage = 2; if(wl_display_roundtrip(c.display)<0||!e.configure||!e.serial)goto fail_layer; zwlr_layer_surface_v1_ack_configure(layer,e.serial); if(!make_buffer(shm,&buffer))goto fail_layer; wl_surface_attach(surface,buffer,0,0); wl_surface_damage(surface,0,0,1920,40); wl_surface_commit(surface); stage = 3; if(wl_display_roundtrip(c.display)<0)goto fail_layer;
    struct layer_shell_server_state state={0}; stage = 4; if(!invoke_on_server_thread(layer_shell_read_state,&state)||!state.wrapper||!state.container||state.layer!=ZWLR_LAYER_SHELL_V1_LAYER_TOP||state.anchor!=(ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP|ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT|ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT)||state.exclusive_zone!=40||state.top_margin!=2||!state.keyboard_exclusive||!state.focused||!state.on_primary)goto fail_layer;
    zwlr_layer_surface_v1_set_layer(layer,ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY); wl_surface_commit(surface); stage = 5; if(wl_display_roundtrip(c.display)<0||!invoke_on_server_thread(layer_shell_read_state,&state)||state.layer!=ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY)goto fail_layer;

    stage = 51;
    if (!test_right_dock_submenu_flip(&c, compositor, shm, output, shell))
        goto fail_layer;

    stage = 52;
    if (!test_bottom_dock_popup_flip_y(&c, compositor, shm, output, shell))
        goto fail_layer;

    // A layer surface created without an output keeps WLayerSurface::output() == NULL,
    // which is the condition RootSurfaceContainer::removeOutput() uses to re-home
    // (or, without a remaining output, close) the surface.
    stage = 6;
    struct wl_surface *floatingSurface = wl_compositor_create_surface(compositor);
    struct zwlr_layer_surface_v1 *floating = floatingSurface ? zwlr_layer_shell_v1_get_layer_surface(shell, floatingSurface, NULL, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "protocol-test-floating") : NULL;
    struct wl_buffer *floatingBuffer = NULL;
    struct events ef = {0};
    struct layer_shell_output_removal_state removal = {0};
    if (!floating)
        goto fail_removal;
    zwlr_layer_surface_v1_add_listener(floating, &listener, &ef);
    zwlr_layer_surface_v1_set_size(floating, 1920, 40);
    wl_surface_commit(floatingSurface);
    stage = 7;
    if (wl_display_roundtrip(c.display) < 0 || !ef.configure || !ef.serial)
        goto fail_removal;
    zwlr_layer_surface_v1_ack_configure(floating, ef.serial);
    if (!make_buffer(shm, &floatingBuffer))
        goto fail_removal;
    wl_surface_attach(floatingSurface, floatingBuffer, 0, 0);
    wl_surface_damage(floatingSurface, 0, 0, 1920, 40);
    wl_surface_commit(floatingSurface);
    stage = 8;
    if (wl_display_roundtrip(c.display) < 0)
        goto fail_removal;

    stage = 9;
    struct xdg_toplevel_client window = {0};
    if (!xdg_toplevel_client_create_with_solid_buffer(&c, &window, 200, 150, 0xff00ff00u))
        goto fail_removal;
    stage = 10;
    if (wl_display_roundtrip(c.display) < 0)
        goto fail_removal;
    struct layer_shell_window_state window_state = {0};
    if (!invoke_on_server_thread(layer_shell_read_window_state, &window_state)
        || !window_state.mapped || !window_state.owns_primary || !window_state.inside_own_output)
        goto fail_removal;

    // ShowDesktop must hide workspace windows while keeping layer-shell panels visible.
    stage = 100;
    struct layer_shell_show_desktop_state sd = {0};
    if (!invoke_on_server_thread(layer_shell_test_show_desktop, &sd)
        || !sd.ready || sd.layer_in_workspace_surfaces
        || !sd.layer_visible_before || !sd.layer_visible_during || !sd.layer_visible_after
        || !sd.window_visible_before || sd.window_visible_during || !sd.window_visible_after) {
        fprintf(stderr,
                "wlr-layer-shell show-desktop failure: ready=%d in_ws=%d "
                "layer=(%d,%d,%d) window=(%d,%d,%d)\n",
                sd.ready, sd.layer_in_workspace_surfaces,
                sd.layer_visible_before, sd.layer_visible_during, sd.layer_visible_after,
                sd.window_visible_before, sd.window_visible_during, sd.window_visible_after);
        goto fail_removal;
    }

    // CSD drag near top panel (40px) must clamp below the panel.
    stage = 101;
    struct layer_shell_exclusive_zone_state ez = {0};
    struct layer_shell_band_state band_after_rounds = {0};
    if (!invoke_on_server_thread(layer_shell_simulate_drag_near_top, &ez)
        || ez.output_top_exclusive != 40 || ez.normal_y < 40)
        goto fail_exclusive_zone;

    // Growing top exclusive zone (40 -> 100) must push the dragged window down.
    stage = 102;
    zwlr_layer_surface_v1_set_size(layer, 1920, 100);
    zwlr_layer_surface_v1_set_exclusive_zone(layer, 100);
    wl_surface_commit(surface);
    if (wl_display_roundtrip(c.display) < 0
        || !invoke_on_server_thread(layer_shell_read_exclusive_zone_state, &ez)
        || ez.output_top_exclusive != 100 || ez.valid_top != 100
        || ez.normal_y < 100)
        goto fail_exclusive_zone;

    // Corner anchor + v5 exclusive_edge(TOP) must reserve the top zone.
    stage = 103;
    zwlr_layer_surface_v1_set_anchor(layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
    zwlr_layer_surface_v1_set_exclusive_edge(layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
    zwlr_layer_surface_v1_set_size(layer, 800, 140);
    zwlr_layer_surface_v1_set_exclusive_zone(layer, 140);
    wl_surface_commit(surface);
    if (wl_display_roundtrip(c.display) < 0
        || !invoke_on_server_thread(layer_shell_read_exclusive_zone_state, &ez)
        || ez.output_top_exclusive != 140 || ez.valid_top != 140
        || ez.normal_y < 140)
        goto fail_exclusive_zone;

    // Remove the primary output while both layer surfaces and the window are
    // mapped, then keep removing outputs until none is left.
    stage = 11;
    if (!invoke_on_server_thread(layer_shell_remove_primary_output, &removal))
        goto fail_removal;
    stage = 12;
    if (wl_display_roundtrip(c.display) < 0)
        goto fail_removal;
    if (!removal.primary_before || removal.outputs_after != removal.outputs_before - 1
        || removal.primary_after != (removal.outputs_after > 0) || e.closed != 1)
        goto fail_removal;
    if (removal.outputs_before >= 2) {
        // Another screen is left: it becomes the new primary, the floating surface
        // moves there and the window follows it.
        if (ef.closed != 0 || !invoke_on_server_thread(layer_shell_read_window_state, &window_state)
            || !window_state.owns_output || !window_state.owns_primary
            || !window_state.inside_own_output)
            goto fail_removal;
    } else if (ef.closed != 1) {
        goto fail_removal;
    }

    stage = 13;
    for (int i = 0; i < 8 && removal.outputs_after > 0; i++) {
        if (!invoke_on_server_thread(layer_shell_remove_primary_output, &removal)
            || wl_display_roundtrip(c.display) < 0)
            goto fail_removal;
        // Invariant: as long as an output is left, it must be the primary.
        if (removal.primary_after != (removal.outputs_after > 0))
            goto fail_removal;
    }
    // No output left: the primary is cleared and the floating surface is closed
    // instead of being re-homed to a destroyed output.
    if (removal.primary_after || removal.outputs_after != 0 || ef.closed != 1)
        goto fail_removal;

    // The window outlives the output it used to live on. Its output link has to be
    // cleared when that Output object is deleted, not left dangling until the next
    // output update reads freed memory.
    stage = 14;
    if (!invoke_on_server_thread(layer_shell_read_window_state, &window_state)
        || !window_state.mapped || window_state.owns_output)
        goto fail_removal;

    // Plugging the screen back in re-runs output assignment for every surface; it
    // must pick up the new primary instead of dereferencing the removed output.
    stage = 15;
    if (!invoke_on_server_thread(layer_shell_add_output, &removal) || !removal.outputs_after
        || !removal.primary_after || wl_display_roundtrip(c.display) < 0)
        goto fail_removal;
    stage = 16;
    // The window is re-owned, not repositioned: adding an output only assigns
    // ownership, the geometry keeps whatever the removal left behind.
    if (!invoke_on_server_thread(layer_shell_read_window_state, &window_state)
        || !window_state.mapped || !window_state.owns_output || !window_state.owns_primary)
        goto fail_removal;

    // Repeated hotplug rounds: create a fresh layer surface on the new primary
    // (no explicit output), then remove/re-add outputs while it stays mapped.
    // Its LayerTop band and its single-output ownership must stay consistent.
    stage = 17;
    // Keep a second output present so a removal re-homes the surface instead of
    // closing it (closing is already covered above with the last output gone).
    if (!invoke_on_server_thread(layer_shell_add_output, &removal)
        || removal.outputs_after < 2 || wl_display_roundtrip(c.display) < 0)
        goto fail_removal;
    // Verify moveSurfacesToOutput() coalesces migrating multiple layer surfaces
    // into a single LayerShellArrangeCoordinator flush.
    {
        struct p4_panel migA = {0}, migB = {0};
        struct layer_shell_migration_state mig = {0};
        const uint32_t top_full = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
            | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
        const uint32_t bot_full = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
            | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
        if (!p4_create_panel(&c, compositor, shm, NULL, shell,
                             ZWLR_LAYER_SHELL_V1_LAYER_TOP, "p4-mig-a",
                             top_full, 0, 32, 32, &migA)
            || !p4_create_panel(&c, compositor, shm, NULL, shell,
                                ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "p4-mig-b",
                                bot_full, 0, 28, 28, &migB)) {
            p4_destroy_panel(&migB);
            p4_destroy_panel(&migA);
            goto fail_removal;
        }
        if (!invoke_on_server_thread(layer_shell_test_move_surfaces_coalesce, &mig)
            || !mig.ready || !mig.both_moved || mig.flush_delta != 1) {
            fprintf(stderr,
                    "p4-migration-coalesce failed: ready=%d moved=%d flush_delta=%llu\n",
                    mig.ready, mig.both_moved, mig.flush_delta);
            p4_destroy_panel(&migB);
            p4_destroy_panel(&migA);
            goto fail_removal;
        }
        p4_destroy_panel(&migB);
        p4_destroy_panel(&migA);
        if (wl_display_roundtrip(c.display) < 0)
            goto fail_removal;
    }
    struct wl_surface *roundSurface = wl_compositor_create_surface(compositor);
    struct zwlr_layer_surface_v1 *roundLayer = roundSurface
        ? zwlr_layer_shell_v1_get_layer_surface(shell, roundSurface, NULL,
                                                ZWLR_LAYER_SHELL_V1_LAYER_TOP,
                                                "protocol-test-hotplug") : NULL;
    struct wl_buffer *roundBuffer = NULL;
    struct events round_ev = {0};
    if (!roundLayer)
        goto fail_removal;
    zwlr_layer_surface_v1_add_listener(roundLayer, &listener, &round_ev);
    zwlr_layer_surface_v1_set_size(roundLayer, 1920, 40);
    wl_surface_commit(roundSurface);
    stage = 18;
    if (wl_display_roundtrip(c.display) < 0 || !round_ev.configure || !round_ev.serial)
        goto fail_removal;
    zwlr_layer_surface_v1_ack_configure(roundLayer, round_ev.serial);
    if (!make_buffer(shm, &roundBuffer))
        goto fail_removal;
    wl_surface_attach(roundSurface, roundBuffer, 0, 0);
    wl_surface_damage(roundSurface, 0, 0, 1920, 40);
    wl_surface_commit(roundSurface);
    if (wl_display_roundtrip(c.display) < 0)
        goto fail_removal;
    for (int round = 0; round < 3; ++round) {
        struct layer_shell_band_state band = {0};
        if (!invoke_on_server_thread(layer_shell_read_band_state, &band)
            || !band.wrapper_valid
            || band.layer_band != 900 /* StackingLayer::LayerTop */
            || !band.owns_primary || band.outputs_count != 1 || !band.outputs_consistent) {
            fprintf(stderr,
                    "wlr-layer-shell hotplug round %d: valid=%d band=%d owns_primary=%d "
                    "outputs=%d consistent=%d\n",
                    round, band.wrapper_valid, band.layer_band, band.owns_primary,
                    band.outputs_count, band.outputs_consistent);
            goto fail_removal;
        }
        if (!invoke_on_server_thread(layer_shell_remove_primary_output, &removal)
            || wl_display_roundtrip(c.display) < 0)
            goto fail_removal;
        if (removal.primary_after != (removal.outputs_after > 0))
            goto fail_removal;
        if (!invoke_on_server_thread(layer_shell_add_output, &removal)
            || !removal.outputs_after || !removal.primary_after
            || wl_display_roundtrip(c.display) < 0)
            goto fail_removal;
    }
    if (!invoke_on_server_thread(layer_shell_read_band_state, &band_after_rounds)
        || !band_after_rounds.wrapper_valid
        || band_after_rounds.layer_band != 900
        || !band_after_rounds.owns_primary
        || band_after_rounds.outputs_count != 1
        || !band_after_rounds.outputs_consistent)
        goto fail_removal;
    zwlr_layer_surface_v1_destroy(roundLayer);
    wl_buffer_destroy(roundBuffer);
    wl_surface_destroy(roundSurface);

    xdg_toplevel_client_destroy(&window); zwlr_layer_surface_v1_destroy(floating); zwlr_layer_surface_v1_destroy(layer); zwlr_layer_shell_v1_destroy(shell); wl_buffer_destroy(floatingBuffer); wl_buffer_destroy(buffer); wl_surface_destroy(floatingSurface); wl_surface_destroy(surface); wl_output_destroy(output); wl_shm_destroy(shm); wl_compositor_destroy(compositor); client_disconnect(&c); return 0;
fail_exclusive_zone: TEST_ERROR("wlr-layer-shell exclusive-zone failure at stage %u: top_exclusive=%d valid_top=%d normal_y=%d\n", stage, ez.output_top_exclusive, ez.valid_top, ez.normal_y);
fail_removal: TEST_ERROR("wlr-layer-shell output-removal failure at stage %u: primary=(before=%d after=%d) outputs=(before=%d after=%d) closed=(floating=%u explicit=%u) window=(mapped=%d owns-primary=%d owns-output=%d inside-own-output=%d)\n", stage, removal.primary_before, removal.primary_after, removal.outputs_before, removal.outputs_after, ef.closed, e.closed, window_state.mapped, window_state.owns_primary, window_state.owns_output, window_state.inside_own_output); if(window.toplevel)xdg_toplevel_client_destroy(&window); if(floating)zwlr_layer_surface_v1_destroy(floating); if(floatingBuffer)wl_buffer_destroy(floatingBuffer); if(floatingSurface)wl_surface_destroy(floatingSurface); zwlr_layer_surface_v1_destroy(layer); zwlr_layer_shell_v1_destroy(shell); wl_buffer_destroy(buffer); wl_surface_destroy(surface); wl_output_destroy(output); wl_shm_destroy(shm); wl_compositor_destroy(compositor); client_disconnect(&c); return 1;
fail_layer: TEST_ERROR("wlr-layer-shell failure at stage %u: configure=%u serial=%u size=%ux%u state=(wrapper=%d container=%d layer=%d anchor=%d exclusive-zone=%d top-margin=%d keyboard-exclusive=%d focused=%d)\n", stage, e.configure, e.serial, e.width, e.height, state.wrapper, state.container, state.layer, state.anchor, state.exclusive_zone, state.top_margin, state.keyboard_exclusive, state.focused); zwlr_layer_surface_v1_destroy(layer); if(buffer)wl_buffer_destroy(buffer); if(surface)wl_surface_destroy(surface); fail: if(stage < 2) TEST_ERROR("wlr-layer-shell failure at stage %u: missing required global or wl_surface\n", stage); if(shell)zwlr_layer_shell_v1_destroy(shell); if(output)wl_output_destroy(output); if(shm)wl_shm_destroy(shm); if(compositor)wl_compositor_destroy(compositor); client_disconnect(&c); return 1;
}
