// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "core/waylandserver.h"
#include "wglobal.h"
#include <QPointer>
#include <map>
#include <memory>

class GreeterProxy;
class QTimer;
class ILockScreen;
class Output;
class RootSurfaceContainer;
class SurfaceWrapper;
class QQuickItem;

#ifdef EXT_SESSION_LOCK_V1
WAYLIB_SERVER_BEGIN_NAMESPACE
class WSessionLock;
class WSessionLockSurface;
class WOutputItem;
WAYLIB_SERVER_END_NAMESPACE
Q_MOC_INCLUDE(<wsessionlock.h>)
Q_MOC_INCLUDE(<wsessionlocksurface.h>)
#endif

class LockScreen : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS

public:
    enum class CurrentMode
    {
        Lock = 1,
        Shutdown = 2,
        SwitchUser = 3
    };
    Q_ENUM(CurrentMode)

    explicit LockScreen(ILockScreen *impl, RootSurfaceContainer *root, GreeterProxy *greeterProxy);
    ~LockScreen() override;

    bool available() const;
    bool isLocked() const;
    // UI visibility of the lock-screen layer (greeter/fallback/login view).
    bool isVisible() const;
    void setVisible(bool visible);
    void lock();
    void shutdown(WaylandServer::ShutdownMenuFocus focus =
                      WaylandServer::ShutdownMenuFocus::None);
    void switchUser();

Q_SIGNALS:
    void unlock();
    void unlockAndHide();
    void visibleChanged(bool visible);

public Q_SLOTS:
    void onAnimationPlayed();
    void onAnimationPlayFinished();
    void onHideAnimationFinished();
    void onSwitchUserRequested();
#ifdef EXT_SESSION_LOCK_V1
    void onExternalLock(WSessionLock *lock);

private:
    void onOutputGeometryChanged();
    void doRemoveLockSurface(WSessionLockSurface *surface);
    void createFallbackItem(WOutputItem *outputItem);
    void restoreLockedSessionFocus();

private Q_SLOTS:
    void onLockSurfaceAdded(WSessionLockSurface *surface);
    void onLockSurfaceRemoved(WSessionLockSurface *surface);
    void onExternalLockAbandoned();
    void onExternalUnlock();
#endif

public:
    void addOutput(Output *output);
    void removeOutput(Output *output);

private:
    void onLockChanged(bool locked);
    void onLoginViewVisibleChanged();
    void createLoginView();
    void destroyLoginView();
    void repositionLoginView();
    Output *followerOutput() const;

    RootSurfaceContainer *const m_root{ nullptr };
    // Visual host for all lock-screen UI items; lives directly under root in
    // the LockScreen band.
    QQuickItem *m_rootItem{ nullptr };
    QQuickItem *m_loginViewHost{ nullptr };
    ILockScreen *m_impl{ nullptr };
    GreeterProxy *m_greeterProxy{ nullptr };
    std::map<Output *, std::unique_ptr<QQuickItem, void (*)(QQuickItem *)>> m_components;
    std::unique_ptr<QTimer> m_delayTimer;
#ifdef EXT_SESSION_LOCK_V1
    std::map<WOutputItem *, std::unique_ptr<WSessionLockSurface, std::function<void(WSessionLockSurface*)>>> m_lockSurfaces;
    std::map<WOutputItem *, std::unique_ptr<QQuickItem, std::function<void(QQuickItem*)>>> m_fallbackItems;
    WSessionLock* m_sessionLock{ nullptr };
    // The surface focused when the session was locked, restored on unlock.
    QPointer<SurfaceWrapper> m_lockFocusRestoreSurface;
#endif
    QQuickItem *m_loginView{ nullptr };
};
