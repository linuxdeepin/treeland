// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "rootuiregistry.h"

#include <QQuickItem>

#include <algorithm>

namespace {
constexpr std::array<RootUiSpec, static_cast<std::size_t>(RootUiRole::Count)> kRootUiSpecs = {{
    {
        RootUiRole::LockScreenRoot,
        "lockScreenRoot",
        StackingLayer::LockScreen,
        0,
        false,
        "",
    },
    {
        RootUiRole::LockScreenLoginView,
        "lockScreenLoginView",
        StackingLayer::LockScreen,
        LockScreenLoginViewZOffset,
        false,
        "",
    },
    {
        RootUiRole::DockPreview,
        "dockPreview",
        StackingLayer::Popup,
        DockPreviewZOffset,
        false,
        "",
    },
    {
        RootUiRole::WorkspaceSwitcher,
        "workspaceSwitcher",
        StackingLayer::DesktopUi,
        0,
        false,
        "",
    },
    {
        RootUiRole::TaskSwitcher,
        "taskSwitcher",
        StackingLayer::DesktopUi,
        0,
        false,
        "",
    },
    {
        RootUiRole::MultitaskView,
        "multitaskView",
        StackingLayer::DesktopUi,
        0,
        false,
        "",
    },
    {
        RootUiRole::CaptureSourceSelector,
        "captureSourceSelector",
        StackingLayer::Capture,
        0,
        false,
        "",
    },
    {
        RootUiRole::QuickOverlay,
        "quickOverlay",
        StackingLayer::GlobalOverlay,
        0,
        false,
        "",
    },
    {
        RootUiRole::EdgeTilePreview,
        "edgeTilePreview",
        StackingLayer::Unset,
        0,
        true,
        "below draggedSurface",
    },
}};
}

// A new RootUiRole must come with a spec: without this the release build would
// let rootUiSpec() fall back to kRootUiSpecs.front() (LockScreenRoot, z 1300) and
// silently paint the unknown item above the lock screen.
// The array is sized by RootUiRole::Count, so a missing spec is value-initialised
// to an entry with a null name. Checking for that is what catches a new role
// without a spec; size() can no longer do it.
static_assert([] {
    for (const auto &spec : kRootUiSpecs) {
        if (!spec.name || spec.name[0] == '\0')
            return false;
    }
    return true;
}(), "kRootUiSpecs has an unset entry (a RootUiRole is missing its spec)");
static_assert([] {
    for (std::size_t i = 0; i < kRootUiSpecs.size(); ++i) {
        for (std::size_t j = i + 1; j < kRootUiSpecs.size(); ++j) {
            if (kRootUiSpecs[i].role == kRootUiSpecs[j].role)
                return false;
        }
    }
    return true;
}(), "kRootUiSpecs must not repeat a RootUiRole");

const std::array<RootUiSpec, static_cast<std::size_t>(RootUiRole::Count)> &rootUiSpecs()
{
    return kRootUiSpecs;
}

const RootUiSpec &rootUiSpec(RootUiRole role)
{
    for (const auto &spec : kRootUiSpecs) {
        if (spec.role == role)
            return spec;
    }
    Q_ASSERT_X(false, "rootUiSpec", "Unknown RootUiRole");
    return kRootUiSpecs.front();
}

void RootUiRegistry::registerItem(RootUiRole role, QQuickItem *item, const QString &tag)
{
    pruneEntries();
    if (!item)
        return;

    const auto &spec = rootUiSpec(role);
    if (!spec.dynamicZ)
        item->setZ(stackingZ(spec.layer, spec.subOffset));

    for (auto &entry : m_entries) {
        if (entry.item.data() == item) {
            entry.role = role;
            entry.tag = tag;
            return;
        }
    }

    m_entries.append({ role, QPointer<QQuickItem>(item), tag });
}

void RootUiRegistry::pruneEntries() const
{
    m_entries.erase(std::remove_if(m_entries.begin(),
                                   m_entries.end(),
                                   [](const Entry &entry) { return !entry.item; }),
                    m_entries.end());
}

int RootUiRegistry::liveCount() const
{
    pruneEntries();
    return static_cast<int>(m_entries.size());
}

QList<RootUiRegistry::Snapshot> RootUiRegistry::snapshot() const
{
    pruneEntries();

    QList<Snapshot> result;
    result.reserve(m_entries.size());
    for (const auto &entry : std::as_const(m_entries)) {
        auto *item = entry.item.data();
        if (!item)
            continue;
        const auto &spec = rootUiSpec(entry.role);
        Snapshot snap;
        snap.role = QString::fromLatin1(spec.name);
        snap.layerName = spec.dynamicZ
            ? QStringLiteral("dynamic")
            : QString::fromLatin1(stackingLayerName(spec.layer));
        snap.layer = spec.dynamicZ ? static_cast<int>(StackingLayer::Unset)
                                   : static_cast<int>(spec.layer);
        snap.subOffset = spec.dynamicZ ? 0 : spec.subOffset;
        snap.z = qRound(item->z());
        snap.dynamic = spec.dynamicZ;
        snap.anchorNote = QString::fromLatin1(spec.anchorNote);
        snap.visible = item->isVisible();
        snap.geometry = QRectF(item->x(), item->y(), item->width(), item->height());
        snap.tag = entry.tag;
        result.append(std::move(snap));
    }
    return result;
}
