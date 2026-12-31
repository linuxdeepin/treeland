// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wsgtextureproxyprovider_p.h"

WAYLIB_SERVER_BEGIN_NAMESPACE

void WSGTextureProxyProvider::setOwnedBuffer(WBufferDropPtr buffer)
{
    m_ownedBuffer.swap(buffer);
    setBuffer(m_ownedBuffer.get());
}

void WSGTextureProxyProvider::setProxy(WSGTextureProvider *proxy)
{
    if (m_proxy == proxy)
        return;

    if (m_proxy)
        disconnect(m_proxy, &WSGTextureProvider::textureChanged,
                   this, &WSGTextureProvider::textureChanged);
    m_proxy = proxy;
    if (m_proxy)
        connect(m_proxy, &WSGTextureProvider::textureChanged,
                this, &WSGTextureProvider::textureChanged);

    Q_EMIT textureChanged();
}

QSGTexture *WSGTextureProxyProvider::texture() const
{
    return m_proxy ? m_proxy->texture() : WSGTextureProvider::texture();
}

wlr_texture *WSGTextureProxyProvider::qwTexture() const
{
    return m_proxy ? m_proxy->qwTexture() : WSGTextureProvider::qwTexture();
}

wlr_buffer *WSGTextureProxyProvider::wlrBuffer() const
{
    return m_proxy ? m_proxy->wlrBuffer() : WSGTextureProvider::wlrBuffer();
}

WAYLIB_SERVER_END_NAMESPACE
