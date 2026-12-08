// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wglobal.h>
#include <wlr_fwd.h>
#include <wpixmanregion.h>

#include <QQuickItem>
#include <QTransform>
#include <wtextureproviderprovider.h>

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

class WAYLIB_SERVER_EXPORT WBufferRenderer : public QQuickItem, public WTextureProviderProvider
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(WBufferRenderer)

public:
    explicit WBufferRenderer(QQuickItem *parent = nullptr);
    ~WBufferRenderer() override;

    WOutput *output() const;
    void setOutput(WOutput *output);

    std::weak_ptr<WSGViewport> viewport() const;
    QQuickItem *source() const;
    void attachViewport(std::weak_ptr<WSGViewport> viewport,
                        QQuickItem *source = nullptr, bool hideSource = false);
    void detachViewport();

    void setPixelSize(const QSize &pixelSize);
    QSize pixelSize() const;

    void setDevicePixelRatio(qreal devicePixelRatio);
    qreal devicePixelRatio() const;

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
    QSize currentBufferSize() const;
    wlr_buffer *lastBuffer() const;
    QSize lastBufferSize() const;

    const WDamageRegion &lastFlushRegion() const;
    const WDamageRegion &lastRenderRegion() const;

    QRhiTexture *currentRenderTarget() const;
    bool isColorPreserved() const;

    bool beginRender(wlr_buffer *target, WGlobal::ColorLoadPolicy mode);
    void render(const WDamageRegion &bufferAgeDamage = WDamageRegion(true));
    virtual void endRender();

    bool settleDamage();
    bool damageIsSettled() const;
    bool isDirty() const;
    WDamageRegion damage() const;
    void markFullDamage();

    bool isTextureProvider() const override;
    QSGTextureProvider *textureProvider() const override;
    WSGTextureProvider *wTextureProvider() const override;
    WOutputRenderWindow *outputRenderWindow() const override;

    QTransform inputMapToOutput(const QSize &pixelSize) const;
    static QTransform inputMapToOutput(const QRectF &sourceRect, const QRectF &targetRect,
                                       const QSize &pixelSize, qreal devicePixelRatio);

    QMatrix4x4 sceneToBufferTransform(const QSize &pixelSize) const;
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
    void updateTextureProvider();

    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;
    Q_SLOT void invalidateSceneGraph();
    void releaseResources() override;
    void cleanTextureProvider();
    void ensureRenderer(QSGRenderContext *rc);
    void syncDamageTracker();
    void notifySceneGraphChanged();
};

WAYLIB_SERVER_END_NAMESPACE
