// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

struct capture_cursor_state {
    int x, y; // in: position of the cursor on the captured output
    int software; // in: whether the output has to do without a cursor plane
    int valid; // out
    int locks; // out: locks on software cursors of the output
};

// Shows a magenta square of 32x32 as the cursor of the compositor.
void capture_cursor_place(void *data);
void capture_cursor_count_locks(void *data);

#ifdef __cplusplus
}
#endif
