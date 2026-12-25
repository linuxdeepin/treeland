// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wabstractrenderwindow.h"

WAYLIB_SERVER_BEGIN_NAMESPACE

class WOutput;
class WSurface;
class WOutputCursor;
class WOutputCursorRenderWindowPrivate;

// Offscreen only. Never install a seat filter or use this as an event window.
class WAYLIB_SERVER_EXPORT WOutputCursorRenderWindow final : public WAbstractRenderWindow
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(WOutputCursorRenderWindow)

public:
    explicit WOutputCursorRenderWindow(WOutput *output);
    ~WOutputCursorRenderWindow() override;

    bool loadCursor(WOutputCursor *cursor);
    QQuickItem *cursorItem() const;
    bool syncCursor(bool imageChanged);

    bool present(const QImage &image, const QSize &size, const QPoint &hotSpot, const QPoint &position);
    bool present(WSurface *surface, const QSize &size, const QPoint &hotSpot, const QPoint &position);
    bool moveCursor(const QPoint &position);
    void clear();
    bool active() const;

Q_SIGNALS:
    void imageChanged();

private:
    void invalidateLayers() override;
    bool event(QEvent *event) override;
};

WAYLIB_SERVER_END_NAMESPACE
