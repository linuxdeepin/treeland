// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "stackingorder.h"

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

void StackingOrder::rebuildChildCounts()
{
    m_childCount.clear();
    for (auto it = m_parents.cbegin(); it != m_parents.cend(); ++it) {
        if (it.key() && it.value())
            ++m_childCount[it.value().data()];
    }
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
    if (!anyNull)
        return;

    for (int i = m_entries.size() - 1; i >= 0; --i) {
        if (!m_entries.at(i).item)
            m_entries.removeAt(i);
    }
    pruneParents();
}

void StackingOrder::pruneParents()
{
    // Rebuild the link map from the entries that still exist: keys are raw
    // pointers, so a destroyed item that never went through remove() leaves a
    // dangling key that can only be detected by checking membership here.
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
    m_parents = std::move(alive);
    rebuildChildCounts();
    reindex();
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

void StackingOrder::resetParentOf(QObject *item)
{
    if (!m_parents.contains(item))
        return;
    if (QObject *oldParent = m_parents.value(item).data()) {
        auto it = m_childCount.find(oldParent);
        if (it != m_childCount.end() && --it.value() <= 0)
            m_childCount.erase(it);
    }
    m_parents.remove(item);
    const QList<QObject *> keys = m_parents.keys();
    for (QObject *key : keys) {
        if (m_parents.value(key).data() == item)
            m_parents.remove(key);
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
        reindex();
    }
    // Re-inserting an existing item keeps its parent link unless the caller
    // passes a new parent. Use setParent(item, nullptr) to detach it.
    if (parent && parent != item && m_parents.value(item).data() != parent) {
        resetParentOf(item);
        m_parents.insert(item, parent);
        ++m_childCount[parent];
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
    reindex();
    if (parent && parent != item)
        hoistChildrenAfter(parent);
    hoistChildrenAfter(item);
}

void StackingOrder::remove(QObject *item)
{
    prune();
    const int index = indexOf(item);
    if (index < 0)
        return;
    m_entries.removeAt(index);
    resetParentOf(item);
    reindex();
    // Children of the removed item become independent so they keep their own
    // layer and order instead of vanishing with the parent.
}

void StackingOrder::clear()
{
    m_entries.clear();
    m_parents.clear();
    m_index.clear();
    m_childCount.clear();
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
    if (parent && parent != item) {
        if (m_parents.value(item).data() != parent) {
            resetParentOf(item);
            m_parents.insert(item, parent);
            ++m_childCount[parent];
        }
    } else {
        resetParentOf(item);
    }
    if (contains(item) && parent && parent != item)
        hoistChildrenAfter(parent);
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
}

void StackingOrder::hoistChildrenAfter(QObject *item)
{
    const int parentIndex = indexOf(item);
    if (parentIndex < 0)
        return;
    // Fast path: most items have no direct children at all.
    if (m_childCount.value(item, 0) <= 0)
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

    // Remove them first, then insert in order right after the parent so the
    // child chain is contiguous and preserves its previous relative order.
    for (QObject *child : std::as_const(children)) {
        const int index = indexOf(child);
        if (index >= 0) {
            m_entries.removeAt(index);
            reindex();
        }
    }
    int insertIndex = indexOf(item) + 1;
    for (QObject *child : std::as_const(children)) {
        m_entries.insert(insertIndex++, Entry{ child, parentLayer });
        // Nested children are hoisted after their own parent in a later pass.
    }
    reindex();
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
        // A child in another band (e.g. a popup hosted in its parent's
        // container) has no group inside the parent's band: move it within its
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
    const int updatedSibling = indexOf(sibling);
    m_entries.insert(updatedSibling + 1, entry);
    reindex();
    hoistChildrenAfter(item);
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
    const int updatedSibling = indexOf(sibling);
    m_entries.insert(updatedSibling, entry);
    reindex();
    hoistChildrenAfter(item);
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
