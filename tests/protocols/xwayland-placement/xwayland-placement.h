// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#define XWAYLAND_PLACEMENT_DISPLAY_MAX 64

struct xwayland_placement_display {
    char name[XWAYLAND_PLACEMENT_DISPLAY_MAX];
    int ready;
};

struct xwayland_placement_state {
    unsigned int window;
    int wrapper_found;
    int titlebar_h;
    int placed_x;
    int placed_y;
    int placed_w;
    int placed_h;
    int valid_x;
    int valid_y;
    int valid_w;
    int valid_h;
};

#ifdef __cplusplus
extern "C" {
#endif

// Report the X11 display Xwayland listens on, so the client can open its own
// connection to it.
void xwayland_placement_query_display(void *data);
// Report where the compositor put the window, in output coordinates.
void xwayland_placement_query_surface(void *data);

#ifdef __cplusplus
}
#endif
