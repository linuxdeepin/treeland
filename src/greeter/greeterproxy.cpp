// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "greeterproxy.h"
#include "session/sessionmanager.h"

// Treeland
#include "greeter/sessionmodel.h"
#include "greeter/usermodel.h"
#include "core/waylandserver.h"
#include "session/session.h"
#include "common/treelandlogging.h"
#include "utils/cmdline.h"
#include "lockscreen/lockscreen.h"
#include "lockscreen/lockscreenmanager.h"
#include "treelandconfig.hpp"

// DDM
#include <Login1Manager.h>
#include <Messages.h>
#include <SocketWriter.h>

// Qt
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QGuiApplication>
#include <QLocalSocket>
#include <QScopeGuard>
#include <QVariantMap>

// Waylib
#include <woutputrenderwindow.h>

// System
#include <security/pam_appl.h>
#include <systemd/sd-login.h>
#include <pwd.h>
#include <unistd.h>

#include <QTimer>

#include <string_view>

using namespace DDM;

/////////////////////
// Local Functions //
/////////////////////

static bool localValidation(const QString &user, const QString &password)
{
    auto utf8Password = password.toUtf8();
    struct pam_conv conv = {
        []([[maybe_unused]] int num_msg,
           [[maybe_unused]] const struct pam_message **msg,
           struct pam_response **resp,
           void *appdata_ptr) {
            // pam uses free, we must malloc
            auto *reply = static_cast<pam_response *>(malloc(sizeof(pam_response)));
            reply->resp = strdup(static_cast<const char *>(appdata_ptr)); // Send password to PAM
            reply->resp_retcode = 0;
            *resp = reply;
            return PAM_SUCCESS;
        },
        static_cast<void *>(utf8Password.data()),
    };

    pam_handle_t *pamh = nullptr;

    int retval = pam_start("login", user.toUtf8().data(), &conv, &pamh);
    if (retval != PAM_SUCCESS) {
        return false;
    }

    retval = pam_authenticate(pamh, 0);
    pam_end(pamh, retval);

    return retval == PAM_SUCCESS;
}

static bool isUserDesktopSession(const QString &id)
{
    const auto encodedId = id.toLocal8Bit();
    const auto *sessionId = encodedId.constData();
    if (sd_session_is_remote(sessionId) != 0)
        return false;

    char *type = nullptr;
    char *sessionClass = nullptr;
    const auto cleanup = qScopeGuard([&] {
        free(type);
        free(sessionClass);
    });
    if (sd_session_get_type(sessionId, &type) < 0 || std::string_view(type) != "wayland")
        return false;
    if (sd_session_get_class(sessionId, &sessionClass) < 0)
        return false;

    const std::string_view desktopClass(sessionClass);
    return desktopClass == "user" || desktopClass == "user-early";
}

static inline UserModel *userModel()
{
    return WaylandServer::instance()->userModel();
}

static inline SessionModel *sessionModel()
{
    return WaylandServer::instance()->sessionModel();
}

/////////////////////////////////
// Constructor & Deconstructor //
/////////////////////////////////

GreeterProxy::GreeterProxy(QObject *parent)
    : QObject(parent)
{
    // The selected user determines whether to show a locked session or the login screen.
    connect(userModel(), &UserModel::currentUserNameChanged, this, &GreeterProxy::syncHasActiveSession);

    m_socket = new QLocalSocket(this);
    auto conn = QDBusConnection::systemBus();
    auto *displayManagerWatcher =
        new QDBusServiceWatcher(QStringLiteral("org.deepin.DisplayManager"),
                                conn,
                                QDBusServiceWatcher::WatchForRegistration
                                    | QDBusServiceWatcher::WatchForUnregistration,
                                this);
    connect(displayManagerWatcher,
            &QDBusServiceWatcher::serviceRegistered,
            this,
            [this](const QString &) {
                qCInfo(lcTlGreeter) << "Display manager service registered";
                updateAuthSocket();
            });
    connect(displayManagerWatcher,
            &QDBusServiceWatcher::serviceUnregistered,
            this,
            [this](const QString &) {
                qCWarning(lcTlGreeter) << "Display manager service unregistered";
                m_socket->abort();
            });

    // connect signals
    connect(m_socket, &QLocalSocket::connected, this, &GreeterProxy::connected);
    connect(m_socket, &QLocalSocket::disconnected, this, &GreeterProxy::disconnected);
    connect(m_socket, &QLocalSocket::readyRead, this, &GreeterProxy::readyRead);
    connect(m_socket, &QLocalSocket::errorOccurred, this, &GreeterProxy::error);

    // Fallback: if DDM never decides (ShowGreeter / UserActivateMessage), show
    // the greeter after a grace period instead of staying on the wallpaper.
    m_undecidedTimer = new QTimer(this);
    m_undecidedTimer->setSingleShot(true);
    m_undecidedTimer->setInterval(5000);
    connect(m_undecidedTimer, &QTimer::timeout, this, [this] {
        if (m_undecided) {
            qCWarning(lcTlGreeter) << "DDM did not decide in time, showing greeter by fallback";
            lock();
        }
    });
    m_undecided = CmdLine::ref().useLockScreen();

    conn.connect(Logind::serviceName(),
                 Logind::managerPath(),
                 Logind::managerIfaceName(),
                 "SessionNew",
                 this,
                 SLOT(onSessionNew(QString, QDBusObjectPath)));
    conn.connect(Logind::serviceName(),
                 Logind::managerPath(),
                 Logind::managerIfaceName(),
                 "SessionRemoved",
                 this,
                 SLOT(onSessionRemoved(QString, QDBusObjectPath)));
    conn.connect(Logind::serviceName(),
                 Logind::managerPath(),
                 Logind::managerIfaceName(),
                 "PrepareForSleep",
                 this,
                 SLOT(onPrepareForSleep(bool)));
    conn.connect(Logind::serviceName(),
                 Logind::managerPath(),
                 Logind::managerIfaceName(),
                 "PrepareForShutdown",
                 this,
                 SLOT(onPrepareForShutdown(bool)));
    if (Logind::managerIfaceName() == QLatin1String("org.freedesktop.login1.Manager")) {
        auto request = QDBusMessage::createMethodCall(Logind::serviceName(),
            Logind::managerPath(), QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("Get"));
        request << Logind::managerIfaceName() << QStringLiteral("PreparingForShutdown");
        auto *watcher = new QDBusPendingCallWatcher(
            QDBusConnection::systemBus().asyncCall(request, 1000), this);
        connect(watcher, &QDBusPendingCallWatcher::finished,
                this, &GreeterProxy::onPreparingForShutdownQueried);
    }
    conn.connect("org.deepin.DisplayManager",
                 "/org/deepin/DisplayManager",
                 "org.deepin.DisplayManager",
                 "AuthInfoChanged",
                 this,
                 SLOT(updateAuthSocket()));

    updateAuthSocket();
}

GreeterProxy::~GreeterProxy() { }

////////////////////////
// Properties setters //
////////////////////////

void GreeterProxy::setShowShutdownView(bool show) {
    if (m_showShutdownView != show) {
        m_showShutdownView = show;
        Q_EMIT showShutdownViewChanged(show);
        // The focus belongs to one showing of the menu: drop it when the menu
        // closes so a later open never inherits this request.
        if (!show)
            setShutdownMenuFocus(WaylandServer::ShutdownMenuFocus::None);
    }
}

void GreeterProxy::setShutdownMenuFocus(WaylandServer::ShutdownMenuFocus focus) {
    if (m_shutdownMenuFocus != focus) {
        m_shutdownMenuFocus = focus;
        Q_EMIT shutdownMenuFocusChanged(focus);
    }
}

void GreeterProxy::bindLockScreenManager(LockScreenManager *manager)
{
    connect(manager, &LockScreenManager::sessionLockStateRequested,
            this, &GreeterProxy::updateLockState, Qt::UniqueConnection);
    connect(manager, &LockScreenManager::sessionRelockRequested,
            this, &GreeterProxy::onSessionRelockRequested, Qt::UniqueConnection);
}

void GreeterProxy::updateLockState(bool isLocked)
{
    if (isLocked && !m_isLocked) {
        m_isLocked = true;
        if (m_undecided) {
            m_undecided = false;
            m_undecidedTimer->stop();
            Q_EMIT undecidedChanged(false);
        }
        if (m_lockScreen && !m_lockScreen->isVisible())
            m_lockScreen->lock();
        Q_EMIT lockChanged(true);
    } else if (!isLocked && m_isLocked) {
        m_failedAttempts = 0;
        Q_EMIT failedAttemptsChanged(0);
        m_isLocked = false;
        if (m_lockScreen && m_lockScreen->isVisible())
            Q_EMIT m_lockScreen->unlock();
        Q_EMIT lockChanged(false);
    }
    if (m_showShutdownView)
        setShowShutdownView(false);
}

void GreeterProxy::beginAuthentication(const QString &user)
{
    m_authenticationUser = user;
    Q_EMIT authPendingChanged();
}

void GreeterProxy::finishAuthentication()
{
    if (!authPending())
        return;

    m_authenticationUser.clear();
    Q_EMIT authPendingChanged();
}

///////////
// Slots //
///////////

void GreeterProxy::powerOff()
{
    SocketWriter(m_socket) << quint32(GreeterMessages::PowerOff);
}

void GreeterProxy::reboot()
{
    SocketWriter(m_socket) << quint32(GreeterMessages::Reboot);
}

void GreeterProxy::suspend()
{
    SocketWriter(m_socket) << quint32(GreeterMessages::Suspend);
}

void GreeterProxy::hibernate()
{
    SocketWriter(m_socket) << quint32(GreeterMessages::Hibernate);
}

void GreeterProxy::hybridSleep()
{
    SocketWriter(m_socket) << quint32(GreeterMessages::HybridSleep);
}

void GreeterProxy::login(const QString &user, const QString &password, const int sessionIndex)
{
    if (authPending())
        return;

    if (!m_socket->isValid()) {
        qCDebug(lcTlGreeter) << "Socket is not valid. Local password check.";
        if (localValidation(user, password)) {
            updateLockState(false);
        } else {
            Q_EMIT failedAttemptsChanged(++m_failedAttempts);
        }
        return;
    }

    // get model index
    QModelIndex index = sessionModel()->index(sessionIndex, 0);

    // send command to the daemon
    QString name = sessionModel()->data(index, SessionModel::FileRole).toString();
    if (!WaylandServer::instance()->globalConfig()->showSessionSelection()) {
        for (int row = 0; row < sessionModel()->rowCount(); ++row) {
            const auto candidate = sessionModel()->index(row, 0);
            if (sessionModel()->data(candidate, SessionModel::NameRole).toString() == QStringLiteral("Treeland")) {
                name = sessionModel()->data(candidate, SessionModel::FileRole).toString();
                break;
            }
        }
    }
    qCInfo(lcTlGreeter) << "Logging user" << user << "in with session" << name;
    beginAuthentication(user);
    SocketWriter(m_socket) << quint32(GreeterMessages::Login) << user << password << name;
}

void GreeterProxy::unlock(const QString &user, const QString &password)
{
    if (authPending())
        return;

    if (!m_socket->isValid()) {
        qCDebug(lcTlGreeter) << "Socket is not valid. Local password check.";
        if (localValidation(user, password)) {
            updateLockState(false);
        } else {
            Q_EMIT failedAttemptsChanged(++m_failedAttempts);
        }
        return;
    }

    auto userInfo = userModel()->get(user);
    if (userInfo.isValid()) {
        qCInfo(lcTlGreeter) << "Unlocking user" << user;
        beginAuthentication(user);
        SocketWriter(m_socket) << quint32(GreeterMessages::Unlock) << user << password;
    }
}

bool GreeterProxy::unlockWithoutAuthentication()
{
    if (!m_isLocked || authPending())
        return false;

    updateLockState(false);
    return !m_isLocked;
}

void GreeterProxy::logout()
{
    auto session = WaylandServer::instance()->sessionManager()->activeSession().lock();
    qCInfo(lcTlGreeter) << "Logging user" << session->username() << "out with session id" << session->id();
    SocketWriter(m_socket) << quint32(GreeterMessages::Logout) << session->id();
}

void GreeterProxy::lock()
{
    auto session = WaylandServer::instance()->sessionManager()->activeSession().lock();
    if (!session || session->username() == "dde") {
        qCInfo(lcTlGreeter) << "Trying to lock when no user session active, show lockscreen directly.";
        updateLockState(true);
        return;
    }
    // Allow the timeout fallback without cancelling a late subscription.
    if (m_pendingGreeterLock.lock() == session && session->logindPath().isEmpty()
        && m_undecidedTimer->isActive())
        return;
    qCInfo(lcTlGreeter) << "Locking user" << session->username() << "with session id" << session->id();
    SocketWriter(m_socket) << quint32(GreeterMessages::Lock) << session->id();
}

void GreeterProxy::onSessionRelockRequested(const QString &id)
{
    SocketWriter(m_socket) << quint32(GreeterMessages::Lock) << id;
}

//////////////////////////////
// Logind session listeners //
//////////////////////////////

void GreeterProxy::onSessionNew(const QString &id, const QDBusObjectPath &path)
{
    QByteArray sessionBa = id.toLocal8Bit();
    const char *session = sessionBa.constData();
    char *username = nullptr;
    char *service = nullptr;
    auto guard = qScopeGuard([&]() {
        if (username)
            free(username);
        if (service)
            free(service);
    });
    if (sd_session_get_username(session, &username) < 0) {
        qCWarning(lcTlGreeter) << "sd_session_get_username() failed for session id:" << id;
        return;
    }
    if (sd_session_get_service(session, &service) < 0) {
        qCWarning(lcTlGreeter) << "sd_session_get_service() failed for session id:" << id;
        return;
    }

    if (strncmp(service, "ddm", 3) == 0 && isUserDesktopSession(id)) {
        const QString user = QString::fromLocal8Bit(username);
        auto *sessions = WaylandServer::instance()->sessionManager();
        const auto desktop = sessions->ensureSession(id, user);
        if (!desktop || !desktop->subscribeLogind(path.path())) {
            qCWarning(lcTlGreeter) << "Cannot bind logind path to new desktop:" << id << path.path();
            return;
        }

        qCInfo(lcTlGreeter) << "New session added: id=" << id << ", user=" << user;
        userModel()->updateUserLoginState(user, true);

        // Activate the desktop after its logind listeners are installed.
        Q_EMIT userModel()->userLoggedIn(user, id);

        if (userModel()->currentUserName() == user)
            updateLockState(false);
        syncHasActiveSession();
    }
}

bool GreeterProxy::activateStandaloneSession()
{
    // dde-session forwards the login ID to the systemd user service, which
    // runs outside the original login scope.
    const auto id = qgetenv("XDG_SESSION_ID");
    const uid_t uid = getuid();
    uid_t owner;
    if (uid == 0 || uid != geteuid() || id.isEmpty()
        || sd_session_get_uid(id.constData(), &owner) < 0 || owner != uid) {
        qCCritical(lcTlGreeter) << "Invalid logind session" << id << "for Treeland user" << uid;
        return false;
    }

    const auto user = userModel()->getUser(uid);
    if (!user) {
        qCCritical(lcTlGreeter) << "Cannot find Treeland user for uid" << uid;
        return false;
    }
    return activateDesktop(user->userName(), QString::fromUtf8(id));
}

bool GreeterProxy::activateDesktop(const QString &user, const QString &sessionId)
{
    if (!WaylandServer::instance()->activateUserSession(user, sessionId)) {
        qCWarning(lcTlGreeter) << "Failed to activate desktop for user" << user << "session" << sessionId;
        return false;
    }

    restoreLogindPath(sessionId);
    syncHasActiveSession();
    qCInfo(lcTlGreeter) << "activate successfully: " << user << ", XDG_SESSION_ID: " << sessionId;
    return true;
}

void GreeterProxy::restoreLogindPath(const QString &id)
{
    const auto session = WaylandServer::instance()->sessionManager()->sessionForId(id);
    if (!session || !session->logindPath().isEmpty())
        return;
    auto request = QDBusMessage::createMethodCall(Logind::serviceName(),
        Logind::managerPath(), Logind::managerIfaceName(),
        QStringLiteral("GetSession"));
    request << id;
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(request), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, expected = std::weak_ptr<Session>(session)](QDBusPendingCallWatcher *reply) {
                onLogindPathRestored(reply, expected);
            });
}

void GreeterProxy::onLogindPathRestored(QDBusPendingCallWatcher *watcher,
                                       const std::weak_ptr<Session> &expected)
{
    const QDBusPendingReply<QDBusObjectPath> reply = *watcher;
    watcher->deleteLater();
    const auto session = expected.lock();
    auto *sessions = WaylandServer::instance()->sessionManager();
    if (!session || sessions->sessionForId(session->id()) != session)
        return;
    if (session->logindPath().isEmpty()) {
        if (reply.isError()) {
            qCWarning(lcTlGreeter) << "Cannot restore logind path:" << session->id() << reply.error().message();
            return;
        }
        if (!isUserDesktopSession(session->id()))
            return;
        if (!session->subscribeLogind(reply.value().path())) {
            qCWarning(lcTlGreeter) << "Cannot bind restored logind path:" << session->id() << reply.value().path();
            return;
        }
    }

    if (m_pendingGreeterLock.lock() == session) {
        m_pendingGreeterLock.reset();
        if (m_undecided && sessions->activeSession().lock() == session)
            lock();
    }
}

void GreeterProxy::onSessionRemoved(const QString &id, const QDBusObjectPath &path)
{
    auto *sessionManager = WaylandServer::instance()->sessionManager();
    auto session = sessionManager->sessionForId(id);
    if (session && (session->logindPath().isEmpty() || session->logindPath() == path.path())) {
        QString username = session->username();
        if (m_preparingForShutdown) {
            qCInfo(lcTlGreeter) << "Deferring session removal during shutdown: id=" << id
                                << ", user=" << username;
            m_deferredSessionRemovals.append({ id, path });
            return;
        }
        qCInfo(lcTlGreeter) << "Session removed: id=" << id << ", user=" << username;
        const bool wasActive = sessionManager->activeSession().lock() == session;
        userModel()->updateUserLoginState(username, false);
        sessionManager->removeSession(session);
        // Update before showing the greeter, so the lockscreen is not painted
        // as locked for one frame.
        syncHasActiveSession();
        Q_EMIT userLoggedOut(username);
        if (wasActive)
            updateLockState(true);
    }
}

void GreeterProxy::onPrepareForSleep(bool preparing)
{
    qCInfo(lcTlGreeter) << "logind PrepareForSleep:" << preparing;
    if (m_preparingForSleep != preparing) {
        m_preparingForSleep = preparing;
        Q_EMIT preparingForSleepChanged(preparing);
    }
}

void GreeterProxy::onPrepareForShutdown(bool preparing)
{
    m_preparingForShutdownFromSignal = true;
    qCInfo(lcTlGreeter) << "logind PrepareForShutdown:" << preparing;
    if (m_preparingForShutdown == preparing)
        return;
    m_preparingForShutdown = preparing;
    if (preparing)
        return;

    const auto deferred = m_deferredSessionRemovals;
    m_deferredSessionRemovals.clear();
    for (const auto &removal : deferred)
        onSessionRemoved(removal.id, removal.path);
}

void GreeterProxy::onPreparingForShutdownQueried(QDBusPendingCallWatcher *watcher)
{
    watcher->deleteLater();
    if (m_preparingForShutdownFromSignal)
        return;

    const QDBusPendingReply<QDBusVariant> reply = *watcher;
    if (reply.isError()) {
        qCWarning(lcTlGreeter) << "Cannot query logind PreparingForShutdown:"
                               << reply.error().message();
        return;
    }
    if (!reply.value().variant().toBool() || m_preparingForShutdown)
        return;
    qCInfo(lcTlGreeter) << "logind reports shutdown already in progress";
    m_preparingForShutdown = true;
}

bool GreeterProxy::currentUserHasSession() const
{
    const QString user = userModel()->currentUserName();
    // The "dde" sentinel session belongs to the greeter, not to a logged-in user.
    if (user.isEmpty() || user == QLatin1String("dde"))
        return false;
    return WaylandServer::instance()->sessionManager()->sessionForUser(user) != nullptr;
}

void GreeterProxy::syncHasActiveSession()
{
    const bool hasActiveSession = currentUserHasSession();
    if (m_hasActiveSession == hasActiveSession)
        return;
    m_hasActiveSession = hasActiveSession;
    Q_EMIT hasActiveSessionChanged(hasActiveSession);
}

///////////////////////
// DDM Communication //
///////////////////////

bool GreeterProxy::isConnected() const
{
    return m_socket->state() == QLocalSocket::ConnectedState;
}

void GreeterProxy::connected()
{
    qCInfo(lcTlGreeter) << "Connected to the ddm";

    sendConnect();
}

void GreeterProxy::enableHandshake()
{
    if (m_handshakeEnabled) {
        return;
    }

    m_handshakeEnabled = true;
    if (m_undecided) {
        m_undecidedTimer->start();
    }
    sendConnect();
}

void GreeterProxy::sendConnect()
{
    if (!m_handshakeEnabled || !isConnected()) {
        return;
    }

    SocketWriter(m_socket)
        << quint32(GreeterMessages::Connect)
        << WaylandServer::instance()->sessionManager()->globalSession()->socket()->fullServerName();
}

void GreeterProxy::disconnected()
{
    qCWarning(lcTlGreeter) << "Disconnected from the ddm";

    m_pendingGreeterLock.reset();
    finishAuthentication();
    Q_EMIT socketDisconnected();
}

void GreeterProxy::error()
{
    qCCritical(lcTlGreeter) << "Socket error: " << m_socket->errorString();
    finishAuthentication();
}

void GreeterProxy::readyRead()
{
    // input stream
    QDataStream input(m_socket);

    while (input.device()->bytesAvailable()) {
        input.startTransaction();

        // read message
        quint32 message = 0;
        input >> message;

        switch (DaemonMessages(message)) {
        case DaemonMessages::Capabilities: {
            // log message
            qCDebug(lcTlGreeter) << "Message received from daemon: Capabilities";

            // read capabilities
            quint32 capabilities = 0;
            input >> capabilities;
            if (!input.commitTransaction())
                return;

            // parse capabilities
            m_canPowerOff = capabilities & Capability::PowerOff;
            m_canReboot = capabilities & Capability::Reboot;
            m_canSuspend = capabilities & Capability::Suspend;
            m_canHibernate = capabilities & Capability::Hibernate;
            m_canHybridSleep = capabilities & Capability::HybridSleep;

            // Q_EMIT signals
            Q_EMIT canPowerOffChanged(m_canPowerOff);
            Q_EMIT canRebootChanged(m_canReboot);
            Q_EMIT canSuspendChanged(m_canSuspend);
            Q_EMIT canHibernateChanged(m_canHibernate);
            Q_EMIT canHybridSleepChanged(m_canHybridSleep);
        } break;
        case DaemonMessages::HostName: {
            qCDebug(lcTlGreeter) << "Message received from daemon: HostName";

            // read host name
            input >> m_hostName;
            if (!input.commitTransaction())
                return;

            // Q_EMIT signal
            Q_EMIT hostNameChanged(m_hostName);
        } break;
        case DaemonMessages::LastLogin: {
            qCDebug(lcTlGreeter) << "Message received from daemon: LastLogin";

            QString lastUser, lastSession;
            input >> lastUser >> lastSession;
            if (!input.commitTransaction())
                return;

            userModel()->setLastUser(lastUser);
            sessionModel()->setLastSession(lastSession);
            Q_EMIT initialUserSelected();
        } break;
        case DaemonMessages::SessionDirs: {
            qCDebug(lcTlGreeter) << "Message received from daemon: SessionDirs";

            // read the directories the sessions are installed in
            QStringList waylandSessionDirs, x11SessionDirs;
            input >> waylandSessionDirs >> x11SessionDirs;
            if (!input.commitTransaction())
                return;

            sessionModel()->setSessionDirs(waylandSessionDirs, x11SessionDirs);
        } break;
        case DaemonMessages::LoginFailed: {
            QString user;
            input >> user;
            if (!input.commitTransaction())
                return;

            qCDebug(lcTlGreeter) << "Message received from daemon: LoginFailed" << user;

            finishAuthentication();
            Q_EMIT failedAttemptsChanged(++m_failedAttempts);
        } break;
        case DaemonMessages::InformationMessage: {
            QString message;
            input >> message;
            if (!input.commitTransaction())
                return;

            qCDebug(lcTlGreeter) << "Information Message received from daemon: " << message;
            Q_EMIT informationMessage(message);
        } break;
        case DaemonMessages::SwitchToGreeter: {
            if (!input.commitTransaction())
                return;

            qCInfo(lcTlGreeter) << "switch to greeter";
            lock();
        } break;
        case DaemonMessages::ShowGreeter: {
            if (!input.commitTransaction())
                return;

            qCInfo(lcTlGreeter) << "show greeter";
            // Hide the workspace now, but defer the DDM Lock request until
            // UserLoggedIn's asynchronous logind subscription is ready.
            auto *server = WaylandServer::instance();
            const auto session = server->sessionManager()->activeSession().lock();
            if (m_undecided && session && session->username() != "dde"
                && session->logindPath().isEmpty() && server->isLockScreenAvailable())
                m_pendingGreeterLock = session;
            server->showLockScreen(false);
        } break;
        case DaemonMessages::UserActivateMessage: {
            QString user;
            QString sessionId;
            input >> user >> sessionId;
            if (!input.commitTransaction())
                return;

            if (user == m_authenticationUser)
                finishAuthentication();

            // NOTE: maybe DDM will active dde user.
            if (!userModel()->getUser(user)) {
                qCInfo(lcTlGreeter) << "activate user, but switch to greeter";
                lock();
                break;
            }

            if (!activateDesktop(user, sessionId))
                break;

            updateLockState(false);

            // DDM drives the direct login (autologin / unlock), so the greeter
            // must hide unconditionally. onSessionNew's updateLockState(false) may never
            // fire (currentUserName mismatch / session service not "ddm"). When
            // still in the undecided state, the lock screen surface is visible
            // (wallpaper) but not locked, so updateLockState(false) alone would no-op:
            // restore the desktop mode and hide the surface explicitly.
            if (m_undecided) {
                m_undecided = false;
                m_undecidedTimer->stop();
                Q_EMIT undecidedChanged(false);
                if (m_lockScreen && m_lockScreen->isVisible()) {
                    Q_EMIT m_lockScreen->unlock();
                    m_lockScreen->setVisible(false);
                }
            }
        } break;
        case DaemonMessages::UserLoggedIn: {
            QString user;
            QString sessionId;
            input >> user >> sessionId;
            if (!input.commitTransaction())
                return;

            // This will happen after a crash recovery of treeland
            qCInfo(lcTlGreeter) << "User " << user << " is already logged in";
            auto userPtr = userModel()->getUser(user);

            // TODO: persist users entered via "Other" so they survive in UserModel; then remove
            // this fallback
            if (!userPtr && userModel()->tryAddNssUser(user)) {
                userPtr = userModel()->getUser(user);
            } else if (!userPtr) {
                // account already listed under another name form (user@domain); match by uid
                if (const passwd *pw = ::getpwnam(user.toLocal8Bit().constData())) {
                    userPtr = userModel()->getUser(static_cast<uid_t>(pw->pw_uid));
                }
            }

            if (userPtr) {
                userModel()->updateUserLoginState(user, true);
                Q_EMIT userModel()->userLoggedIn(user, sessionId);
                // Logind does not report the session again after a crash recovery.
                syncHasActiveSession();
                restoreLogindPath(sessionId);
            } else {
                qCWarning(lcTlGreeter) << "User " << user << " logged in but not found";
            }
        } break;
        default: {
            if (!input.commitTransaction())
                return;
            qCWarning(lcTlGreeter) << "Unknown message received from daemon." << message;
            return;
        }
        }
    }
}

void GreeterProxy::updateAuthSocket()
{
    QThreadPool::globalInstance()->start([this]() {
        QDBusInterface manager("org.deepin.DisplayManager",
                               "/org/deepin/DisplayManager",
                               "org.deepin.DisplayManager",
                               QDBusConnection::systemBus());
        QDBusReply<QString> reply = manager.call("AuthInfo");
        if (!reply.isValid()) {
            qCWarning(lcTlGreeter) << "Failed to get auth info from display manager:" << reply.error().message();
            return;
        }
        const QString &socket = reply.value();
        QMetaObject::invokeMethod(this, [this, socket] {
            if (m_socket->state() == QLocalSocket::ConnectedState)
                m_socket->disconnectFromServer();

            m_socket->connectToServer(socket);
        });
    });
}
