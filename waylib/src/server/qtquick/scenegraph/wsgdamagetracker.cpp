// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "wsgdamagetracker_p.h"

#include <utility>

WAYLIB_SERVER_BEGIN_NAMESPACE

WSGDamageTracker::WSGDamageTracker(WSGDamageNode *root)
    : m_root(root)
{
}

WSGDamageTracker::~WSGDamageTracker() = default;

void WSGDamageTracker::setRoot(WSGDamageNode *root)
{
    if (m_root == root)
        return;
    m_root = root;
    m_damage = { };
}

WSGDamageNode *WSGDamageTracker::root() const
{
    return m_root;
}

void WSGDamageTracker::addViewport(const std::shared_ptr<WSGViewport> &viewport)
{
    if (!viewport)
        return;

    bool exists = false;
    for (auto it = m_viewports.begin(); it != m_viewports.end();) {
        auto sp = it->lock();
        if (!sp) {
            it = m_viewports.erase(it);
            continue;
        }
        if (sp == viewport)
            exists = true;
        ++it;
    }

    if (!exists) {
        m_viewports.append(viewport);
    }
}

void WSGDamageTracker::removeViewport(WSGViewport *viewport)
{
    if (!viewport)
        return;

    for (auto it = m_viewports.begin(); it != m_viewports.end();) {
        auto sp = it->lock();
        if (!sp || sp.get() == viewport) {
            it = m_viewports.erase(it);
        } else {
            ++it;
        }
    }
}
void WSGDamageTracker::addBackdropRegion(const QRect &region)
{
    if (!region.isEmpty())
        m_backdropRegions.append(region);
}

void WSGDamageTracker::settle()
{
    m_damage = { };
    m_backdropRegions.clear();
    if (m_root && m_root->isDirty()) {
        WPixmanRegion worldDamage;
        WPixmanRegion backdropDamage;
        m_root->updateWorld(QMatrix4x4(), false, worldDamage, backdropDamage, nullptr, nullptr, this);
        m_damage = worldDamage;
        m_damage += backdropDamage;

        // Any damage inside a blur's reach repaints the whole blur: its
        // content can change without ever showing up in this walk, so a
        // partial refresh would leave stale, self-blended pixels.
        // A backdrop samples one pixel past its own quad, so damage that
        // merely touches the sample edge (a window ending exactly on the
        // dock's top row) still changes the sampled row. Treat touching
        // edges as overlapping.
        for (const QRect &region : std::as_const(m_backdropRegions)) {
            const QRect damageBounds = m_damage.boundingRect();
            if (m_damage.intersects(region)
                || (!damageBounds.isEmpty()
                    && damageBounds.adjusted(-1, -1, 1, 1).intersects(region)))
                m_damage += region;
        }

        constexpr auto kShape = WSGDamageNode::DirtyMatrix | WSGDamageNode::DirtyGeometry
            | WSGDamageNode::DirtyAdded | WSGDamageNode::DirtyStructure
            | WSGDamageNode::DirtyVisibility | WSGDamageNode::DirtyOpaque
            | WSGDamageNode::DirtySubtreeGeometry;
        if (m_root->dirty() & kShape) {
            WPixmanRegion worldFrontOpaque;
            WPixmanRegion worldFrontBackdrop;
            m_root->computeWorldVisibility(worldFrontOpaque, worldFrontBackdrop);
        } else {
            m_root->commitStateRecursive();
        }
    }
}

void WSGDamageTracker::commit()
{
    settle();

    for (auto it = m_viewports.begin(); it != m_viewports.end();) {
        auto viewport = it->lock();
        if (!viewport) {
            it = m_viewports.erase(it);
            continue;
        }

        if (!viewport->isFull() && m_root && !m_damage.isEmpty())
            viewport->addDamage(WDamageRegion(m_damage, false));

        ++it;
    }

    m_damage = { };
}

WAYLIB_SERVER_END_NAMESPACE
