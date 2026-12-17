// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wbufferrenderer_p.h"

#include <wscopedvalue.h>

#include <memory>

#include <wsgviewport_p.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

class WAYLIB_SERVER_EXPORT WOutputBufferRenderer : public WBufferRenderer
{
    Q_OBJECT

public:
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

    wlr_buffer *render(uint32_t format, RenderFlags flags = {},
                       WGlobal::ColorLoadPolicy mode = WGlobal::ColorLoadPolicy::DontCare);
    using WBufferRenderer::render;

    const wlr_damage_ring *damageRing() const;
    wlr_damage_ring *damageRing();

    void endRender() override;

private:
    QSize m_pixelSize;
    WUniquePointer<wlr_swapchain> m_swapchain;
    WDamageRing m_damageRing;

    using WBufferRenderer::sceneToBufferTransform;
};

WAYLIB_SERVER_END_NAMESPACE

Q_DECLARE_OPERATORS_FOR_FLAGS(WAYLIB_SERVER_NAMESPACE::WOutputBufferRenderer::RenderFlags)
