// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wglobal.h>

#include <QColor>
#include <QList>
#include <QQuickItem>
#include <QTimer>
#include "wpixmanregion.h"
#include <QVector>

QT_BEGIN_NAMESPACE
class QSGNode;
QT_END_NAMESPACE

WAYLIB_SERVER_BEGIN_NAMESPACE

class WOutputViewport;
class WOutputLayer;

// Fade history for the highlight layer. Not part of damage tracking.
class WRegionOverlay
{
public:
    // Default residual time for a damage rectangle in the highlight layer.
    // Longer than the ~330ms cursor blink interval so a blinking cursor stays
    // visible; treeland-debug can override both this and the colors.
    static constexpr int defaultFadeOutMs = 500;

    void setFadeOutMs(int ms);
    int fadeOutMs() const;
    void setFillColor(const QColor &color);
    QColor fillColor() const;
    void setBorderColor(const QColor &color);
    QColor borderColor() const;

    struct Entry {
        WPixmanRegion region;
        WPixmanRegion renderRegion;
        qint64 whenMs = 0;
        bool full = false;
        bool renderFull = false;
    };

    struct OverlayRect {
        QRect rect;
        QColor fill;
        QColor border;
    };

    // Flush damage is drawn as a solid fill and render damage as a hollow
    // outline. Both share entries so they fade together; render quads are
    // drawn on top of the flush quads.
    struct OverlayQuads {
        QVector<OverlayRect> flush;
        QVector<OverlayRect> render;
    };

    static qint64 nowMs();

    void addFrame(const WDamageRegion &flush, const WDamageRegion &render, qint64 now = nowMs());
    void addFrame(const WPixmanRegion &content, bool full, qint64 now = nowMs())
    {
        addFrame(WDamageRegion(content, full), WDamageRegion(content, full), now);
    }
    void expire(qint64 now = nowMs());
    void clear() { m_entries.clear(); }
    bool needsAnotherFrame() const { return !m_entries.isEmpty(); }

    const QList<Entry> &entries() const { return m_entries; }
    qint64 currentTimeMs() const { return m_nowMs; }
    OverlayQuads overlayRects(const QRect &outputRect, qint64 now = nowMs()) const;
    OverlayQuads overlayRects(const QRect &outputRect, const QPoint &origin,
                              qint64 now = nowMs()) const;

private:
    void rebuildEntries(qint64 now);
    float alphaFor(const Entry &e, qint64 now) const;

    QList<Entry> m_entries;
    qint64 m_nowMs = 0;
    int m_fadeOutMs = defaultFadeOutMs;
    QColor m_fillColor = QColor(255, 0, 0, 128);
    QColor m_borderColor = QColor(0, 0, 255, 128);
};

// OutputLayer host. Damage quads are QSGSimpleRectNode children,
// sized to the overlay AABB so the layer buffer is not fullscreen.
// force+keepLayer: DRM overlay when possible; otherwise a shadow copy.
// Never extraRenderSource onto the preserved primary buffer.
class WRegionHighlightItem : public QQuickItem
{
    Q_OBJECT

public:
    explicit WRegionHighlightItem(WOutputViewport *viewport, QQuickItem *parent);
    void addFrame(const WDamageRegion &flush, const WDamageRegion &render);
    void addFrame(const WPixmanRegion &content, bool full)
    {
        addFrame(WDamageRegion(content, full), WDamageRegion(content, full));
    }
    void sync();
    WRegionOverlay *overlay() { return &m_overlay; }
    const WRegionOverlay *overlay() const { return &m_overlay; }

    // Process-wide appearance of the overlay. Each item reads these on every
    // sync, so a change lands on the next rendered frame; WOutputRenderWindow
    // only forwards treeland-debug's settings here.
    static void setHighlightColor(const QColor &color);
    static QColor highlightColor();
    static void setOutlineColor(const QColor &color);
    static QColor outlineColor();
    static void setFadeOutMs(int ms);
    static int fadeOutMs();

private:
    void hide();
    void setLayerEnabled(bool on);
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

    WOutputViewport *m_viewport = nullptr;
    WOutputLayer *m_layer = nullptr;
    WRegionOverlay m_overlay;
    // Wakes the overlay once the last entry has faded: without a frame the
    // layer keeps its last pixels and the quads stay visible forever.
    QTimer m_fadeTimer;
    QVector<WRegionOverlay::OverlayRect> m_quads;
    QVector<WRegionOverlay::OverlayRect> m_renderQuads;
    bool m_wantLayer = false;
};

WAYLIB_SERVER_END_NAMESPACE
