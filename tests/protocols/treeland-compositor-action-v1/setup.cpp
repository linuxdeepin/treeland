// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "modules/compositor-action/compositoractioninterfacev1.h"
#include "core/waylandserver.h"
#include "server-bridge.h"
#include "workspace/workspace.h"
#include "core/rootsurfacecontainer.h"
#include "core/shellhandler.h"
#include "surface/seatsurfacemanager.h"
#include "surface/surfacewrapper.h"
#include "treeland-compositor-action-v1.h"
#include <wsurface.h>
#include <winputdevice.h>
#include <wseat.h>
#include <wlr_all.h>
#include <cstdlib>
#include <utility>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
CompositorActionInterfaceV1 *g_compositorAction = nullptr;
QList<QPointer<SurfaceWrapper>> g_surfaces;

void recordSurface(SurfaceWrapper *surface)
{
    g_surfaces.append(surface);
}

SurfaceWrapper *findSurface(uint32_t id)
{
    for (const auto &surface : std::as_const(g_surfaces)) {
        if (surface && surface->surface()
            && wl_resource_get_id(surface->surface()->handle()->resource) == id)
            return surface;
    }
    return nullptr;
}
}

void protocol_test_setup(WaylandServer *server)
{
    g_compositorAction = find_server_interface<CompositorActionInterfaceV1>(server);
    QObject::connect(server->shellHandler(), &ShellHandler::surfaceWrapperAdded,
                     server, &recordSurface);
    add_headless_output(server->backend(), false);
    auto *keyboard = static_cast<wlr_keyboard *>(std::calloc(1, sizeof(wlr_keyboard)));
    Q_CHECK_PTR(keyboard);
    wlr_keyboard_init(keyboard, nullptr, "compositor-action-test-keyboard");
    server->seat()->attachInputDevice(new WInputDevice(&keyboard->base, true));
}

extern "C" void compositor_action_read_focus(void *data)
{
    auto *state = static_cast<compositor_focus_state *>(data);
    auto *server = WaylandServer::instance();
    auto *surface = findSurface(state->surface_id);
    auto *seat = server->rootContainer()->getSeatContainerOrDefault();
    state->found = surface != nullptr;
    state->focused = surface && seat && seat->keyboardFocusSurface() == surface;
    state->active = surface && surface->isActivated();
    state->no_active_window = seat && !seat->activatedSurface();
}

extern "C" void compositor_action_activate_window(void *data)
{
    auto *state = static_cast<compositor_focus_state *>(data);
    if (auto *surface = findSurface(state->surface_id))
        WaylandServer::instance()->activateSurface(surface, Qt::OtherFocusReason);
}

extern "C" int compositor_action_global_exists(void *data)
{
    Q_UNUSED(data);
    return g_compositorAction != nullptr;
}

extern "C" void compositor_action_get_workspace_index(void *data)
{
    uint32_t *out = static_cast<uint32_t *>(data);
    auto *workspace = WaylandServer::instance() ? WaylandServer::instance()->workspace() : nullptr;
    *out = workspace ? static_cast<uint32_t>(workspace->currentIndex()) : UINT32_MAX;
}

extern "C" void compositor_action_get_show_desktop_state(void *data)
{
    uint32_t *out = static_cast<uint32_t *>(data);
    auto *server = WaylandServer::instance();
    *out = server ? static_cast<uint32_t>(server->showDesktopState()) : UINT32_MAX;
}
