// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "fontmanager.h"

#include "dconfig/dconfigmanager.h"
#include "greeter/usermodel.h"
#include "session/sessionmanager.h"
#include "treelanduserconfig.hpp"

#include <QGuiApplication>

FontManager::FontManager(SessionManager *sessions, UserModel *users, QObject *parent)
    : QObject(parent)
    , m_sessions(sessions)
    , m_users(users)
    , m_defaultFont(QGuiApplication::font())
{
    connect(sessions, &SessionManager::sessionChanged, this, &FontManager::updateConfig);
    connect(sessions, &SessionManager::activeSessionCleared, this, &FontManager::clearConfig);
#ifndef DISABLE_DDM
    if (users)
        connect(users, &UserModel::currentUserNameChanged, this, &FontManager::updateConfig);
#endif
    updateConfig();
}

void FontManager::updateConfig()
{
#ifndef DISABLE_DDM
    if (const auto user = m_users ? m_users->currentUser() : nullptr) {
        setConfig(DConfigManager::instance()->userConfig(static_cast<uint>(user->UID())));
        return;
    }
#endif
    auto *session = m_sessions->activeSessionObject();
    setConfig(session && session != m_sessions->globalSession().get() ? session->config() : nullptr);
}

void FontManager::clearConfig()
{
    setConfig(nullptr);
}

void FontManager::setConfig(TreelandUserConfig *config)
{
    if (config == m_config)
        return;

    if (m_config)
        disconnect(m_config, nullptr, this, nullptr);

    m_config = config;
    if (config) {
        connect(config, &TreelandUserConfig::fontChanged, this, &FontManager::syncFont);
        connect(config, &TreelandUserConfig::fontSizeChanged, this, &FontManager::syncFont);
        connect(config, &TreelandUserConfig::configInitializeSucceed, this, &FontManager::syncFont);
        connect(config, &TreelandUserConfig::configInitializeFailed, this, &FontManager::syncFont);
    }
    syncFont();
}

void FontManager::syncFont()
{
    // Keep the previous font while the selected user's settings load.
    if (m_config && !configurationReady(m_config))
        return;

    QFont font = m_defaultFont;
    if (m_config && m_config->isInitializeSucceeded()) {
        const auto family = m_config->font();
        if (!family.isEmpty())
            font.setFamily(family);

        const auto size = m_config->fontSize();
        if (size > 0)
            font.setPointSizeF(size / 10.0);
    }
    QGuiApplication::setFont(font);
}
