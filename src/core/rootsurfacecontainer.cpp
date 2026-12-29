// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "rootsurfacecontainer.h"
#include "session/session.h"

#include "common/treelandlogging.h"
#include "output/output.h"
#include "output/outputmanager.h"
#include "core/surfacepolicycoordinator.h"
#include "session/layershellarrangecoordinator.h"
#include "core/waylandserver.h"
#include "placement/placement.h"
#include "seat/seatmanager.h"
#include "surface/surfacewrapper.h"
#include "treelanduserconfig.hpp"
#include "workspace/workspace.h"

#include <wcursor.h>
#include <woutput.h>
#include <wscoplistener.h>
#include <woutputitem.h>
#include <woutputlayout.h>
#include <wxdgpopupsurface.h>
#include <wxdgtoplevelsurface.h>
#include <wseat.h>
#include <winputdevice.h>
#include <wlayersurface.h>

#include <QQuickWindow>
#include <algorithm>
#include <array>

WAYLIB_SERVER_USE_NAMESPACE

OutputListModel::OutputListModel(QObject *parent)
    : ObjectListModel("output", parent)
{
}

RootSurfaceContainer::StackingUpdateBlocker::StackingUpdateBlocker(RootSurfaceContainer *root)
    : m_root(root)
{
    if (m_root)
        m_root->beginStackingUpdate();
}

RootSurfaceContainer::StackingUpdateBlocker::~StackingUpdateBlocker()
{
    if (m_root)
        m_root->endStackingUpdate();
}

RootSurfaceContainer::RootSurfaceContainer(QQuickItem *parent)
    : QQuickItem(parent)
    , m_model(new SurfaceListModel(this))
    , m_outputModel(new OutputListModel(this))
    , m_cursor(new WCursor(this))
{
    m_cursor->setEventWindow(window());
    m_stackingTransaction.setFlushCallback(
        [this](const QSet<StackingLayer> &dirtyBands, bool fullDirty) {
            onFlushStackingUpdates(dirtyBands, fullDirty);
        });
    m_stackingTransaction.setOverflowCallback([this] {
        QMetaObject::invokeMethod(this,
                                  &RootSurfaceContainer::flushDeferredStackingUpdates,
                                  Qt::QueuedConnection);
    });
}

RootSurfaceContainer::~RootSurfaceContainer()
{
    m_stackingTransaction.setOverflowCallback({});
    m_stackingTransaction.setFlushCallback({});
    if (!m_model->surfaces().isEmpty()) {
        qCCritical(lcTlSurface)
            << "RootSurfaceContainer destroyed with surfaces still attached:" << m_model->surfaces();
    }
    // Clean up per-seat containers
    qDeleteAll(m_seatContainers);
    m_seatContainers.clear();
}

void RootSurfaceContainer::setQmlEngine(QQmlEngine *engine)
{
    const auto *context = engine->contextForObject(this);
    if (!context) {
        engine->setContextForObject(this, engine->rootContext());
    }
}

void RootSurfaceContainer::init(WServer *server)
{
    m_outputLayout = new WOutputLayout(server);
    m_cursor->setLayout(m_outputLayout);
    connect(m_outputLayout, &WOutputLayout::implicitWidthChanged, this, [this] {
        const auto width = m_outputLayout->implicitWidth();
        window()->setWidth(width);
        setWidth(width);
    });

    connect(m_outputLayout, &WOutputLayout::implicitHeightChanged, this, [this] {
        const auto height = m_outputLayout->implicitHeight();
        window()->setHeight(height);
        setHeight(height);
    });

    // Listen on the native wlr_output_layout change signal (fires on add,
    // remove, reposition and commit-triggered reconfiguration), matching the
    // baseline qw_output_layout::notify_change wiring.
    m_outputLayoutListenerOwner = std::make_unique<WListenerOwner>();
    m_outputLayout->listeners(m_outputLayoutListenerOwner.get())->add(
        &m_outputLayout->handle()->events.change, this, [this] {
        for (auto output : std::as_const(outputs())) {
            output->updatePositionFromLayout();
        }
        ensureCursorVisible();
        // The layout may have moved/removed the output under the cursor, so
        // refresh the cache even without a cursor motion event.
        updateCursorOutput();
    });

    m_dragSurfaceItem = new WSurfaceItem(window()->contentItem());
    m_dragSurfaceItem->setZ(
        static_cast<std::underlying_type_t<WOutputLayout::Layer>>(WOutputLayout::Layer::Cursor)
        - 1);
    m_dragSurfaceItem->setFlags(WSurfaceItem::DontCacheLastBuffer);

    QObject::connect(m_cursor, &WCursor::positionChanged, this, [this] {
        if (m_dragSurfaceItem->surface())
            m_dragSurfaceItem->setPosition(m_cursor->position());
        updateCursorOutput();
    });

    QObject::connect(m_cursor, &WCursor::requestedDragSurfaceChanged, this, [this] {
        m_dragSurfaceItem->setSurface(m_cursor->requestedDragSurface());
    });

    setupSeatManagement();
}

SurfaceWrapper *RootSurfaceContainer::getSurface(WSurface *surface) const
{
    // surfaces() returns a const reference; copying it here would make every
    // lookup an O(n) allocation on top of the O(n) scan.
    const auto &surfaces = this->surfaces();
    for (const auto &wrapper : surfaces) {
        if (wrapper->surface() == surface)
            return wrapper;
    }
    return nullptr;
}

SurfaceWrapper *RootSurfaceContainer::getSurface(WToplevelSurface *surface) const
{
    const auto &surfaces = this->surfaces();
    for (const auto &wrapper : surfaces) {
        if (wrapper->shellSurface() == surface)
            return wrapper;
    }
    return nullptr;
}

void RootSurfaceContainer::destroyForSurface(SurfaceWrapper *wrapper)
{
    // Clean up per-seat state for this surface
    for (auto *container : std::as_const(m_seatContainers)) {
        container->surfaceDestroyed(wrapper);
    }

    wrapper->destroy();
}

void RootSurfaceContainer::beginStackingUpdate()
{
    m_stackingTransaction.begin();
}

void RootSurfaceContainer::endStackingUpdate()
{
    m_stackingTransaction.end();
}

void RootSurfaceContainer::flushDeferredStackingUpdates()
{
    m_stackingTransaction.flush();
}

void RootSurfaceContainer::markSurfaceStackingDirty(SurfaceWrapper *surface)
{
    if (!surface)
        return;
    const StackingLayer layer = m_stackingOrder.contains(surface)
        ? m_stackingOrder.layer(surface)
        : surface->stackingLayer();
    if (layer != StackingLayer::Unset)
        markBandStackingDirty(layer);
}

void RootSurfaceContainer::markBandStackingDirty(StackingLayer layer)
{
    m_stackingTransaction.markBandDirty(layer);
}

void RootSurfaceContainer::restackSurface(SurfaceWrapper *surface)
{
    if (!surface)
        return;

    const StackingLayer layer = surface->stackingLayer();
    if (layer == StackingLayer::Unset)
        return;

    const StackingLayer oldLayer = m_stackingOrder.contains(surface)
        ? m_stackingOrder.layer(surface)
        : StackingLayer::Unset;
    if (oldLayer == StackingLayer::Unset) {
        m_stackingOrder.insert(surface, layer, surface->parentSurface());
    } else if (oldLayer != layer) {
        m_stackingOrder.setLayer(surface, layer);
    }

    StackingUpdateBlocker blocker(this);
    if (oldLayer != StackingLayer::Unset && oldLayer != layer)
        markBandStackingDirty(oldLayer);
    markBandStackingDirty(layer);
}

void RootSurfaceContainer::syncStackingBand(StackingLayer band)
{
    // Cross-band order is guaranteed by the global z. Only the dirty band needs
    // its QtQuick insertion order synced, so switching focus does not dirty
    // every band/window on the root.
    QList<SurfaceWrapper *> desired;
    for (QObject *obj : m_stackingOrder.orderedInLayer(band)) {
        if (auto *wrapper = qobject_cast<SurfaceWrapper *>(obj)) {
            if (wrapper->parentItem() == this)
                desired.append(wrapper);
        }
    }
    if (desired.isEmpty())
        return;

    const QSet<SurfaceWrapper *> desiredSet(desired.cbegin(), desired.cend());
    QList<SurfaceWrapper *> current;
    for (QQuickItem *child : childItems()) {
        if (auto *wrapper = qobject_cast<SurfaceWrapper *>(child)) {
            if (desiredSet.contains(wrapper))
                current.append(wrapper);
        }
    }
    // A window animation or another auxiliary item may sit between two wrappers
    // while the wrapper order itself is already right; in that case only the
    // auxiliary items need to be moved relative to their targets.
    if (current == desired) {
        for (SurfaceWrapper *wrapper : std::as_const(desired)) {
            if (wrapper->hasAuxiliaryItems())
                wrapper->restackAuxiliaryItems();
        }
        return;
    }

    QQuickItem *previous = nullptr;
    for (SurfaceWrapper *wrapper : std::as_const(desired)) {
        if (previous)
            wrapper->QQuickItem::stackAfter(previous);
        previous = wrapper;
    }
    for (SurfaceWrapper *wrapper : std::as_const(desired))
        wrapper->restackAuxiliaryItems();
}

void RootSurfaceContainer::onFlushStackingUpdates(const QSet<StackingLayer> &dirtyBands,
                                                  bool fullDirty)
{
    if (fullDirty) {
        for (StackingLayer band : kAllStackingLayers)
            syncStackingBand(band);
    } else {
        QList<StackingLayer> bands = dirtyBands.values();
        std::sort(bands.begin(), bands.end(), [](StackingLayer a, StackingLayer b) {
            return stackingRank(a) < stackingRank(b);
        });
        for (StackingLayer band : std::as_const(bands))
            syncStackingBand(band);
    }

    // Compare against entries() (a const reference) rather than ordered(), which
    // would allocate a whole QList on every flush just to detect a change. The
    // signal is still only emitted when the derived order really differs, so
    // SurfaceListModel does not re-broadcast orderIndex on a no-op flush.
    const auto &initialEntries = m_stackingOrder.entries();
    bool orderChanged = (m_lastFlushedOrder.size() != initialEntries.size());
    for (int i = 0; i < initialEntries.size(); ++i) {
        QObject *item = initialEntries.at(i).item.data();
        if (!item || (!orderChanged && m_lastFlushedOrder.at(i).data() != item)) {
            orderChanged = true;
            break;
        }
    }
    if (orderChanged) {
        // The stacking table no longer prunes on every mutation, so an object
        // destroyed without an explicit remove() (a pending parent link, an
        // aborted wrapper) would keep its slot forever. Reclaim them before
        // snapshotting m_lastFlushedOrder and emitting stackingOrderChanged()
        // so both the snapshot and SurfaceListModel's orderIndex observers see
        // the clean post-prune order, without paying the O(table) prune on
        // clean no-op flushes.
        m_stackingOrder.prune();
        const auto &entries = m_stackingOrder.entries();
        m_lastFlushedOrder.clear();
        m_lastFlushedOrder.reserve(entries.size());
        for (const auto &entry : entries)
            m_lastFlushedOrder.append(entry.item.data());
        Q_EMIT stackingOrderChanged();
    }
}

void RootSurfaceContainer::addOutput(Output *output)
{
    addOutput(output, true);
}

void RootSurfaceContainer::addOutput(Output *output, bool addToLayout)
{
    m_outputModel->addObject(output);
    Q_EMIT outputAdded(output);
    if (addToLayout) {
        if (auto *native = output->output())
            m_outputLayout->autoAdd(native);
    }

    // Layer surfaces are re-homed by ShellHandler::updateLayerSurfaceBand()
    // which sets their outputs. Skip them here to avoid double re-enter.
    for (auto s : std::as_const(surfaces())) {
        if (s->type() == SurfaceWrapper::Type::Layer)
            continue;
        updateSurfaceOutputs(s, SurfaceWrapper::OutputsUpdateReason::AddOutput);
    }

    // An output that is not part of the desktop is dropped by
    // updateSurfaceOutputs(), and a surface can be left with no output at all
    // until the output joins the desktop. That is not a geometry change, so
    // nothing would recompute the outputs: the surface would keep an empty frame
    // pacing output and freeze forever. Recompute here once the output really is
    // part of the desktop, which also covers the first activation of a newly
    // added output. Keyed on Output and not on WOutput: this is about desktop
    // membership, so DPMS (which only switches the panel) must not trigger it.
    // UniqueConnection keeps one handler per Output however often it is
    // registered again.
    QObject::connect(output,
                     &Output::activeChanged,
                     this,
                     &RootSurfaceContainer::onOutputActiveChanged,
                     Qt::UniqueConnection);
}

void RootSurfaceContainer::onOutputActiveChanged()
{
    // activeChanged() carries no argument, read the new state from the sender.
    // Leaving the desktop keeps the previous behaviour (the lists are cleared
    // only when something recomputes them); joining it is the case that has to
    // heal.
    auto *output = qobject_cast<Output *>(sender());
    if (!output || !output->isActive())
        return;

    // The initial output scan leaves outputs inactive until they are restored, so
    // the first valid geometry of the primary output shows up here. The placement
    // itself happens once: a later activation does not move the pointer.
    placeCursorOnPrimaryOutput();

    // Layer surfaces keep the outputs their band assignment gave them:
    // updateSurfaceOutputs() intersects their geometry without filtering
    // disabled outputs, so calling it here would put a layer surface back on an
    // output that is still off. Skip them here for the same reason as the loop in
    // addOutput() above.
    for (auto s : std::as_const(surfaces())) {
        if (s->type() == SurfaceWrapper::Type::Layer)
            continue;
        updateSurfaceOutputs(s, SurfaceWrapper::OutputsUpdateReason::EnabledChanged);
    }
}

void RootSurfaceContainer::removeOutput(Output *output)
{
    auto *server = WaylandServer::instance();
    LayerShellArrangeCoordinator::ArrangeBlocker arrangeBlocker(
        server ? server->layerShellArrangeCoordinator() : nullptr);
    StackingUpdateBlocker blocker(this);
    m_outputModel->removeObject(output);
    Q_EMIT outputAboutToRemove(output);

    // Finish any move/resize that grabbed a surface on this output before layer
    // surfaces are re-homed, so the seats still see them. Primary reassignment
    // is managed by OutputManager before removeOutput() runs.
    for (auto *container : std::as_const(m_seatContainers)) {
        if (container->moveResizeSurface()
            && container->moveResizeSurface()->ownsOutput() == output) {
            container->endMoveResize(/*alignLayerPosition=*/false,
                                     SeatSurfaceManager::MoveResizeEnd::Discard);
        }
    }

    // Re-home layer surfaces that did not request a specific output to the new
    // primary; one that asked for the removed output has to close.
    const auto &rawSurfaces = surfaces();
    QList<QPointer<SurfaceWrapper>> layerSurfaces;
    layerSurfaces.reserve(rawSurfaces.size());
    for (SurfaceWrapper *surface : rawSurfaces) {
        if (surface && surface->type() == SurfaceWrapper::Type::Layer)
            layerSurfaces.append(surface);
    }
    for (const QPointer<SurfaceWrapper> &guard : std::as_const(layerSurfaces)) {
        SurfaceWrapper *surface = guard.data();
        if (!surface)
            continue;
        auto *layerSurface = qobject_cast<WLayerSurface *>(surface->shellSurface());
        if (!layerSurface || surface->ownsOutput() != output)
            continue;
        if (!layerSurface->output() && m_primaryOutput && m_primaryOutput != output) {
            surface->setOutputs({m_primaryOutput->output()});
            surface->setOwnsOutput(m_primaryOutput);
        } else {
            layerSurface->closed();
        }
    }

    // The removed output is still live until OutputManager finishes teardown,
    // so drop its pending dirty entries before arrangeBlocker flushes.
    if (auto *coordinator = server ? server->layerShellArrangeCoordinator() : nullptr)
        coordinator->discardOutput(output);

    // The pointer only moves after startup when the output it sits on goes
    // away: dropping it from the layout snaps the pointer to the nearest edge of
    // the remaining outputs, which is why it has to be centered again.
    auto *native = output->output();
    const bool inLayout = native && m_outputLayout->outputs().contains(native);
    const QPointF cursorPosition = m_cursor->position();
    const bool cursorWasOnOutput = inLayout && output->geometry().contains(cursorPosition);

    // A wrapper that is already invalidated or intentionally off-layout
    // (e.g. mirror or disabled output) has no layout entry to drop.
    if (inLayout)
        m_outputLayout->remove(native);

    if (!cursorWasOnOutput)
        return;

    auto *seat = WaylandServer::instance()->seat();
    Output *target = m_primaryOutput.data();
    if (!target) {
        for (Output *candidate : std::as_const(m_outputModel->objects())) {
            if (candidate && candidate->isSource()) {
                target = candidate;
                break;
            }
        }
    }
    if (!seat || !target || target->geometry().isEmpty())
        return;

    // The checker variant leaves an active move/resize alone and is rejected
    // while a client holds a pointer constraint.
    seat->setCursorPositionWithChecker(target->geometry().center());
}

void RootSurfaceContainer::beginMoveResize(SurfaceWrapper *surface, Qt::Edges edges)
{
    // Delegate to default seat (seats.first())
    beginMoveResizeForSeat(nullptr, surface, edges, /*overrideCursor=*/true);
}

void RootSurfaceContainer::doMoveResize(const QPointF &incrementPos)
{
    // Delegate to default seat (seats.first())
    doMoveResizeForSeat(nullptr, incrementPos);
}

void RootSurfaceContainer::cancelMoveResize(SurfaceWrapper *surface)
{
    // Check all seat containers
    for (auto *container : std::as_const(m_seatContainers)) {
        if (container->moveResizeSurface() == surface) {
            container->cancelMoveResize(surface);
        }
    }
}

void RootSurfaceContainer::endMoveResize()
{
    endMoveResizeForSeat(nullptr);
}

SurfaceWrapper *RootSurfaceContainer::moveResizeSurface() const
{
    return getMoveResizeSurfaceForSeat(nullptr);
}

bool RootSurfaceContainer::isInMoveResize() const
{
    return isInMoveResizeForSeat(nullptr);
}

bool RootSurfaceContainer::isSurfaceInMoveResize(const SurfaceWrapper *surface) const
{
    if (!surface)
        return false;

    for (auto *container : std::as_const(m_seatContainers)) {
        if (container->moveResizeSurface() == surface)
            return true;
    }
    return false;
}

void RootSurfaceContainer::startMove(SurfaceWrapper *surface)
{
    if (beginMoveResizeForSeat(nullptr, surface, Qt::Edges{}, /*overrideCursor=*/false))
        WaylandServer::instance()->activateSurface(surface);
}

void RootSurfaceContainer::startResize(SurfaceWrapper *surface, Qt::Edges edges)
{
    Q_ASSERT(edges != 0);
    if (!surface || !surface->isResizable())
        return;

    if (!beginMoveResizeForSeat(nullptr, surface, edges, /*overrideCursor=*/true))
        return;

    surface->shellSurface()->setResizeing(true);
    WaylandServer::instance()->activateSurface(surface);
}

void RootSurfaceContainer::addSurface(SurfaceWrapper *surface)
{
    if (!surface || m_model->hasSurface(surface))
        return;

    StackingUpdateBlocker blocker(this);
    surface->setParent(this);

    // Insert into the stacking table before notifying model/signal observers so
    // orderIndex is already valid when rowsInserted/surfaceAdded listeners run.
    const StackingLayer layer = surface->stackingLayer();
    if (layer != StackingLayer::Unset) {
        m_stackingOrder.insert(surface, layer, surface->parentSurface());
        markBandStackingDirty(layer);
    }

    m_model->addSurface(surface);
    Q_EMIT surfaceAdded(surface);

    if (surface->type() != SurfaceWrapper::Type::Layer) {
        setupSurfaceRequestHandlers(surface);

        if (!surface->ownsOutput()) {
            Output *output = outputForPopup(surface);
            if (!output) {
                auto *parentSurface = surface->parentSurface();
                output = parentSurface ? parentSurface->ownsOutput() : cursorOutput();
            }
            surface->setOwnsOutput(output ? output : primaryOutput());
        }

        connect(surface, &SurfaceWrapper::geometryChanged, this, [this, surface] {
            updateSurfaceOutputs(surface, SurfaceWrapper::OutputsUpdateReason::GeometryChanged);
        });

        updateSurfaceOutputs(surface, SurfaceWrapper::OutputsUpdateReason::SurfaceAdded);
    }

    if (auto *server = WaylandServer::instance())
        server->policyCoordinator()->refreshSurface(surface);

    surface->updateStackingLayer();
}

void RootSurfaceContainer::removeSurface(SurfaceWrapper *surface)
{
    if (!surface || !m_model->hasSurface(surface))
        return;

    StackingUpdateBlocker blocker(this);
    cancelMoveResize(surface);
    const StackingLayer oldLayer = m_stackingOrder.contains(surface)
        ? m_stackingOrder.layer(surface)
        : StackingLayer::Unset;
    m_stackingOrder.remove(surface);
    if (oldLayer != StackingLayer::Unset)
        markBandStackingDirty(oldLayer);
    Q_EMIT surfaceAboutToRemove(surface);
    surface->setInitialized(false);
    m_model->removeSurface(surface);
    Q_EMIT surfaceRemoved(surface);
    // parentItem() is intentionally kept so a running close animation can
    // still sample the wrapper through its ShaderEffectSource.
}

bool RootSurfaceContainer::filterSurfaceGeometryChanged(SurfaceWrapper *surface,
                                                        QRectF &newGeometry,
                                                        const QRectF &oldGeometry)
{
    // Keep the opposite edge at its position when the drag began.
    auto adjustForResize = [](QRectF &geometry,
                              const QRectF &startGeometry,
                              Qt::Edges edges) {
        if (edges & Qt::RightEdge)
            geometry.moveLeft(startGeometry.left());
        if (edges & Qt::BottomEdge)
            geometry.moveTop(startGeometry.top());
        if (edges & Qt::LeftEdge)
            geometry.moveRight(startGeometry.right());
        if (edges & Qt::TopEdge)
            geometry.moveBottom(startGeometry.bottom());
    };

    // Check all per-seat containers for move/resize state
    for (auto *container : std::as_const(m_seatContainers)) {
        auto &mrState = container->moveResizeState();
        if (mrState.surface == surface) {
            if (mrState.settingPositionFlag) {
                // CRITICAL: Return true ONLY during recursive updates to prevent infinite loops
                Q_ASSERT(newGeometry.size() == oldGeometry.size());
                return true;
            }

            const auto &edges = mrState.edges;
            if (edges != 0) {
                QRectF adjustedGeo = newGeometry;
                adjustForResize(adjustedGeo, mrState.startGeometry, edges);

                if (adjustedGeo.topLeft() != newGeometry.topLeft()) {
                    newGeometry = adjustedGeo;
                    mrState.settingPositionFlag = true;
                    surface->setPosition(newGeometry.topLeft());
                    mrState.settingPositionFlag = false;
                }
                return false;
            }

            // Size changed while moving: re-anchor on the grab point so the
            // window shrinks under the cursor, not into its old corner.
            if (newGeometry.size() != oldGeometry.size()) {
                WSeat *draggingSeat = container->seat();
                if (draggingSeat && draggingSeat->cursor()) {
                    const QPointF aligned = surface->alignToPixelGrid(
                        container->anchoredPosition(draggingSeat->cursor()->position(),
                                                    newGeometry.size()));
                    if (aligned != newGeometry.topLeft()) {
                        newGeometry.moveTopLeft(aligned);
                        mrState.settingPositionFlag = true;
                        surface->setPosition(aligned);
                        mrState.settingPositionFlag = false;
                    }
                }
            }
            return false;
        }
    }

    return false;
}

bool RootSurfaceContainer::filterSurfaceStateChange(SurfaceWrapper *surface,
                                                   SurfaceWrapper::State newState,
                                                   SurfaceWrapper::State oldState)
{
    Q_UNUSED(surface)
    Q_UNUSED(newState)
    Q_UNUSED(oldState)
    return false;
}

void RootSurfaceContainer::endInteractiveMoveResize(SurfaceWrapper *surface)
{
    cancelMoveResize(surface);
}

WOutputLayout *RootSurfaceContainer::outputLayout() const
{
    return m_outputLayout;
}

WCursor *RootSurfaceContainer::cursor() const
{
    return m_cursor;
}

Output *RootSurfaceContainer::cursorOutput() const
{
    Q_ASSERT(m_cursor->layout() == m_outputLayout);
    return m_cursorOutput;
}

void RootSurfaceContainer::updateCursorOutput()
{
    Output *output = outputAt(m_cursor->position());
    if (output == m_cursorOutput)
        return;

    m_cursorOutput = output;
    Q_EMIT cursorOutputChanged(output);
}

Output *RootSurfaceContainer::outputAt(const QPointF &pos) const
{
    auto o = wlr_output_layout_output_at(m_outputLayout->handle(), pos.x(), pos.y());
    if (!o)
        return nullptr;

    return WaylandServer::instance()->getOutput(WOutput::fromHandle(o));
}

Output *RootSurfaceContainer::outputForPopup(SurfaceWrapper *surface) const
{
    auto *xdgPopup = qobject_cast<WXdgPopupSurface *>(surface->shellSurface());
    if (!xdgPopup)
        return nullptr;

    SurfaceWrapper *root = surface->parentSurface();
    while (root && root->type() == SurfaceWrapper::Type::XdgPopup)
        root = root->parentSurface();
    if (!root)
        return nullptr;

    if (root->type() == SurfaceWrapper::Type::Layer)
        return root->ownsOutput();

    const QPointF globalAnchor =
        root->position() + root->mapFromSurface(xdgPopup->getToplevelAnchorPoint());
    if (auto *out = outputAt(globalAnchor))
        return out;

    double lx = 0.0;
    double ly = 0.0;
    wlr_output_layout_closest_point(m_outputLayout->handle(), nullptr,
                                    globalAnchor.x(), globalAnchor.y(), &lx, &ly);
    return outputAt(QPointF(lx, ly));
}

Output *RootSurfaceContainer::primaryOutput() const
{
    return m_primaryOutput;
}

void RootSurfaceContainer::setPrimaryOutput(Output *output)
{
    if (m_primaryOutput != output) {
        m_primaryOutput = output;
        Q_EMIT primaryOutputChanged();
    }

    // The configured primary output is only resolved at the end of the initial
    // output scan, after the first output already became primary, and the call
    // that resolves it may not change the primary at all.
    placeCursorOnPrimaryOutput();
}

const QList<Output *> &RootSurfaceContainer::outputs() const
{
    return m_outputModel->objects();
}

void RootSurfaceContainer::ensureCursorVisible()
{
    // Also covers the first output placement, where the cursor already sits on
    // an output at (100,100).
    placeCursorOnPrimaryOutput();

    const auto cursorPos = m_cursor->position();
    if (wlr_output_layout_output_at(m_outputLayout->handle(), cursorPos.x(), cursorPos.y()))
        return;

    if (m_primaryOutput) {
        WaylandServer::instance()->setCursorPosition(m_primaryOutput->geometry().center());
    }
}

void RootSurfaceContainer::placeCursorOnPrimaryOutput()
{
    // Only the startup placement moves the pointer. Once it sits in the middle of
    // the primary output it stays where the user left it: a primary switch, a
    // geometry change or a newly plugged output does not recenter it afterwards.
    if (m_cursorPlaced || !m_primaryOutput)
        return;

    // Before the initial output scan finishes the primary output is only the
    // first output that reported its config, not the configured one.
    auto *outputManager = WaylandServer::instance()->outputHardware();
    if (!outputManager || !outputManager->initialOutputScanFinished())
        return;

    // The geometry is empty until the output has a mode, so retry on the next
    // layout change or enable instead of marking the cursor as placed.
    const auto geometry = m_primaryOutput->geometry();
    if (geometry.isEmpty())
        return;

    auto *seat = WaylandServer::instance()->seat();
    if (!seat)
        return;

    // The checker variant leaves an active move/resize alone and is rejected
    // while a client holds a pointer constraint.
    if (!seat->setCursorPositionWithChecker(geometry.center()))
        return;

    m_cursorPlaced = true;
}

bool RootSurfaceContainer::isActiveLayoutOutput(const Output *output) const
{
    if (!output || !output->isSource() || !m_outputLayout)
        return false;
    auto *native = output->output();
    return output->isActive() && m_outputLayout->outputs().contains(native);
}

void RootSurfaceContainer::updateSurfaceOutputs(SurfaceWrapper *surface,
                                                SurfaceWrapper::OutputsUpdateReason reason)
{
    QList<WOutput *> outputs;

    const auto &allOutputs = m_outputModel->objects();
    int enabledOutputs = 0;
    QSet<WOutput *> activeOutputs;
    for (auto *output : allOutputs) {
        if (!output->isActive())
            continue;
        ++enabledOutputs;
        activeOutputs.insert(output->output());
    }

    if (surface->type() != SurfaceWrapper::Type::Layer) {
        for (auto *output : m_outputModel->objects()) {
            if (!isActiveLayoutOutput(output))
                continue;

            outputs.append(output->output());
            if (outputs.size() > 1)
                break;
        }

        if (outputs.size() != 1) {
            const QRectF geometry = surface->geometry();
            outputs = m_outputLayout->getIntersectedOutputs(geometry.toRect());
            outputs.removeIf([&activeOutputs](WOutput *output) {
                return !activeOutputs.contains(output);
            });
        }
    } else {
        // Unreachable today: every caller skips layer surfaces (see the loops in
        // addOutput() and onOutputActiveChanged()). This branch has no isActive()
        // filter, so making it reachable needs one first, or a layer surface lands
        // back on an output that is no longer part of the desktop.
        const QRectF geometry = surface->geometry();
        outputs = m_outputLayout->getIntersectedOutputs(geometry.toRect());
    }
    // A new window's initial position is (0,0) before placement, so geometry-based
    // intersection may not include ownsOutput. Add it to keep outputs consistent.
    auto *owns = surface->ownsOutput();
    if (surface->positionAutomatic() && isActiveLayoutOutput(owns)) {
        if (WOutput *ownsOutput = owns->output(); !outputs.contains(ownsOutput))
            outputs.append(ownsOutput);
    }
    surface->noteOutputsUpdate(reason,
                               enabledOutputs,
                               static_cast<int>(allOutputs.size()),
                               static_cast<int>(outputs.size()));
    surface->setOutputs(outputs, /*recordDiagnostics=*/true);

    if (auto *ws = WaylandServer::instance()->workspace())
        ws->updateSurfaceOwnsOutput(surface);
}

void RootSurfaceContainer::ensureSurfaceNormalPositionValid(SurfaceWrapper *surface)
{
    if (surface->type() == SurfaceWrapper::Type::Layer)
        return;

    auto normalGeo = surface->normalGeometry();
    if (normalGeo.size().isEmpty())
        return;

    auto output = surface->ownsOutput();
    if (!output)
        return;

    QList<QRectF> outputRects;
    outputRects.reserve(outputs().size());
    for (auto o : std::as_const(outputs())) {
        if (!isActiveLayoutOutput(o))
            continue;
        outputRects << o->validGeometryForSurface(surface);
    }

    const auto recovered = Placement::recoverVisibility(normalGeo,
                                                        surface->titlebarGeometry(),
                                                        outputRects);
    if (recovered.topLeft() != normalGeo.topLeft())
        surface->moveNormalGeometryInOutput(recovered.topLeft());
}

OutputListModel *RootSurfaceContainer::outputModel() const
{
    return m_outputModel;
}

void RootSurfaceContainer::moveSurfacesToOutput(const QList<SurfaceWrapper *> &surfaces,
                                                Output *targetOutput,
                                                Output *sourceOutput)
{
    if (!surfaces.isEmpty() && targetOutput) {
        auto *server = WaylandServer::instance();
        LayerShellArrangeCoordinator::ArrangeBlocker arrangeBlocker(
            server ? server->layerShellArrangeCoordinator() : nullptr);
        const QRectF targetGeometry = targetOutput->geometry();

        for (auto *surface : surfaces) {
            if (!surface)
                continue;

            // Per surface: the arrange that follows the ownership change asks the
            // same question, so the area recorded by moveToArea() below and the one
            // that arrange compares against cannot differ (and migrate twice).
            const QRectF targetValidGeometry = targetOutput->validGeometryForSurface(surface);

            QSizeF size = surface->size();
            QPointF newPos;

            if (surface->ownsOutput() == targetOutput) {
                newPos = surface->position();
            } else {
                Output *source = sourceOutput ? sourceOutput : surface->ownsOutput();
                if (!source)
                    continue;
                const QRectF sourceGeometry = source->geometry();
                const QPointF relativePos = surface->position() - sourceGeometry.center();
                newPos = targetGeometry.center() + relativePos;
                // The positioning below only handles the visible geometry. While
                // a window is maximized/fullscreen/tiled its normalGeometry() is
                // hidden state that no later pass recovers, so unmaximizing
                // after a hotplug used to land it at the removed output's
                // coordinates. Migrate the restore rect from the old work area
                // to the new one (kwin's Window::moveToArea), which also shrinks
                // a window that no longer fits.
                //
                // This runs before setOwnsOutput(): moveToArea() records the new
                // area along with the rect, so the arrange that follows the
                // ownership change finds nothing left to migrate, and the size it
                // returns is the one the client is going to have once it follows
                // the configure. That size is what the clamp below needs --
                // resize() only asks for it, so surface->size() still reports the
                // old, oversized one and would pin the window to a corner.
                const auto migrated = surface->moveToArea(targetValidGeometry);
                // A Normal window's restore rect is its live geometry and
                // moveToArea() already placed it at the rect it returns, so that
                // rect is where the window has to stay. Taking the center-relative
                // delta above as well would position it a second time and throw the
                // migration away, leaving only its size behind.
                if (migrated && surface->isNormal()) {
                    size = migrated->size();
                    newPos = migrated->topLeft();
                }

                surface->setOwnsOutput(targetOutput);
            }
            // Pull the whole rect back into the target output's work area.
            // recoverVisibility() would only keep a 20px point and the titlebar on
            // screen, leaving the right/bottom edges off it (and allowing a panel to
            // cover it). The center-relative position above is what a window that
            // could not be migrated keeps; for a migrated Normal window this is a
            // no-op, so it costs no second configure.
            surface->setPosition(Placement::boundedTopLeft(newPos, size, targetValidGeometry));
        }
    }
}

void RootSurfaceContainer::setupSeatManagement()
{
    auto *server = WaylandServer::instance();
    if (!server || !server->seatManager()) {
        qCWarning(lcTlCore) << "WaylandServer or seatManager not available for seat management setup";
        return;
    }

    auto *seatManager = server->seatManager();
    const auto &seats = seatManager->seats();

    if (seats.isEmpty()) {
        qCWarning(lcTlCore) << "No seats available for seat management setup";
        return;
    }

    for (auto *seat : std::as_const(seats)) {
        onSeatAdded(seat);
    }

    // Connect to seat lifecycle signals
    connect(seatManager, &SeatManager::seatAdded, this, &RootSurfaceContainer::onSeatAdded);
    connect(seatManager, &SeatManager::seatRemoved, this, &RootSurfaceContainer::onSeatRemoved);
}

void RootSurfaceContainer::setupSurfaceRequestHandlers(SurfaceWrapper *surface)
{
    connect(
        surface,
        &SurfaceWrapper::moveRequested,
        this,
        [this, surface]() {
            WSeat *requestingSeat = determineSeatForRequest(surface);
            if (!requestingSeat) {
                qCWarning(lcTlCore) << "No seat available for move request";
                return;
            }

            if (!beginMoveResizeForSeat(requestingSeat, surface, Qt::Edges{}, /*overrideCursor=*/false))
                return;
            auto *server = WaylandServer::instance();
            if (server) {
                server->activateSurface(surface);
            }
        },
        Qt::DirectConnection);

    connect(
        surface,
        &SurfaceWrapper::resizeRequested,
        this,
        [this, surface](Qt::Edges edges, bool overrideCursor) {
            WSeat *requestingSeat = determineSeatForRequest(surface);
            if (!requestingSeat) {
                qCWarning(lcTlCore) << "No seat available for resize request";
                return;
            }

            if (!beginMoveResizeForSeat(requestingSeat, surface, edges, overrideCursor))
                return;
            if (auto *sh = surface->shellSurface()) {
                sh->setResizeing(true);
            }
            auto *server = WaylandServer::instance();
            if (server) {
                server->activateSurface(surface);
            }
        },
        Qt::DirectConnection);
}

WSeat *RootSurfaceContainer::determineSeatForRequest(SurfaceWrapper *surface)
{
    auto *server = WaylandServer::instance();
    if (!server || !server->seatManager()) {
        return nullptr;
    }

    if (auto *currentEventSeat = server->currentEventSeat()) {
        return currentEventSeat;
    }

    WSeat *lastInteractingSeat = server->getLastInteractingSeat(surface);
    if (lastInteractingSeat) {
        return lastInteractingSeat;
    }

    const auto &seats = server->seatManager()->seats();
    if (!seats.isEmpty()) {
        return seats.first();
    }

    return nullptr;
}

void RootSurfaceContainer::onSeatAdded(WSeat *seat)
{
    if (m_seatContainers.contains(seat))
        return;

    auto *container = new SeatSurfaceManager(seat, this);
    m_seatContainers[seat] = container;

    connect(container, &SeatSurfaceManager::moveResizeChanged, this, &RootSurfaceContainer::moveResizeFinised);
    connect(container, &SeatSurfaceManager::activatedSurfaceChanged, this, [seat]() {
        auto *server = WaylandServer::instance();
        if (server && server->seat() == seat) {
            Q_EMIT server->activatedSurfaceChanged();
        }
    });
}

void RootSurfaceContainer::onSeatRemoved(WSeat *seat)
{
    auto *container = m_seatContainers.take(seat);
    if (container) {
        qCDebug(lcTlCore) << "Removing SeatContainer for seat:" << seat;
        delete container;
    }
}

SeatSurfaceManager *RootSurfaceContainer::getSeatContainer(WSeat *seat) const
{
    return m_seatContainers.value(seat, nullptr);
}

WSeat *RootSurfaceContainer::getDefaultSeat() const
{
    auto *server = WaylandServer::instance();
    if (!server || !server->seatManager()) {
        qCWarning(lcTlCore) << "WaylandServer or seatManager not available";
        return nullptr;
    }

    auto *seatManager = server->seatManager();

    // Prefer the explicitly designated fallback/primary seat
    if (WSeat *fallback = seatManager->fallbackSeat()) {
        return fallback;
    }

    // Fallback: use first from list (QMap order, not predictable — warn)
    const auto &seats = seatManager->seats();
    if (seats.isEmpty()) {
        qCCritical(lcTlCore) << "No seats available - this should not happen in Wayland!";
        return nullptr;
    }
    qCWarning(lcTlCore) << "fallbackSeat() is null, using first seat from seats() as default";
    return seats.first();
}

SeatSurfaceManager *RootSurfaceContainer::getSeatContainerOrDefault(WSeat *seat) const
{
    if (!seat) {
        seat = getDefaultSeat();
        if (!seat) {
            qCCritical(lcTlCore) << "Cannot get default seat";
            return nullptr;
        }
    }

    auto *container = m_seatContainers.value(seat, nullptr);
    if (!container) {
        qCWarning(lcTlCore) << "No container for seat:" << seat;
    }

    return container;
}

void RootSurfaceContainer::dismissAllPopups()
{
    for (auto *container : std::as_const(m_seatContainers)) {
        container->dismissPopups();
    }
}

void RootSurfaceContainer::givePopupFocus(SurfaceWrapper *popupWrapper)
{
    if (!popupWrapper)
        return;

    // Route to the correct seat based on wlr_xdg_popup->seat.
    auto *popupSurface = qobject_cast<WXdgPopupSurface *>(popupWrapper->shellSurface());
    if (!popupSurface)
        return;

    auto *wlrPopup = popupSurface->handle();
    if (!wlrPopup || !wlrPopup->seat)
        return;

    for (auto it = m_seatContainers.constBegin(); it != m_seatContainers.constEnd(); ++it) {
        if (it.key()->handle() == wlrPopup->seat) {
            it.value()->givePopupFocus(popupWrapper);
            return;
        }
    }
}

bool RootSurfaceContainer::beginMoveResizeForSeat(WSeat *seat, SurfaceWrapper *surface, Qt::Edges edges,
                                                bool overrideCursor)
{
    if (!surface)
        return false;

    auto *container = getSeatContainerOrDefault(seat);
    if (!container)
        return false;

    // Geometry changes can only use one seat's drag state for a given surface.
    for (auto *other : std::as_const(m_seatContainers)) {
        if (other != container && other->moveResizeSurface() == surface)
            return false;
    }

    if (container->moveResizeState().surface &&
        container->moveResizeState().surface != surface) {
        // Keep the interrupted drag's geometry and count it as a committed user edit.
        container->endMoveResize(/*alignLayerPosition=*/false,
                                 SeatSurfaceManager::MoveResizeEnd::Commit);
    }

    const auto state = surface->surfaceState();
    const bool wasTiled = edges == Qt::Edges()
        && (state == SurfaceWrapper::State::Tiling || state == SurfaceWrapper::State::Maximized);
    const QRectF tiledGeo = wasTiled ? surface->geometry() : QRectF();

    container->beginMoveResize(surface, edges, overrideCursor);
    if (container->moveResizeSurface() != surface)
        return false;

    // De-tile: keep tiledGeo as the grab reference so the cursor stays on the
    // same relative grab point when the restored or client-negotiated size
    // lands (immediately here if synchronous, or in filterSurfaceGeometryChanged
    // once the client commits).
    if (wasTiled && !tiledGeo.isEmpty() && container->moveResizeState().hasInitialPosition) {
        auto &mrState = container->moveResizeState();
        mrState.startGeometry = tiledGeo;
        const QPointF aligned = surface->alignToPixelGrid(
            container->anchoredPosition(mrState.initialPosition, surface->size()));
        surface->setPosition(aligned);
    }

    return true;
}

void RootSurfaceContainer::doMoveResizeForSeat(WSeat *seat, const QPointF &delta)
{
    auto *container = getSeatContainerOrDefault(seat);
    if (container) {
        container->doMoveResize(delta);
    }
}

void RootSurfaceContainer::registerRootUiItem(RootUiRole role,
                                              QQuickItem *item,
                                              const QString &tag)
{
    m_rootUiRegistry.registerItem(role, item, tag);
}

QQuickItem *RootSurfaceContainer::ensureEdgeTilePreview()
{
    if (m_edgeTilePreview)
        return m_edgeTilePreview;

    auto *engine = WaylandServer::instance()->qmlEngine();
    if (!engine)
        return nullptr;

    m_edgeTilePreview = engine->createEdgeTilePreview(this);
    if (m_edgeTilePreview) {
        m_edgeTilePreview->setZ(stackingZ(StackingLayer::Normal));
        registerRootUiItem(RootUiRole::EdgeTilePreview, m_edgeTilePreview);
    }
    return m_edgeTilePreview;
}

void RootSurfaceContainer::updateEdgeTilePreview(SurfaceWrapper::TileMode mode, Output *out, WSeat *seat)
{
    if (mode == SurfaceWrapper::TileMode::None || !out) {
        if (m_edgeTilePreview)
            m_edgeTilePreview->setVisible(false);
        return;
    }

    auto *preview = ensureEdgeTilePreview();
    if (!preview)
        return;

    const QRectF geo = out->tileGeometry(mode);
    if (!geo.isValid()) {
        preview->setVisible(false);
        return;
    }

    // Use the dragged surface's current geometry as the animation starting
    // point, so the preview grows from the window (mirrors KWin's outline).
    QRectF sourceGeo;
    SurfaceWrapper *draggedSurface = nullptr;
    if (auto *container = getSeatContainerOrDefault(seat)) {
        draggedSurface = container->moveResizeSurface();
        if (draggedSurface)
            sourceGeo = draggedSurface->geometry();
    }

    preview->setProperty("sourceGeometry", QVariant::fromValue(sourceGeo));
    preview->setProperty("targetGeometry", QVariant::fromValue(geo));
    preview->setVisible(true);
    // Follow the dragged window's band and sit directly below it, so the
    // preview never covers the window being dragged.
    if (draggedSurface) {
        preview->setZ(draggedSurface->z());
        if (preview->parentItem() == draggedSurface->parentItem())
            preview->stackBefore(draggedSurface);
    }
}

void RootSurfaceContainer::detectEdgeTilingForSeat(WSeat *seat)
{
    auto *container = getSeatContainerOrDefault(seat);
    if (!container)
        return;

    auto *cfg = WaylandServer::instance()->config();
    const qreal sideTrigger = cfg ? qreal(cfg->edgeSideTriggerDistance()) : 20.0;
    const qreal topTrigger = cfg ? qreal(cfg->edgeTopTriggerDistance()) : 5.0;
    const qreal quadRatio = cfg ? qBound<qreal>(0.0, qreal(cfg->edgeQuadrantZoneRatio()), 0.5) : 0.25;
    auto &mrState = container->moveResizeState();
    SurfaceWrapper::TileMode mode = SurfaceWrapper::TileMode::None;
    Output *out = nullptr;
    bool innerBorder = false;

    if (mrState.surface && mrState.edges == Qt::Edges()) {
        WSeat *actualSeat = seat ? seat : getDefaultSeat();
        WCursor *cursor = actualSeat ? actualSeat->cursor() : nullptr;
        const QPointF pos = cursor ? cursor->position() : QPointF();
        out = outputAt(pos);
        if (out) {
            const QRectF area = out->validGeometry();
            const qreal quadTop = area.top() + area.height() * quadRatio;
            const qreal quadBottom = area.bottom() - area.height() * quadRatio;
            if (pos.x() <= area.left() + sideTrigger) {
                // Left edge: the top/bottom quadrant zones tile to the corner.
                if (pos.y() <= quadTop)
                    mode = SurfaceWrapper::TileMode::TopLeft;
                else if (pos.y() >= quadBottom)
                    mode = SurfaceWrapper::TileMode::BottomLeft;
                else
                    mode = SurfaceWrapper::TileMode::Left;
            } else if (pos.x() >= area.right() - sideTrigger) {
                // Right edge: the top/bottom quadrant zones tile to the corner.
                if (pos.y() <= quadTop)
                    mode = SurfaceWrapper::TileMode::TopRight;
                else if (pos.y() >= quadBottom)
                    mode = SurfaceWrapper::TileMode::BottomRight;
                else
                    mode = SurfaceWrapper::TileMode::Right;
            } else if (pos.y() <= area.top() + topTrigger) {
                // Top edge: maximize only; quadrant zones are exclusive to
                // the left/right edges.
                mode = SurfaceWrapper::TileMode::Maximize;
            }

            if (mode != SurfaceWrapper::TileMode::None
                && !mrState.surface->supportsTileMode(mode)) {
                mode = SurfaceWrapper::TileMode::None;
            }

            // Multi-screen inner-edge detection:
            // Sample 1px outside the edge; if another output covers that
            // point, this is an inner edge
            if (mode != SurfaceWrapper::TileMode::None) {
                QPointF samplePt;
                switch (mode) {
                case SurfaceWrapper::TileMode::Maximize:
                    samplePt = QPointF(pos.x(), area.top() - 1.0);
                    break;
                case SurfaceWrapper::TileMode::Left:
                case SurfaceWrapper::TileMode::TopLeft:
                case SurfaceWrapper::TileMode::BottomLeft:
                    samplePt = QPointF(area.left() - 1.0, pos.y());
                    break;
                case SurfaceWrapper::TileMode::Right:
                case SurfaceWrapper::TileMode::TopRight:
                case SurfaceWrapper::TileMode::BottomRight:
                    samplePt = QPointF(area.right(), pos.y());
                    break;
                case SurfaceWrapper::TileMode::None:
                    break;
                }
                for (Output *o : outputs()) {
                    if (o == out || !isActiveLayoutOutput(o))
                        continue;
                    if (o->geometry().contains(samplePt)) {
                        innerBorder = true;
                        break;
                    }
                }
            }
        }
    }

    // Re-evaluate when the edge state changes, or when the cursor crosses to
    // a different output while the preview is active
    if (mrState.detectedTileMode != mode || mrState.edgeTileInnerBorder != innerBorder
        || out != mrState.detectedTileOutput) {
        mrState.detectedTileMode = mode;
        mrState.edgeTileInnerBorder = innerBorder;
        mrState.detectedTileOutput = out;

        if (mode == SurfaceWrapper::TileMode::None) {
            container->stopEdgeTileDelay();
            mrState.edgeTilePreviewActive = false;
            updateEdgeTilePreview(SurfaceWrapper::TileMode::None, nullptr);
        } else if (innerBorder) {
            container->stopEdgeTileDelay();
            mrState.edgeTilePreviewActive = false;
            updateEdgeTilePreview(SurfaceWrapper::TileMode::None, nullptr);
            container->startEdgeTileDelay();
        } else {
            container->stopEdgeTileDelay();
            mrState.edgeTilePreviewActive = true;
            updateEdgeTilePreview(mode, out, seat);
        }
    }
}

void RootSurfaceContainer::endMoveResizeForSeat(WSeat *seat)
{
    auto *container = getSeatContainerOrDefault(seat);
    if (container) {
        container->endMoveResize(/*alignLayerPosition=*/true,
                                 SeatSurfaceManager::MoveResizeEnd::Commit,
                                 /*applyDetectedTile=*/true);
    }
    updateEdgeTilePreview(SurfaceWrapper::TileMode::None, nullptr);
}

void RootSurfaceContainer::cancelMoveResizeForSeat(WSeat *seat)
{
    auto *container = getSeatContainerOrDefault(seat);
    if (container) {
        container->cancelMoveResize();
    }
    updateEdgeTilePreview(SurfaceWrapper::TileMode::None, nullptr);
}

SurfaceWrapper *RootSurfaceContainer::getMoveResizeSurfaceForSeat(WSeat *seat) const
{
    auto *container = getSeatContainerOrDefault(seat);
    return container ? container->moveResizeSurface() : nullptr;
}

bool RootSurfaceContainer::isInMoveResizeForSeat(WSeat *seat) const
{
    auto *container = getSeatContainer(seat);
    return container && container->moveResizeState().surface;
}

void RootSurfaceContainer::setActivatedSurfaceForSeat(WSeat *seat, SurfaceWrapper *surface,
                                                      Qt::FocusReason reason)
{
    auto *container = getSeatContainer(seat);
    if (container) {
        container->setActivatedSurface(surface, reason);
    }
}

SurfaceWrapper *RootSurfaceContainer::getActivatedSurfaceForSeat(WSeat *seat) const
{
    auto *container = getSeatContainer(seat);
    if (container) {
        return container->activatedSurface();
    }
    return nullptr;
}
