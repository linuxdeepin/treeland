// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <woutputitem.h>

#include <QPointer>
#include <QScopedValueRollback>
#include <algorithm>

// One policy for all source outputs sharing Treeland's render window.
class CursorRenderPolicy final : public QObject
{
    using Item = WAYLIB_SERVER_NAMESPACE::WOutputItem;

public:
    void addOutput(Item *item)
    {
        m_items.append(item);
        connect(item, &Item::requiresSoftwareCursorChanged, this, &CursorRenderPolicy::update);
        connect(item, &Item::outputChanged, this, &CursorRenderPolicy::update);
        connect(item, &QObject::destroyed, this, &CursorRenderPolicy::update);
        update();
    }

private:
    void update()
    {
        // Restoring a plane can fail synchronously on another output.
        m_pending = true;
        if (m_updating)
            return;
        QScopedValueRollback guard(m_updating, true);
        while (m_pending) {
            m_pending = false;
            m_items.removeIf([](const auto &item) { return item.isNull(); });
            const bool software = std::any_of(m_items.cbegin(), m_items.cend(),
                                              [](const auto &item) {
                return item->requiresSoftwareCursor();
            });
            const auto items = m_items;
            for (const auto &item : items) {
                if (item)
                    item->setHardwareCursorBlocked(software);
                if (m_pending)
                    break;
            }
        }
    }

    QList<QPointer<Item>> m_items;
    bool m_updating = false;
    bool m_pending = false;
};
