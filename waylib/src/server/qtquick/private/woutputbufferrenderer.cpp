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

void WOutputBufferRenderer::setPixelSize(const QSize &size)
{
    if (m_pixelSize == size)
        return;
    m_pixelSize = size;
    markFullDamage();
}

QSize WOutputBufferRenderer::pixelSize() const
{
    return m_pixelSize;
}

wlr_damage_ring *WOutputBufferRenderer::damageRing()
{
    return m_damageRing.get();
}

wlr_buffer *WOutputBufferRenderer::render(uint32_t format, RenderFlags flags,
                                          WGlobal::ColorLoadPolicy mode)
{
    Q_ASSERT(!m_lockedBuffer);
    Q_ASSERT(output());

    auto viewport = this->viewport().lock();
    if (!viewport || m_pixelSize.isEmpty())
        return nullptr;

    auto wd = QQuickWindowPrivate::get(window());
    if (!wd || !wd->context)
        return nullptr;

    ensureRenderer(wd->context);

    const uint32_t previousFormat = m_swapchain ? m_swapchain->format.format : DRM_FORMAT_INVALID;
    const auto *previousSwapchain = m_swapchain.get();

    // configure swapchain
    if (flags.testFlag(RenderFlag::DontConfigureSwapchain)) {
        auto renderFormat = pickFormat(output()->renderer(), format);
        if (!renderFormat) {
            qCWarning(lcWlBufferRenderer, "wlr_renderer doesn't support format 0x%s", drmGetFormatName(format));
            return nullptr;
        }

        if (!m_swapchain || QSize(m_swapchain->width, m_swapchain->height) != m_pixelSize
            || m_swapchain->format.format != renderFormat->format) {
            m_swapchain.reset(wlr_swapchain_create(output()->allocator(), m_pixelSize.width(),
                                                   m_pixelSize.height(), renderFormat));
            if (!m_swapchain)
                return nullptr;
        }
    } else if (flags.testFlag(RenderFlag::UseCursorFormats)) {
        // The configure helpers take a wlr_swapchain**; hand ownership out
        // temporarily and take it back (possibly a new swapchain) afterwards.
        wlr_swapchain *sc = m_swapchain.release();
        bool ok = output()->configureCursorSwapchain(m_pixelSize, format, &sc);
        if (!ok) {
            m_swapchain.reset(sc);
            return nullptr;
        }
        m_swapchain.reset(sc);
    } else {
        wlr_swapchain *sc = m_swapchain.release();
        bool ok = output()->configurePrimarySwapchain(m_pixelSize, format, &sc,
                                                      !flags.testFlag(DontTestSwapchain));
        if (!ok) {
            m_swapchain.reset(sc);
            return nullptr;
        }
        m_swapchain.reset(sc);
    }
    if (m_swapchain.get() != previousSwapchain || m_swapchain->format.format != previousFormat)
        viewport->markFull();

    // TODO: Support scanout buffer of wlr_surface(from WSurfaceItem)
    auto *buffer = wlr_swapchain_acquire(m_swapchain.get());
    if (!buffer)
        return nullptr;
    m_lockedBuffer.reset(buffer);

    // A transform or buffer-age transition invalidates every pixel, including
    // areas not covered by scene geometry. Do not retain stale swapchain pixels.
    WPixmanRegion ageDamage;
    wlr_damage_ring_rotate_buffer(m_damageRing.get(), buffer, ageDamage);
    const QRect bufferRect(QPoint(), m_pixelSize);
    const bool bufferDamageIsFull = (WPixmanRegion(bufferRect) - ageDamage).isEmpty();
    if (viewport->isFull() || bufferDamageIsFull)
        mode = WGlobal::ColorLoadPolicy::Clear;

    if (!beginRender(buffer, mode)) {
        m_lockedBuffer.reset();
        return nullptr;
    }

    render(WDamageRegion(ageDamage, bufferDamageIsFull));
    return buffer;
}

void WOutputBufferRenderer::endRender(bool framePresented)
{
    const bool rendered = m_lockedBuffer && currentBuffer();

    // Feed this frame's flush back into the ring so the next use of that
    // swapchain buffer knows it must be repainted. The ring is in buffer
    // pixels; the renderer reports scene coordinates.
    if (rendered) {
        const auto &flush = lastFlushRegion();
        if (flush.isFull) {
            wlr_damage_ring_add_whole(m_damageRing.get());
        } else {
            WPixmanRegion bufferDamage = flush.region.mappedOuter(sceneToBufferTransform());
            bufferDamage &= QRect(QPoint(), m_pixelSize);
            if (!bufferDamage.isEmpty())
                wlr_damage_ring_add(m_damageRing.get(), bufferDamage);
        }
    }

    // Consumes the viewport damage and releases the drawing state.
    WBufferRenderer::endRender(framePresented);

    // The commit (if any) has run; the swapchain buffer can go back.
    m_lockedBuffer.reset();
}

WAYLIB_SERVER_END_NAMESPACE

#include "moc_woutputbufferrenderer_p.cpp"
