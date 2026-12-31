// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <wscopedvalue.h>
#include <wpointer.h>
#include "wbufferrenderer_p.h"
#include "wayliblogging.h"
#include "wrenderhelper.h"
#include "wqmlhelper_p.h"
#include "wtools.h"
#include "wsgtextureprovider.h"
#include "private/wprivateaccessor_p.h"
#include "wsgbatchrenderer_p.h"
#include "wsgdamagetracker_p.h"
#include "wsgdamagenode_p.h"
#include "woutput.h"
#include "woutputrenderwindow.h"

#include <wlr_all.h>

#include <QSGImageNode>
#include <QSGSimpleRectNode>
#include <QPainter>

#include <private/qsgsoftwarerenderer_p.h>
#include <private/qsgsoftwarerenderablenodeupdater_p.h>
#include <private/qsgsoftwarerenderablenode_p.h>
#include <private/qsgplaintexture_p.h>
#include <private/qquickitem_p.h>
#include <private/qsgdefaultrendercontext_p.h>
#include <private/qsgrenderer_p.h>
#include <private/qrhi_p.h>
#ifndef QT_NO_OPENGL
#include <private/qrhigles2_p.h>
#include <private/qopenglcontext_p.h>
#endif

#include <pixman.h>
#include <drm_fourcc.h>
#include <xf86drm.h>

using QSGAbsSoftRenderer_NodesMap = QHash<QSGNode*, QSGSoftwareRenderableNode*>;
W_DECLARE_PRIVATE_MEMBER(QSGAbsSoftRenderer_m_nodes_tag, QSGAbstractSoftwareRenderer, m_nodes, QSGAbsSoftRenderer_NodesMap);
W_DECLARE_PRIVATE_MEMBER(QSGAbsSoftRenderer_m_background_tag, QSGAbstractSoftwareRenderer, m_background, QSGSimpleRectNode*);
W_DECLARE_PRIVATE_MEMBER(QSGAbsSoftRenderer_m_dirtyRegion_tag, QSGAbstractSoftwareRenderer, m_dirtyRegion, QRegion);
W_DECLARE_PRIVATE_MEMBER(QSGSoftRenderableNode_m_hasClipRegion_tag, QSGSoftwareRenderableNode, m_hasClipRegion, bool);
W_DECLARE_PRIVATE_MEMBER(QSGSoftRenderableNode_m_opacity_tag, QSGSoftwareRenderableNode, m_opacity, float);

WAYLIB_SERVER_BEGIN_NAMESPACE

inline static WImageRenderTarget *getImageFrom(const QQuickRenderTarget &rt)
{
    auto d = QQuickRenderTargetPrivate::get(&rt);
    Q_ASSERT(d->type == QQuickRenderTargetPrivate::Type::PaintDevice);
    return static_cast<WImageRenderTarget*>(d->u.paintDevice);
}

static void applyTransform(QSGSoftwareRenderer *renderer, const QTransform &t)
{
    if (t.isIdentity())
        return;

    auto nodeIter = W_PRIVATE_MEMBER(*renderer, QSGAbsSoftRenderer_m_nodes_tag{}).begin();
    while (nodeIter != W_PRIVATE_MEMBER(*renderer, QSGAbsSoftRenderer_m_nodes_tag{}).end()) {
        auto node = *nodeIter;
        node->setTransform(node->transform() * t);

        if (W_PRIVATE_MEMBER(*node, QSGSoftRenderableNode_m_hasClipRegion_tag{}))
            node->setClipRegion(t.map(node->clipRegion()), true);

        ++nodeIter;
    }
}

static QRect targetSceneRectFor(const QMatrix4x4 &sceneToBuffer, const QRectF &sourceRect,
                                const QSize &pixelSize)
{
    QRect extent;
    if (sourceRect.isValid())
        extent = outerAligned(sourceRect);

    bool invertible = false;
    const QMatrix4x4 bufferToScene = sceneToBuffer.inverted(&invertible);
    if (invertible && !pixelSize.isEmpty()) {
        const QRectF bufferRect(QPointF(0, 0), QSizeF(pixelSize));
        const QRect mapped = outerAligned(bufferToScene.mapRect(bufferRect));
        if (!mapped.isEmpty())
            extent = extent.isEmpty() ? mapped : extent.united(mapped);
    }
    return extent;
}

static WDamageRegion damageForTarget(const WSGViewport &viewport,
                                     const QMatrix4x4 &sceneToBuffer,
                                     const QSize &pixelSize)
{
    const WDamageRegion viewportDamage = viewport.damageRegion();
    if (viewportDamage.isFull)
        return viewportDamage;

    bool invertible = false;
    sceneToBuffer.inverted(&invertible);
    if (!invertible)
        return WDamageRegion(true);

    const QRect targetSceneRect =
        targetSceneRectFor(sceneToBuffer, viewport.sourceRect(), pixelSize);
    if (targetSceneRect.isEmpty())
        return viewportDamage;

    return WDamageRegion(viewportDamage.region & targetSceneRect, false);
}

WBufferRenderer::WBufferRenderer(QQuickItem *parent)
    : QQuickItem(*new WBufferRendererPrivate, parent)
{
    // ensure graphical resources are released before scene graph is invalidated
    // since WBufferRenderer's ItemHasContent bit is unset
    // the invalidateSceneGraph slot will not be called through QQuickWindowPrivate::cleanupNodesOnShutdown
    QMetaObject::Connection windowConn;
    if (window())
        windowConn = connect(window(), &QQuickWindow::sceneGraphInvalidated, this, &WBufferRenderer::invalidateSceneGraph);
    connect(this, &QQuickItem::windowChanged, this, [this, windowConn](auto *window) mutable {
        disconnect(windowConn);
        if (window)
            windowConn = connect(window, &QQuickWindow::sceneGraphInvalidated, this, &WBufferRenderer::invalidateSceneGraph);
    });
}

WBufferRenderer::~WBufferRenderer()
{
    Q_D(WBufferRenderer);
    cleanTextureProvider();
    detachViewport();

    delete d->renderHelper;
}

WOutput *WBufferRenderer::output() const
{
    Q_D(const WBufferRenderer);
    return d->output;
}

void WBufferRenderer::setOutput(WOutput *output)
{
    Q_D(WBufferRenderer);
    if (d->output == output)
        return;
    d->output = output;
    notifySceneGraphChanged();
}

std::weak_ptr<WSGViewport> WBufferRenderer::viewport() const
{
    Q_D(const WBufferRenderer);
    return d->viewport;
}

QQuickItem *WBufferRenderer::source() const
{
    Q_D(const WBufferRenderer);
    return d->source;
}

void WBufferRenderer::attachViewport(std::weak_ptr<WSGViewport> viewport, QQuickItem *source,
                                     bool hideSource)
{
    Q_D(WBufferRenderer);
    const auto sameOwner = [](const auto &a, const auto &b) {
        return !a.owner_before(b) && !b.owner_before(a);
    };

    if (viewport.expired()) {
        detachViewport();
        return;
    }

    if (sameOwner(d->viewport, viewport) && d->source == source && d->hideSource == hideSource)
        return;

    detachViewport();

    d->viewport = viewport;
    d->source = source;
    d->hideSource = hideSource;

    if (d->source) {
        d->sourceDestroyed = connect(d->source, &QObject::destroyed, this, [this, d] {
            d->source = nullptr;
            detachViewport();
            notifySceneGraphChanged();
        });
        QQuickItemPrivate::get(d->source)->refFromEffectItem(d->hideSource);
    }

    markFullDamage();
    notifySceneGraphChanged();
}

void WBufferRenderer::detachViewport()
{
    Q_D(WBufferRenderer);
    d->state.consumedViewportFrameIndex = -1;

    markFullDamage();

    if (d->batchRenderer) {
        if (auto *tracker = d->batchRenderer->damageTracker()) {
            if (auto viewport = d->viewport.lock())
                tracker->removeViewport(viewport.get());
        }
        d->batchRenderer = nullptr;
    }

    QObject::disconnect(d->sourceDestroyed);

    if (d->selfManagedRenderer) {
        delete d->renderer;
    }
    d->renderer = nullptr;

    if (d->source) {
        auto priv = QQuickItemPrivate::get(d->source);
        if (!priv->inDestructor)
            priv->derefFromEffectItem(d->hideSource);
        d->source = nullptr;
    }
    d->viewport.reset();
    d->hideSource = false;
}

bool WBufferRenderer::cacheBuffer() const
{
    Q_D(const WBufferRenderer);
    return d->cacheBuffer;
}

void WBufferRenderer::setCacheBuffer(bool newCacheBuffer)
{
    Q_D(WBufferRenderer);
    if (d->cacheBuffer == newCacheBuffer)
        return;
    d->cacheBuffer = newCacheBuffer;
    updateTextureProvider();

    Q_EMIT cacheBufferChanged();
}

void WBufferRenderer::lockCacheBuffer(QObject *owner)
{
    Q_D(WBufferRenderer);
    if (d->cacheBufferLocker.contains(owner))
        return;
    d->cacheBufferLocker.append(owner);
    connect(owner, &QObject::destroyed, this, [this] {
        unlockCacheBuffer(sender());
    });
    updateTextureProvider();
}

void WBufferRenderer::unlockCacheBuffer(QObject *owner)
{
    Q_D(WBufferRenderer);
    auto ok = d->cacheBufferLocker.removeOne(owner);
    Q_ASSERT(ok);
    ok = disconnect(owner, &QObject::destroyed, this, nullptr);
    Q_ASSERT(ok);
    updateTextureProvider();
}

QColor WBufferRenderer::clearColor() const
{
    Q_D(const WBufferRenderer);
    return d->clearColor;
}

void WBufferRenderer::setClearColor(const QColor &clearColor)
{
    Q_D(WBufferRenderer);
    d->clearColor = clearColor;
}

QSGRenderer *WBufferRenderer::renderer() const
{
    Q_D(const WBufferRenderer);
    return d->renderer;
}

WSGBatchRenderer::Renderer *WBufferRenderer::batchRenderer() const
{
    Q_D(const WBufferRenderer);
    return d->batchRenderer;
}

qreal WBufferRenderer::devicePixelRatio() const
{
    Q_D(const WBufferRenderer);
    return d->devicePixelRatio;
}

const QMatrix4x4 &WBufferRenderer::currentWorldTransform() const
{
    Q_D(const WBufferRenderer);
    return d->state.worldTransform;
}

wlr_buffer *WBufferRenderer::currentBuffer() const
{
    Q_D(const WBufferRenderer);
    return d->state.target.get();
}

QSize WBufferRenderer::currentBufferSize() const
{
    Q_D(const WBufferRenderer);
    if (!d->state.target)
        return {};
    return QSize(d->state.target->width, d->state.target->height);
}

wlr_buffer *WBufferRenderer::lastBuffer() const
{
    Q_D(const WBufferRenderer);
    return d->lastBuffer.get();
}

QSize WBufferRenderer::lastBufferSize() const
{
    Q_D(const WBufferRenderer);
    if (!d->lastBuffer)
        return {};
    return QSize(d->lastBuffer->width, d->lastBuffer->height);
}

const WDamageRegion &WBufferRenderer::lastFlushRegion() const
{
    Q_D(const WBufferRenderer);
    return d->lastFlushRegion;
}

const WDamageRegion &WBufferRenderer::lastRenderRegion() const
{
    Q_D(const WBufferRenderer);
    return d->lastRenderRegion;
}

QRhiTexture *WBufferRenderer::currentRenderTarget() const
{
    Q_D(const WBufferRenderer);
    if (!d->state.sgRenderTarget.rt)
        return nullptr;
    auto textureRT = static_cast<QRhiTextureRenderTarget*>(d->state.sgRenderTarget.rt);
    auto colorAttachment = textureRT->description().colorAttachmentAt(0);
    if (!colorAttachment)
        return nullptr;
    return colorAttachment->texture();
}

bool WBufferRenderer::isColorPreserved() const
{
    Q_D(const WBufferRenderer);
    return d->state.renderTarget.colorPreserved();
}

bool WBufferRenderer::isTextureProvider() const
{
    return true;
}

QSGTextureProvider *WBufferRenderer::textureProvider() const
{
    return wTextureProvider();
}

WSGTextureProvider *WBufferRenderer::wTextureProvider() const
{
    Q_D(const WBufferRenderer);
    auto w = qobject_cast<WOutputRenderWindow*>(window());
    auto priv = QQuickItemPrivate::get(this);
    if (!w || !priv->sceneGraphRenderContext() || QThread::currentThread() != priv->sceneGraphRenderContext()->thread()) {
        qCWarning(lcWlBufferRenderer, "WBufferRenderer::textureProvider: can only be queried on the rendering thread of an WOutputRenderWindow");
        return nullptr;
    }

    if (!d->textureProvider) {
        d->textureProvider.reset(new WSGTextureProvider(w));
        d->textureProvider->setBuffer(d->lastBuffer.get());
    }

    return d->textureProvider.get();
}

QTransform WBufferRenderer::inputMapToOutput(const QSize &pixelSize) const
{
    Q_D(const WBufferRenderer);
    auto viewport = d->viewport.lock();
    Q_ASSERT(viewport);
    return inputMapToOutput(viewport->sourceRect(), viewport->targetRect(),
                            pixelSize, d->devicePixelRatio);
}

WOutputRenderWindow *WBufferRenderer::outputRenderWindow() const
{
    return qobject_cast<WOutputRenderWindow*>(window());
}

QTransform WBufferRenderer::inputMapToOutput(const QRectF &sourceRect, const QRectF &targetRect,
                                             const QSize &pixelSize, const qreal devicePixelRatio)
{
    QTransform t;
    const auto outputSize = QSizeF(pixelSize) / devicePixelRatio;

    if (sourceRect.isValid())
        t.translate(-sourceRect.x(), -sourceRect.y());
    if (targetRect.isValid())
        t.translate(targetRect.x(), targetRect.y());

    if (sourceRect.isValid()) {
        t.scale(outputSize.width() / sourceRect.width(),
                outputSize.height() / sourceRect.height());
    }

    if (targetRect.isValid()) {
        t.scale(targetRect.width() / outputSize.width(),
                targetRect.height() / outputSize.height());
    }

    return t;
}

inline static QRect scaleToRect(const QRectF &s, qreal scale) {
    return QRect((s.topLeft() * scale).toPoint(),
                 (s.size() * scale).toSize());
}

bool WBufferRenderer::beginRender(wlr_buffer *target, WGlobal::ColorLoadPolicy mode)
{
    Q_D(WBufferRenderer);
    Q_ASSERT(target);
    Q_ASSERT(!d->state.target);
    Q_ASSERT(d->output);
    Q_ASSERT_X(QSize(target->width, target->height) == d->pixelSize,
               "WBufferRenderer::beginRender",
               "target buffer size must match pixelSize()");

    // The helper and its size are internal caches the acquisition needs, not
    // cycle state: preparing them does not touch the viewport, the damage or
    // the window.
    if (!d->renderHelper)
        d->renderHelper = new WRenderHelper(d->output->renderer());
    d->renderHelper->setSize(QSize(target->width, target->height));

    // Acquire the render target before touching any cycle state: returning
    // false here must not change the pixel size, mark damage, create the
    // renderer, emit beforeRendering(), clear the last regions, or leave the
    // target set.
    auto wd = QQuickWindowPrivate::get(window());
    Q_ASSERT(wd->renderControl);
    auto rt = d->renderHelper->acquireRenderTarget(wd->renderControl, target, mode);
    if (rt.isNull())
        return false;

    ensureRenderer(wd->context);

    // The cycle consumes the damage the caller's settleDamage() committed;
    // render() asserts that the viewport was settled since the previous
    // cycle, so a skipped settle fails loudly instead of reusing stale damage.
    d->lastFlushRegion.clear();
    d->lastRenderRegion.clear();
    d->state.target.reset(target);
    d->state.defaultFboRedirected = false;

    Q_EMIT beforeRendering();

    auto rtValue = rt.rt();
    auto rtd = QQuickRenderTargetPrivate::get(&rtValue);
    QSGRenderTarget sgRT;

    if (rtd->type == QQuickRenderTargetPrivate::Type::PaintDevice) {
        sgRT.paintDevice = rtd->u.paintDevice;
    } else {
        Q_ASSERT(rtd->type == QQuickRenderTargetPrivate::Type::RhiRenderTarget);
        sgRT.rt = rtd->u.rhiRt;
        sgRT.cb = wd->redirect.commandBuffer;
        Q_ASSERT(sgRT.cb);
        sgRT.rpDesc = rtd->u.rhiRt->renderPassDescriptor();

#ifndef QT_NO_OPENGL
        if (wd->rhi->backend() == QRhi::OpenGLES2) {
            auto glRT = QRHI_RES(QGles2TextureRenderTarget, rtd->u.rhiRt);
            auto glContext = QOpenGLContext::currentContext();
            Q_ASSERT(glContext);
            QOpenGLContextPrivate::get(glContext)->defaultFboRedirect = glRT->framebuffer;
            d->state.defaultFboRedirected = true;
        }
#endif
    }

    d->state.context = wd->context;
    d->state.renderTarget = rt;
    d->state.sgRenderTarget = sgRT;
    return true;
}
void WBufferRenderer::render(const WDamageRegion &bufferAgeDamage)
{
    Q_D(WBufferRenderer);

    auto viewport = d->viewport.lock();
    // The damage this cycle consumes must come from a settle that happened
    // after the previous render; otherwise the viewport still holds the
    // previous frame's damage and the render would silently reuse it.
    Q_ASSERT_X(viewport->frameIndex() == d->state.consumedViewportFrameIndex,
               "WBufferRenderer::render",
               "render() without a preceding settleDamage(): stale viewport damage");

    // What the target still shows from its last use. A paint device reports
    // it in the device's own pixels, which the buffer transform below expects
    // in scene units.
    WPixmanRegion bufferAge = bufferAgeDamage.region;
    if (d->state.sgRenderTarget.paintDevice && d->devicePixelRatio != 1.0) {
        bufferAge = bufferAge.mappedOuter(
            QTransform::fromScale(1.0 / d->devicePixelRatio, 1.0 / d->devicePixelRatio));
    }

    auto wd = QQuickWindowPrivate::get(window());
    const QRect bufferRect(QPoint(), currentBufferSize());

    auto *damageTracker = d->batchRenderer ? d->batchRenderer->damageTracker() : nullptr;
    const bool tracksDamage = damageTracker != nullptr;

    d->state.worldTransform = viewport->renderMatrix();
    // The renderer should always receive the window's DPR (Device Pixel Ratio)
    // because, regardless of the DPR used for rendering, all resources within
    // a window are loaded based on the window's own DPR.

    // During rendering, certain specialized nodes (e.g., QSGCurveStrokeMaterialShader)
    // use QSGRenderer::devicePixelRatio for specific calculations related to
    // ShapePath::fillItem. When displaying this fillItem using Shape, it might
    // be desirable for the QSGTexture provided by fillItem to scale completely
    // to match the size of the Shape, regardless of its original size.

    // If a PathRectangle is used, its width is set to
    // textureSize.width / QQuickWindow::effectiveDevicePixelRatio. Here, the
    // devicePixelRatio value is utilized because the width and height passed
    // to PathRectangle need to be converted from pixel values to pixel-independent sizes.

    // Returning to the issue mentioned earlier, QSGCurveStrokeMaterialShader
    // uses QSGRenderer::devicePixelRatio for additional calculations that influence
    // how Shape fills the QSGTexture provided by fillItem. Therefore, we need to ensure
    // that QSGRenderer::devicePixelRatio and QQuickWindow::effectiveDevicePixelRatio
    // are always consistent. Otherwise, some Items might render incorrectly.

    d->renderer->setDevicePixelRatio(window()->effectiveDevicePixelRatio());
    d->renderer->setDeviceRect(bufferRect);
    d->renderer->setRenderTarget(d->state.sgRenderTarget);
    const auto viewportRect = scaleToRect(viewport->targetRect(), d->devicePixelRatio);

    auto softwareRenderer = dynamic_cast<QSGSoftwareRenderer*>(d->renderer);
    { // before render
        if (softwareRenderer) {
            // Qt's software renderer clears only its dirty region through the
            // background node. Non-root sources (for example cursor layers)
            // may be translucent over a preserved target, so keep that clear
            // enabled even when colorPreserved is set; otherwise old pixels
            // such as a previous cursor shape remain underneath new content.
            // The root scene is expected to have opaque content covering it,
            // so it can follow colorPreserved and skip the clear when the
            // swapchain preserves its contents.
            const bool clearColor = !d->isRootItem(d->source)
                || !d->state.renderTarget.colorPreserved();
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            softwareRenderer->setClearColorEnabled(clearColor);
#else
            auto bn = softwareRenderer->renderableNode(W_PRIVATE_MEMBER(*softwareRenderer, QSGAbsSoftRenderer_m_background_tag{}));
            if (bn) {
                W_PRIVATE_MEMBER(*bn, QSGSoftRenderableNode_m_opacity_tag{}) = clearColor ? 1 : 0;
            }
#endif
            if (viewport->isFull())
                softwareRenderer->markDirty();
            // For software renderer, update the dirty parts relative to the last paint device.
            if (!bufferAge.isEmpty()) {
                W_PRIVATE_MEMBER(*softwareRenderer, QSGAbsSoftRenderer_m_dirtyRegion_tag{}) += bufferAge.toQRegion();
                bufferAge.clear();
            }

            // Because QSGSoftwareRenderer does not support hardware viewportRect, simulate
            // it by pre-baking the logical scene-to-output mapping into worldTransform (dp).
            d->state.worldTransform = QMatrix4x4(inputMapToOutput(currentBufferSize())) * d->state.worldTransform;
            d->state.worldTransform.optimize();
            auto image = getImageFrom(d->state.renderTarget.rt());
            image->setDevicePixelRatio(d->devicePixelRatio);

            // QSGSoftwareRenderer cannot take this viewport matrix directly.
            // Apply it to the root node or bake it into a separate source.
            if (d->isRootItem(d->source)) {
                auto rootTransform = QQuickItemPrivate::get(wd->contentItem)->itemNode();
                if (rootTransform->matrix() != d->state.worldTransform) {
                    // All outputs share this root node, so switching to another
                    // output's viewport transform replaces the matrix with a
                    // different one on every render. That is not a scene graph
                    // change: viewport transform changes already mark the owning
                    // viewport full, and notifying sceneChanged here makes every
                    // output dirty forever (a full-screen render loop).
                    QSignalBlocker blocker(d->renderer);
                    rootTransform->setMatrix(d->state.worldTransform);
                }
            } else {
                auto t = d->state.worldTransform.toTransform();
                if (t.type() > QTransform::TxTranslate) {
                    (image->operator QImage &()).fill(d->renderer->clearColor());
                    softwareRenderer->markDirty();
                }

                applyTransform(softwareRenderer, t);
            }
        } else {
            d->state.worldTransform.optimize();

            bool flipY = wd->rhi ? !wd->rhi->isYUpInNDC() : false;
            if (d->state.renderTarget.rt().mirrorVertically())
                flipY = !flipY;

            if (viewportRect.isValid()) {
                QRect vr = viewportRect;
                if (flipY)
                    vr.moveTop(-vr.y() + d->state.target->height - vr.height());
                d->renderer->setViewportRect(vr);
            } else {
                d->renderer->setViewportRect(bufferRect);
            }

            QRectF rect = viewport->sourceRect();
            if (!rect.isValid())
                rect = QRectF(QPointF(0, 0), QSizeF(currentBufferSize()) / d->devicePixelRatio);

            const float left = rect.x();
            const float right = rect.x() + rect.width();
            float bottom = rect.y() + rect.height();
            float top = rect.y();

            if (flipY)
                std::swap(top, bottom);

            QMatrix4x4 matrix;
            matrix.ortho(left, right, bottom, top, 1, -1);

            QMatrix4x4 projectionMatrix, projectionMatrixWithNativeNDC;
            projectionMatrix = matrix * d->state.worldTransform;

            if (wd->rhi && !wd->rhi->isYUpInNDC()) {
                std::swap(top, bottom);

                matrix.setToIdentity();
                matrix.ortho(left, right, bottom, top, 1, -1);
            }
            projectionMatrixWithNativeNDC = matrix * d->state.worldTransform;

            d->renderer->setProjectionMatrix(projectionMatrix);
            d->renderer->setProjectionMatrixWithNativeNDC(projectionMatrixWithNativeNDC);
        }
    }

#ifdef ENABLE_VULKAN_RENDER
    if (d->renderHelper)
        d->renderHelper->prepareVulkanRenderTarget(d->state.sgRenderTarget.cb, d->state.renderTarget);
#endif

    const QMatrix4x4 sceneToBuffer = sceneToBufferTransform(d->pixelSize);

    if (tracksDamage) {
        bool bufferInvertible = false;
        const QMatrix4x4 bufferToScene = sceneToBuffer.inverted(&bufferInvertible);
        const QRect targetSceneRect =
            targetSceneRectFor(sceneToBuffer, viewport->sourceRect(), d->pixelSize);
        // Shared scenes were committed for all outputs by the render window.
        // Independently owned sources commit above. isFull after that is a
        // whole-buffer redraw, not a WPixmanRegion.
        const WDamageRegion viewportDamage =
            damageForTarget(*viewport, sceneToBuffer, d->pixelSize);
        const bool bufferDamageIsFull = bufferAgeDamage.isFull;

        if (!bufferInvertible || viewportDamage.isFull) {
            d->batchRenderer->setDamage(WDamageRegion(true), WDamageRegion(true), targetSceneRect);
        } else {
            WPixmanRegion scene = viewportDamage.region;
            WPixmanRegion bufferAgeSceneDamage;

            if (!softwareRenderer && bufferDamageIsFull)
                bufferAgeSceneDamage = WPixmanRegion(targetSceneRect);
            else if (!softwareRenderer && d->state.renderTarget.colorPreserved()
                     && !bufferAge.isEmpty())
                bufferAgeSceneDamage = bufferAge.mappedOuter(bufferToScene);
            // renderRegion = scene + bufferAgeSceneDamage; Renderer::setDamage()
            // adds the visible backdrop region that a blit has to repaint whole.
            WPixmanRegion renderRedraw = scene + bufferAgeSceneDamage;
            if (!targetSceneRect.isEmpty())
                renderRedraw &= targetSceneRect;

            const bool coversOutput =
                !targetSceneRect.isEmpty() && (WPixmanRegion(targetSceneRect) - renderRedraw).isEmpty();
            const bool sceneCoversOutput =
                !targetSceneRect.isEmpty() && (WPixmanRegion(targetSceneRect) - scene).isEmpty();
            WDamageRegion renderRegion =
                coversOutput ? WDamageRegion(true) : WDamageRegion(renderRedraw, false);
            WDamageRegion damageRegion =
                sceneCoversOutput ? WDamageRegion(true) : WDamageRegion(scene, false);
            d->batchRenderer->setDamage(std::move(damageRegion), std::move(renderRegion),
                                       targetSceneRect);
        }
    }
    if (tracksDamage)
        d->batchRenderer->setDamageScissorTarget(d->state.sgRenderTarget.rt);
    d->state.context->renderNextFrame(d->renderer);
    if (tracksDamage)
        d->batchRenderer->setDamageScissorTarget(nullptr);
    // Submit the commands of this target now, its consumers (e.g. the hardware
    // cursor or capture/readback) may use the buffer before the frame ends.
    // WOutputRenderWindow waits for their completion once per frame.
    if (d->renderHelper)
        d->renderHelper->finishRenderTarget(d->state.sgRenderTarget.cb, d->state.renderTarget);

    { // after render
        if (!softwareRenderer) {
            if (tracksDamage) {
                d->lastRenderRegion = d->batchRenderer->lastRenderRegion();
                d->lastFlushRegion = d->batchRenderer->lastFlushRegion();

                const auto bufferDamageFor = [&](const WDamageRegion &damage) {
                    WPixmanRegion bufferDamage = damage.isFull
                        ? WPixmanRegion(bufferRect) : damage.region.mappedOuter(sceneToBuffer);
                    if (viewportRect.isValid())
                        bufferDamage &= viewportRect;
                    bufferDamage &= bufferRect;
                    return bufferDamage;
                };
                qCDebug(lcWlBufferRenderer) << "RHI buffer render damage"
                                          << bufferDamageFor(d->lastRenderRegion)
                                          << "buffer content damage"
                                          << bufferDamageFor(d->lastFlushRegion);
            } else {
                d->lastRenderRegion.isFull = true;
                d->lastFlushRegion.isFull = true;
            }
        } else {
            d->lastFlushRegion.region = WPixmanRegion::fromQRegion(softwareRenderer->flushRegion());
            d->lastRenderRegion.region = WPixmanRegion::fromQRegion(softwareRenderer->flushRegion());
            const QSize logicalSize(
                qMax(1, qRound(d->state.target->width / qMax(qreal(1), d->devicePixelRatio))),
                qMax(1, qRound(d->state.target->height / qMax(qreal(1), d->devicePixelRatio))));
            const bool isFull = (!d->lastFlushRegion.region.isEmpty()
                    && (WPixmanRegion(QRect(QPoint(0, 0), logicalSize))
                            - d->lastFlushRegion.region).isEmpty());
            if (isFull) {
                d->lastFlushRegion.isFull = true;
                d->lastRenderRegion.isFull = true;
            }
            bufferAge = WPixmanRegion::fromQRegion(softwareRenderer->flushRegion());
            auto currentImage = getImageFrom(d->state.renderTarget.rt());
            Q_ASSERT(currentImage && currentImage == softwareRenderer->renderTarget().paintDevice);
            const auto scaleTF = QTransform::fromScale(d->devicePixelRatio, d->devicePixelRatio);
            const WPixmanRegion scaledFlushDamage = bufferAge.mappedOuter(scaleTF);
            {
                if (viewportRect.isValid()) {
                    QRect imageRect = (currentImage->operator const QImage &()).rect();
                    WPixmanRegion invalidRegion(imageRect);
                    invalidRegion -= viewportRect;
                    if (!scaledFlushDamage.isEmpty())
                        invalidRegion &= scaledFlushDamage;

                    if (!invalidRegion.isEmpty()) {
                        QPainter pa(currentImage);
                        int count = 0;
                        const pixman_box32_t *rects = invalidRegion.rectangles(&count);
                        for (int i = 0; i < count && rects; ++i) {
                            pa.fillRect(QRect(rects[i].x1, rects[i].y1,
                                              rects[i].x2 - rects[i].x1, rects[i].y2 - rects[i].y1),
                                        softwareRenderer->clearColor());
                        }
                    }
                }
            }

            if (!d->isRootItem(d->source))
                applyTransform(softwareRenderer, d->state.worldTransform.inverted().toTransform());
        }
    }

    if (auto dr = qobject_cast<QSGDefaultRenderContext*>(d->state.context)) {
        QRhiResourceUpdateBatch *resourceUpdates = wd->rhi->nextResourceUpdateBatch();
        dr->currentFrameCommandBuffer()->resourceUpdate(resourceUpdates);
    }

    if (d->shouldCacheBuffer())
        wTextureProvider()->setBuffer(d->state.target.get());
}

void WBufferRenderer::endRender()
{
    Q_D(WBufferRenderer);
    const bool rendered = d->state.target;
    if (rendered) {
        d->sceneDirty = false;
        d->lastBuffer = d->state.target.get();
        d->state.target.reset();

        if (auto viewport = d->viewport.lock())
            viewport->finishFrame();
    }

#ifndef QT_NO_OPENGL
    auto wd = QQuickWindowPrivate::get(window());
    if (d->state.defaultFboRedirected) {
        if (wd && wd->rhi && wd->rhi->backend() == QRhi::OpenGLES2) {
            auto glContext = QOpenGLContext::currentContext();
            Q_ASSERT(glContext);
            QOpenGLContextPrivate::get(glContext)->defaultFboRedirect = GL_NONE;
        }
        d->state.defaultFboRedirected = false;
    }
#endif

    Q_EMIT afterRendering();
}

void WBufferRenderer::componentComplete()
{
    QQuickItem::componentComplete();
}

void WBufferRenderer::updateTextureProvider()
{
    Q_D(WBufferRenderer);
    if (!d->textureProvider)
        return;

    if (d->shouldCacheBuffer()) {
        const bool hasCachedBuffer = d->textureProvider->wlrBuffer();
        // Ensure only update the buffer when the "shouldCacheBuffer" state is changed.
        // If the state is not changed, the buffer is update in the WBufferRenderer::render.
        if (!hasCachedBuffer && d->lastBuffer)
            d->textureProvider->setBuffer(d->lastBuffer.get());
    } else {
        d->textureProvider->setBuffer(nullptr);
    }
}

QSGNode *WBufferRenderer::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    Q_D(WBufferRenderer);
    auto node = static_cast<QSGImageNode*>(oldNode);
    if (Q_UNLIKELY(!node)) {
        node = window()->createImageNode();
        node->setOwnsTexture(false);
        node->setTexture(d->textureProvider->texture());
    } else {
        node->markDirty(QSGNode::DirtyMaterial);
    }

    const QRectF textureGeometry = QRectF(QPointF(0, 0), node->texture()->textureSize());
    node->setSourceRect(textureGeometry);
    const QRectF targetGeometry(QPointF(0, 0), size());
    node->setRect(targetGeometry);
    node->setFiltering(QSGTexture::Linear);
    node->setMipmapFiltering(QSGTexture::None);

    return node;
}

void WBufferRenderer::invalidateSceneGraph()
{
    Q_D(WBufferRenderer);
    if (d->textureProvider)
        d->textureProvider.reset();
    detachViewport();
}

void WBufferRenderer::releaseResources()
{
    cleanTextureProvider();
    detachViewport();
}

void WBufferRenderer::cleanTextureProvider()
{
    Q_D(WBufferRenderer);
    if (d->textureProvider) {
        class TextureProviderCleanupJob : public QRunnable
        {
        public:
            TextureProviderCleanupJob(QObject *object) : m_object(object) { }
            void run() override {
                delete m_object;
            }
            QObject *m_object;
        };

        d->textureProvider->invalidate();
        // Delay clean the textures on the next render after.
        // Only schedule render job if window is still valid
        if (window()) {
            window()->scheduleRenderJob(new TextureProviderCleanupJob(d->textureProvider.release()),
                                        QQuickWindow::AfterRenderingStage);
        } else {
            // Window is being destroyed, clean up immediately
            d->textureProvider.reset();
        }
    }
}

void WBufferRenderer::ensureRenderer(QSGRenderContext *rc)
{
    Q_D(WBufferRenderer);
    if (!d->renderer) {
        if (d->isRootItem(d->source)) {
            d->renderer = QQuickWindowPrivate::get(window())->renderer;
            d->selfManagedRenderer = false;
        } else {
            auto rootNode = WQmlHelper::getRootNode(d->source);
            Q_ASSERT(rootNode);

            auto dr = qobject_cast<QSGDefaultRenderContext*>(rc);
            const bool useDepth = dr ? dr->useDepthBufferFor2D() : false;
            const auto renderMode = useDepth ? QSGRendererInterface::RenderMode2D
                                             : QSGRendererInterface::RenderMode2DNoDepthBuffer;
            d->renderer = rc->createRenderer(renderMode);
            d->selfManagedRenderer = true;
            // refFromEffectItem provides this Qt-owned root and its dirty
            // notifications. Borrow it without reparenting nodes; only the
            // renderer and its separate damage tree belong to this source.
            d->renderer->setRootNode(rootNode);

            d->renderer->setClearColor(d->clearColor);
        }

        if (d->renderer) {
            // The primary renderer is borrowed from the window, so this
            // connection is the only place every output (and every layer)
            // learns about scene changes. Without a tracker that feedback is
            // what keeps the compositor out of a redraw-every-frame loop while
            // still repainting on real changes.
            QObject::connect(d->renderer, &QSGRenderer::sceneGraphChanged,
                             this, &WBufferRenderer::notifySceneGraphChanged);
            d->batchRenderer = dynamic_cast<WSGBatchRenderer::Renderer*>(d->renderer);
        }
    }

    syncDamageTracker();
}

// Aligns the batch renderer's damage mode with the runtime configuration and
// registers this renderer's viewport on the current tracker. setDamageMode()
// rebuilds the tracker when tracking is turned on, so this runs on every
// setup/settle instead of only when the renderer is created.
void WBufferRenderer::syncDamageTracker()
{
    Q_D(WBufferRenderer);
    auto viewport = d->viewport.lock();
    if (!d->batchRenderer || !viewport)
        return;

    const auto mode = WSGBatchRenderer::Renderer::defaultDamageMode();
    const bool wasTracking =
        d->batchRenderer->damageMode() != WSGBatchRenderer::Renderer::DamageMode::Off;
    if (d->batchRenderer->damageMode() != mode)
        d->batchRenderer->setDamageMode(mode);
    // addViewport() is idempotent and shared trackers can be rebuilt by
    // another renderer, so ask the tracker instead of caching "already
    // registered" here. Only a newly registered viewport needs the one-off
    // full frame after enabling tracking.
    if (auto *tracker = d->batchRenderer->damageTracker()) {
        if (tracker->addViewport(viewport) && !wasTracking)
            markFullDamage();
    }
}

// Decision step: commit the tracker's pending damage into the viewport and
// report whether anything needs a frame. Callers must run it before starting a
// cycle; render() asserts that a settle happened since the previous render.
bool WBufferRenderer::settleDamage()
{
    WBufferRendererPrivate::settleDamage({ this });
    return isDirty();
}

void WBufferRendererPrivate::settleDamage(const QList<WBufferRenderer *> &buffers, bool redrawRequested)
{
    QList<WSGBatchRenderer::Renderer *> renderers;
    for (auto *buffer : buffers) {
        auto *d = buffer->d_func();
        auto viewport = d->viewport.lock();
        if (!viewport)
            continue;
        d->state.consumedViewportFrameIndex = viewport->frameIndex();
        buffer->ensureRenderer(QQuickWindowPrivate::get(buffer->window())->context);
        auto *batch = d->batchRenderer;
        if (batch && batch->damageTracker()) {
            if (!renderers.contains(batch)) {
                batch->setDevicePixelRatio(buffer->window()->effectiveDevicePixelRatio());
                renderers.append(batch);
            }
        } else {
            // Without a tracker, deferred nodes only run once a draw is scheduled.
            d->sceneDirty |= redrawRequested;
            if (d->sceneDirty && !d->isSoftwareRenderer())
                buffer->markFullDamage();
        }
    }

    // Outputs can share a renderer, and layer preprocessing can dirty the main tree.
    for (auto *batch : std::as_const(renderers))
        batch->preprocessForDamage();
    for (auto *batch : std::as_const(renderers))
        batch->damageTracker()->commit();
}

bool WBufferRenderer::damageIsSettled() const
{
    Q_D(const WBufferRenderer);
    auto viewport = d->viewport.lock();
    if (!viewport)
        return false;
    return viewport->frameIndex() == d->state.consumedViewportFrameIndex;
}

bool WBufferRenderer::isDirty() const
{
    Q_D(const WBufferRenderer);
    // The Qt software renderer tracks node repaints itself. A scene change
    // must still schedule a frame, but must not turn the whole target dirty.
    if (d->isSoftwareRenderer() && d->sceneDirty)
        return true;
    return !damage().isEmpty();
}

WDamageRegion WBufferRenderer::damage() const
{
    Q_D(const WBufferRenderer);
    auto viewport = d->viewport.lock();
    if (!viewport)
        return {};

    const QSize size = d->pixelSize;
    if (size.isEmpty())
        return {};

    return damageForTarget(*viewport, sceneToBufferTransform(size), size);
}

void WBufferRenderer::notifySceneGraphChanged()
{
    Q_D(WBufferRenderer);
    d->sceneDirty = true;
    Q_EMIT sceneGraphChanged();
    if (d->isSoftwareRenderer())
        return;
    if (!d->batchRenderer
        || d->batchRenderer->damageMode() == WSGBatchRenderer::Renderer::DamageMode::Off) {
        markFullDamage();
    }
}

void WBufferRenderer::setPixelSize(const QSize &pixelSize)
{
    Q_D(WBufferRenderer);
    if (d->pixelSize == pixelSize)
        return;
    d->pixelSize = pixelSize;
    markFullDamage();
}

QSize WBufferRenderer::pixelSize() const
{
    Q_D(const WBufferRenderer);
    return d->pixelSize;
}

void WBufferRenderer::setDevicePixelRatio(qreal devicePixelRatio)
{
    Q_D(WBufferRenderer);
    if (qFuzzyCompare(d->devicePixelRatio, devicePixelRatio))
        return;
    d->devicePixelRatio = devicePixelRatio;
    markFullDamage();
    Q_EMIT devicePixelRatioChanged();
}

QMatrix4x4 WBufferRenderer::sceneToBufferTransform(const QSize &pixelSize) const
{
    Q_D(const WBufferRenderer);
    auto viewport = d->viewport.lock();
    Q_ASSERT(viewport);
    return sceneToBufferTransform(viewport->renderMatrix(), viewport->sourceRect(),
                                  viewport->targetRect(), pixelSize, d->devicePixelRatio);
}

QMatrix4x4 WBufferRenderer::sceneToBufferTransform(const QMatrix4x4 &renderMatrix,
                                                  const QRectF &sourceRect,
                                                  const QRectF &targetRect,
                                                  const QSize &pixelSize,
                                                  qreal devicePixelRatio)
{
    QMatrix4x4 scale;
    scale.scale(devicePixelRatio, devicePixelRatio);
    const QMatrix4x4 inputMap(inputMapToOutput(sourceRect, targetRect, pixelSize, devicePixelRatio));
    return scale * (inputMap * renderMatrix);
}

void WBufferRenderer::markFullDamage()
{
    Q_D(WBufferRenderer);
    if (auto viewport = d->viewport.lock())
        viewport->markFull();
}

WAYLIB_SERVER_END_NAMESPACE

