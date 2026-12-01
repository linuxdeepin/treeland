// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <QObject>
#include <QSize>
#include <QString>

#include <functional>

// Window configuration persistence backed by dconfig
class WindowConfigStore : public QObject
{
    Q_OBJECT
public:
    explicit WindowConfigStore(uint uid, QObject *parent = nullptr);

    void saveLastSize(const QString &appId, const QSize &size);

    void withSplashConfigFor(
        const QString &appId,
        QObject *context,
        std::function<void(const QSize &size,
                           const QString &darkPalette,
                           const QString &lightPalette,
                           qlonglong splashThemeType)> callback,
        std::function<void()> skipCallback) const;

    void recordSplashMismatch(const QString &appId);
    void resetSplashMismatchCount(const QString &appId);

private:
    void withSplashUserConfigFor(
        const QString &appId, QObject *context,
        std::function<void(const QSize &, const QString &, const QString &, qlonglong)> callback) const;

    const uint m_uid;
};
