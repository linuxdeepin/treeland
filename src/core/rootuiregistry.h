// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include "core/stackingorder.h"

#include <QList>
#include <QPointer>
#include <QRectF>
#include <QString>

#include <array>

class QQuickItem;

// Roles of non-window UI items hosted directly under RootSurfaceContainer.
// Intentionally excluded:
// - contentItem() siblings of RootSurfaceContainer (separate z coordinate space,
//   ordered relative to WOutputLayout::Layer::Cursor): Output::m_debugMenuBar
//   (per-Output), WaylandServer::m_fpsDisplay, RootSurfaceContainer::m_dragSurfaceItem;
// - per-wrapper auxiliary items parented to RootSurfaceContainer (window/geometry/
//   minimize/show-desktop animations and LaunchpadCover), whose z and sibling order
//   are kept anchored to their target SurfaceWrapper by restackAuxiliaryItems();
// - non-root items: WindowMenu/QQuickPopup (hosted by QQuickOverlay) and SurfaceProxy.
enum class RootUiRole
{
    LockScreenRoot,
    LockScreenLoginView,
    DockPreview,
    WorkspaceSwitcher,
    TaskSwitcher,
    MultitaskView,
    CaptureSourceSelector,
    QuickOverlay,
    EdgeTilePreview,
    // Sentinel: must stay last. It sizes kRootUiSpecs from the enum, so adding
    // a role without a spec fails the static_assert in rootuiregistry.cpp
    // instead of silently falling back to kRootUiSpecs.front().
    Count
};

struct RootUiSpec
{
    RootUiRole role;
    const char *name;
    StackingLayer layer;
    int subOffset;
    bool dynamicZ;
    const char *anchorNote;
};

const std::array<RootUiSpec, static_cast<std::size_t>(RootUiRole::Count)> &rootUiSpecs();
const RootUiSpec &rootUiSpec(RootUiRole role);

// Live instance registry backing both single-source-of-truth z assignment and
// treeland-debug introspection.
class RootUiRegistry
{
public:
    struct Snapshot
    {
        QString role;
        QString layerName;
        int layer = static_cast<int>(StackingLayer::Unset);
        int subOffset = 0;
        int z = 0;
        bool dynamic = false;
        QString anchorNote;
        bool visible = false;
        QRectF geometry;
        QString tag;
    };

    void registerItem(RootUiRole role, QQuickItem *item, const QString &tag = {});
    int liveCount() const;
    QList<Snapshot> snapshot() const;

private:
    void pruneEntries() const;
    struct Entry
    {
        RootUiRole role;
        QPointer<QQuickItem> item;
        QString tag;
    };

    mutable QList<Entry> m_entries;
};
