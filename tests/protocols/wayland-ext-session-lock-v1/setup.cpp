// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "wayland-ext-session-lock-v1.h"
#include "server-bridge.h"
#include "core/waylandserver.h"
#include "core/rootsurfacecontainer.h"
#include "core/shellhandler.h"
#include "output/output.h"
#include "surface/surfacelistmodel.h"
#include "surface/surfacewrapper.h"
#include "lockscreen/lockscreen.h"
#include "lockscreen/lockscreenmanager.h"
#include "greeter/greeterproxy.h"

#include <wbackend.h>
#include <protocols/wsessionlockmanager.h>
#include <protocols/wsessionlock.h>

#include <QtMath>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
// The WSessionLockManager resolved from the server interface list.
WSessionLockManager *g_manager = nullptr;
// The WSessionLock captured from the manager's lockCreated signal.
WSessionLock *g_lock = nullptr;
// The client's exclusive-zone panel (top layer surface).
SurfaceWrapper *g_panelWrapper = nullptr;

// Session lock surfaces are created by LockScreen, not by ShellHandler, so the
// wrapper is looked up in the flat root registry by type.
SurfaceWrapper *lockWrapper()
{
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    for (auto *surface : root->surfaces()) {
        if (surface->type() == SurfaceWrapper::Type::LockScreen)
            return surface;
    }
    return nullptr;
}

// The output the client put its surfaces on: the lock surface's output once it
// exists, otherwise the panel's. Both come from the same wl_output.
Output *testOutput()
{
    if (auto *wrapper = lockWrapper(); wrapper && wrapper->ownsOutput())
        return wrapper->ownsOutput();
    if (g_panelWrapper && g_panelWrapper->ownsOutput())
        return g_panelWrapper->ownsOutput();
    return nullptr;
}
}

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);

    g_manager = find_server_interface<WSessionLockManager>(server);
    if (g_manager) {
        QObject::connect(g_manager, &WSessionLockManager::lockCreated,
                         server, [](WSessionLock *lock) {
                             g_lock = lock;
                         });
    }

    // Same capture pattern as the wlr-layer-shell test: keep the wrapper the
    // production path created for the client's panel layer surface.
    QObject::connect(server->shellHandler(),
                     &ShellHandler::surfaceWrapperAdded,
                     server,
                     [](SurfaceWrapper *wrapper) {
                         if (wrapper->type() == SurfaceWrapper::Type::Layer)
                             g_panelWrapper = wrapper;
                     });
}

extern "C" bool protocol_test_ready(WaylandServer *server)
{
    // The LockScreen plugin is loaded (and LockScreenManager::setLockScreenImpl
    // creates the real LockScreen container) only after the blocking prestart
    // hooks finish, which happens on the event loop after initTestCase.  Until
    // then WaylandServer has no lock screen implementation and
    // onExtSessionLock() rejects every lock() with `finished`.  Defer the
    // client until the lock screen actually exists, exactly like
    // protocol_test_ready() defers fixture-dependent tests (the framework waits
    // for it with QTRY_VERIFY2_WITH_TIMEOUT); without this the client would race
    // the plugin load and observe a spurious "compositor rejected the lock".
    return server->isLockScreenAvailable();
}

// E-level read: the production WSessionLock state plus the geometry the lock
// surface wrapper ended up with, so the client can assert a lock surface covers
// the whole output instead of the exclusive-zone-free work area.
void session_lock_read_server_state(void *data)
{
    auto *state = static_cast<session_lock_server_state *>(data);
    *state = session_lock_server_state {};

    state->valid = g_lock ? 1 : 0;
    state->locked = (g_lock && g_lock->isLocked()) ? 1 : 0;

    auto *output = testOutput();
    if (!output)
        return;

    const QRectF outputGeometry = output->geometry();
    state->output_width = qRound(outputGeometry.width());
    state->output_height = qRound(outputGeometry.height());
    state->output_x = qRound(outputGeometry.x());
    state->output_y = qRound(outputGeometry.y());
    state->valid_area_height = qRound(output->validGeometry().height());

    auto *wrapper = lockWrapper();
    if (!wrapper)
        return;
    state->wrapper_valid = 1;
    state->wrapper_x = qRound(wrapper->x());
    state->wrapper_y = qRound(wrapper->y());
    state->wrapper_width = qRound(wrapper->width());
    state->wrapper_height = qRound(wrapper->height());
    state->wrapper_visible = wrapper->isVisible();
    state->wrapper_z = static_cast<int>(wrapper->z());
    // LoginView host (root sibling, LockScreen + 10) must paint above the lock
    // surface wrapper (LockScreen) in the same band.
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    int topUiZ = -1;
    for (QQuickItem *child : root->childItems()) {
        if (qobject_cast<SurfaceWrapper *>(child))
            continue;
        const int z = static_cast<int>(child->z());
        if (z >= stackingZ(StackingLayer::LockScreen)
            && z < stackingZ(StackingLayer::LockScreen, LockScreenLoginViewZOffset)) {
            topUiZ = qMax(topUiZ, z);
        }
        if (z == stackingZ(StackingLayer::LockScreen, LockScreenLoginViewZOffset))
            state->lock_ui_login_z = z;
    }
    state->lock_ui_top_z = qMax(topUiZ, state->lock_ui_login_z);
    state->lock_surface_count = 0;
    for (SurfaceWrapper *surface : root->surfaces()) {
        if (surface && surface->type() == SurfaceWrapper::Type::LockScreen)
            ++state->lock_surface_count;
    }
    // The lock screen UI host is a root child in the LockScreen band (+0) and
    // the LoginView host sits in the +10 sub-slot; both must be above the lock
    // surface wrapper (also LockScreen band).
    state->lock_screen_ui_visible = 0;
    if (auto *manager = WaylandServer::instance()->lockScreenManager()) {
        if (auto *lockScreen = manager->lockScreen()) {
            state->lock_screen_ui_visible = lockScreen->isVisible() ? 1 : 0;
        }
    }
}

// Long-tail read: the ordinary window mapped while locked must be hidden by
// the pure lock-screen visibility flag (not destroyed or unmapped).
void session_lock_read_window_state(void *data)
{
    auto *state = static_cast<session_lock_server_state *>(data);
    *state = session_lock_server_state {};

    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    if (!root)
        return;
    for (SurfaceWrapper *surface : root->surfaces()) {
        if (!surface || surface->type() != SurfaceWrapper::Type::XdgToplevel)
            continue;
        state->window_valid = 1;
        state->window_hidden = !surface->isVisible();
        break;
    }
}
