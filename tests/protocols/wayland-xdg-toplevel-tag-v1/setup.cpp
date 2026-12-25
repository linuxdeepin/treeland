// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "wayland-xdg-toplevel-tag-v1.h"
#include "server-bridge.h"
#include "core/shellhandler.h"
#include "core/waylandserver.h"
#include "surface/surfacewrapper.h"
#include "workspace/workspace.h"

#include <wbackend.h>
#include <wxdgtoplevelsurface.h>

#include <cstring>
#include "core/stackingorder.h"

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

// E-level read: report the production WXdgToplevelSurface's tag.  Treeland's
// WXdgToplevelTagManagerV1 stores the client's set_toplevel_tag value here via
// WXdgToplevelSurface::setTag().
void xdg_toplevel_tag_read_server_state(void *data)
{
    auto *state = static_cast<struct xdg_toplevel_tag_server_state *>(data);
    state->valid = 0;
    state->tag[0] = '\0';

    if (!g_wrapper)
        return;

    auto *xdgSurface =
        qobject_cast<WXdgToplevelSurface *>(g_wrapper->shellSurface());
    if (!xdgSurface)
        return;

    state->valid = 1;
    state->layer_band = static_cast<int>(g_wrapper->stackingLayer());
    state->workspace_id = g_wrapper->workspaceId();
    state->role_privileged =
        g_wrapper->surfaceRole() == SurfaceWrapper::SurfaceRole::PrivilegedOverlay ? 1 : 0;
    const QByteArray utf8 = xdgSurface->tag().toUtf8();
    std::strncpy(state->tag, utf8.constData(), sizeof(state->tag) - 1);
    state->tag[sizeof(state->tag) - 1] = '\0';
}

void xdg_toplevel_tag_read_workspace_counts(void *data)
{
    auto *counts = static_cast<struct xdg_toplevel_tag_workspace_counts *>(data);
    counts->workspace_surfaces = 0;
    counts->model_surfaces = 0;
    counts->active_history_hits = 0;

    auto *server = WaylandServer::instance();
    auto *ws = server ? server->workspace() : nullptr;
    if (!ws)
        return;

    counts->workspace_surfaces = ws->surfaces().size();
    for (int i = 0; i < ws->count(); ++i) {
        auto *model = ws->modelAt(i);
        if (!model)
            continue;
        counts->model_surfaces += model->surfaces().size();
        if (model->latestActiveSurface())
            ++counts->active_history_hits;
    }
    if (auto *all = ws->showOnAllWorkspaceModel()) {
        counts->model_surfaces += all->surfaces().size();
        if (all->latestActiveSurface())
            ++counts->active_history_hits;
    }
}
