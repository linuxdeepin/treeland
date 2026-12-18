// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "wsgviewport_p.h"

#include <QtGlobal>
#include <utility>
#include <QtNumeric>

WAYLIB_SERVER_BEGIN_NAMESPACE

static bool sameReal(qreal a, qreal b)
{
    return qFuzzyCompare(a + 1.0, b + 1.0);
}

static bool sameRectF(const QRectF &a, const QRectF &b)
{
    return a.isNull() == b.isNull()
        && sameReal(a.x(), b.x()) && sameReal(a.y(), b.y())
        && sameReal(a.width(), b.width()) && sameReal(a.height(), b.height());
}

static bool sameMatrix(const QMatrix4x4 &a, const QMatrix4x4 &b)
{
    const float *da = a.constData();
    const float *db = b.constData();
    for (int i = 0; i < 16; ++i) {
        if (!qFuzzyCompare(qreal(da[i]) + 1.0, qreal(db[i]) + 1.0))
            return false;
    }
    return true;
}

WSGViewport::WSGViewport() = default;

WSGViewport::~WSGViewport()
{
    for (const auto &entry : std::as_const(m_attachedDatas)) {
        if (entry.deleter)
            entry.deleter(entry.data);
    }
}

int WSGViewport::indexOfAttachedData(const void *owner) const
{
    for (int i = 0; i < m_attachedDatas.count(); ++i) {
        if (m_attachedDatas.at(i).owner == owner)
            return i;
    }
    return -1;
}

void WSGViewport::setRenderParameters(const QMatrix4x4 &renderMatrix,
                                      const QRectF &sourceRect,
                                      const QRectF &targetRect)
{
    if (sameMatrix(m_renderMatrix, renderMatrix)
        && sameRectF(m_sourceRect, sourceRect)
        && sameRectF(m_targetRect, targetRect))
        return;
    m_renderMatrix = renderMatrix;
    m_sourceRect = sourceRect;
    m_targetRect = targetRect;
    m_damageRegion = WDamageRegion(true);
}

const QMatrix4x4 &WSGViewport::renderMatrix() const
{
    return m_renderMatrix;
}

QRectF WSGViewport::sourceRect() const
{
    return m_sourceRect;
}

QRectF WSGViewport::targetRect() const
{
    return m_targetRect;
}

bool WSGViewport::isDirty() const
{
    if (m_damageRegion.isEmpty())
        return false;
    if (isFull() || !m_sourceRect.isValid())
        return true;

    bool invertible = false;
    const QMatrix4x4 fromSource = m_renderMatrix.inverted(&invertible);
    if (!invertible)
        return true;
    for (int i = 0; i < 16; ++i) {
        if (!qIsFinite(fromSource.constData()[i]))
            return true;
    }

    const QRectF sceneRectF = fromSource.mapRect(m_sourceRect);
    if (!qIsFinite(sceneRectF.left()) || !qIsFinite(sceneRectF.top())
        || !qIsFinite(sceneRectF.right()) || !qIsFinite(sceneRectF.bottom()))
        return true;
    return !(m_damageRegion.region & outerAligned(sceneRectF)).isEmpty();
}

void WSGViewport::markFull()
{
    m_damageRegion = WDamageRegion(true);
}

void WSGViewport::addDamage(const WDamageRegion &damage)
{
    m_damageRegion += damage;
}

void WSGViewport::finishFrame()
{
    m_damageRegion.clear();
    ++m_frameIndex;
}

QRect sceneOutputRectFor(const QMatrix4x4 &toBuffer, const QRectF &sourceRect,
                         const QSize &pixelSize)
{
    QRect extent;
    if (sourceRect.isValid())
        extent = outerAligned(sourceRect);

    bool invertible = false;
    const QMatrix4x4 fromBuffer = toBuffer.inverted(&invertible);
    if (invertible && !pixelSize.isEmpty()) {
        const QRectF bufferRect(QPointF(0, 0), QSizeF(pixelSize));
        const QRect mapped = outerAligned(fromBuffer.mapRect(bufferRect));
        if (!mapped.isEmpty())
            extent = extent.isEmpty() ? mapped : extent.united(mapped);
    }
    return extent;
}

WPixmanRegion redrawRegionForBackdropSamples(const WPixmanRegion &redraw,
                                            const QList<QRect> &samples)
{
    if (redraw.isEmpty() || samples.isEmpty())
        return redraw;

    WPixmanRegion grown = redraw;
    bool added = true;
    while (added) {
        added = false;
        for (const QRect &sample : samples) {
            // Bilinear filtering reads one pixel past the sample edge, so
            // touching it counts as overlapping.
            if (!grown.intersects(sample.adjusted(-1, -1, 1, 1)))
                continue;
            if ((WPixmanRegion(sample) - grown).isEmpty())
                continue;
            grown += sample;
            added = true;
        }
    }
    return grown;
}

QRect sceneRectToNativeScissor(const QMatrix4x4 &projectionWithNativeNDC,
                               const QRect &viewportRect, const QRectF &bbox)
{
    if (bbox.isEmpty())
        return { };

    const QMatrix4x4 &m = projectionWithNativeNDC;
    // Same mapping as updateClipState(): only axis-aligned (or 90°) orthographic.
    if (!qFuzzyIsNull(m(3, 0)) || !qFuzzyIsNull(m(3, 1)))
        return { };

    const bool noRotate = qFuzzyIsNull(m(0, 1)) && qFuzzyIsNull(m(1, 0));
    const bool isRotate90 = qFuzzyIsNull(m(0, 0)) && qFuzzyIsNull(m(1, 1));
    if (!noRotate && !isRotate90)
        return { };

    const qreal invW = qFuzzyIsNull(m(3, 3)) ? 1.0 : 1.0 / m(3, 3);
    qreal fx1, fy1, fx2, fy2;
    if (noRotate) {
        fx1 = (bbox.left() * m(0, 0) + m(0, 3)) * invW;
        fy1 = (bbox.bottom() * m(1, 1) + m(1, 3)) * invW;
        fx2 = (bbox.right() * m(0, 0) + m(0, 3)) * invW;
        fy2 = (bbox.top() * m(1, 1) + m(1, 3)) * invW;
    } else {
        fx1 = (bbox.bottom() * m(0, 1) + m(0, 3)) * invW;
        fy1 = (bbox.left() * m(1, 0) + m(1, 3)) * invW;
        fx2 = (bbox.top() * m(0, 1) + m(0, 3)) * invW;
        fy2 = (bbox.right() * m(1, 0) + m(1, 3)) * invW;
    }

    if (fx1 > fx2)
        qSwap(fx1, fx2);
    if (fy1 > fy2)
        qSwap(fy1, fy2);

    // Outward rounding: a 1px pad would draw the pass outside the damage it
    // was culled for, leaving the underlying blitter unrepainted there.
    // @p viewportRect is where the projection lands in the target, so it
    // contributes both the scale and the origin.
    const qint32 ix1 = viewportRect.x() + qFloor((fx1 + 1) * viewportRect.width() * qreal(0.5));
    const qint32 iy1 = viewportRect.y() + qFloor((fy1 + 1) * viewportRect.height() * qreal(0.5));
    const qint32 ix2 = viewportRect.x() + qCeil((fx2 + 1) * viewportRect.width() * qreal(0.5));
    const qint32 iy2 = viewportRect.y() + qCeil((fy2 + 1) * viewportRect.height() * qreal(0.5));
    QRect native(ix1, iy1, ix2 - ix1, iy2 - iy1);
    return native.intersected(viewportRect);
}

WAYLIB_SERVER_END_NAMESPACE
