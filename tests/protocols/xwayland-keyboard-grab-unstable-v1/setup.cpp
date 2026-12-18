// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "core/shellhandler.h"
#include "core/waylandserver.h"
#include "surface/surfacewrapper.h"
#include "server-bridge.h"
#include "desktop/desktopenvironment.h"
#include "session/sessioninputchannel.h"
#include "session/session.h"
#include "session/sessionmanager.h"
#include <pwd.h>
#include <unistd.h>
#include "input/xwaylandgrabcontroller.h"

#include <wbackend.h>
#include <winputdevice.h>
#include <wcursor.h>
#include <woutputlayout.h>
#include <wsurfaceitem.h>
#include <wxwaylandkeyboardgrabmanagerv1.h>
#include <wlr_all.h>
#include <linux/input-event-codes.h>

namespace {
WXWaylandKeyboardGrabManagerV1 *manager;
QList<QPointer<SurfaceWrapper>> windows;
uint32_t timestamp = 1000;
WSeat *foreignSeat = nullptr;
wlr_seat_pointer_grab pointerGrab{};
wlr_pointer_grab_interface pointerGrabInterface{};
bool nativeMotion = false;

void forwardMotion(wlr_seat_pointer_grab *grab, uint32_t time, double sx, double sy)
{
    nativeMotion = true;
    auto *fallback = grab->seat->pointer_state.default_grab;
    fallback->interface->motion(fallback, time, sx, sy);
}

wlr_pointer *pointer()
{
    for (auto *device : WaylandServer::instance()->seat()->deviceList()) {
        if (device->type() == WInputDevice::Type::Pointer)
            return wlr_pointer_from_input_device(device->handle());
    }
    return nullptr;
}
}

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);
    attach_test_pointer_device(server);
    manager = find_server_interface<WXWaylandKeyboardGrabManagerV1>(server);
    Q_ASSERT(manager);
    QObject::connect(server->shellHandler(), &ShellHandler::surfaceWrapperAdded, server,
                     [](SurfaceWrapper *window) {
                         if (window->type() == SurfaceWrapper::Type::XdgToplevel)
                             windows.append(window);
                     });
}

extern "C" void grab_test_allow_client(void *)
{
    // Only the admission rule is relaxed: requests, resources and input policy
    // remain production code. The C client first checks the default denial.
    manager->setFilter([](WClient *) { return true; });
}

extern "C" void grab_test_prepare(void *data)
{
    auto *valid = static_cast<int *>(data);
    *valid = windows.size() == 2 && windows[0] && windows[1] && pointer();
    if (!*valid)
        return;
    windows[0]->setPosition(QPointF(100, 100));
    windows[1]->setPosition(QPointF(600, 100));
    WaylandServer::instance()->activateSurface(windows[1], Qt::ActiveWindowFocusReason);
}

extern "C" void grab_test_motion(void *)
{
    auto *device = pointer();
    auto *cursor = WaylandServer::instance()->seat()->cursor();
    wlr_box box{};
    wlr_output_layout_get_box(cursor->layout()->handle(), nullptr, &box);
    const auto position = windows[1]->surfaceItem()->contentItem()->mapToScene(
        QPointF(50 + timestamp % 10, 50));
    wlr_pointer_motion_absolute_event motion{};
    motion.pointer = device;
    motion.time_msec = timestamp++;
    motion.x = (position.x() - box.x) / box.width;
    motion.y = (position.y() - box.y) / box.height;
    wl_signal_emit_mutable(&device->events.motion_absolute, &motion);
    wl_signal_emit_mutable(&device->events.frame, device);
}

static void emitButton(wlr_pointer *device, bool pressed)
{
    wlr_pointer_button_event button{};
    button.pointer = device;
    button.time_msec = timestamp++;
    button.button = BTN_LEFT;
    button.state = pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED;
    wl_signal_emit_mutable(&device->events.button, &button);
}

extern "C" void grab_test_button(void *data)
{
    auto *device = pointer();
    emitButton(device, *static_cast<int *>(data));
    wl_signal_emit_mutable(&device->events.frame, device);
}

extern "C" void grab_test_click_frame(void *)
{
    auto *device = pointer();
    emitButton(device, true);
    emitButton(device, false);
    wl_signal_emit_mutable(&device->events.frame, device);
}

extern "C" void grab_test_wheel(void *)
{
    auto *device = pointer();
    wlr_pointer_axis_event axis{};
    axis.pointer = device;
    axis.time_msec = timestamp++;
    axis.source = WL_POINTER_AXIS_SOURCE_WHEEL;
    axis.orientation = WL_POINTER_AXIS_VERTICAL_SCROLL;
    axis.relative_direction = WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL;
    axis.delta = 15;
    axis.delta_discrete = 120;
    wl_signal_emit_mutable(&device->events.axis, &axis);
    wl_signal_emit_mutable(&device->events.frame, device);
}

extern "C" void grab_test_state(void *data)
{
    auto *seat = WaylandServer::instance()->seat();
    auto *surface = manager->grabSurface(seat);
    *static_cast<int *>(data) = surface ? (seat->keyboardFocusSurface() == surface ? 1 : -1) : 0;
}

extern "C" void grab_test_modal(void *data)
{
    auto *server = WaylandServer::instance();
    server->setCurrentMode(*static_cast<int *>(data) ? WaylandServer::CurrentMode::WindowSwitch
                                                    : WaylandServer::CurrentMode::Normal);
}

extern "C" void grab_test_switch_session(void *data)
{
    auto &ok = *static_cast<int *>(data);
    ok = 0;
    auto *server = WaylandServer::instance();
    auto *sessions = server->sessionManager();
    auto original = sessions->activeSession().lock();
    auto *oldSeat = server->seat();
    if (!original || !oldSeat->handle()->pointer_state.button_count)
        return;
    const auto *account = getpwuid(getuid());
    if (account && original->username() == QString::fromLocal8Bit(account->pw_name))
        account = getpwnam("nobody");
    if (!account)
        return;
    auto other = sessions->ensureSession(QStringLiteral("protocol-grab-switch"),
                                         QString::fromLocal8Bit(account->pw_name));
    if (!other || other == original)
        return;
    sessions->updateActiveUserSession(other->username(), other->id());
    const bool switched = other->isActive() && !original->isActive() && pointer()
        && server->seat() != oldSeat && !oldSeat->pointerFocusSurface()
        && !oldSeat->handle()->pointer_state.button_count;
    int released = 0;
    if (switched)
        grab_test_button(&released);
    const bool balanced = switched && !server->seat()->handle()->pointer_state.button_count;
    sessions->updateActiveUserSession(original->username(), original->id());
    ok = balanced && original->isActive() && server->seat() == oldSeat
        && !oldSeat->handle()->pointer_state.button_count;
}

extern "C" void grab_test_enable(void *data)
{
    auto *channel = WaylandServer::instance()->desktop()->inputChannel();
    auto *controller = channel->xwaylandGrabController();
    Q_ASSERT(controller);
    controller->setEnabled(*static_cast<int *>(data));
}

extern "C" void grab_test_pointer_grab(void *data)
{
    auto *seat = WaylandServer::instance()->seat()->handle();
    if (*static_cast<int *>(data)) {
        // Keep normal pointer delivery while exercising a real native grab.
        pointerGrabInterface = *seat->pointer_state.default_grab->interface;
        nativeMotion = false;
        pointerGrabInterface.motion = forwardMotion;
        pointerGrab.interface = &pointerGrabInterface;
        wlr_seat_pointer_start_grab(seat, &pointerGrab);
        Q_ASSERT(wlr_seat_pointer_has_grab(seat));
    } else {
        wlr_seat_pointer_end_grab(seat);
    }
}

extern "C" void grab_test_native_state(void *data)
{
    auto *seat = WaylandServer::instance()->seat()->handle();
    *static_cast<int *>(data) = nativeMotion ? int(seat->pointer_state.button_count) : -1;
}

extern "C" void grab_test_target_has_keyboard_focus(void *data)
{
    *static_cast<int *>(data) = WaylandServer::instance()->seat()->keyboardFocusSurface()
        == windows[1]->surface();
}

extern "C" void grab_test_create_foreign_seat(void *)
{
    foreignSeat = native_server(WaylandServer::instance())->attach<WSeat>(QStringLiteral("foreign-test-seat"));
}

extern "C" void grab_test_foreign_state(void *data)
{
    *static_cast<int *>(data) = manager->grabSurface(foreignSeat) == windows[0]->surface()
        && !foreignSeat->keyboardFocusSurface();
}

extern "C" void grab_test_destroy_foreign_seat(void *)
{
    native_server(WaylandServer::instance())->detach(foreignSeat);
    delete foreignSeat;
    foreignSeat = nullptr;
}

extern "C" void grab_test_detach(void *data)
{
    *static_cast<int *>(data) = native_server(WaylandServer::instance())->detach(manager);
}

extern "C" void grab_test_attach(void *)
{
    native_server(WaylandServer::instance())->attach(manager);
}
