// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "session.h"

#include <optional>

class WaylandServer;

class SessionManager : public QObject {
    Q_OBJECT
public:
    explicit SessionManager(WaylandServer *server);
    ~SessionManager();

    const QList<std::shared_ptr<Session>> &sessions() const { return m_sessions; };
    std::weak_ptr<Session> activeSession() const { return m_activeSession; };
    Session *activeSessionObject() const;
    std::shared_ptr<Session> sessionForClient(WClient *client) const;
    bool isActiveWindow(SurfaceWrapper *window) const;
    std::shared_ptr<Session> globalSession() const;

    bool activeSocketEnabled() const;
    void setActiveSocketEnabled(bool newEnabled);

    struct ActiveSessionUpdate
    {
        std::shared_ptr<Session> session;
        bool activeSessionChanged = false;

        explicit operator bool() const noexcept
        {
            return session != nullptr;
        }
    };

    ActiveSessionUpdate prepareActiveUserSession(const QString &username, const QString &id);
    void commitActiveUserSession(const ActiveSessionUpdate &update);
    void updateActiveUserSession(const QString &username, const QString &id);
    void removeSession(std::shared_ptr<Session> session);
    std::shared_ptr<Session> sessionForId(const QString &id) const;
    std::shared_ptr<Session> sessionForUid(uid_t uid) const;
    std::shared_ptr<Session> sessionForUser(const QString &username) const;
#ifndef DISABLE_XWAYLAND
    std::shared_ptr<Session> sessionForXWayland(WXWayland *xwayland) const;
#endif
    std::shared_ptr<Session> sessionForSocket(WSocket *socket) const;
    bool isDDEUserClient(WClient *client);
    void syncActiveSessionXSettings();
    void syncSessionScaleSettings();
    void syncActiveSessionXWaylandPrimaryOutput();
    // Create a background user session without changing the active desktop.
    std::shared_ptr<Session> ensureSession(const QString &id, QString username);

    // Test-only hook: the bootstrap desktop is created for the fixed "dde"
    // system account (see globalSession()), which protocol tests cannot rely
    // on existing in their build container. This overrides the uid used to
    // create that one session so it resolves without a real "dde" NSS entry,
    // while the session's username stays the literal "dde" that greeter,
    // ddm and scene code everywhere else match against. Production code
    // never calls this, so "dde" is always looked up via NSS as before.
    // Pass std::nullopt to clear the override.
    static void setBootstrapUidOverrideForTesting(std::optional<uid_t> uid);

Q_SIGNALS:
    void socketFileChanged();
    void sessionChanged();
    void activeSessionCleared();
    void sessionLock(Session *session);
    void sessionUnlock(Session *session);
    void xwaylandAuthChanged();

private:
    static inline std::optional<uid_t> s_bootstrapUidOverride = std::nullopt;
    std::weak_ptr<Session> m_activeSession;
    QList<std::shared_ptr<Session>> m_sessions;
    WallpaperLauncher *m_wallpaperLauncher { nullptr };
};
