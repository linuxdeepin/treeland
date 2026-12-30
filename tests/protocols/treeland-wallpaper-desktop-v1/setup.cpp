// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "modules/wallpaper/wallpapermanagerinterfacev1.h"
#include "modules/wallpaper/wallpapershellinterfacev1.h"
#include "server-bridge.h"
#include "core/rootsurfacecontainer.h"
#include "core/waylandserver.h"
#include "desktop/desktopenvironment.h"
#include "output/output.h"
#include "treelanduserconfig.hpp"
#include "workspace/workspace.h"
#include "session/session.h"
#include "session/sessionmanager.h"
#include "wallpaper/wallpaperlauncher.h"
#include <wsocket.h>
#include "treeland-wallpaper-desktop-v1.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QMetaObject>

#include <pwd.h>
#include <unistd.h>

namespace {
constexpr auto kWallpaperSource = "/tmp/treeland-protocol-wallpaper-red";
std::shared_ptr<Session> shaderSession;
std::unique_ptr<WallpaperLauncher> shaderFactory;

void flushUserConfig(TreelandUserConfig *config)
{
    if (!config || !config->config())
        return;
    QMetaObject::invokeMethod(config->config(), [] {}, Qt::BlockingQueuedConnection);
    QMetaObject::invokeMethod(config->config(), [] {}, Qt::BlockingQueuedConnection);
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
}
}

void protocol_test_setup(WaylandServer *server)
{
    auto *sessions = server->sessionManager();
    if (const auto *account = getpwuid(getuid())) {
        const auto username = QString::fromLocal8Bit(account->pw_name);
        shaderSession = sessions->sessionForUser(username);
        if (!shaderSession)
            shaderSession = sessions->ensureSession(QStringLiteral("wallpaper-shader-test"), username);
    }
}

extern "C" bool protocol_test_ready(WaylandServer *server)
{
    auto *desktop = server->desktop();
    auto *config = desktop ? desktop->config() : nullptr;
#if TREELANDUSERCONFIG_DCONFIG_FILE_VERSION_MINOR > 0
    const bool configReady = config && config->isInitializeSucceeded();
#else
    const bool configReady = config && config->isInitializeSucceed();
#endif
    if (!configReady)
        return false;
    // Drain any queued DConfig echoes from initial defaultWallpaperConfig() /
    // ensureWallpaperConfigForOutput() before the client updates wallpaper state.
    flushUserConfig(config);
    const auto &outputs = server->rootSurfaceContainer()->outputs();
    return !outputs.isEmpty() && outputs.first() && outputs.first()->output()
        && !server->currentWorkspaceWallpaper(outputs.first()->output()).isEmpty();
}

extern "C" void wallpaper_desktop_start_factory(void *data)
{
    if (!shaderSession)
        return;
    auto *server = WaylandServer::instance();
    auto *socket = shaderSession->socket();
    socket->setEnabled(true);
    auto *wallpaper = shaderSession->wallpaperManager();
    wallpaper->refresh();
    for (auto *output : server->outputs())
        wallpaper->ensureWallpaperConfigForOutput(output);
    flushUserConfig(shaderSession->config());
    auto &path = *static_cast<wallpaper_shader_socket *>(data);
    qstrncpy(path.name, socket->fullServerName().toUtf8().constData(), sizeof(path.name));

    qputenv("QT_QUICK_BACKEND", "software");
    shaderFactory = std::make_unique<WallpaperLauncher>(server->sessionManager()->globalSession()->socket());
    shaderFactory->start();
}

extern "C" void wallpaper_desktop_set_playback(void *data)
{
    const auto &options = *static_cast<wallpaper_playback_options *>(data);
    auto *config = WaylandServer::instance()->desktop()->config();
    config->setWallpaperPlayback(options.always_play ? QStringLiteral("loop") : QStringLiteral("unlock-animation"));
    config->setWallpaperPauseOnMaximized(options.pause_on_maximized);
    flushUserConfig(config);
}

extern "C" void wallpaper_desktop_switch_workspace(void *data)
{
    auto *workspace = WaylandServer::instance()->desktop()->workspace();
    workspace->setCurrentIndex(*static_cast<int *>(data));
}

extern "C" void wallpaper_desktop_read_state(void *data)
{
    wallpaper_desktop_state state {};
    auto *server = WaylandServer::instance();
    auto *shellSurface = TreelandWallpaperSurfaceInterfaceV1::get(
        QString::fromLatin1(kWallpaperSource));
    state.shell_surface_registered = shellSurface ? 1 : 0;
    if (!shellSurface) {
        *static_cast<wallpaper_desktop_state *>(data) = state;
        return;
    }

    auto *surface = shellSurface->wSurface();

    auto *managerWallpaper =
        TreelandWallpaperInterfaceV1::getReferenceWallpaperInterfaceFromSurface(surface);
    state.manager_reference_matched = managerWallpaper ? 1 : 0;
    auto *output = managerWallpaper ? managerWallpaper->wOutput() : nullptr;
    state.output_matched = output ? 1 : 0;
    state.manager_configured = output
            && server->currentWorkspaceWallpaper(output) == QString::fromLatin1(kWallpaperSource)
        ? 1
        : 0;

    *static_cast<wallpaper_desktop_state *>(data) = state;
}
