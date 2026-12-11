// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "treeland-workspace-owns-output.h"

#include "server-bridge.h"
#include "core/shellhandler.h"
#include "core/waylandserver.h"
#include "output/output.h"
#include "surface/surfacewrapper.h"
#include "workspace/workspace.h"

#include <wbackend.h>
#include <woutput.h>

#include <QPointer>
#include <QPointF>
#include <QRectF>

WAYLIB_SERVER_USE_NAMESPACE

namespace {

QPointer<SurfaceWrapper> g_wrapper;
QPointer<SurfaceWrapper> g_popup;

int ownerIndex(WaylandServer *server, Output *owner)
{
    if (!owner)
        return -1;

    int index = 0;
    for (WOutput *woutput : server->backend()->outputList()) {
        if (server->getOutput(woutput) == owner)
            return index;
        ++index;
    }
    return -1;
}

} // namespace

void protocol_test_setup(WaylandServer *server)
{
    // Two equal headless outputs side by side: a wrapper can overlap both, so
    // the overlap comparison has a real tie and a real majority case.
    add_headless_output(server->backend(), false, 1280, 720);
    add_headless_output(server->backend(), false, 1280, 720);

    QObject::connect(server->shellHandler(),
                     &ShellHandler::surfaceWrapperAdded,
                     server,
                     [](SurfaceWrapper *wrapper) {
                         if (wrapper->type() == SurfaceWrapper::Type::XdgToplevel)
                             g_wrapper = wrapper;
                         else if (wrapper->type() == SurfaceWrapper::Type::XdgPopup)
                             g_popup = wrapper;
                     });
    QObject::connect(server->shellHandler(),
                     &ShellHandler::surfaceWrapperAboutToRemove,
                     server,
                     [](SurfaceWrapper *wrapper) {
                         if (wrapper == g_popup)
                             g_popup = nullptr;
                     });
}

void workspace_owns_output_apply(void *data)
{
    auto *state = static_cast<workspace_owns_output_state *>(data);
    auto *server = WaylandServer::instance();

    state->output_count = 0;
    for (WOutput *woutput : server->backend()->outputList()) {
        Output *output = server->getOutput(woutput);
        if (!output)
            continue;
        if (state->output_count < WORKSPACE_OWNS_OUTPUT_MAX_OUTPUTS) {
            const QRectF geometry = output->geometry();
            auto &entry = state->outputs[state->output_count];
            entry.x = qRound(geometry.x());
            entry.y = qRound(geometry.y());
            entry.width = qRound(geometry.width());
            entry.height = qRound(geometry.height());
        }
        ++state->output_count;
    }

    if (!g_wrapper) {
        state->valid = 0;
        return;
    }

    state->valid = 1;
    // The compositor only recomputes ownership for user-positioned windows;
    // moving the item then runs RootSurfaceContainer::updateSurfaceOutputs()
    // through SurfaceWrapper::geometryChanged, exactly as a drag or a
    // placement would.
    g_wrapper->setPositionAutomatic(false);
    g_wrapper->setPosition(QPointF(state->x, state->y));

    state->owns = ownerIndex(server, g_wrapper->ownsOutput());
    const QRectF geometry = g_wrapper->geometry();
    state->geometry_x = qRound(geometry.x());
    state->geometry_y = qRound(geometry.y());
    state->geometry_width = qRound(geometry.width());
    state->geometry_height = qRound(geometry.height());
}

void workspace_owns_output_read_popup(void *data)
{
    auto *state = static_cast<workspace_owns_output_popup_state *>(data);
    auto *server = WaylandServer::instance();
    if (!g_popup) {
        state->valid = 0;
        state->owns = -1;
        return;
    }

    state->valid = 1;
    state->owns = ownerIndex(server, g_popup->ownsOutput());
    const QRectF geometry = g_popup->normalGeometry();
    state->x = qRound(geometry.x());
    state->y = qRound(geometry.y());
    state->width = qRound(geometry.width());
    state->height = qRound(geometry.height());
}
