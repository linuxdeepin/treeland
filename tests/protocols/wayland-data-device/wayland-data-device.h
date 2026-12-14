// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <stdint.h>

struct data_device_focus_request {
    unsigned index;
    int clear_first;
    int focused;
};

struct data_device_popup_geometry {
    int valid;
    int popup_x;
    int popup_y;
    int popup_drag_x;
    int popup_drag_y;
    int outside_x;
    int outside_y;
};

struct data_device_pointer_pos {
    int valid;
    int x;
    int y;
};

struct data_device_pointer_button_request {
    uint32_t button;
    int pressed;
};

#ifdef __cplusplus
extern "C" {
#endif
void data_device_focus(void *data);
void data_device_read_toplevel_center(void *data);
void data_device_read_popup_geometry(void *data);
void data_device_warp_pointer(void *data);
void data_device_pointer_button(void *data);
#ifdef __cplusplus
}
#endif
