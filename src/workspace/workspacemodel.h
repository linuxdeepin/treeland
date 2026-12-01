// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "surface/surfacecontainer.h"

#include <forward_list>

class Output;
class SurfaceWrapper;
class Workspace;
Q_MOC_INCLUDE("workspace/workspace.h")

class WorkspaceModel : public SurfaceListModel
{
    friend class Workspace;
    friend class MultitaskviewSurfaceModel;
    Q_OBJECT
    Q_PROPERTY(Workspace *workspaceManager READ workspaceManager CONSTANT FINAL)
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
    // Next surface in the activation history after the current one that is owned by
    // `output`; nullptr when there is none.
    SurfaceWrapper *findNextActivedSurface(Output *output) const;
    void pushActivedSurface(SurfaceWrapper *surface);
    void removeActivedSurface(SurfaceWrapper *surface);
    void clearActivedSurface();

    int activeHistoryIndex(SurfaceWrapper *surface) const;
    bool laterActiveThan(SurfaceWrapper *a, SurfaceWrapper *b);

Q_SIGNALS:
    void nameChanged();
    void indexChanged();
    void visibleChanged();
    void opaqueChanged();

private:
    QString m_name;
    int m_id = -1;
    bool m_visible = false;
    bool m_opaque = true;
    std::forward_list<SurfaceWrapper *> m_activedSurfaceHistory;
};
