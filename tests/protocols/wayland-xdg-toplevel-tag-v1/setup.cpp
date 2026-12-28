// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "wayland-xdg-toplevel-tag-v1.h"
#include "server-bridge.h"
#include "core/shellhandler.h"
#include "core/waylandserver.h"
#include "surface/surfacewrapper.h"

#include <wbackend.h>
#include <wxdgtoplevelsurface.h>

#include <cstring>

namespace {
// The real mapped XdgToplevel SurfaceWrapper created by the client's
// xdg_toplevel_client_complete_map().
SurfaceWrapper *g_wrapper = nullptr;
}

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);

    QObject::connect(server->shellHandler(),
                     &ShellHandler::surfaceWrapperAdded,
                     server,
                     [](SurfaceWrapper *wrapper) {
                         if (wrapper->type() == SurfaceWrapper::Type::XdgToplevel)
                             g_wrapper = wrapper;
                     });
}

// E-level read: report the native tag and the wrapper's interactive resize policy.
void xdg_toplevel_tag_read_server_state(void *data)
{
    auto *state = static_cast<struct xdg_toplevel_tag_server_state *>(data);
    *state = {};

    if (!g_wrapper)
        return;

    auto *xdgSurface =
        qobject_cast<WXdgToplevelSurface *>(g_wrapper->shellSurface());
    if (!xdgSurface)
        return;

    state->valid = 1;
    state->candidate_panel = g_wrapper->isIMCandidatePanel();
    state->is_resizable = g_wrapper->isResizable();
    state->has_resize_capability = g_wrapper->hasCapability(WToplevelSurface::Capability::Resize);
    const QByteArray utf8 = xdgSurface->tag().toUtf8();
    std::strncpy(state->tag, utf8.constData(), sizeof(state->tag) - 1);
    state->tag[sizeof(state->tag) - 1] = '\0';
}
