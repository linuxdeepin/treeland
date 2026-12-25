// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "core/shellhandler.h"
#include "core/rootsurfacecontainer.h"
#include "server-bridge.h"
#include "core/waylandserver.h"
#include "output/output.h"
#include "output/outputmanager.h"
#include "showdesktop/showdesktop.h"
#include "desktop/desktopenvironment.h"
#include "session/sessionoutputmanager.h"
#include "session/layershellarrangecoordinator.h"
#include "surface/surfacewrapper.h"
#include "wlr-layer-shell-unstable-v1.h"
#include <wlayersurface.h>
#include <woutput.h>
#include <wlr_all.h>
#include <QPointer>
#include <QSignalSpy>

namespace {
QPointer<SurfaceWrapper> g_wrapper;
QPointer<SurfaceWrapper> g_parent_popup;
QPointer<SurfaceWrapper> g_child_popup;
QPointer<SurfaceWrapper> g_window;

void onSurfaceWrapperAdded(SurfaceWrapper *wrapper)
{
    if (wrapper->type() == SurfaceWrapper::Type::Layer) {
        auto *layer = qobject_cast<WLayerSurface *>(wrapper->shellSurface());
        if (!g_wrapper && layer && layer->scope() == QLatin1String("protocol-test"))
            g_wrapper = wrapper;

    } else if (wrapper->type() == SurfaceWrapper::Type::XdgPopup) {
        auto *parent = wrapper->parentSurface();
        if (parent && parent->type() == SurfaceWrapper::Type::Layer)
            g_parent_popup = wrapper;
        else if (parent && parent->type() == SurfaceWrapper::Type::XdgPopup)
            g_child_popup = wrapper;
    } else {
        g_window = wrapper;
    }
}

void onSurfaceWrapperAboutToRemove(SurfaceWrapper *wrapper)
{
    if (wrapper == g_wrapper)
        g_wrapper = nullptr;
    if (wrapper == g_parent_popup)
        g_parent_popup = nullptr;
    if (wrapper == g_child_popup)
        g_child_popup = nullptr;
    if (wrapper == g_window)
        g_window = nullptr;
}
}
void protocol_test_setup(WaylandServer *server) {
    add_headless_output(server->backend(), false);
    QObject::connect(server->shellHandler(), &ShellHandler::surfaceWrapperAdded, server,
                     onSurfaceWrapperAdded);
    QObject::connect(server->shellHandler(), &ShellHandler::surfaceWrapperAboutToRemove, server,
                     onSurfaceWrapperAboutToRemove);
}
extern "C" void layer_shell_read_state(void *data) {
    layer_shell_server_state state {};
    auto *layer = g_wrapper ? qobject_cast<WLayerSurface *>(g_wrapper->shellSurface()) : nullptr;
    state.wrapper = layer != nullptr;
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    state.container = g_wrapper && g_wrapper->parentItem() == root;
    if (layer) { state.layer = (int)layer->layer(); state.anchor = layer->ancher().toInt(); state.exclusive_zone = layer->exclusiveZone(); state.top_margin = layer->topMargin(); state.keyboard_exclusive = layer->keyboardInteractivity() == WLayerSurface::KeyboardInteractivity::Exclusive; }
    // The test relies on the layer surface living on the primary output, which is
    // the output the removal below destroys.
    state.on_primary = g_wrapper && g_wrapper->ownsOutput() == root->primaryOutput()
        && g_wrapper->stackingLayer() == StackingLayer::LayerTop;
    auto *seat = root->getSeatContainerOrDefault();
    state.focused = seat && seat->keyboardFocusSurface() == g_wrapper;
    *static_cast<layer_shell_server_state *>(data) = state;
}
// Destroys the primary output from the compositor thread. wlr_output_destroy()
// drives the same WBackend::outputRemoved() -> OutputManager::outputRemoved()
// chain as a DRM unplug or a VT switch: every output's layer surfaces are torn
// down, layer surfaces created without an output are re-homed to the primary
// output (which must never be the output being removed), and the windows of the
// removed output have to follow the new primary.
extern "C" void layer_shell_remove_primary_output(void *data) {
    layer_shell_output_removal_state state {};
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    state.primary_before = root->primaryOutput() != nullptr;
    state.outputs_before = root->outputs().size();
    for (auto *o : root->outputs()) {
        if (o != root->primaryOutput() || !o->output())
            continue;
        auto *handle = o->output()->handle();
        wlr_output_destroy(handle);
        break;
    }
    state.primary_after = root->primaryOutput() != nullptr;
    state.outputs_after = root->outputs().size();
    *static_cast<layer_shell_output_removal_state *>(data) = state;
}
extern "C" void layer_shell_add_output(void *data) {
    layer_shell_output_removal_state state {};
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    const auto before = root->outputs().size();
    QSignalSpy inserted(qobject_cast<QAbstractItemModel *>(root->outputModel()),
                        &QAbstractItemModel::rowsInserted);
    // A newly named output is registered only once its per-output DConfig is
    // ready, which can be asynchronous; wait for the model instead of assuming
    // the add completed. The add itself re-runs output assignment for every
    // surface, the path that used to read the Output the previous removal had
    // already deleted.
    add_headless_output(WaylandServer::instance()->backend(), false);
    if (root->outputs().size() == before)
        inserted.wait(5000);
    state.outputs_after = root->outputs().size();
    state.primary_after = root->primaryOutput() != nullptr;
    *static_cast<layer_shell_output_removal_state *>(data) = state;
}
extern "C" void layer_shell_read_window_state(void *data) {
    layer_shell_window_state state {};
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    state.mapped = g_window && g_window->shellSurface();
    if (g_window) {
        auto *owns = g_window->ownsOutput();
        state.owns_output = owns != nullptr;
        state.owns_primary = owns && owns == root->primaryOutput();
        state.inside_own_output = owns && owns->geometry().contains(g_window->geometry().center());
    }
    *static_cast<layer_shell_window_state *>(data) = state;
}
extern "C" void layer_shell_read_band_state(void *data) {
    auto *state = static_cast<layer_shell_band_state *>(data);
    *state = {};
    auto *root = WaylandServer::instance()->rootSurfaceContainer();
    if (!root)
        return;
    // Look the hotplug surface up by its layer-shell scope so no capture-time
    // race can hide it: the wrapper stays in the flat root registry.
    SurfaceWrapper *found = nullptr;
    for (SurfaceWrapper *wrapper : root->surfaces()) {
        if (!wrapper || wrapper->type() != SurfaceWrapper::Type::Layer)
            continue;
        auto *layerSurface = qobject_cast<WLayerSurface *>(wrapper->shellSurface());
        if (layerSurface && layerSurface->scope() == QLatin1String("protocol-test-hotplug")) {
            found = wrapper;
            break;
        }
    }
    if (!found)
        return;
    state->wrapper_valid = 1;
    state->layer_band = static_cast<int>(found->stackingLayer());
    state->owns_primary = found->ownsOutput() == root->primaryOutput();
    state->outputs_count = found->outputs().size();
    state->outputs_consistent = found->outputs().size() == 1
        && found->ownsOutput() && found->ownsOutput()->output()
        && found->outputs().first() == found->ownsOutput()->output();
}
extern "C" void layer_shell_read_exclusive_zone_state(void *data) {
    layer_shell_exclusive_zone_state state {};
    if (g_window && g_window->ownsOutput()) {
        auto *out = g_window->ownsOutput();
        const auto valid = out->validGeometry();
        state.output_top_exclusive = out->exclusiveZone().top();
        state.valid_top = qRound(valid.top());
        state.normal_y = qRound(g_window->y());
    }
    *static_cast<layer_shell_exclusive_zone_state *>(data) = state;
}
extern "C" void layer_shell_simulate_drag_near_top(void *data) {
    if (auto *root = WaylandServer::instance()->rootSurfaceContainer(); g_window && root) {
        g_window->setPositionAutomatic(false);
        g_window->setPosition(QPointF(100, 20));
        root->ensureSurfaceNormalPositionValid(g_window);
    }
    if (data)
        layer_shell_read_exclusive_zone_state(data);
}
extern "C" void layer_shell_read_popup_state(void *data) {
    layer_shell_popup_state state {};
    auto *layer = g_parent_popup ? g_parent_popup->parentSurface() : nullptr;
    auto *output = layer ? layer->ownsOutput() : nullptr;
    if (output && layer && g_parent_popup) {
        const QRectF outGeo = output->geometry();
        const QRectF layerGeo = layer->geometry();
        const QRectF parentGeo = g_parent_popup->normalGeometry();
        state.ready = 1;
        state.output_x = qRound(outGeo.x());
        state.output_y = qRound(outGeo.y());
        state.output_w = qRound(outGeo.width());
        state.output_h = qRound(outGeo.height());
        state.layer_x = qRound(layerGeo.x());
        state.layer_y = qRound(layerGeo.y());
        state.layer_w = qRound(layerGeo.width());
        state.layer_h = qRound(layerGeo.height());
        state.parent_x = qRound(parentGeo.x());
        state.parent_y = qRound(parentGeo.y());
        state.parent_w = qRound(parentGeo.width());
        state.parent_h = qRound(parentGeo.height());
        if (g_child_popup) {
            const QRectF childGeo = g_child_popup->normalGeometry();
            state.child_ready = 1;
            state.child_x = qRound(childGeo.x());
            state.child_y = qRound(childGeo.y());
            state.child_w = qRound(childGeo.width());
            state.child_h = qRound(childGeo.height());
        }
    }
    *static_cast<layer_shell_popup_state *>(data) = state;
}
extern "C" void layer_shell_read_panel_state(void *data) {
    auto *query = static_cast<layer_shell_panel_query *>(data);
    const QString scope = QString::fromUtf8(query->scope);
    query->found = 0;
    query->x = query->y = query->w = query->h = 0;
    query->output_w = query->output_h = 0;
    query->ez_left = query->ez_top = query->ez_right = query->ez_bottom = 0;
    query->valid_x = query->valid_y = query->valid_w = query->valid_h = 0;

    auto *server = WaylandServer::instance();
    auto *root = server ? server->rootSurfaceContainer() : nullptr;
    if (!root)
        return;

    Output *primary = root->primaryOutput();
    if (primary) {
        const QRectF outGeo = primary->geometry();
        query->output_w = qRound(outGeo.width());
        query->output_h = qRound(outGeo.height());
        if (auto *active = server->desktop()) {
            if (auto *so = active->outputs()->outputState(primary)) {
                const QMargins ez = so->exclusiveZone();
                const QRectF valid = so->validGeometry();
                query->ez_left = ez.left();
                query->ez_top = ez.top();
                query->ez_right = ez.right();
                query->ez_bottom = ez.bottom();
                query->valid_x = qRound(valid.x());
                query->valid_y = qRound(valid.y());
                query->valid_w = qRound(valid.width());
                query->valid_h = qRound(valid.height());
            }
        }
    }

    for (SurfaceWrapper *wrapper : root->surfaces()) {
        if (!wrapper || wrapper->type() != SurfaceWrapper::Type::Layer)
            continue;
        auto *layer = qobject_cast<WLayerSurface *>(wrapper->shellSurface());
        if (!layer || layer->scope() != scope)
            continue;
        const QRectF geo = wrapper->geometry();
        query->found = 1;
        query->x = qRound(geo.x());
        query->y = qRound(geo.y());
        query->w = qRound(geo.width());
        query->h = qRound(geo.height());
        break;
    }
}
extern "C" void layer_shell_test_move_surfaces_coalesce(void *data) {
    layer_shell_migration_state state {};
    auto *server = WaylandServer::instance();
    auto *root = server ? server->rootSurfaceContainer() : nullptr;
    auto *coordinator = server ? server->layerShellArrangeCoordinator() : nullptr;
    if (!root || !coordinator) {
        *static_cast<layer_shell_migration_state *>(data) = state;
        return;
    }

    Output *source = root->primaryOutput();
    Output *target = nullptr;
    for (Output *out : root->outputs()) {
        if (out && out != source && out->output()) {
            target = out;
            break;
        }
    }

    SurfaceWrapper *migA = nullptr;
    SurfaceWrapper *migB = nullptr;
    for (SurfaceWrapper *wrapper : root->surfaces()) {
        if (!wrapper || wrapper->type() != SurfaceWrapper::Type::Layer)
            continue;
        auto *layer = qobject_cast<WLayerSurface *>(wrapper->shellSurface());
        if (!layer)
            continue;
        if (layer->scope() == QLatin1String("p4-mig-a"))
            migA = wrapper;
        else if (layer->scope() == QLatin1String("p4-mig-b"))
            migB = wrapper;
    }

    if (source && target && migA && migB) {
        state.ready = 1;
        const uint64_t before = coordinator->flushCount();
        root->moveSurfacesToOutput({ migA, migB }, target, source);
        state.flush_delta = static_cast<unsigned long long>(coordinator->flushCount() - before);
        state.both_moved = (migA->ownsOutput() == target && migB->ownsOutput() == target);
    }

    *static_cast<layer_shell_migration_state *>(data) = state;
}
extern "C" void layer_shell_test_show_desktop(void *data) {
    layer_shell_show_desktop_state state {};
    auto *server = WaylandServer::instance();
    auto *outMgr = server ? server->outputHardware() : nullptr;
    if (!server || !outMgr || !g_wrapper || !g_window) {
        *static_cast<layer_shell_show_desktop_state *>(data) = state;
        return;
    }

    state.ready = 1;
    state.layer_in_workspace_surfaces = outMgr->workspaceSurfaces().contains(g_wrapper);
    state.layer_visible_before = g_wrapper->isVisible();
    state.window_visible_before = g_window->isVisible();

    server->setShowDesktopState(ShowDesktop::State::Show);
    state.layer_visible_during = g_wrapper->isVisible();
    state.window_visible_during = g_window->isVisible();

    server->setShowDesktopState(ShowDesktop::State::Normal);
    state.layer_visible_after = g_wrapper->isVisible();
    state.window_visible_after = g_window->isVisible();

    *static_cast<layer_shell_show_desktop_state *>(data) = state;
}
