// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wallpapermanagerinterfacev1.h"
#include "session/session.h"
#include "qwayland-server-treeland-wallpaper-manager-unstable-v1.h"
#include "workspace.h"
#include "core/waylandserver.h"

#include <pwd.h>
#include <sys/types.h>
#include <unistd.h>
#include <string.h>

#include <woutput.h>
#include <wsocket.h>

#include <QPointer>

static QList<TreelandWallpaperInterfaceV1 *> s_wallpapers;

static WOutput *outputFromResource(wl_resource *resource)
{
    if (!resource)
        return nullptr;

    auto *nativeOutput = wlr_output_from_resource(resource);
    if (!nativeOutput)
        return nullptr;

    return WOutput::fromHandle(nativeOutput);
}

class TreelandWallpaperManagerInterfaceV1Private : public QtWaylandServer::treeland_wallpaper_manager_v1
{
public:
    explicit TreelandWallpaperManagerInterfaceV1Private(TreelandWallpaperManagerInterfaceV1 *_q);
    wl_global *global() const;

    TreelandWallpaperManagerInterfaceV1 *q = nullptr;
protected:
    void destroy(Resource *resource) override;
    void get_treeland_wallpaper(Resource *resource,
                                uint32_t id,
                                struct ::wl_resource *output,
                                struct ::wl_resource *surface) override;

};

TreelandWallpaperManagerInterfaceV1Private::TreelandWallpaperManagerInterfaceV1Private(TreelandWallpaperManagerInterfaceV1 *_q)
    : QtWaylandServer::treeland_wallpaper_manager_v1()
    , q(_q)
{
}

wl_global *TreelandWallpaperManagerInterfaceV1Private::global() const
{
    return m_global;
}

void TreelandWallpaperManagerInterfaceV1Private::destroy(Resource *resource)
{
    wl_resource_destroy(resource->handle);
}

void TreelandWallpaperManagerInterfaceV1Private::get_treeland_wallpaper(Resource *resource,
                                                                        uint32_t id,
                                                                        struct ::wl_resource *output,
                                                                        struct ::wl_resource *surface)
{
    auto *wOutput = outputFromResource(output);
    if (!wOutput) {
        wl_resource_post_error(resource->handle,
                               WL_DISPLAY_ERROR_INVALID_OBJECT,
                               "Invalid output resource");
        return;
    }

    wl_resource *wallpaperResource = wl_resource_create(resource->client(),
                                                     &treeland_wallpaper_v1_interface,
                                                     resource->version(),
                                                     id);
    if (!wallpaperResource) {
        wl_client_post_no_memory(resource->client());
        return;
    }

    auto wallpaper = new TreelandWallpaperInterfaceV1(
        wOutput, q->session()->username(), wallpaperResource, surface, q);
    s_wallpapers.append(wallpaper);

    QObject::connect(wallpaper, &QObject::destroyed, [wallpaper]() {
        s_wallpapers.removeOne(wallpaper);
    });

    Q_EMIT q->wallpaperCreated(wallpaper);
}

TreelandWallpaperManagerInterfaceV1::TreelandWallpaperManagerInterfaceV1(Session *session)
    : SessionComponent(session)
    , d(new TreelandWallpaperManagerInterfaceV1Private(this))
{
}

TreelandWallpaperManagerInterfaceV1::~TreelandWallpaperManagerInterfaceV1() = default;

void TreelandWallpaperManagerInterfaceV1::create(WServer *server)
{
    d->init(server->handle(), InterfaceVersion);
}

void TreelandWallpaperManagerInterfaceV1::destroy([[maybe_unused]] WServer *server)
{
    d->globalRemove();
}

wl_global *TreelandWallpaperManagerInterfaceV1::global() const
{
    return d->global();
}

QByteArrayView TreelandWallpaperManagerInterfaceV1::interfaceName() const
{
    return d->interfaceName();
}

class TreelandWallpaperInterfaceV1Private : public QtWaylandServer::treeland_wallpaper_v1
{
public:
    TreelandWallpaperInterfaceV1Private(TreelandWallpaperInterfaceV1 *_q,
                                         WOutput *output,
                                         const QString &name,
                                         wl_resource *_resource,
                                         wl_resource *refsurface);

    TreelandWallpaperInterfaceV1 *q = nullptr;
    QPointer<WOutput> wOutput;
    QString userName;
    wl_resource *resource = nullptr;
    wl_resource *refSurfaceResource = nullptr;

protected:
    void destroy_resource(Resource *resource) override;
    void destroy(Resource *resource) override;
    void set_image_source(Resource *resource, const QString &fileSource, uint32_t nativeRole) override;
    void set_video_source(Resource *resource, const QString &fileSource, uint32_t nativeRole) override;
    void set_shader_source(Resource *resource, const QString &fileSource, uint32_t nativeRole) override;
    void setSource(const QString &fileSource, uint32_t nativeRole, TreelandWallpaperInterfaceV1::WallpaperType type);
};

TreelandWallpaperInterfaceV1Private::TreelandWallpaperInterfaceV1Private(TreelandWallpaperInterfaceV1 *_q,
                                                                         WOutput *output,
                                                                         const QString &name,
                                                                         wl_resource *_resource,
                                                                         wl_resource *refsurface)
    : QtWaylandServer::treeland_wallpaper_v1(_resource)
    , q(_q)
    , wOutput(output)
    , userName(name)
    , resource(_resource)
    , refSurfaceResource(refsurface)
{
}

void TreelandWallpaperInterfaceV1Private::destroy_resource([[maybe_unused]] Resource *resource)
{
    delete q;
}

void TreelandWallpaperInterfaceV1Private::destroy(Resource *resource)
{
    wl_resource_destroy(resource->handle);
}

void TreelandWallpaperInterfaceV1Private::set_image_source([[maybe_unused]] Resource *resource,
                                                           const QString &fileSource,
                                                           uint32_t nativeRole)
{
    setSource(fileSource, nativeRole, TreelandWallpaperInterfaceV1::Image);
}

void TreelandWallpaperInterfaceV1Private::set_video_source([[maybe_unused]] Resource *resource,
                                                           const QString &fileSource,
                                                           uint32_t nativeRole)
{
    setSource(fileSource, nativeRole, TreelandWallpaperInterfaceV1::Video);
}

void TreelandWallpaperInterfaceV1Private::set_shader_source(Resource *resource, const QString &fileSource,
                                                            uint32_t nativeRole)
{
    const auto *manager = static_cast<TreelandWallpaperManagerInterfaceV1 *>(q->parent());
    uid_t uid;
    wl_client_get_credentials(resource->client(), nullptr, &uid, nullptr);
    if (uid != manager->session()->uid()) {
        q->sendError(fileSource, TreelandWallpaperInterfaceV1::PermissionDenied);
        return;
    }
    constexpr uint32_t validRoles = uint32_t(TreelandWallpaperInterfaceV1::Desktop)
                                  | uint32_t(TreelandWallpaperInterfaceV1::Lockscreen);
    if (!nativeRole || (nativeRole & ~validRoles)) {
        q->sendError(fileSource, TreelandWallpaperInterfaceV1::InvalidSource);
        return;
    }
    setSource(fileSource, nativeRole, TreelandWallpaperInterfaceV1::Shader);
}

void TreelandWallpaperInterfaceV1Private::setSource(const QString &fileSource, uint32_t nativeRole,
                                                    TreelandWallpaperInterfaceV1::WallpaperType type)
{
    auto *workspace = static_cast<TreelandWallpaperManagerInterfaceV1 *>(q->parent())->session()->workspace();
    Q_EMIT q->sourceChanged(workspace->currentIndex(), fileSource,
                            static_cast<TreelandWallpaperInterfaceV1::WallpaperRoles>(nativeRole), type);
}

TreelandWallpaperInterfaceV1::TreelandWallpaperInterfaceV1(WOutput *output,
                                                           const QString &userName,
                                                           wl_resource *resource,
                                                           wl_resource *refsurface,
                                                           QObject *parent)
    : QObject(parent)
    , d(new TreelandWallpaperInterfaceV1Private(this, output, userName, resource, refsurface))
{
}

TreelandWallpaperInterfaceV1::~TreelandWallpaperInterfaceV1() = default;

WSurface *TreelandWallpaperInterfaceV1::referenceWSurface() const
{
    if (!d->refSurfaceResource) {
        return nullptr;
    }

    return WSurface::fromHandle(wlr_surface_from_resource(d->refSurfaceResource));
}

QString TreelandWallpaperInterfaceV1::userName() const
{
    return d->userName;
}

WOutput *TreelandWallpaperInterfaceV1::wOutput() const
{
    auto *output = d->wOutput.data();
    return output && output->handle() ? output : nullptr;
}

void TreelandWallpaperInterfaceV1::sendError(const QString &source, Error error)
{
    d->send_failed(source, error);
}

void TreelandWallpaperInterfaceV1::sendChanged(WallpaperRoles roles, WallpaperType type, const QString &source)
{
    if (type != Shader || wl_resource_get_version(d->resource) >= 2)
        d->send_changed(roles, type, source);
}

TreelandWallpaperInterfaceV1 *TreelandWallpaperInterfaceV1::getReferenceWallpaperInterfaceFromSurface(WSurface *surface)
{
    for (TreelandWallpaperInterfaceV1 *wallpaperInterface : std::as_const(s_wallpapers)) {
        if (wallpaperInterface->referenceWSurface() == surface) {
            return wallpaperInterface;
        }
    }

    return nullptr;
}
