/*
 * Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
 */
#ifndef WAYLAND_TEXT_INPUT_V3_TEST_H
#define WAYLAND_TEXT_INPUT_V3_TEST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * E-level readback: the production WTextInputManagerV3 emits newTextInput
 * when the client creates a zwp_text_input_v3.  The captured WTextInputV3's
 * wlroots handle exposes current_enabled, which must be true after the client
 * calls enable + commit, proving the text-input request reached the real
 * compositor text-input pipeline.
 */
struct text_input_v3_server_state {
	int valid; /* a WTextInputV3 was captured */
	int enabled; /* handle()->current_enabled */
};

void text_input_v3_read_server_state(void *data);

/*
 * E-level readback: whether the production seat's keyboard focus is still on
 * the text input's client.  A text input stays enabled after its client loses
 * keyboard focus (the client only disables after leave); an input method must
 * not be activated for that state.
 */
struct text_input_v3_focus_state {
	int valid; /* the seat has a keyboard focus surface */
	int on_text_input_client; /* that surface belongs to the text input client */
};

void text_input_v3_read_focus_state(void *data);

#ifdef __cplusplus
}
#endif

#endif /* WAYLAND_TEXT_INPUT_V3_TEST_H */
