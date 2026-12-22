// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include "surface/surfacefilterproxymodel.h"
#include "workspace/workspacemodel.h"

#include <QObject>
#include <QPointer>

class TreelandUserConfig;
class WallpaperManager;
class SurfaceWrapper;
class Workspace;
class WorkspaceAnimationController;
Q_MOC_INCLUDE("workspace/workspaceanimationcontroller.h")
Q_MOC_INCLUDE("treelanduserconfig.hpp")

class WorkspaceListModel : public ObjectListModel<WorkspaceModel>
{
    Q_OBJECT
    QML_ANONYMOUS
public:
    explicit WorkspaceListModel(QObject *parent = nullptr);
    bool moveRows(const QModelIndex &sourceParent,
                  int sourceRow,
                  int count,
                  const QModelIndex &destinationParent,
                  int destinationChild) override;
};

class Workspace : public QObject
{
    Q_OBJECT
    Q_PROPERTY(SurfaceListModel *surfacesModel READ surfacesModel CONSTANT FINAL)
    Q_PROPERTY(TreelandUserConfig *config READ config CONSTANT FINAL)
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentIndexChanged FINAL)
    Q_PROPERTY(WorkspaceModel *current READ current NOTIFY currentChanged FINAL)
    Q_PROPERTY(SurfaceFilterProxyModel* currentFilter READ currentFilter NOTIFY currentFilterChanged FINAL)
    Q_PROPERTY(WorkspaceModel *showOnAllWorkspaceModel READ showOnAllWorkspaceModel CONSTANT FINAL)
    Q_PROPERTY(WorkspaceListModel *models READ models CONSTANT FINAL)
    Q_PROPERTY(WorkspaceAnimationController *animationController READ animationController CONSTANT FINAL)
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
    QML_ELEMENT
    QML_UNCREATABLE("Created only in C++")

public:
    explicit Workspace(TreelandUserConfig *config, QObject *parent = nullptr);
    TreelandUserConfig *config() const;
    void resetView();
    WallpaperManager *wallpaperManager() const;
    void setWallpaperManager(WallpaperManager *manager);

    // When workspaceId is -1 will move to current workspace
    Q_INVOKABLE void moveSurfaceTo(SurfaceWrapper *surface, int workspaceId = -1);
    Q_INVOKABLE int getLeftWorkspaceId(int workspaceId);
    Q_INVOKABLE int getRightWorkspaceId(int workspaceId);

    void addSurface(SurfaceWrapper *surface, int workspaceId);
    void addSurface(SurfaceWrapper *surface);
    const QList<SurfaceWrapper *> &surfaces() const;
    SurfaceListModel *surfacesModel() const { return m_surfaces; }
    Q_INVOKABLE void moveModelTo(int workspaceId, int destinationIndex);

    void removeSurface(SurfaceWrapper *surface);
    int modelIndexOfSurface(SurfaceWrapper *surface) const;

    // Whether this workspace belongs to the active session. Replaces the old
    // QQuickItem::isEnabled() check used before workspaces became QObject.
    bool isActive() const { return m_active; }
    void setActive(bool active);

    Q_INVOKABLE int createModel(const QString &name = QLatin1String(""), bool visible = false);
    Q_INVOKABLE void removeModel(int index);
    Q_INVOKABLE WorkspaceModel *modelAt(int index) const;
    Q_INVOKABLE WorkspaceModel *modelFromId(int id) const;

    void reloadFromConfig();

    int count() const;
    int currentIndex() const;
    WorkspaceModel *showOnAllWorkspaceModel() const;
    void setCurrentIndex(int newCurrentIndex);
    Q_INVOKABLE void switchToNext();
    Q_INVOKABLE void switchToPrev();
    Q_INVOKABLE void switchTo(int index, bool animated = true);
    Q_INVOKABLE void updateSwipe(qreal offset);
    Q_INVOKABLE void finishSwipe();

    WorkspaceModel *current() const;
    void setCurrent(WorkspaceModel *container);

    SurfaceFilterProxyModel *currentFilter();

    WorkspaceListModel *models();
    static inline constexpr int ShowOnAllWorkspaceId = -2;

    Q_INVOKABLE void startPreviewing(SurfaceWrapper *previewingItem);
    Q_INVOKABLE void stopPreviewing();

    void pushActivedSurface(SurfaceWrapper *surface);
    void removeActivedSurface(SurfaceWrapper *surface);
    void clearActivedSurface();
    void setSwitcherEnabled(bool enabled);

    WorkspaceAnimationController *animationController() const;
    void createSwitcher();
    void updateSurfaceOwnsOutput(SurfaceWrapper *surface);

    // The active switcher item owned by this workspace, if any. Used to know
    // whether a workspace switch left a switcher on screen.
    QQuickItem *switcher() const { return m_switcher; }
    void restackSwitcher();

Q_SIGNALS:
    void surfaceAdded(SurfaceWrapper *surface);
    void surfaceRemoved(SurfaceWrapper *surface);
    void currentChanged();
    void currentFilterChanged();
    void currentIndexChanged();
    void countChanged();
    void workspaceAdded();
    void workspaceRemoved(int index);
    void workspaceMoved(int from, int to);

private:
    int nextWorkspaceId() const;
    int doCreateModel(const QString &name, bool visible = false);
    void doRemoveModel(int index);
    void doSetCurrentIndex(int newCurrentIndex);

    bool ownsSurface(SurfaceWrapper *surface) const;

    TreelandUserConfig *const m_config;
    uint m_currentIndex;
    QPointer<WallpaperManager> m_wallpaperManager;
    WorkspaceListModel *m_models;
    WorkspaceModel *m_showOnAllWorkspaceModel;
    QPointer<QQuickItem> m_switcher;
    bool m_active = false;
    SurfaceFilterProxyModel *m_currentFilter;
    WorkspaceAnimationController *m_animationController;
    SurfaceListModel *m_surfaces;
    bool m_switcherEnabled = true;
    bool m_swipeActive = false;
    int m_swipeFrom = 0;
    qreal m_swipeOffset = 0;
    QPointer<SurfaceWrapper> m_previewingItem;
};
