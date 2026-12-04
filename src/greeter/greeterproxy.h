// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "QDBusContext"
#include "core/waylandserver.h"
#include <QDBusObjectPath>
#include <QList>
#include <QObject>
#include <memory>
#include <QQmlEngine>

class QDBusPendingCallWatcher;
class Session;
class QLocalSocket;
class QTimer;

class LockScreen;
class LockScreenManager;

class GreeterProxy
    : public QObject
    , protected QDBusContext
{
    Q_OBJECT
    Q_DISABLE_COPY(GreeterProxy)

    QML_NAMED_ELEMENT(GreeterProxy)
    QML_SINGLETON

    ////////////////
    // Properties //
    ////////////////

    Q_PROPERTY(QString hostName         READ hostName         NOTIFY hostNameChanged)
    Q_PROPERTY(bool    canPowerOff      READ canPowerOff      NOTIFY canPowerOffChanged)
    Q_PROPERTY(bool    canReboot        READ canReboot        NOTIFY canRebootChanged)
    Q_PROPERTY(bool    canSuspend       READ canSuspend       NOTIFY canSuspendChanged)
    Q_PROPERTY(bool    canHibernate     READ canHibernate     NOTIFY canHibernateChanged)
    Q_PROPERTY(bool    canHybridSleep   READ canHybridSleep   NOTIFY canHybridSleepChanged)

    Q_PROPERTY(bool    isLocked         READ isLocked         NOTIFY lockChanged)
    Q_PROPERTY(bool    undecided        READ undecided        NOTIFY undecidedChanged)
    Q_PROPERTY(int     failedAttempts   READ failedAttempts   NOTIFY failedAttemptsChanged)
    Q_PROPERTY(bool    authPending      READ authPending      NOTIFY authPendingChanged)
    Q_PROPERTY(bool    showShutdownView READ showShutdownView WRITE  setShowShutdownView NOTIFY showShutdownViewChanged)
    Q_PROPERTY(bool    preparingForSleep READ preparingForSleep NOTIFY preparingForSleepChanged)
    Q_PROPERTY(WaylandServer::ShutdownMenuFocus shutdownMenuFocus READ shutdownMenuFocus NOTIFY shutdownMenuFocusChanged)
    Q_PROPERTY(bool    showAnimation    READ showAnimation    NOTIFY showAnimationChanged)
    Q_PROPERTY(bool    hasActiveSession READ hasActiveSession NOTIFY hasActiveSessionChanged)

public:
    explicit GreeterProxy(QObject *parent = nullptr);
    ~GreeterProxy();

    void enableHandshake();

    //////////////////////
    // Property getters //
    //////////////////////

    /**
     * @brief Get the host name
     * @return Host name
     */
    inline const QString &hostName() const { return m_hostName; };

    /**
     * @brief Get the power off capability
     * @return true if can power off
     */
    inline bool canPowerOff()      const { return m_canPowerOff;      };

    /**
     * @brief Get the reboot capability
     * @return true if can reboot
     */
    inline bool canReboot()        const { return m_canReboot;        };

    /**
     * @brief Get the suspend capability
     * @return true if can suspend
     */
    inline bool canSuspend()       const { return m_canSuspend;       };

    /**
     * @brief Get the hibernate capability
     * @return true if can hibernate
     */
    inline bool canHibernate()     const { return m_canHibernate;     };

    /**
     * @brief Get the hybrid sleep capability
     * @return true if can hybrid sleep
     */
    inline bool canHybridSleep()   const { return m_canHybridSleep;   };

    /**
     * @brief Get the greeter's lock state
     * QML elements should listen to this property to show/hide the lock screen
     *
     * @return true if is locked
     */
    inline bool isLocked()         const { return m_isLocked;         };

    /**
     * @brief Get whether DDM has not decided yet whether to show the greeter
     * or to log in directly. The greeter surface (wallpaper) is shown but the
     * login UI stays hidden until DDM sends ShowGreeter / UserActivateMessage,
     * or the fallback timer fires.
     *
     * @return true if DDM has not decided yet
     */
    inline bool undecided()        const { return m_undecided;        };

    /**
     * @brief Get the number of failed login attempts (password incorrect)
     * The value is reset to 0 when unlocked successfully
     * QML elements should listen to this property to detect failed login/unlock attempts
     *
     * @return Number of failed attempts
     */
    inline int  failedAttempts()   const { return m_failedAttempts;   };

    /**
     * @brief Get whether DDM authentication is pending
     * QML uses this property to disable the password field and login buttons.
     *
     * @return true if a login or unlock request is awaiting a result
     */
    inline bool authPending()      const { return !m_authenticationUser.isEmpty(); };

    /**
     * @brief Get whether the shutdown view is shown
     * QML elements should listen to this property to show/hide the shutdown view
     *
     * @return true if shutdown view is shown
     */
    inline bool showShutdownView() const { return m_showShutdownView; };

    /**
     * @brief Get whether logind is preparing the system for sleep
     * QML keeps the lock screen visible while this is true.
     *
     * @return true between PrepareForSleep(true) and PrepareForSleep(false)
     */
    inline bool preparingForSleep() const { return m_preparingForSleep; };

    /**
     * @brief Get the button the shutdown view should focus when it opens
     * QML elements should listen to this property to pick the initial focus.
     *
     * @return The focus target, WaylandServer::ShutdownMenuFocus::None for no
     *         preference
     */
    inline WaylandServer::ShutdownMenuFocus shutdownMenuFocus() const
    {
        return m_shutdownMenuFocus;
    };

    /**
     * @brief Get whether to show animation on lock/unlock
     * QML elements should listen to this property to enable/disable animation
     *
     * @return true if show animation
     */
    inline bool showAnimation()    const { return m_showAnimation;    };

    /**
     * @brief Get whether the user shown by the lockscreen has a session
     * QML elements should listen to this property to show/hide session related UI
     * The "dde" sentinel session of the greeter does not count.
     *
     * @return true if the current user has a session
     */
    inline bool hasActiveSession() const { return m_hasActiveSession; };

    /////////////////////////////
    // Public property setters //
    /////////////////////////////

    /**
     * @brief Set whether to show the shutdown view
     * QML elements should set this property to show/hide the shutdown view
     *
     * @param show true to show shutdown view, false to hide
     */
    void setShowShutdownView(bool show);

    /**
     * @brief Set the button the shutdown view should focus when it opens
     *
     * @param focus The focus target, WaylandServer::ShutdownMenuFocus::None for
     *              no preference
     */
    void setShutdownMenuFocus(WaylandServer::ShutdownMenuFocus focus);

    ////////////////////
    // Public methods //
    ////////////////////

    /**
     * @brief Check if the DDM socket is connected
     * @return true if connected
     */
    bool isConnected() const;

    /**
     * @brief Set the LockScreen instance
     * This is necessary for the GreeterProxy to control the lock screen visibility
     *
     * @param lockScreen LockScreen instance
     */
    inline void setLockScreen(LockScreen *lockScreen) { m_lockScreen = lockScreen; };

    /**
     * @brief Recompute hasActiveSession and emit the change if it flipped
     */
    void syncHasActiveSession();

    /**
     * @brief Activate the desktop of the user running Treeland
     * Without DDM no daemon message creates it, so do it from the user's logind session.
     */
    void activateRunningUserSession();

    void bindLockScreenManager(LockScreenManager *manager);

public Q_SLOTS:

    /////////////
    // Actions //
    /////////////

    /** @brief Power off the system. Need to be connected with DDM. */
    void powerOff();

    /** @brief Reboot the system. Need to be connected with DDM. */
    void reboot();

    /** @brief Suspend the system. Need to be connected with DDM. */
    void suspend();

    /** @brief Hibernate the system. Need to be connected with DDM. */
    void hibernate();

    /** @brief Hybrid sleep the system. Need to be connected with DDM. */
    void hybridSleep();

    /** @brief Login given user with given password for given desktop session.
     * This function will call DDM to perform the login.
     *
     * Listen to org.freedesktop.login1.Manager.SessionNew signal to
     * detect if new sessions successfully logged in, and listen to
     * failedAttempts property to detect failed login attempts.
     *
     * @param user Username
     * @param password Password
     * @param sessionIndex Index of the desktop session in the session model
     */
    void login(const QString &user, const QString &password, int sessionIndex);

    /** @brief Lock the current active session.
     * This function will call DDM to perform the lock.
     *
     * Listen to org.freedesktop.login1.Session.Lock signal to detect
     * if the session is successfully locked.
     */
    void lock();

    /** @brief Unlock given user with given password.
     * This function will call DDM to perform the unlock.
     *
     * Listen to org.freedesktop.login1.Session.Unlock signal to
     * detect if the session is successfully unlocked, and listen to
     * failedAttempts property to detect failed unlock attempts.
     *
     * @param user Username
     * @param password Password
     */
    void unlock(const QString &user, const QString &password);

    /** @brief Clear the compositor lock state without DDM/PAM authentication.
     * This is an explicit privileged debug/testing bypass.
     * @return true if a locked state was cleared
     */
    bool unlockWithoutAuthentication();

    /** @brief Logout the current active session.
     * This function will call DDM to perform the logout.
     *
     * Listen to org.freedesktop.login1.Manager.SessionRemoved signal to
     * detect if the session is successfully logged out.
     */
    void logout();

private Q_SLOTS:

    ///////////////////////
    // DDM Communication //
    ///////////////////////

    void connected();
    void disconnected();
    void readyRead();
    void error();

    //////////////////////////////
    // Logind session listeners //
    //////////////////////////////

    /** @brief Listener for org.freederktop.login1.Manager.SessionNew */
    void onSessionNew(const QString &id, const QDBusObjectPath &session);

    /** @brief Listener for org.freederktop.login1.Manager.SessionRemoved */
    void onSessionRemoved(const QString &id, const QDBusObjectPath &session);

    /** @brief Listener for org.freedesktop.login1.Manager.PrepareForSleep */
    void onPrepareForSleep(bool preparing);

    /** @brief Defer session removal while logind reports shutdown in progress */
    void onPrepareForShutdown(bool preparing);
    void onPreparingForShutdownQueried(QDBusPendingCallWatcher *watcher);
Q_SIGNALS:
    void informationMessage(const QString &message);

    void switchUser();

    void socketDisconnected();
    void initialUserSelected();
    void userLoggedOut(const QString &username);

    /////////////////////////////
    // Property change signals //
    /////////////////////////////

    /** @brief Emitted when host name changes. See hostName() */
    void hostNameChanged(const QString &hostName);

    /** @brief Emitted when power off capability changes. See canPowerOff() */
    void canPowerOffChanged      (bool canPowerOff);

    /** @brief Emitted when reboot capability changes. See canReboot() */
    void canRebootChanged        (bool canReboot);

    /** @brief Emitted when suspend capability changes. See canSuspend() */
    void canSuspendChanged       (bool canSuspend);

    /** @brief Emitted when hibernate capability changes. See canHibernate() */
    void canHibernateChanged     (bool canHibernate);

    /** @brief Emitted when hybrid sleep capability changes. See canHybridSleep() */
    void canHybridSleepChanged   (bool canHybridSleep);

    /** @brief Emitted when lock state changes. See isLocked() */
    void lockChanged             (bool isLocked);

    /** @brief Emitted when undecided state changes. See undecided() */
    void undecidedChanged        (bool undecided);

    /** @brief Emitted when failed attempts changes. See failedAttempts() */
    void failedAttemptsChanged   (int failedAttempts);

    /** @brief Emitted when the authentication pending state changes. See authPending() */
    void authPendingChanged();

    /** @brief Emitted when showShutdownView changes. See showShutdownView() */
    void showShutdownViewChanged (bool showShutdownView);

    /** @brief Emitted when preparingForSleep changes. See preparingForSleep() */
    void preparingForSleepChanged(bool preparingForSleep);

    /** @brief Emitted when shutdownMenuFocus changes. See shutdownMenuFocus() */
    void shutdownMenuFocusChanged(WaylandServer::ShutdownMenuFocus focus);

    /** @brief Emitted when showAnimation changes. See showAnimation() */
    void showAnimationChanged    (bool showAnimation);

    /** @brief Emitted when hasActiveSession changes. See hasActiveSession() */
    void hasActiveSessionChanged (bool hasActiveSession);

private:

    /////////////////////
    // Private methods //
    /////////////////////

    /**
     * @brief Set the lock state
     * This is the internal method to set the lock state (lockscreen
     * visibility, etc.) directly without calling DDM and
     * communicating with systemd-logind.
     *
     * @param isLocked true to set locked, false to set unlocked
     */
    void updateLockState(bool isLocked);

    void onSessionRelockRequested(const QString &id);

    /**
     * @brief Start waiting for the given user's authentication result.
     *
     * @param user Username submitted in the login or unlock request
     */
    void beginAuthentication(const QString &user);

    /** @brief Clear the pending authentication request, if any. */
    void finishAuthentication();

    /**
     * @brief Update the DDM communication socket
     */
    void updateAuthSocket();
    void sendConnect();
    void restoreLogindPath(const QString &id);
    void onLogindPathRestored(QDBusPendingCallWatcher *watcher,
                              const std::weak_ptr<Session> &expected);

    /**
     * @brief Check whether the user shown by the lockscreen has a session
     */
    bool currentUserHasSession() const;

    /////////////////////
    // Property values //
    /////////////////////

    struct DeferredSessionRemoval {
        QString id;
        QDBusObjectPath path;
    };

    QLocalSocket *m_socket{ nullptr };
    LockScreen *m_lockScreen{ nullptr };

    QString m_hostName{};

    bool m_canPowerOff      { false };
    bool m_canReboot        { false };
    bool m_canSuspend       { false };
    bool m_canHibernate     { false };
    bool m_canHybridSleep   { false };

    bool m_isLocked         { false };
    bool m_undecided        { true  };
    QTimer *m_undecidedTimer{ nullptr };
    std::weak_ptr<Session> m_pendingGreeterLock;
    int  m_failedAttempts   { 0     };
    QString m_authenticationUser;
    bool m_showShutdownView { false };
    bool m_preparingForSleep { false };
    bool m_preparingForShutdown { false };
    bool m_preparingForShutdownFromSignal { false };
    QList<DeferredSessionRemoval> m_deferredSessionRemovals;
    WaylandServer::ShutdownMenuFocus m_shutdownMenuFocus { WaylandServer::ShutdownMenuFocus::None };
    bool m_showAnimation    { true  };
    bool m_hasActiveSession { false };
    bool m_handshakeEnabled { false };
};
