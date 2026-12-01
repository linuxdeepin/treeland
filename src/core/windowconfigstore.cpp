// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "core/windowconfigstore.h"

#include "dconfig/dconfigmanager.h"
#include "appconfig.hpp"
#include "appuserconfig.hpp"
#include "treelandconfig.hpp"
#include "common/treelandlogging.h"

#include <QPointer>

WindowConfigStore::WindowConfigStore(uint uid, QObject *parent)
    : QObject(parent)
    , m_uid(uid)
{
}

void WindowConfigStore::saveLastSize(const QString &appId, const QSize &size)
{
    if (appId.isEmpty() || !size.isValid()) {
        qCWarning(lcTlCore) << "WindowConfigStore: saveLastSize invalid parameters for" << appId
                                << size;
        return;
    }

    auto *config = DConfigManager::instance()->appUserConfig(m_uid, appId);
    if (!config) {
        qCWarning(lcTlCore) << "WindowConfigStore: saveLastSize no config for" << appId;
        return;
    }

    qCDebug(lcTlCore) << "WindowConfigStore: save size for" << appId << "as" << size;
    config->setLastWindowWidth(size.width());
    config->setLastWindowHeight(size.height());
}

void WindowConfigStore::withSplashConfigFor(const QString &appId,
                                            QObject *context,
                                            std::function<void(const QSize &size,
                                                               const QString &darkPalette,
                                                               const QString &lightPalette,
                                                               qlonglong splashThemeType)> callback,
                                            std::function<void()> skipCallback) const
{
    Q_ASSERT_X(callback, Q_FUNC_INFO, "callback must be provided");
    Q_ASSERT_X(skipCallback, Q_FUNC_INFO, "skipCallback must be provided");

    if (appId.isEmpty()) {
        skipCallback();
        return;
    }

    auto *config = DConfigManager::instance()->appConfig(appId);
    auto *ctx = context ? context : const_cast<WindowConfigStore *>(this);
    const QPointer<WindowConfigStore> store(const_cast<WindowConfigStore *>(this));
    const auto applyConfig = [store, config, appId, ctx, callback, skipCallback] {
        if (!store)
            return;
        if (config->isInitializeFailed()) {
            qCWarning(lcTlConfig) << "AppConfig initialization failed for app" << appId
                                  << "- using in-memory values for prelaunch splash";
        }
        if (!config->enablePrelaunchSplash()) {
            skipCallback();
            return;
        }
        store->withSplashUserConfigFor(appId, ctx, callback);
    };
    if (configurationReady(config)) {
        applyConfig();
        return;
    }

    const QPointer<QObject> waitContext(new QObject(ctx));
    const auto applyAndDisconnect = [config, waitContext, applyConfig] {
        applyConfig();
        if (waitContext) {
            QObject::disconnect(config, nullptr, waitContext.data(), nullptr);
            waitContext->deleteLater();
        }
    };
    connect(config, &AppConfig::configInitializeSucceed, waitContext.data(),
            applyAndDisconnect, Qt::SingleShotConnection);
    connect(config, &AppConfig::configInitializeFailed, waitContext.data(),
            applyAndDisconnect, Qt::SingleShotConnection);
}

void WindowConfigStore::withSplashUserConfigFor(
    const QString &appId, QObject *context,
    std::function<void(const QSize &, const QString &, const QString &, qlonglong)> callback) const
{
    auto *config = DConfigManager::instance()->appUserConfig(m_uid, appId);
    const auto applyConfig = [config, appId, uid = m_uid, callback] {
        if (config->isInitializeFailed()) {
            qCWarning(lcTlConfig) << "AppUserConfig initialization failed for app" << appId
                                  << "and UID" << uid
                                  << "- using in-memory values for prelaunch splash";
        }
        const QSize size(static_cast<int>(config->lastWindowWidth()),
                         static_cast<int>(config->lastWindowHeight()));
        callback(size.isValid() ? size : QSize(), config->splashDarkPalette(),
                 config->splashLightPalette(), config->splashThemeType());
    };
    if (configurationReady(config)) {
        applyConfig();
        return;
    }

    const QPointer<QObject> waitContext(new QObject(context));
    const auto applyAndDisconnect = [config, waitContext, applyConfig] {
        applyConfig();
        if (waitContext) {
            QObject::disconnect(config, nullptr, waitContext.data(), nullptr);
            waitContext->deleteLater();
        }
    };
    connect(config, &AppUserConfig::configInitializeSucceed, waitContext.data(),
            applyAndDisconnect, Qt::SingleShotConnection);
    connect(config, &AppUserConfig::configInitializeFailed, waitContext.data(),
            applyAndDisconnect, Qt::SingleShotConnection);
}

void WindowConfigStore::recordSplashMismatch(const QString &appId)
{
    if (appId.isEmpty()) {
        return;
    }

    auto *globalConfig = DConfigManager::instance()->globalConfig();
    const int maxMismatchCount =
        static_cast<int>(globalConfig->prelaunchSplashMaxMismatchCount());
    if (maxMismatchCount <= 0) {
        return;
    }

    auto *config = DConfigManager::instance()->appConfig(appId);
    if (!configurationReady(config)) {
        qCWarning(lcTlCore) << "WindowConfigStore: recordSplashMismatch skipped, config "
                               "unavailable or not initialized for"
                            << appId;
        return;
    }

    int count = static_cast<int>(config->prelaunchSplashMismatchCount()) + 1;
    config->setPrelaunchSplashMismatchCount(count);
    qCInfo(lcTlCore) << "WindowConfigStore: splash mismatch count for" << appId << "is now"
                     << count;
    if (count >= maxMismatchCount) {
        config->setEnablePrelaunchSplash(false);
        config->setPrelaunchSplashMismatchCount(0);
        qCWarning(lcTlCore) << "WindowConfigStore: auto-disabled prelaunch splash for" << appId
                            << "after" << count << "consecutive mismatches";
    }
}

void WindowConfigStore::resetSplashMismatchCount(const QString &appId)
{
    if (appId.isEmpty()) {
        return;
    }

    auto *config = DConfigManager::instance()->appConfig(appId);
    if (!configurationReady(config)) {
        qCWarning(lcTlCore) << "WindowConfigStore: resetSplashMismatchCount skipped, config "
                               "unavailable or not initialized for"
                            << appId;
        return;
    }

    if (config->prelaunchSplashMismatchCount() != 0) {
        config->setPrelaunchSplashMismatchCount(0);
        qCDebug(lcTlCore) << "WindowConfigStore: reset splash mismatch count for" << appId;
    }
}
