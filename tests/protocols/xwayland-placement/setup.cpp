// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "server-bridge.h"
#include "core/rootsurfacecontainer.h"
#include "core/waylandserver.h"
#include "output/output.h"
#include "surface/surfacewrapper.h"
#include "xwayland-placement.h"

#include <wxwayland.h>
#include <wxwaylandsurface.h>

#include <wseat.h>
#include <wserver.h>

WAYLIB_SERVER_USE_NAMESPACE

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);
}

extern "C" void xwayland_placement_query_display(void *data)
{
    auto *state = static_cast<xwayland_placement_display *>(data);
    *state = {};

    auto *xwayland = WaylandServer::instance()->server()->findInterface<WXWayland>();
    if (!xwayland)
        return;

    const QByteArray displayName = xwayland->displayName();
    if (displayName.isEmpty() || displayName.size() >= XWAYLAND_PLACEMENT_DISPLAY_MAX)
        return;

    qstrncpy(state->name, displayName.constData(), XWAYLAND_PLACEMENT_DISPLAY_MAX);
    state->ready = 1;
}

extern "C" void xwayland_placement_query_surface(void *data)
{
    auto *state = static_cast<xwayland_placement_state *>(data);
    const xcb_window_t wanted = state->window;
    *state = {};
    state->window = wanted;

    for (auto *wrapper : WaylandServer::instance()->rootSurfaceContainer()->surfaces()) {
        if (wrapper->type() != SurfaceWrapper::Type::XWayland || !wrapper->ownsOutput())
            continue;
        auto *x11 = qobject_cast<WXWaylandSurface *>(wrapper->shellSurface());
        if (!x11 || !x11->handle() || x11->handle()->window_id != wanted)
            continue;

        const QRectF windowGeo = wrapper->normalGeometry();
        if (windowGeo.isEmpty())
            continue;

        // Report the client area, which is what the X11 application asked for:
        // the compositor draws the titlebar above it.
        const QRectF titlebar = wrapper->titlebarGeometry();
        const int titlebarHeight = titlebar.isValid() ? qRound(titlebar.height()) : 0;

        state->wrapper_found = 1;
        state->titlebar_h = titlebarHeight;
        state->placed_x = qRound(windowGeo.x());
        state->placed_y = qRound(windowGeo.y()) + titlebarHeight;
        state->placed_w = qRound(windowGeo.width());
        state->placed_h = qRound(windowGeo.height()) - titlebarHeight;

        const QRectF valid = wrapper->ownsOutput()->validGeometry();
        state->valid_x = qRound(valid.x());
        state->valid_y = qRound(valid.y());
        state->valid_w = qRound(valid.width());
        state->valid_h = qRound(valid.height());
        return;
    }
}
