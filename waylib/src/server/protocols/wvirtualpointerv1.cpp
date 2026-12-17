// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wvirtualpointerv1.h"
#include "private/wglobal_p.h"

#include <wlr_all.h>
#include <wscoplistener.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

class Q_DECL_HIDDEN WVirtualPointerManagerV1Private : public WObjectPrivate
{
    W_DECLARE_PUBLIC(WVirtualPointerManagerV1)
public:
    explicit WVirtualPointerManagerV1Private(WVirtualPointerManagerV1 *qq)
        : WObjectPrivate(qq)
    { }
};

WVirtualPointerManagerV1::WVirtualPointerManagerV1([[maybe_unused]] QObject *parent)
    : WObject(*new WVirtualPointerManagerV1Private(this))
{
}

WVirtualPointerManagerV1::~WVirtualPointerManagerV1()
{
    teardown();
}

QByteArrayView WVirtualPointerManagerV1::interfaceName() const
{
    return "zwlr_virtual_pointer_manager_v1";
}

wlr_virtual_pointer_manager_v1 *WVirtualPointerManagerV1::handle() const
{
    return nativeInterface<wlr_virtual_pointer_manager_v1>();
}

void WVirtualPointerManagerV1::create(WServer *server)
{
    auto *manager = wlr_virtual_pointer_manager_v1_create(server->handle());
    m_handle = manager;
    if (manager)
        listeners()->add(&manager->events.new_virtual_pointer, this,
                         &WVirtualPointerManagerV1::newVirtualPointer);
}

void WVirtualPointerManagerV1::destroy([[maybe_unused]] WServer *)
{
    if (ownsSocket() && m_handle)
        wlr_virtual_pointer_manager_v1_destroy(nativeInterface<wlr_virtual_pointer_manager_v1>(), false);

    m_handle = nullptr;
}

wl_global *WVirtualPointerManagerV1::global() const
{
    if (!m_handle)
        return nullptr;

    return handle()->global;
}

WAYLIB_SERVER_END_NAMESPACE
