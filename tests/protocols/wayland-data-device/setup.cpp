// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wayland-data-device.h"
#include "core/shellhandler.h"
#include "core/waylandserver.h"
#include "server-bridge.h"
#include "surface/surfacewrapper.h"

#include <wbackend.h>
#include <winputdevice.h>
#include <wseat.h>
#include <wsurfaceitem.h>
#include <wlr_all.h>

#include <QPointer>
#include <QPointF>
#include <QRectF>
#include <QtMath>
#include <array>
#include <cstdlib>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
std::array<QPointer<SurfaceWrapper>, 3> toplevels;
unsigned toplevelCount = 0;
QPointer<SurfaceWrapper> g_popup;
wlr_pointer *g_pointer = nullptr;
uint32_t g_timestamp = 100;

void rememberSurface(SurfaceWrapper *wrapper)
{
    if (wrapper->type() == SurfaceWrapper::Type::XdgToplevel
        && toplevelCount < toplevels.size()) {
        toplevels[toplevelCount++] = wrapper;
    } else if (wrapper->type() == SurfaceWrapper::Type::XdgPopup) {
        g_popup = wrapper;
    }
}

void forgetSurface(SurfaceWrapper *wrapper)
{
    if (wrapper == g_popup)
        g_popup = nullptr;
}

bool pointHitsAnySurface(const QPointF &pt, const QRectF &popupSceneRect)
{
    if (popupSceneRect.contains(pt))
        return true;
    for (unsigned i = 0; i < toplevelCount; ++i) {
        if (toplevels[i] && toplevels[i]->surfaceItem()) {
            auto *ti = toplevels[i]->surfaceItem();
            QRectF r(ti->mapToScene(QPointF(0, 0)), QSizeF(ti->width(), ti->height()));
            if (r.contains(pt))
                return true;
        }
    }
    return false;
}
}

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);
    auto *keyboard = static_cast<wlr_keyboard *>(std::calloc(1, sizeof(wlr_keyboard)));
    Q_CHECK_PTR(keyboard);
    wlr_keyboard_init(keyboard, nullptr, "clipboard-test-keyboard");
    server->seat()->attachInputDevice(new WInputDevice(&keyboard->base, true));

    attach_test_pointer_device(server);
    const auto devices = server->seat()->deviceList();
    for (auto *dev : devices) {
        if (dev->type() == WInputDevice::Type::Pointer) {
            g_pointer = wlr_pointer_from_input_device(dev->handle());
            break;
        }
    }
    Q_CHECK_PTR(g_pointer);

    QObject::connect(server->shellHandler(), &ShellHandler::surfaceWrapperAdded,
                     server, rememberSurface);
    QObject::connect(server->shellHandler(), &ShellHandler::surfaceWrapperAboutToRemove,
                     server, forgetSurface);
}

void data_device_focus(void *data)
{
    auto *request = static_cast<data_device_focus_request *>(data);
    request->focused = 0;
    if (request->index >= toplevelCount || !toplevels[request->index])
        return;

    auto *server = WaylandServer::instance();
    if (request->clear_first)
        server->requestKeyboardFocus(nullptr, Qt::OtherFocusReason);
    auto *target = toplevels[request->index].data();
    server->requestKeyboardFocus(target, Qt::ActiveWindowFocusReason);
    request->focused = server->seat()->keyboardFocusSurface() == target->surface();
}

void data_device_read_toplevel_center(void *data)
{
    auto *pos = static_cast<data_device_pointer_pos *>(data);
    *pos = {};
    if (toplevelCount == 0 || !toplevels[0] || !toplevels[0]->surfaceItem())
        return;

    auto *item = toplevels[0]->surfaceItem();
    if (item->width() <= 0 || item->height() <= 0)
        return;

    const QPointF center = item->mapToScene(QPointF(item->width() / 2.0, item->height() / 2.0));
    pos->valid = 1;
    pos->x = qRound(center.x());
    pos->y = qRound(center.y());
}

void data_device_read_popup_geometry(void *data)
{
    auto *state = static_cast<data_device_popup_geometry *>(data);
    *state = {};
    if (!g_popup || !g_popup->surfaceItem())
        return;

    auto *item = g_popup->surfaceItem();
    if (item->width() <= 0 || item->height() <= 0)
        return;

    const QPointF center = item->mapToScene(QPointF(item->width() / 2.0, item->height() / 2.0));
    const QRectF popupSceneRect(item->mapToScene(QPointF(0, 0)),
                                QSizeF(item->width(), item->height()));

    // Pick a point on the 1920x1080 headless output that is outside the popup
    // and outside all mapped toplevels so clicking it dismisses the popup and
    // triggers focus restoration before unaccepted background-click handling.
    QPointF outside(1880, 1040);
    if (pointHitsAnySurface(outside, popupSceneRect))
        outside = QPointF(10, 10);

    state->valid = 1;
    state->popup_x = qRound(center.x());
    state->popup_y = qRound(center.y());
    state->popup_drag_x = qRound(center.x()) + 12;
    state->popup_drag_y = qRound(center.y()) + 8;
    state->outside_x = qRound(outside.x());
    state->outside_y = qRound(outside.y());
}

void data_device_warp_pointer(void *data)
{
    auto *pos = static_cast<data_device_pointer_pos *>(data);
    WaylandServer::instance()->setCursorPosition(QPointF(pos->x, pos->y));
}

void data_device_pointer_button(void *data)
{
    auto *req = static_cast<data_device_pointer_button_request *>(data);
    if (!g_pointer)
        return;

    wlr_pointer_button_event event {};
    event.pointer = g_pointer;
    event.time_msec = ++g_timestamp;
    event.button = req->button;
    event.state = req->pressed ? WL_POINTER_BUTTON_STATE_PRESSED
                               : WL_POINTER_BUTTON_STATE_RELEASED;
    wl_signal_emit_mutable(&g_pointer->events.button, &event);
    wl_signal_emit_mutable(&g_pointer->events.frame, g_pointer);
}
