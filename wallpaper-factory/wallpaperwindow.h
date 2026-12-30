// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QObject>
#include <QWindow>

class WallpaperWindowPrivate;

class WallpaperWindow : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
public:
    ~WallpaperWindow() override;

    QString source();
    void setSource(const QString &source);

    bool eventFilter(QObject *watched, QEvent *event) override;

    static WallpaperWindow *get(QWindow *window);
    static WallpaperWindow *qmlAttachedProperties(QObject *object);
    QWindow *parentWindow() const;

    bool loaded();
    void setLoaded(bool loaded);
    bool pointerTracking() const;
    void setPointerTracking(bool enabled, bool presses);
    bool tracksPress() const;
Q_SIGNALS:
    void sourceChanged();
    void positionChanged(double position);
    void playChanged(bool play);
    void slowDownChanged(uint32_t duration);
    void loadedChanged();
    void loadFailed();
    void playbackRateChanged(double rate);
    void pointerPositionChanged(double x, double y, bool inside);
    void desktopPressed(double x, double y);

private:
    void initializeShellIntegration();

    WallpaperWindow(QWindow *window);

private:
    std::unique_ptr<WallpaperWindowPrivate> d;
};
