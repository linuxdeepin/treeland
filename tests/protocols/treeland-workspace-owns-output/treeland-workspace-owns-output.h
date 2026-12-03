// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define WORKSPACE_OWNS_OUTPUT_MAX_OUTPUTS 2

struct workspace_owns_output_output {
    int x;
    int y;
    int width;
    int height;
};

struct workspace_owns_output_state {
    /* Input: wrapper position to apply before reading the result. */
    int x;
    int y;
    /* Output. */
    int valid;
    int output_count;
    struct workspace_owns_output_output outputs[WORKSPACE_OWNS_OUTPUT_MAX_OUTPUTS];
    int owns; /* index into outputs[], -1 when no output owns the wrapper */
    int geometry_x;
    int geometry_y;
    int geometry_width;
    int geometry_height;
};

/* Runs on the compositor thread: moves the captured wrapper and reads back
 * the ownership the production geometry-change path decided. */
void workspace_owns_output_apply(void *data);

#ifdef __cplusplus
}
#endif
