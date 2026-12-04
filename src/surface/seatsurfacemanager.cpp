// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "seatsurfacemanager.h"

#include "rootsurfacecontainer.h"
#include "treelanduserconfig.hpp"
#include "common/treelandlogging.h"
#include "core/waylandserver.h"
#include "showdesktop/showdesktop.h"
#include "seat/seatmanager.h"
#include "core/shellhandler.h"
#include "output/output.h"

#include <winputdevice.h>
#include <wcursor.h>
#include <woutput.h>
#include <woutputitem.h>
#include <woutputlayout.h>
#include <wseat.h>
#include <wxdgtoplevelsurface.h>
#include <wxdgpopupsurface.h>

#include <WInputMethodHelper>

#include <wlr_all.h>

#include <QDateTime>
#include <QGuiApplication>
#include <QStyleHints>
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
}

SeatSurfaceManager::~SeatSurfaceManager()
{
    // Drop native listeners before ~WScopedListener runs: on seat removal the
    // seat is detached/deleted before this object's deleteLater, and
    // wlr_seat_destroy asserts the keyboard_grab listener lists are empty.
    // (QObject::connect on qw_seat used to auto-disconnect.)
    keyboardGrabBeginListener.disconnect();
    keyboardGrabEndListener.disconnect();
    endMoveResize();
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
    if (m_keyboardFocusSurface == surface)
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
    m_seat->setKeyboardFocusSurface(surface ? surface->surface() : nullptr);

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

void SeatSurfaceManager::beginMoveResize(SurfaceWrapper *surface, Qt::Edges edges, bool overrideCursor)
{
    if (!surface)
        return;
    if (m_moveResizeState.surface)
        endMoveResize();
    // Move of a tiled/maximized window de-tiles to Normal only on a real drag
    // motion (see doMoveResize): a plain click on a title bar also requests a
    // move, and must not restore the window.
    const auto state = surface->surfaceState();
    const bool detileOnDrag = edges == Qt::Edges()
        && (state == SurfaceWrapper::State::Tiling || state == SurfaceWrapper::State::Maximized);

    if ((!detileOnDrag && state != SurfaceWrapper::State::Normal) || surface->isAnimationRunning())
        return;

    m_moveResizeState.surface = surface;
    m_moveResizeState.edges = edges;
    m_moveResizeState.startGeometry = surface->geometry();
    m_moveResizeState.detileOnDrag = detileOnDrag;
    m_moveResizeState.settingPositionFlag = false;
    m_moveResizeState.detectedTileMode = SurfaceWrapper::TileMode::None;
    m_moveResizeState.edgeTilePreviewActive = false;
    m_moveResizeState.edgeTileInnerBorder = false;
    m_moveResizeState.detectedTileOutput = nullptr;

    surface->setXwaylandPositionFromSurface(false);
    surface->setPositionAutomatic(false);

    if (overrideCursor && edges && m_seat) {
        m_resizeCursor = m_seat->cursor();
        if (m_resizeCursor)
            m_resizeCursor->setOverrideCursor(WCursor::toQCursor(resizeCursorShape(edges)));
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
        if (m_moveResizeState.detileOnDrag) {
            // A click on a title bar also requests a move, so ignore the pointer
            // jitter: the drag only starts once it travelled the user's drag
            // distance, counted per axis.
            const qreal threshold = QGuiApplication::styleHints()->startDragDistance();
            if (qAbs(delta.x()) <= threshold && qAbs(delta.y()) <= threshold)
                return;

            // Only a move that really changes the window geometry after pixel
            // grid alignment and the move constraints leaves the maximized or
            // tiled state; a move resolved back onto the current geometry
            // keeps it.
            const QPointF target = surface->alignToPixelGrid(
                m_moveResizeState.startGeometry.topLeft() + delta);
            if (target == surface->position())
                return;

            m_moveResizeState.detileOnDrag = false;
            if (surface->surfaceState() == SurfaceWrapper::State::Tiling
                || surface->surfaceState() == SurfaceWrapper::State::Maximized) {
                surface->setSurfaceStateDirectly(SurfaceWrapper::State::Normal);
            } else {
                // The surface left its tiled state on its own meanwhile.
                m_moveResizeState.startGeometry = QRectF(surface->position(), surface->size());
            }
        }

        auto newPos = m_moveResizeState.startGeometry.topLeft() + delta;
        QPointF alignedPos = surface->alignToPixelGrid(newPos);
        surface->setPosition(alignedPos);
    }
}

void SeatSurfaceManager::endMoveResize(bool alignLayerPosition)
{
    stopEdgeTileDelay();
    if (!m_moveResizeState.surface)
        return;

    auto surface = m_moveResizeState.surface;
    const bool alignPosition = alignLayerPosition && m_moveResizeState.edges != Qt::Edges()
        && surface->type() == SurfaceWrapper::Type::Layer && surface->ownsOutput();
    const auto detectedMode = m_moveResizeState.detectedTileMode;
    const bool previewActive = m_moveResizeState.edgeTilePreviewActive;
    // A still-tiled surface never moved, so its normal geometry must stay untouched.
    const bool detilePending = m_moveResizeState.detileOnDrag;

    // Clear state first so filterSurfaceStateChange won't intercept the
    // subsequent setSurfaceState(Tiling) issued by SurfaceWrapper::applyTileMode.
    m_moveResizeState.surface = nullptr;
    m_moveResizeState.edges = Qt::Edges();
    m_moveResizeState.startGeometry = QRectF();
    m_moveResizeState.initialPosition = QPointF();
    m_moveResizeState.settingPositionFlag = false;
    m_moveResizeState.detileOnDrag = false;
    m_moveResizeState.detectedTileMode = SurfaceWrapper::TileMode::None;
    m_moveResizeState.edgeTilePreviewActive = false;
    m_moveResizeState.edgeTileInnerBorder = false;
    m_moveResizeState.detectedTileOutput = nullptr;

    if (m_resizeCursor) {
        const auto cursor = m_resizeCursor;
        m_resizeCursor.clear();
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
    if (!previewActive || detectedMode == SurfaceWrapper::TileMode::None) {
        // Ensure window is still visible on screen after a plain move/resize.
        if (m_rootContainer && !detilePending)
            m_rootContainer->ensureSurfaceNormalPositionValid(surface);
    } else {
        Output *out = nullptr;
        if (m_rootContainer && m_seat && m_seat->cursor())
            out = m_rootContainer->outputAt(m_seat->cursor()->position());
        surface->applyTileMode(detectedMode, out);
    }

    Q_EMIT moveResizeChanged(surface);
}

SurfaceWrapper *SeatSurfaceManager::moveResizeSurface() const
{
    return m_moveResizeState.surface;
}

void SeatSurfaceManager::cancelMoveResize()
{
    if (!m_moveResizeState.surface)
        return;

    auto surface = m_moveResizeState.surface;
    auto startGeo = m_moveResizeState.startGeometry;
    // Cancel discards any edge-tiling detected during the move: restore the
    // original (normal) geometry captured at beginMoveResize.
    m_moveResizeState.detectedTileMode = SurfaceWrapper::TileMode::None;
    m_moveResizeState.detectedTileOutput = nullptr;
    m_moveResizeState.edgeTilePreviewActive = false;
    m_moveResizeState.edgeTileInnerBorder = false;

    // Restore original geometry before ending. A still-tiled surface never moved.
    if (!m_moveResizeState.detileOnDrag) {
        if (m_moveResizeState.edges != Qt::Edges())
            surface->resize(surface->alignGeometryToPixelGrid(startGeo).size());
        else
            surface->setPosition(surface->alignToPixelGrid(startGeo.topLeft()));
    }

    endMoveResize();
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
    endMoveResize();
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
        endMoveResize();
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

void SeatSurfaceManager::dismissPopups()
{
    if (!m_hasPopupGrab)
        return;

    qCDebug(lcTlPopupFocus) << "Dismissing popup grab";
    wlr_seat_keyboard_end_grab(m_seat->handle());
}

void SeatSurfaceManager::onKeyboardGrabBegin()
{
    if (m_hasPopupGrab) {
        // Already tracking a popup grab; nested popups share the same flag.
        return;
    }

    auto *seatNative = m_seat->handle();
    auto *grab = seatNative->keyboard_state.grab;
    if (!grab) {
        qCWarning(lcTlPopupFocus) << "keyboard_state.grab is null";
        return;
    }

    // Detect IME keyboard grab:
    // WInputMethodHelper::handleNewKGV2 sets activeKeyboardGrab before
    // calling keyboard_start_grab, so it is already non-null when we get here.
    // Use isActiveKeyboardGrabOwner() to check if the seat's current grab
    // is the one installed by the IME helper.
    if (auto *imHelper = WaylandServer::instance()->shellHandler()->inputMethodHelper(m_seat)) {
        if (imHelper->isActiveKeyboardGrabOwner()) {
            qCDebug(lcTlPopupFocus) << "IME keyboard grab started (not popup)";
            return;
        }
    }

    m_popupRestoreFocusTarget = m_keyboardFocusSurface;
    m_hasPopupGrab = true;
    qCDebug(lcTlPopupFocus) << "Popup keyboard grab started";
}

void SeatSurfaceManager::onKeyboardGrabEnd()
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
