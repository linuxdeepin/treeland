// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "interfaces/proxyinterface.h"

#include <WServer>
#include <wsocket.h>

#include <QDBusContext>
#include <QDBusUnixFileDescriptor>
#include <QVariantMap>
#include <qtclasshelpermacros.h>

#include <memory>

class QmlEngine;
class QLocalSocket;
class SeatUserDConfig;
class WaylandServer;
class PluginInterface;

namespace Treeland {

class TreelandPrivate;

class Treeland
    : public QObject
    , protected QDBusContext
    , TreelandProxyInterface
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(Treeland)

public:
    explicit Treeland();
    ~Treeland();

    bool debugMode() const;

    QmlEngine *qmlEngine() const override;
    Workspace *workspace() const override;
    RootSurfaceContainer *rootSurfaceContainer() const override;

Q_SIGNALS:
    void socketDisconnected();
    void SessionChanged();
    void XWaylandAuthChanged();

public Q_SLOTS:
    bool ActivateWayland(QDBusUnixFileDescriptor fd);
#ifndef DISABLE_XWAYLAND
    void XWaylandName();
#endif
    QVariantMap GetMouseScrollSettings(const QString &seat);
    bool SetMouseScrollSettings(const QString &seat,
                                uint method,
                                uint button,
                                bool buttonLock);

private:
    SeatUserDConfig *mouseScrollConfigForSeat(const QString &seat);
    void releaseUserWaylandSocket(const QString &user, WAYLIB_SERVER_NAMESPACE::WSocket *expected);
    void initialize();
    void runPrestartScripts();
    void continueStartup();
    void quit();
#ifndef DISABLE_DDM
    void onLoginStateQueried(bool hasLoggedInUser);
#endif

    std::unique_ptr<TreelandPrivate> d_ptr;
};
} // namespace Treeland
