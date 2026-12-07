// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "pointer-injected-motion.h"
#include "server-bridge.h"
#include "core/shellhandler.h"
#include "core/waylandserver.h"
#include "surface/surfacewrapper.h"

#include <wbackend.h>
#include <woutputrenderwindow.h>
#include <wsurfaceitem.h>

#include <QPointer>
#include <QPointF>
#include <QQuickItem>
#include <QtMath>

namespace {
// The real mapped XdgToplevel SurfaceWrapper created by the client.
QPointer<SurfaceWrapper> g_wrapper;

// Horizontal distance of the "nothing under the cursor" probe from the surface
// edge; the headless output is 1920 wide, so stay inside it.
constexpr int OutsideDistance = 300;

// A plain compositor QML item on top of the scene, to observe that the injected
// motion reaches compositor QML hover and not only the clients.
constexpr int ProbeX = 20;
constexpr int ProbeY = 20;
constexpr int ProbeWidth = 120;
constexpr int ProbeHeight = 80;

class HoverProbeItem : public QQuickItem
{
public:
    explicit HoverProbeItem(QQuickItem *parent = nullptr)
        : QQuickItem(parent)
    {
        setAcceptHoverEvents(true);
        setAcceptedMouseButtons(Qt::NoButton);
    }

    int enterCount = 0;
    int moveCount = 0;
    int leaveCount = 0;

protected:
    void hoverEnterEvent(QHoverEvent *) override { ++enterCount; }
    void hoverMoveEvent(QHoverEvent *) override { ++moveCount; }
    void hoverLeaveEvent(QHoverEvent *) override { ++leaveCount; }
};

HoverProbeItem *g_hoverProbe = nullptr;
}

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);
    // Headless input has no devices, so the seat would advertise no pointer
    // capability and the client could not create a wl_pointer.
    attach_test_pointer_device(server);

    g_hoverProbe = new HoverProbeItem(server->window()->contentItem());
    g_hoverProbe->setX(ProbeX);
    g_hoverProbe->setY(ProbeY);
    g_hoverProbe->setWidth(ProbeWidth);
    g_hoverProbe->setHeight(ProbeHeight);
    g_hoverProbe->setZ(1e6);

    QObject::connect(server->shellHandler(),
                     &ShellHandler::surfaceWrapperAdded,
                     server,
                     [](SurfaceWrapper *wrapper) {
                         if (wrapper->type() == SurfaceWrapper::Type::XdgToplevel)
                             g_wrapper = wrapper;
                     });
}

void pointer_injected_motion_read_geometry(void *data)
{
    auto *state = static_cast<struct pointer_injected_motion_geometry *>(data);
    state->valid = 0;

    if (!g_wrapper)
        return;

    auto *item = g_wrapper->surfaceItem();
    if (!item || item->width() <= 0 || item->height() <= 0)
        return;

    const QPointF center = item->mapToScene(QPointF(item->width() / 2.0, item->height() / 2.0));
    const int halfWidth = qCeil(item->width() / 2.0);
    const bool roomOnTheRight = center.x() + halfWidth + OutsideDistance < 1920 - 10;

    state->valid = 1;
    // A second point a bit further inside, so the cursor really moves and the
    // compositor has a new position to notify (wlr_seat_pointer_send_motion()
    // drops a motion that repeats the position of the last enter).
    const int offsetX = qMin(halfWidth, 20);
    const int offsetY = qMin(qRound(item->height() / 2.0), 10);

    state->x = qRound(center.x());
    state->y = qRound(center.y());
    state->x2 = state->x + offsetX;
    state->y2 = state->y + offsetY;
    state->width = qRound(item->width());
    state->height = qRound(item->height());
    state->outside_x = roomOnTheRight ? qRound(center.x()) + halfWidth + OutsideDistance
                                      : qRound(center.x()) - halfWidth - OutsideDistance;
    state->outside_y = state->y;
    state->probe_x = ProbeX + ProbeWidth / 2;
    state->probe_y = ProbeY + ProbeHeight / 2;
}

void pointer_injected_motion_warp(void *data)
{
    auto *warp = static_cast<struct pointer_injected_motion_warp *>(data);
    WaylandServer::instance()->setCursorPosition(QPointF(warp->x, warp->y));
}

void pointer_injected_motion_read_hover(void *data)
{
    auto *state = static_cast<struct pointer_injected_motion_hover *>(data);
    state->enter = g_hoverProbe ? g_hoverProbe->enterCount : 0;
    state->move = g_hoverProbe ? g_hoverProbe->moveCount : 0;
    state->leave = g_hoverProbe ? g_hoverProbe->leaveCount : 0;
}

void pointer_injected_motion_burst(void *data)
{
    auto *state = static_cast<struct pointer_injected_motion_geometry *>(data);
    // Injected motion is rate limited by nobody but the caller, so drive it the
    // way a busy client would: 400 warps in and out of the surface, back to back.
    for (int i = 0; i < 400; ++i) {
        const QPointF pos = (i % 2) ? QPointF(state->x2, state->y2)
                                    : QPointF(state->outside_x, state->outside_y);
        WaylandServer::instance()->setCursorPosition(pos);
    }
}
