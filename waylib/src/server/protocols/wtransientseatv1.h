// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wlr_fwd.h>

#include <wserver.h>

struct wlr_transient_seat_manager_v1;
struct wlr_transient_seat_v1;
Q_MOC_INCLUDE("wlr_all.h")

WAYLIB_SERVER_BEGIN_NAMESPACE
class WAYLIB_SERVER_EXPORT WTransientSeatManagerV1 : public QObject, public WServerInterface, public WObject
{
    Q_OBJECT
public:
    ~WTransientSeatManagerV1() override;

    QByteArrayView interfaceName() const override;
    wlr_transient_seat_manager_v1 *handle() const;

Q_SIGNALS:
    void createSeat(wlr_transient_seat_v1 *event);

protected:
    void create(WServer *server) override;
    void destroy(WServer *server) override;
    wl_global *global() const override;
};

WAYLIB_SERVER_END_NAMESPACE
