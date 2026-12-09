// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "test-logind-service.h"

#include "utils/loginddbustypes.h"

#include <QDBusConnection>
#include <QDBusMetaType>
#include <QObject>

#include <pwd.h>
#include <unistd.h>

namespace {
constexpr auto logindService = "org.freedesktop.login1";
constexpr auto logindManagerPath = "/org/freedesktop/login1";
constexpr auto logindSessionPath = "/org/freedesktop/login1/session/_31";

// Only the members LoginStateQuery reads need to be live: ListSessions returns
// the single session below and its Properties GetAll replies with a graphical
// (wayland) active session, which makes the query finish with
// hasLoggedInUser=true. Treeland then takes the continueStartup() path and
// never runs the system prestart hooks.
class TestLogindManager : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.login1.Manager")

public:
    TestLogindManager(bool hasGraphicalSession, QString userName)
        : m_hasGraphicalSession(hasGraphicalSession)
        , m_userName(std::move(userName))
    {
    }

public Q_SLOTS:
    SessionInfoList ListSessions() const
    {
        if (!m_hasGraphicalSession)
            return {};

        SessionInfo session;
        session.sessionId = QStringLiteral("31");
        session.userId = getuid();
        session.userName = m_userName;
        session.seatId = QStringLiteral("seat0");
        session.sessionPath = QDBusObjectPath(QString::fromLatin1(logindSessionPath));
        return { session };
    }

private:
    bool m_hasGraphicalSession;
    QString m_userName;
};

class TestLogindSession : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.login1.Session")

public:
    // LoginStateQuery calls org.freedesktop.DBus.Properties.GetAll on this
    // object's interface. QtDBus handles the standard Properties interface
    // automatically and reads these properties from the metatype system.
    Q_PROPERTY(QString Type MEMBER type)
    Q_PROPERTY(QString State MEMBER state)

    QString type = QStringLiteral("wayland");
    QString state = QStringLiteral("active");
};
}

class TestLogindService::Private
{
public:
    explicit Private(bool hasGraphicalSession)
        : manager(hasGraphicalSession, currentUserName())
        , m_hasGraphicalSession(hasGraphicalSession)
    {
    }

    static QString currentUserName()
    {
        const auto *account = getpwuid(getuid());
        return account ? QString::fromLocal8Bit(account->pw_name) : QString();
    }

    TestLogindManager manager;
    TestLogindSession session;
    bool m_hasGraphicalSession;
};

TestLogindService::TestLogindService(bool hasGraphicalSession)
    : d(std::make_unique<Private>(hasGraphicalSession))
{
}

TestLogindService::~TestLogindService() = default;

bool TestLogindService::registerObjects()
{
    qDBusRegisterMetaType<SessionInfo>();
    qDBusRegisterMetaType<SessionInfoList>();

    auto connection = QDBusConnection::systemBus();
    constexpr auto exportOptions = QDBusConnection::ExportAllSlots
        | QDBusConnection::ExportAllProperties;
    if (!connection.isConnected()
        || !connection.registerService(QString::fromLatin1(logindService))
        || !connection.registerObject(QString::fromLatin1(logindManagerPath),
                                      &d->manager,
                                      exportOptions))
        return false;

    // The session object only matters when ListSessions reports one; with no
    // graphical session LoginStateQuery finishes right after the empty list.
    return !d->m_hasGraphicalSession
        || connection.registerObject(QString::fromLatin1(logindSessionPath),
                                     &d->session,
                                     exportOptions);
}

#include "test-logind-service.moc"
