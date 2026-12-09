// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "core/rootsurfacecontainer.h"
#include "server-bridge.h"
#include "core/waylandserver.h"
#include "surface/surfacecontainer.h"
#include "surface/surfacewrapper.h"
#include "treeland-app-id-resolver-desktop-v2.h"
#include "workspace/workspace.h"
#include "session/session.h"
#include "session/sessionprelaunch.h"

#include "treelandconfig.hpp"

#include <QEventLoop>
#include <QPointer>
#include <QTimer>
#include <wbackend.h>
#include <wseat.h>
#include <wsurface.h>
#include <wsurfaceitem.h>

namespace {
constexpr auto TestAppId = "org.deepin.treeland.protocol.app-id-resolver";
constexpr auto MappedProbeAppId = "org.deepin.treeland.protocol.mapped-focus-probe";
constexpr int FocusTestTimeoutMs = 5000;

QPointer<SurfaceWrapper> g_splashWrapper;
QPointer<SurfaceWrapper> g_mappedSplash;
bool g_splashConfigReady = false;
bool g_splashFocusCapable = false;
int g_focusDisabledCount = 0;
int g_focusEnabledCount = 0;
bool g_splashMinimizeRoundtrip = false;

void waitForSplashTransition(SurfaceWrapper *wrapper)
{
    if (!wrapper->prelaunchSplash())
        return;
    QEventLoop loop;
    QObject::connect(wrapper, &SurfaceWrapper::prelaunchSplashChanged,
                     &loop, [wrapper, &loop] {
                         if (!wrapper->prelaunchSplash())
                             loop.quit();
                     });
    QTimer::singleShot(FocusTestTimeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
}

bool isTestSplash(const SurfaceWrapper *wrapper)
{
    return wrapper && wrapper->type() == SurfaceWrapper::Type::SplashScreen
        && wrapper->appId() == QLatin1String(TestAppId);
}

void recordSplash(SurfaceWrapper *wrapper)
{
    if (wrapper && wrapper->type() == SurfaceWrapper::Type::SplashScreen
        && wrapper->appId() == QLatin1String(MappedProbeAppId)) {
        g_mappedSplash = wrapper;
        return;
    }
    if (!isTestSplash(wrapper))
        return;
    g_splashWrapper = wrapper;
    g_splashFocusCapable = wrapper->hasFocusCapability();
    QObject::connect(wrapper, &SurfaceWrapper::hasFocusCapabilityChanged, wrapper, [wrapper] {
        if (wrapper->hasFocusCapability())
            ++g_focusEnabledCount;
        else
            ++g_focusDisabledCount;
    });
}

void enablePrelaunchSplash(WaylandServer *server)
{
    server->globalConfig()->setEnablePrelaunchSplash(true);
    g_splashConfigReady = true;
}
}

void protocol_test_setup(WaylandServer *server)
{
    add_headless_output(server->backend(), false);

    auto *config = server->globalConfig();
    if (config->isInitializeSucceeded()) {
        enablePrelaunchSplash(server);
    } else {
        QObject::connect(config,
                         &TreelandConfig::configInitializeSucceed,
                         server,
                         [server](auto *) { enablePrelaunchSplash(server); });
    }

    QObject::connect(server->workspace(), &SurfaceContainer::surfaceAdded,
                     server, recordSplash);
}

extern "C" bool protocol_test_ready(WaylandServer *server)
{
    return g_splashConfigReady && !server->rootSurfaceContainer()->outputs().isEmpty();
}

extern "C" void app_id_resolver_desktop_wait_for_splash(void *data)
{
    auto *created = static_cast<int *>(data);
    *created = g_splashWrapper ? 1 : 0;
    if (*created)
        return;

    QEventLoop eventLoop;
    QObject::connect(WaylandServer::instance()->workspace(),
                     &SurfaceContainer::surfaceAdded,
                     &eventLoop,
                     [&eventLoop, created](SurfaceWrapper *wrapper) {
                         if (isTestSplash(wrapper)) {
                             *created = 1;
                             eventLoop.quit();
                         }
                     });
    QTimer::singleShot(FocusTestTimeoutMs, &eventLoop, &QEventLoop::quit);
    eventLoop.exec();
}

extern "C" void app_id_resolver_desktop_read_state(void *data)
{
    app_id_resolver_desktop_state state {};
    auto *server = WaylandServer::instance();
    const auto surfaces = server->workspace()->surfaces();
    state.output_ready = !server->rootSurfaceContainer()->outputs().isEmpty() ? 1 : 0;
    state.workspace_surface_count = surfaces.size();
    state.splash_created = g_splashWrapper ? 1 : 0;
    state.splash_focus_capable = g_splashFocusCapable;
    state.focus_disabled_count = g_focusDisabledCount;
    state.focus_enabled_count = g_focusEnabledCount;
    state.splash_minimize_roundtrip = g_splashMinimizeRoundtrip;
    if (g_splashWrapper) {
        state.wrapper_in_workspace = surfaces.contains(g_splashWrapper) ? 1 : 0;
        state.wrapper_converted_to_xdg =
            g_splashWrapper->type() == SurfaceWrapper::Type::XdgToplevel ? 1 : 0;
        state.wrapper_app_id_matches =
            g_splashWrapper->appId() == QLatin1String(TestAppId) ? 1 : 0;
        state.native_focus_matches = g_splashWrapper->surface()
            && server->seat()->keyboardFocusSurface() == g_splashWrapper->surface();
    }
    *static_cast<app_id_resolver_desktop_state *>(data) = state;
}

extern "C" void app_id_resolver_desktop_wait_for_mapped_splash(void *data)
{
    auto *created = static_cast<int *>(data);
    *created = g_mappedSplash ? 1 : 0;
    if (g_mappedSplash)
        return;
    QEventLoop loop;
    QObject::connect(WaylandServer::instance()->workspace(), &SurfaceContainer::surfaceAdded,
                     &loop, [&loop](SurfaceWrapper *wrapper) {
                         if (wrapper->appId() == QLatin1String(MappedProbeAppId))
                             loop.quit();
                     });
    QTimer::singleShot(FocusTestTimeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    *created = g_mappedSplash ? 1 : 0;
}

// White-box probe: reusing the mapped shell is not a second production handoff.
// Destroy the probe here; its protocol resource no longer owns it after takeSplash().
extern "C" void app_id_resolver_desktop_probe_mapped_handoff(void *data)
{
    auto *state = static_cast<app_id_resolver_desktop_state *>(data);
    if (!g_splashWrapper || !g_splashWrapper->surface()
        || !g_splashWrapper->surface()->mapped() || !g_mappedSplash)
        return;

    auto *probe = g_mappedSplash.data();
    QList<bool> changes;
    bool prematureFocus = false;
    QObject observer;
    QObject::connect(probe, &SurfaceWrapper::hasFocusCapabilityChanged, &observer, [&] {
        changes.append(probe->hasFocusCapability());
        prematureFocus |= probe->hasFocusCapability() && !probe->surfaceItem();
    });
    auto *converted = WaylandServer::instance()->activeSession()->prelaunch()->takeSplash(
        QLatin1String(MappedProbeAppId), g_splashWrapper->shellSurface(),
        SurfaceWrapper::Type::XdgToplevel);
    state->mapped_handoff_notified = converted == probe && probe->hasFocusCapability()
        && changes == QList<bool>({false, true}) && !prematureFocus;
    waitForSplashTransition(probe);
    auto *server = WaylandServer::instance();
    state->mapped_handoff_qt_focus = !probe->prelaunchSplash() && probe->surfaceItem()
        && probe->surfaceItem()->isVisible() && probe->surfaceItem()->hasActiveFocus()
        && server->seat()->keyboardFocusSurface() == probe->surface();
    const auto countBeforeRemoval = server->workspace()->surfaces().size();
    server->rootSurfaceContainer()->destroyForSurface(probe);
    const auto surfaces = server->workspace()->surfaces();
    state->mapped_probe_removed = !surfaces.contains(probe)
        && surfaces.contains(g_splashWrapper) && surfaces.size() == countBeforeRemoval - 1;
    state->workspace_surface_count = surfaces.size();
    server->activateSurface(g_splashWrapper);
}

extern "C" void app_id_resolver_desktop_check_transition_focus(void *data)
{
    auto *state = static_cast<app_id_resolver_desktop_state *>(data);
    if (!g_splashWrapper)
        return;
    waitForSplashTransition(g_splashWrapper);
    state->transition_qt_focus = !g_splashWrapper->prelaunchSplash()
        && g_splashWrapper->surfaceItem() && g_splashWrapper->surfaceItem()->isVisible()
        && g_splashWrapper->surfaceItem()->hasActiveFocus();
    state->native_focus_matches = g_splashWrapper->surface()
        && WaylandServer::instance()->seat()->keyboardFocusSurface() == g_splashWrapper->surface();
}

extern "C" void app_id_resolver_desktop_check_splash_minimize(void *data)
{
    if (!g_splashWrapper)
        return;
    g_splashWrapper->minimize(false);
    const bool lostFocus = g_splashWrapper->isMinimized()
        && !g_splashWrapper->hasFocusCapability() && !g_splashWrapper->hasActiveCapability();
    g_splashWrapper->restoreFromMinimized(false);
    const bool regainedFocus = !g_splashWrapper->isMinimized()
        && g_splashWrapper->hasFocusCapability() && g_splashWrapper->hasActiveCapability()
        && g_splashWrapper->prelaunchSplash()
        && g_splashWrapper->prelaunchSplash()->hasActiveFocus();
    g_splashMinimizeRoundtrip = lostFocus && regainedFocus;
    app_id_resolver_desktop_read_state(data);
}

extern "C" void app_id_resolver_desktop_count_test_wrappers(void *data)
{
    int count = 0;
    for (auto *wrapper : WaylandServer::instance()->workspace()->surfaces()) {
        if (wrapper->appId() == QLatin1String(TestAppId)
            || wrapper->appId() == QLatin1String(MappedProbeAppId))
            ++count;
    }
    *static_cast<int *>(data) = count;
}
