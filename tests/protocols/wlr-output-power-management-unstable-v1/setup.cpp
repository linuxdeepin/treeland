// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "core/rootsurfacecontainer.h"
#include "core/shellhandler.h"
#include "core/waylandserver.h"
#include "output/output.h"
#include "server-bridge.h"
#include "surface/surfacewrapper.h"
#include "wlr-output-power-management-unstable-v1.h"

#include <winputdevice.h>
#include <woutput.h>
#include <woutputlayout.h>
#include <wseat.h>
#include <wsurfaceitem.h>
#include <wlr_all.h>

#include <QPointer>
#include <QPointF>
#include <QSignalSpy>
#include <QtMath>
#include <cstdlib>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
QPointer<SurfaceWrapper> g_wrapper;
wlr_pointer *g_pointer = nullptr;
uint32_t g_timestamp = 100;

void rememberSurface(SurfaceWrapper *wrapper)
{
    if (wrapper->type() == SurfaceWrapper::Type::XdgToplevel)
        g_wrapper = wrapper;
}

Output *firstOutput()
{
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    const auto outputs = root->outputs();
    return outputs.isEmpty() ? nullptr : outputs.constFirst();
}

void fillOutputState(Output *output, struct output_power_server_state *state)
{
    *state = {};
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    auto *layout = root->outputLayout();
    state->output_count = root->outputs().size();
    if (!output)
        return;
    state->enabled = output->isEnabled();
    // DPMS is a power operation, not a topology one: the head keeps its place
    // in the desktop, so the request must leave both of these alone.
    state->active = output->isActive();
    state->in_layout = layout && layout->outputs().contains(output->output());
    state->lit = output->isLit();
}

void emitButton(wlr_pointer *pointer, uint32_t button, wl_pointer_button_state state)
{
    wlr_pointer_button_event event {};
    event.pointer = pointer;
    event.time_msec = ++g_timestamp;
    event.button = button;
    event.state = state;
    wl_signal_emit_mutable(&pointer->events.button, &event);
    wl_signal_emit_mutable(&pointer->events.frame, pointer);
}
}

void protocol_test_setup(WaylandServer *server)
{
    // The headless backend already provides the single output under test; only
    // a pointer device is missing, and the seat would otherwise advertise no
    // pointer capability.
    attach_test_pointer_device(server);
    const auto devices = server->seat()->deviceList();
    for (auto *dev : devices) {
        if (dev->type() == WInputDevice::Type::Pointer) {
            g_pointer = wlr_pointer_from_input_device(dev->handle());
            break;
        }
    }
    Q_CHECK_PTR(g_pointer);

    QObject::connect(server->shellHandler(),
                     &ShellHandler::surfaceWrapperAdded,
                     server,
                     rememberSurface);
}

extern "C" void output_power_read_server_state(void *data)
{
    fillOutputState(firstOutput(), static_cast<struct output_power_server_state *>(data));
}

extern "C" void output_power_wait_lit(void *data)
{
    auto *state = static_cast<struct output_power_server_state *>(data);
    Output *output = firstOutput();
    if (!output) {
        fillOutputState(nullptr, state);
        return;
    }

    WOutput *native = output->output();
    if (!output->isLit() && native) {
        QSignalSpy committed(native, &WOutput::bufferCommitted);
        // Each commit is a compositor event; waiting on it keeps the wait
        // event-driven instead of polling or sleeping.
        for (int i = 0; i < 20 && !output->isLit(); ++i) {
            if (!committed.wait(250))
                break;
            committed.clear();
        }
    }

    fillOutputState(output, state);
}

extern "C" void output_power_read_geometry(void *data)
{
    auto *state = static_cast<struct output_power_geometry *>(data);
    *state = {};
    if (!g_wrapper)
        return;

    auto *item = g_wrapper->surfaceItem();
    if (!item || item->width() <= 0 || item->height() <= 0)
        return;

    const QPointF center = item->mapToScene(QPointF(item->width() / 2.0, item->height() / 2.0));
    state->valid = 1;
    state->x = qRound(center.x());
    state->y = qRound(center.y());
    state->width = qRound(item->width());
    state->height = qRound(item->height());
}

extern "C" void output_power_warp_cursor(void *data)
{
    auto *point = static_cast<struct output_power_point *>(data);
    WaylandServer::instance()->setCursorPosition(QPointF(point->x, point->y));
}

extern "C" void output_power_inject_click(void *data)
{
    auto *click = static_cast<struct output_power_click *>(data);
    if (g_pointer) {
        for (int i = 0; i < click->click_count; ++i) {
            emitButton(g_pointer, click->button, WL_POINTER_BUTTON_STATE_PRESSED);
            emitButton(g_pointer, click->button, WL_POINTER_BUTTON_STATE_RELEASED);
        }
    }

    Output *output = firstOutput();
    click->enabled_after = output && output->isEnabled();
    click->active_after = output && output->isActive();
    click->lit_after = output && output->isLit();
}
