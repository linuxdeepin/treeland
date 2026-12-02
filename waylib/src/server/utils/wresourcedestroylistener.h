// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wglobal.h>
#include <wcontainerof.h>

#include <wayland-server-core.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

// libwayland unlinks listeners for resources created with wl_resource_create()
// before notifying them, so the owner may destroy this listener in its callback.
template<typename Owner>
class WResourceDestroyListener
{
public:
    using Callback = void (Owner::*)();

    WResourceDestroyListener(wl_resource *resource, Owner *owner, Callback callback)
        : m_owner(owner)
        , m_callback(callback)
    {
        m_listener.notify = &WResourceDestroyListener::handleDestroy;
        wl_resource_add_destroy_listener(resource, &m_listener);
    }

    ~WResourceDestroyListener()
    {
        wl_list_remove(&m_listener.link);
    }

    WResourceDestroyListener(const WResourceDestroyListener &) = delete;
    WResourceDestroyListener &operator=(const WResourceDestroyListener &) = delete;

private:
    static void handleDestroy(wl_listener *listener, [[maybe_unused]] void *data)
    {
        auto *self = W_CONTAINER_OF(listener, WResourceDestroyListener, m_listener);
        (self->m_owner->*self->m_callback)();
    }

    wl_listener m_listener{};
    Owner *m_owner;
    Callback m_callback;
};

WAYLIB_SERVER_END_NAMESPACE
