// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "wsgviewport_p.h"

#include <QtGlobal>
#include <utility>
#include <QtNumeric>

WAYLIB_SERVER_BEGIN_NAMESPACE

static bool sameReal(qreal a, qreal b)
{
    return qFuzzyIsNull(a - b) || qFuzzyCompare(a, b);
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
        if (!sameReal(da[i], db[i]))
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

    markFull();

    bool invertible = false;
    const QMatrix4x4 fromSource = m_renderMatrix.inverted(&invertible);
    m_forceFullDamage = false;

    if (!invertible) {
        m_forceFullDamage = true;
        return;
    }

    m_sourceSceneRect = fromSource.mapRect(m_sourceRect);
    if (!qIsFinite(m_sourceSceneRect.left()) || !qIsFinite(m_sourceSceneRect.top())
        || !qIsFinite(m_sourceSceneRect.right()) || !qIsFinite(m_sourceSceneRect.bottom())) {
        m_forceFullDamage = true;
        return;
    }

    for (int i = 0; i < 16; ++i) {
        if (!qIsFinite(fromSource.constData()[i])) {
            m_forceFullDamage = true;
            return;
        }
    }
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
    return !m_validDamageRegion.isEmpty();
}

WDamageRegion WSGViewport::damageRegion() const
{
    return m_validDamageRegion;
}

bool WSGViewport::isFull() const
{
    return m_damageRegion.isFull;
}

void WSGViewport::markFull()
{
    m_damageRegion = WDamageRegion(true);
    m_validDamageRegion = m_damageRegion;
}

void WSGViewport::addDamage(const WDamageRegion &damage)
{
    if (m_damageRegion.isFull)
        return;
    m_damageRegion += damage;

    if (m_forceFullDamage || m_damageRegion.isFull) {
        m_validDamageRegion = m_damageRegion;
        return;
    }

    // Without valid render parameters (capture viewports and the cursor
    // viewport use the defaults) there is no scene rectangle to clip against;
    // keep the damage as-is instead of clipping it away to nothing.
    if (!m_sourceRect.isValid()) {
        m_validDamageRegion = m_damageRegion;
        return;
    }

    m_validDamageRegion = m_damageRegion.region & outerAligned(m_sourceSceneRect);
}

void WSGViewport::finishFrame()
{
    if (Q_UNLIKELY(!m_forceFullDamage)) {
        m_damageRegion.clear();
        m_validDamageRegion.clear();
    } else {
        Q_ASSERT(m_damageRegion.isFull);
    }
    ++m_frameIndex;
}

quint64 WSGViewport::frameIndex() const
{
    return m_frameIndex;
}

WAYLIB_SERVER_END_NAMESPACE
