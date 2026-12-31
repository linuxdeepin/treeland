// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "server-bridge.h"
#include "input-method-unstable-v2.h"
#include "core/waylandserver.h"

#include <wbackend.h>
#include <winputdevice.h>
#include <wlr_all.h>
#include <wseat.h>

WAYLIB_SERVER_USE_NAMESPACE

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);
}

void configure_keyboard_group(void *)
{
    xkb_rule_names rules {};
    rules.layout = "us,de";
    WaylandServer::instance()->seat()->setXkbRuleNames(rules);
}

void select_keyboard_group(void *data)
{
    auto *seat = WaylandServer::instance()->seat();
    if (!seat->keyboard() || !seat->keyboard()->isVirtual())
        return;

    auto *keyboard = wlr_keyboard_from_input_device(seat->keyboard()->handle());
    auto *group = wlr_keyboard_from_input_device(seat->keyboardGroupKeyboard()->handle());
    const auto repeat = group->repeat_info;
    wlr_keyboard_set_repeat_info(group, repeat.rate + 1, repeat.delay + 1);
    *static_cast<int *>(data) = keyboard->repeat_info.rate == repeat.rate + 1
        && keyboard->repeat_info.delay == repeat.delay + 1 && keyboard->keymap != group->keymap;
    wlr_keyboard_set_repeat_info(group, repeat.rate, repeat.delay);
    seat->setKeyboard(seat->keyboardGroupKeyboard());
}

void check_virtual_keyboard(void *data)
{
    auto *seat = WaylandServer::instance()->seat();
    if (!seat->keyboard() || !seat->keyboard()->isVirtual())
        return;

    auto *keyboard = wlr_keyboard_from_input_device(seat->keyboard()->handle());
    auto *group = wlr_keyboard_from_input_device(seat->keyboardGroupKeyboard()->handle());
    const auto &mods = keyboard->modifiers;
    if (keyboard->keymap != group->keymap || mods.depressed != 1 || mods.latched != 4
        || mods.locked != 2 || mods.group != 1)
        return;

    seat->setKeyboard(seat->keyboardGroupKeyboard());
    *static_cast<int *>(data) = seat->keyboard() == seat->keyboardGroupKeyboard();
}

void check_virtual_keyboard_layout(void *data)
{
    auto *seat = WaylandServer::instance()->seat();
    if (!seat->keyboard() || !seat->keyboard()->isVirtual())
        return;

    auto *keyboard = wlr_keyboard_from_input_device(seat->keyboard()->handle());
    auto *group = wlr_keyboard_from_input_device(seat->keyboardGroupKeyboard()->handle());
    xkb_rule_names rules {};
    rules.layout = "us";
    seat->setXkbRuleNames(rules);
    *static_cast<int *>(data) = xkb_keymap_num_layouts(group->keymap) == 1
        && xkb_keymap_num_layouts(keyboard->keymap) == 2 && keyboard->modifiers.group == 1;
}
