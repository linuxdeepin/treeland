// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "placementtracker.h"

#include "common/treelandlogging.h"
#include "core/rootsurfacecontainer.h"
#include "output.h"
#include "outputmanager.h"

#include <QSet>

PlacementTracker::PlacementTracker(RootSurfaceContainer *rootContainer,
                                   OutputManager *outputManager,
                                   QObject *parent)
    : QObject(parent)
    , m_rootContainer(rootContainer)
    , m_outputManager(outputManager)
{
    Q_ASSERT(m_rootContainer);
    Q_ASSERT(m_outputManager);

    connect(m_rootContainer, &RootSurfaceContainer::surfaceAdded, this, &PlacementTracker::add);
    connect(m_rootContainer, &RootSurfaceContainer::surfaceRemoved, this, &PlacementTracker::remove);

    const auto existing = m_rootContainer->surfaces();
    for (SurfaceWrapper *surface : existing) {
        add(surface);
    }
}

bool PlacementTracker::isCandidateType(const SurfaceWrapper *surface)
{
    return surface
        && (surface->type() == SurfaceWrapper::Type::XdgToplevel
            || surface->type() == SurfaceWrapper::Type::XWayland);
}

bool PlacementTracker::isTrackable(const SurfaceWrapper *surface)
{
    return isCandidateType(surface)
        && !surface->isAboutToRemove()
        && !surface->isIMCandidatePanel()
        && !surface->isSnapMask()
        && surface->surfaceRole() != SurfaceWrapper::SurfaceRole::Overlay
        && surface->surfaceRole() != SurfaceWrapper::SurfaceRole::PrivilegedOverlay;
}

Placement::PlacementSnapshotState PlacementTracker::snapshotState(const WindowData &data)
{
    return {
        .outputId = data.outputId,
        .state = static_cast<int>(data.state),
        .tileMode = static_cast<int>(data.tileMode),
        .interactiveMoveResizeCount = data.interactiveMoveResizeCount,
    };
}

PlacementTracker::WindowData PlacementTracker::dataForWindow(const SurfaceWrapper *surface) const
{
    WindowData data;
    if (!surface)
        return data;

    Output *owns = surface->ownsOutput();
    data.outputId = owns ? owns->getOutputId() : QString();
    data.geometry = surface->geometry();
    data.normalGeometry = surface->normalGeometry();
    data.normalGeometryArea = surface->normalGeometryArea();
    data.state = surface->surfaceState();
    data.tileMode = surface->tileMode();
    data.tilingGeometry = surface->tilingGeometry();
    data.interactiveMoveResizeCount = surface->interactiveMoveResizeCount();
    return data;
}

void PlacementTracker::eraseSurface(SurfaceWrapper *surface)
{
    if (!surface)
        return;

    m_savedWindows.removeOne(surface);
    m_lastRestoreData.remove(surface);
    for (auto it = m_data.begin(); it != m_data.end();) {
        it->remove(surface);
        if (it->isEmpty() && it.key() != m_currentKey)
            it = m_data.erase(it);
        else
            ++it;
    }
}

bool PlacementTracker::canSave(const SurfaceWrapper *surface) const
{
    return m_inhibitCount == 0 && !m_currentKey.isEmpty() && isTrackable(surface);
}

PlacementTracker::WindowData *PlacementTracker::ensureCurrentEntry(SurfaceWrapper *surface)
{
    auto &dataMap = m_data[m_currentKey];
    auto it = dataMap.find(surface);
    if (it != dataMap.end() && it->isValid())
        return &it.value();

    const WindowData full = dataForWindow(surface);
    if (!full.isValid()) {
        if (it != dataMap.end())
            dataMap.erase(it);
        return nullptr;
    }

    return &dataMap.insert(surface, full).value();
}

void PlacementTracker::init(const QString &key)
{
    m_currentKey = key;
    m_lastRestoreData.clear();

    if (m_currentKey.isEmpty())
        return;

    auto &dataMap = m_data[m_currentKey];
    for (SurfaceWrapper *surface : std::as_const(m_savedWindows)) {
        if (!isTrackable(surface))
            continue;
        const WindowData data = dataForWindow(surface);
        if (data.isValid())
            dataMap[surface] = data;
    }
}

void PlacementTracker::inhibit()
{
    ++m_inhibitCount;
}

void PlacementTracker::uninhibit()
{
    Q_ASSERT(m_inhibitCount > 0);
    if (m_inhibitCount > 0)
        --m_inhibitCount;
}

void PlacementTracker::add(SurfaceWrapper *surface)
{
    if (!surface || m_savedWindows.contains(surface))
        return;

    connect(surface,
            &SurfaceWrapper::aboutToBeInvalidated,
            this,
            &PlacementTracker::onSurfaceInvalidated,
            Qt::UniqueConnection);
    connect(surface,
            &QObject::destroyed,
            this,
            &PlacementTracker::onSurfaceDestroyed,
            Qt::UniqueConnection);

    // Prelaunched apps enter the workspace as SplashScreen wrappers and convert
    // in-place to XdgToplevel/XWayland without re-emitting surfaceAdded().
    if (surface->type() == SurfaceWrapper::Type::SplashScreen) {
        connect(surface,
                &SurfaceWrapper::typeChanged,
                this,
                &PlacementTracker::onSurfaceTypeChanged,
                Qt::UniqueConnection);
        return;
    }

    if (!isCandidateType(surface))
        return;

    connect(surface, &SurfaceWrapper::geometryChanged,
            this, &PlacementTracker::onSurfaceGeometryChanged, Qt::UniqueConnection);
    connect(surface, &SurfaceWrapper::normalGeometryChanged,
            this, &PlacementTracker::onSurfaceNormalGeometryChanged, Qt::UniqueConnection);
    connect(surface, &SurfaceWrapper::ownsOutputChanged,
            this, &PlacementTracker::onSurfaceOwnsOutputChanged, Qt::UniqueConnection);
    connect(surface, &SurfaceWrapper::surfaceStateChanged,
            this, &PlacementTracker::onSurfaceStateChanged, Qt::UniqueConnection);
    connect(surface, &SurfaceWrapper::tileModeChanged,
            this, &PlacementTracker::onSurfaceTileModeChanged, Qt::UniqueConnection);
    connect(surface, &SurfaceWrapper::interactiveMoveResizeCountChanged,
            this, &PlacementTracker::onSurfaceInteractionFinished, Qt::UniqueConnection);
    connect(surface, &SurfaceWrapper::surfaceRoleChanged,
            this, &PlacementTracker::onSurfaceRoleChanged, Qt::UniqueConnection);

    m_savedWindows.append(surface);

    if (canSave(surface)) {
        const WindowData data = dataForWindow(surface);
        if (data.isValid())
            m_data[m_currentKey][surface] = data;
    }
}

void PlacementTracker::remove(SurfaceWrapper *surface)
{
    if (!surface)
        return;

    // Only stop live tracking when a surface leaves RootSurfaceContainer (e.g.
    // temporary reparenting in ShellHandler): preserve saved layout snapshots
    // and keep lifecycle cleanup wired until aboutToBeInvalidated / destroyed.
    disconnect(surface, &SurfaceWrapper::typeChanged, this, &PlacementTracker::onSurfaceTypeChanged);
    disconnect(surface, &SurfaceWrapper::geometryChanged, this, &PlacementTracker::onSurfaceGeometryChanged);
    disconnect(surface, &SurfaceWrapper::normalGeometryChanged, this, &PlacementTracker::onSurfaceNormalGeometryChanged);
    disconnect(surface, &SurfaceWrapper::ownsOutputChanged, this, &PlacementTracker::onSurfaceOwnsOutputChanged);
    disconnect(surface, &SurfaceWrapper::surfaceStateChanged, this, &PlacementTracker::onSurfaceStateChanged);
    disconnect(surface, &SurfaceWrapper::tileModeChanged, this, &PlacementTracker::onSurfaceTileModeChanged);
    disconnect(surface, &SurfaceWrapper::interactiveMoveResizeCountChanged, this, &PlacementTracker::onSurfaceInteractionFinished);
    disconnect(surface, &SurfaceWrapper::surfaceRoleChanged, this, &PlacementTracker::onSurfaceRoleChanged);
    m_savedWindows.removeOne(surface);
}

void PlacementTracker::restore(const QString &key)
{
    if (key == m_currentKey)
        return;

    if (key.isEmpty()) {
        m_currentKey.clear();
        return;
    }

    QSet<QString> activeOutputIds;
    const auto activeOutputs = m_outputManager->activeLayoutOutputs();
    activeOutputIds.reserve(activeOutputs.size());
    for (Output *output : activeOutputs) {
        const QString id = output ? output->getOutputId() : QString();
        if (!id.isEmpty())
            activeOutputIds.insert(id);
    }

    // Snapshot the previous layout's map by value: the next line may insert a new
    // `key` into m_data, which can rehash the outer QHash and invalidate any
    // iterator into it. QHash is implicitly shared, so this copy is cheap.
    const auto oldMap = !m_currentKey.isEmpty() ? m_data.value(m_currentKey) : QHash<SurfaceWrapper *, WindowData>{};
    auto &dataMap = m_data[key];

    qCDebug(lcTlOutput) << "PlacementTracker::restore layout" << m_currentKey << "->" << key
                        << "activeOutputs" << activeOutputIds
                        << "trackedWindows" << m_savedWindows.size()
                        << "savedInTarget" << dataMap.size();

    inhibit();
    const auto windows = m_savedWindows;
    for (SurfaceWrapper *surface : windows) {
        if (!isTrackable(surface)) {
            qCDebug(lcTlOutput) << "Skip restore for" << (surface ? surface->appId() : QString())
                                << "reason=untrackable"
                                << "role" << (surface ? static_cast<int>(surface->surfaceRole()) : -1);
            continue;
        }
        if (m_rootContainer->isSurfaceInMoveResize(surface)) {
            qCDebug(lcTlOutput) << "Skip restore for" << surface->appId()
                                << "reason=in-move-resize"
                                << "targetLayout" << key;
            continue;
        }

        const auto it = dataMap.constFind(surface);
        if (it == dataMap.constEnd() || !it->isValid()) {
            Output *owns = surface->ownsOutput();
            qCDebug(lcTlOutput) << "Skip restore for" << surface->appId()
                                << "reason=no-saved-snapshot"
                                << "targetLayout" << key
                                << "currentOutput" << (owns ? owns->getOutputId() : QString());
        } else {
            const WindowData &saved = it.value();
            const Placement::PlacementSnapshotState current = snapshotState(dataForWindow(surface));
            const Placement::PlacementSnapshotState target = snapshotState(saved);

            std::optional<Placement::PlacementSnapshotState> lastRestore;
            if (const auto lastIt = m_lastRestoreData.constFind(surface);
                lastIt != m_lastRestoreData.constEnd()) {
                lastRestore = snapshotState(lastIt.value());
            }

            std::optional<Placement::PlacementSnapshotState> previous;
            if (const auto prevIt = oldMap.constFind(surface); prevIt != oldMap.constEnd())
                previous = snapshotState(prevIt.value());

            if (Placement::shouldRestorePlacement(current, target, lastRestore, previous, activeOutputIds)) {
                if (Output *targetOutput = m_outputManager->findActiveOutput(saved.outputId, saved.geometry)) {
                    qCDebug(lcTlOutput) << "Restoring placement for" << surface->appId()
                                        << "to output" << saved.outputId
                                        << "layout" << key
                                        << "state" << static_cast<int>(saved.state)
                                        << "geometry" << saved.geometry;
                    surface->restorePlacement(targetOutput,
                                              saved.state,
                                              saved.tileMode,
                                              saved.geometry,
                                              saved.normalGeometry,
                                              saved.normalGeometryArea,
                                              saved.tilingGeometry);
                    if (const WindowData restored = dataForWindow(surface); restored.isValid())
                        m_lastRestoreData[surface] = restored;
                } else {
                    qCDebug(lcTlOutput) << "Skip restore for" << surface->appId()
                                        << "reason=target-output-not-found"
                                        << "savedOutput" << saved.outputId
                                        << "targetLayout" << key;
                }
            } else {
                qCDebug(lcTlOutput) << "Skip restore for" << surface->appId()
                                    << "reason=intent-changed"
                                    << "current(out,state,tile,cnt)" << current.outputId
                                    << current.state << current.tileMode << current.interactiveMoveResizeCount
                                    << "target(out,state,tile,cnt)" << target.outputId
                                    << target.state << target.tileMode << target.interactiveMoveResizeCount
                                    << "hasLastRestore" << lastRestore.has_value()
                                    << "hasPrevious" << previous.has_value();
            }
        }

        // Record live state back into the target layout map (even when skipped):
        // skipping restore adopts the window's user-modified placement as the new baseline.
        if (const WindowData updated = dataForWindow(surface); updated.isValid())
            dataMap[surface] = updated;
        else
            dataMap.remove(surface);
    }
    uninhibit();
    m_currentKey = key;
}

void PlacementTracker::onSurfaceGeometryChanged()
{
    auto *surface = qobject_cast<SurfaceWrapper *>(sender());
    if (!canSave(surface))
        return;

    if (WindowData *entry = ensureCurrentEntry(surface))
        entry->geometry = surface->geometry();
}

void PlacementTracker::onSurfaceNormalGeometryChanged()
{
    auto *surface = qobject_cast<SurfaceWrapper *>(sender());
    if (!canSave(surface))
        return;

    if (WindowData *entry = ensureCurrentEntry(surface)) {
        entry->normalGeometry = surface->normalGeometry();
        entry->normalGeometryArea = surface->normalGeometryArea();
    }
}

void PlacementTracker::onSurfaceOwnsOutputChanged()
{
    auto *surface = qobject_cast<SurfaceWrapper *>(sender());
    if (!canSave(surface))
        return;

    Output *owns = surface->ownsOutput();
    const QString outputId = owns ? owns->getOutputId() : QString();
    if (outputId.isEmpty()) {
        m_data[m_currentKey].remove(surface);
        return;
    }

    if (WindowData *entry = ensureCurrentEntry(surface))
        entry->outputId = outputId;
}

void PlacementTracker::onSurfaceStateChanged()
{
    auto *surface = qobject_cast<SurfaceWrapper *>(sender());
    if (!canSave(surface))
        return;

    if (WindowData *entry = ensureCurrentEntry(surface)) {
        entry->state = surface->surfaceState();
        entry->tileMode = surface->tileMode();
        entry->tilingGeometry = surface->tilingGeometry();
    }
}

void PlacementTracker::onSurfaceTileModeChanged()
{
    auto *surface = qobject_cast<SurfaceWrapper *>(sender());
    if (!canSave(surface))
        return;

    if (WindowData *entry = ensureCurrentEntry(surface)) {
        entry->tileMode = surface->tileMode();
        entry->tilingGeometry = surface->tilingGeometry();
    }
}

void PlacementTracker::onSurfaceInteractionFinished()
{
    auto *surface = qobject_cast<SurfaceWrapper *>(sender());
    if (!canSave(surface))
        return;

    if (WindowData *entry = ensureCurrentEntry(surface))
        entry->interactiveMoveResizeCount = surface->interactiveMoveResizeCount();
}

void PlacementTracker::onSurfaceRoleChanged()
{
    auto *surface = qobject_cast<SurfaceWrapper *>(sender());
    if (!surface)
        return;

    if (!isTrackable(surface)) {
        m_lastRestoreData.remove(surface);
        for (auto &dataMap : m_data) {
            dataMap.remove(surface);
        }
        return;
    }

    if (canSave(surface)) {
        const WindowData data = dataForWindow(surface);
        if (data.isValid())
            m_data[m_currentKey][surface] = data;
    }
}

void PlacementTracker::onSurfaceTypeChanged()
{
    auto *surface = qobject_cast<SurfaceWrapper *>(sender());
    if (!surface || !isCandidateType(surface))
        return;

    disconnect(surface,
               &SurfaceWrapper::typeChanged,
               this,
               &PlacementTracker::onSurfaceTypeChanged);
    add(surface);
}

void PlacementTracker::onSurfaceInvalidated()
{
    if (auto *surface = qobject_cast<SurfaceWrapper *>(sender())) {
        disconnect(surface, nullptr, this, nullptr);
        eraseSurface(surface);
    }
}

void PlacementTracker::onSurfaceDestroyed(QObject *obj)
{
    eraseSurface(static_cast<SurfaceWrapper *>(obj));
}
