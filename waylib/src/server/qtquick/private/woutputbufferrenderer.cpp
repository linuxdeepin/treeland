// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "woutputbufferrenderer_p.h"
#include "woutput.h"
#include "wayliblogging.h"

#include <xf86drm.h>
#include <wlr_all.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

bool WOutputBufferRenderer::configureSwapchain(const QSize &targetSize, uint32_t format,
                                               RenderFlags flags)
{
    if (flags.testFlag(RenderFlag::DontConfigureSwapchain)) {
        auto renderFormat = pickFormat(output()->renderer(), format);
        if (!renderFormat) {
            qCWarning(lcWlBufferRenderer, "wlr_renderer doesn't support format 0x%s", drmGetFormatName(format));
            return false;
        }

        if (!m_swapchain || QSize(m_swapchain->width, m_swapchain->height) != targetSize
            || m_swapchain->format.format != renderFormat->format) {
            m_swapchain.reset(wlr_swapchain_create(output()->allocator(), targetSize.width(),
                                                   targetSize.height(), renderFormat));
            if (!m_swapchain) {
                qCWarning(lcWlBufferRenderer) << "Failed to create swapchain for" << output()->name()
                                              << "with size" << targetSize << "and format" << Qt::hex << format;
                return false;
            }
        }
    } else {
        wlr_swapchain *sc = m_swapchain.release();
        bool ok = output()->configurePrimarySwapchain(targetSize, format, &sc,
                                                      !flags.testFlag(DontTestSwapchain));
        m_swapchain.reset(sc);
        if (!ok) {
            qCWarning(lcWlBufferRenderer) << "Failed to configure primary swapchain for" << output()->name()
                                          << "with size" << targetSize << "and format" << Qt::hex << format;
            return false;
        }
    }

    return true;
}

WAYLIB_SERVER_END_NAMESPACE
