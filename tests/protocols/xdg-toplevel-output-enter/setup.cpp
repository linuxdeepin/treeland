// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "xdg-toplevel-output-enter.h"
#include "server-bridge.h"
#include "core/rootsurfacecontainer.h"
#include "core/waylandserver.h"
#include "surface/surfacewrapper.h"

#include <wbackend.h>
#include <woutput.h>
#include <wsurface.h>
#include <wlr_all.h>

static WaylandServer *g_server = nullptr;

void protocol_test_setup(WaylandServer *server)
{
    g_server = server;
    // The second one: the headless backend starts with an output of its own.
    [[maybe_unused]] auto *output = add_headless_output(server->backend(), false);
    Q_ASSERT(output);
}

void output_enter_unplug_window_output(void *data)
{
    auto *state = static_cast<output_enter_removal *>(data);
    WOutput *target = nullptr;
    const auto surfaces = g_server->rootSurfaceContainer()->surfaces();
    for (auto *wrapper : surfaces) {
        if (wrapper->type() != SurfaceWrapper::Type::XdgToplevel || !wrapper->surface()
            || wrapper->surface()->mapped() || wrapper->surface()->outputs().isEmpty())
            continue;
        target = wrapper->surface()->outputs().first();
        break;
    }
    if (target) {
        wlr_output_destroy(target->handle());
        state->removed = 1;
    }
    state->remaining = g_server->rootSurfaceContainer()->outputs().size();
}
