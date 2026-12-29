// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wswapchainbufferrenderer_p.h"
#include "wayliblogging.h"
#include "woutput.h"
#include "wsgbatchrenderer_p.h"
#include "wsgdamagetracker_p.h"

#include <private/qquickwindow_p.h>
#include <drm_fourcc.h>
#include <wlr_all.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

const wlr_drm_format *WSwapchainBufferRenderer::pickFormat(wlr_renderer *renderer, uint32_t format)
{
    auto r = renderer;
    if (!r->impl->get_render_formats) {
        qCWarning(lcWlBufferRenderer, "Renderer does not implement get_render_formats for DRM format 0x%08x", format);
        return nullptr;
    }

    const wlr_drm_format_set *format_set = r->impl->get_render_formats(r);
    if (!format_set) {
        qCWarning(lcWlBufferRenderer, "get_render_formats returned null while selecting DRM format 0x%08x", format);
        return nullptr;
    }

    return wlr_drm_format_set_get(format_set, format);
}

WSwapchainBufferRenderer::WSwapchainBufferRenderer(QQuickItem *parent)
    : WBufferRenderer(parent)
{
}

WSwapchainBufferRenderer::~WSwapchainBufferRenderer() = default;

const wlr_damage_ring *WSwapchainBufferRenderer::damageRing() const
{
    return m_damageRing.get();
}

wlr_damage_ring *WSwapchainBufferRenderer::damageRing()
{
    return m_damageRing.get();
}

wlr_buffer *WSwapchainBufferRenderer::render(uint32_t format, RenderFlags flags,
                                              WGlobal::ColorLoadPolicy mode)
{
    Q_ASSERT(output());

    auto viewport = this->viewport().lock();
    const QSize targetSize = pixelSize();
    if (!viewport || targetSize.isEmpty()) {
        qCWarning(lcWlBufferRenderer) << "Cannot render on" << output()->name()
                                      << "with viewport available" << bool(viewport)
                                      << "and target size" << targetSize;
        return nullptr;
    }

    if (!isDirty() && lastBuffer() && !flags.testFlag(RenderFlag::ForceRender)) {
        auto *d = static_cast<WBufferRendererPrivate *>(QQuickItemPrivate::get(this));
        d->lastFlushRegion.clear();
        d->lastRenderRegion.clear();
        d->state.target.reset(lastBuffer());
        return lastBuffer();
    }

    auto wd = QQuickWindowPrivate::get(window());
    if (!wd || !wd->context)
        return nullptr;

    ensureRenderer(wd->context);

    auto *previous = swapchain();
    const uint32_t previousFormat = previous ? previous->format.format : DRM_FORMAT_INVALID;
    if (!configureSwapchain(targetSize, format, flags)) {
        qCWarning(lcWlBufferRenderer) << "Failed to configure swapchain for" << output()->name()
                                      << "with size" << targetSize << "and format" << Qt::hex << format;
        return nullptr;
    }
    auto *chain = swapchain();
    if (chain != previous || chain->format.format != previousFormat)
        markFullDamage();

    WBufferUnlockPtr buffer(wlr_swapchain_acquire(chain));
    if (!buffer) {
        qCWarning(lcWlBufferRenderer) << "Failed to acquire swapchain buffer for" << output()->name()
                                      << "with size" << targetSize << "and format" << Qt::hex
                                      << chain->format.format;
        return nullptr;
    }

    if (!beginRender(buffer.get(), mode))
        return nullptr;

    WPixmanRegion ageDamage;
    wlr_damage_ring_rotate_buffer(m_damageRing.get(), buffer.get(), ageDamage);
    render(WDamageRegion(ageDamage));

    return currentBuffer();
}

void WSwapchainBufferRenderer::endRender()
{
    const bool rendered = currentBuffer();
    if (rendered) {
        const auto &flush = lastFlushRegion();
        if (flush.isFull) {
            wlr_damage_ring_add_whole(m_damageRing.get());
        } else {
            WPixmanRegion bufferDamage = flush.region.mappedOuter(sceneToBufferTransform());
            bufferDamage &= QRect(QPoint(), pixelSize());
            if (!bufferDamage.isEmpty())
                wlr_damage_ring_add(m_damageRing.get(), bufferDamage);
        }
    }

    WBufferRenderer::endRender();
}

WAYLIB_SERVER_END_NAMESPACE
