// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "placement/cascadesequencer.h"
#include "surface/surfacecontainer.h"

#include <forward_list>

class SurfaceWrapper;
class Workspace;
Q_MOC_INCLUDE("workspace/workspace.h")

class WorkspaceModel : public SurfaceListModel
{
    friend class Workspace;
    friend class MultitaskviewSurfaceModel;
    Q_OBJECT
    Q_PROPERTY(Workspace *workspaceManager READ workspaceManager CONSTANT FINAL)
    Q_PROPERTY(QList<SurfaceWrapper *> windows READ surfaces NOTIFY windowsChanged FINAL)
    Q_PROPERTY(int id READ id CONSTANT FINAL)
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY nameChanged FINAL)
    Q_PROPERTY(bool visible READ visible WRITE setVisible NOTIFY visibleChanged FINAL)
    Q_PROPERTY(bool opaque READ opaque WRITE setOpaque NOTIFY opaqueChanged FINAL)

    QML_ELEMENT
    QML_UNCREATABLE("Created only in C++")

public:
    explicit WorkspaceModel(QObject *parent,
                            int id,
                            std::forward_list<SurfaceWrapper *> activedSurfaceHistory);

    Workspace *workspaceManager() const;
    QString name() const;
    void setName(const QString &newName);

    int id() const;

    bool visible() const;
    void setVisible(bool visible);

    bool opaque() const;
    void setOpaque(bool opaque);

    void addSurface(SurfaceWrapper *surface) override;
    void removeSurface(SurfaceWrapper *surface) override;

    Q_INVOKABLE SurfaceWrapper *latestActiveSurface() const;
    Q_INVOKABLE SurfaceWrapper *activePenultimateWindow() const;
    Q_INVOKABLE SurfaceWrapper *findNextActivedSurface() const;

    // Most recently active, currently-visible (non-minimized) window with
    // the given appId, excluding `exclude`. Returns nullptr when no such
    // sibling exists -- used to decide whether a new window should cascade
    // from a sibling of its own app, or simply be centered (no sibling to
    // offset from, i.e. a standalone launch).
    SurfaceWrapper *latestActiveSurfaceOfApp(const QString &appId,
                                             SurfaceWrapper *exclude = nullptr) const;
    void pushActivedSurface(SurfaceWrapper *surface);
    void removeActivedSurface(SurfaceWrapper *surface);
    void clearActivedSurface();

    int activeHistoryIndex(SurfaceWrapper *surface) const;
    bool laterActiveThan(SurfaceWrapper *a, SurfaceWrapper *b);

    // The automatic-placement cascade sequence for this workspace. Callers
    // (Output::placeSmartCascaded) read/advance it via Placement::cascaded();
    // it resets naturally when this WorkspaceModel is destroyed.
    Placement::CascadeSequencer &cascadeSequencer();

Q_SIGNALS:
    void nameChanged();
    void windowsChanged();
    void indexChanged();
    void visibleChanged();
    void opaqueChanged();

private:
    QString m_name;
    int m_id = -1;
    bool m_visible = false;
    bool m_opaque = true;
    std::forward_list<SurfaceWrapper *> m_activedSurfaceHistory;
    Placement::CascadeSequencer m_cascadeSequencer;
};
