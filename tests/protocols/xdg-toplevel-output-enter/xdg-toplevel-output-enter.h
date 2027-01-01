// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

struct output_enter_removal {
    int removed;   // an output the pending window was recorded on is gone
    int remaining; // outputs that are left
};

// Runs on the compositor thread. Unplugs the output that the only window is
// recorded on, while the window is not mapped yet.
void output_enter_unplug_window_output(void *data);

#ifdef __cplusplus
}
#endif
