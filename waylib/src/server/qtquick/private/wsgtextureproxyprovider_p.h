// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wsgtextureprovider.h"
#include <wpointer.h>

#include <QPointer>

WAYLIB_SERVER_BEGIN_NAMESPACE

class Q_DECL_HIDDEN WSGTextureProxyProvider : public WSGTextureProvider
{
public:
    using WSGTextureProvider::WSGTextureProvider;

    void setOwnedBuffer(WBufferDropPtr buffer);
    void setProxy(WSGTextureProvider *proxy);

    QSGTexture *texture() const override;
    wlr_texture *qwTexture() const override;
    wlr_buffer *wlrBuffer() const override;

private:
    QPointer<WSGTextureProvider> m_proxy;
    WBufferDropPtr m_ownedBuffer;
};

WAYLIB_SERVER_END_NAMESPACE
