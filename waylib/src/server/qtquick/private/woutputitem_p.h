// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "woutputitem.h"
#include "wcursor.h"

WAYLIB_SERVER_BEGIN_NAMESPACE

class WAYLIB_SERVER_EXPORT WOutputCursor : public QObject
{
    friend class WOutputItem;
    friend class WOutputItemPrivate;

    Q_OBJECT
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WOutputItem* output READ output CONSTANT)
    Q_PROPERTY(WAYLIB_SERVER_NAMESPACE::WCursor* cursor READ cursor CONSTANT)
    Q_PROPERTY(bool visible READ visible NOTIFY visibleChanged FINAL)
    Q_PROPERTY(bool hardware READ hardware NOTIFY hardwareChanged FINAL)
    QML_ANONYMOUS

public:
    explicit WOutputCursor(WOutputItem *parent);

    inline WOutputItem *output() const {
        return m_output;
    }

    inline void invalidate() {
        m_output.clear();
        m_cursor.clear();
    }

    WCursor *cursor() const;
    bool visible() const;
    bool hardware() const { return m_hardware; }

Q_SIGNALS:
    void visibleChanged();
    void hardwareChanged();

private:
    void setVisible(bool newVisible);
    void setHardware(bool hardware);

    QPointer<WCursor> m_cursor;
    QPointer<WOutputItem> m_output;
    QQuickItem *item = nullptr;
    bool m_visible = true;
    bool m_hardware = false;
};

WAYLIB_SERVER_END_NAMESPACE
