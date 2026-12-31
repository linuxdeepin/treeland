// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include <memory>
#include <type_traits>
#include "surface/surfacelistmodel.h"
#include "surface/seatsurfacemanager.h"
#include "core/stackingorder.h"
#include "core/rootuiregistry.h"

#include <wglobal.h>
#include <woutputlayout.h>

Q_MOC_INCLUDE(<wcursor.h>)
Q_MOC_INCLUDE(<woutputlayout.h>)
Q_MOC_INCLUDE("output/output.h")

WAYLIB_SERVER_BEGIN_NAMESPACE
class WSurface;
class WSurfaceItem;
class WToplevelSurface;
class WCursor;
class WSeat;
class WInputDevice;
WAYLIB_SERVER_END_NAMESPACE

WAYLIB_SERVER_USE_NAMESPACE

// Z ordering for QQuickItem overlays parented directly to
// WOutputRenderWindow::contentItem() (siblings of RootSurfaceContainer, outside
// StackingLayer's coordinate space). Anchored below WOutputLayout::Layer::Cursor
// so their relative order is explicit and single-sourced:
//   DebugMenuBar < FpsDisplay < DragSurface < Cursor
enum class ContentOverlayLayer : int
{
    DebugMenuBar = -3,
    FpsDisplay = -2,
    DragSurface = -1,
};

constexpr qreal contentOverlayZ(ContentOverlayLayer layer) noexcept
{
    return static_cast<std::underlying_type_t<WOutputLayout::Layer>>(WOutputLayout::Layer::Cursor)
        + static_cast<int>(layer);
}

class Output;

class OutputListModel : public ObjectListModel<Output>
{
    Q_OBJECT
    QML_ANONYMOUS

public:
    explicit OutputListModel(QObject *parent = nullptr);
};

class RootSurfaceContainer : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(SurfaceListModel* model READ model CONSTANT FINAL)
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WOutputLayout *outputLayout READ outputLayout CONSTANT FINAL)
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WCursor *cursor READ cursor CONSTANT FINAL)
    Q_PROPERTY(Output *primaryOutput READ primaryOutput WRITE setPrimaryOutput NOTIFY primaryOutputChanged FINAL)
    Q_PROPERTY(OutputListModel* outputModel READ outputModel CONSTANT FINAL)

public:
    explicit RootSurfaceContainer(QQuickItem *parent);
    ~RootSurfaceContainer() override;

    void init(WServer *server);

    void setQmlEngine(QQmlEngine *engine);
    const QList<SurfaceWrapper *> &surfaces() const
    {
        return m_model->surfaces();
    }
    SurfaceListModel *model() const
    {
        return m_model;
    }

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

    void addOutput(Output *output);
    void addOutput(Output *output, bool addToLayout);
    void removeOutput(Output *output);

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
    // added, and every raise/lower/insert request goes through this table so
    // ordering never depends on childItems() indices.
    class StackingUpdateBlocker
    {
    public:
        explicit StackingUpdateBlocker(RootSurfaceContainer *root);
        ~StackingUpdateBlocker();
        StackingUpdateBlocker(const StackingUpdateBlocker &) = delete;
        StackingUpdateBlocker &operator=(const StackingUpdateBlocker &) = delete;
        StackingUpdateBlocker(StackingUpdateBlocker &&) = delete;
        StackingUpdateBlocker &operator=(StackingUpdateBlocker &&) = delete;

    private:
        QPointer<RootSurfaceContainer> m_root;
    };

    StackingOrder &stackingOrder() { return m_stackingOrder; }
    const StackingOrder &stackingOrder() const { return m_stackingOrder; }
    void restackSurface(SurfaceWrapper *surface);
    void markSurfaceStackingDirty(SurfaceWrapper *surface);
    void markBandStackingDirty(StackingLayer layer);

public Q_SLOTS:
    void startMove(SurfaceWrapper *surface);
    void startResize(SurfaceWrapper *surface, Qt::Edges edges);
    void cancelMoveResize(SurfaceWrapper *surface);

Q_SIGNALS:
    void surfaceAdded(SurfaceWrapper *surface);
    void surfaceAboutToRemove(SurfaceWrapper *surface);
    void surfaceRemoved(SurfaceWrapper *surface);
    void primaryOutputChanged();
    void outputAdded(Output *output);
    void outputAboutToRemove(Output *output);
    void cursorOutputChanged(Output *output);
    void moveResizeFinised(SurfaceWrapper *surface);
    void stackingOrderChanged();

public:
    void addSurface(SurfaceWrapper *surface);
    void removeSurface(SurfaceWrapper *surface);
    void registerRootUiItem(RootUiRole role, QQuickItem *item, const QString &tag = {});
    const RootUiRegistry &rootUiRegistry() const { return m_rootUiRegistry; }

    bool filterSurfaceGeometryChanged(SurfaceWrapper *surface,
                                      QRectF &newGeometry,
                                      const QRectF &oldGeometry);
    bool filterSurfaceStateChange(SurfaceWrapper *surface,
                                  SurfaceWrapper::State newState,
                                  SurfaceWrapper::State oldState);
    void endInteractiveMoveResize(SurfaceWrapper *surface);

private:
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
    void beginStackingUpdate();
    void endStackingUpdate();
    void flushDeferredStackingUpdates();
    void onFlushStackingUpdates(const QSet<StackingLayer> &dirtyBands, bool fullDirty);
    void syncStackingBand(StackingLayer band);

    SurfaceListModel *m_model = nullptr;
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
    StackingUpdateTransaction m_stackingTransaction;
    QList<QPointer<QObject>> m_lastFlushedOrder;
    RootUiRegistry m_rootUiRegistry;

    // Per-seat state management
    QMap<WSeat*, SeatSurfaceManager*> m_seatContainers;
};
