// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "private/wregionhighlightitem_p.h"
#include "woutputlayer.h"
#include "woutputviewport.h"
#include "woutputrenderwindow.h"
#include "wayliblogging.h"
#include "wsgdamagelog_p.h"
#include <private/qquickitem_p.h>
#include <private/qsgadaptationlayer_p.h>
#include <private/qsgcontext_p.h>

#include <QDebug>
#include <QElapsedTimer>
#include <QQmlContext>
#include <QQmlEngine>
#include <QSGNode>
#include <QSGSimpleRectNode>
#include <QVector>
#include <algorithm>

WAYLIB_SERVER_BEGIN_NAMESPACE

namespace {

// Shared by every output's overlay: there is one highlight configuration for
// the whole compositor, not one per window.
struct HighlightAppearance
{
    QColor fill = QColor(255, 0, 0, 128);
    QColor border = QColor(0, 0, 255, 128);
    int fadeOutMs = WRegionOverlay::defaultFadeOutMs;
};

} // namespace

Q_GLOBAL_STATIC(HighlightAppearance, highlightAppearance)

namespace {

// The per-frame log only needs rects; colors would drown the damage geometry.
QList<QRect> rectList(const QVector<WRegionOverlay::OverlayRect> &quads)
{
    QList<QRect> rects;
    rects.reserve(quads.size());
    for (const auto &quad : quads)
        rects.append(quad.rect);
    return rects;
}

// The configured base color carries the overlay's own alpha (default red at
// 50%, matching wlr_scene's highlight); the fade only scales it.
QColor colorWithFade(const QColor &base, float fade)
{
    QColor color = base;
    color.setAlphaF(qBound(0.0f, base.alphaF() * fade, 1.0f));
    return color;
}

} // namespace

void WRegionOverlay::setFadeOutMs(int ms)
{
    m_fadeOutMs = qMax(1, ms);
}

int WRegionOverlay::fadeOutMs() const
{
    return m_fadeOutMs;
}

void WRegionOverlay::setFillColor(const QColor &color)
{
    if (color.isValid())
        m_fillColor = color;
}

QColor WRegionOverlay::fillColor() const
{
    return m_fillColor;
}

void WRegionOverlay::setBorderColor(const QColor &color)
{
    if (color.isValid())
        m_borderColor = color;
}

QColor WRegionOverlay::borderColor() const
{
    return m_borderColor;
}

qint64 WRegionOverlay::nowMs()
{
    static const qint64 origin = [] {
        QElapsedTimer t;
        t.start();
        return t.msecsSinceReference();
    }();
    QElapsedTimer t;
    t.start();
    return t.msecsSinceReference() - origin;
}

float WRegionOverlay::alphaFor(const Entry &e, qint64 now) const
{
    const qint64 age = qMax(qint64(0), now - e.whenMs);
    if (age >= m_fadeOutMs)
        return 0.0f;
    return 1.0f - float(age) / float(m_fadeOutMs);
}

void WRegionOverlay::rebuildEntries(qint64 now)
{
    WPixmanRegion acc;
    bool accFull = false;
    WPixmanRegion renderAcc;
    bool renderAccFull = false;
    QList<Entry> kept;
    kept.reserve(m_entries.size());

    for (Entry &e : m_entries) {
        if (!accFull) {
            if (e.full) {
                accFull = true;
                acc.clear();
            } else {
                e.region -= acc;
                acc += e.region;
            }
        } else {
            e.region.clear();
            e.full = false;
        }
        if (!renderAccFull) {
            if (e.renderFull) {
                renderAccFull = true;
                renderAcc.clear();
            } else {
                e.renderRegion -= renderAcc;
                renderAcc += e.renderRegion;
            }
        } else {
            e.renderRegion.clear();
            e.renderFull = false;
        }

        const bool expired = (now - e.whenMs) >= m_fadeOutMs
            || ((!e.full && e.region.isEmpty())
                && (!e.renderFull && e.renderRegion.isEmpty()));
        if (!expired)
            kept.append(std::move(e));
    }

    m_entries = std::move(kept);
    m_nowMs = now;
}

void WRegionOverlay::addFrame(const WDamageRegion &flush, const WDamageRegion &render, qint64 now)
{
    if (flush.isFull || !flush.region.isEmpty()
        || render.isFull || !render.region.isEmpty()) {
        Entry e;
        e.region = flush.isFull ? WPixmanRegion() : flush.region;
        e.whenMs = now;
        e.full = flush.isFull;
        e.renderRegion = render.isFull ? WPixmanRegion() : render.region;
        e.renderFull = render.isFull;
        m_entries.prepend(e);
    }
    rebuildEntries(now);
}

void WRegionOverlay::expire(qint64 now)
{
    rebuildEntries(now);
}

static void appendRegionQuads(QVector<WRegionOverlay::OverlayRect> &out,
                              const WPixmanRegion &region, bool full,
                              const QRect &outputRect, const QPoint &sceneOrigin,
                              const QColor &fill, const QColor &border)
{
    if (full) {
        if (outputRect.isEmpty())
            return;
        WRegionOverlay::OverlayRect quad;
        quad.rect = outputRect;
        quad.fill = fill;
        quad.border = border;
        out.append(quad);
        return;
    }
    int count = 0;
    const pixman_box32_t *boxes = region.rectangles(&count);
    for (int i = 0; i < count && boxes; ++i) {
        const QRect rect(boxes[i].x1, boxes[i].y1,
                         boxes[i].x2 - boxes[i].x1, boxes[i].y2 - boxes[i].y1);
        if (rect.isEmpty())
            continue;
        WRegionOverlay::OverlayRect quad;
        // Regions arrive in scene coordinates; the item is pinned at the
        // viewport's parent-local position, so its node rects must be relative
        // to the viewport's scene origin.
        quad.rect = rect.translated(-sceneOrigin);
        quad.fill = fill;
        quad.border = border;
        out.append(quad);
    }
}

WRegionOverlay::OverlayQuads WRegionOverlay::overlayRects(const QRect &outputRect,
                                                          qint64 now) const
{
    return overlayRects(outputRect, QPoint(), now);
}

WRegionOverlay::OverlayQuads WRegionOverlay::overlayRects(const QRect &outputRect,
                                                          const QPoint &sceneOrigin,
                                                          qint64 now) const
{
    OverlayQuads out;
    // Overlapping fade entries must not blend the same translucent fill twice
    // (the overlap would darken over the fade window). The strongest entry
    // owns its pixels; weaker ones only contribute the area nobody claimed.
    QVector<const Entry *> order;
    order.reserve(m_entries.size());
    for (const Entry &e : m_entries) {
        if (alphaFor(e, now) > 0.0f)
            order.append(&e);
    }
    if (order.isEmpty())
        return out;
    std::sort(order.begin(), order.end(), [this, now](const Entry *a, const Entry *b) {
        return alphaFor(*a, now) > alphaFor(*b, now);
    });
    WPixmanRegion covered;
    WPixmanRegion coveredRender;
    bool flushFullDone = false;
    bool renderFullDone = false;
    for (const Entry *e : order) {
        const float alpha = alphaFor(*e, now);
        const QColor fill = colorWithFade(m_fillColor, alpha);
        const QColor border = colorWithFade(m_borderColor, alpha);
        if (e->full) {
            if (!flushFullDone) {
                appendRegionQuads(out.flush, WPixmanRegion(), true, outputRect, sceneOrigin,
                                  fill, fill);
                flushFullDone = true;
            }
        } else if (!flushFullDone) {
            const WPixmanRegion part = e->region - covered;
            if (!part.isEmpty())
                appendRegionQuads(out.flush, part, false, outputRect, sceneOrigin, fill, fill);
            covered += e->region;
        }
        if (e->renderFull) {
            if (!renderFullDone) {
                appendRegionQuads(out.render, WPixmanRegion(), true, outputRect, sceneOrigin,
                                  Qt::transparent, border);
                renderFullDone = true;
            }
        } else if (!renderFullDone) {
            const WPixmanRegion part = e->renderRegion - coveredRender;
            if (!part.isEmpty())
                appendRegionQuads(out.render, part, false, outputRect, sceneOrigin,
                                  Qt::transparent, border);
            coveredRender += e->renderRegion;
        }
    }
    return out;
}

WRegionHighlightItem::WRegionHighlightItem(WOutputViewport *viewport, QQuickItem *parent)
    : QQuickItem(parent)
    , m_viewport(viewport)
{
    Q_ASSERT(viewport);
    Q_ASSERT(parent);
    setObjectName(QStringLiteral("damageHighlight"));
    setFlag(ItemHasContents);
    setZ(1000000);
    setVisible(false);
    setAcceptedMouseButtons(Qt::NoButton);
    setAcceptTouchEvents(false);
    setAcceptHoverEvents(false);
    if (auto *ctx = qmlContext(parent))
        QQmlEngine::setContextForObject(this, ctx);

    m_layer = WOutputLayer::qmlAttachedProperties(this);
    // keepLayer: do not drop the overlay if the DRM plane is rejected.
    // force: software fallback must use the shadow copy, never extraRenderSource
    // onto the preserved primary buffer (that would dirty its damage ring).
    m_layer->setKeepLayer(true);
    // Clear every repaint: recycled swapchain images keep last-use pixels,
    // so blending the current quads (alpha <= 0.5) on top with SourceOver
    // would otherwise accumulate coat over coat and the overlay would
    // saturate to opaque red within a few frames. Note this item deliberately
    // does not repaint every frame: sync() only marks it dirty when the quad
    // set changed, so the fade does not keep the compositor awake by itself.
    m_layer->setColorLoadPolicy(WGlobal::ColorLoadPolicy::Clear);
    m_layer->setForce(true);
    m_layer->setZ(1000000);
    m_layer->setOutputs({ viewport });

    // update() dirties the item; the layer renderer records the resulting
    // damage, so inspectSceneAndScheduleFrames() schedules the frame that
    // lets sync() clear the expired quads.
    m_fadeTimer.setSingleShot(true);
    connect(&m_fadeTimer, &QTimer::timeout, this, &WRegionHighlightItem::update);
}

void WRegionHighlightItem::addFrame(const WDamageRegion &flush, const WDamageRegion &render)
{
    m_overlay.addFrame(flush, render);
    // Start (or push back) a single wake-up after the last entry expires. The
    // overlay only repaints when its quad set changes, so without this the
    // faded-out quads would stay on screen until unrelated damage repaints
    // the layer.
    m_fadeTimer.start(m_overlay.fadeOutMs() + 16);
}

void WRegionHighlightItem::setHighlightColor(const QColor &color)
{
    if (color.isValid())
        highlightAppearance()->fill = color;
}

QColor WRegionHighlightItem::highlightColor()
{
    return highlightAppearance()->fill;
}

void WRegionHighlightItem::setOutlineColor(const QColor &color)
{
    if (color.isValid())
        highlightAppearance()->border = color;
}

QColor WRegionHighlightItem::outlineColor()
{
    return highlightAppearance()->border;
}

void WRegionHighlightItem::setFadeOutMs(int ms)
{
    highlightAppearance()->fadeOutMs = qBound(1, ms, 60000);
}

int WRegionHighlightItem::fadeOutMs()
{
    return highlightAppearance()->fadeOutMs;
}

void WRegionHighlightItem::setLayerEnabled(bool on)
{
    if (!m_layer || m_wantLayer == on)
        return;
    m_wantLayer = on;
    if (m_layer->enabled() != on)
        m_layer->setEnabled(on);
}

void WRegionHighlightItem::hide()
{
    if (!m_quads.isEmpty() || !m_renderQuads.isEmpty()) {
        // Clear the quads and repaint once with the layer still enabled: the
        // render pass then draws an empty (cleared) layer buffer. Disabling the
        // layer here would leave the last red buffer on the plane.
        m_quads.clear();
        m_renderQuads.clear();
        setVisible(true);
        setLayerEnabled(true);
        update();
        return;
    }
    // The cleared frame has been drawn. Dropping the now-transparent layer
    // changes nothing on screen, so this second step needs no frame.
    if (isVisible())
        setVisible(false);
    setLayerEnabled(false);
}

void WRegionHighlightItem::sync()
{
    auto *win = qobject_cast<WOutputRenderWindow*>(window());
    if (!m_viewport || !win
        || win->damageVisual() != WOutputRenderWindow::DamageVisual::Highlight) {
        m_overlay.expire();
        m_overlay.clear();
        hide();
        return;
    }

    // Entries and lastRenderRegion() are scene-logical; keep the quads in
    // the same space. Device conversion happens only at damage-ring write.
    const QRect output(0, 0,
                       qMax(1, qRound(m_viewport->width())),
                       qMax(1, qRound(m_viewport->height())));
    const QPointF viewportPosition = m_viewport->position();
    // The overlay item is a child of the output item (the viewport's parent),
    // while damage regions are in scene coordinates. Subtract the viewport's
    // scene origin, not just its parent-local position, so non-origin outputs
    // do not translate the quads twice.
    QQuickItem *viewportParent = m_viewport->parentItem();
    const QPointF sceneOrigin = viewportParent
        ? viewportParent->mapToScene(viewportPosition)
        : m_viewport->mapToScene(QPointF());
    // Read the process-wide appearance on every sync: treeland-debug changes
    // then apply to the next rendered frame without any per-output forwarding.
    m_overlay.setFillColor(highlightColor());
    m_overlay.setBorderColor(outlineColor());
    m_overlay.setFadeOutMs(fadeOutMs());
    const auto quads = m_overlay.overlayRects(output, sceneOrigin.toPoint());
    if (quads.flush.isEmpty() && quads.render.isEmpty()) {
        WSGDamageLog::debug() << "highlight: no overlay quads for" << output
                              << "- hiding";
        hide();
        return;
    }

    // A hidden item / disabled layer from an earlier hide() must come back
    // for new entries; otherwise the overlay would never show again after
    // one empty sync.
    if (!isVisible())
        setVisible(true);
    setLayerEnabled(true);
    // The item stays pinned at the viewport position within its parent at
    // full output size; the nodes carry viewport-local coordinates (scene
    // coordinates shifted by the viewport's scene origin), so item position
    // and node rects share one space.
    if (position() != viewportPosition)
        setPosition(viewportPosition);
    const QSizeF outputSize(output.width(), output.height());
    if (size() != outputSize)
        setSize(outputSize);

    auto allEmpty = [](const QVector<WRegionOverlay::OverlayRect> &v) {
        for (const auto &quad : v) {
            if (!quad.rect.isEmpty())
                return false;
        }
        return true;
    };
    if (allEmpty(quads.flush) && allEmpty(quads.render)) {
        WSGDamageLog::debug() << "highlight:" << quads.flush.size() + quads.render.size()
                              << "overlay quads cover no pixels";
        hide();
        return;
    }
    // Repaint only when the quad rectangles changed (alpha is ignored on
    // purpose): an unconditional update() here would dirty the scene every
    // frame, schedule another frame through sceneChanged, and keep the
    // compositor rendering at full rate for the whole fade window (a blinking
    // cursor alone would pin it there). The fade still advances on frames
    // rendered for other damage.
    // Compare geometry and RGB; the alpha is ignored on purpose so the fade
    // itself never schedules a repaint (that would pin the compositor for the
    // whole fade window). A color change from treeland-debug still repaints.
    auto sameQuads = [](const QVector<WRegionOverlay::OverlayRect> &a,
                        const QVector<WRegionOverlay::OverlayRect> &b) {
        if (a.size() != b.size())
            return false;
        for (int i = 0; i < a.size(); ++i) {
            if (a.at(i).rect != b.at(i).rect
                || a.at(i).fill.rgb() != b.at(i).fill.rgb()
                || a.at(i).border.rgb() != b.at(i).border.rgb()) {
                return false;
            }
        }
        return true;
    };
    if (sameQuads(quads.flush, m_quads) && sameQuads(quads.render, m_renderQuads) && isVisible())
        return;
    m_quads = quads.flush;
    m_renderQuads = quads.render;
    update();

    // Extract from the parent scene before becoming visible so the primary
    // pass cannot paint these rectangles into the main buffer.
    setLayerEnabled(true);
    if (!isVisible())
        setVisible(true);

    // The overlay quads are the damage regions this frame will show; log them
    // in scene-logical coordinates so they can be matched against a
    // `damage record` sidecar.
    WSGDamageLog::debug() << "highlight: showing" << quads.flush.size()
                        << "damage quads" << rectList(quads.flush) << quads.render.size()
                        << "render quads" << rectList(quads.render)
                        << "viewport" << output;
}

static void syncChildCount(QSGNode *parent, int count)
{
    while (parent->childCount() > count) {
        QSGNode *last = parent->lastChild();
        parent->removeChildNode(last);
        delete last;
    }
}

QSGNode *WRegionHighlightItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    if (m_quads.isEmpty() && m_renderQuads.isEmpty()) {
        delete oldNode;
        return nullptr;
    }

    // Two containers under one root: flush (solid fill) first, render
    // (hollow outline) on top. Each container keeps homogeneous
    // children so both lists reuse nodes by count.
    auto *root = static_cast<QSGNode*>(oldNode);
    auto *flushRoot = root ? static_cast<QSGNode*>(root->firstChild()) : nullptr;
    auto *renderRoot = flushRoot ? static_cast<QSGNode*>(flushRoot->nextSibling()) : nullptr;
    const bool shapeOk = root && root->childCount() == 2
        && flushRoot && flushRoot->type() == QSGNode::BasicNodeType
        && renderRoot && renderRoot->type() == QSGNode::BasicNodeType
        && !renderRoot->nextSibling();
    if (!shapeOk) {
        delete root;
        root = new QSGNode;
        root->appendChildNode(new QSGNode);
        root->appendChildNode(new QSGNode);
        flushRoot = static_cast<QSGNode*>(root->firstChild());
        renderRoot = static_cast<QSGNode*>(flushRoot->nextSibling());
    }

    syncChildCount(flushRoot, int(m_quads.size()));
    while (flushRoot->childCount() < m_quads.size())
        flushRoot->appendChildNode(new QSGSimpleRectNode);
    QSGNode *child = flushRoot->firstChild();
    for (const auto &quad : m_quads) {
        auto *rect = static_cast<QSGSimpleRectNode*>(child);
        rect->setRect(QRectF(quad.rect));
        rect->setColor(quad.fill);
        // Fade entries overlap while they age out; blending their alpha on
        // top of each other would darken the fill. Overwrite instead.
        if (QSGMaterial *material = rect->material())
            material->setFlag(QSGMaterial::Blending, false);
        child = child->nextSibling();
    }

    // QSGInternalRectangleNode comes from the scene graph context, which
    // picks the RHI or software implementation for the current backend.
    auto *renderContext = QQuickItemPrivate::get(this)->sceneGraphRenderContext();
    QSGContext *sgContext = renderContext ? renderContext->sceneGraphContext() : nullptr;
    const int wantRender = sgContext ? int(m_renderQuads.size()) : 0;
    syncChildCount(renderRoot, wantRender);
    if (sgContext) {
        while (renderRoot->childCount() < wantRender)
            renderRoot->appendChildNode(sgContext->createInternalRectangleNode());
    }
    Q_ASSERT(!sgContext || renderRoot->childCount() == wantRender);
    child = renderRoot->firstChild();
    for (const auto &quad : m_renderQuads) {
        if (!child)
            break;
        auto *rect = static_cast<QSGInternalRectangleNode*>(child);
        rect->setRect(QRectF(quad.rect));
        rect->setColor(Qt::transparent);
        rect->setPenColor(quad.border);
        rect->setPenWidth(2);
        // Unlike QSGSimpleRectNode, the setters only stage state; update()
        // is what marks the node dirty for the batch renderer.
        rect->update();
        child = child->nextSibling();
    }
    return root;
}

WAYLIB_SERVER_END_NAMESPACE
