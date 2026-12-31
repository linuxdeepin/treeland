// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "woutputbufferrenderer_p.h"
#include "wayliblogging.h"
#include "woutput.h"
#include "wsgbatchrenderer_p.h"
#include "wsgdamagetracker_p.h"

#include <wlr_all.h>

#include <private/qquickwindow_p.h>

#include <drm_fourcc.h>
#include <xf86drm.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

static const wlr_drm_format *pickFormat(wlr_renderer *renderer, uint32_t format)
{
    auto r = renderer;
    if (!r->impl->get_render_formats) {
        return nullptr;
    }
    const wlr_drm_format_set *format_set = r->impl->get_render_formats(r);
    if (!format_set)
        return nullptr;

    return wlr_drm_format_set_get(format_set, format);
}

WOutputBufferRenderer::WOutputBufferRenderer(QQuickItem *parent)
    : WBufferRenderer(parent)
{
}

WOutputBufferRenderer::~WOutputBufferRenderer() = default;

const wlr_damage_ring *WOutputBufferRenderer::damageRing() const
{
    return m_damageRing.get();
}

wlr_damage_ring *WOutputBufferRenderer::damageRing()
{
    return m_damageRing.get();
}

wlr_buffer *WOutputBufferRenderer::render(uint32_t format, RenderFlags flags,
                                          WGlobal::ColorLoadPolicy mode)
{
    Q_ASSERT(output());

    auto viewport = this->viewport().lock();
    const QSize targetSize = pixelSize();
    if (!viewport || targetSize.isEmpty())
        return nullptr;

    if (!isDirty() && lastBuffer() && !flags.testFlag(RenderFlag::ForceRender)) {
        auto *d = static_cast<WBufferRendererPrivate *>(QQuickItemPrivate::get(this));
        // Reuse the last buffer as this cycle's current buffer. It carries no
        // new flush damage, so commit sends a full-damage hint for it.
        d->lastFlushRegion.clear();
        d->lastRenderRegion.clear();
        d->state.target.reset(lastBuffer());
        return lastBuffer();
    }

    auto wd = QQuickWindowPrivate::get(window());
    if (!wd || !wd->context)
        return nullptr;

    ensureRenderer(wd->context);

    const bool useCursor = flags.testFlag(RenderFlag::UseCursorFormats)
                           && !flags.testFlag(RenderFlag::DontConfigureSwapchain);
    const auto *previousSwapchain = useCursor ? output()->handle()->cursor_swapchain : m_swapchain.get();
    const uint32_t previousFormat = previousSwapchain ? previousSwapchain->format.format : DRM_FORMAT_INVALID;

    // configure swapchain
    if (flags.testFlag(RenderFlag::DontConfigureSwapchain)) {
        auto renderFormat = pickFormat(output()->renderer(), format);
        if (!renderFormat) {
            qCWarning(lcWlBufferRenderer, "wlr_renderer doesn't support format 0x%s", drmGetFormatName(format));
            return nullptr;
        }

        if (!m_swapchain || QSize(m_swapchain->width, m_swapchain->height) != targetSize
            || m_swapchain->format.format != renderFormat->format) {
            m_swapchain.reset(wlr_swapchain_create(output()->allocator(), targetSize.width(),
                                                   targetSize.height(), renderFormat));
            if (!m_swapchain)
                return nullptr;
        }
    } else if (useCursor) {
        // wlroots owns the cursor swapchain and uses it for capture constraints.
        auto &cursor = output()->handle()->cursor_swapchain;
        if (cursor && QSize(cursor->width, cursor->height) != targetSize) {
            // Avoid leaving a dangling output pointer if reallocation fails.
            wlr_swapchain_destroy(cursor);
            cursor = nullptr;
        }
        if (!output()->configureCursorSwapchain(targetSize, format, &cursor))
            return nullptr;
    } else {
        wlr_swapchain *sc = m_swapchain.release();
        bool ok = output()->configurePrimarySwapchain(targetSize, format, &sc,
                                                      !flags.testFlag(DontTestSwapchain));
        if (!ok) {
            m_swapchain.reset(sc);
            return nullptr;
        }
        m_swapchain.reset(sc);
    }
    auto *swapchain = useCursor ? output()->handle()->cursor_swapchain : m_swapchain.get();
    if (swapchain != previousSwapchain || swapchain->format.format != previousFormat)
        markFullDamage();

    // TODO: Support scanout buffer of wlr_surface(from WSurfaceItem)
    WBufferUnlockPtr buffer(wlr_swapchain_acquire(swapchain));
    if (!buffer)
        return nullptr;

    if (!beginRender(buffer.get(), mode))
        return nullptr;

    // A transform or buffer-age transition invalidates every pixel, including
    // areas not covered by scene geometry. Do not retain stale swapchain pixels.
    WPixmanRegion ageDamage;
    wlr_damage_ring_rotate_buffer(m_damageRing.get(), buffer.get(), ageDamage);
    render(WDamageRegion(ageDamage));

    return buffer.get();
}

void WOutputBufferRenderer::endRender()
{
    const bool rendered = currentBuffer();
    // Feed this frame's flush back into the ring so the next use of that
    // swapchain buffer knows it must be repainted. The ring is in buffer
    // pixels; the renderer reports scene coordinates.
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

#include "moc_woutputbufferrenderer_p.cpp"
