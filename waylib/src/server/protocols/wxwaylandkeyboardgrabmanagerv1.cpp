// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "wxwaylandkeyboardgrabmanagerv1.h"
#include "wseat.h"
#include "wsurface.h"
#include "xwayland-keyboard-grab-unstable-v1-protocol.h"

#include <wlr_all.h>
#include <QPointer>

WAYLIB_SERVER_BEGIN_NAMESPACE

static void resource_handle_destroy(wl_client *, wl_resource *resource)
{
    wl_resource_destroy(resource);
}

class WXWaylandKeyboardGrabManagerV1Private
{
public:
    struct Grab : QObject
    {
        void changed();
        void surfaceDestroyed();

        WXWaylandKeyboardGrabManagerV1Private *manager;
        wl_resource *grabResource;
        QPointer<WSeat> seat;
        QPointer<WSurface> surface;
        bool mapped = false;
    };

    explicit WXWaylandKeyboardGrabManagerV1Private(WXWaylandKeyboardGrabManagerV1 *owner);

    static void destroyGrab(wl_resource *resource);
    static void grabKeyboard(wl_client *client, wl_resource *managerResource, uint32_t id,
                             wl_resource *surfaceResource, wl_resource *seatResource);
    static void unbind(wl_resource *resource);
    static void bind(wl_client *client, void *data, uint32_t version, uint32_t id);
    void clear();

    WXWaylandKeyboardGrabManagerV1 *q;
    wl_global *global = nullptr;
    QList<wl_resource *> bindings;
    QList<Grab *> grabs;
};

void WXWaylandKeyboardGrabManagerV1Private::Grab::changed()
{
    // Unmapping ends a grab permanently, even if the resource lives on.
    if (!surface && !mapped)
        return;
    if (surface && mapped && !surface->mapped())
        surface = nullptr;
    mapped = surface && surface->mapped();
    if (seat)
        Q_EMIT manager->q->grabChanged(seat);
}

void WXWaylandKeyboardGrabManagerV1Private::Grab::surfaceDestroyed()
{
    surface = nullptr;
    changed();
}

WXWaylandKeyboardGrabManagerV1Private::WXWaylandKeyboardGrabManagerV1Private(WXWaylandKeyboardGrabManagerV1 *owner)
    : q(owner)
{
}

void WXWaylandKeyboardGrabManagerV1Private::destroyGrab(wl_resource *resource)
{
    auto *grab = static_cast<Grab *>(wl_resource_get_user_data(resource));
    if (!grab)
        return;
    auto *manager = grab->manager;
    auto *previous = manager->q->grabSurface(grab->seat);
    manager->grabs.removeOne(grab);
    wl_resource_set_user_data(resource, nullptr);
    const QPointer<WSeat> seat = grab->seat;
    delete grab;
    if (seat && previous != manager->q->grabSurface(seat))
        Q_EMIT manager->q->grabChanged(seat);
}

void WXWaylandKeyboardGrabManagerV1Private::grabKeyboard(wl_client *client, wl_resource *managerResource, uint32_t id,
                                                        wl_resource *surfaceResource, wl_resource *seatResource)
{
    static const struct zwp_xwayland_keyboard_grab_v1_interface impl = {
        resource_handle_destroy
    };
    auto *grabResource = wl_resource_create(client, &zwp_xwayland_keyboard_grab_v1_interface, 1, id);
    if (!grabResource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *manager = static_cast<WXWaylandKeyboardGrabManagerV1Private *>(wl_resource_get_user_data(managerResource));
    wl_resource_set_implementation(grabResource, &impl, nullptr, destroyGrab);
    if (!manager)
        return;
    auto *seatClient = wlr_seat_client_from_resource(seatResource);
    auto *surface = WSurface::fromHandle(wlr_surface_from_resource(surfaceResource));
    auto *seat = seatClient ? WSeat::fromHandle(seatClient->seat) : nullptr;
    if (!surface || !seat || wl_resource_get_client(surfaceResource) != client)
        return;
    auto *grab = new Grab;
    grab->manager = manager;
    grab->grabResource = grabResource;
    grab->seat = seat;
    grab->surface = surface;
    grab->mapped = surface->mapped();
    const bool takesFocus = grab->mapped && manager->q->grabSurface(seat) != surface;
    manager->grabs.append(grab);
    wl_resource_set_user_data(grabResource, grab);
    QObject::connect(surface, &WSurface::beforeDestroy, grab, &Grab::surfaceDestroyed);
    QObject::connect(surface, &WSurface::mappedChanged, grab, &Grab::changed);
    if (takesFocus)
        Q_EMIT manager->q->grabChanged(seat);
}

void WXWaylandKeyboardGrabManagerV1Private::unbind(wl_resource *resource)
{
    if (auto *manager = static_cast<WXWaylandKeyboardGrabManagerV1Private *>(wl_resource_get_user_data(resource)))
        manager->bindings.removeOne(resource);
}

void WXWaylandKeyboardGrabManagerV1Private::bind(wl_client *client, void *data, uint32_t, uint32_t id)
{
    static const struct zwp_xwayland_keyboard_grab_manager_v1_interface impl = {
        resource_handle_destroy, grabKeyboard
    };
    auto *manager = static_cast<WXWaylandKeyboardGrabManagerV1Private *>(data);
    auto *resource = wl_resource_create(client, &zwp_xwayland_keyboard_grab_manager_v1_interface, 1, id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    manager->bindings.append(resource);
    wl_resource_set_implementation(resource, &impl, manager, unbind);
}

void WXWaylandKeyboardGrabManagerV1Private::clear()
{
    // Resources may outlive a detached manager. Leave them inert.
    while (!grabs.isEmpty())
        destroyGrab(grabs.constLast()->grabResource);
    for (auto *resource : std::as_const(bindings))
        wl_resource_set_user_data(resource, nullptr);
    bindings.clear();
    if (global)
        wl_global_destroy(global);
    global = nullptr;
}

WXWaylandKeyboardGrabManagerV1::WXWaylandKeyboardGrabManagerV1(QObject *parent)
    : QObject(parent), d(std::make_unique<WXWaylandKeyboardGrabManagerV1Private>(this))
{
    // Never expose this XWayland-only protocol without an explicit admission filter.
    setFilter([](WClient *) { return false; });
}

WXWaylandKeyboardGrabManagerV1::~WXWaylandKeyboardGrabManagerV1()
{
    d->clear();
}

QByteArrayView WXWaylandKeyboardGrabManagerV1::interfaceName() const
{
    return "zwp_xwayland_keyboard_grab_manager_v1";
}

bool WXWaylandKeyboardGrabManagerV1::hasGrabResources() const
{
    return !d->grabs.isEmpty();
}

WSurface *WXWaylandKeyboardGrabManagerV1::grabSurface(WSeat *seat) const
{
    if (!seat || !seat->isValid())
        return nullptr;
    for (auto it = d->grabs.crbegin(); it != d->grabs.crend(); ++it) {
        if ((*it)->seat == seat && (*it)->surface && (*it)->surface->mapped())
            return (*it)->surface;
    }
    return nullptr;
}

void WXWaylandKeyboardGrabManagerV1::create(WServer *server)
{
    d->global = wl_global_create(server->handle(), &zwp_xwayland_keyboard_grab_manager_v1_interface,
                                 1, d.get(), WXWaylandKeyboardGrabManagerV1Private::bind);
    m_handle = d->global;
}

void WXWaylandKeyboardGrabManagerV1::destroy(WServer *)
{
    d->clear();
    m_handle = nullptr;
}

wl_global *WXWaylandKeyboardGrabManagerV1::global() const
{
    return d->global;
}

WAYLIB_SERVER_END_NAMESPACE
