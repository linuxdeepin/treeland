// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wswapchainbufferrenderer_p.h"

WAYLIB_SERVER_BEGIN_NAMESPACE

class WAYLIB_SERVER_EXPORT WOutputBufferRenderer : public WSwapchainBufferRenderer
{
    Q_OBJECT

public:
    using WSwapchainBufferRenderer::WSwapchainBufferRenderer;

private:
    wlr_swapchain *swapchain() const override { return m_swapchain.get(); }
    bool configureSwapchain(const QSize &size, uint32_t format, RenderFlags flags) override;
    WUniquePointer<wlr_swapchain> m_swapchain;
};

WAYLIB_SERVER_END_NAMESPACE
