// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wabstractrenderwindow.h"
#include "private/wabstractrenderwindow_p.h"
#include "scenegraph/wsgbatchrenderer_p.h"

#include <wlr_all.h>
#include <QQuickRenderControl>

WAYLIB_SERVER_BEGIN_NAMESPACE

WAbstractRenderWindow::WAbstractRenderWindow(WAbstractRenderWindowPrivate &dd,
                                             QQuickRenderControl *control)
    : QQuickWindow(dd, control)
{
}

WAbstractRenderWindow::~WAbstractRenderWindow() = default;

void WAbstractRenderWindow::initResources(wlr_renderer *renderer, wlr_allocator *allocator)
{
    Q_D(WAbstractRenderWindow);
    Q_ASSERT(renderer && allocator && !d->m_renderer && !d->m_allocator);
    d->m_renderer = renderer;
    d->m_allocator = allocator;
}

wlr_renderer *WAbstractRenderWindow::renderer() const
{
    Q_D(const WAbstractRenderWindow);
    return d->m_renderer;
}

wlr_allocator *WAbstractRenderWindow::allocator() const
{
    Q_D(const WAbstractRenderWindow);
    return d->m_allocator;
}

QQuickRenderControl *WAbstractRenderWindow::renderControl() const
{
    return d_func()->renderControl;
}

void WAbstractRenderWindow::setDamageTrackingEnabled(bool enabled)
{
    WSGBatchRenderer::Renderer::setDamageTrackingEnabled(enabled);
}

bool WAbstractRenderWindow::damageTrackingEnabled()
{
    return WSGBatchRenderer::Renderer::damageTrackingEnabled();
}

bool WAbstractRenderWindow::disableLayers() const
{
    return d_func()->disableLayers;
}

void WAbstractRenderWindow::setDisableLayers(bool disabled)
{
    Q_D(WAbstractRenderWindow);
    if (d->disableLayers == disabled)
        return;
    d->disableLayers = disabled;
    invalidateLayers();
    Q_EMIT disableLayersChanged();
}

WAYLIB_SERVER_END_NAMESPACE
