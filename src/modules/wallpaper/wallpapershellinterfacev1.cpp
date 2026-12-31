// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wallpapersurface.h"
#include "wallpapershellinterfacev1.h"
#include "qwayland-server-treeland-wallpaper-shell-unstable-v1.h"
#include "core/rootsurfacecontainer.h"
#include "core/waylandserver.h"
#include "greeter/greeterproxy.h"
#include "wallpaper/wallpaperlauncher.h"
#include "wallpaper/wallpapermanager.h"
#include "workspace/workspace.h"

#include <wcursor.h>
#include <QPointer>
#include <QSet>

static QList<TreelandWallpaperSurfaceInterfaceV1 *> s_wallpaperSurfaces;

class TreelandWallpaperShellInterfaceV1Private : public QtWaylandServer::treeland_wallpaper_shell_v1
{
public:
    TreelandWallpaperShellInterfaceV1Private(TreelandWallpaperShellInterfaceV1 *_q);
    wl_global *global() const;

    TreelandWallpaperShellInterfaceV1 *q = nullptr;
    QList<QString> producedWallpapers;

protected:
    void destroy(Resource *resource) override;
    void get_treeland_wallpaper_surface(Resource *resource,
                                        uint32_t id,
                                        struct ::wl_resource *surface,
                                        const QString &file_source) override;
};

TreelandWallpaperShellInterfaceV1Private::TreelandWallpaperShellInterfaceV1Private(TreelandWallpaperShellInterfaceV1 *_q)
    : QtWaylandServer::treeland_wallpaper_shell_v1()
    , q(_q)
{
}

wl_global *TreelandWallpaperShellInterfaceV1Private::global() const
{
    return m_global;
}

void TreelandWallpaperShellInterfaceV1Private::destroy(Resource *resource)
{
    wl_resource_destroy(resource->handle);
}

void TreelandWallpaperShellInterfaceV1Private::get_treeland_wallpaper_surface(Resource *resource,
                                                                              uint32_t id,
                                                                              wl_resource *surface,
                                                                              const QString &file_source)
{
    if (!surface) {
        wl_resource_post_error(resource->handle, 0, "surface resource is NULL!");
        return;
    }

    producedWallpapers.append(file_source);
    wl_resource *surfaceResource = wl_resource_create(resource->client(),
                                                      &treeland_wallpaper_surface_v1_interface,
                                                      resource->version(),
                                                      id);
    if (!surfaceResource) {
        wl_client_post_no_memory(resource->client());
        return;
    }

    auto wallpaperSurface = new TreelandWallpaperSurfaceInterfaceV1(surface, file_source, surfaceResource);
    s_wallpaperSurfaces.append(wallpaperSurface);

    QObject::connect(wallpaperSurface, &TreelandWallpaperSurfaceInterfaceV1::beforeDestroy, [wallpaperSurface, this]() {
        s_wallpaperSurfaces.removeOne(wallpaperSurface);
        producedWallpapers.removeOne(wallpaperSurface->source());
    });

    Q_EMIT q->wallpaperSurfaceAdded(wallpaperSurface);
}

TreelandWallpaperShellInterfaceV1::TreelandWallpaperShellInterfaceV1(QObject *parent)
    : QObject(parent)
    , d(new TreelandWallpaperShellInterfaceV1Private(this))
{
}

QList<QString> TreelandWallpaperShellInterfaceV1::producedWallpapers() const
{
    return d->producedWallpapers;
}

TreelandWallpaperShellInterfaceV1::~TreelandWallpaperShellInterfaceV1() = default;

void TreelandWallpaperShellInterfaceV1::create(WServer *server)
{
    d->init(server->handle(), InterfaceVersion);
}

void TreelandWallpaperShellInterfaceV1::destroy([[maybe_unused]] WServer *server)
{
    d->globalRemove();
}

wl_global *TreelandWallpaperShellInterfaceV1::global() const
{
    return d->global();
}

QByteArrayView TreelandWallpaperShellInterfaceV1::interfaceName() const
{
    return d->interfaceName();
}

class TreelandWallpaperSurfaceInterfaceV1Private : public QtWaylandServer::treeland_wallpaper_surface_v1
{
public:
    TreelandWallpaperSurfaceInterfaceV1Private(TreelandWallpaperSurfaceInterfaceV1 *_q,
                                               const QString &source,
                                               wl_resource *surface,
                                               wl_resource *_resource);

    TreelandWallpaperSurfaceInterfaceV1 *q;
    wl_resource *surfaceResource = nullptr;
    wl_resource *resource = nullptr;
    WallpaperSurface *surface = nullptr;
    QString wallpaperSource;
    bool wallpaperReady = false;
    QSet<const WallpaperItem *> players;
    std::unique_ptr<QObject> tracking;
    QMetaObject::Connection pointerMotion;
    QMetaObject::Connection workspaceChanged;
    QList<QPointer<Output>> activeOutputs;
    bool explicitlyUnmapped = false;
    bool pointerInside = false;
    bool tracksPress = false;

protected:
    void destroy_resource(Resource *resource) override;
    void destroy(Resource *resource) override;
    void source_failed(Resource *resource,
                                                     uint32_t error) override;
    void ready(Resource *resource) override;
    void set_pointer_tracking(Resource *, uint32_t mode) override
    {
        tracksPress = mode == tracking_mode_interactive;
        q->setPointerTracking(mode == tracking_mode_position || tracksPress);
    }
};

TreelandWallpaperSurfaceInterfaceV1Private::TreelandWallpaperSurfaceInterfaceV1Private(TreelandWallpaperSurfaceInterfaceV1 *_q,
                                                                                       const QString &source,
                                                                                       wl_resource *surface,
                                                                                       wl_resource *_resource)
    : QtWaylandServer::treeland_wallpaper_surface_v1(_resource)
    , q(_q)
    , surfaceResource(surface)
    , resource(_resource)
    , wallpaperSource(source)
{
}

void TreelandWallpaperSurfaceInterfaceV1Private::destroy_resource([[maybe_unused]] Resource *resource)
{
    Q_EMIT q->beforeDestroy();
    delete q;
}

void TreelandWallpaperSurfaceInterfaceV1Private::destroy(Resource *resource)
{
    wl_resource_destroy(resource->handle);
}

void TreelandWallpaperSurfaceInterfaceV1Private::source_failed([[maybe_unused]] Resource *resource,
                                                               uint32_t error)
{
    q->setPointerTracking(false);
    Q_EMIT q->failed(error);
}

void TreelandWallpaperSurfaceInterfaceV1Private::ready([[maybe_unused]] Resource *resource)
{
    if (wallpaperReady || !q->wSurface()) {
        return;
    }

    const auto markReady = [this] {
        wallpaperReady = true;
        Q_EMIT q->ready();
    };

    if (q->wSurface()->mapped() || !q->wSurface()->bufferSize().isEmpty()) {
        markReady();
    } else {
        QObject::connect(q->wSurface(), &WSurface::commit, q, [markReady](quint32) {
            markReady();
        }, Qt::SingleShotConnection);
    }
}

void TreelandWallpaperSurfaceInterfaceV1::setPointerTracking(bool enabled)
{
    if (!enabled) {
        d->tracksPress = false;
        d->tracking.reset();
        d->pointerMotion = {};
        d->workspaceChanged = {};
        d->activeOutputs.clear();
        d->pointerInside = false;
        return;
    }
    if (d->tracking || !d->surfaceResource || wl_resource_get_version(d->resource) < 2
        || !WallpaperLauncher::isFactoryClient(client()))
        return;

    auto *server = WaylandServer::instance();
    d->tracking = std::make_unique<QObject>();
    auto *context = d->tracking.get();
    const auto refresh = [this] { refreshPointerTracking(); };
    connect(this, &TreelandWallpaperSurfaceInterfaceV1::ready, context, refresh);
    connect(wSurface(), &WSurface::outputEntered, context, refresh);
    connect(wSurface(), &WSurface::outputLeave, context, refresh);
    connect(wSurface(), &WSurface::mappedChanged, context, [this] {
        d->explicitlyUnmapped = !wSurface()->mapped();
        refreshPointerTracking();
    });
    // Wallpaper wl_surfaces can carry buffers without a mapped shell role.
    connect(wSurface(), &WSurface::commit, context, [this, buffered = !wSurface()->bufferSize().isEmpty()]() mutable {
        const bool hasBuffer = !wSurface()->bufferSize().isEmpty();
        if (buffered != hasBuffer) {
            buffered = hasBuffer;
            refreshPointerTracking();
        }
    });
    connect(server, &WaylandServer::currentModeChanged, context, refresh);
    connect(server, &WaylandServer::wallpaperChanged, context, refresh);
    connect(server, &WaylandServer::desktopPressed, context, [this] {
        if (d->tracksPress && !d->activeOutputs.isEmpty())
            updatePointerPosition(true);
    });
    if (server->m_greeterProxy)
        connect(server->m_greeterProxy, &GreeterProxy::lockChanged, context, refresh);
    const auto bindWorkspace = [this, server, context, refresh] {
        disconnect(d->workspaceChanged);
        if (auto *workspace = server->workspace())
            d->workspaceChanged = connect(workspace, &Workspace::currentIndexChanged, context, refresh);
        refresh();
    };
    connect(server, &WaylandServer::activeSessionChanged, context, bindWorkspace);
    connect(server, &WaylandServer::workspaceChanged, context, bindWorkspace);
    bindWorkspace();
}

void TreelandWallpaperSurfaceInterfaceV1::refreshPointerTracking()
{
    auto *server = WaylandServer::instance();
    auto *manager = server->wallpaperManager();
    d->activeOutputs.clear();
    if (manager && wallpaperReady() && !d->players.isEmpty()
        && !d->explicitlyUnmapped && !wSurface()->bufferSize().isEmpty()
        && server->isNormalOrMultitaskview()
        && (!server->m_greeterProxy || !server->m_greeterProxy->isLocked())
        && get(d->wallpaperSource) == this) {
        for (auto *output : server->outputs()) {
            if (wSurface()->outputs().contains(output->output())
                && manager->hasCurrentShader(output->output(), d->wallpaperSource))
                d->activeOutputs.append(output);
        }
    }
    if (!d->activeOutputs.isEmpty()) {
        if (!d->pointerMotion) {
            d->pointerMotion = connect(server->rootSurfaceContainer()->cursor(), &WCursor::positionChanged,
                                       d->tracking.get(), [this] { updatePointerPosition(); });
        }
        updatePointerPosition();
        return;
    }
    disconnect(d->pointerMotion);
    d->pointerMotion = {};
    if (d->pointerInside) {
        d->pointerInside = false;
        d->send_pointer_position(0, 0, 0);
    }
}

void TreelandWallpaperSurfaceInterfaceV1::updatePointerPosition(bool press)
{
    auto *server = WaylandServer::instance();
    auto *manager = server->wallpaperManager();
    if (!manager || !server->isNormalOrMultitaskview()
        || (server->m_greeterProxy && server->m_greeterProxy->isLocked()))
        return;
    auto *root = server->rootSurfaceContainer();
    const auto pos = root->cursor()->position();
    auto *output = root->outputAt(pos);
    if (output && d->activeOutputs.contains(output)) {
        const auto rect = output->geometry();
        if (!rect.isEmpty() && rect.contains(pos)) {
            const auto local = pos - rect.topLeft();
            const auto x = wl_fixed_from_double(local.x() / rect.width());
            const auto y = wl_fixed_from_double(local.y() / rect.height());
            if (press) {
                d->send_desktop_press(x, y);
            } else {
                d->send_pointer_position(x, y, 1);
                d->pointerInside = true;
            }
            return;
        }
    }
    if (d->pointerInside) {
        d->pointerInside = false;
        d->send_pointer_position(0, 0, 0);
    }
}

TreelandWallpaperSurfaceInterfaceV1::~TreelandWallpaperSurfaceInterfaceV1()
{
    // Owner rule: this object created the WallpaperSurface, release it (no
    // QObject parent anymore).
    delete d->surface;
}

WSurface *TreelandWallpaperSurfaceInterfaceV1::wSurface() const
{
    return d->surfaceResource ? WSurface::fromHandle(wlr_surface_from_resource(d->surfaceResource)) : nullptr;
}

QString TreelandWallpaperSurfaceInterfaceV1::source() const
{
    return d->wallpaperSource;
}

wl_client *TreelandWallpaperSurfaceInterfaceV1::client()
{
    return d->resource->client;
}

wl_resource *TreelandWallpaperSurfaceInterfaceV1::surfaceResource()
{
    return d->surfaceResource;
}

TreelandWallpaperSurfaceInterfaceV1 *TreelandWallpaperSurfaceInterfaceV1::get(WSurface *surface)
{
    for (TreelandWallpaperSurfaceInterfaceV1 *surfaceInterface : std::as_const(s_wallpaperSurfaces)) {
        if (surfaceInterface->wSurface() == surface) {
            return surfaceInterface;
        }
    }

    return nullptr;
}

TreelandWallpaperSurfaceInterfaceV1 *TreelandWallpaperSurfaceInterfaceV1::get(const QString &source)
{
    for (TreelandWallpaperSurfaceInterfaceV1 *surfaceInterface : std::as_const(s_wallpaperSurfaces)) {
        if (surfaceInterface->source() == source) {
            return surfaceInterface;
        }
    }

    return nullptr;
}

void TreelandWallpaperSurfaceInterfaceV1::requestPlayback(const WallpaperItem *item, bool play)
{
    // A single factory surface may be used on several outputs and the lock screen.
    if (play)
        d->players.insert(item);
    else
        d->players.remove(item);
    setPlay(!d->players.isEmpty());
    if (d->tracking)
        refreshPointerTracking();
}

void TreelandWallpaperSurfaceInterfaceV1::setPlay(bool value)
{
    if (value) {
        d->send_play();
    } else {
        d->send_pause();
    }
}

void TreelandWallpaperSurfaceInterfaceV1::slowDown(uint32_t duration)
{
    if (d->players.isEmpty()) {
        d->send_play();
        d->send_slow_down(duration);
    }
}

bool TreelandWallpaperSurfaceInterfaceV1::wallpaperReady()
{
    return d->wallpaperReady;
}

TreelandWallpaperSurfaceInterfaceV1::TreelandWallpaperSurfaceInterfaceV1(wl_resource *surface,
                                                                         const QString &source,
                                                                         wl_resource *resource)
    : d(new TreelandWallpaperSurfaceInterfaceV1Private(this, source, surface, resource))
{
    d->surface = new WallpaperSurface(this);
    connect(wSurface(), &WSurface::beforeDestroy, this, [this] {
        setPointerTracking(false);
        d->wallpaperReady = false;
        d->surfaceResource = nullptr;
    });
}
