// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "pointer-cursor-surface-commit.h"
#include "server-bridge.h"
#include "core/rootsurfacecontainer.h"
#include "core/shellhandler.h"
#include "core/waylandserver.h"
#include "output/output.h"
#include "surface/surfacewrapper.h"

#include <wbackend.h>
#include <wcursor.h>
#include <wglobal.h>
#include <woutputitem.h>
#include <wquickcursor.h>
#include <wseat.h>
#include <wsurface.h>
#include <wsurfaceitem.h>

#include <wlr_all.h>

#include <QDeadlineTimer>
#include <QPointF>
#include <QPointer>
#include <QtMath>

#include <chrono>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
QPointer<SurfaceWrapper> g_wrapper;

constexpr int OutsideDistance = 300;

// Only reached when the commit never arrives. It is below the timeout of CTest,
// so that the client can still report the failure.
constexpr std::chrono::seconds CommitTimeout{ 20 };

// The item that displays the surface a client set as its cursor.
WSurfaceItemContent *clientCursorItem()
{
    const auto outputs = WaylandServer::instance()->rootSurfaceContainer()->outputs();
    for (auto *output : outputs) {
        const auto items = output->outputItem()->cursorItems();
        for (QQuickItem *item : items) {
            if (!qobject_cast<WQuickCursor *>(item))
                continue;
            auto *content = item->findChild<WSurfaceItemContent *>();
            if (content && content->surface())
                return content;
        }
    }
    return nullptr;
}
}

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);
    attach_test_pointer_device(server);

    QObject::connect(server->shellHandler(),
                     &ShellHandler::surfaceWrapperAdded,
                     server,
                     [](SurfaceWrapper *wrapper) {
                         if (wrapper->type() == SurfaceWrapper::Type::XdgToplevel)
                             g_wrapper = wrapper;
                     });
}

void cursor_commit_read_state(void *data)
{
    auto *state = static_cast<struct cursor_commit_state *>(data);
    auto *item = g_wrapper ? g_wrapper->surfaceItem() : nullptr;
    if (!item || item->width() <= 0 || item->height() <= 0)
        return;

    const QPointF center = item->mapToScene(QPointF(item->width() / 2.0, item->height() / 2.0));
    const int distance = qCeil(item->width() / 2.0) + OutsideDistance;
    state->valid = 1;
    state->x = qRound(center.x());
    state->y = qRound(center.y());
    state->outside_x = state->x + (center.x() + distance < 1920 - 10 ? distance : -distance);
    state->outside_y = state->y;
    state->shows_client_cursor = clientCursorItem() ? 1 : 0;
}

void cursor_commit_warp_outside(void *data)
{
    auto *state = static_cast<struct cursor_commit_state *>(data);
    WaylandServer::instance()->setCursorPosition(QPointF(state->outside_x, state->outside_y));
}

void cursor_commit_warp_inside(void *data)
{
    auto *state = static_cast<struct cursor_commit_state *>(data);
    WaylandServer::instance()->setCursorPosition(QPointF(state->x, state->y));
}

void cursor_commit_run_race(void *data)
{
    auto *race = static_cast<struct cursor_commit_race *>(data);
    auto *server = WaylandServer::instance();
    WSeat *seat = server->seat();
    WCursor *cursor = server->rootSurfaceContainer()->cursor();

    QPointer<WSurface> surface = seat->requestedCursorSurface();
    race->had_client_cursor = surface && clientCursorItem();
    if (!race->had_client_cursor)
        return;
    const QPoint offset = surface->bufferOffset();

    // The compositor shows its own cursor from here on. The item that displayed
    // the client's surface is only deleted once the event loop runs again.
    server->setCursorPosition(QPointF(race->outside_x, race->outside_y));
    race->left_client_cursor = !WGlobal::isClientResourceCursor(cursor->cursor());

    // The client has not heard about it yet and updates its cursor. Its commit
    // is handled in the same iteration of the event loop, like the requests of
    // another client that wait on the socket when input arrives.
    race->send_commit(race->data);
    wl_event_loop *loop = wl_display_get_event_loop(seat->handle()->display);
    const QDeadlineTimer deadline(CommitTimeout);
    while (surface && surface->bufferOffset() == offset && !deadline.hasExpired())
        wl_event_loop_dispatch(loop, int(deadline.remainingTime()));
    race->committed = surface && surface->bufferOffset() != offset;
}
