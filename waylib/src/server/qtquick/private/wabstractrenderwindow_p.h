// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wpointer.h>
#include <private/qquickwindow_p.h>

WAYLIB_SERVER_BEGIN_NAMESPACE

class WAbstractRenderWindowPrivate : public QQuickWindowPrivate
{
public:
    WPointer<wlr_renderer> m_renderer;
    WPointer<wlr_allocator> m_allocator;
    bool disableLayers = false;
};

WAYLIB_SERVER_END_NAMESPACE
