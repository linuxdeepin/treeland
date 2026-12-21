// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "surface/surfacewrapper.h"
#include <wseat.h>
#include <wscoplistener.h>
#include <QQuickItem>
#include <QMap>
#include <QPointer>

class QTimer;

class RootSurfaceContainer;
class Output;
class WaylandServer;

class SeatSurfaceManager : public QObject
{
    Q_OBJECT

public:
    explicit SeatSurfaceManager(WSeat *seat, RootSurfaceContainer *parent);
    ~SeatSurfaceManager() override;

    WSeat *seat() const { return m_seat; }
    RootSurfaceContainer *rootContainer() const { return m_rootContainer; }
    SurfaceWrapper *activatedSurface() const { return m_activatedSurface; }
    void setActivatedSurface(SurfaceWrapper *surface, Qt::FocusReason reason);
    SurfaceWrapper *keyboardFocusSurface() const { return m_keyboardFocusSurface; }
    void setKeyboardFocusSurface(SurfaceWrapper *surface, Qt::FocusReason reason = Qt::OtherFocusReason);

    void restoreShowDesktopFocus();

    struct MoveResizeState {
        SurfaceWrapper *surface = nullptr;  ///< The surface being moved/resized
        Qt::Edges edges = Qt::Edges();      ///< Resize edges (empty for move)
        QRectF startGeometry;               ///< Geometry at start of move/resize
        QPointF initialPosition;            ///< Initial cursor position
        bool hasInitialPosition = false;    ///< Whether initialPosition was captured from a cursor
        bool settingPositionFlag = false;   ///< Flag to prevent recursive updates
        SurfaceWrapper::TileMode detectedTileMode =
            SurfaceWrapper::TileMode::None; ///< Edge-tiling mode detected during move
        bool edgeTilePreviewActive = false; ///< Whether the edge-tiling preview is activated
        bool edgeTileInnerBorder = false;   ///< Whether the detected edge is shared with an adjacent output (inner edge)
        Output *detectedTileOutput = nullptr;  ///< The output on which the edge was detected (for cross-screen preview updates)
        SurfaceWrapper::State initialState =
            SurfaceWrapper::State::Normal;  ///< Surface state before de-tiling at drag start
        SurfaceWrapper::TileMode initialTileMode =
            SurfaceWrapper::TileMode::None; ///< Tile mode before de-tiling at drag start
        QRectF initialNormalGeometry;       ///< Normal geometry before drag started
        QRectF initialNormalGeometryArea;   ///< Work area for initialNormalGeometry
        QRectF initialTilingGeometry;       ///< Tiling geometry before drag started
        QPointer<Output> initialOutput;     ///< Output owning the surface at drag start
        bool initialPositionAutomatic = false; ///< positionAutomatic() before drag started
    };

    enum class MoveResizeEnd
    {
        Commit,
        Discard,
    };

    MoveResizeState &moveResizeState() { return m_moveResizeState; }
    const MoveResizeState &moveResizeState() const { return m_moveResizeState; }
    void beginMoveResize(SurfaceWrapper *surface, Qt::Edges edges, bool overrideResizeCursor);
    void doMoveResize(const QPointF &delta);
    // Position keeping the cursor's grab point (relative to the window size)
    // fixed when the window size changes mid-drag.
    QPointF anchoredPosition(const QPointF &cursor, const QSizeF &size) const;
    void endMoveResize(bool alignLayerPosition = false,
                       MoveResizeEnd end = MoveResizeEnd::Commit,
                       bool applyDetectedTile = false);
    SurfaceWrapper *moveResizeSurface() const;
    void cancelMoveResize(SurfaceWrapper *surface);
    void cancelMoveResize();
    void setResizeClamp(qreal minW, qreal maxW, qreal minH, qreal maxH);
    void clearResizeClamp();
    void startEdgeTileDelay();
    void stopEdgeTileDelay();
    bool shouldHandleShortcuts() const;
    bool metaKeyPressed() const { return m_metaKeyPressed; }
    void setMetaKeyPressed(bool pressed);
    void surfaceDestroyed(SurfaceWrapper *surface);

    // Popup keyboard grab management
    void givePopupFocus(SurfaceWrapper *popupWrapper);
    void dismissPopups();
    bool hasPopupGrab() const { return m_hasPopupGrab; }

Q_SIGNALS:
    void activatedSurfaceChanged(SurfaceWrapper *surface);
    void moveResizeChanged(SurfaceWrapper *surface);

private:
    static WAYLIB_SERVER_NAMESPACE::WGlobal::CursorShape resizeCursorShape(Qt::Edges edges);
    void finishMoveResize(bool alignLayerPosition,
                          MoveResizeEnd end,
                          bool applyDetectedTile,
                          bool restoreCanceledState);
    void finishPopupGrab();
    void onActivatedSurfaceFocusCapabilityChanged();
    void onKeyboardGrabBegin(wlr_seat_keyboard_grab *grab);
    void onKeyboardGrabEnd(wlr_seat_keyboard_grab *grab);
    void onDragEnded();

    WSeat *m_seat = nullptr;
    RootSurfaceContainer *m_rootContainer = nullptr;

    // Per-seat state
    SurfaceWrapper *m_activatedSurface = nullptr;
    SurfaceWrapper *m_keyboardFocusSurface = nullptr;
    MoveResizeState m_moveResizeState;
    QPointer<WAYLIB_SERVER_NAMESPACE::WCursor> m_moveResizeCursor;
    bool m_metaKeyPressed = false;

    // Popup grab state
    bool m_hasPopupGrab = false;
    // Keyboard focus when the grab began; the surface to return it to once the
    // popup closes.
    QPointer<SurfaceWrapper> m_popupRestoreFocusTarget;
    QTimer *m_edgeTileDelayTimer = nullptr;

    bool m_resizeClampActive = false;
    qreal m_clampMinW = 0;
    qreal m_clampMaxW = 0;
    qreal m_clampMinH = 0;
    qreal m_clampMaxH = 0;
    QSizeF applyResizeClamp(const QSizeF &target) const;
    // Equivalent to the old QObject::connect on qw_seat; disconnect in the
    // destructor so wlr_seat_destroy does not assert on leftover listeners
    // when the seat is deleted before this object's deleteLater runs.
    WAYLIB_SERVER_NAMESPACE::WScopedListener keyboardGrabBeginListener;
    WAYLIB_SERVER_NAMESPACE::WScopedListener keyboardGrabEndListener;
};
