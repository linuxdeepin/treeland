// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wswapchainbufferrenderer_p.h"

WAYLIB_SERVER_BEGIN_NAMESPACE

class WAYLIB_SERVER_EXPORT WCursorBufferRenderer : public WSwapchainBufferRenderer
{
    Q_OBJECT

public:
    using WSwapchainBufferRenderer::WSwapchainBufferRenderer;

    static bool prepareSoftwareCapture(WOutput *output, const QSize &size);

private:
    wlr_swapchain *swapchain() const override;
    bool configureSwapchain(const QSize &size, uint32_t format, RenderFlags flags) override;
};

WAYLIB_SERVER_END_NAMESPACE
