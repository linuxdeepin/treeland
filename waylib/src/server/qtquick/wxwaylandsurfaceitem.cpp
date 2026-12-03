// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wxwaylandsurfaceitem.h"
#include "wsurfaceitem_p.h"
#include "wxwaylandsurface.h"
#include "wxwayland.h"

WAYLIB_SERVER_BEGIN_NAMESPACE

class Q_DECL_HIDDEN WXWaylandSurfaceItemPrivate : public WSurfaceItemPrivate
{
    Q_DECLARE_PUBLIC(WXWaylandSurfaceItem)
public:
    void configureSurface(const QRect &newGeometry, bool hasExplicitSize = false);
    QSize expectSurfaceSize() const;
    QPoint explicitSurfacePosition() const;
    QPoint configurePosition() const;
    static inline WXWaylandSurfaceItemPrivate *get(WXWaylandSurfaceItem *qq) {
        return qq->d_func();
    }

public:
    QPointF surfacePosition;
    bool positionConfigured = false;
    bool pendingConfigure = false;
    QSize pendingConfigureSize;

    QPointer<WXWaylandSurfaceItem> parentSurfaceItem;
    QSize minimumSize;
    QSize maximumSize;
};

void WXWaylandSurfaceItemPrivate::configureSurface(const QRect &newGeometry, bool hasExplicitSize)
{
    Q_Q(WXWaylandSurfaceItem);
    if (!q->xwaylandSurface())
        return;
    if (!q->isVisible()) {
        if (positionConfigured || hasExplicitSize) {
            pendingConfigure = true;
            if (hasExplicitSize) {
                pendingConfigureSize = newGeometry.size();
            } else if (q->resizeMode() != WXWaylandSurfaceItem::ManualResize) {
                // In ManualResize, expectSurfaceSize() falls back to the last X11
                // geometry, so a position-only update must keep any pending explicit
                // resize; other resize modes recompute the latest size on replay.
                pendingConfigureSize = QSize();
            }
        }
        return;
    }
    pendingConfigure = false;
    pendingConfigureSize = QSize();
    q->xwaylandSurface()->configure(newGeometry);
    q->updateSurfaceState();
}

QSize WXWaylandSurfaceItemPrivate::expectSurfaceSize() const
{
    const Q_Q(WXWaylandSurfaceItem);
    using enum WXWaylandSurfaceItem::ResizeMode;

    if (q->resizeMode() == SizeFromSurface) {
        const bool useRequestSize = !q->xwaylandSurface()->isBypassManager()
        && q->xwaylandSurface()->requestConfigureFlags()
              .testAnyFlags(WXWaylandSurface::XCB_CONFIG_WINDOW_SIZE);
        return useRequestSize
            ? q->xwaylandSurface()->requestConfigureGeometry().size()
            : q->xwaylandSurface()->geometry().size();
    } else if (q->resizeMode() == SizeToSurface) {
        const auto s = (q->size() - paddingsSize()) * surfaceSizeRatio;
        return s.toSize();
    }

    return q->xwaylandSurface()->geometry().size();
}

QPoint WXWaylandSurfaceItemPrivate::explicitSurfacePosition() const
{
    const Q_Q(WXWaylandSurfaceItem);

    const QPointF pos = surfacePosition;
    const qreal ssr = surfaceSizeRatio;

    return (pos * ssr + QPointF(q->leftPadding(), q->topPadding()) * ssr).toPoint();
}

QPoint WXWaylandSurfaceItemPrivate::configurePosition() const
{
    const Q_Q(WXWaylandSurfaceItem);
    if (positionConfigured)
        return explicitSurfacePosition();
    return q->xwaylandSurface()->geometry().topLeft();
}

WXWaylandSurfaceItem::WXWaylandSurfaceItem(QQuickItem *parent)
    : WSurfaceItem(*new WXWaylandSurfaceItemPrivate(), parent)
{

}

WXWaylandSurfaceItem::~WXWaylandSurfaceItem()
{

}

WXWaylandSurface *WXWaylandSurfaceItem::xwaylandSurface() const
{
    return qobject_cast<WXWaylandSurface*>(shellSurface());
}

bool WXWaylandSurfaceItem::setShellSurface(WToplevelSurface *surface)
{
    Q_D(WXWaylandSurfaceItem);

    if (!WSurfaceItem::setShellSurface(surface))
        return false;

    if (surface) {
        Q_ASSERT(surface->surface());
        QObject::connect(surface, &WXWaylandSurface::surfaceChanged, this, [this] {
            WSurfaceItem::setSurface(xwaylandSurface()->surface());
        });

        auto updateGeometry = [this] {
            if (xwaylandSurface()->isBypassManager())
                Q_EMIT implicitPositionChanged();

            const auto rm = resizeMode();
            if (rm != SizeFromSurface)
                return;
            if (!isVisible())
                return;

            updateSurfaceState();

            if (rm == SizeFromSurface) {
                resize(rm);
            }
        };
        QObject::connect(xwaylandSurface(), &WXWaylandSurface::requestConfigure, this, [this, d] {
            if (xwaylandSurface()->requestConfigureFlags().testAnyFlags(
                    WXWaylandSurface::ConfigureFlag::XCB_CONFIG_WINDOW_POSITION)) {
                Q_EMIT implicitPositionChanged();
            }

            // send back a ConfigureNotify event with the computed geometry.
            d->configureSurface(QRect(d->explicitSurfacePosition(),
                                      d->expectSurfaceSize()));
        });
        QObject::connect(xwaylandSurface(), &WXWaylandSurface::geometryChanged, this, updateGeometry);
        connect(this, &WXWaylandSurfaceItem::topPaddingChanged,
               this, &WXWaylandSurfaceItem::updatePosition, Qt::UniqueConnection);
        connect(this, &WXWaylandSurfaceItem::leftPaddingChanged,
               this, &WXWaylandSurfaceItem::updatePosition, Qt::UniqueConnection);
    }
    return true;
}

WXWaylandSurfaceItem *WXWaylandSurfaceItem::parentSurfaceItem() const
{
    const Q_D(WXWaylandSurfaceItem);

    return d->parentSurfaceItem;
}

void WXWaylandSurfaceItem::setParentSurfaceItem(WXWaylandSurfaceItem *newParentSurfaceItem)
{
    Q_D(WXWaylandSurfaceItem);

    if (d->parentSurfaceItem == newParentSurfaceItem)
        return;
    if (d->parentSurfaceItem) {
        d->parentSurfaceItem->disconnect(this);
    }

    d->parentSurfaceItem = newParentSurfaceItem;
    Q_EMIT parentSurfaceItemChanged();

    updatePosition();
}

QSize WXWaylandSurfaceItem::maximumSize() const
{
    const Q_D(WXWaylandSurfaceItem);

    return d->maximumSize;
}

QSize WXWaylandSurfaceItem::minimumSize() const
{
    const Q_D(WXWaylandSurfaceItem);

    return d->minimumSize;
}

void WXWaylandSurfaceItem::moveTo(const QPointF &pos, bool configSurface)
{
    Q_D(WXWaylandSurfaceItem);
    if (d->surfacePosition == pos && (!configSurface || d->positionConfigured))
        return;
    d->surfacePosition = pos;

    if (configSurface) {
        d->positionConfigured = true;
        updatePosition();
    }
}

QPointF WXWaylandSurfaceItem::implicitPosition() const
{
    const Q_D(WXWaylandSurfaceItem);

    auto xwaylandSurface = qobject_cast<WXWaylandSurface *>(d->shellSurface);
    Q_ASSERT(xwaylandSurface);

    const QPoint epos = xwaylandSurface->isBypassManager()
        ? xwaylandSurface->geometry().topLeft()
        : xwaylandSurface->requestConfigureGeometry().topLeft();
    const qreal ssr = d->surfaceSizeRatio;

    return QPointF(epos) / ssr - QPointF(leftPadding(), topPadding());
}

void WXWaylandSurfaceItem::onSurfaceCommit()
{
    Q_D(WXWaylandSurfaceItem);
    WSurfaceItem::onSurfaceCommit();

    QSize minSize = xwaylandSurface()->minSize();
    if (!minSize.isValid())
        minSize = QSize(0, 0);

    QSize maxSize = xwaylandSurface()->maxSize();
    if (maxSize.isValid())
        maxSize = QSize(INT_MAX, INT_MAX);

    if (d->minimumSize != minSize) {
        d->minimumSize = minSize;
        Q_EMIT minimumSizeChanged();
    }

    if (d->maximumSize != maxSize) {
        d->maximumSize = maxSize;
        Q_EMIT maximumSizeChanged();
    }
}

void WXWaylandSurfaceItem::initSurface()
{
    WSurfaceItem::initSurface();
    Q_ASSERT(xwaylandSurface());
    connect(xwaylandSurface(), &WToplevelSurface::beforeDestroy,
            this, &WXWaylandSurfaceItem::releaseResources);
}

bool WXWaylandSurfaceItem::doResizeSurface(const QSize &newSize)
{
    Q_D(WXWaylandSurfaceItem);
    if (!xwaylandSurface())
        return false;
    d->configureSurface(QRect(d->configurePosition(), newSize), true);
    return true;
}

QRectF WXWaylandSurfaceItem::getContentGeometry() const
{
    return xwaylandSurface()->getContentGeometry();
}

QSizeF WXWaylandSurfaceItem::getContentSize() const
{
    return getContentGeometry().size();
}

void WXWaylandSurfaceItem::surfaceSizeRatioChange()
{
    WSurfaceItem::surfaceSizeRatioChange();

    W_DC(WXWaylandSurfaceItem);

    Q_ASSERT(d->shellSurface);

    if (d->surfaceState)
        updateSurfaceState();

    if (d->positionConfigured) {
        updatePosition();
    } else {
        Q_EMIT implicitPositionChanged();
    }
}

void WXWaylandSurfaceItem::itemChange(ItemChange change, const ItemChangeData &data)
{
    WSurfaceItem::itemChange(change, data);
    if (change == ItemVisibleHasChanged && data.boolValue) {
        Q_D(WXWaylandSurfaceItem);
        if (d->pendingConfigure && xwaylandSurface()) {
            const QSize size = d->pendingConfigureSize.isValid()
                ? d->pendingConfigureSize
                : d->expectSurfaceSize();
            d->configureSurface(QRect(d->configurePosition(), size),
                                d->pendingConfigureSize.isValid());
        }
    }
}

void WXWaylandSurfaceItem::updatePosition()
{
    Q_D(WXWaylandSurfaceItem);
    d->configureSurface(QRect(d->explicitSurfacePosition(),
                              d->expectSurfaceSize()));
}

WAYLIB_SERVER_END_NAMESPACE
