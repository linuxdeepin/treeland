// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "stackingorder.h"

#include <QScopeGuard>
#include <QSet>
#include <utility>

void StackingOrder::reindex()
{
    m_index.clear();
    m_index.reserve(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i) {
        if (QObject *item = m_entries.at(i).item.data())
            m_index.insert(item, i);
    }
}

void StackingOrder::ensureChildCount() const
{
    if (!m_childCountDirty)
        return;
    auto *self = const_cast<StackingOrder *>(this);
    self->m_childCount.clear();
    for (auto it = m_parents.cbegin(); it != m_parents.cend(); ++it) {
        QObject *parent = it.value().data();
        if (!parent || !contains(it.key()))
            continue;
        ++self->m_childCount[parent];
    }
    self->m_childCountDirty = false;
}

int StackingOrder::indexOf(const QObject *item) const
{
    if (!item)
        return -1;
    return m_index.value(item, -1);
}

void StackingOrder::prune()
{
    // Lazy cleanup: only when a QPointer actually went null do we pay for a
    // full pass and rebuild the parent map. In the common case this is O(n)
    // over the entries without touching the hash tables.
    bool anyNull = false;
    for (const Entry &entry : std::as_const(m_entries)) {
        if (!entry.item) {
            anyNull = true;
            break;
        }
    }
    bool pendingNull = false;
    for (const PendingParentKey &key : std::as_const(m_pendingParentKeys)) {
        if (!key.guard) {
            pendingNull = true;
            break;
        }
    }
    if (!anyNull && !pendingNull)
        return;

    if (anyNull) {
        for (int i = m_entries.size() - 1; i >= 0; --i) {
            if (!m_entries.at(i).item)
                m_entries.removeAt(i);
        }
    }
    pruneParents();
}

void StackingOrder::pruneParents()
{
    // Rebuild the link map from the entries that still exist plus the keys
    // registered before their item entered m_entries. A destroyed item that
    // never went through remove() otherwise leaves a dangling key behind.
    QHash<QObject *, QPointer<QObject>> alive;
    alive.reserve(m_parents.size());
    for (const Entry &entry : std::as_const(m_entries)) {
        QObject *item = entry.item.data();
        if (!item)
            continue;
        const QPointer<QObject> parent = m_parents.value(item);
        if (parent)
            alive.insert(item, parent);
    }
    QList<PendingParentKey> pending;
    pending.reserve(m_pendingParentKeys.size());
    for (const PendingParentKey &key : std::as_const(m_pendingParentKeys)) {
        if (!key.guard)
            continue;
        pending.append(key);
        if (!alive.contains(key.item)) {
            const QPointer<QObject> parent = m_parents.value(key.item);
            if (parent)
                alive.insert(key.item, parent);
        }
    }
    m_parents = std::move(alive);
    m_pendingParentKeys = std::move(pending);
    reindex();
    m_childCountDirty = true;
}

QObject *StackingOrder::parentOf(const QObject *item) const
{
    return m_parents.value(const_cast<QObject *>(item)).data();
}

bool StackingOrder::isDescendantOf(QObject *item, QObject *ancestor) const
{
    for (QObject *p = m_parents.value(item).data(); p; p = m_parents.value(p).data()) {
        if (p == ancestor)
            return true;
    }
    return false;
}

bool StackingOrder::isDirectChild(QObject *item, QObject *parent) const
{
    return item && parent && m_parents.value(item).data() == parent;
}

int StackingOrder::childrenGroupEndIndex(QObject *parent) const
{
    // A parent's group is the parent plus every descendant hoisted directly
    // after it; the end is the last entry of that contiguous run. Only
    // descendants of `parent` count, so a sibling of the parent that also has
    // a parent link does not extend the group.
    const int parentIndex = indexOf(parent);
    if (parentIndex < 0)
        return -1;
    const StackingLayer parentLayer = m_entries.at(parentIndex).layer;

    QSet<QObject *> descendants;
    for (const Entry &entry : std::as_const(m_entries)) {
        QObject *candidate = entry.item.data();
        if (!candidate)
            continue;
        for (QObject *p = m_parents.value(candidate).data(); p; p = m_parents.value(p).data()) {
            if (p == parent) {
                descendants.insert(candidate);
                break;
            }
        }
    }

    int end = parentIndex;
    for (int i = parentIndex + 1; i < m_entries.size(); ++i) {
        if (m_entries.at(i).layer != parentLayer)
            break;
        if (!descendants.contains(m_entries.at(i).item.data()))
            break;
        end = i;
    }
    return end;
}

int StackingOrder::layerEndInsertIndex(StackingLayer layer) const
{
    int index = 0;
    const int r = rank(layer);
    while (index < m_entries.size() && rank(m_entries.at(index).layer) <= r)
        ++index;
    return index;
}

int StackingOrder::layerBeginInsertIndex(StackingLayer layer) const
{
    int index = 0;
    const int r = rank(layer);
    while (index < m_entries.size() && rank(m_entries.at(index).layer) < r)
        ++index;
    return index;
}

void StackingOrder::recordPendingParentKey(QObject *item)
{
    if (!item)
        return;
    for (const PendingParentKey &key : std::as_const(m_pendingParentKeys)) {
        if (key.item == item)
            return;
    }
    m_pendingParentKeys.append(PendingParentKey{ item, QPointer<QObject>(item) });
}

void StackingOrder::untrackPendingParentKey(QObject *item)
{
    for (int i = m_pendingParentKeys.size() - 1; i >= 0; --i) {
        const PendingParentKey &key = m_pendingParentKeys.at(i);
        if (key.item == item || !key.guard)
            m_pendingParentKeys.removeAt(i);
    }
}

void StackingOrder::detachOwnParent(QObject *item)
{
    auto it = m_parents.find(item);
    if (it == m_parents.end())
        return;
    m_parents.erase(it);
    markChildCountDirty();
    untrackPendingParentKey(item);
}

void StackingOrder::clearChildLinks(QObject *item)
{
    const QList<QObject *> keys = m_parents.keys();
    for (QObject *key : keys) {
        if (m_parents.value(key).data() == item) {
            m_parents.remove(key);
            untrackPendingParentKey(key);
            markChildCountDirty();
        }
    }
}

void StackingOrder::insert(QObject *item, StackingLayer newLayer, QObject *parent)
{
    if (!item)
        return;
    prune();
    const int existing = indexOf(item);
    if (existing >= 0) {
        m_entries.removeAt(existing);
        markChildCountDirty();
        reindex();
    }
    // Re-inserting an existing item keeps its parent link unless the caller
    // passes a new parent. Use setParent(item, nullptr) to detach it.
    if (parent && parent != item && !isDescendantOf(parent, item)) {
        QObject *oldParent = m_parents.value(item).data();
        if (oldParent != parent) {
            detachOwnParent(item);
            m_parents.insert(item, parent);
            if (oldParent && contains(oldParent))
                hoistChildrenAfter(oldParent);
        }
    } else if (parent && isDescendantOf(parent, item)) {
        parent = nullptr;
    }

    int insertAt = layerEndInsertIndex(newLayer);
    if (parent && parent != item && layer(parent) == newLayer) {
        // A child joins the end of its parent's group so it paints directly
        // above the parent and its siblings, not above the whole band.
        const int groupEnd = childrenGroupEndIndex(parent);
        if (groupEnd >= 0)
            insertAt = groupEnd + 1;
    }
    m_entries.insert(insertAt, Entry{ item, newLayer });
    untrackPendingParentKey(item);
    markChildCountDirty();
    reindex();
    if (parent && parent != item)
        hoistChildrenAfter(parent);
    hoistChildrenAfter(item);
    hoistParentGroupOf(item);
}

void StackingOrder::remove(QObject *item)
{
    prune();
    const int index = indexOf(item);
    if (index < 0)
        return;
    // Detach while the entry is still registered so its counted parent link is
    // decremented; children of the removed item become independent so they keep
    // their own layer and order instead of vanishing with the parent.
    detachOwnParent(item);
    clearChildLinks(item);
    untrackPendingParentKey(item);
    m_entries.removeAt(index);
    markChildCountDirty();
    reindex();
}

void StackingOrder::clear()
{
    m_entries.clear();
    m_parents.clear();
    m_pendingParentKeys.clear();
    m_index.clear();
    m_childCount.clear();
    m_childCountDirty = true;
}

bool StackingOrder::contains(QObject *item) const
{
    return indexOf(item) >= 0;
}

StackingLayer StackingOrder::layer(QObject *item) const
{
    const int index = indexOf(item);
    return index < 0 ? StackingLayer::Unset : m_entries.at(index).layer;
}

void StackingOrder::setParent(QObject *item, QObject *parent)
{
    if (!item)
        return;
    prune();
    if (!parent || parent == item)
        parent = nullptr;
    if (parent && isDescendantOf(parent, item))
        return;
    QObject *oldParent = m_parents.value(item).data();
    if (oldParent == parent)
        return;

    detachOwnParent(item);
    if (parent) {
        m_parents.insert(item, parent);
        markChildCountDirty();
        if (!contains(item))
            recordPendingParentKey(item);
    }

    if (!contains(item))
        return;

    // The previous group keeps its contiguity after losing a member.
    if (oldParent && contains(oldParent))
        hoistChildrenAfter(oldParent);

    if (parent && contains(parent) && layer(parent) == layer(item)) {
        // Joining a same-band parent moves the item into that parent's group.
        const int itemIndex = indexOf(item);
        const int parentIndex = indexOf(parent);
        const int groupEnd = directChildCount(parent) > 0
            ? childrenGroupEndIndex(parent)
            : parentIndex;
        const bool inside = itemIndex > parentIndex && itemIndex <= groupEnd;
        if (!inside) {
            const Entry entry = m_entries.takeAt(itemIndex);
            reindex();
            const int targetParent = indexOf(parent);
            const int targetEnd = directChildCount(parent) > 0
                ? childrenGroupEndIndex(parent)
                : targetParent;
            m_entries.insert(targetEnd + 1, entry);
            reindex();
        }
        hoistChildrenAfter(parent);
    }
}

void StackingOrder::setLayer(QObject *item, StackingLayer newLayer)
{
    prune();
    const int index = indexOf(item);
    if (index < 0)
        return;
    if (m_entries.at(index).layer == newLayer)
        return;

    QObject *parent = m_parents.value(item).data();
    m_entries.removeAt(index);
    reindex();
    int insertAt = layerEndInsertIndex(newLayer);
    if (parent && layer(parent) == newLayer) {
        const int groupEnd = childrenGroupEndIndex(parent);
        if (groupEnd >= 0)
            insertAt = groupEnd + 1;
    }
    m_entries.insert(insertAt, Entry{ item, newLayer });
    reindex();
    if (parent && layer(parent) == newLayer)
        hoistChildrenAfter(parent);
    hoistChildrenAfter(item);
    hoistParentGroupOf(item);
}

int StackingOrder::directChildCount(const QObject *item) const
{
    ensureChildCount();
    return m_childCount.value(item, 0);
}

QObject *StackingOrder::sameLayerGroupRoot(QObject *item) const
{
    // Topmost ancestor reachable through same-band parent links. Inserting
    // next to any member of a same-band group must not split the group.
    QObject *root = item;
    while (root) {
        QObject *parent = m_parents.value(root).data();
        if (!parent || !contains(parent) || layer(parent) != layer(root))
            break;
        root = parent;
    }
    return root;
}

void StackingOrder::hoistParentGroupOf(QObject *item)
{
    // After moving `item` inside its band, restore the parent group's
    // contiguity so a same-band child stays in its parent's chain (the child's
    // relative order among its siblings is preserved by hoistChildrenAfter()).
    QObject *parent = m_parents.value(item).data();
    if (!parent || !contains(parent))
        return;
    if (layer(parent) != layer(item))
        return;
    hoistChildrenAfter(parent);
}

void StackingOrder::hoistChildrenAfter(QObject *item)
{
    const int parentIndex = indexOf(item);
    if (parentIndex < 0)
        return;
    // Fast path: most items have no direct children at all.
    if (directChildCount(item) <= 0)
        return;
    const StackingLayer parentLayer = m_entries.at(parentIndex).layer;

    QList<QObject *> children;
    for (const Entry &entry : std::as_const(m_entries)) {
        QObject *candidate = entry.item.data();
        if (candidate && entry.layer == parentLayer && isDirectChild(candidate, item))
            children.append(candidate);
    }
    if (children.isEmpty())
        return;

    // Collect the direct children plus all of their same-band descendants, so
    // the whole subtree is rebuilt right after the parent without another
    // parent's child landing in the middle.
    QSet<QObject *> group;
    QList<QObject *> pending = children;
    while (!pending.isEmpty()) {
        QObject *node = pending.takeLast();
        if (group.contains(node))
            continue;
        const int nodeIndex = indexOf(node);
        if (nodeIndex < 0 || m_entries.at(nodeIndex).layer != parentLayer)
            continue;
        group.insert(node);
        for (const Entry &entry : std::as_const(m_entries)) {
            QObject *candidate = entry.item.data();
            if (candidate && candidate != node && isDirectChild(candidate, node))
                pending.append(candidate);
        }
    }

    // Pull the group out (keeping relative order), then insert it right after
    // the parent.
    QList<Entry> moved;
    moved.reserve(group.size());
    QList<Entry> kept;
    kept.reserve(m_entries.size() - group.size());
    for (const Entry &entry : std::as_const(m_entries)) {
        if (group.contains(entry.item.data()))
            moved.append(entry);
        else
            kept.append(entry);
    }

    int newParentIndex = -1;
    for (int i = 0; i < kept.size(); ++i) {
        if (kept.at(i).item.data() == item) {
            newParentIndex = i;
            break;
        }
    }
    if (newParentIndex < 0)
        return;
    int insertIndex = newParentIndex + 1;
    for (const Entry &entry : std::as_const(moved))
        kept.insert(insertIndex++, entry);
    m_entries = std::move(kept);
    reindex();

    // Recurse into the direct children so nested groups are contiguous too.
    for (QObject *child : std::as_const(children))
        hoistChildrenAfter(child);
}

void StackingOrder::raise(QObject *item)
{
    const int index = indexOf(item);
    if (index < 0)
        return;
    const Entry entry = m_entries.takeAt(index);
    const int insertAt = layerEndInsertIndex(entry.layer);
    m_entries.insert(insertAt, entry);
    reindex();
    hoistChildrenAfter(item);
    hoistParentGroupOf(item);
}

void StackingOrder::lower(QObject *item)
{
    const int index = indexOf(item);
    if (index < 0)
        return;
    const Entry entry = m_entries.takeAt(index);
    reindex();
    const int insertAt = layerBeginInsertIndex(entry.layer);
    m_entries.insert(insertAt, entry);
    reindex();
    hoistChildrenAfter(item);
    hoistParentGroupOf(item);
}

void StackingOrder::raiseChild(QObject *item)
{
    const int index = indexOf(item);
    if (index < 0)
        return;
    QObject *parent = m_parents.value(item).data();
    if (!parent || !contains(parent)) {
        raise(item);
        return;
    }
    const StackingLayer itemLayer = m_entries.at(index).layer;
    if (itemLayer != layer(parent)) {
        // A child in another band (e.g. a popup in the Popup band above its
        // Normal parent) has no group inside the parent's band: move it within its
        // own band so the table stays sorted by layer.
        raise(item);
        return;
    }
    const int groupEnd = childrenGroupEndIndex(parent);
    if (groupEnd < 0) {
        raise(item);
        return;
    }
    const Entry entry = m_entries.takeAt(index);
    // The group shrinks by one when item was inside it, so the end index stays
    // valid for inserting at the tail.
    const int insertAt = qMin(groupEnd, m_entries.size());
    m_entries.insert(insertAt, entry);
    reindex();
    hoistChildrenAfter(item);
}

void StackingOrder::lowerChild(QObject *item)
{
    const int index = indexOf(item);
    if (index < 0)
        return;
    QObject *parent = m_parents.value(item).data();
    if (!parent || !contains(parent)) {
        lower(item);
        return;
    }
    const StackingLayer itemLayer = m_entries.at(index).layer;
    if (itemLayer != layer(parent)) {
        lower(item);
        return;
    }
    const int parentIndex = indexOf(parent);
    if (parentIndex < 0) {
        lower(item);
        return;
    }
    const Entry entry = m_entries.takeAt(index);
    reindex();
    const int insertAt = indexOf(parent) + 1;
    m_entries.insert(insertAt, entry);
    reindex();
    hoistChildrenAfter(item);
}

bool StackingOrder::insertAbove(QObject *item, QObject *sibling)
{
    if (!item || !sibling || item == sibling)
        return false;
    const int itemIndex = indexOf(item);
    const int siblingIndex = indexOf(sibling);
    if (itemIndex < 0 || siblingIndex < 0)
        return false;
    if (m_entries.at(itemIndex).layer != m_entries.at(siblingIndex).layer)
        return false; // different bands: order is fixed

    const Entry entry = m_entries.takeAt(itemIndex);
    reindex();
    QObject *anchor = sameLayerGroupRoot(sibling);
    const int anchorIndex = indexOf(anchor);
    // Keep a same-band parent/child group contiguous: placing an outsider
    // directly above any member joins the end of that group, not its middle.
    int insertAt = anchorIndex + 1;
    if (!isDescendantOf(item, anchor) && anchor != item) {
        const int groupEnd = directChildCount(anchor) > 0
            ? childrenGroupEndIndex(anchor)
            : anchorIndex;
        if (groupEnd >= anchorIndex)
            insertAt = groupEnd + 1;
    }
    m_entries.insert(insertAt, entry);
    reindex();
    hoistChildrenAfter(item);
    hoistParentGroupOf(item);
    return true;
}

bool StackingOrder::insertBelow(QObject *item, QObject *sibling)
{
    if (!item || !sibling || item == sibling)
        return false;
    const int itemIndex = indexOf(item);
    const int siblingIndex = indexOf(sibling);
    if (itemIndex < 0 || siblingIndex < 0)
        return false;
    if (m_entries.at(itemIndex).layer != m_entries.at(siblingIndex).layer)
        return false;

    const Entry entry = m_entries.takeAt(itemIndex);
    reindex();
    QObject *anchor = sameLayerGroupRoot(sibling);
    const int anchorIndex = indexOf(anchor);
    int insertAt = anchorIndex;
    if (isDescendantOf(item, anchor) && anchor != item) {
        // A member going below its own group stays directly after the anchor.
        insertAt = anchorIndex + 1;
    }
    m_entries.insert(insertAt, entry);
    reindex();
    hoistChildrenAfter(item);
    hoistParentGroupOf(item);
    return true;
}

QList<QObject *> StackingOrder::ordered() const
{
    QList<QObject *> result;
    result.reserve(m_entries.size());
    for (const Entry &entry : m_entries) {
        if (entry.item)
            result.append(entry.item.data());
    }
    return result;
}

QList<QObject *> StackingOrder::orderedInLayer(StackingLayer layer) const
{
    QList<QObject *> result;
    for (const Entry &entry : m_entries) {
        if (entry.layer == layer && entry.item)
            result.append(entry.item.data());
    }
    return result;
}

StackingUpdateTransaction::StackingUpdateTransaction(FlushCallback callback)
    : m_flushCallback(std::move(callback))
{
}

void StackingUpdateTransaction::setFlushCallback(FlushCallback callback)
{
    m_flushCallback = std::move(callback);
}

void StackingUpdateTransaction::begin()
{
    ++m_blockCount;
}

void StackingUpdateTransaction::end()
{
    Q_ASSERT(m_blockCount > 0);
    if (m_blockCount == 0)
        return;
    if (--m_blockCount == 0 && hasPendingWork() && !m_flushing)
        flush();
}

void StackingUpdateTransaction::markBandDirty(StackingLayer layer)
{
    if (layer == StackingLayer::Unset)
        return;
    m_dirtyBands.insert(layer);
    if (!isBlocked() && !m_flushing)
        flush();
}

void StackingUpdateTransaction::markFullDirty()
{
    m_fullDirty = true;
    if (!isBlocked() && !m_flushing)
        flush();
}

void StackingUpdateTransaction::flush()
{
    if (isBlocked() || m_flushing || !hasPendingWork())
        return;

    m_flushing = true;
    [[maybe_unused]] auto resetFlushing = qScopeGuard([this] {
        m_flushing = false;
    });

    constexpr int MaxReenterPasses = 8;
    int passes = 0;
    while (hasPendingWork() && m_blockCount == 0) {
        if (passes >= MaxReenterPasses) {
            Q_ASSERT_X(false,
                       "StackingUpdateTransaction::flush",
                       "Exceeded maximum re-entrant flush passes");
            m_dirtyBands.clear();
            m_fullDirty = false;
            break;
        }
        ++passes;

        QSet<StackingLayer> bands;
        bands.swap(m_dirtyBands);
        const bool full = std::exchange(m_fullDirty, false);
        ++m_flushCount;

        if (m_flushCallback)
            m_flushCallback(bands, full);
    }
}
