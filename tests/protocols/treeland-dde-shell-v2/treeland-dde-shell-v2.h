// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#ifndef DDE_SHELL_V2_TEST_H
#define DDE_SHELL_V2_TEST_H

#ifdef __cplusplus
extern "C" {
#endif

int protocol_test_run(const char *socket_name);

#include "client-connection.h"

#define TEST_MSG_MAX 256

struct dde_shell_surface_v2_state {
    int position_x;
    int position_y;
    int position_set;
    int cursor_x;
    int cursor_y;
    int cursor_set;
    int role_overlay;
    int role_normal;
    int wrapper_found;
    int wrapper_always_on_top;
    int wrapper_z;
    int skip_flags;
    int accept_keyboard_focus;
    int duplicate_errors;
};

// Placement of the mapped toplevel wrapped by the shell surface, in the same
// coordinate space as the output's valid area (origin-anchored in tests).
struct dde_shell_placement_v2_state {
    int wrapper_found;
    int placed_x;
    int placed_y;
    int placed_w;
    int placed_h;
    /* Height the compositor reserves above the client area for the titlebar. */
    int titlebar_h;
    int valid_x;
    int valid_y;
    int valid_w;
    int valid_h;
};

void dde_shell_v2_query_placement(void *data);

struct test_result {
    const char *name;
    int         failed;
    char        message[TEST_MSG_MAX];
};

struct test_ctx {
    struct client_connection connection;
    struct wl_display    *display;

    struct wl_compositor *compositor;
    struct wl_seat       *seat;
    struct wl_output     *output;

    struct treeland_dde_shell_manager_v2 *manager;
    struct treeland_dde_shell_surface_v2 *shell_surface;
    struct wl_surface                    *test_surface;

    struct test_result *results;
    int                 result_count;
    int                 result_cap;
};

void test_init(struct test_ctx *ctx);
void test_finish(struct test_ctx *ctx);
int  test_add(struct test_ctx *ctx, const char *name);
void test_fail(struct test_ctx *ctx, int idx, const char *fmt, ...);
void test_pass(struct test_ctx *ctx, int idx);

int test_print_results(struct test_ctx *ctx);
void test_cleanup(struct test_ctx *ctx);

#ifdef __cplusplus
}
#endif
#endif
