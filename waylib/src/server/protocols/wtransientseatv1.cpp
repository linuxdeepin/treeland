// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wtransientseatv1.h"

#include <wlr_all.h>
#include <wscoplistener.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

WTransientSeatManagerV1::~WTransientSeatManagerV1()
{
    teardown();
}

QByteArrayView WTransientSeatManagerV1::interfaceName() const
{
    return "ext_transient_seat_manager_v1";
}

wlr_transient_seat_manager_v1 *WTransientSeatManagerV1::handle() const
{
    return nativeInterface<wlr_transient_seat_manager_v1>();
}

void WTransientSeatManagerV1::create(WServer *server)
{
    auto *manager = wlr_transient_seat_manager_v1_create(server->handle());
    m_handle = manager;
    if (manager)
        listeners()->add(&manager->events.create_seat, this,
                         &WTransientSeatManagerV1::createSeat);
}

void WTransientSeatManagerV1::destroy([[maybe_unused]] WServer *)
{
    if (ownsSocket() && m_handle)
        wlr_transient_seat_manager_v1_destroy(handle(), false);

    m_handle = nullptr;
}

wl_global *WTransientSeatManagerV1::global() const
{
    if (!m_handle)
        return nullptr;

    return handle()->global;
}

WAYLIB_SERVER_END_NAMESPACE
