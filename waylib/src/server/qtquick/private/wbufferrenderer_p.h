// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wbufferrenderer.h"
#include "woutputrenderwindow.h"
#include "wrenderhelper.h"
#include "wsgviewport_p.h"

#include <wpointer.h>

#include <wsgtextureprovider.h>

#include <private/qquickitem_p.h>
#include <private/qsgrenderer_p.h>

#include <memory>

#include <wlr_all.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

class Q_DECL_HIDDEN WBufferRendererPrivate : public QQuickItemPrivate
{
    Q_DECLARE_PUBLIC(WBufferRenderer)
public:
    static void settleDamage(const QList<WBufferRenderer *> &buffers, bool redrawRequested = false);

    WBufferRendererPrivate()
        : cacheBuffer(true)
        , hideSource(false)
        , selfManagedRenderer(false)
    {
    }

    inline WOutputRenderWindow *renderWindow() const {
        return qobject_cast<WOutputRenderWindow *>(window);
    }

    inline bool shouldCacheBuffer() const {
        return cacheBuffer || !cacheBufferLocker.isEmpty();
    }

    inline bool isRootItem(const QQuickItem *source) const {
        return source == nullptr;
    }

    inline bool isSoftwareRenderer() const {
        // ensureRenderer() stores the batch-renderer cast in batchRenderer;
        // the window software renderer is the non-batch case.
        return renderer && !batchRenderer;
    }

    struct RenderState {
        QSGRenderContext *context = nullptr;
        QMatrix4x4 worldTransform;
        // Borrowed: the caller owns the buffer and keeps it locked.
        WBufferGuard target;
        WRenderHelper::RenderTarget renderTarget;
        QSGRenderTarget sgRenderTarget;
        // beginRender() redirected the GL default FBO to this target; the
        // matching endRender() must restore it.
        bool defaultFboRedirected = false;
        quint64 consumedViewportFrameIndex = -1;
    } state;

    WRenderHelper *renderHelper = nullptr;
    WPointer<wlr_buffer> lastBuffer;

    QPointer<WOutput> output;
    QSize pixelSize;
    qreal devicePixelRatio = 1.0;
    std::weak_ptr<WSGViewport> viewport;
    QPointer<QQuickItem> source;
    QSGRenderer *renderer = nullptr;
    WSGBatchRenderer::Renderer *batchRenderer = nullptr;
    QMetaObject::Connection sourceDestroyed;
    WDamageRegion lastFlushRegion;
    WDamageRegion lastRenderRegion;
    mutable std::unique_ptr<WSGTextureProvider> textureProvider;
    QColor clearColor = Qt::transparent;
    QList<QObject *> cacheBufferLocker;
    bool sceneDirty = true;

    uint cacheBuffer : 1;
    uint hideSource : 1;
    uint selfManagedRenderer : 1;
};

WAYLIB_SERVER_END_NAMESPACE
