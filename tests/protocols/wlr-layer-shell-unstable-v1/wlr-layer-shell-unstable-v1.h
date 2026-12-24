// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once
struct layer_shell_server_state { int wrapper; int container; int layer; int anchor; int exclusive_zone; int top_margin; int keyboard_exclusive; int focused; int on_primary; };
struct layer_shell_output_removal_state { int primary_before; int primary_after; int outputs_before; int outputs_after; };
struct layer_shell_window_state { int mapped; int owns_primary; int owns_output; int inside_own_output; };
/* Layer-surface band and output state used after repeated hotplug rounds. */
struct layer_shell_band_state {
    int wrapper_valid;
    int layer_band;      /* StackingLayer value */
    int owns_primary;    /* ownsOutput() == root->primaryOutput() */
    int outputs_count;   /* outputs() size */
    int outputs_consistent; /* outputs() == {ownsOutput()->output()} */
};
struct layer_shell_exclusive_zone_state { int output_top_exclusive; int valid_top; int normal_y; };
struct layer_shell_popup_state {
    int ready;
    int child_ready;
    int output_x, output_y, output_w, output_h;
    int layer_x, layer_y, layer_w, layer_h;
    int parent_x, parent_y, parent_w, parent_h;
    int child_x, child_y, child_w, child_h;
};
struct layer_shell_panel_query {
    char scope[64];
    int found;
    int x, y, w, h;
    int output_w, output_h;
    int ez_left, ez_top, ez_right, ez_bottom;
    int valid_x, valid_y, valid_w, valid_h;
};
struct layer_shell_migration_state {
    int ready;
    int both_moved;
    unsigned long long flush_delta;
};
struct layer_shell_show_desktop_state {
    int ready;
    int layer_in_workspace_surfaces;
    int layer_visible_before;
    int layer_visible_during;
    int layer_visible_after;
    int window_visible_before;
    int window_visible_during;
    int window_visible_after;
};
