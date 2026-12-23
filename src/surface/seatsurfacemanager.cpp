// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "seatsurfacemanager.h"

#include "rootsurfacecontainer.h"
#include "treelanduserconfig.hpp"
#include "common/treelandlogging.h"
#include "core/waylandserver.h"
#include "showdesktop/showdesktop.h"
#include "seat/seatmanager.h"
#include "output/output.h"
#include "session/session.h"
#include "session/sessionprotocols.h"

#include <wcontainerof.h>
#include <winputdevice.h>
#include <wcursor.h>
#include <woutput.h>
#include <woutputitem.h>
#include <woutputlayout.h>
#include <wseat.h>
#include <wxdgshell.h>
#include <wxdgtoplevelsurface.h>
#include <wxdgpopupsurface.h>

#include <wlr_all.h>

#include <QDateTime>
#include <QMarginsF>
#include <QTimer>

WAYLIB_SERVER_USE_NAMESPACE

SeatSurfaceManager::SeatSurfaceManager(WSeat *seat, RootSurfaceContainer *parent)
    : QObject(parent)
    , m_seat(seat)
    , m_rootContainer(parent)
{
    Q_ASSERT(seat);
    Q_ASSERT(parent);

    auto *seatHandle = seat->handle();
    keyboardGrabBeginListener.init(&seatHandle->events.keyboard_grab_begin,
                                   this,
                                   &SeatSurfaceManager::onKeyboardGrabBegin);
    keyboardGrabEndListener.init(&seatHandle->events.keyboard_grab_end,
                                 this,
                                 &SeatSurfaceManager::onKeyboardGrabEnd);
    connect(m_seat, &WSeat::dragEnded, this, &SeatSurfaceManager::onDragEnded);
}

SeatSurfaceManager::~SeatSurfaceManager()
{
    // Drop native listeners before ~WScopedListener runs: on seat removal the
    // seat is detached/deleted before this object's deleteLater, and
    // wlr_seat_destroy asserts the keyboard_grab listener lists are empty.
    // (QObject::connect on qw_seat used to auto-disconnect.)
    keyboardGrabBeginListener.disconnect();
    keyboardGrabEndListener.disconnect();
    endMoveResize(/*alignLayerPosition=*/false, MoveResizeEnd::Discard);
}

void SeatSurfaceManager::setActivatedSurface(SurfaceWrapper *surface, Qt::FocusReason reason)
{
    Q_UNUSED(reason);
    if (surface && !surface->acceptKeyboardFocus()) {
        return;
    }

    if (m_activatedSurface == surface)
        return;

    if (m_activatedSurface) {
        disconnect(m_activatedSurface,
                   &SurfaceWrapper::hasFocusCapabilityChanged,
                   this,
                   &SeatSurfaceManager::onActivatedSurfaceFocusCapabilityChanged);
    }

    m_activatedSurface = surface;

    if (m_activatedSurface) {
        connect(m_activatedSurface,
                &SurfaceWrapper::hasFocusCapabilityChanged,
                this,
                &SeatSurfaceManager::onActivatedSurfaceFocusCapabilityChanged);
    }

    Q_EMIT activatedSurfaceChanged(surface);
}

void SeatSurfaceManager::onActivatedSurfaceFocusCapabilityChanged()
{
    if (!m_activatedSurface)
        return;

    auto *server = WaylandServer::instance();
    if (!server)
        return;

    // While showing the desktop, keyboard focus is on the desktop layer, not on the
    // (hidden) activated surface; a focus-capability change of the activated
    // surface must not yank keyboard focus back to the window.
    if (server->showDesktopState() == ShowDesktop::State::Show)
        return;

    if (m_activatedSurface->hasFocusCapability()) {
        server->requestKeyboardFocus(m_activatedSurface, Qt::ActiveWindowFocusReason, m_seat);
    } else {
        server->requestKeyboardFocus(nullptr, Qt::ActiveWindowFocusReason, m_seat);
    }
}

void SeatSurfaceManager::setKeyboardFocusSurface(SurfaceWrapper *surface, Qt::FocusReason reason)
{
    auto *nativeSurface = surface ? surface->surface() : nullptr;
    // A splash keeps its wrapper when a real client takes over, but the seat's
    // native keyboard focus must still be updated to the new surface.
    if (m_keyboardFocusSurface == surface
        && m_seat->keyboardFocusSurface() == nativeSurface)
        return;
    Q_ASSERT(m_seat && m_seat->handle());

    auto *oldSurface = m_keyboardFocusSurface;

    // Only check priority when transferring focus between two surfaces.
    // Clearing focus to nullptr (e.g. surfaceDestroyed) must always be allowed.
    if (oldSurface && surface) {
        int oldSurfacePriority = oldSurface->shellSurface() ? oldSurface->shellSurface()->keyboardFocusPriority() : 0;
        int newSurfacePriority = surface->shellSurface() ? surface->shellSurface()->keyboardFocusPriority() : 0;
        if (oldSurfacePriority > newSurfacePriority) {
            qCDebug(lcTlShell) << "Keyboard focus rejected: current surface priority"
                               << oldSurfacePriority
                               << "> new surface priority"
                               << newSurfacePriority;
            return;
        }
    }

    // Clear focus from old surface if no other seat has it
    if (oldSurface) {
        bool otherSeatHasFocus = false;
        do {
            auto *server = WaylandServer::instance();
            if (!server)
                break;

            auto *seatManager = server->seatManager();
            if (!seatManager)
                break;

            const auto seats = seatManager->seats();
            for (auto *otherSeat : seats) {
                if (otherSeat == m_seat)
                    continue;
                auto *otherContainer = server->rootSurfaceContainer()->getSeatContainer(otherSeat);
                if (otherContainer && otherContainer->keyboardFocusSurface() == oldSurface) {
                    otherSeatHasFocus = true;
                    break;
                }
            }
        } while (false);

        if (!otherSeatHasFocus)
            oldSurface->setFocus(false, Qt::OtherFocusReason);
    }

    // Assign new keyboard focus surface and update interaction metadata
    m_keyboardFocusSurface = surface;
    m_seat->setKeyboardFocusSurface(nativeSurface);

    if (surface) {
        surface->setFocus(true, reason);
        surface->setProperty("lastInteractingSeat", QVariant::fromValue(m_seat));
        surface->setProperty("lastInteractionTime", QDateTime::currentMSecsSinceEpoch());
    }
}

void SeatSurfaceManager::restoreShowDesktopFocus()
{
    if (!m_activatedSurface || !m_activatedSurface->hasFocusCapability())
        return;

    // The seat may still be in transition (hotplug): without a container the
    // subsequent keyboard focus request would assert.
    if (!m_rootContainer || !m_rootContainer->getSeatContainer(m_seat))
        return;

    setKeyboardFocusSurface(m_activatedSurface, Qt::OtherFocusReason);
}

WGlobal::CursorShape SeatSurfaceManager::resizeCursorShape(Qt::Edges edges)
{
    using Shape = WGlobal::CursorShape;
    switch (edges) {
    case Qt::TopEdge:
        return Shape::TopSide;
    case Qt::RightEdge:
        return Shape::RightSide;
    case Qt::BottomEdge:
        return Shape::BottomSide;
    case Qt::LeftEdge:
        return Shape::LeftSide;
    case Qt::TopEdge | Qt::LeftEdge:
        return Shape::TopLeftCorner;
    case Qt::TopEdge | Qt::RightEdge:
        return Shape::TopRightCorner;
    case Qt::BottomEdge | Qt::LeftEdge:
        return Shape::BottomLeftCorner;
    case Qt::BottomEdge | Qt::RightEdge:
        return Shape::BottomRightCorner;
    default:
        return Shape::Invalid;
    }
}

void SeatSurfaceManager::beginMoveResize(SurfaceWrapper *surface, Qt::Edges edges, bool overrideResizeCursor)
{
    if (!surface)
        return;
    if (m_moveResizeState.surface)
        // Keep the interrupted drag's geometry and count it as a committed user edit.
        endMoveResize(/*alignLayerPosition=*/false, MoveResizeEnd::Commit);
    const bool isMove = edges == Qt::Edges();
    const auto initialState = surface->surfaceState();
    const auto initialTileMode = surface->tileMode();
    const QRectF initialNormalGeo = surface->normalGeometry();
    const QRectF initialNormalArea = surface->normalGeometryArea();
    const QRectF initialTilingGeo = surface->tilingGeometry();
    QPointer<Output> initialOutput = surface->ownsOutput();
    const bool initialPositionAutomatic = surface->positionAutomatic();
    // Move of a tiled/maximized window: instantly de-tile to Normal BEFORE
    // recording startGeometry, so startGeometry captures normalGeometry and no
    // state-change animation contends with doMoveResize's setPosition.
    if (isMove) {
        if (initialState == SurfaceWrapper::State::Tiling
            || initialState == SurfaceWrapper::State::Maximized)
            surface->setSurfaceStateDirectly(SurfaceWrapper::State::Normal);
    }

    if (surface->surfaceState() != SurfaceWrapper::State::Normal ||
        surface->isAnimationRunning())
        return;

    m_moveResizeState.surface = surface;
    m_moveResizeState.edges = edges;
    m_moveResizeState.startGeometry = surface->geometry();
    if (m_seat && m_seat->cursor()) {
        m_moveResizeState.initialPosition = m_seat->cursor()->position();
        m_moveResizeState.hasInitialPosition = true;
    } else {
        m_moveResizeState.initialPosition = QPointF();
        m_moveResizeState.hasInitialPosition = false;
    }
    m_moveResizeState.settingPositionFlag = false;
    m_moveResizeState.detectedTileMode = SurfaceWrapper::TileMode::None;
    m_moveResizeState.edgeTilePreviewActive = false;
    m_moveResizeState.edgeTileInnerBorder = false;
    m_moveResizeState.detectedTileOutput = nullptr;
    m_moveResizeState.initialState = initialState;
    m_moveResizeState.initialTileMode = initialTileMode;
    m_moveResizeState.initialNormalGeometry = initialNormalGeo;
    m_moveResizeState.initialNormalGeometryArea = initialNormalArea;
    m_moveResizeState.initialTilingGeometry = initialTilingGeo;
    m_moveResizeState.initialOutput = initialOutput;
    m_moveResizeState.initialPositionAutomatic = initialPositionAutomatic;

    surface->setXwaylandPositionFromSurface(false);
    surface->setPositionAutomatic(false);

    if (m_seat && (isMove || overrideResizeCursor)) {
        m_moveResizeCursor = m_seat->cursor();
        if (m_moveResizeCursor) {
            const auto shape = isMove ? WGlobal::CursorShape::Move : resizeCursorShape(edges);
            m_moveResizeCursor->setOverrideCursor(WCursor::toQCursor(shape));
        }
    }
}

void SeatSurfaceManager::doMoveResize(const QPointF &delta)
{
    if (!m_moveResizeState.surface)
        return;

    auto surface = m_moveResizeState.surface;

    if (m_moveResizeState.edges != Qt::Edges()) {
        QRectF geo = m_moveResizeState.startGeometry;

        if (m_moveResizeState.edges & Qt::LeftEdge)
            geo.setLeft(geo.left() + delta.x());
        if (m_moveResizeState.edges & Qt::TopEdge)
            geo.setTop(geo.top() + delta.y());
        if (m_moveResizeState.edges & Qt::RightEdge)
            geo.setRight(geo.right() + delta.x());
        if (m_moveResizeState.edges & Qt::BottomEdge)
            geo.setBottom(geo.bottom() + delta.y());

        QRectF alignedGeometry = surface->alignGeometryToPixelGrid(geo);
        QSizeF targetSize = alignedGeometry.size();
        if (m_resizeClampActive)
            targetSize = applyResizeClamp(targetSize);
        surface->resize(targetSize);
    } else {
        surface->setPosition(surface->alignToPixelGrid(
            anchoredPosition(m_moveResizeState.initialPosition + delta, surface->size())));
    }
}

QPointF SeatSurfaceManager::anchoredPosition(const QPointF &cursor, const QSizeF &size) const
{
    const QRectF &startGeo = m_moveResizeState.startGeometry;
    const QSizeF startSize = startGeo.size();
    constexpr qreal kGrabBoundsMargin = 2.0;
    const QRectF grabBounds = startGeo.marginsAdded(
        QMarginsF(kGrabBoundsMargin, kGrabBoundsMargin, kGrabBoundsMargin, kGrabBoundsMargin));
    if (!m_moveResizeState.hasInitialPosition
        || size == startSize
        || startSize.width() <= 0 || startSize.height() <= 0
        || size.width() <= 0 || size.height() <= 0
        || !grabBounds.contains(m_moveResizeState.initialPosition)) {
        // Fixed-size drag or no usable in-window grab point: plain offset drag.
        return startGeo.topLeft() + (cursor - m_moveResizeState.initialPosition);
    }
    const qreal grabRatioX = qBound<qreal>(
        0.0,
        (m_moveResizeState.initialPosition.x() - startGeo.left()) / startSize.width(),
        1.0);
    const qreal grabRatioY = qBound<qreal>(
        0.0,
        (m_moveResizeState.initialPosition.y() - startGeo.top()) / startSize.height(),
        1.0);
    return QPointF(cursor.x() - grabRatioX * size.width(),
                   cursor.y() - grabRatioY * size.height());
}

void SeatSurfaceManager::endMoveResize(bool alignLayerPosition,
                                       MoveResizeEnd end,
                                       bool applyDetectedTile)
{
    finishMoveResize(alignLayerPosition, end, applyDetectedTile, /*restoreCanceledState=*/false);
}

void SeatSurfaceManager::finishMoveResize(bool alignLayerPosition,
                                          MoveResizeEnd end,
                                          bool applyDetectedTile,
                                          bool restoreCanceledState)
{
    stopEdgeTileDelay();
    if (!m_moveResizeState.surface)
        return;

    auto surface = m_moveResizeState.surface;
    const Qt::Edges edges = m_moveResizeState.edges;
    const QRectF startGeo = m_moveResizeState.startGeometry;
    const auto initialState = m_moveResizeState.initialState;
    const auto initialTileMode = m_moveResizeState.initialTileMode;
    const QRectF initialNormalGeo = m_moveResizeState.initialNormalGeometry;
    const QRectF initialNormalArea = m_moveResizeState.initialNormalGeometryArea;
    const QRectF initialTilingGeo = m_moveResizeState.initialTilingGeometry;
    const QPointer<Output> initialOutput = m_moveResizeState.initialOutput;
    const bool initialPositionAutomatic = m_moveResizeState.initialPositionAutomatic;
    const bool alignPosition = alignLayerPosition && edges != Qt::Edges()
        && surface->type() == SurfaceWrapper::Type::Layer && surface->ownsOutput();
    const auto detectedMode = m_moveResizeState.detectedTileMode;
    const bool wasPreviewActive = m_moveResizeState.edgeTilePreviewActive;
    const bool previewActive = applyDetectedTile && wasPreviewActive;
    const bool restoreTiled = restoreCanceledState && edges == Qt::Edges()
        && (initialState == SurfaceWrapper::State::Maximized
            || initialState == SurfaceWrapper::State::Tiling);
    const QPointF canceledMovePos = (restoreCanceledState && edges == Qt::Edges())
        ? surface->alignToPixelGrid(
              anchoredPosition(m_moveResizeState.initialPosition, surface->size()))
        : QPointF();

    // Restore resize size before clearing move/resize state to preserve
    // synchronous fixed-edge adjustment in filterSurfaceGeometryChanged.
    if (restoreCanceledState && edges != Qt::Edges())
        surface->resize(surface->alignGeometryToPixelGrid(startGeo).size());

    // Clear state first so endInteractiveMoveResize / filterSurfaceGeometryChanged
    // won't re-enter during the subsequent setSurfaceState(Tiling) from applyTileMode
    // or restorePlacement().
    m_moveResizeState.surface = nullptr;
    m_moveResizeState.edges = Qt::Edges();
    m_moveResizeState.startGeometry = QRectF();
    m_moveResizeState.initialPosition = QPointF();
    m_moveResizeState.hasInitialPosition = false;
    m_moveResizeState.settingPositionFlag = false;
    m_moveResizeState.detectedTileMode = SurfaceWrapper::TileMode::None;
    m_moveResizeState.edgeTilePreviewActive = false;
    m_moveResizeState.edgeTileInnerBorder = false;
    m_moveResizeState.detectedTileOutput = nullptr;
    m_moveResizeState.initialState = SurfaceWrapper::State::Normal;
    m_moveResizeState.initialTileMode = SurfaceWrapper::TileMode::None;
    m_moveResizeState.initialNormalGeometry = QRectF();
    m_moveResizeState.initialNormalGeometryArea = QRectF();
    m_moveResizeState.initialTilingGeometry = QRectF();
    m_moveResizeState.initialOutput.clear();
    m_moveResizeState.initialPositionAutomatic = false;

    if (wasPreviewActive && m_rootContainer)
        m_rootContainer->updateEdgeTilePreview(SurfaceWrapper::TileMode::None, nullptr);

    if (m_moveResizeCursor) {
        const auto cursor = m_moveResizeCursor;
        m_moveResizeCursor.clear();
        cursor->setOverrideCursor(WCursor::toQCursor(WGlobal::CursorShape::Invalid));
    }

    // Snap after clearing the resize state so the fixed-edge adjustment cannot undo it.
    if (alignPosition)
        surface->setPosition(surface->alignToPixelGrid(surface->position()));

    auto *sh = surface->shellSurface();
    if (sh && sh->isInitialized()) {
        // Mark resize operation as complete
        surface->shellSurface()->setResizeing(false);
        surface->setXwaylandPositionFromSurface(true);
    }
    if (restoreTiled) {
        Output *targetOutput = (initialOutput && m_rootContainer
                                && m_rootContainer->isActiveLayoutOutput(initialOutput))
            ? initialOutput.data()
            : surface->ownsOutput();
        if (targetOutput) {
            surface->restorePlacement(targetOutput,
                                      initialState,
                                      initialTileMode,
                                      QRectF(),
                                      initialNormalGeo,
                                      initialNormalArea,
                                      initialTilingGeo,
                                      /*allowClearNormalGeometry=*/true);
        } else {
            surface->setPosition(canceledMovePos);
        }
        surface->setPositionAutomatic(initialPositionAutomatic);
    } else if (restoreCanceledState) {
        if (edges == Qt::Edges())
            surface->setPosition(canceledMovePos);
        surface->setPositionAutomatic(initialPositionAutomatic);
        if (m_rootContainer)
            m_rootContainer->ensureSurfaceNormalPositionValid(surface);
    } else if (!previewActive || detectedMode == SurfaceWrapper::TileMode::None) {
        // Ensure window is still visible on screen after a plain move/resize.
        if (m_rootContainer)
            m_rootContainer->ensureSurfaceNormalPositionValid(surface);
    } else {
        Output *out = nullptr;
        if (m_rootContainer && m_seat && m_seat->cursor())
            out = m_rootContainer->outputAt(m_seat->cursor()->position());
        surface->applyTileMode(detectedMode, out);
    }

    if (end == MoveResizeEnd::Commit)
        surface->incrementInteractiveMoveResizeCount();

    Q_EMIT moveResizeChanged(surface);
}

SurfaceWrapper *SeatSurfaceManager::moveResizeSurface() const
{
    return m_moveResizeState.surface;
}

void SeatSurfaceManager::cancelMoveResize()
{
    finishMoveResize(/*alignLayerPosition=*/false,
                     MoveResizeEnd::Discard,
                     /*applyDetectedTile=*/false,
                     /*restoreCanceledState=*/true);
}

void SeatSurfaceManager::setResizeClamp(qreal minW, qreal maxW, qreal minH, qreal maxH)
{
    m_resizeClampActive = true;
    m_clampMinW = minW;
    m_clampMaxW = maxW;
    m_clampMinH = minH;
    m_clampMaxH = maxH;
}

void SeatSurfaceManager::clearResizeClamp()
{
    m_resizeClampActive = false;
    m_clampMinW = m_clampMaxW = 0;
    m_clampMinH = m_clampMaxH = 0;
}

QSizeF SeatSurfaceManager::applyResizeClamp(const QSizeF &target) const
{
    QSizeF clamped = target;

    const Qt::Edges edges = m_moveResizeState.edges;
    if (edges & (Qt::LeftEdge | Qt::RightEdge)) {
        if (m_clampMinW > 0)
            clamped.setWidth(qMax(clamped.width(), m_clampMinW));
        if (m_clampMaxW > 0)
            clamped.setWidth(qMin(clamped.width(), m_clampMaxW));
    }
    if (edges & (Qt::TopEdge | Qt::BottomEdge)) {
        if (m_clampMinH > 0)
            clamped.setHeight(qMax(clamped.height(), m_clampMinH));
        if (m_clampMaxH > 0)
            clamped.setHeight(qMin(clamped.height(), m_clampMaxH));
    }
    return clamped;
}

void SeatSurfaceManager::cancelMoveResize(SurfaceWrapper *surface)
{
    // Only cancel if this surface is the one being moved/resized
    if (m_moveResizeState.surface != surface)
        return;
    endMoveResize(/*alignLayerPosition=*/false, MoveResizeEnd::Discard);
}

void SeatSurfaceManager::startEdgeTileDelay()
{
    if (!m_edgeTileDelayTimer) {
        m_edgeTileDelayTimer = new QTimer(this);
        m_edgeTileDelayTimer->setSingleShot(true);
        connect(m_edgeTileDelayTimer, &QTimer::timeout, this, [this]() {
            auto &mr = m_moveResizeState;
            if (mr.surface && mr.edges == Qt::Edges()
                && mr.detectedTileMode != SurfaceWrapper::TileMode::None) {
                mr.edgeTilePreviewActive = true;
                Output *out = nullptr;
                if (m_rootContainer && m_seat && m_seat->cursor())
                    out = m_rootContainer->outputAt(m_seat->cursor()->position());
                if (m_rootContainer)
                    m_rootContainer->updateEdgeTilePreview(mr.detectedTileMode, out, m_seat);
            }
        });
    }
    auto *server = WaylandServer::instance();
    auto *cfg = server ? server->config() : nullptr;
    m_edgeTileDelayTimer->setInterval(cfg ? cfg->edgeInnerDelayMs() : 250);
    m_edgeTileDelayTimer->start();
}

void SeatSurfaceManager::stopEdgeTileDelay()
{
    if (m_edgeTileDelayTimer)
        m_edgeTileDelayTimer->stop();
}

bool SeatSurfaceManager::shouldHandleShortcuts() const
{
    // Policy: Only primary seat handles shortcuts
    // The primary seat is the first seat in seatManager's list

    auto *server = WaylandServer::instance();
    if (!server || !server->seatManager())
        return false;

    const auto &seats = server->seatManager()->seats();
    if (seats.isEmpty())
        return false;

    // In multi-seat environment, the fallback seat should handle shortcuts for backwards compatibility,
    // or the primary seat designated by the user. If no fallback is defined, use the first seat.
    if (auto *fallback = server->seatManager()->fallbackSeat()) {
        return m_seat == fallback;
    }
    return m_seat == seats.first();
}

void SeatSurfaceManager::setMetaKeyPressed(bool pressed)
{
    if (m_metaKeyPressed == pressed)
        return;
    m_metaKeyPressed = pressed;
}

void SeatSurfaceManager::surfaceDestroyed(SurfaceWrapper *surface)
{
    if (m_moveResizeState.surface == surface) {
        endMoveResize(/*alignLayerPosition=*/false, MoveResizeEnd::Discard);
    }

    if (m_activatedSurface == surface) {
        setActivatedSurface(nullptr, Qt::OtherFocusReason);
    }

    if (m_keyboardFocusSurface == surface) {
        setKeyboardFocusSurface(nullptr);
    }
}

void SeatSurfaceManager::givePopupFocus(SurfaceWrapper *popupWrapper)
{
    if (!m_hasPopupGrab)
        return;

    Q_ASSERT(popupWrapper);
    auto *popupSurface = qobject_cast<WXdgPopupSurface *>(popupWrapper->shellSurface());
    if (!popupSurface)
        return;

    // Only give focus to popups that belong to our seat's active popup grab.
    auto *wlrPopup = popupSurface->handle();
    if (!wlrPopup || wlrPopup->seat != m_seat->handle())
        return;

    // Move keyboard focus to the popup surface directly.
    setKeyboardFocusSurface(popupWrapper, Qt::ActiveWindowFocusReason);

    qCDebug(lcTlPopupFocus) << "Moved keyboard focus to popup surface:" << popupWrapper;
}

static wlr_xdg_popup_grab *findXdgPopupGrab(wlr_seat *seatHandle)
{
    auto *server = WaylandServer::instance();
    auto *session = server ? server->activeSession() : nullptr;
    if (!seatHandle || !session || !session->protocols())
        return nullptr;

    auto *xdgShell = session->protocols()->xdgShell();
    if (!xdgShell || !xdgShell->handle())
        return nullptr;

    wlr_xdg_popup_grab *popupGrab = nullptr;
    wl_list_for_each(popupGrab, &xdgShell->handle()->popup_grabs, link) {
        if (popupGrab->seat == seatHandle)
            return popupGrab;
    }
    return nullptr;
}

void SeatSurfaceManager::dismissPopups()
{
    if (!m_hasPopupGrab || !m_seat->handle())
        return;

    auto *seatHandle = m_seat->handle();
    auto *popupGrab = findXdgPopupGrab(seatHandle);
    qCDebug(lcTlPopupFocus) << "Dismissing popup grab";
    if (popupGrab && seatHandle->keyboard_state.grab == &popupGrab->keyboard_grab) {
        wlr_seat_keyboard_end_grab(seatHandle);
        return;
    }

    // Popup grab was already removed or is currently preempted (e.g. by a DnD
    // or IME grab). wl_list_insert prepends child popups, so popups.prev is the
    // root popup; wlr_xdg_popup_destroy() recursively destroys all its children.
    if (popupGrab && !wl_list_empty(&popupGrab->popups)) {
        auto *root = W_CONTAINER_OF(popupGrab->popups.prev, wlr_xdg_popup, grab_link);
        wlr_xdg_popup_destroy(root);
    }
    // During an active DnD drag, drag->keyboard_grab drops keyboard_enter, so
    // defer finishPopupGrab() to onDragEnded() once drag releases its grabs.
    if (!seatHandle->drag)
        finishPopupGrab();
}

void SeatSurfaceManager::onKeyboardGrabBegin(wlr_seat_keyboard_grab *grab)
{
    if (m_hasPopupGrab) {
        // Already tracking a popup grab; nested popups (or re-arming the popup
        // grab after a transient grab) share the same state.
        return;
    }

    auto *popupGrab = findXdgPopupGrab(m_seat->handle());
    if (!grab || !popupGrab || &popupGrab->keyboard_grab != grab) {
        qCDebug(lcTlPopupFocus) << "Non-popup keyboard grab started, ignoring";
        return;
    }

    m_popupRestoreFocusTarget = m_keyboardFocusSurface;
    m_hasPopupGrab = true;
    qCDebug(lcTlPopupFocus) << "Popup keyboard grab started";
}

void SeatSurfaceManager::onKeyboardGrabEnd(wlr_seat_keyboard_grab *grab)
{
    if (!m_hasPopupGrab)
        return;

    auto *seatHandle = m_seat->handle();
    // While a DnD drag is active, defer both grab restoration and focus
    // cleanup to onDragEnded() once all drag grabs and wl_data_device.leave
    // have completed.
    if (seatHandle->drag)
        return;

    auto *popupGrab = findXdgPopupGrab(seatHandle);
    if (!popupGrab || &popupGrab->keyboard_grab == grab) {
        finishPopupGrab();
        return;
    }

    // A non-drag keyboard grab (e.g. IME) only replaces keyboard_grab. If the
    // popup still owns pointer_grab, re-arm keyboard_grab; otherwise the popup
    // grab itself is tearing down (e.g. xdg_popup_grab_end) and must not be
    // resurrected.
    if (!wl_list_empty(&popupGrab->popups)
        && seatHandle->pointer_state.grab == &popupGrab->pointer_grab) {
        if (!wlr_seat_keyboard_has_grab(seatHandle))
            wlr_seat_keyboard_start_grab(seatHandle, &popupGrab->keyboard_grab);
        return;
    }

    finishPopupGrab();
}

void SeatSurfaceManager::onDragEnded()
{
    if (!m_hasPopupGrab)
        return;

    auto *seatHandle = m_seat->handle();
    auto *popupGrab = findXdgPopupGrab(seatHandle);
    if (!popupGrab || wl_list_empty(&popupGrab->popups)) {
        finishPopupGrab();
        return;
    }

    if (!wlr_seat_pointer_has_grab(seatHandle))
        wlr_seat_pointer_start_grab(seatHandle, &popupGrab->pointer_grab);
    if (!wlr_seat_keyboard_has_grab(seatHandle))
        wlr_seat_keyboard_start_grab(seatHandle, &popupGrab->keyboard_grab);
    if (!wlr_seat_touch_has_grab(seatHandle))
        wlr_seat_touch_start_grab(seatHandle, &popupGrab->touch_grab);
}

void SeatSurfaceManager::finishPopupGrab()
{
    if (!m_hasPopupGrab)
        return;

    m_hasPopupGrab = false;

    auto *restoreSurface = m_popupRestoreFocusTarget.data();
    m_popupRestoreFocusTarget.clear();

    // Focus was handed to something outside the popup chain during the grab
    // (activation, layer surface): its new owner keeps the keyboard.
    if (m_keyboardFocusSurface
        && m_keyboardFocusSurface->type() != SurfaceWrapper::Type::XdgPopup) {
        return;
    }

    // Return focus to whatever held it before the popup grabbed it: the clicked
    // window, or the desktop layer for a desktop context menu (the activated
    // surface is a hidden window while showing the desktop).
    if (!restoreSurface || !restoreSurface->hasFocusCapability())
        restoreSurface = m_activatedSurface;

    // While showing the desktop, allow returning focus to a desktop menu's
    // parent, but never restore focus to a hidden activated window.
    if (auto *server = WaylandServer::instance()) {
        if (server->showDesktopState() == ShowDesktop::State::Show
            && (!restoreSurface || !restoreSurface->isDesktop()))
            return;
    }

    qCDebug(lcTlPopupFocus) << "Popup keyboard grab ended, restoring focus to:"
                            << restoreSurface;

    if (restoreSurface && restoreSurface->hasFocusCapability()) {
        setKeyboardFocusSurface(restoreSurface, Qt::ActiveWindowFocusReason);
    }
}
