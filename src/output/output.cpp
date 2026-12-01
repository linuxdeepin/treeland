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

#define SAME_APP_OFFSET_FACTOR 1.0
#define DIFF_APP_OFFSET_FACTOR 2.0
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

    // Mirror outputs reuse the source output's hardware layers. Detach them
    // explicitly before destroying the viewport so that the output gets a new
    // frame and stale hardware-plane contents (notably the cursor) are cleared.
    if (m_type == Type::Mirror && m_outputViewport) {
        for (auto *layer : std::as_const(m_hardwareLayersOfSourceOutput)) {
            WaylandServer::instance()->window()->detach(layer, m_outputViewport);
        }
        m_hardwareLayersOfSourceOutput.clear();
    }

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

void Output::moveSurfaceWithTitlebarClamp(SurfaceWrapper *surface, const QPointF &pos)
{
    const auto validGeo = validGeometryForSurface(surface);
    QRectF candidateGeo(pos, surface->normalGeometry().size());

    QRectF titlebarGeometry = surface->titlebarGeometry();
    if (!titlebarGeometry.isValid()) {
        qreal titleHeight = WaylandServer::instance()->config()->windowTitlebarHeight();
        titlebarGeometry = QRectF(0, 0, candidateGeo.width(), titleHeight);
    }
    titlebarGeometry.translate(candidateGeo.topLeft());

    if ((titlebarGeometry & validGeo).isEmpty()) {
        if (titlebarGeometry.top() < validGeo.top()) {
            candidateGeo.moveTop(candidateGeo.top() + validGeo.top() - titlebarGeometry.top());
        } else if (titlebarGeometry.bottom() > validGeo.bottom()) {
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

    if (candidateGeo.topLeft() == surface->normalGeometry().topLeft()) {
        // Final clamped position is unchanged; skip no-op move.
        return;
    }

    surface->moveNormalGeometryInOutput(candidateGeo.topLeft());
}

void Output::placeUnderCursor(SurfaceWrapper *surface)
{
    QSizeF cursorSize;
    QRectF normalGeo = surface->normalGeometry();
    WCursor *wCursor = WaylandServer::instance()->seat()->cursor();
    if (!surface->ownsOutput()->outputItem()->cursorItems().isEmpty())
        cursorSize = surface->ownsOutput()->outputItem()->cursorItems()[0]->size();

    // Surface center sits at the cursor center plus the x offset, the surface
    // top at the cursor bottom plus the y offset.
    const QPoint offset = surface->autoPlaceCursorOffset().value_or(QPoint());
    normalGeo.moveLeft(wCursor->position().x() + cursorSize.width() / 2
                       + offset.x() - surface->width() / 2);
    normalGeo.moveTop(wCursor->position().y() + cursorSize.height() + offset.y());
    moveSurfaceWithTitlebarClamp(surface, normalGeo.topLeft());
}

void Output::placeClientRequstPos(SurfaceWrapper *surface, QPoint clientRequstPos)
{
    QRectF normalGeo = surface->normalGeometry();
    normalGeo.moveLeft(clientRequstPos.x());
    normalGeo.moveTop(clientRequstPos.y());
    moveSurfaceWithTitlebarClamp(surface, normalGeo.topLeft());
}

void Output::placeCentered(SurfaceWrapper *surface)
{
    const auto validGeo = validGeometryForSurface(surface);
    QRectF normalGeo = surface->normalGeometry();
    normalGeo.moveCenter(validGeo.center());
    normalGeo.moveTop(qMax(normalGeo.top(), validGeo.top()));
    normalGeo.moveLeft(qMax(normalGeo.left(), validGeo.left()));
    moveSurfaceWithTitlebarClamp(surface, normalGeo.topLeft());
}

void Output::placeSmartCascaded(SurfaceWrapper *surface)
{
    auto *workspace = surface->desktop() ? surface->desktop()->workspace()
                                         : WaylandServer::instance()->workspace();
    auto wpModel = workspace->modelFromId(surface->workspaceId());
    Q_ASSERT(wpModel);
    /*
     The execution of Output::placeSmartCascaded and the surface obtaining focus occur almost
     simultaneously after the window is mapped for the first time; the order is not currently
     guaranteed.
    */
    auto latestActiveSurface = wpModel->latestActiveSurface();
    if (latestActiveSurface == surface)
        latestActiveSurface = wpModel->activePenultimateWindow();

    if (!latestActiveSurface) {
        placeCentered(surface);
        return;
    }

    const auto validGeo = validGeometryForSurface(surface);
    QRectF normalGeo = surface->normalGeometry();
    QRectF latestActiveSurfaceGeo = latestActiveSurface->normalGeometry();

    qreal factor =
        (latestActiveSurface->appId() != surface->appId())
        ? DIFF_APP_OFFSET_FACTOR
        : SAME_APP_OFFSET_FACTOR;
    const QRectF titleBarGeometry = latestActiveSurface->titlebarGeometry();
    qreal offset = (titleBarGeometry.isNull() ? WaylandServer::instance()->config()->windowTitlebarHeight()
                                              : titleBarGeometry.height())
        * factor;

    QPointF newPos;
    if (m_nextPlaceDirection == PlaceDirection::BottomRight) {
        newPos = calculateBottomRightPosition(latestActiveSurfaceGeo,
                                              normalGeo,
                                              validGeo,
                                              QSizeF(offset, offset));
    } else {
        newPos = calculateTopLeftPosition(latestActiveSurfaceGeo,
                                          normalGeo,
                                          validGeo,
                                          QSizeF(offset, offset));
    }

    newPos = constrainToValidArea(newPos, normalGeo.size(), validGeo);
    moveSurfaceWithTitlebarClamp(surface, newPos);
}

QPointF Output::calculateBottomRightPosition(const QRectF &activeGeo,
                                             const QRectF &normalGeo,
                                             const QRectF &validGeo,
                                             const QSizeF &offset)
{
    QPointF bottomRight(activeGeo.left() + offset.width(), activeGeo.top() + offset.height());

    if (bottomRight.x() + normalGeo.width() <= validGeo.right()
        && bottomRight.y() + normalGeo.height() <= validGeo.bottom()) {
        return bottomRight;
    }

    m_nextPlaceDirection = PlaceDirection::TopLeft;
    return QPointF(qMax(validGeo.left(), activeGeo.right() - normalGeo.width() - offset.width()),
                   qMax(validGeo.top(), activeGeo.bottom() - normalGeo.height() - offset.height()));
}

QPointF Output::calculateTopLeftPosition(const QRectF &activeGeo,
                                         const QRectF &normalGeo,
                                         const QRectF &validGeo,
                                         const QSizeF &offset)
{
    QPointF topLeft(activeGeo.right() - normalGeo.width() - offset.width(),
                    activeGeo.bottom() - normalGeo.height() - offset.height());

    if (topLeft.x() >= validGeo.left() && topLeft.y() >= validGeo.top()) {
        return topLeft;
    }

    m_nextPlaceDirection = PlaceDirection::BottomRight;
    return QPointF(qMin(validGeo.right() - normalGeo.width(), activeGeo.left() + offset.width()),
                   qMin(validGeo.bottom() - normalGeo.height(), activeGeo.top() + offset.height()));
}

QPointF Output::constrainToValidArea(const QPointF &pos,
                                     const QSizeF &windowSize,
                                     const QRectF &validGeo)
{
    QPointF newPos = pos;

    newPos.setX(qMax(newPos.x(), validGeo.left()));
    newPos.setX(qMin(newPos.x(), validGeo.right() - windowSize.width()));
    newPos.setY(qMax(newPos.y(), validGeo.top()));
    newPos.setY(qMin(newPos.y(), validGeo.bottom() - windowSize.height()));

    return newPos;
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
    if (m_item) {
        m_item->setWidth(logical.width() / scale);
        m_item->setHeight(logical.height() / scale);
    }
    if (m_outputViewport) {
        m_outputViewport->setWidth(modePixels.width() / scale);
        m_outputViewport->setHeight(modePixels.height() / scale);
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

void Output::enable()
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
}

void Output::updateOutputHardwareLayers()
{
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
    m_initialWindowPositionRatio.remove(surface);
    m_initialPlacementDone.remove(surface);
    Q_ASSERT(hasSurface(surface));
    SurfaceListModel::removeSurface(surface);
    if (auto *desktop = surface->desktop())
        desktop->outputs()->outputState(this)->removeSurface(surface);
    surface->disconnect(this);

    if (surface->type() == SurfaceWrapper::Type::Layer) {
        if (auto *shell = surface->shellSurface())
            shell->disconnect(this);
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
    arrangeNonLayerSurfaces(ArrangeReason::ExclusiveZoneChanged);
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
    arrangeNonLayerSurface(surface, reason);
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

void Output::arrangeNonLayerSurface(SurfaceWrapper *surface, ArrangeReason reason)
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

    QRectF normalGeo = surface->normalGeometry();

    if (surface->positionAutomatic()) {
        if (normalGeo.isEmpty())
            return;

        // NOTE: Xwayland popups don't have parents
        SurfaceWrapper *parentSurfaceWrapper = surface->parentSurface();

        if (parentSurfaceWrapper) {
            if (surface->type() == SurfaceWrapper::Type::XdgPopup
                || surface->type() == SurfaceWrapper::Type::InputPopup) {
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
                // to this output's validGeo.
                surface->moveNormalGeometryInOutput(topLeft);
            } else {
                // Parent and child share this output: apply the titlebar clamp
                // so near-edge dialogs remain accessible.
                moveSurfaceWithTitlebarClamp(surface, topLeft);
            }
        } else {
            if (reason != ArrangeReason::InitialPlacement) {
                auto constrained =
                    constrainToValidArea(normalGeo.topLeft(), normalGeo.size(), validGeo);
                if (constrained != normalGeo.topLeft())
                    moveSurfaceWithTitlebarClamp(surface, constrained);
            } else {
                auto outputValidGeometry = surface->ownsOutput()->validGeometryForSurface(surface);
                // Clamp each dimension on its own: a surface that only overflows
                // vertically (e.g. a half-screen tiled terminal whose height still
                // asks for the full output) must keep its requested width.
                const QSizeF clampedSize = normalGeo.size().boundedTo(outputValidGeometry.size());
                if (clampedSize != normalGeo.size())
                    surface->resize(clampedSize);
                if (surface->type() == SurfaceWrapper::Type::XdgToplevel
                    || surface->type() == SurfaceWrapper::Type::SplashScreen) {
                    placeSmartCascaded(surface);
                } else {
                    placeCentered(surface);
                }
            }
        }
    } else if (reason == ArrangeReason::OutputGeometryChanged) {
        if (!m_initialWindowPositionRatio.contains(surface)) {
            qreal xRatio = 0.5, yRatio = 0.5; // Default center position
            if (validGeo.width() > normalGeo.width()) {
                xRatio = (normalGeo.x() - validGeo.x()) / (validGeo.width() - normalGeo.width());
                xRatio = qBound(0.0, xRatio, 1.0);
            }
            if (validGeo.height() > normalGeo.height()) {
                yRatio = (normalGeo.y() - validGeo.y()) / (validGeo.height() - normalGeo.height());
                yRatio = qBound(0.0, yRatio, 1.0);
            }
            m_initialWindowPositionRatio[surface] = QPointF(xRatio, yRatio);
        }

        QPointF ratio = m_initialWindowPositionRatio[surface];
        QPointF pos;
        pos.setX(validGeo.x() + ratio.x() * (validGeo.width() - normalGeo.width()));
        pos.setY(validGeo.y() + ratio.y() * (validGeo.height() - normalGeo.height()));

        // Boundary protection ensures that at least 30% of the window remains within the screen.
        const qreal minVisibleRatio = 0.3;
        const int minVisibleX = qMin(100, int(normalGeo.width() * minVisibleRatio));
        const int minVisibleY = qMin(100, int(normalGeo.height() * minVisibleRatio));
        pos.setX(qBound(validGeo.left() - normalGeo.width() + minVisibleX,
                        pos.x(),
                        validGeo.right() - minVisibleX));
        pos.setY(qBound(validGeo.top() - normalGeo.height() + minVisibleY,
                        pos.y(),
                        validGeo.bottom() - minVisibleY));
        moveSurfaceWithTitlebarClamp(surface, pos);
    } else {
        // (0,0) is a valid fixed position, so presence of a position request
        // is tracked explicitly, not via QPoint::isNull().
        if (const auto pos = surface->clientRequstPos()) {
            placeClientRequstPos(surface, *pos);
        } else if (surface->autoPlaceCursorOffset().has_value()
                   && reason == ArrangeReason::InitialPlacement) {
            // Cursor placement is compositor-driven and only affects the
            // initial layout (per dde-shell-v2 semantics).
            placeUnderCursor(surface);
        } else if (reason == ArrangeReason::LayerSurfaceRemoved
                   || reason == ArrangeReason::ExclusiveZoneChanged
                   || (reason == ArrangeReason::SurfaceGeometryChanged
                       && surface->autoPlaceCursorOffset().has_value())) {
            // validGeo has changed (panel added/removed), or a compositor-placed
            // (cursor-hinted) window was resized: re-run the titlebar clamp so
            // the window remains reachable in the updated work area.
            // The window position itself is preserved — only clamped if needed.
            moveSurfaceWithTitlebarClamp(surface, normalGeo.topLeft());
        }
        // For InitialPlacement with non-automatic positioning the server
        // deliberately does not move the window: client geometry is authoritative.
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

QPointF Output::calculateBasePosition(SurfaceWrapper *surface, const QPointF &dPos) const
{
    auto parent = surface->parentSurface();
    if (!parent || !parent->surfaceItem()) {
        qCWarning(lcTlOutput) << " Invalid parent surface or surface item!";
        return QPointF();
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

    auto parentOutput = surface->parentSurface()->ownsOutput()->outputItem();
    auto dPos = popupDPos(surface);
    if (!dPos.has_value())
        return;

    QPointF pos = calculateBasePosition(surface, dPos.value());
    if (pos.isNull()) {
        return;
    }

    QRectF outputRect(parentOutput->position(), parentOutput->size());
    adjustToOutputBounds(pos, normalGeo, outputRect);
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

    QPointF pos = calculateBasePosition(surface, dPos.value());
    if (pos.isNull()) {
        return;
    }

    QRectF outputRect(targetOutput->position(), targetOutput->size());

    // TODO: Use xdg_positioner::constraint_adjustment to properly respect client's positioning constraints
    if (pos.x() < outputRect.left()) {
        pos.setX(outputRect.left());
    }
    if (pos.x() + normalGeo.width() > outputRect.right()) {
        pos.setX(outputRect.right() - normalGeo.width());
    }

    adjustToOutputBounds(pos, normalGeo, outputRect);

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

    WOutputItem *targetOutput = nullptr;
    // TODO： Consider determining the targetOutput based on the upper left corner or overlapping area
    if (surface->type() == SurfaceWrapper::Type::XdgPopup) {
        auto *outputAtCursor = WaylandServer::instance()->getOutputAtCursor();
        targetOutput = outputAtCursor ? outputAtCursor->outputItem() : nullptr;
    } else if (surface->isInputPopupLike()) {
        auto *parentOutput = parentSurfaceWrapper->ownsOutput();
        targetOutput = parentOutput ? parentOutput->outputItem() : nullptr;
    }

    if (!targetOutput) {
        qCInfo(lcTlSurface) << "[popup] skip arrangePopupSurface: missing target output"
                                << "surface=" << surface
                                << "parentSurface=" << parentSurfaceWrapper;
        return;
    }

    if (parentSurfaceWrapper->type() == SurfaceWrapper::Type::Layer) {
        handleLayerShellPopup(surface, normalGeo);
    } else {
        handleRegularPopup(surface, normalGeo, targetOutput);
    }
}

void Output::arrangeNonLayerSurfaces(ArrangeReason reason)
{
    for (SurfaceWrapper *surface : std::as_const(surfaces())) {
        if (surface->type() == SurfaceWrapper::Type::Layer || surface->isInputPopupLike()
            || !surface->hasInitializeContainer())
            continue;
        arrangeNonLayerSurface(surface, reason);
    }
}

void Output::arrangeAllSurfaces()
{
    arrangeLayerSurfaces();
    arrangeNonLayerSurfaces(ArrangeReason::OutputGeometryChanged);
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

    outputHelper->scheduleCommitJob([this, targetConfig, outputName, brightness, colorTemperature, newState, resultCallback](bool success, WOutputHelper::ExtraState state) {
        if (state == newState) {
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
                                      << "Got:" << state.get();
        }
    }, WOutputHelper::AfterCommitStage);
    renderWindow->update(viewport);
}
