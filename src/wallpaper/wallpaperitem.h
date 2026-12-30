// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wglobal.h"
#include "wsurfaceitem.h"
#include "greeter/usermodel.h"

Q_MOC_INCLUDE("workspace/workspace.h")

class TreelandWallpaperSurfaceInterfaceV1;

WAYLIB_SERVER_BEGIN_NAMESPACE
class WOutput;
WAYLIB_SERVER_END_NAMESPACE

WAYLIB_SERVER_USE_NAMESPACE

class WorkspaceModel;

class WallpaperItem : public WSurfaceItemContent
{
    Q_OBJECT
    Q_PROPERTY(WorkspaceModel* workspace READ workspace WRITE setWorkspace NOTIFY workspaceChanged FINAL)
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WOutput* output READ output WRITE setOutput NOTIFY outputChanged FINAL)
    Q_PROPERTY(WallpaperRole wallpaperRole READ wallpaperRole WRITE setWallpaperRole NOTIFY wallpaperRoleChanged FINAL)
    Q_PROPERTY(QString source READ source FINAL)
    Q_PROPERTY(WallpaperState wallpaperState READ wallpaperState WRITE setWallpaperState NOTIFY wallpaperStateChanged FINAL)
    Q_PROPERTY(bool play READ play WRITE setPlay NOTIFY playChanged FINAL)
    Q_PROPERTY(bool newWorkspacePreview READ newWorkspacePreview WRITE setNewWorkspacePreview NOTIFY newWorkspacePreviewChanged FINAL)

    QML_NAMED_ELEMENT(Wallpaper)
    QML_ADDED_IN_VERSION(1, 0)

public:
    enum WallpaperRole {
        Desktop    = 0x1,
        Lockscreen = 0x2
    };
    Q_ENUM(WallpaperRole)

    enum WallpaperState
    {
        Normal,
        Scale,
        ScaleWithoutAnimation,
    };
    Q_ENUM(WallpaperState)

    WallpaperItem(QQuickItem *parent = nullptr);
    ~WallpaperItem();

    WorkspaceModel *workspace();
    void setWorkspace(WorkspaceModel *workspace);

    WOutput *output();
    void setOutput(WOutput *output);

    enum WallpaperRole wallpaperRole();
    void setWallpaperRole(enum WallpaperRole role);

    enum WallpaperState wallpaperState();
    void setWallpaperState(enum WallpaperState state);

    QString source() const;

    bool play() const;
    void setPlay(bool value);

    bool newWorkspacePreview() const;
    void setNewWorkspacePreview(bool preview);

    Q_INVOKABLE void slowDown();
    void updateSurface();

Q_SIGNALS:
    void outputChanged();
    void workspaceChanged();
    void wallpaperRoleChanged();
    void wallpaperStateChanged();
    void playChanged();
    void newWorkspacePreviewChanged();

private Q_SLOTS:
    void handleCurrentuserChanged();
    void handleWorkspaceAdded();
    void handleWallpaperSurfaceAdded(TreelandWallpaperSurfaceInterfaceV1 *interface);

protected:
    WallpaperItem(QQuickItem *parent, bool autoUpdate);
    void setWallpaperSurface(TreelandWallpaperSurfaceInterfaceV1 *interface);

private:
    const bool m_autoUpdate;
    int m_userId = -1;
    QPointer<WorkspaceModel> m_workspace = nullptr;
    QPointer<WOutput> m_output = nullptr;
    enum WallpaperRole m_wallpaperRole = Desktop;
    enum WallpaperState m_state = Normal;
    QString m_source;
    QPointer<TreelandWallpaperSurfaceInterfaceV1> m_playbackSurface;
    bool m_play = true;
    bool m_newWorkspacePreview = false;
};
