// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "stackingorder.h"

#include "common/treelandlogging.h"

#include <QScopeGuard>
#include <QSet>
#include <utility>

namespace {

const QList<QPointer<QObject>> &emptyBucket()
{
    static const QList<QPointer<QObject>> kEmpty;
    return kEmpty;
}

int findInBucket(const QList<QPointer<QObject>> &bucket, const QObject *item)
{
    for (int i = 0; i < bucket.size(); ++i) {
        if (bucket.at(i).data() == item)
            return i;
    }
    return -1;
}

void removeFromBucket(QList<QPointer<QObject>> &bucket, const QObject *item)
{
    for (int i = bucket.size() - 1; i >= 0; --i) {
        if (bucket.at(i).data() == item)
            bucket.removeAt(i);
    }
}

void appendSubtreePreOrder(QObject *node,
                           StackingLayer layer,
                           const QHash<QObject *, QList<QObject *>> &childrenOf,
                           QSet<QObject *> &visited,
                           QList<StackingEntry> &result)
{
    if (!node || visited.contains(node))
        return;

    struct Frame
    {
        QObject *node = nullptr;
        int nextChild = 0;
    };

    QList<Frame> stack;
    visited.insert(node);
    result.append(StackingEntry{ node, layer });
    stack.append(Frame{ node, 0 });

    while (!stack.isEmpty()) {
        Frame &top = stack.last();
        const auto it = childrenOf.constFind(top.node);
        if (it == childrenOf.cend() || top.nextChild >= it->size()) {
            stack.removeLast();
            continue;
        }
        QObject *child = it->at(top.nextChild++);
        if (!child || visited.contains(child))
            continue;
        visited.insert(child);
        result.append(StackingEntry{ child, layer });
        stack.append(Frame{ child, 0 });
    }
}

} // namespace

void StackingBaseOrder::insert(QObject *item, StackingLayer layer)
{
    if (!item)
        return;
    const int newIdx = stackingLayerIndex(layer);
    if (newIdx < 0)
        return;

    const auto it = m_layers.find(item);
    if (it != m_layers.end()) {
        const int oldIdx = stackingLayerIndex(it->layer);
        if (oldIdx >= 0)
            removeFromBucket(m_buckets[static_cast<std::size_t>(oldIdx)], item);
    }

    m_buckets[static_cast<std::size_t>(newIdx)].append(item);
    m_layers.insert(item, LayerRecord{ item, layer });
}

void StackingBaseOrder::remove(QObject *item)
{
    if (!item)
        return;
    const auto it = m_layers.find(item);
    if (it == m_layers.end())
        return;

    const int idx = stackingLayerIndex(it->layer);
    if (idx >= 0)
        removeFromBucket(m_buckets[static_cast<std::size_t>(idx)], item);
    m_layers.erase(it);
}

void StackingBaseOrder::clear()
{
    for (auto &bucket : m_buckets)
        bucket.clear();
    m_layers.clear();
}

bool StackingBaseOrder::contains(const QObject *item) const
{
    if (!item)
        return false;
    const auto it = m_layers.constFind(item);
    return it != m_layers.cend() && !it->guard.isNull();
}

StackingLayer StackingBaseOrder::layer(const QObject *item) const
{
    if (!item)
        return StackingLayer::Unset;
    const auto it = m_layers.constFind(item);
    if (it == m_layers.cend() || it->guard.isNull())
        return StackingLayer::Unset;
    return it->layer;
}

void StackingBaseOrder::setLayer(QObject *item, StackingLayer newLayer)
{
    if (!item)
        return;
    const int newIdx = stackingLayerIndex(newLayer);
    if (newIdx < 0)
        return;
    const auto it = m_layers.find(item);
    if (it == m_layers.end() || it->guard.isNull())
        return;
    if (it->layer == newLayer)
        return;

    const int oldIdx = stackingLayerIndex(it->layer);
    if (oldIdx >= 0)
        removeFromBucket(m_buckets[static_cast<std::size_t>(oldIdx)], item);
    m_buckets[static_cast<std::size_t>(newIdx)].append(item);
    it->layer = newLayer;
}

void StackingBaseOrder::raise(QObject *item)
{
    if (!item)
        return;
    const int idx = stackingLayerIndex(layer(item));
    if (idx < 0)
        return;
    auto &b = m_buckets[static_cast<std::size_t>(idx)];
    removeFromBucket(b, item);
    b.append(item);
}

void StackingBaseOrder::lower(QObject *item)
{
    if (!item)
        return;
    const int idx = stackingLayerIndex(layer(item));
    if (idx < 0)
        return;
    auto &b = m_buckets[static_cast<std::size_t>(idx)];
    removeFromBucket(b, item);
    b.prepend(item);
}

namespace {
bool removeFromBucketChecked(QList<QPointer<QObject>> &bucket,
                             QObject *item,
                             QObject *target,
                             const char *caller,
                             StackingLayer layer)
{
    const int itemPos = findInBucket(bucket, item);
    const int targetPos = findInBucket(bucket, target);
    if (itemPos < 0 || targetPos < 0) {
        qCWarning(lcTlSurface)
            << caller << "item or target missing from band bucket"
            << stackingLayerName(layer) << "item=" << item << "target=" << target
            << "itemPos=" << itemPos << "targetPos=" << targetPos;
        return false;
    }
    bucket.removeAt(itemPos);
    if (findInBucket(bucket, target) < 0) {
        qCWarning(lcTlSurface)
            << caller << "target vanished from band bucket after removing item"
            << stackingLayerName(layer) << "item=" << item << "target=" << target;
        bucket.insert(qMin(itemPos, bucket.size()), item);
        return false;
    }
    return true;
}
} // namespace

bool StackingBaseOrder::moveAfter(QObject *item, QObject *target)
{
    if (!item || !target || item == target)
        return false;
    const StackingLayer itemLayer = layer(item);
    if (itemLayer == StackingLayer::Unset || itemLayer != layer(target))
        return false;
    const int idx = stackingLayerIndex(itemLayer);
    auto &b = m_buckets[static_cast<std::size_t>(idx)];
    if (!removeFromBucketChecked(b, item, target, "moveAfter", itemLayer))
        return false;
    b.insert(findInBucket(b, target) + 1, item);
    return true;
}

bool StackingBaseOrder::moveBefore(QObject *item, QObject *target)
{
    if (!item || !target || item == target)
        return false;
    const StackingLayer itemLayer = layer(item);
    if (itemLayer == StackingLayer::Unset || itemLayer != layer(target))
        return false;
    const int idx = stackingLayerIndex(itemLayer);
    auto &b = m_buckets[static_cast<std::size_t>(idx)];
    if (!removeFromBucketChecked(b, item, target, "moveBefore", itemLayer))
        return false;
    b.insert(findInBucket(b, target), item);
    return true;
}

const QList<QPointer<QObject>> &StackingBaseOrder::bucket(StackingLayer layer) const
{
    const int idx = stackingLayerIndex(layer);
    if (idx < 0)
        return emptyBucket();
    return m_buckets[static_cast<std::size_t>(idx)];
}

bool StackingBaseOrder::prune()
{
    bool removedAny = false;
    for (auto &b : m_buckets) {
        for (int i = b.size() - 1; i >= 0; --i) {
            if (!b.at(i)) {
                b.removeAt(i);
                removedAny = true;
            }
        }
    }
    for (auto it = m_layers.begin(); it != m_layers.end();) {
        if (!it->guard) {
            it = m_layers.erase(it);
            removedAny = true;
        } else {
            ++it;
        }
    }
    return removedAny;
}

bool StackingConstraints::setParent(QObject *child, QObject *parent)
{
    if (!child)
        return false;
    if (!parent || parent == child)
        return clearParent(child);
    if (isDescendantOf(parent, child))
        return false;
    if (parentOf(child) == parent)
        return false;

    m_links.insert(child, Link{ child, parent });
    return true;
}

bool StackingConstraints::clearParent(QObject *child)
{
    if (!child)
        return false;
    return m_links.remove(child) > 0;
}

bool StackingConstraints::clearChildrenOf(QObject *parent)
{
    if (!parent)
        return false;
    bool removedLive = false;
    for (auto it = m_links.begin(); it != m_links.end();) {
        if (!it->child || !it->parent) {
            it = m_links.erase(it);
            continue;
        }
        if (it->parent.data() == parent) {
            it = m_links.erase(it);
            removedLive = true;
        } else {
            ++it;
        }
    }
    return removedLive;
}

void StackingConstraints::clear()
{
    m_links.clear();
}

QObject *StackingConstraints::parentOf(const QObject *child) const
{
    if (!child)
        return nullptr;
    const auto it = m_links.constFind(child);
    if (it == m_links.cend() || !it->child || !it->parent)
        return nullptr;
    return it->parent.data();
}

bool StackingConstraints::isDirectChild(const QObject *item, const QObject *parent) const
{
    return item && parent && parentOf(item) == parent;
}

bool StackingConstraints::isDescendantOf(const QObject *item, const QObject *ancestor) const
{
    if (!item || !ancestor)
        return false;
    const int limit = static_cast<int>(m_links.size());
    QObject *current = parentOf(item);
    for (int step = 0; current && step <= limit; ++step) {
        if (current == ancestor)
            return true;
        current = parentOf(current);
    }
    return false;
}

int StackingConstraints::directChildCount(const QObject *parent,
                                          const StackingBaseOrder &base) const
{
    if (!parent)
        return 0;
    int count = 0;
    for (auto it = m_links.cbegin(); it != m_links.cend(); ++it) {
        if (it->child && it->parent.data() == parent && base.contains(it->child.data()))
            ++count;
    }
    return count;
}

bool StackingConstraints::prune()
{
    bool removedAny = false;
    for (auto it = m_links.begin(); it != m_links.end();) {
        if (!it->child || !it->parent) {
            it = m_links.erase(it);
            removedAny = true;
        } else {
            ++it;
        }
    }
    return removedAny;
}

QList<StackingEntry> computeDerivedStackingOrder(
    const StackingBaseOrder &base,
    const StackingConstraints &constraints,
    QList<LowerBandParentInversion> *inversionsOut)
{
    if (inversionsOut)
        inversionsOut->clear();

    QList<StackingEntry> result;
    int totalEstimate = 0;
    for (StackingLayer layer : kAllStackingLayers)
        totalEstimate += base.bucket(layer).size();
    result.reserve(totalEstimate);

    for (StackingLayer layer : kAllStackingLayers) {
        const auto &rawBucket = base.bucket(layer);
        if (rawBucket.isEmpty())
            continue;

        QList<QObject *> bandItems;
        bandItems.reserve(rawBucket.size());
        QSet<QObject *> inBand;
        inBand.reserve(rawBucket.size());
        for (const QPointer<QObject> &guard : rawBucket) {
            QObject *item = guard.data();
            if (!item || inBand.contains(item))
                continue;
            inBand.insert(item);
            bandItems.append(item);
        }
        if (bandItems.isEmpty())
            continue;

        QList<QObject *> roots;
        QHash<QObject *, QList<QObject *>> childrenOf;
        for (QObject *item : std::as_const(bandItems)) {
            QObject *parent = constraints.parentOf(item);
            if (parent && inBand.contains(parent)) {
                childrenOf[parent].append(item);
            } else {
                if (inversionsOut && parent && base.contains(parent)) {
                    const StackingLayer parentLayer = base.layer(parent);
                    if (stackingRank(layer) < stackingRank(parentLayer)) {
                        inversionsOut->append(
                            LowerBandParentInversion{ item, layer, parent, parentLayer });
                    }
                }
                roots.append(item);
            }
        }

        QSet<QObject *> visited;
        visited.reserve(bandItems.size());
        for (QObject *root : std::as_const(roots))
            appendSubtreePreOrder(root, layer, childrenOf, visited, result);

        // Defensive cycle fallback: never drop an entry even if constraints
        // somehow formed a cycle inside this band.
        if (visited.size() < bandItems.size()) {
            qCWarning(lcTlSurface)
                << "StackingOrder: detected cycle in band" << stackingLayerName(layer)
                << "emitting remaining items in base order";
            for (QObject *item : std::as_const(bandItems)) {
                if (!visited.contains(item))
                    appendSubtreePreOrder(item, layer, childrenOf, visited, result);
            }
        }
    }

    return result;
}

void StackingOrder::insert(QObject *item, StackingLayer newLayer, QObject *parent)
{
    if (!item || stackingLayerIndex(newLayer) < 0)
        return;

    m_baseOrder.insert(item, newLayer);
    // Re-inserting an existing item keeps its parent link unless the caller
    // passes a new parent. Use setParent(item, nullptr) to detach it.
    if (parent != nullptr)
        m_constraints.setParent(item, parent);
    m_warnedInversions.remove(item);
    markDerivedDirty();
}

void StackingOrder::remove(QObject *item)
{
    if (!m_baseOrder.contains(item))
        return;
    // Children of the removed item become independent so they keep their own
    // layer and order instead of vanishing with the parent.
    m_constraints.clearParent(item);
    m_constraints.clearChildrenOf(item);
    m_baseOrder.remove(item);
    m_warnedInversions.remove(item);
    markDerivedDirty();
}

void StackingOrder::clear()
{
    m_baseOrder.clear();
    m_constraints.clear();
    m_derivedEntries.clear();
    m_derivedIndex.clear();
    m_derivedChildCounts.clear();
    m_warnedInversions.clear();
    m_derivedDirty = false;
}

bool StackingOrder::contains(QObject *item) const
{
    return m_baseOrder.contains(item);
}

StackingLayer StackingOrder::layer(QObject *item) const
{
    return m_baseOrder.layer(item);
}

void StackingOrder::setLayer(QObject *item, StackingLayer newLayer)
{
    if (!m_baseOrder.contains(item) || stackingLayerIndex(newLayer) < 0)
        return;
    if (m_baseOrder.layer(item) == newLayer)
        return;

    m_baseOrder.setLayer(item, newLayer);
    m_warnedInversions.remove(item);
    markDerivedDirty();
}

void StackingOrder::setParent(QObject *item, QObject *parent)
{
    if (!item)
        return;
    if (m_constraints.setParent(item, parent)) {
        m_warnedInversions.remove(item);
        markDerivedDirty();
    }
}

void StackingOrder::raise(QObject *item)
{
    if (!m_baseOrder.contains(item))
        return;
    m_baseOrder.raise(item);
    markDerivedDirty();
}

void StackingOrder::lower(QObject *item)
{
    if (!m_baseOrder.contains(item))
        return;
    m_baseOrder.lower(item);
    markDerivedDirty();
}

QObject *StackingOrder::sameBandParent(const QObject *item) const
{
    if (!m_baseOrder.contains(item))
        return nullptr;
    QObject *parent = m_constraints.parentOf(item);
    if (!parent || !m_baseOrder.contains(parent))
        return nullptr;
    return m_baseOrder.layer(parent) == m_baseOrder.layer(item) ? parent : nullptr;
}

void StackingOrder::raiseChild(QObject *item)
{
    if (!m_baseOrder.contains(item))
        return;
    QObject *parent = sameBandParent(item);
    if (!parent) {
        // Cross-band or unparented child: fall back to raising inside its own band.
        raise(item);
        return;
    }

    const StackingLayer itemLayer = m_baseOrder.layer(item);
    QObject *lastSibling = nullptr;
    for (const QPointer<QObject> &guard : m_baseOrder.bucket(itemLayer)) {
        QObject *candidate = guard.data();
        if (candidate && m_constraints.isDirectChild(candidate, parent))
            lastSibling = candidate;
    }
    if (lastSibling && lastSibling != item) {
        m_baseOrder.moveAfter(item, lastSibling);
        markDerivedDirty();
    }
}

void StackingOrder::lowerChild(QObject *item)
{
    if (!m_baseOrder.contains(item))
        return;
    QObject *parent = sameBandParent(item);
    if (!parent) {
        lower(item);
        return;
    }

    const StackingLayer itemLayer = m_baseOrder.layer(item);
    QObject *firstSibling = nullptr;
    for (const QPointer<QObject> &guard : m_baseOrder.bucket(itemLayer)) {
        QObject *candidate = guard.data();
        if (candidate && m_constraints.isDirectChild(candidate, parent)) {
            firstSibling = candidate;
            break;
        }
    }
    if (firstSibling && firstSibling != item) {
        m_baseOrder.moveBefore(item, firstSibling);
        markDerivedDirty();
    }
}

bool StackingOrder::insertAbove(QObject *item, QObject *sibling)
{
    if (!item || !sibling || item == sibling)
        return false;
    const StackingLayer itemLayer = m_baseOrder.layer(item);
    const StackingLayer siblingLayer = m_baseOrder.layer(sibling);
    if (itemLayer == StackingLayer::Unset || siblingLayer == StackingLayer::Unset)
        return false;
    if (itemLayer != siblingLayer)
        return false;

    QObject *itemParent = sameBandParent(item);
    QObject *siblingParent = sameBandParent(sibling);
    if (itemParent && itemParent == siblingParent) {
        if (!m_baseOrder.moveAfter(item, sibling))
            return false;
        markDerivedDirty();
        return true;
    }

    if (itemParent)
        return false;

    QObject *anchor = sameLayerGroupRoot(sibling);
    if (!anchor || anchor == item)
        return false;
    if (!m_baseOrder.moveAfter(item, anchor))
        return false;
    markDerivedDirty();
    return true;
}

bool StackingOrder::insertBelow(QObject *item, QObject *sibling)
{
    if (!item || !sibling || item == sibling)
        return false;
    const StackingLayer itemLayer = m_baseOrder.layer(item);
    const StackingLayer siblingLayer = m_baseOrder.layer(sibling);
    if (itemLayer == StackingLayer::Unset || siblingLayer == StackingLayer::Unset)
        return false;
    if (itemLayer != siblingLayer)
        return false;

    QObject *itemParent = sameBandParent(item);
    QObject *siblingParent = sameBandParent(sibling);
    if (itemParent && itemParent == siblingParent) {
        if (!m_baseOrder.moveBefore(item, sibling))
            return false;
        markDerivedDirty();
        return true;
    }

    if (itemParent)
        return false;

    QObject *anchor = sameLayerGroupRoot(sibling);
    if (!anchor || anchor == item)
        return false;
    if (!m_baseOrder.moveBefore(item, anchor))
        return false;
    markDerivedDirty();
    return true;
}

const QList<StackingOrder::Entry> &StackingOrder::entries() const
{
    ensureDerived();
    return m_derivedEntries;
}

int StackingOrder::indexOf(const QObject *item) const
{
    if (!item)
        return -1;
    ensureDerived();
    const auto it = m_derivedIndex.constFind(item);
    if (it == m_derivedIndex.cend())
        return -1;
    const int idx = it.value();
    if (idx < 0 || idx >= m_derivedEntries.size())
        return -1;
    return m_derivedEntries.at(idx).item.data() == item ? idx : -1;
}

QObject *StackingOrder::parentOf(const QObject *item) const
{
    return m_constraints.parentOf(item);
}

bool StackingOrder::isDirectChild(const QObject *item, const QObject *parent) const
{
    return m_constraints.isDirectChild(item, parent);
}

bool StackingOrder::isDescendantOf(const QObject *item, const QObject *ancestor) const
{
    return m_constraints.isDescendantOf(item, ancestor);
}

int StackingOrder::directChildCount(const QObject *item) const
{
    ensureDerived();
    return m_derivedChildCounts.value(item, 0);
}

QObject *StackingOrder::sameLayerGroupRoot(QObject *item) const
{
    // setParent() rejects cycles, so this terminates; the bound matches
    // StackingConstraints::isDescendantOf() so a constraint table that somehow
    // got a cycle cannot hang the compositor.
    const int limit = static_cast<int>(m_constraints.linkCount());
    QObject *root = item;
    for (int step = 0; root && step <= limit; ++step) {
        QObject *parent = sameBandParent(root);
        if (!parent)
            break;
        root = parent;
    }
    return root;
}

QList<QObject *> StackingOrder::ordered() const
{
    ensureDerived();
    QList<QObject *> result;
    result.reserve(m_derivedEntries.size());
    for (const Entry &entry : std::as_const(m_derivedEntries)) {
        if (entry.item)
            result.append(entry.item.data());
    }
    return result;
}

QList<QObject *> StackingOrder::orderedInLayer(StackingLayer layer) const
{
    ensureDerived();
    QList<QObject *> result;
    for (const Entry &entry : std::as_const(m_derivedEntries)) {
        if (entry.layer == layer && entry.item)
            result.append(entry.item.data());
    }
    return result;
}

void StackingOrder::prune()
{
    const bool baseChanged = m_baseOrder.prune();
    const bool constraintsChanged = m_constraints.prune();
    if (baseChanged || constraintsChanged)
        markDerivedDirty();
}

void StackingOrder::ensureDerived() const
{
    if (!m_derivedDirty)
        return;

    QList<LowerBandParentInversion> inversions;
    m_derivedEntries = computeDerivedStackingOrder(m_baseOrder, m_constraints, &inversions);

    m_derivedIndex.clear();
    m_derivedIndex.reserve(m_derivedEntries.size());
    m_derivedChildCounts.clear();
    for (int i = 0; i < m_derivedEntries.size(); ++i) {
        QObject *item = m_derivedEntries.at(i).item.data();
        if (!item)
            continue;
        m_derivedIndex.insert(item, i);
        if (QObject *parent = m_constraints.parentOf(item))
            ++m_derivedChildCounts[parent];
    }

    QHash<const QObject *, std::pair<StackingLayer, const QObject *>> activeWarnings;
    activeWarnings.reserve(inversions.size());
    for (const LowerBandParentInversion &inv : std::as_const(inversions)) {
        const std::pair<StackingLayer, const QObject *> sig{ inv.childLayer, inv.parent };
        activeWarnings.insert(inv.child, sig);
        const auto prev = m_warnedInversions.constFind(inv.child);
        if (prev == m_warnedInversions.cend() || prev.value() != sig) {
            qCWarning(lcTlSurface)
                << "StackingOrder: ignoring parent constraint where child is in a lower band than parent:"
                << "child=" << inv.child << stackingLayerName(inv.childLayer)
                << "parent=" << inv.parent << stackingLayerName(inv.parentLayer);
        }
    }
    m_warnedInversions = std::move(activeWarnings);

    m_derivedDirty = false;
}

StackingUpdateTransaction::StackingUpdateTransaction(FlushCallback callback)
    : m_flushCallback(std::move(callback))
{
}

void StackingUpdateTransaction::setFlushCallback(FlushCallback callback)
{
    m_flushCallback = std::move(callback);
}

void StackingUpdateTransaction::setOverflowCallback(OverflowCallback callback)
{
    m_overflowCallback = std::move(callback);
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

    bool overflowed = false;
    OverflowCallback overflowCallback;
    {
        m_flushing = true;
        m_exceededMaxPasses = false;
        [[maybe_unused]] auto resetFlushing = qScopeGuard([this] {
            m_flushing = false;
        });

        constexpr int MaxReenterPasses = 8;
        int passes = 0;
        while (hasPendingWork() && m_blockCount == 0) {
            if (passes >= MaxReenterPasses) {
                qCWarning(lcTlSurface)
                    << "StackingUpdateTransaction::flush: exceeded maximum re-entrant flush passes ("
                    << MaxReenterPasses << "); deferring remaining dirty bands";
                m_exceededMaxPasses = true;
                overflowed = true;
                overflowCallback = m_overflowCallback;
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

    if (overflowed && hasPendingWork() && overflowCallback)
        overflowCallback();
}
