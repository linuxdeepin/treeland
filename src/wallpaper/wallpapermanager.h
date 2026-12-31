// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "output/output.h"
#include "wallpaper/wallpaperconfig.h"

#include <functional>
#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QPointer>

class TreelandWallpaperSurfaceInterfaceV1;
class Workspace;
class WorkspaceModel;
class TreelandWallpaperNotifierInterfaceV1;
class TreelandWallpaperShellInterfaceV1;
class TreelandUserConfig;

class WallpaperManager : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
public:
    enum UpdateReason
    {
        Normal,
        Scale,
    };

    using WallpaperLibrary = QMap<QString, TreelandWallpaperInterfaceV1::WallpaperType>;
    using LibraryProvider = std::function<WallpaperLibrary(wlr_output *)>;
    struct Services {
        LibraryProvider library;
        std::function<const QList<Output *> &()> outputs;
        std::function<TreelandWallpaperNotifierInterfaceV1 *()> notifier;
        TreelandWallpaperShellInterfaceV1 *factory;
        uint ownerUid;
    };
    WallpaperManager(TreelandUserConfig *config, Workspace *workspace, Services services,
                     QObject *parent = nullptr);
    ~WallpaperManager() override;
    WallpaperOutputConfig getOutputConfig(Output *output);
    WallpaperOutputConfig getOutputConfig(wlr_output *output);
    WallpaperOutputConfig getOutputConfig(const QString &id);
    void defaultWallpaperConfig();
    void ensureWallpaperConfigForOutput(Output *output);
    bool configContainsOutput(Output *output);
    QString wallpaperConfigToJsonString();
    void setOutputWallpaper(wlr_output *output,
                            int workspaceIndex,
                            const QString &fileSource,
                            TreelandWallpaperInterfaceV1::WallpaperRoles roles,
                            TreelandWallpaperInterfaceV1::WallpaperType type);
    QMap<QString, TreelandWallpaperInterfaceV1::WallpaperType> globalValidWallpaper(wlr_output *excludedOutput = nullptr);
    struct WallpaperInfo {
        QString source;
        TreelandWallpaperInterfaceV1::WallpaperType type = TreelandWallpaperInterfaceV1::Image;
    };
    WallpaperInfo newWorkspaceWallpaper(wlr_output *output);
    void syncWorkspaceCount();
    bool removeWorkspaceConfig(int index);
    bool moveWorkspaceConfig(int from, int to);
    void removeOutputWallpaper(wlr_output *output);
    QString desktopWallpaper(WOutput *output, WorkspaceModel *workspace);
    QString currentWorkspaceWallpaper(WOutput *output);
    bool hasCurrentShader(WOutput *output, const QString &source) const;
    QString currentLockScreenWallpaper(WOutput *output);
    static WallpaperOutputConfig currentGreeterWallpaper(const TreelandUserConfig &config, WOutput *output, uint ownerUid);

Q_SIGNALS:
    void updateWallpaper();

public Q_SLOTS:
    void loadWallpaperConfig();
    void onWallpaperAdded(TreelandWallpaperInterfaceV1 *interface);
    void onSourceChanged(int workspaceIndex, const QString &fileSource,
                         TreelandWallpaperInterfaceV1::WallpaperRoles roles,
                         TreelandWallpaperInterfaceV1::WallpaperType type);
    void handleWallpaperSurfaceAdded(TreelandWallpaperSurfaceInterfaceV1 *interface);

public:
    void refresh();

private:
    struct PendingShader {
        QString source;
        QPointer<WOutput> output;
        QPointer<WorkspaceModel> workspace;
        QPointer<TreelandWallpaperInterfaceV1> requester;
        TreelandWallpaperInterfaceV1::WallpaperRoles roles;
    };
    void watchShaderSurface(TreelandWallpaperSurfaceInterfaceV1 *surface);
    void finishShader(const QString &source, bool ready);
    void removeUnusedSource(const QString &source);
    WallpaperInfo resolveWallpaperInfo(const WallpaperOutputConfig &config) const;
    bool ensureWorkspaceConfigs(WallpaperOutputConfig &config, const WallpaperInfo &wallpaper);
    TreelandUserConfig *const m_config;
    Workspace *const m_workspace;
    const Services m_services;
    bool m_wallpaperConfigUpdated { false };
    QList<WallpaperOutputConfig> m_wallpaperConfig;
    QList<PendingShader> m_pendingShaders;
};
