// Copyright (C) 2023 JiDe Zhang <zhangjide@deepin.org>.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wglobal.h>
#include <wlr_fwd.h>
#include <QSGRenderNode>
#include <QPointer>
#include <QImage>
#include <QSGDynamicTexture>
#include <QMatrix4x4>
#include <QMargins>
#include <QString>

QT_BEGIN_NAMESPACE
class QQuickItem;
class QQuickWindow;
class QSGTexture;
QT_END_NAMESPACE

WAYLIB_SERVER_BEGIN_NAMESPACE

class WOutputRenderWindow;
class WAYLIB_SERVER_EXPORT WRenderBufferNode : public QSGRenderNode {
public:
    inline QSizeF size() const {
        return m_size;
    }
    QSGTexture *texture() const;

    ~WRenderBufferNode() override;

    static WRenderBufferNode *createRhiNode(QQuickItem *item);
    static WRenderBufferNode *createSoftwareNode(QQuickItem *item);
    // Drop window-parented blit managers while the imported GL context is still
    // alive. Call after QQuickRenderControl::invalidate() and before deleting it.
    static void destroyWindowDataManagers(QQuickWindow *window);

    QRectF rect() const override;
    RenderingFlags flags() const override;

    void resize(const QSizeF &size);
    void setContentItem(QQuickItem *item);

    typedef void(*TextureChangedNotifer)(WRenderBufferNode *node, void *data);
    void setTextureChangedCallback(TextureChangedNotifer callback, void *data);
    inline void doNotifyTextureChanged() {
        if (!m_renderCallback)
            return;
        m_renderCallback(this, m_callbackData);
    }
    virtual QImage toImage() const { return QImage(); }

    WOutputRenderWindow *renderWindow() const;
    qreal effectiveDevicePixelRatio() const;

    // QML id / objectName chain plus type, for damage logs (passwordField, …).
    QString debugLabel() const;

    // Blur kernel spread, in item pixels. Copied onto the damage graph
    // GeometryNode (needsBackdrop) so flush accumulate can dilate the damage
    // of a change; the copied texture/copy region is the item rect itself.
    void setDamageExpansion(const QMargins &margins);
    void setDamageExpansion(int px);
    QMargins damageExpansion() const { return m_damageExpansion; }

    // Debug: what this node copied and what it drew, captured on the last
    // render. The blur's input is the copy of the framebuffer taken in
    // render(), so a wrong or stale background can be traced to the exact
    // region and the exact texture even when the screen shows only the
    // blended result.
    struct CopyInfo {
        QPoint sourcePos;    // top-left of the copy in the render target
        QRect copyRect;      // the copied region, in render target pixels
        QSize targetSize;    // render target size
        QSize textureSize;   // the node's texture size in pixels
        QPointF scenePos;    // item position in the scene, device independent
        QSizeF itemSize;     // item size, device independent
        qreal devicePixelRatio = 1.0;
        QMargins expansion;
        QRect sampleRect;         // item rect + expansion, in target pixels
        QVector<QRect> scissors;  // the pass's scissor rects, empty = full pass
        bool hasContent = false;  // the effect content node existed
        bool valid = false;       // at least one render happened
    };
    CopyInfo copyInfo() const { return m_copyInfo; }

    // The QQuickItem this blitter belongs to, for scoping a debug dump.
    QQuickItem *debugItem() const { return m_item; }

    // The wlr_buffer behind this node's texture (the copy render()), or null
    // for nodes that do not blit into one.
    virtual wlr_buffer *debugBuffer() const { return nullptr; }

    // Every live blitter, for the debug dump. Render thread only.
    static QList<WRenderBufferNode *> liveNodes();
    // Dump each live node's cached texture to `dir` as PNG next to a
    // nodes.jsonl line with copyInfo(), so the blur's input can be inspected.
    // Must run on the render thread with the window's renderer idle (a
    // QQuickWindow AfterRenderingStage job): reading a dmabuf texture needs
    // the renderer's context.
    // When @p rootItem is set, only nodes whose item lies inside it (or is it)
    // are dumped.
    static int dumpTextures(QQuickWindow *window, const QString &dir,
                            QQuickItem *rootItem = nullptr);

protected:
    WRenderBufferNode(QQuickItem *item, QSGTexture *texture);

    QPointer<QQuickItem> m_item;
    QPointer<QQuickItem> m_content;
    QSizeF m_size;
    QRectF m_rect;
    QMatrix4x4 m_sceneMatrix;
    QMargins m_damageExpansion;
    QScopedPointer<QSGTexture> m_texture;
    TextureChangedNotifer m_renderCallback = nullptr;
    void *m_callbackData = nullptr;
    CopyInfo m_copyInfo;
};

WAYLIB_SERVER_END_NAMESPACE
