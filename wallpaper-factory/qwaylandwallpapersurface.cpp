// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "qwaylandwallpapersurface_p.h"
#include "qwaylandwallpapershellintegration_p.h"

#include <QtWaylandClient/private/qwaylandwindow_p.h>
#include <QtWaylandClient/private/qwaylandsurface_p.h>

QWaylandWallpaperSurface::QWaylandWallpaperSurface(QWaylandWallpaperShellIntegration *shell,
                                QtWaylandClient::QWaylandWindow *window)
    : QtWaylandClient::QWaylandShellSurface(window)
    , QtWayland::treeland_wallpaper_surface_v1()
    , m_shell(shell)
    , m_interface(WallpaperWindow::get(window->window()))
    , m_window(window)
{
    init(shell->get_treeland_wallpaper_surface(window->waylandSurface()->object(), m_interface->source()));
    connect(m_interface, &WallpaperWindow::loadFailed, this, [this] {
        source_failed(error_invalid_source);
    });
    if (m_interface->loaded()) {
        onFileLoaded();
    } else {
        connect(m_interface,
                &WallpaperWindow::loadedChanged,
                this,
                &QWaylandWallpaperSurface::onFileLoaded,
                Qt::SingleShotConnection);
    }
}

QWaylandWallpaperSurface::~QWaylandWallpaperSurface()
{
    destroy();
}

void QWaylandWallpaperSurface::treeland_wallpaper_surface_v1_position(wl_fixed_t position)
{
    Q_EMIT m_interface->positionChanged(wl_fixed_to_double(position));
}

void QWaylandWallpaperSurface::treeland_wallpaper_surface_v1_pause()
{
    Q_EMIT m_interface->playChanged(false);
}

void QWaylandWallpaperSurface::treeland_wallpaper_surface_v1_play()
{
    Q_EMIT m_interface->playChanged(true);
}

void QWaylandWallpaperSurface::treeland_wallpaper_surface_v1_slow_down(uint32_t duration)
{
    Q_EMIT m_interface->slowDownChanged(duration);
}

void QWaylandWallpaperSurface::treeland_wallpaper_surface_v1_set_playback_rate(wl_fixed_t rate)
{
    Q_EMIT m_interface->playbackRateChanged(wl_fixed_to_double(rate));
}

void QWaylandWallpaperSurface::treeland_wallpaper_surface_v1_pointer_position(wl_fixed_t x,
                                                                            wl_fixed_t y,
                                                                            uint32_t inside)
{
    Q_EMIT m_interface->pointerPositionChanged(wl_fixed_to_double(x), wl_fixed_to_double(y), inside);
}

void QWaylandWallpaperSurface::treeland_wallpaper_surface_v1_desktop_press(wl_fixed_t x, wl_fixed_t y)
{
    Q_EMIT m_interface->desktopPressed(wl_fixed_to_double(x), wl_fixed_to_double(y));
}

void QWaylandWallpaperSurface::onFileLoaded()
{
    ready();
    if (m_interface->pointerTracking() && QtWayland::treeland_wallpaper_surface_v1::version() >= 2)
        set_pointer_tracking(m_interface->tracksPress() ? tracking_mode_interactive
                                                       : tracking_mode_position);
}
