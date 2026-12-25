// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wglobal.h>
#include <wlr_fwd.h>
#include <QQuickWindow>

WAYLIB_SERVER_BEGIN_NAMESPACE

class WAbstractRenderWindowPrivate;
class WAYLIB_SERVER_EXPORT WAbstractRenderWindow : public QQuickWindow
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(WAbstractRenderWindow)
    Q_PROPERTY(bool disableLayers READ disableLayers WRITE setDisableLayers NOTIFY disableLayersChanged FINAL)

public:
    ~WAbstractRenderWindow() override;
    QQuickRenderControl *renderControl() const;
    wlr_renderer *renderer() const;
    wlr_allocator *allocator() const;

    static void setDamageTrackingEnabled(bool enabled);
    static bool damageTrackingEnabled();
    bool disableLayers() const;
    void setDisableLayers(bool disabled);

Q_SIGNALS:
    void disableLayersChanged();

protected:
    WAbstractRenderWindow(WAbstractRenderWindowPrivate &dd, QQuickRenderControl *control);
    void initResources(wlr_renderer *renderer, wlr_allocator *allocator);
    virtual void invalidateLayers() = 0;
};

WAYLIB_SERVER_END_NAMESPACE
