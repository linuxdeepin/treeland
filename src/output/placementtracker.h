// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "placement/placement.h"
#include "surface/surfacewrapper.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QRectF>
#include <QString>

class OutputManager;
class RootSurfaceContainer;

// Tracks per-layout window placement and state snapshots (KWin PlacementTracker
// style) so windows evacuated during output unplug/disable/mode changes are
// restored to their previous output, geometry, and state when the layout returns.
class PlacementTracker : public QObject
{
    Q_OBJECT
public:
    struct WindowData
    {
        QString outputId;
        QRectF geometry;
        QRectF normalGeometry;
        QRectF normalGeometryArea;
        SurfaceWrapper::State state = SurfaceWrapper::State::Normal;
        SurfaceWrapper::TileMode tileMode = SurfaceWrapper::TileMode::None;
        QRectF tilingGeometry;
        quint64 interactiveMoveResizeCount = 0;

        bool isValid() const { return !outputId.isEmpty() && !geometry.isEmpty(); }
    };

    explicit PlacementTracker(RootSurfaceContainer *rootContainer,
                              OutputManager *outputManager,
                              QObject *parent = nullptr);

    void init(const QString &key);
    void inhibit();
    void uninhibit();
    bool isInhibited() const { return m_inhibitCount > 0; }
    void restore(const QString &key);

    void add(SurfaceWrapper *surface);
    void remove(SurfaceWrapper *surface);

private Q_SLOTS:
    void onSurfaceGeometryChanged();
    void onSurfaceNormalGeometryChanged();
    void onSurfaceOwnsOutputChanged();
    void onSurfaceStateChanged();
    void onSurfaceTileModeChanged();
    void onSurfaceInteractionFinished();
    void onSurfaceRoleChanged();
    void onSurfaceTypeChanged();
    void onSurfaceInvalidated();
    void onSurfaceDestroyed(QObject *obj);

private:
    static bool isCandidateType(const SurfaceWrapper *surface);
    static bool isTrackable(const SurfaceWrapper *surface);
    static Placement::PlacementSnapshotState snapshotState(const WindowData &data);
    WindowData dataForWindow(const SurfaceWrapper *surface) const;
    void eraseSurface(SurfaceWrapper *surface);
    bool canSave(const SurfaceWrapper *surface) const;
    WindowData *ensureCurrentEntry(SurfaceWrapper *surface);

    RootSurfaceContainer *m_rootContainer = nullptr;
    OutputManager *m_outputManager = nullptr;
    QHash<QString, QHash<SurfaceWrapper *, WindowData>> m_data;
    QHash<SurfaceWrapper *, WindowData> m_lastRestoreData;
    QList<SurfaceWrapper *> m_savedWindows;
    QString m_currentKey;
    int m_inhibitCount = 0;
};
