// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "wayland-text-input-unstable-v3.h"
#include "server-bridge.h"
#include "core/waylandserver.h"
#include "core/shellhandler.h"
#include "surface/surfacecontainer.h"
#include "surface/surfacewrapper.h"
#include <wbackend.h>
#include <wseat.h>
#include <wsurface.h>
#include <protocols/private/wtextinputv3_p.h>

#include <wlr/types/wlr_text_input_v3.h>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
WTextInputManagerV3 *g_mgr = nullptr;
WTextInputV3 *g_ti = nullptr;
}

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);

    g_mgr = find_server_interface<WTextInputManagerV3>(server);
    if (g_mgr) {
        QObject::connect(g_mgr, &WTextInputManagerV3::newTextInput,
                         server, [](WTextInputV3 *ti) {
                             g_ti = ti;
                         });
    }
}

void text_input_v3_read_server_state(void *data)
{
    auto *state = static_cast<struct text_input_v3_server_state *>(data);
    state->valid = 0;
    state->enabled = 0;

    if (!g_ti)
        return;

    state->valid = 1;
    state->enabled = g_ti->handle()->current_enabled ? 1 : 0;
}

void text_input_v3_read_focus_state(void *data)
{
    auto *state = static_cast<struct text_input_v3_focus_state *>(data);
    state->valid = 0;
    state->on_text_input_client = 0;

    if (!g_ti || !g_ti->seat())
        return;

    auto *focus = g_ti->seat()->keyboardFocusSurface();
    if (!focus)
        return;

    state->valid = 1;
    state->on_text_input_client = focus->waylandClient() == g_ti->waylandClient() ? 1 : 0;
}

void text_input_v3_read_popup_state(void *data)
{
    auto *state = static_cast<struct text_input_v3_popup_state *>(data);
    state->valid = 0;
    state->mapped = 0;
    state->visible = 0;
    state->x = 0;
    state->y = 0;

    auto *server = WaylandServer::instance();
    auto *shell = server ? server->shellHandler() : nullptr;
    auto *popups = shell ? shell->popupContainer() : nullptr;
    if (!popups)
        return;

    for (auto *wrapper : popups->surfaces()) {
        if (wrapper && wrapper->type() == SurfaceWrapper::Type::InputPopup) {
            state->valid = 1;
            state->mapped = (wrapper->surface() && wrapper->surface()->mapped()) ? 1 : 0;
            state->visible = wrapper->isVisible() ? 1 : 0;
            state->x = qRound(wrapper->x());
            state->y = qRound(wrapper->y());
            return;
        }
    }
}
