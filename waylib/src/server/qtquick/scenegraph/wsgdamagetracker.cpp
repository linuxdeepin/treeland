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

bool WSGDamageTracker::addViewport(const std::shared_ptr<WSGViewport> &viewport)
{
    if (!viewport)
        return false;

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

    if (exists)
        return false;
    m_viewports.append(viewport);
    return true;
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

void WSGDamageTracker::settle()
{
    m_damage = { };
    if (m_root && m_root->isDirty()) {
        WPixmanRegion worldDamage;
        WPixmanRegion backdropDamage;
        m_root->updateWorld(QMatrix4x4(), false, worldDamage, backdropDamage, nullptr, nullptr, this);
        // backdropDamage already covers exactly what a blur samples from
        // behind itself (sample & m_behindDamage in updateWorld). A plain
        // "damage intersects the sample" widening would also promote damage
        // in front of the blur (for example the text cursor drawn on a glass
        // input), even though the blur's own pixels did not change.
        m_damage = std::move(worldDamage);
        m_damage += backdropDamage;

        constexpr auto kShape = WSGDamageNode::DirtyMatrix | WSGDamageNode::DirtyGeometry
            | WSGDamageNode::DirtyAdded | WSGDamageNode::DirtyStructure
            | WSGDamageNode::DirtyVisibility | WSGDamageNode::DirtyOpaque
            | WSGDamageNode::DirtySubtreeGeometry;
        if (m_root->dirty() & kShape) {
            WPixmanRegion worldFrontOpaque;
            WPixmanRegion worldFrontBackdrop;
            // TEMPORARY: the renderer repaints a backdrop's whole sample before
            // its blit copies it, so it needs the rects of the visible ones.
            // The geometry/visibility walk produces them for free; a future
            // backdrop pass is expected to drop the extra argument.
            m_backdropSamples.clear();
            m_root->computeWorldVisibility(worldFrontOpaque, worldFrontBackdrop,
                                           &m_backdropSamples);
        } else {
            // Geometry and visibility did not change, so the visible backdrop
            // samples cannot have changed either: keep the previous list, which
            // saves a walk on content-only frames.
            m_root->commitStateRecursive();
        }
    }
}

void WSGDamageTracker::markViewportsFull()
{
    for (auto it = m_viewports.begin(); it != m_viewports.end();) {
        auto viewport = it->lock();
        if (!viewport) {
            it = m_viewports.erase(it);
            continue;
        }
        viewport->markFull();
        ++it;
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
