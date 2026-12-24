// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct output_power_server_state {
    int output_count;
    int enabled;
    int active;
    int in_layout;
    int lit; /* enabled and at least one frame committed since enabling */
};

struct output_power_geometry {
    int valid;
    int x;
    int y;
    int width;
    int height;
};

struct output_power_point {
    int x;
    int y;
};

/*
 * Injects click_count pointer press/release pairs back-to-back on the
 * compositor thread, then records the output state as observed immediately
 * after the events were dispatched.
 */
struct output_power_click {
    uint32_t button;
    int click_count;
    int enabled_after;
    int active_after;
    int lit_after;
};

/* Defined in setup.cpp; all run on the compositor thread through
 * invoke_on_server_thread(). */
void output_power_read_server_state(void *data);
void output_power_wait_lit(void *data);
void output_power_read_geometry(void *data);
void output_power_warp_cursor(void *data);
void output_power_inject_click(void *data);

#ifdef __cplusplus
}
#endif
