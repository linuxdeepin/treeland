// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int protocol_test_run(const char *socket_name);
void configure_keyboard_group(void *data);
void select_keyboard_group(void *data);
void check_virtual_keyboard(void *data);
void check_virtual_keyboard_layout(void *data);

#ifdef __cplusplus
}
#endif
