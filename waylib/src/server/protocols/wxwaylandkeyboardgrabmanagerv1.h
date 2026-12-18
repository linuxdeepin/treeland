// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <wserver.h>
#include <QObject>
#include <memory>

WAYLIB_SERVER_BEGIN_NAMESPACE
class WSeat;
class WSurface;
class WXWaylandKeyboardGrabManagerV1Private;

// Protocol state only. The compositor decides whether and how to honor a grab.
class WAYLIB_SERVER_EXPORT WXWaylandKeyboardGrabManagerV1 : public QObject, public WServerInterface
{
    Q_OBJECT
public:
    explicit WXWaylandKeyboardGrabManagerV1(QObject *parent = nullptr);
    ~WXWaylandKeyboardGrabManagerV1() override;
    QByteArrayView interfaceName() const override;
    bool hasGrabResources() const;
    WSurface *grabSurface(WSeat *seat) const;

Q_SIGNALS:
    void grabChanged(WAYLIB_SERVER_NAMESPACE::WSeat *seat);

protected:
    void create(WServer *server) override;
    void destroy(WServer *server) override;
    wl_global *global() const override;

private:
    std::unique_ptr<WXWaylandKeyboardGrabManagerV1Private> d;
};
WAYLIB_SERVER_END_NAMESPACE
