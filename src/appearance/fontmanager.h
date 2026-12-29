// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QFont>
#include <QObject>
#include <QPointer>

class SessionManager;
class TreelandUserConfig;
class UserModel;

class FontManager : public QObject
{
    Q_OBJECT

public:
    FontManager(SessionManager *sessions, UserModel *users, QObject *parent);

private:
    void updateConfig();
    void clearConfig();
    void setConfig(TreelandUserConfig *config);
    void syncFont();

    SessionManager *const m_sessions;
    QPointer<UserModel> m_users;
    const QFont m_defaultFont;
    TreelandUserConfig *m_config = nullptr;
};
