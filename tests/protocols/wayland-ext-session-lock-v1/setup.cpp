// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "wayland-ext-session-lock-v1.h"
#include "server-bridge.h"
#include "core/waylandserver.h"
#include "core/rootsurfacecontainer.h"
#include "core/shellhandler.h"
#include "core/surfacepolicycoordinator.h"
#include "output/output.h"
#include "surface/surfacelistmodel.h"
#include "surface/surfacewrapper.h"
#include "surface/seatsurfacemanager.h"
#include "workspace/workspace.h"
#include "workspace/workspacemodel.h"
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
bool g_atomicModeInvariantOk = true;
uint64_t g_refreshCountBeforeLock = 0;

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

    QObject::connect(server,
                     &WaylandServer::currentModeChanged,
                     server,
                     [server] {
                         if (server->currentMode() == WaylandServer::CurrentMode::LockScreen
                             && server->isWorkspaceVisible()) {
                             g_atomicModeInvariantOk = false;
                         }
                         if (server->currentMode() == WaylandServer::CurrentMode::Normal
                             && !server->isWorkspaceVisible()) {
                             g_atomicModeInvariantOk = false;
                         }
                     });

    if (auto *policy = server->policyCoordinator())
        g_refreshCountBeforeLock = policy->refreshAllCount();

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
        // The pure flag hides the wrapper only; its auxiliary items are direct
        // children of root at the same z, so any left alive would keep painting
        // above the lock screen.
        state->window_aux_items = surface->hasLiveAuxiliaryItems() ? 1 : 0;
        break;
    }
}

// The pure-flag channel must retire the auxiliary items of a window whose
// animation is still running when the lock screen comes up. noAnimation() is
// already true by then in this fixture (the 300ms grace timer), so a window
// mapped *before* the lock is the only one that can still own a live animation
// item; one mapped during the lock never creates any.
void session_lock_verify_aux_retired(void *data)
{
    auto *res = static_cast<session_lock_aux_check *>(data);
    *res = session_lock_aux_check {};

    auto *server = WaylandServer::instance();
    auto *root = server ? server->rootSurfaceContainer() : nullptr;
    if (!server || !root)
        return;

    res->no_animation = server->noAnimation() ? 1 : 0;
    res->scanned = 1;
    for (SurfaceWrapper *surface : root->surfaces()) {
        if (!surface || surface->type() != SurfaceWrapper::Type::XdgToplevel)
            continue;
        if (surface->hasLiveAuxiliaryItems())
            res->live_aux_items += 1;
        if (surface->isHiddenByLockScreen())
            res->hidden_windows += 1;
        res->toplevels += 1;
    }
}

void session_lock_begin_policy_snapshot(void *data)
{
    Q_UNUSED(data)
    g_atomicModeInvariantOk = true;
    if (auto *server = WaylandServer::instance(); server && server->policyCoordinator())
        g_refreshCountBeforeLock = server->policyCoordinator()->refreshAllCount();
}

void session_lock_verify_policy_runtime(void *data)
{
    auto *res = static_cast<session_lock_policy_check *>(data);
    *res = session_lock_policy_check {};

    auto *server = WaylandServer::instance();
    auto *root = server ? server->rootSurfaceContainer() : nullptr;
    auto *policy = server ? server->policyCoordinator() : nullptr;
    auto *lock = lockWrapper();
    if (!server || !root || !policy || !g_panelWrapper || !lock)
        return;

    res->atomic_mode_invariant_ok = g_atomicModeInvariantOk ? 1 : 0;
    res->lock_refresh_delta = static_cast<int>(policy->refreshAllCount() - g_refreshCountBeforeLock);
    res->lock_surface_enabled_ok = lock->isEnabled() ? 1 : 0;

    // 1. Regression guard for SurfaceWrapper::syncRenderingState(): triggering
    //    SessionScene::refresh() via typeChanged must not re-enable a surface
    //    whose inputAllowed is false while locked.
    res->panel_disabled_before_refresh = !g_panelWrapper->isEnabled() ? 1 : 0;
    Q_EMIT g_panelWrapper->typeChanged();
    res->panel_disabled_after_scene_refresh = !g_panelWrapper->isEnabled() ? 1 : 0;

    // 2. Regression guard for WorkspaceModel::addSurface() when !m_opaque:
    //    adding a surface to a non-opaque model must apply both opacity and
    //    the full SurfacePolicyCoordinator refresh.
    if (auto *ws = server->workspace(); ws && ws->current()) {
        WorkspaceModel *model = ws->current();
        const bool wasOpaque = model->opaque();
        model->setOpaque(false);
        auto *splash = new SurfaceWrapper(server->qmlEngine(),
                                          root,
                                          QSize(100, 100),
                                          QStringLiteral("policy-test"),
                                          nullptr,
                                          Qt::white);
        model->addSurface(splash);
        res->opaque_false_add_refreshes_policy =
            (qFuzzyCompare(splash->opacity(), 0.0)
             && splash->isHiddenByLockScreen()
             && !splash->isEnabled())
                ? 1
                : 0;
        model->removeSurface(splash);
        model->setOpaque(wasOpaque);
        splash->destroy();
    }

    // 3. Admission check coverage on canActivateSurface() and requestKeyboardFocus().
    res->can_activate_lock_ok = policy->canActivateSurface(lock) ? 1 : 0;
    res->can_activate_panel_blocked = policy->canActivateSurface(g_panelWrapper) ? 0 : 1;
    server->requestKeyboardFocus(g_panelWrapper);
    auto *seatContainer = root->getSeatContainerOrDefault(server->seat());
    res->request_focus_panel_blocked =
        (!seatContainer || seatContainer->keyboardFocusSurface() != g_panelWrapper) ? 1 : 0;
}

void session_lock_verify_unlock_policy(void *data)
{
    auto *res = static_cast<session_lock_unlock_policy_check *>(data);
    *res = session_lock_unlock_policy_check {};

    auto *server = WaylandServer::instance();
    auto *root = server ? server->rootSurfaceContainer() : nullptr;
    auto *policy = server ? server->policyCoordinator() : nullptr;
    if (!server || !root || !policy)
        return;

    res->atomic_mode_invariant_ok = g_atomicModeInvariantOk ? 1 : 0;
    res->unlock_refresh_delta =
        static_cast<int>(policy->refreshAllCount() - g_refreshCountBeforeLock);

    SurfaceWrapper *toplevel = nullptr;
    for (SurfaceWrapper *surface : root->surfaces()) {
        if (surface && surface->type() == SurfaceWrapper::Type::XdgToplevel
            && surface->surface() && surface->surface()->mapped()) {
            toplevel = surface;
            break;
        }
    }
    if (!toplevel)
        return;

    res->window_visible_after_unlock = (toplevel->isVisible() && toplevel->isEnabled()) ? 1 : 0;

    auto *ws = server->workspace();
    auto *model = (ws && toplevel->workspaceId() != -1) ? ws->modelFromId(toplevel->workspaceId()) : nullptr;
    if (!model)
        return;

    const bool wasVisible = model->visible();
    const auto prevRole = toplevel->surfaceRole();
    const bool wasOnAll = toplevel->showOnAllWorkspace();
    model->setVisible(false);
    const bool hiddenOnInactiveWs = !toplevel->isVisible();
    toplevel->setSurfaceRole(SurfaceWrapper::SurfaceRole::PrivilegedOverlay);
    const bool visibleWithShowOnAll = toplevel->isVisible();
    policy->refreshSurface(toplevel);
    const bool stillVisibleAfterRefresh = toplevel->isVisible();
    toplevel->setSurfaceRole(prevRole);
    const bool rehiddenAfterRevoke = !toplevel->isVisible();

    model->setVisible(wasVisible);
    const bool restored =
        toplevel->isVisible() == wasVisible && toplevel->showOnAllWorkspace() == wasOnAll;

    res->hidden_ws_show_on_all_restored =
        (hiddenOnInactiveWs && visibleWithShowOnAll && stillVisibleAfterRefresh
         && rehiddenAfterRevoke && restored)
            ? 1
            : 0;
}
