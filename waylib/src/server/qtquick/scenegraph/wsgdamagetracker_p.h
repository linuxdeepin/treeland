// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "wsgdamagenode_p.h"
#include "wsgviewport_p.h"
#include <wglobal.h>
#include <QList>
#include <memory>

WAYLIB_SERVER_BEGIN_NAMESPACE

class WAYLIB_SERVER_EXPORT WSGDamageTracker
{
public:
    WSGDamageTracker() = default;
    explicit WSGDamageTracker(WSGDamageNode *root);
    ~WSGDamageTracker();

    void setRoot(WSGDamageNode *root);
    WSGDamageNode *root() const;

    // Idempotent: an already registered viewport is kept, and the return value
    // says whether this call added it. Callers use that to run one-time setup
    // (e.g. the full frame after enabling tracking) exactly once.
    bool addViewport(const std::shared_ptr<WSGViewport> &viewport);
    void removeViewport(WSGViewport *viewport);
    // Walks the dirty tree, copies scene damage into every registered
    // non-full viewport, then unlocks so the next commit() can settle
    // new dirty. Mapping to a specific buffer happens at draw time.
    void commit();

    // Marks every registered viewport full. An unknown-extent request cannot
    // be expressed as scene damage, so it has to wake the outputs directly.
    void markViewportsFull();

    // TEMPORARY: rects (scene coordinates) of every backdrop that is visible
    // this frame. A blitter copies the whole item region it draws out of the
    // framebuffer, so a renderer about to paint inside one has to repaint the
    // whole rect first, even where the content is unchanged. Kept as plain
    // rects: the renderer only needs to hit-test and grow its redraw region.
    const QList<QRect> &visibleBackdropSamples() const
    {
        return m_backdropSamples;
    }

private:
    void settle();

    WSGDamageNode *m_root = nullptr;
    WPixmanRegion m_damage;
    QList<QRect> m_backdropSamples;
    QList<std::weak_ptr<WSGViewport>> m_viewports;
};

WAYLIB_SERVER_END_NAMESPACE
