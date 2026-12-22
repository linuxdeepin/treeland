// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <memory>
#include "surface/surfacecontainer.h"
#include "surface/seatsurfacemanager.h"
#include "core/stackingorder.h"

#include <wglobal.h>

Q_MOC_INCLUDE(<wcursor.h>)

WAYLIB_SERVER_BEGIN_NAMESPACE
class WSurface;
class WSurfaceItem;
class WToplevelSurface;
class WOutputLayout;
class WCursor;
class WSeat;
class WInputDevice;
WAYLIB_SERVER_END_NAMESPACE

WAYLIB_SERVER_USE_NAMESPACE

class Output;

class OutputListModel : public ObjectListModel<Output>
{
    Q_OBJECT
    QML_ANONYMOUS

public:
    explicit OutputListModel(QObject *parent = nullptr);
};

class RootSurfaceContainer : public SurfaceContainer
{
    Q_OBJECT
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WOutputLayout *outputLayout READ outputLayout CONSTANT FINAL)
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WCursor *cursor READ cursor CONSTANT FINAL)
    Q_PROPERTY(Output *primaryOutput READ primaryOutput WRITE setPrimaryOutput NOTIFY primaryOutputChanged FINAL)
    Q_PROPERTY(OutputListModel* outputModel READ outputModel CONSTANT FINAL)

public:
    explicit RootSurfaceContainer(QQuickItem *parent);
    ~RootSurfaceContainer() override;

    enum ContainerZOrder
    {
        BackgroundZOrder = -2,
        BottomZOrder = -1,
        NormalZOrder = 0,
        MultitaskviewZOrder = 1,
        TopZOrder = 2,
        OverlayZOrder = 3,
        TaskBarZOrder = 4,
        MenuBarZOrder = 4,
        PopupZOrder = 5,
        CaptureLayerZOrder = 6,
        LockScreenZOrder = 7,
        GlobalOverlayZOrder = 100,
        SnapMaskLayerZOrder = 180,
        PrivilegedOverlayZOrder = 200, // Privileged overlay, above lock screen & lock screen popups
    };

    void init(WServer *server);

    SurfaceWrapper *getSurface(WSurface *surface) const;
    SurfaceWrapper *getSurface(WToplevelSurface *surface) const;
    void destroyForSurface(SurfaceWrapper *wrapper);

    SeatSurfaceManager *getSeatContainer(WSeat *seat) const;
    WSeat *getDefaultSeat() const;
    SeatSurfaceManager *getSeatContainerOrDefault(WSeat *seat = nullptr) const;

    bool beginMoveResizeForSeat(WSeat *seat, SurfaceWrapper *surface, Qt::Edges edges,
                               bool overrideCursor);
    void doMoveResizeForSeat(WSeat *seat, const QPointF &delta);
    void detectEdgeTilingForSeat(WSeat *seat);
    void endMoveResizeForSeat(WSeat *seat);
    void cancelMoveResizeForSeat(WSeat *seat);
    SurfaceWrapper *getMoveResizeSurfaceForSeat(WSeat *seat) const;
    bool isInMoveResizeForSeat(WSeat *seat) const;
    void setActivatedSurfaceForSeat(WSeat *seat, SurfaceWrapper *surface,
                                    Qt::FocusReason reason);
    SurfaceWrapper *getActivatedSurfaceForSeat(WSeat *seat) const;
    void setupSeatManagement();
    void dismissAllPopups();
    void givePopupFocus(SurfaceWrapper *popupWrapper);

    WOutputLayout *outputLayout() const;
    WCursor *cursor() const;

    Output *cursorOutput() const;
    Output *outputAt(const QPointF &pos) const;
    Output *outputForPopup(SurfaceWrapper *surface) const;
    void updateEdgeTilePreview(SurfaceWrapper::TileMode mode, Output *out, WSeat *seat = nullptr);
    Output *primaryOutput() const;
    void setPrimaryOutput(Output *output);
    const QList<Output *> &outputs() const;

    void addOutput(Output *output) override;
    void addOutput(Output *output, bool addToLayout);
    void removeOutput(Output *output) override;

    // TODO(Lyn): These global move/resize interfaces should eventually be moved into the Seat
    //       object (or SeatSurfaceManager), since move/resize state is inherently per-seat.
    void beginMoveResize(SurfaceWrapper *surface, Qt::Edges edges);
    void doMoveResize(const QPointF &incrementPos);
    void endMoveResize();
    SurfaceWrapper *moveResizeSurface() const;
    bool isInMoveResize() const;
    bool isSurfaceInMoveResize(const SurfaceWrapper *surface) const;

    OutputListModel *outputModel() const;
    bool isActiveLayoutOutput(const Output *output) const;
    void moveSurfacesToOutput(const QList<SurfaceWrapper *> &surfaces,
                              Output *targetOutput,
                              Output *sourceOutput = nullptr);
    void ensureSurfaceNormalPositionValid(SurfaceWrapper *surface);

    // Global stacking order. Every top-level surface registers here when it is
    // added to a band container, and every raise/lower/insert request goes
    // through this table so ordering never depends on childItems() indices.
    StackingOrder &stackingOrder() { return m_stackingOrder; }
    const StackingOrder &stackingOrder() const { return m_stackingOrder; }
    void restackSurface(SurfaceWrapper *surface);

public Q_SLOTS:
    void startMove(SurfaceWrapper *surface);
    void startResize(SurfaceWrapper *surface, Qt::Edges edges);
    void cancelMoveResize(SurfaceWrapper *surface);

Q_SIGNALS:
    void primaryOutputChanged();
    void cursorOutputChanged(Output *output);
    void moveResizeFinised(SurfaceWrapper *surface);

private:
    void addSurface(SurfaceWrapper *surface) override;
    void removeSurface(SurfaceWrapper *surface) override;

    void addBySubContainer(SurfaceContainer *, SurfaceWrapper *surface) override;
    void removeBySubContainer(SurfaceContainer *, SurfaceWrapper *surface) override;

    bool filterSurfaceGeometryChanged(SurfaceWrapper *surface,
                                      QRectF &newGeometry,
                                      const QRectF &oldGeometry) override;
    void endInteractiveMoveResize(SurfaceWrapper *surface) override;

    void ensureCursorVisible();
    // wlr_cursor starts at (100,100), so the initial cursor is not centered.
    // Center it on the primary output once; later output changes do not move it.
    void placeCursorOnPrimaryOutput();
    void updateCursorOutput();
    // `reason` names the trigger and is reported by treeland-debug: GeometryChanged
    // and AddOutput are the shapes that empty the list, EnabledChanged is the one
    // that refills it (it is triggered by Output::activeChanged; the label keeps
    // its historical name because it is part of the debug output).
    void updateSurfaceOutputs(SurfaceWrapper *surface, SurfaceWrapper::OutputsUpdateReason reason);
    // Recomputes the outputs of every window after an output joined the desktop: a
    // surface that left all outputs would otherwise never be re-entered.
    void onOutputActiveChanged();
    QQuickItem *ensureEdgeTilePreview();
    void onSeatAdded(WSeat *seat);
    void onSeatRemoved(WSeat *seat);

    void setupSurfaceRequestHandlers(SurfaceWrapper *surface);
    WSeat *determineSeatForRequest(SurfaceWrapper *surface);

    WOutputLayout *m_outputLayout = nullptr;
    std::unique_ptr<WAYLIB_SERVER_NAMESPACE::WListenerOwner> m_outputLayoutListenerOwner;
    OutputListModel *m_outputModel = nullptr;
    QPointer<Output> m_primaryOutput;
    QPointer<Output> m_cursorOutput;
    WCursor *m_cursor = nullptr;
    bool m_cursorPlaced = false;
    WSurfaceItem *m_dragSurfaceItem = nullptr;
    QPointer<QQuickItem> m_edgeTilePreview;
    StackingOrder m_stackingOrder;

    // Per-seat state management
    QMap<WSeat*, SeatSurfaceManager*> m_seatContainers;
};

Q_DECLARE_OPAQUE_POINTER(WAYLIB_SERVER_NAMESPACE::WOutputLayout *)
