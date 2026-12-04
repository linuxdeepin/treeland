// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "modules/dde-shell/ddeshellmanagerinterfacev2.h"
#include "server-bridge.h"
#include "core/rootsurfacecontainer.h"
#include "output/output.h"
#include "surface/surfacewrapper.h"
#include "treelanduserconfig.hpp"
#include "core/waylandserver.h"
#include "treeland-dde-shell-v2.h"

#include <wseat.h>
#include <wserver.h>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
DDEShellSurfaceV2 *g_shellSurface = nullptr;
DDEShellManagerInterfaceV2 *g_manager = nullptr;
}

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);
    auto *manager = find_server_interface<DDEShellManagerInterfaceV2>(server);
    Q_ASSERT(manager);
    g_manager = manager;
    QObject::connect(manager, &DDEShellManagerInterfaceV2::surfaceCreated,
                     [](DDEShellSurfaceV2 *surface) {
                         g_shellSurface = surface;
                         QObject::connect(surface, &QObject::destroyed, [surface] {
                             if (g_shellSurface == surface)
                                 g_shellSurface = nullptr;
                         });
                     });
}

extern "C" void dde_shell_v2_query_surface_state(void *data)
{
    auto *state = static_cast<dde_shell_surface_v2_state *>(data);
    *state = {};
    // Read before the g_shellSurface early return: the duplicate-creation
    // error case deliberately leaves no tracked shell surface behind.
    state->duplicate_errors = g_manager ? g_manager->alreadyShellSurfaceErrorCount() : 0;
    if (!g_shellSurface)
        return;

    state->role_overlay = g_shellSurface->role() == DDEShellSurfaceV2::Role::OVERLAY;
    state->role_normal = g_shellSurface->role() == DDEShellSurfaceV2::Role::NORMAL;
    if (auto *wrapper = WaylandServer::instance()->rootSurfaceContainer()->getSurface(g_shellSurface->wSurface())) {
        state->wrapper_found = 1;
        state->wrapper_always_on_top = wrapper->alwaysOnTop();
        state->wrapper_z = int(wrapper->z());
    }
    state->skip_flags = int(g_shellSurface->skipFlags());
    state->accept_keyboard_focus = g_shellSurface->acceptKeyboardFocus();

    if (const auto position = g_shellSurface->positionHint()) {
        state->position_set = 1;
        state->position_x = position->x();
        state->position_y = position->y();
    }
    if (const auto cursor = g_shellSurface->cursorPlacementHint()) {
        state->cursor_set = 1;
        state->cursor_x = cursor->x();
        state->cursor_y = cursor->y();
    }
    state->duplicate_errors = g_manager ? g_manager->alreadyShellSurfaceErrorCount() : 0;
}

extern "C" void dde_shell_v2_query_placement(void *data)
{
    auto *state = static_cast<dde_shell_placement_v2_state *>(data);
    *state = {};
    if (!g_shellSurface)
        return;

    auto *wrapper =
        WaylandServer::instance()->rootSurfaceContainer()->getSurface(g_shellSurface->wSurface());
    if (!wrapper || !wrapper->ownsOutput())
        return;

    state->wrapper_found = 1;
    const QRectF placed = wrapper->normalGeometry();
    state->placed_x = qRound(placed.x());
    state->placed_y = qRound(placed.y());
    state->placed_w = qRound(placed.width());
    state->placed_h = qRound(placed.height());

    // Report the space the compositor reserves above the client area, the same way
    // Output::placeClientRequstPos() computes it: the titlebar may only be created
    // after the window was placed.
    const QRectF titlebar = wrapper->titlebarGeometry();
    state->titlebar_h = titlebar.isValid()
            ? qRound(titlebar.height())
            : int(WaylandServer::instance()->config()->windowTitlebarHeight());

    const QRectF valid = wrapper->ownsOutput()->validGeometry();
    state->valid_x = qRound(valid.x());
    state->valid_y = qRound(valid.y());
    state->valid_w = qRound(valid.width());
    state->valid_h = qRound(valid.height());
}

extern "C" void dde_shell_v2_user_set_always_on_top(void *data)
{
    if (!g_shellSurface)
        return;
    auto *wrapper = WaylandServer::instance()->rootSurfaceContainer()->getSurface(g_shellSurface->wSurface());
    if (wrapper)
        wrapper->setAlwaysOnTop(*static_cast<int *>(data) != 0);
}
