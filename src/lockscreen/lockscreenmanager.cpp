// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "lockscreenmanager.h"
#include "core/waylandserver.h"
#include "core/rootsurfacecontainer.h"
#include "core/surfacepolicycoordinator.h"
#include "lockscreen.h"
#include "greeter/greeterproxy.h"
#include "session/sessionmanager.h"
#include "interfaces/lockscreeninterface.h"
#include "modules/dde-shell/ddeshellmanagerinterfacev1.h"
#include "utils/cmdline.h"
#include "common/treelandlogging.h"

#include <wsessionlock.h>
#include <wsessionlockmanager.h>
#include <wserver.h>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QTimer>

#include <utility>

LockScreenManager::LockScreenManager(WaylandServer *server)
    : QObject(server),
    m_server(server)
{
#ifdef EXT_SESSION_LOCK_V1
    m_lockScreenGraceTimer = new QTimer(this);
    m_lockScreenGraceTimer->setInterval(300);
    m_lockScreenGraceTimer->setSingleShot(true);
#endif
    connect(server->sessionManager(), &SessionManager::sessionLock,
            this, &LockScreenManager::onSessionLock);
    connect(server->sessionManager(), &SessionManager::sessionUnlock,
            this, &LockScreenManager::onSessionUnlock);
    connect(this, &LockScreenManager::lockScreenAvailableChanged,
            server, &WaylandServer::lockScreenAvailableChanged);
}

LockScreenManager::~LockScreenManager()
{
    delete std::exchange(m_lockScreen, nullptr);
}

void LockScreenManager::collectGreeterWallpapers(WallpaperManager::WallpaperLibrary &wallpapers) const
{
    for (const auto &sources : m_greeterWallpapers)
        wallpapers.insert(sources);
}

void LockScreenManager::updateGreeterWallpapers(const QObject *item, const QString &source,
                                               TreelandWallpaperInterfaceV1::WallpaperType type)
{
    const auto previous = m_greeterWallpapers.value(item);
    const auto previousSource = previous.isEmpty() ? QString{} : previous.firstKey();
    if (previousSource == source && (source.isEmpty() || previous.first() == type))
        return;

    if (source.isEmpty())
        m_greeterWallpapers.remove(item);
    else
        m_greeterWallpapers.insert(item, {{source, type}});

    auto *notifier = m_server->wallpaperNotifier();
    if (!notifier || previousSource == source)
        return;

    if (!source.isEmpty()) {
        qCDebug(lcTlWallpaper) << "Requesting greeter wallpaper from factory" << source << "type" << type;
        notifier->sendAdd(type, source);
    }

    if (!previousSource.isEmpty() && !m_server->wallpaperLibrary(nullptr).contains(previousSource)) {
        qCDebug(lcTlWallpaper) << "Releasing greeter wallpaper from factory" << previousSource;
        notifier->sendRemove(previousSource);
    }
}

void LockScreenManager::setGreeterProxy(GreeterProxy *greeter)
{
#ifndef DISABLE_DDM
    if (m_greeterProxy) {
        disconnect(this, &LockScreenManager::sessionLockStateRequested, m_greeterProxy, nullptr);
        disconnect(this, &LockScreenManager::sessionRelockRequested, m_greeterProxy, nullptr);
    }
#endif
    m_greeterProxy = greeter;
#ifndef DISABLE_DDM
    if (greeter)
        greeter->bindLockScreenManager(this);
#endif
}

void LockScreenManager::installSessionLock(WServer *server)
{
#ifdef EXT_SESSION_LOCK_V1
    auto *manager = server->attach<WSessionLockManager>();
    if (!m_lockScreen)
        setLockScreenImpl(nullptr);
    connect(manager, &WSessionLockManager::lockCreated,
            this, &LockScreenManager::onExtSessionLock);
#else
    Q_UNUSED(server)
#endif
}

void LockScreenManager::handleLockScreen(LockScreenInterface *lockScreen)
{
    connect(lockScreen, &LockScreenInterface::shutdown, this, &LockScreenManager::onLockScreenShutdown);
    connect(lockScreen, &LockScreenInterface::lock, this, [this]() {
        if (m_server->isNormalOrMultitaskview())
            showLockScreen(false);
    });
    connect(lockScreen, &LockScreenInterface::switchUser, this, &LockScreenManager::showSwitchUser);
}

void LockScreenManager::onSessionLock(Session *session)
{
#ifndef DISABLE_DDM
    if (!session || !m_greeterProxy || !isLockScreenAvailable()
        || m_server->sessionManager()->activeSession().lock().get() != session)
        return;

    const bool wasLocked = m_greeterProxy->isLocked();
    {
        SurfacePolicyCoordinator::RefreshBlocker blocker(m_server->policyCoordinator());
        m_server->prepareLockScreenTransition();
        Q_EMIT sessionLockStateRequested(true);
    }
    if (!wasLocked)
        requestSwitchToGreeter();
#else
    Q_UNUSED(session)
#endif
}

void LockScreenManager::onSessionUnlock(Session *session)
{
#ifndef DISABLE_DDM
    if (!session || !m_greeterProxy)
        return;

    if (m_server->sessionManager()->activeSession().lock().get() != session) {
        Q_EMIT sessionRelockRequested(session->id());
        return;
    }

    Q_EMIT sessionLockStateRequested(false);
#else
    Q_UNUSED(session)
#endif
}

void LockScreenManager::requestSwitchToGreeter()
{
    const auto request = QDBusMessage::createMethodCall("org.freedesktop.DisplayManager",
                                                       "/org/freedesktop/DisplayManager/Seat0",
                                                       "org.freedesktop.DisplayManager.Seat",
                                                       "SwitchToGreeter");
    QDBusConnection::systemBus().asyncCall(request);
}

void LockScreenManager::onExtSessionLock(WSessionLock *lock)
{
#ifdef EXT_SESSION_LOCK_V1
    if (!m_lockScreen || m_lockScreen->isLocked()) {
        lock->finish();
        return;
    }

    SurfacePolicyCoordinator::RefreshBlocker blocker(m_server->policyCoordinator());
    m_lockScreen->onExternalLock(lock);

    m_server->prepareLockScreenTransition();

    QObject::connect(lock, &WSessionLock::abandoned, this, [this]() {
        m_lockScreenGraceTimer->stop();
        m_server->setNoAnimation(false);
    });

    QObject::connect(lock, &WSessionLock::canceled, this, [this]() {
        m_lockScreenGraceTimer->stop();
    });

    m_lockScreenGraceTimer->disconnect();
    // grace 300ms for possible client to
    connect(m_lockScreenGraceTimer, &QTimer::timeout, this, [this, lock]() {
        m_server->setNoAnimation(true);
        lock->lock();
    });
    m_lockScreenGraceTimer->start();
#endif
}

void LockScreenManager::setLockScreenImpl(ILockScreen *impl)
{
#if !defined(DISABLE_DDM) || defined(EXT_SESSION_LOCK_V1)
    if (!impl) {
        if (m_lockScreen) {
            delete std::exchange(m_lockScreen, nullptr);
            Q_EMIT lockScreenAvailableChanged();
        }
        return;
    }

    if (m_lockScreen)
        delete std::exchange(m_lockScreen, nullptr);

    m_lockScreen = new LockScreen(impl, m_server->rootContainer(), m_greeterProxy);
    m_lockScreen->setObjectName(QStringLiteral("LockScreenContainer"));
    connect(m_lockScreen, &LockScreen::visibleChanged,
            this, &LockScreenManager::lockScreenUiVisibleChanged);
    m_lockScreen->setVisible(false);

    m_greeterProxy->setLockScreen(m_lockScreen);

    for (auto *output : std::as_const(m_server->rootContainer()->outputs())) {
        // Mirror outputs render a TextureProxy copy of their source screen and
        // must not create their own greeter: a mirror is not in the output
        // layout, so its greeter would land at (0,0) and overlap the source.
        if (!output->isSource())
            continue;
        m_lockScreen->addOutput(output);
    }

    connect(m_server->rootContainer(), &RootSurfaceContainer::outputAdded,
            this, &LockScreenManager::onOutputAdded, Qt::UniqueConnection);
    connect(m_server->rootContainer(), &RootSurfaceContainer::outputAboutToRemove,
            this, &LockScreenManager::onOutputRemoved, Qt::UniqueConnection);

    connect(m_lockScreen, &LockScreen::unlock,
            this, &LockScreenManager::onLockScreenUnlock);
    connect(m_lockScreen, &LockScreen::unlockAndHide,
            this, &LockScreenManager::onLockScreenUnlockAndHide);
    Q_EMIT lockScreenAvailableChanged();
    if (CmdLine::ref().useLockScreen()) {
        // Start in the undecided state: make the lock screen surface (wallpaper)
        // visible but keep the login UI hidden until DDM decides (ShowGreeter /
        // UserActivateMessage) or the fallback timeout in GreeterProxy fires.
        m_lockScreen->setVisible(true);
    }
#else
    Q_UNUSED(impl)
#endif
}

void LockScreenManager::showLockScreen(bool switchToGreeter)
{
    if (!isLockScreenAvailable()) {
        return;
    }
    // LockScreen::isLocked() is isVisible(), which is also true in the
    // undecided state (surface shown, not yet locked), so check the real
    // lock state instead.
    if (m_greeterProxy->isLocked()) {
        return;
    }

    SurfacePolicyCoordinator::RefreshBlocker blocker(m_server->policyCoordinator());
    m_server->prepareLockScreenTransition();
    m_lockScreen->lock();

    if (switchToGreeter)
        requestSwitchToGreeter();
}

bool LockScreenManager::isLockScreenAvailable() const
{
    return m_lockScreen && m_lockScreen->available();
}

bool LockScreenManager::isLockScreenUiVisible() const
{
#if !defined(DISABLE_DDM) || defined(EXT_SESSION_LOCK_V1)
    return m_lockScreen && m_lockScreen->isVisible();
#else
    return false;
#endif
}

void LockScreenManager::onLockScreenShutdown()
{
    showShutdownMenu();
}

void LockScreenManager::onLockScreenUnlock()
{
    finishUnlock(false);
}

void LockScreenManager::onLockScreenUnlockAndHide()
{
    finishUnlock(true);
}

void LockScreenManager::finishUnlock(bool hideLockScreen)
{
    {
        SurfacePolicyCoordinator::RefreshBlocker blocker(m_server->policyCoordinator());
#if !defined(DISABLE_DDM) || defined(EXT_SESSION_LOCK_V1)
        if (hideLockScreen && m_lockScreen)
            m_lockScreen->setVisible(false);
#else
        Q_UNUSED(hideLockScreen)
#endif
        m_server->endLockScreenMode();
    }
    m_server->restorePostLockFocus();
}

void LockScreenManager::showShutdownMenu(WaylandServer::ShutdownMenuFocus focus)
{
    if (!isLockScreenAvailable() || !m_server->isNormalOrMultitaskview()) {
        return;
    }

    SurfacePolicyCoordinator::RefreshBlocker blocker(m_server->policyCoordinator());
    m_server->prepareLockScreenTransition(true);
    m_lockScreen->shutdown(focus);
}

void LockScreenManager::onOutputAdded(Output *output)
{
    if (!m_lockScreen || !output || !output->isSource())
        return;
    m_lockScreen->addOutput(output);
}

void LockScreenManager::onOutputRemoved(Output *output)
{
    if (!m_lockScreen || !output)
        return;
    m_lockScreen->removeOutput(output);
}

void LockScreenManager::showSwitchUser()
{
    if (!isLockScreenAvailable() || !m_server->isNormalOrMultitaskview()) {
        return;
    }

    SurfacePolicyCoordinator::RefreshBlocker blocker(m_server->policyCoordinator());
    m_server->prepareLockScreenTransition();
    m_lockScreen->switchUser();
}
