// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QHash>
#include <QObject>
#include <QString>

#include <DConfig>

class WaylandServer;
class AppConfig;
class AppUserConfig;
class OutputConfig;
class SeatUserDConfig;
class TreelandConfig;
class TreelandUserConfig;

namespace EffectLevel {
enum Feature : int;
} // namespace EffectLevel

using EffectMask = quint64;

Q_MOC_INCLUDE("treelanduserconfig.hpp")
Q_MOC_INCLUDE("seatuserconfig.hpp")

template<typename Config>
bool configurationReady(Config *config)
{
    return config && (config->isInitializeSucceeded() || config->isInitializeFailed());
}

class DConfigManager : public QObject
{
    Q_OBJECT
public:
    explicit DConfigManager(QObject *parent = nullptr);
    ~DConfigManager() override;

    static DConfigManager *instance();

    bool isInitializeSucceeded() const;
    bool isInitializeFailed() const;

    TreelandConfig *globalConfig() const;
    TreelandUserConfig *userConfig(uint uid);
    SeatUserDConfig *userSeatConfig(uint uid, const QString &seatName);
    OutputConfig *outputConfig(const QString &outputName);
    AppConfig *appConfig(const QString &appId);
    AppUserConfig *appUserConfig(uint uid, const QString &appId);

    EffectMask effectMask(const TreelandUserConfig *config);
    bool isEffectEnabled(const TreelandUserConfig *config, EffectLevel::Feature feature);

    // Observes active-user changes; the desktop remains responsible for applying
    // the ready configuration to input, wallpaper, cursor and workspace services.
    void startWatchingActiveUserConfig(WaylandServer *server);
    void stopWatchingActiveUserConfig();

Q_SIGNALS:
    void configReady(const QString &username, TreelandUserConfig *config, SeatUserDConfig *seatConfig);
    void initializeSucceed();
    void initializeFailed();

private:
    void updateCurrentUser();
    void onPendingUserConfigInitialized();
    void onGlobalConfigInitializeSucceed(DTK_CORE_NAMESPACE::DConfig *config);
    void onGlobalConfigInitializeFailed();
    void onUserConfigInitialized();
    void onUserEffectLevelChanged();
    void onEffectConfigValueChanged(const QString &key, const QVariant &value);
    void onEffectConfigInitialized();
    void onEffectConfigDestroyed(QObject *config);

    static DConfigManager *s_instance;

    TreelandConfig *m_globalConfig = nullptr;
    QHash<uint, TreelandUserConfig *> m_userConfigs;
    QHash<TreelandUserConfig *, QString> m_lastEffectLevels;
    QHash<const QObject *, EffectMask> m_effectMasks;
    QHash<uint, QHash<QString, SeatUserDConfig *>> m_seatUserConfigs;
    QHash<QString, OutputConfig *> m_outputConfigs;
    QHash<QString, AppConfig *> m_appConfigs;
    QHash<uint, QHash<QString, AppUserConfig *>> m_appUserConfigs;

    WaylandServer *m_server = nullptr;
    QMetaObject::Connection m_currentUserChangedConnection;
    TreelandUserConfig *m_pendingUserConfig = nullptr;
    SeatUserDConfig *m_pendingSeatConfig = nullptr;
    QString m_pendingUserName;
};
