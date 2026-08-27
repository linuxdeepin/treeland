// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wbufferrenderer_p.h"

#include <wscopedvalue.h>

#include <memory>

#include <wsgviewport_p.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

// The compositor's renderer: it owns what an output needs around the shared
// drawing code — the wlr_swapchain the frame is acquired from and the damage
// ring that remembers what each swapchain buffer still shows.
//
// Everything else (the viewport, its scene damage and the damage tracker) stays
// in WBufferRenderer, so this class keeps the WBufferRenderer interface that
// output code always used: render()/attachViewport()/settleDamage()/...
class WAYLIB_SERVER_EXPORT WOutputBufferRenderer : public WBufferRenderer
{
    Q_OBJECT

public:
    // Swapchain configuration for the output frame. The drawing half of the
    // class (WBufferRenderer) knows nothing about the swapchain.
    enum RenderFlag {
        DontConfigureSwapchain = 1,
        DontTestSwapchain = 2,
        UseCursorFormats = 4,
    };
    Q_DECLARE_FLAGS(RenderFlags, RenderFlag)

    explicit WOutputBufferRenderer(QQuickItem *parent = nullptr);
    ~WOutputBufferRenderer() override;

    void setPixelSize(const QSize &pixelSize);
    QSize pixelSize() const;

    inline QMatrix4x4 sceneToBufferTransform() const {
        return WBufferRenderer::sceneToBufferTransform(m_pixelSize);
    }

    // Output frame: configure/acquire the swapchain buffer, hand it (with the
    // buffer-age damage from the ring) to the drawing half, and keep the buffer
    // alive until endRender().
    // Same interface as WBufferRenderer, so callers only change the class they
    // create and hold.
    wlr_buffer *render(uint32_t format, RenderFlags flags = {},
                       WGlobal::ColorLoadPolicy mode = WGlobal::ColorLoadPolicy::DontCare);
    // Keep the base class' beginRender()/render()/endRender() drawing entry
    // visible next to the output frame entry above.
    using WBufferRenderer::render;

    const wlr_damage_ring *damageRing() const;
    wlr_damage_ring *damageRing();

    void endRender(bool framePresented = true) override;

private:
    QSize m_pixelSize;
    WUniquePointer<wlr_swapchain> m_swapchain;
    WDamageRing m_damageRing;
    // The acquired swapchain buffer, kept locked from render() until
    // endRender() (the commit happens in between).
    WBufferUnlockPtr m_lockedBuffer;

    using WBufferRenderer::sceneToBufferTransform;
};

WAYLIB_SERVER_END_NAMESPACE

Q_DECLARE_OPERATORS_FOR_FLAGS(WAYLIB_SERVER_NAMESPACE::WOutputBufferRenderer::RenderFlags)
