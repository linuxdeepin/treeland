// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <wscopedvalue.h>
#include "output.h"
#include "desktop/desktopenvironment.h"
#include "session/sessionoutputmanager.h"

#include "cmdline.h"
#include "common/treelandlogging.h"
#include "core/rootsurfacecontainer.h"
#include "dconfig/dconfigmanager.h"
#include "outputconfig.hpp"
#include "placement/placement.h"
#include "core/waylandserver.h"
#include "surface/surfacewrapper.h"
#include "treelandconfig.hpp"
#include "treelanduserconfig.hpp"
#include "workspace/workspace.h"
#include "wallpapermanager.h"

#include <wcursor.h>
#include <winputpopupsurface.h>
#include <winputpopupsurfaceitem.h>
#include <wlayersurface.h>
#include <woutput.h>
#include <woutputhelper.h>
#include <woutputitem.h>
#include <woutputlayout.h>
#include <woutputrenderwindow.h>
#include <wquicktextureproxy.h>
#include <wsurfaceitem.h>
#include <wxdgpopupsurface.h>
#include <wxdgpopupsurfaceitem.h>

#include <QQmlEngine>

#include <algorithm>
#include <cmath>
#include <optional>

#define POPUP_EDGE_MARGIN 10

QString Output::getOutputId(wlr_output *output)
{
    const QString model = QString::fromUtf8(output->model);
    const QString serial = QString::fromUtf8(output->serial);
    if (!model.isEmpty() && !serial.isEmpty()) {
        return model + serial;
    }

    return QString::fromUtf8(output->name);
}

QString Output::getOutputId()
{
    auto *native = output();
    return native ? getOutputId(native->handle()) : QString();
}

Output *Output::create(WOutput *output, QQmlEngine *engine, QObject *parent)
{
    auto *config = WaylandServer::instance()->globalConfig();
    auto *o = new Output(output, parent);
    o->m_type = Type::Source;

    QQmlComponent delegate(engine, "Treeland", "SourceOutput");
    QObject *obj = delegate.beginCreate(engine->rootContext());
    if (Q_UNLIKELY(!obj)) {
        qCFatal(lcTlOutput) << "Can't create SourceOutput:" << delegate.errorString();
    }
    delegate.setInitialProperties(obj, {
        { "forceSoftwareCursor", config->forceSoftwareCursor() },
        { "treelandOutput", QVariant::fromValue<QObject *>(o) },
    });
    delegate.completeCreate();
    WOutputItem *outputItem = qobject_cast<WOutputItem *>(obj);
    Q_ASSERT(outputItem);
    QQmlEngine::setObjectOwnership(outputItem, QQmlEngine::CppOwnership);

    auto contentItem = WaylandServer::instance()->window()->contentItem();
    outputItem->setParentItem(contentItem);
    outputItem->setOutput(output);
    o->setOutputItem(outputItem);

    connect(WaylandServer::instance()->globalConfig(),
            &TreelandConfig::forceSoftwareCursorChanged,
            obj,
            [obj, config]() {
                auto forceSoftwareCursor = config->forceSoftwareCursor();
                qCInfo(lcTlOutput) << "forceSoftwareCursor changed to" << forceSoftwareCursor;
                obj->setProperty("forceSoftwareCursor", forceSoftwareCursor);
            });

    obj->setParent(o);

    // Triggering layout updates using a queue helps reduce window jitter.
    // When the screen scaling factor changes, the scale of WOutput is updated first,
    // causing the size of WOutputItem to change. However, at this point, the
    // effectiveDevicePixelRatio of QWindow has not yet been updated.
    // This results in the size of maximized windows being updated prematurely.
    // Xwayland windows use the effectiveDevicePixelRatio to set the surfaceSizeRatio.
    // By updating within a queue, it ensures that the surfaceSizeRatio used when
    // resizing maximized Xwayland windows is accurate, avoiding multiple rapid
    // size changes to Xwayland windows in a short period.
    o->connect(outputItem,
               &WOutputItem::geometryChanged,
               o,
               &Output::arrangeAllSurfaces,
               Qt::QueuedConnection);


    // reset output color to config value
    o->applyOutputColorConfig();

    if (CmdLine::ref().enableDebugView()) {
        o->m_debugMenuBar = WaylandServer::instance()->qmlEngine()->createMenuBar(outputItem, contentItem);
        o->m_debugMenuBar->setZ(RootSurfaceContainer::MenuBarZOrder);
#ifndef QT_DEBUG
        o->m_debugMenuBar->setVisible(false);
#endif
        connect(o->m_debugMenuBar, &QQuickItem::visibleChanged, o, &Output::arrangeAllSurfaces);
        connect(o->m_debugMenuBar, &QQuickItem::heightChanged, o, &Output::arrangeAllSurfaces);
        o->arrangeAllSurfaces();
    }

    return o;
}

Output *Output::createCopy(WOutput *output, Output *proxy, QQmlEngine *engine, QObject *parent)
{
    auto *o = new Output(output, parent);
    o->m_type = Type::Mirror;
    o->m_proxy = proxy;

    QQmlComponent delegate(engine, "Treeland", "MirrorOutput");
    QObject *obj = delegate.createWithInitialProperties(
        {
            { "targetOutputItem", QVariant::fromValue(proxy->outputItem()) },
            { "treelandOutput", QVariant::fromValue<QObject *>(o) },
        },
        engine->rootContext());
    if (Q_UNLIKELY(!obj)) {
        qCFatal(lcTlOutput) << "Can't create MirrorOutput:" << delegate.errorString();
    }
    WOutputItem *outputItem = qobject_cast<WOutputItem *>(obj);
    Q_ASSERT(outputItem);
    QQmlEngine::setObjectOwnership(outputItem, QQmlEngine::CppOwnership);

    auto contentItem = WaylandServer::instance()->window()->contentItem();
    outputItem->setParentItem(contentItem);
    outputItem->setOutput(output);
    o->setOutputItem(outputItem);
    obj->setParent(o);

    o->updateOutputHardwareLayers();
    connect(proxy->screenViewport(),
            &WOutputViewport::hardwareLayersChanged,
            o,
            &Output::updateOutputHardwareLayers);

    return o;
}

Output::Output(WOutput *output, QObject *parent)
    : SurfaceListModel(parent)
    , m_backlight(Backlight::createForOutput(output))
    , m_active(output->isEnabled())
{
    QString outputName = Output::getOutputId(output->handle());
    m_config = DConfigManager::instance()->outputConfig(outputName);
    connect(WaylandServer::instance(), &WaylandServer::desktopChanged, this, &Output::configChanged);
    connect(WaylandServer::instance(), &WaylandServer::desktopChanged,
            this, &Output::minimizedSurfacesChanged);
    connect(WaylandServer::instance(), &WaylandServer::desktopChanged,
            this, &Output::arrangeAllSurfaces);

    // Safety net for a wrapper that outlives its WOutput, e.g. one kept alive by
    // deleteLater() while the backend tears the native output down. The primary
    // point is ~Output(), so this covers only the window before that.
    connect(output, &WOutput::beforeDestroy, this, &Output::invalidate, Qt::DirectConnection);
    connect(output, &WOutput::enabledChanged, this, &Output::onEnabledChanged);
    // _FrameCommitted lives on the native WOutput so a wrapper rebuilt over an
    // already displaying output inherits the lit state instead of starting dark
    // and waiting for a commit that may never come.
    m_frameCommitted = output->isEnabled() && output->property("_FrameCommitted").toBool();
    if (!m_frameCommitted) {
        m_bufferCommittedConnection = connect(output, &WOutput::bufferCommitted,
                                              this, &Output::onBufferCommitted);
    }
    // Backend-driven mode changes (hotplug renegotiation, external tools)
    // bypass the request paths that call applyPendingGeometry explicitly.
    // Resync the QML item/viewport from the committed state so consumers
    // sizing from the viewport (e.g. the damage highlight) don't keep the
    // pre-change size. The rotation animation owns the viewport rotation,
    // so leave it alone here.
    connect(output, &WOutput::modeChanged, this, [this] {
        if (!m_item)
            return;
        applyPendingGeometry(false);
    });

}

void Output::setOutputItem(WOutputItem *item)
{
    Q_ASSERT(item);
    Q_ASSERT(!m_item);
    m_item = item;
    m_outputViewport = item->property("screenViewport").value<WOutputViewport *>();
}

Output::~Output()
{
    // Nothing may outlive this wrapper while still holding it as its ownsOutput().
    // Doing it here makes the invariant part of the type: every deletion path gets
    // it, including the ones that only delete later or run at shutdown.
    invalidate();

    if (m_debugMenuBar) {
        delete m_debugMenuBar;
        m_debugMenuBar = nullptr;
    }

    if (m_item) {
        delete m_item;
        m_item = nullptr;
    }
}

bool Output::isSource() const
{
    return m_type == Type::Source;
}

void Output::updatePositionFromLayout()
{
    auto *native = output();
    if (!native)
        return;

    WOutputLayout *layout = native->layout();
    if (!layout) {
        return;
    }

    auto *layoutOutput = wlr_output_layout_get(layout->handle(), native->handle());
    if (!layoutOutput) {
        return;
    }

    QPointF pos(layoutOutput->x, layoutOutput->y);
    m_item->setPosition(pos);
}

QQuickItem *Output::debugMenuBar() const
{
    return m_debugMenuBar;
}

std::pair<WOutputViewport *, QQuickItem *> Output::getOutputItemProperty()
{
    WOutputViewport *viewportCopy =
        outputItem()->findChild<WOutputViewport *>({}, Qt::FindDirectChildrenOnly);
    Q_ASSERT(viewportCopy);
    auto textureProxy = outputItem()->findChild<WQuickTextureProxy *>();
    Q_ASSERT(textureProxy);
    return std::make_pair(viewportCopy, textureProxy);
}

void Output::moveSurfaceWithTitlebarClamp(SurfaceWrapper *surface,
                                          const QPointF &pos,
                                          const QSizeF &windowSize)
{
    const auto validGeo = validGeometryForSurface(surface);
    const QSizeF effectiveSize =
        windowSize.isEmpty() ? surface->normalGeometry().size() : windowSize;
    QRectF candidateGeo(pos, effectiveSize);

    QRectF titlebarGeometry = surface->titlebarGeometry();
    if (!titlebarGeometry.isValid()) {
        qreal titleHeight = WaylandServer::instance()->config()->windowTitlebarHeight();
        titlebarGeometry = QRectF(0, 0, candidateGeo.width(), titleHeight);
    }
    titlebarGeometry.translate(candidateGeo.topLeft());

    if (!validGeo.isEmpty()) {
        if (titlebarGeometry.top() < validGeo.top()) {
            const qreal dy = validGeo.top() - titlebarGeometry.top();
            candidateGeo.translate(0, dy);
            titlebarGeometry.translate(0, dy);
        }

        if ((titlebarGeometry & validGeo).isEmpty()) {
            if (titlebarGeometry.bottom() > validGeo.bottom()) {
                candidateGeo.moveBottom(candidateGeo.bottom()
                                        - (titlebarGeometry.bottom() - validGeo.bottom()));
            }
            // moveTop/moveBottom do not change left/right, so titlebarGeometry's
            // horizontal extent is still valid for the check below.
            if (titlebarGeometry.left() < validGeo.left()) {
                candidateGeo.moveLeft(candidateGeo.left() + validGeo.left() - titlebarGeometry.left());
            } else if (titlebarGeometry.right() > validGeo.right()) {
                candidateGeo.moveRight(candidateGeo.right()
                                       - (titlebarGeometry.right() - validGeo.right()));
            }
        }
    }

    if (candidateGeo.topLeft() == surface->normalGeometry().topLeft()) {
        // Final clamped position is unchanged; skip no-op move.
        return;
    }

    surface->moveNormalGeometryInOutput(candidateGeo.topLeft());
}

void Output::placeUnderCursor(SurfaceWrapper *surface)
{
    QSizeF cursorSize;
    WCursor *wCursor = WaylandServer::instance()->seat()->cursor();
    if (!surface->ownsOutput()->outputItem()->cursorItems().isEmpty())
        cursorSize = surface->ownsOutput()->outputItem()->cursorItems()[0]->size();

    const QPoint offset = surface->autoPlaceCursorOffset().value_or(QPoint());
    const auto validGeo = validGeometryForSurface(surface);
    const QSizeF placementSize = surface->placementSize();
    const QPointF pos =
        Placement::underCursor(wCursor->position(), cursorSize, offset, placementSize, validGeo);
    moveSurfaceWithTitlebarClamp(surface, pos, placementSize);
}

void Output::placeClientRequstPos(SurfaceWrapper *surface, QPointF clientRequstPos)
{
    const auto validGeo = validGeometryForSurface(surface);

    // A client-requested geometry (typically XWayland) was otherwise taken
    // as-is: clamp an oversized dimension to the output first, same as the
    // automatic-placement path, so an initial window can't request a size
    // bigger than the screen and keep it.
    //
    // resize() is a configure *request* for Wayland surfaces (it lands on the
    // client's next commit) but a synchronous wlr_xwayland_surface_configure()
    // for X11, so an X11 client already sees the clamped size here, while a
    // Wayland client only does once it commits again. The placement below uses
    // the clamped size anyway: the position has to match the size the window is
    // going to get, and the arrange only clamps positions, never sizes.
    QSizeF windowSize = surface->placementSize();
    if (const QSizeF clampedSize = windowSize.boundedTo(validGeo.size());
        clampedSize != windowSize) {
        surface->resize(clampedSize);
        windowSize = clampedSize;
    }

    // The client's requested position can still put a correctly-sized window
    // partially off-screen; boundedTopLeft pulls the whole rect back in, rather
    // than only keeping the titlebar reachable.
    const QPointF constrainedTopLeft =
        Placement::boundedTopLeft(clientRequstPos, windowSize, validGeo);
    moveSurfaceWithTitlebarClamp(surface, constrainedTopLeft, windowSize);
}

void Output::placeCentered(SurfaceWrapper *surface, const QSizeF &windowSize)
{
    const auto validGeo = validGeometryForSurface(surface);
    const QPointF pos = Placement::centered(validGeo, windowSize);
    moveSurfaceWithTitlebarClamp(surface, pos, windowSize);
}

void Output::placeSmartCascaded(SurfaceWrapper *surface, const QSizeF &windowSize)
{
    auto *workspace = surface->desktop() ? surface->desktop()->workspace()
                                         : WaylandServer::instance()->workspace();
    auto wpModel = workspace->modelFromId(surface->workspaceId());
    Q_ASSERT(wpModel);

    const auto validGeo = validGeometryForSurface(surface);

    // Only cascade when another currently-visible window of the *same app*
    // exists. Previously this anchored on wpModel->latestActiveSurface(),
    // which could be any app anywhere in the workspace's activation
    // history -- a standalone launch (first window of its app, or every
    // sibling of it minimized) would then cascade off an unrelated
    // window's position. With no same-app sibling to offset from, center
    // instead.
    auto anchor = wpModel->latestActiveSurfaceOfApp(surface->appId(), surface);
    if (!anchor) {
        placeCentered(surface, windowSize);
        return;
    }

    // The activation history is workspace-wide, so the sibling can live on
    // another output. Cascading from a geometry that does not overlap this
    // output's area only produces a slot hugging this area's edge (the
    // vertical advance would also come from the other screen), so treat that
    // like a standalone launch as well.
    const QRectF anchorGeo = anchor->normalGeometry();
    if (!validGeo.intersects(anchorGeo)) {
        placeCentered(surface, windowSize);
        return;
    }

    const QRectF titleBarGeometry = anchor->titlebarGeometry();
    const qreal offset = titleBarGeometry.isNull()
        ? WaylandServer::instance()->config()->windowTitlebarHeight()
        : titleBarGeometry.height();

    const QPointF newPos = Placement::cascaded(wpModel->cascadeSequencer(),
                                               validGeo,
                                               windowSize,
                                               anchorGeo,
                                               offset);
    moveSurfaceWithTitlebarClamp(surface, newPos, windowSize);
}

double Output::calcPreferredScale(double widthPx, double heightPx, double widthMm, double heightMm)
{
    if (widthPx <= 0 || heightPx <= 0 || widthMm <= 0 || heightMm <= 0) {
        return 1.0;
    }

    const double lenPx = std::hypot(widthPx, heightPx);
    const double lenMm = std::hypot(widthMm, heightMm);

    // A standard scale=1.0 display
    const double lenPxStd = std::hypot(1920.0, 1080.0);
    const double lenMmStd = std::hypot(477.0, 268.0);

    // This magic number is from startdde, I don't know why.
    const double a = 0.00158;
    // The scaling factor should be adjusted according to the size
    // of the standard screen. Even if the PPI is the same, the larger
    // the screen, the larger the scaling factor should be. Otherwise,
    // the scaling factor should be smaller, as this better aligns with
    // the visual needs of the human eye.
    const double fix = (lenMm - lenMmStd) * (lenPx / lenPxStd) * a;

    const double scaleFactor = (lenPx / lenMm) / (lenPxStd / lenMmStd) + fix;

    // Ensure step is within 0.25
    return std::round(scaleFactor * 4) / 4.0;
}

qreal Output::preferredScaleFactor(const QSize &pixelSize) const
{
    auto *native = output();
    if (!native)
        return 1.0;

    auto o = native->handle();
    return calcPreferredScale(pixelSize.width(), pixelSize.height(), o->phys_width, o->phys_height);
}

void Output::applyGeometry(const QSize &modePixels, WOutput::Transform transform, qreal scale)
{
    if (!modePixels.isValid() || modePixels.isEmpty() || !std::isfinite(scale) || scale <= 0.0)
        return;

    QSize logical = modePixels;
    if (int(transform) % 2 != 0)
        logical.transpose();

    const QSizeF itemSize(logical.width() / scale, logical.height() / scale);
    const QSizeF previousItemSize = m_item ? m_item->size() : QSizeF();
    if (m_item) {
        m_item->setWidth(itemSize.width());
        m_item->setHeight(itemSize.height());
    }
    if (m_outputViewport) {
        m_outputViewport->setWidth(modePixels.width() / scale);
        m_outputViewport->setHeight(modePixels.height() / scale);
    }

    // Record what is applied now. Whether that also moved the work area the
    // restore rects are expressed in is decided by the next arrange, which
    // compares this mapping with the one it last arranged for (see
    // Placement::shouldMigrateRestoreRects()): a mode or transform change rescales
    // the rects with the area, a scale-only change keeps the logical layout (window
    // sizes stay, as in kwin), and an output moved in the layout keeps both.
    const bool mappingChanged = modePixels != m_lastAppliedModePixels
        || transform != m_lastAppliedTransform;
    m_lastAppliedModePixels = modePixels;
    m_lastAppliedTransform = transform;

    // The item resize is the only thing that queues that arrange, so when the
    // mapping changed without resizing the item (e.g. a 180 degree flip, or another
    // mode with the same logical size) there is nothing to migrate and nothing will
    // ever pick the change up: record it as arranged right away. A repeated call
    // with an unchanged mapping must not do this -- it would cancel the migration of
    // a change whose arrange has not run yet.
    if (mappingChanged && (!m_item || m_item->size() == previousItemSize)) {
        m_arrangedModePixels = modePixels;
        m_arrangedTransform = transform;
    }
}

bool Output::setTransform(WOutput::Transform transform)
{
    auto *handle = output() ? output()->handle() : nullptr;
    if (!handle || handle->width <= 0 || handle->height <= 0)
        return false;

    auto extra = extraState();
    if (!extra)
        extra = WOutputHelper::ExtraState();
    wlr_output_state_set_transform(extra.get(),
                                   static_cast<wl_output_transform>(transform));
    if (!setExtraState(extra))
        return false;

    // The rotation animation owns the viewport rotation, so only the geometry
    // is resynced here.
    applyPendingGeometry(false);
    return true;
}

void Output::setViewportRotation(WOutput::Transform transform)
{
    if (!m_outputViewport)
        return;

    // Same mapping as the rotation animation in SourceOutput.qml.
    int angle = 0;
    switch (transform) {
    case WOutput::Transform::R90:
        angle = 90;
        break;
    case WOutput::Transform::R180:
        angle = 180;
        break;
    case WOutput::Transform::R270:
        angle = -90;
        break;
    default:
        break;
    }
    m_outputViewport->setRotation(angle);
}

QJSValue Output::rotationOutputHandler() const
{
    return m_rotationOutputHandler;
}

void Output::setRotationOutputHandler(const QJSValue &handler)
{
    if (m_rotationOutputHandler.equals(handler))
        return;
    m_rotationOutputHandler = handler;
    Q_EMIT rotationOutputHandlerChanged();
}

void Output::rotationOutput(WOutput::Transform transform)
{
    if (m_rotationOutputHandler.isCallable()) {
        QJSValueList args;
        args << QJSValue(static_cast<int>(transform));
        m_rotationOutputHandler.call(args);
        return;
    }

    setViewportRotation(transform);
    setTransform(transform);
}

void Output::applyPendingGeometry(bool rotateViewport)
{
    auto *native = output();
    if (!native)
        return;

    auto *handle = native->handle();
    QSize mode = handle->current_mode
        ? QSize(handle->current_mode->width, handle->current_mode->height)
        : QSize(handle->width, handle->height);
    auto transform = native->orientation();
    qreal scale = native->scale();

    // A staged mode/transform/scale is not committed yet, but the QML item and
    // viewport must already match it, otherwise the frame that commits the new
    // state draws at the old size.
    if (auto extra = extraState()) {
        if (extra->committed & WLR_OUTPUT_STATE_MODE) {
            if (extra->mode_type == WLR_OUTPUT_STATE_MODE_FIXED && extra->mode) {
                mode = QSize(extra->mode->width, extra->mode->height);
            } else if (extra->mode_type == WLR_OUTPUT_STATE_MODE_CUSTOM) {
                mode = QSize(extra->custom_mode.width, extra->custom_mode.height);
            }
        }
        if (extra->committed & WLR_OUTPUT_STATE_TRANSFORM)
            transform = static_cast<WOutput::Transform>(extra->transform);
        if (extra->committed & WLR_OUTPUT_STATE_SCALE)
            scale = extra->scale;
    }

    applyGeometry(mode, transform, scale);
    if (rotateViewport)
        setViewportRotation(transform);
}

bool Output::setExtraState(WOutputHelper::ExtraState state)
{
    auto *window = m_outputViewport ? m_outputViewport->outputRenderWindow() : nullptr;
    auto *helper = window ? window->getOutputHelper(m_outputViewport) : nullptr;
    if (!helper || !helper->setExtraState(state))
        return false;
    if (auto *woutput = output())
        woutput->scheduleFrame();
    return true;
}

WOutputHelper::ExtraState Output::extraState() const
{
    auto *window = m_outputViewport ? m_outputViewport->outputRenderWindow() : nullptr;
    auto *helper = window ? window->getOutputHelper(m_outputViewport) : nullptr;
    if (!helper)
        return {};
    return helper->extraState();
}

bool Output::isActive() const
{
    return output() && m_active;
}

bool Output::isEnabled() const
{
    auto *native = output();
    return native && native->isEnabled();
}

bool Output::isLit() const
{
    return isEnabled() && m_frameCommitted;
}

void Output::onBufferCommitted()
{
    if (!isEnabled())
        return;

    m_frameCommitted = true;
    if (auto *native = output())
        native->setProperty("_FrameCommitted", true);
    disconnect(m_bufferCommittedConnection);
    m_bufferCommittedConnection = {};
}

void Output::onEnabledChanged()
{
    // Any enabled-flag commit starts a new lit cycle. wlroots attaches an empty
    // buffer to the commit that enables an output, which also raises
    // bufferCommitted(), but no real frame has been shown yet.
    m_frameCommitted = false;
    if (auto *native = output()) {
        native->setProperty("_FrameCommitted", false);
        if (!m_bufferCommittedConnection) {
            m_bufferCommittedConnection = connect(native, &WOutput::bufferCommitted,
                                                  this, &Output::onBufferCommitted);
        }
    }
}

void Output::setActive(bool active)
{
    if (m_active == active)
        return;

    m_active = active;
    Q_EMIT activeChanged();
}

void Output::activate()
{
    // Nothing left to enable once the native output is gone.
    auto *native = output();
    if (!native)
        return;

    // Enable on default
    auto wlrOutput = native->handle();
    WOutputStateGuard newState;
    // Don't care for WOutput::isEnabled, must do WOutput::commit here,
    // In order to ensure trigger wlr_output frame signal, WOutputRenderWindow
    // needs this signal to render next frame. Because the frame signal
    // may be emitted before WOutputRenderWindow::attach, if no commit here,
    // WOutputRenderWindow will ignore this output on render.
    // _Enabled records that treeland has driven this WOutput at least once: it
    // lives on the WOutput, not on this wrapper, so it survives a mirror/extension
    // rebuild. It is deliberately not isActive(): a replacement wrapper starts out
    // active when the WOutput is already lit, yet its fresh viewport still needs
    // this commit to get attached.
    const bool cachedEnabled = native->property("_Enabled").toBool();
    const bool outputEnabled = wlrOutput->enabled;
    if (!cachedEnabled || !outputEnabled) {
        if (!wlrOutput->current_mode) {
            auto mode = wlr_output_preferred_mode(wlrOutput);
            if (mode) {
                wlr_output_state_set_mode(newState.get(), mode);

                // TODO: read user config
                wlr_output_state_set_scale(newState.get(), preferredScaleFactor({ mode->width, mode->height }));
            }
        } else {
            // TODO: read user config
            wlr_output_state_set_scale(newState.get(), preferredScaleFactor(native->size()));
        }
        wlr_output_state_set_enabled(newState.get(), true);
        const bool commitOk = wlr_output_commit_state(wlrOutput, newState.get());
        if (!commitOk) {
            qCCritical(lcTlCore, "commit failed on output %s", wlrOutput->name);
            return;
        }
        applyPendingGeometry();
        native->setProperty("_Enabled", true);
        qCInfo(lcTlOutput) << "Enabled output" << wlrOutput->name
                           << "cached:" << cachedEnabled
                           << "was enabled:" << outputEnabled;
    }

    // Recorded last, so a failed commit leaves the output out of the desktop
    // instead of claiming a state the hardware never reached.
    setActive(true);
}

void Output::deactivate()
{
    auto *native = output();
    if (!native) {
        setActive(false);
        return;
    }

    // Mirror image of activate(): the panel goes off before the output leaves the
    // desktop, so a failed commit never leaves a lit screen that the compositor
    // treats as absent. It also keeps the documented invariant true on failure:
    // !isActive() implies !isEnabled().
    if (native->isEnabled()) {
        WOutputStateGuard newState;
        wlr_output_state_set_enabled(newState.get(), false);
        if (!wlr_output_commit_state(native->handle(), newState.get())) {
            qCWarning(lcTlOutput) << "Failed to disable output" << native->name()
                                  << "- keeping it in the desktop";
            return;
        }
    }

    setActive(false);
}

bool Output::setPoweredOn(bool on)
{
    auto *native = output();
    if (!native)
        return false;

    if (native->isEnabled() == on)
        return true;

    WOutputStateGuard state;
    wlr_output_state_set_enabled(state.get(), on);
    if (!wlr_output_commit_state(native->handle(), state.get())) {
        qCWarning(lcTlOutput) << "Failed to power" << (on ? "on" : "off")
                              << "output" << native->name();
        return false;
    }

    // wlroots marks an enabled output as not needing a frame, so a power-on
    // commit alone would leave the screen dark until something else dirties
    // the scene. Request a frame so the output renders and becomes lit again.
    if (on)
        native->scheduleFrame();

    qCInfo(lcTlOutput) << "Powered" << (on ? "on" : "off") << "output" << native->name();
    return true;
}

void Output::updateOutputHardwareLayers()
{
    if (m_invalidated || !m_proxy || !m_proxy->screenViewport() || !m_outputViewport)
        return;

    WOutputViewport *viewportPrimary = m_proxy->screenViewport();
    std::pair<WOutputViewport *, QQuickItem *> copyOutput = getOutputItemProperty();
    const auto layers = viewportPrimary->hardwareLayers();
    for (auto layer : layers) {
        if (m_hardwareLayersOfSourceOutput.removeOne(layer))
            continue;
        WaylandServer::instance()->window()->attach(layer,
                                             copyOutput.first,
                                             viewportPrimary,
                                             copyOutput.second);
    }
    for (auto oldLayer : std::as_const(m_hardwareLayersOfSourceOutput)) {
        WaylandServer::instance()->window()->detach(oldLayer, copyOutput.first);
    }
    m_hardwareLayersOfSourceOutput = layers;
}

void Output::addSurface(SurfaceWrapper *surface)
{
    Q_ASSERT(!hasSurface(surface));
    SurfaceListModel::addSurface(surface);
    if (auto *desktop = surface->desktop())
        desktop->outputs()->outputState(this)->addSurface(surface);

    if (surface->type() == SurfaceWrapper::Type::Layer) {
        auto layer = qobject_cast<WLayerSurface *>(surface->shellSurface());
        QObject::connect(layer, &WLayerSurface::layerPropertiesChanged,
                           this,
                           &Output::arrangeLayerSurfaces);

        arrangeLayerSurfaces();
    } else {
        connect(surface, &SurfaceWrapper::widthChanged, this, &Output::handleSurfaceSizeChanged);
        connect(surface, &SurfaceWrapper::heightChanged, this, &Output::handleSurfaceSizeChanged);
        connect(surface,
                &SurfaceWrapper::hasInitializeContainerChanged,
                this,
                &Output::handleSurfaceContainerReady);
        layoutSurface(surface, ArrangeReason::InitialPlacement);

        if (surface->type() == SurfaceWrapper::Type::XdgPopup) {
            auto xdgPopupSurfaceItem = qobject_cast<WXdgPopupSurfaceItem *>(surface->surfaceItem());
            connect(xdgPopupSurfaceItem, &WXdgPopupSurfaceItem::implicitPositionChanged, this, [surface, this] {
                // Reposition should ignore positionAutomatic
                arrangePopupSurface(surface);
            });
            if (auto *xdgPopup = qobject_cast<WXdgPopupSurface *>(surface->shellSurface())) {
                connect(xdgPopup, &WXdgPopupSurface::reposition, this, [surface, this] {
                    unconstrainPopupSurface(surface);
                });
                if (auto *wSurface = xdgPopup->surface()) {
                    connect(wSurface, &WSurface::commit, this, [surface, xdgPopup, this] {
                        if (xdgPopup->isInitialCommit())
                            unconstrainPopupSurface(surface);
                    });
                }
            }
        } else if (surface->type() == SurfaceWrapper::Type::InputPopup) {
            auto inputPopupSurfaceItem = qobject_cast<WInputPopupSurfaceItem *>(surface->surfaceItem());
            connect(inputPopupSurfaceItem, &WInputPopupSurfaceItem::referenceRectChanged, this, [surface, this] {
                // Reposition should ignore positionAutomatic
                arrangePopupSurface(surface);
            });
        }
    }
}

void Output::removeSurface(SurfaceWrapper *surface)
{
    clearPopupCache(surface);
    m_initialPlacementDone.remove(surface);
    Q_ASSERT(hasSurface(surface));
    SurfaceListModel::removeSurface(surface);
    if (auto *desktop = surface->desktop())
        desktop->outputs()->outputState(this)->removeSurface(surface);
    surface->disconnect(this);

    if (auto *item = surface->surfaceItem())
        item->disconnect(this);
    if (auto *shell = surface->shellSurface()) {
        shell->disconnect(this);
        if (auto *wSurface = shell->surface())
            wSurface->disconnect(this);
    }

    if (surface->type() == SurfaceWrapper::Type::Layer) {
        arrangeLayerSurfaces();
    }
}

WOutput *Output::output() const
{
    // The only validity test: a wrapper that was invalidated and a wrapper whose
    // WOutput is already gone both report null, so callers just null-check this.
    if (m_invalidated || !m_item)
        return nullptr;
    return m_item->output();
}

void Output::invalidate()
{
    if (m_invalidated)
        return;

    // Report output() as gone before detaching, so the ownsOutputChanged handlers
    // cannot hand a surface back to this wrapper.
    m_invalidated = true;

    // OutputManager::outputRemoved() only re-homes the surfaces of the current
    // workspace and only while another output is left; everything else would keep
    // ownsOutput() pointing at freed memory and crash on the next
    // updateSurfaceOutputs().
    const auto owned = surfaces(); // copy: setOwnsOutput() mutates this list
    for (auto *surface : owned)
        surface->setOwnsOutput(nullptr);

    // Mirror outputs reuse the source output's hardware layers. Detach them
    // before invalidating the viewport (while its OutputHelper is still
    // attached) so the output schedules a frame and clears stale plane state.
    if (m_type == Type::Mirror && m_outputViewport && !m_hardwareLayersOfSourceOutput.isEmpty()) {
        if (auto *window = m_outputViewport->outputRenderWindow()) {
            for (auto *layer : std::as_const(m_hardwareLayersOfSourceOutput)) {
                window->detach(layer, m_outputViewport);
            }
        }
        m_hardwareLayersOfSourceOutput.clear();
    }

    if (m_outputViewport)
        m_outputViewport->invalidate();
}

WOutputItem *Output::outputItem() const
{
    return m_item;
}

Output *Output::proxyOutput() const
{
    return m_proxy;
}

void Output::arrangeLayerSurfaces()
{
    const auto previous = m_exclusiveZone;
    auto *server = WaylandServer::instance();
    // Each logical output computes its own layout, including inactive users.
    // This physical output only publishes the active user's available area.
    for (auto *desktop : server->desktopEnvironments())
        desktop->outputs()->outputState(this)->arrangeLayerSurfaces();
    auto *active = server->desktop();
    m_exclusiveZone = active ? active->outputs()->outputState(this)->exclusiveZone()
                            : compositorExclusiveZone();
    // The exclusive-zone pass runs before the migration pass of the same arrange
    // (arrangeAllSurfaces()), and a window moved here would have to be mapped out
    // of the old work area first, so this pass only observes while the work area
    // change is still pending; the helper answers the same for both passes.
    arrangeNonLayerSurfaces(ArrangeReason::ExclusiveZoneChanged,
                            outputGeometryChangedSinceLastArrange());
    if (previous != m_exclusiveZone)
        Q_EMIT exclusiveZoneChanged();
}

void Output::layoutSurface(SurfaceWrapper *surface, ArrangeReason reason)
{
    // A window is placed once: when its container becomes ready or when it
    // receives its first non-empty geometry (windows are created 0x0).
    // Later container-ready or size changes only clamp the position -- they are
    // not initial placements, and re-running the placement makes a resizing
    // window (e.g. an animated dialog) jump on every frame.
    if (!surface->hasInitializeContainer())
        return;
    if (!m_initialPlacementDone.contains(surface) && !surface->normalGeometry().isEmpty()) {
        m_initialPlacementDone.insert(surface);
        reason = ArrangeReason::InitialPlacement;
    } else {
        // Still hand an empty geometry to arrangeNonLayerSurface(): a window may
        // request maximize/fullscreen before its first commit, and its state
        // rect is only set there (an empty geometry is never a placement).
        reason = ArrangeReason::SurfaceGeometryChanged;
    }
    // A pending work-area change has to be observed, not acted on: recording the
    // current area here would hide the old area the arrange that queued this change
    // still has to migrate the restore rect from (a client may commit new geometry
    // in the window between the output resize and that arrange).
    arrangeNonLayerSurface(surface, reason, outputGeometryChangedSinceLastArrange());
}

void Output::handleSurfaceSizeChanged()
{
    if (auto surface = qobject_cast<SurfaceWrapper *>(sender()))
        layoutSurface(surface, ArrangeReason::SurfaceGeometryChanged);
}

void Output::handleSurfaceContainerReady()
{
    if (auto surface = qobject_cast<SurfaceWrapper *>(sender()))
        layoutSurface(surface, ArrangeReason::InitialPlacement);
}

void Output::arrangeNonLayerSurface(SurfaceWrapper *surface,
                                    ArrangeReason reason,
                                    bool outputGeometryChanged)
{
    Q_ASSERT(surface->type() != SurfaceWrapper::Type::Layer);
    if (surface->isIMCandidatePanel())
        return;
    // Output::addSurface() hooks width/height/hasInitializeContainer straight to
    // the placement path, bypassing the arrangeNonLayerSurfaces() filter. A lock surface
    // must cover the whole output: arranging it would shrink it to validGeometry()
    // (exclusive zone removed) and center it, i.e. the maximized rect.
    if (surface->type() == SurfaceWrapper::Type::LockScreen)
        return;

    const auto fullGeometry = surface->desktop()
        ? surface->desktop()->outputs()->outputState(this)->geometry() : geometry();
    surface->setFullscreenGeometry(fullGeometry);
    const auto validGeo = validGeometryForSurface(surface);
    surface->setMaximizedGeometry(validGeo);
    if (surface->tileMode() != SurfaceWrapper::TileMode::None) {
        const auto tileGeo = tileGeometry(surface->tileMode(), surface);
        if (tileGeo.isValid())
            surface->setTilingGeometry(tileGeo);
    }

    // An override-redirect X11 surface (menu, tooltip, dropdown, DND icon ...) is
    // positioned by its client alone. X11 gives the compositor neither a
    // ConfigureRequest nor a WM role for it, so placing, clamping or migrating it
    // here moves a window that was never handed to the compositor for management;
    // and since a compositor-driven move is synchronised back to X, the window
    // really jumps (on a scaled output by position * scale, because the initial
    // request was recorded before the size ratio was known). Only the one-shot
    // initial request is applied here, verbatim, and every later client move is
    // tracked by WXWaylandSurfaceItem::implicitPositionChanged().
    if (surface->isXWaylandBypassManager()) {
        if (const auto pos = surface->takeClientRequstPos())
            surface->moveNormalGeometryInOutput(*pos);
        return;
    }

    // A mode or transform change maps the content into a different work area, so
    // the restore rect has to move together with the area it was laid out in; a
    // scale-only change (which keeps the logical layout, as in kwin), a panel
    // change and a desktop switch only re-clamp it. A geometry change runs this
    // function several times (arrangeLayerSurfaces() arranges the exclusive-zone
    // pass first, and a client may commit in between), so only the pass that owns
    // the change migrates; the other passes call moveToArea() as well and get
    // std::nullopt back, because it compares the area recorded with the rect.
    // Maximized/fullscreen/tiled windows only get their hidden restore rect
    // migrated here; their visible geometry was just recomputed from validGeo by
    // setMaximizedGeometry() above.
    const bool migratingPass = reason == ArrangeReason::OutputGeometryChanged;
    // The area the restore rect was arranged for, captured before this pass records
    // the current one. It is also the only signal for "the work area really moved
    // for this surface": outputGeometryChanged covers the output item rect, but a
    // scale change keeps the mode and transform (so it is false) while the work
    // area shrinks, and a debug-bar/desktop change can run an arrange with an
    // unchanged area.
    const QRectF previousArea = surface->normalGeometryArea();
    std::optional<QRectF> migratedRect = std::nullopt;
    if (outputGeometryChanged && migratingPass) {
        migratedRect = surface->moveToArea(validGeo);
        if (migratedRect) {
            qCDebug(lcTlOutput) << "Migrated restore rect of" << surface->appId() << "into"
                                << validGeo << ":" << *migratedRect;
        }
    }

    QRectF normalGeo = surface->normalGeometry();

    // moveToArea() only asks the client for the migrated size, so the wrapper
    // still reports the old one. Clamp with the size the window is going to have,
    // otherwise the position computed here is thrown away by the next arrange.
    const QSizeF clampSize =
        (migratedRect && surface->isNormal()) ? migratedRect->size() : normalGeo.size();

    // While a work-area change is pending, every pass but the migration pass itself
    // only observes: the exclusive-zone pass of this arrange runs before it, and so
    // does a surface that commits in the window between the output change and this
    // arrange. Whatever they moved would have to be mapped out of the old area
    // first, so the migration pass has to see the untouched rects.
    const bool preMigrationPass = outputGeometryChanged && !migratingPass;

    // Everything below arranges this surface inside validGeo, so from here on the
    // restore rect belongs to this work area. Recording it on the way out (and not
    // in setNormalGeometry()) keeps geometryChange() free of output lookups, and the
    // pre-migration pass must not record it: that would hide the area the migration
    // pass still has to map from.
    //
    // The branches below either clamp the rect, which leaves the recorded area
    // correct (that is why the non-automatic branch clamps on OutputGeometryChanged
    // even when nothing was migrated), or place it, which expresses the rect in
    // validGeo by itself. A placing branch has to call adopt(): the pass that owns
    // the pending change runs after this one and would otherwise map a rect that no
    // longer lives in the old area, moving the window a second time. A branch that
    // hands the rect to another output calls discard(), so this output does not keep
    // claiming an area for a rect that is not in it.
    struct AreaRecord
    {
        SurfaceWrapper *surface;
        QRectF area;
        bool enabled;

        void adopt()
        {
            enabled = true;
        }

        void discard()
        {
            enabled = false;
        }

        ~AreaRecord()
        {
            if (enabled)
                surface->setNormalGeometryArea(area);
        }
    } areaRecord{ surface, validGeo, !preMigrationPass };

    if (surface->positionAutomatic()) {
        if (normalGeo.isEmpty())
            return;

        // NOTE: Xwayland popups don't have parents
        SurfaceWrapper *parentSurfaceWrapper = surface->parentSurface();

        if (parentSurfaceWrapper) {
            if (surface->type() == SurfaceWrapper::Type::XdgPopup
                || surface->type() == SurfaceWrapper::Type::InputPopup) {
                // Popups are placed relative to their parent and are never
                // migrated (see the type switch in SurfaceWrapper::moveToArea()).
                areaRecord.discard();
                arrangePopupSurface(surface);
                return;
            }
            QPointF dPos{ (parentSurfaceWrapper->width() - surface->width()) / 2,
                          (parentSurfaceWrapper->height() - surface->height()) / 2 };
            QPointF topLeft;
            topLeft.setX(parentSurfaceWrapper->x() + dPos.x());
            topLeft.setY(parentSurfaceWrapper->y() + dPos.y());
            if (parentSurfaceWrapper->ownsOutput() != this) {
                // Parent is on a different output: follow it without clamping
                // to this output's validGeo. The rect is expressed in that output's
                // work area from now on, so this one must not record it as its own:
                // a later change of this output would map it from an area it never
                // was expressed in.
                areaRecord.discard();
                surface->moveNormalGeometryInOutput(topLeft);
            } else {
                // Parent and child share this output: apply the titlebar clamp
                // so near-edge dialogs remain accessible.
                moveSurfaceWithTitlebarClamp(surface, topLeft);
            }
        } else {
            if (reason != ArrangeReason::InitialPlacement) {
                if (!preMigrationPass) {
                    auto constrained =
                        Placement::boundedTopLeft(normalGeo.topLeft(), clampSize, validGeo);
                    if (constrained != normalGeo.topLeft())
                        moveSurfaceWithTitlebarClamp(surface, constrained, clampSize);
                }
            } else if (surface->isNormal()) {
                // Only a normal window gets placed: a maximized, fullscreen or
                // tiled one takes its visible geometry from setMaximizedGeometry()
                // above and keeps its restore rect hidden. Placing it anyway would
                // run moveNormalGeometryInOutput() (the tail of placeSmartCascaded())
                // before that early-returns on the non-normal state, i.e. it would
                // rewrite the restore rect -- and this pass runs again whenever a
                // surface is added, including the re-add that
                // RootSurfaceContainer::moveSurfacesToOutput() causes, so it would
                // undo the rect the migration just wrote.
                // placementSize() reports the surface item's real size while the
                // wrapper geometry still lags one commit behind the client (at the
                // first placement normalGeometry() can be titlebar-high, e.g.
                // 700x40 for a client that already committed 700x500). Sizing the
                // placement from the stale geometry makes the cascade (and the
                // centering) pretend the window is titlebar-high; the clamp that
                // runs when the real geometry lands then pins the window to the
                // bottom edge, which is how a cascade degenerates into a purely
                // horizontal stagger.
                const QSizeF placementSize = surface->placementSize();
                // Clamp each dimension on its own: a surface that only overflows
                // vertically (e.g. a half-screen tiled terminal whose height still
                // asks for the full output) must keep its requested width.
                const QSizeF clampedSize = placementSize.boundedTo(validGeo.size());
                if (clampedSize != placementSize)
                    surface->resize(clampedSize);
                // surface->resize() only sends the client a new configure; for a
                // Wayland client the actual geometryChanged() doesn't land until
                // its next commit (if it ever shrinks at all). Feed clampedSize
                // into placement explicitly instead of relying on that async
                // round-trip, otherwise this very first placement still centers
                // the pre-clamp, oversized rect and part of it renders off-screen.
                if (surface->type() == SurfaceWrapper::Type::XdgToplevel
                    || surface->type() == SurfaceWrapper::Type::SplashScreen) {
                    placeSmartCascaded(surface, clampedSize);
                } else {
                    placeCentered(surface, clampedSize);
                }
                // Both placements compute the position in validGeo, so the rect is
                // expressed in the current area even when this is the pre-migration
                // pass of a pending change.
                areaRecord.adopt();
            }
        }
    } else {
        // The restore rect, if any, was migrated above; a non-automatic window
        // has no placement to re-run, only its one-shot hints and the titlebar
        // clamp below.
        if (reason == ArrangeReason::OutputGeometryChanged && previousArea != validGeo
            && !normalGeo.isEmpty()) {
            // The work area moved under a window whose position is not automatic.
            // Either the restore rect was migrated above -- then it fits the new area
            // again, so this clamp only has to pull back a window that was left
            // hanging off the old area's edge -- or it could not be migrated: a scale
            // change keeps the logical layout, so window sizes have to stay and
            // shouldMigrateRestoreRects() says no. The client owns the position, not
            // the extent: without this clamp the window would sit outside the new work
            // area for good, because validGeo was just recorded as its area, so no
            // later pass has a migration left to do. Gated on the area change rather
            // than on the pass alone so that an arrange which leaves the area
            // untouched (desktop switch) does not pull a deliberately half-off-screen
            // window back in, and on a non-empty geometry because bounding an unplaced
            // rect would move the surface item to the work area's corner: the client
            // has not committed a size yet, so this output has nothing to clamp.
            const auto constrained =
                Placement::boundedTopLeft(normalGeo.topLeft(), clampSize, validGeo);
            if (constrained != normalGeo.topLeft())
                moveSurfaceWithTitlebarClamp(surface, constrained, clampSize);
        } else if (surface->clientRequstPos()) {
            // (0,0) is a valid fixed position, so presence of a position request
            // is tracked explicitly, not via QPoint::isNull().
            //
            // Placement hints are one-shot (see ShellHandler's dde-shell
            // handling), so the request is consumed here. Leaving it set would
            // re-run placeClientRequstPos() for every arrange reason -- a panel
            // resize (ExclusiveZoneChanged) is enough -- snapping a window the
            // user has since dragged elsewhere back to its initial position.
            //
            // Consume it only once there is a size to place with: the first
            // arrange can still see an empty normalGeometry() and a surface item
            // that has not been sized yet (the container becomes ready before the
            // client's first commit), and clearing the request then would lose
            // the hint for good -- nothing re-places a surface whose position is
            // not automatic (see the comment at the end of this function).
            if (!surface->placementSize().isEmpty()) {
                if (const auto pos = surface->takeClientRequstPos()) {
                    placeClientRequstPos(surface, *pos);
                    // Both the size clamp and the position use the current validGeo.
                    areaRecord.adopt();
                }
            }
        } else if (surface->autoPlaceCursorOffset().has_value()
                   && reason == ArrangeReason::InitialPlacement) {
            // Cursor placement is compositor-driven and only affects the
            // initial layout (per dde-shell-v2 semantics).
            placeUnderCursor(surface);
            areaRecord.adopt();
        } else if (reason == ArrangeReason::LayerSurfaceRemoved
                   || reason == ArrangeReason::ExclusiveZoneChanged
                   || (reason == ArrangeReason::SurfaceGeometryChanged
                       && surface->autoPlaceCursorOffset().has_value())) {
            // A layer surface changed the work area (a panel was added, removed or
            // resized), or a compositor-placed (cursor-hinted) window was resized:
            // keep a window that used to fit the old work area inside the new one,
            // and for a window already hanging off it only run recoverVisibility()
            // so it is not pulled back in unless the panel swallows its reachable
            // extent or covers its titlebar.
            if (!preMigrationPass) {
                if (previousArea != validGeo && !normalGeo.isEmpty()) {
                    const QRectF clampRect(normalGeo.topLeft(), clampSize);
                    if (previousArea.isEmpty() || previousArea.contains(clampRect)) {
                        const auto constrained =
                            Placement::boundedTopLeft(normalGeo.topLeft(), clampSize, validGeo);
                        moveSurfaceWithTitlebarClamp(surface, constrained, clampSize);
                    } else if (auto *root = WaylandServer::instance()->rootSurfaceContainer()) {
                        root->ensureSurfaceNormalPositionValid(surface);
                    }
                } else {
                    moveSurfaceWithTitlebarClamp(surface, normalGeo.topLeft(), clampSize);
                }
            }
        }
        // Reaching this point means the surface is non-automatic and no
        // placement hint is left to apply: its client geometry is
        // authoritative and is kept as-is. Only the passes above (an applied
        // position hint, the cursor hint, or a changed work area) move it.
    }
}

namespace {
// Get the popup position (dPos) in the parent surface's coordinate space.
// Both popup kinds report surface coordinates: implicitPosition comes from
// wlr_xdg_popup_get_position(), and cursorRect is the IME client's raw surface
// rect. calculateBasePosition() maps that space onto the parent wrapper.
std::optional<QPointF> popupDPos(SurfaceWrapper *surface)
{
    using Type = SurfaceWrapper::Type;
    if (surface->type() == Type::XdgPopup) {
        auto *item = qobject_cast<WXdgPopupSurfaceItem *>(surface->surfaceItem());
        if (item)
            return item->implicitPosition();
    }

    if (surface->type() == Type::InputPopup) {
        auto *shell = qobject_cast<WInputPopupSurface *>(surface->shellSurface());
        if (shell)
            return shell->cursorRect().bottomLeft();
    }

    qCWarning(lcTlOutput) << " Invalid popup surface type:" << surface->type();
    return std::nullopt;
}
} // namespace

std::optional<QPointF> Output::calculateBasePosition(SurfaceWrapper *surface, const QPointF &dPos) const
{
    auto parent = surface->parentSurface();
    if (!parent || !parent->surfaceItem()) {
        qCWarning(lcTlOutput) << " Invalid parent surface or surface item!";
        return std::nullopt;
    }

    // dPos is expressed in the parent's surface coordinates: xdg-shell positions
    // a popup relative to the parent's window geometry, and wlr reports it with
    // the popup's own window geometry offset subtracted, so dPos carries both
    // the parent's CSD margins and the popup's. The wrapper is positioned at
    // its own item origin; mapFromSurface() folds in the content geometry
    // offset (CSD margins) and paddings (SSD titlebar) to land the anchor on
    // the parent's content area, and the popup's own offsets are cancelled
    // below so the wrapper lands on the anchor the client requested.
    const QPointF parentContentPos = parent->mapFromSurface(dPos);

    QPointF ownContentOffset;
    if (auto *shell = surface->shellSurface())
        ownContentOffset = QPointF(shell->getContentGeometry().topLeft());
    if (auto *item = surface->surfaceItem())
        ownContentOffset -= QPointF(item->leftPadding(), item->topPadding());

    return QPointF(parent->x() + parentContentPos.x() + ownContentOffset.x(),
                   parent->y() + parentContentPos.y() + ownContentOffset.y());
}

void Output::unconstrainPopupSurface(SurfaceWrapper *surface)
{
    auto *xdgPopup = qobject_cast<WXdgPopupSurface *>(surface->shellSurface());
    if (!xdgPopup || !xdgPopup->isInitialized())
        return;

    // Walk up the popup chain to its non-popup root (Layer or XdgToplevel).
    SurfaceWrapper *root = surface->parentSurface();
    while (root && root->type() == SurfaceWrapper::Type::XdgPopup)
        root = root->parentSurface();
    if (!root) {
        qCWarning(lcTlOutput) << "Skip unconstraining popup: missing root surface"
                              << "surface=" << surface;
        return;
    }

    auto *rootContainer = WaylandServer::instance()->rootSurfaceContainer();
    Output *targetOutput = rootContainer ? rootContainer->outputForPopup(surface) : nullptr;
    if (!targetOutput)
        targetOutput = this;
    if (targetOutput->geometry().isEmpty())
        return;

    // Convert the output rect into coordinates relative to the root surface.
    const QPointF rootOrigin = root->position() + root->mapFromSurface(QPointF(0, 0));
    const QRectF localOutput = targetOutput->geometry().translated(-rootOrigin);
    xdgPopup->unconstrainFromBox(localOutput.toRect());

    // Keep ownsOutput in sync when a cross-output reposition moves the popup
    // onto another output so wl_surface.enter / scale match its actual output.
    if (targetOutput != this && surface->ownsOutput() == this)
        surface->setOwnsOutput(targetOutput);
}

void Output::adjustToOutputBounds(QPointF &pos, const QRectF &normalGeo, const QRectF &outputRect) const
{
    if (pos.x() + normalGeo.width() > outputRect.right() - POPUP_EDGE_MARGIN) {
        pos.setX(outputRect.right() - normalGeo.width() - POPUP_EDGE_MARGIN);
    }
    if (pos.x() < outputRect.left() + POPUP_EDGE_MARGIN) {
        pos.setX(outputRect.left() + POPUP_EDGE_MARGIN);
    }

    if (pos.y() + normalGeo.height() > outputRect.bottom() - POPUP_EDGE_MARGIN) {
        pos.setY(outputRect.bottom() - normalGeo.height() - POPUP_EDGE_MARGIN);
    }
    if (pos.y() < outputRect.top() + POPUP_EDGE_MARGIN) {
        pos.setY(outputRect.top() + POPUP_EDGE_MARGIN);
    }
}

void Output::handleLayerShellPopup(SurfaceWrapper *surface, const QRectF &normalGeo)
{
    if (!surface->parentSurface() || !surface->parentSurface()->ownsOutput()) {
        qCWarning(lcTlOutput) << " Invalid LayerShell parent surface!";
        return;
    }

    auto dPos = popupDPos(surface);
    if (!dPos.has_value())
        return;

    auto basePos = calculateBasePosition(surface, dPos.value());
    if (!basePos.has_value())
        return;

    QPointF pos = basePos.value();
    if (surface->type() != SurfaceWrapper::Type::XdgPopup) {
        auto parentOutput = surface->parentSurface()->ownsOutput()->outputItem();
        QRectF outputRect(parentOutput->position(), parentOutput->size());
        adjustToOutputBounds(pos, normalGeo, outputRect);
    }
    surface->moveNormalGeometryInOutput(pos);
}

void Output::handleRegularPopup(SurfaceWrapper *surface, const QRectF &normalGeo, WOutputItem *targetOutput)
{
    if (normalGeo.isEmpty()) {
        return;
    }

    auto dPos = popupDPos(surface);
    if (!dPos.has_value())
        return;

    auto basePos = calculateBasePosition(surface, dPos.value());
    if (!basePos.has_value())
        return;

    QPointF pos = basePos.value();
    if (surface->type() != SurfaceWrapper::Type::XdgPopup && targetOutput) {
        QRectF outputRect(targetOutput->position(), targetOutput->size());
        if (pos.x() < outputRect.left()) {
            pos.setX(outputRect.left());
        }
        if (pos.x() + normalGeo.width() > outputRect.right()) {
            pos.setX(outputRect.right() - normalGeo.width());
        }

        adjustToOutputBounds(pos, normalGeo, outputRect);
    }

    QRectF newGeo = normalGeo;
    newGeo.moveTopLeft(pos);
    m_positionCache[surface] = qMakePair(pos, newGeo);
    surface->moveNormalGeometryInOutput(pos);
}

void Output::clearPopupCache(SurfaceWrapper *surface)
{
    if (!surface || m_positionCache.isEmpty()) {
        return;
    }

    if (surface->type() == SurfaceWrapper::Type::XdgPopup || surface->isInputPopupLike()) {
        m_positionCache.remove(surface);
    }
}

void Output::arrangePopupSurface(SurfaceWrapper *surface)
{
    SurfaceWrapper *parentSurfaceWrapper = surface->parentSurface();
    if (!parentSurfaceWrapper) {
        //  When an input popup is still alive while its parent text-input client is being torn down,
        //  arrangePopupSurface() can run in a transient state where parentSurface is temporarily unavailable.
        qCWarning(lcTlSurface) << "[popup] skip arrangePopupSurface: missing parent surface"
                                << "surface=" << surface;
        return;
    }

    QRectF normalGeo = surface->normalGeometry();
    if (normalGeo.isEmpty()) {
        return;
    }

    if (parentSurfaceWrapper->type() == SurfaceWrapper::Type::Layer) {
        handleLayerShellPopup(surface, normalGeo);
        return;
    }

    WOutputItem *targetOutput = nullptr;
    if (surface->type() != SurfaceWrapper::Type::XdgPopup) {
        if (surface->isInputPopupLike()) {
            auto *parentOutput = parentSurfaceWrapper->ownsOutput();
            targetOutput = parentOutput ? parentOutput->outputItem() : nullptr;
        }
        if (!targetOutput) {
            qCInfo(lcTlSurface) << "[popup] skip arrangePopupSurface: missing target output"
                                << "surface=" << surface
                                << "parentSurface=" << parentSurfaceWrapper;
            return;
        }
    }

    handleRegularPopup(surface, normalGeo, targetOutput);
}

void Output::arrangeNonLayerSurfaces(ArrangeReason reason, bool outputGeometryChanged)
{
    for (SurfaceWrapper *surface : std::as_const(surfaces())) {
        if (surface->type() == SurfaceWrapper::Type::Layer || surface->isInputPopupLike()
            || !surface->hasInitializeContainer())
            continue;
        arrangeNonLayerSurface(surface, reason, outputGeometryChanged);
    }
}

bool Output::outputGeometryChangedSinceLastArrange() const
{
    if (!m_item)
        return false;

    // A mode or transform change is what moves the content into a different work
    // area; the item geometry alone cannot tell it apart from a scale-only resize,
    // which keeps the logical layout (and therefore every window size) and only
    // needs a re-clamp. A layout move, on the other hand, only shows up in the item
    // geometry. See Placement::shouldMigrateRestoreRects() for the full table.
    return Placement::shouldMigrateRestoreRects(
        m_arrangedItemGeometry,
        geometry(),
        m_arrangedModePixels != m_lastAppliedModePixels
            || m_arrangedTransform != m_lastAppliedTransform);
}

void Output::arrangeAllSurfaces()
{
    // Decided from the applied mapping and the item geometry instead of a flag
    // consumed here: a change that ends up not resizing the item (e.g. a 180 degree
    // flip) never queues an arrange, and a flag left pending by it would turn a
    // later, unrelated arrange into a work-area change. Both the exclusive-zone
    // pass and the main pass below ask the same question and get the same answer.
    const bool outputGeometryChanged = outputGeometryChangedSinceLastArrange();

    arrangeLayerSurfaces();
    arrangeNonLayerSurfaces(ArrangeReason::OutputGeometryChanged, outputGeometryChanged);

    // Snapshot what this arrange laid the surfaces out against; the next call
    // compares against it.
    m_arrangedItemGeometry = geometry();
    m_arrangedModePixels = m_lastAppliedModePixels;
    m_arrangedTransform = m_lastAppliedTransform;
}

SurfaceListModel *Output::minimizedSurfaces() const
{
    auto *desktop = WaylandServer::instance()->desktop();
    return desktop ? desktop->outputs()->outputState(const_cast<Output *>(this))->minimizedSurfaces()
                   : nullptr;
}

QMargins Output::exclusiveZone() const
{
    return m_exclusiveZone;
}

QRectF Output::rect() const
{
    return QRectF(QPointF(0, 0), m_item->size());
}

QRectF Output::geometry() const
{
    return QRectF(m_item->position(), m_item->size());
}

QRectF Output::validRect() const
{
    return rect().marginsRemoved(m_exclusiveZone);
}

WOutputViewport *Output::screenViewport() const
{
    return m_outputViewport;
}

QMargins Output::compositorExclusiveZone() const
{
    // The compositor's optional debug bar is shared infrastructure, not a
    // client's LayerSurface. Reserve it independently of user panels.
    const int top = m_debugMenuBar && m_debugMenuBar->isVisible() ? m_debugMenuBar->height() : 0;
    return QMargins(0, top, 0, 0);
}

QRectF Output::validGeometryForSurface(SurfaceWrapper *surface) const
{
    if (auto *desktop = surface->desktop())
        return desktop->outputs()->outputState(const_cast<Output *>(this))->validGeometry();
    return validGeometry();
}

QRectF Output::validGeometry() const
{
    return geometry().marginsRemoved(m_exclusiveZone);
}

QRectF Output::tileGeometry(SurfaceWrapper::TileMode mode, SurfaceWrapper *surface) const
{
    if (mode == SurfaceWrapper::TileMode::None)
        return QRectF();

    const QRectF area = surface ? validGeometryForSurface(surface) : validGeometry();
    const QSizeF half(area.width() / 2, area.height());
    const QSizeF quad(area.width() / 2, area.height() / 2);
    switch (mode) {
    case SurfaceWrapper::TileMode::Left:
        return QRectF(area.topLeft(), half);
    case SurfaceWrapper::TileMode::Right:
        return QRectF(QPointF(area.left() + area.width() / 2, area.top()), half);
    case SurfaceWrapper::TileMode::Maximize:
        return area;
    case SurfaceWrapper::TileMode::TopLeft:
        return QRectF(area.topLeft(), quad);
    case SurfaceWrapper::TileMode::TopRight:
        return QRectF(QPointF(area.left() + area.width() / 2, area.top()), quad);
    case SurfaceWrapper::TileMode::BottomLeft:
        return QRectF(QPointF(area.left(), area.top() + area.height() / 2), quad);
    case SurfaceWrapper::TileMode::BottomRight:
        return QRectF(QPointF(area.left() + area.width() / 2, area.top() + area.height() / 2), quad);
    case SurfaceWrapper::TileMode::None:
        break;
    }
    return QRectF();
}

// do not use config()->setBrightness or config()->setColorTemperature to set color temperature or brightness
// as doing so will have no effect.
// use Output::setOutputColor instead
OutputConfig *Output::config() const
{
    return m_config;
}

QString Output::uuid() const
{
    return m_config ? m_config->uuid() : QString();
}

void Output::applyOutputColorConfig()
{
    auto *outputConfig = config();
    auto applyConfig = [this, outputConfig] {
        if (config() != outputConfig)
            return;
        auto *native = output();
        if (!native)
            return;
        // Color temperature is implemented with the gamma LUT. When the output
        // has no LUT the value can never be applied, so do not request it:
        // setOutputColor() would report Unsupported and return before the
        // backlight is touched, dropping the brightness restore as well. That
        // leaves the panel at hardware defaults (full backlight, no
        // compensation) after a compositor restart or an output rebuild, even
        // though the brightness is in the persisted config. Restoring the
        // brightness alone is as much as this hardware can honour.
        const bool colorTemperatureSupported =
            wlr_output_get_gamma_size(native->handle()) > 0;
        setOutputColor(outputConfig->brightness(),
                       colorTemperatureSupported
                           ? static_cast<uint32_t>(outputConfig->colorTemperature())
                           : 0);
    };

    if (configurationReady(outputConfig)) {
        applyConfig();
        return;
    }

    connect(outputConfig,
        &OutputConfig::configInitializeSucceed,
        this,
        applyConfig,
        Qt::SingleShotConnection);
    connect(outputConfig,
        &OutputConfig::configInitializeFailed,
        this,
        applyConfig,
        Qt::SingleShotConnection);
}

namespace {
static inline void kelvinToRGB(double kelvin, double &r, double &g, double &b)
{
    kelvin = std::clamp(kelvin, 1000.0, 20000.0) / 100.0;

    if (kelvin <= 66.0) r = 1.0;
    else r = std::clamp(329.698727446 * std::pow(kelvin - 60.0, -0.1332047592) / 255.0, 0.0, 1.0);

    if (kelvin <= 66.0)
        g = std::clamp((99.4708025861 * std::log(kelvin) - 161.1195681661) / 255.0, 0.0, 1.0);
    else
        g = std::clamp(288.1221695283 * std::pow(kelvin - 60.0, -0.0755148492) / 255.0, 0.0, 1.0);

    if (kelvin >= 66.0) b = 1.0;
    else if (kelvin <= 19.0) b = 0.0;
    else b = std::clamp((138.5177312231 * std::log(kelvin - 10.0) - 305.0447927307) / 255.0, 0.0, 1.0);
}

static inline void generateGammaLUT(uint32_t colorTemperature,
                                    qreal brightness,
                                    size_t gammaSize,
                                    QVector<uint16_t> &r,
                                    QVector<uint16_t> &g,
                                    QVector<uint16_t> &b)
{
    if (gammaSize == 0) {
        return;
    }

    double cr, cg, cb;
    kelvinToRGB(static_cast<double>(colorTemperature), cr, cg, cb);
    for (size_t i = 0; i < gammaSize; ++i) {
        double normalized = static_cast<double>(i) / static_cast<double>(gammaSize - 1);

        double rValue = std::clamp(normalized * cr * brightness, 0.0, 1.0);
        double gValue = std::clamp(normalized * cg * brightness, 0.0, 1.0);
        double bValue = std::clamp(normalized * cb * brightness, 0.0, 1.0);
        r[i] = static_cast<uint16_t>(std::round(rValue * 65535.0));
        g[i] = static_cast<uint16_t>(std::round(gValue * 65535.0));
        b[i] = static_cast<uint16_t>(std::round(bValue * 65535.0));
    }
}

}

// TODO: better Chromatic Adaptation algorithms can be implemented when the wlr_color_transform
// api is available. For now RGB scaling is used due to limitation of gamma LUT table.
// see: http://www.brucelindbloom.com/index.html?ChromAdaptEval.html
void Output::setOutputColor(qreal brightness,
                            uint32_t colorTemperature,
                            std::function<void(CommitColorResult)> resultCallback)
{
    auto *targetConfig = config();
    // Everything below talks to the native output; without one there is nothing
    // to commit, and output() may already report null here.
    auto *native = output();
    if (!native) {
        if (resultCallback)
            resultCallback(CommitColorResult::Failed);
        return;
    }
    const auto outputName = native->name();
    const bool brightnessRequested = brightness >= 0;
    const bool colorTemperatureRequested = colorTemperature != 0;

    if (!brightnessRequested)
        brightness = config()->brightness();
    if (!colorTemperatureRequested)
        colorTemperature = config()->colorTemperature();

    brightness = qBound(0.0, brightness, 1.0);
    colorTemperature = std::clamp(colorTemperature, 1000u, 20000u);

    const size_t gammaSize = wlr_output_get_gamma_size(native->handle());
    if (gammaSize == 0 && colorTemperatureRequested) {
        // No gamma LUT: a requested color temperature cannot be applied at all.
        // Report unsupported before touching backlight or config so that the
        // protocol promise "settings remain unchanged" holds.
        if (resultCallback)
            resultCallback(CommitColorResult::Unsupported);
        qCWarning(lcTlOutput) << " Output " << outputName
                             << " does not support gamma LUT! Brightness and color temperature adjustments through gamma will have no effect.";
        return;
    }

    // No-op fast path: when the requested values already match what is applied,
    // skip the backlight sysfs write, the gamma LUT regeneration and the full
    // output commit. Rapid slider drags otherwise queue one heavy commit per
    // intermediate value and stall the compositor. Compare against the applied
    // values, not config(): config() holds the persisted value, which still has
    // to be pushed to the hardware when the output starts or is hotplugged.
    const bool brightnessUnchanged =
        !brightnessRequested
        || (m_appliedBrightness >= 0 && qFuzzyCompare(brightness, m_appliedBrightness));
    const bool colorTemperatureUnchanged =
        !colorTemperatureRequested
        || (m_appliedColorTemperature != 0
            && colorTemperature == m_appliedColorTemperature);
    if (brightnessUnchanged && colorTemperatureUnchanged) {
        if (resultCallback)
            resultCallback(CommitColorResult::Success);
        return;
    }

    qreal brightnessCorrection = 1.0;
    bool backlightApplied = false;

    if (m_backlight) {
        qreal backlightBrightness = m_backlight->setBrightness(brightness);
        backlightApplied = qFuzzyCompare(backlightBrightness, brightness);
        if (backlightBrightness != 0)
            brightnessCorrection = qBound(0.0, brightness / backlightBrightness, 1.0);
    } else {
        brightnessCorrection = brightness;
    }

    if (gammaSize == 0) {
        if (backlightApplied) {
            targetConfig->setBrightness(brightness);
            m_appliedBrightness = brightness;
        }
        if (resultCallback)
            resultCallback(backlightApplied ? CommitColorResult::Success
                                            : CommitColorResult::Failed);
        qCWarning(lcTlOutput) << " Output " << outputName
                             << " does not support gamma LUT! Brightness and color temperature adjustments through gamma will have no effect.";
        return;
    }

    QVector<uint16_t> r(gammaSize);
    QVector<uint16_t> g(gammaSize);
    QVector<uint16_t> b(gammaSize);

    generateGammaLUT(colorTemperature,
                     brightnessCorrection,
                     gammaSize,
                     r,
                     g,
                     b);

    // Keep mode/scale/transform that is already staged for this output; a
    // colour-only replacement would silently drop it.
    WOutputHelper::ExtraState newState = extraState();
    if (!newState)
        newState = WOutputHelper::ExtraState();
    auto *viewport = screenViewport();
    auto *renderWindow = screenViewport()->outputRenderWindow();
    auto *tr = wlr_color_transform_init_lut_3x1d(gammaSize,
                                                   r.constData(),
                                                   g.constData(),
                                                   b.constData());
    if (!tr) {
        qCWarning(lcTlOutput) << "Failed to create color transform for lut_3x1d on output" << outputName;
        if (resultCallback)
            resultCallback(CommitColorResult::Failed);
        return;
    }
    wlr_output_state_set_color_transform(newState.get(), tr);
    wlr_color_transform_unref(tr);

    auto *outputHelper = renderWindow->getOutputHelper(viewport);
    outputHelper->setExtraState(newState);

    outputHelper->scheduleCommitJob([this, targetConfig, outputName, brightness, colorTemperature, newState, resultCallback](bool success, WOutputHelper::ExtraState extraState, const wlr_output_state *) {
        if (extraState == newState) {
            if (config() != targetConfig) {
                if (resultCallback)
                    resultCallback(CommitColorResult::Failed);
                applyOutputColorConfig();
                return;
            }
            if (resultCallback)
                resultCallback(success ? CommitColorResult::Success : CommitColorResult::Failed);
            if (!success) {
                qCWarning(lcTlOutput) << "Failed to apply brightness and color temperature settings to output"
                                          << outputName;
            } else {
                targetConfig->setBrightness(brightness);
                targetConfig->setColorTemperature(colorTemperature);
                m_appliedBrightness = brightness;
                m_appliedColorTemperature = colorTemperature;
            }
        } else {
            if (resultCallback)
                resultCallback(CommitColorResult::Failed);
            qCWarning(lcTlOutput) << "Commit callback received unexpected state pointer!"
                                      << "Expected:" << newState.get()
                                      << "Got:" << extraState.get();
        }
    }, WOutputHelper::AfterCommitStage);
    renderWindow->scheduleFrame(viewport);
}
