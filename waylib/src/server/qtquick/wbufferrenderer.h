// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wglobal.h>
#include <wlr_fwd.h>
#include <wpixmanregion.h>

#include <QQuickItem>
#include <QTransform>

#include <memory>

QT_BEGIN_NAMESPACE
class QRhiTexture;
class QSGRenderContext;
class QSGRenderer;
QT_END_NAMESPACE

WAYLIB_SERVER_BEGIN_NAMESPACE

namespace WSGBatchRenderer {
class Renderer;
}

class WBufferRendererPrivate;
class WOutput;
class WOutputViewportPrivate;
class WSGTextureProvider;
class WSGViewport;

// Draws an attached scene sub-tree into a caller-provided buffer.
//
// The renderer owns the scene damage state (the viewport the damage tracker
// commits into) and knows how to draw one frame into a target, but it does not
// own the target. Where the buffer comes from — an output swapchain, a layer
// pool or a capture client — is the caller's business:
//
//  * WOutputBufferRenderer (waylib internal) adds the output swapchain and the
//    buffer-age damage ring the compositor needs on top of this;
//  * the ext-image-copy-capture source draws straight into the buffer a client
//    handed it.
//
// The caller must keep @c target locked for the whole beginRender() …
// endRender() cycle; this class never locks or releases it.
class WAYLIB_SERVER_EXPORT WBufferRenderer : public QQuickItem
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(WBufferRenderer)
    friend class WOutputRenderWindow;
    friend class WOutputRenderWindowPrivate;
    friend class OutputHelper;
    friend class WOutputViewport;
    friend class WOutputViewportPrivate;
    friend class WOutputBufferRenderer;
    friend class WExtImageCaptureSourceV1Impl;

public:
    explicit WBufferRenderer(QQuickItem *parent = nullptr);
    ~WBufferRenderer() override;

    WOutput *output() const;
    void setOutput(WOutput *output);

    QQuickItem *source() const;

    void setPixelSize(const QSize &pixelSize);
    QSize pixelSize() const;

    void setDevicePixelRatio(qreal devicePixelRatio);
    qreal devicePixelRatio() const;

    QTransform inputMapToOutput() const;
    QMatrix4x4 sceneToBufferTransform() const;

    bool cacheBuffer() const;
    void setCacheBuffer(bool newCacheBuffer);

    void lockCacheBuffer(QObject *owner);
    void unlockCacheBuffer(QObject *owner);

    QColor clearColor() const;
    void setClearColor(const QColor &clearColor);

    QSGRenderer *renderer() const;
    WSGBatchRenderer::Renderer *batchRenderer() const;
    const QMatrix4x4 &currentWorldTransform() const;
    wlr_buffer *currentBuffer() const;
    wlr_buffer *lastBuffer() const;

    // Scene damage to repaint, as committed by the damage tracker into this
    // renderer's viewport by settleDamage(). render() consumes it; the
    // flush/render regions below are what the cycle produced (scene
    // coordinates; map with sceneToBufferTransform() for target pixels).
    const WDamageRegion &lastFlushRegion() const;
    const WDamageRegion &lastRenderRegion() const;

    QRhiTexture *currentRenderTarget() const;
    bool isColorPreserved() const;

    // One draw cycle into @p target. The scene damage comes from the tracked
    // viewport and must have been settled by settleDamage() since the previous
    // cycle (render() asserts it). The render target is acquired first, so a
    // false return leaves no cycle state behind.
    bool beginRender(wlr_buffer *target, WGlobal::ColorLoadPolicy mode);
    // Draws the cycle started by beginRender(). @p bufferAgeDamage is what the
    // target still shows from its last use (target pixels; the swapchain
    // renderer gets it from its damage ring). It defaults to full, which is
    // what an offscreen target without any history needs.
    void render(const WDamageRegion &bufferAgeDamage = WDamageRegion(true));
    // Ends the cycle: consumes the viewport damage (when the frame is
    // presented) and releases the target state. The caller still owns (and
    // unlocks) the buffer. Subclasses that commit the target to an output
    // extend this with their presentation.
    virtual void endRender(bool framePresented = true);

    // Decision step: commits the tracker's pending scene damage into this
    // renderer's viewport and reports whether a frame is needed. Must run
    // before starting a cycle: render() asserts that the viewport was settled
    // after the previous render, so a skipped settle fails loudly.
    bool settleDamage();

    bool isTextureProvider() const override;
    QSGTextureProvider *textureProvider() const override;
    WSGTextureProvider *wTextureProvider() const;

    static QTransform inputMapToOutput(const QRectF &sourceRect, const QRectF &targetRect,
                                       const QSize &pixelSize, qreal devicePixelRatio);
    static QMatrix4x4 sceneToBufferTransform(const QMatrix4x4 &renderMatrix,
                                             const QRectF &sourceRect,
                                             const QRectF &targetRect,
                                             const QSize &pixelSize,
                                             qreal devicePixelRatio);

Q_SIGNALS:
    void sceneGraphChanged();
    void devicePixelRatioChanged();
    void cacheBufferChanged();
    void beforeRendering();
    void afterRendering();

protected:
    void componentComplete() override;

private:
    // In-library plumbing. WOutputViewport binds the viewport, the output
    // helper and the capture source both drive settleDamage(), and the capture
    // source attaches its own viewport; none of it is part of the public
    // contract.
    std::weak_ptr<WSGViewport> viewport() const;
    void attachViewport(std::weak_ptr<WSGViewport> viewport,
                        QQuickItem *source = nullptr, bool hideSource = false);
    void detachViewport();
    void ensureRenderer(QSGRenderContext *rc);
    void syncDamageTracker();
    void markFullDamage();
    void notifySceneGraphChanged();

    void updateTextureProvider();
    void cleanTextureProvider();

    Q_SLOT void invalidateSceneGraph();
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;
    void releaseResources() override;
};

WAYLIB_SERVER_END_NAMESPACE
