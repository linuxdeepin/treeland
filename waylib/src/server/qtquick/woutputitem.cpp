// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "woutputitem.h"
#include "woutputitem_p.h"
#include "woutput.h"
#include "wquickoutputlayout.h"
#include "wquickcursor.h"
#include "woutputcursorrenderwindow.h"
#include "private/wglobal_p.h"

#include <wlr_all.h>

#include <private/qquickitem_p.h>

#include <QPointer>
#include <memory>
#include <utility>

WAYLIB_SERVER_BEGIN_NAMESPACE

#define DATA_OF_WOUPTUT "_WOutputItem"
class Q_DECL_HIDDEN WOutputItemPrivate : public WObjectPrivate
{
public:
    WOutputItemPrivate(WOutputItem *qq)
        : WObjectPrivate(qq)
    {

    }
    ~WOutputItemPrivate() {
        clearCursors();

        if (layout)
            layout->remove(q_func());
        if (output) {
            W_Q(WOutputItem);
            if (WOutputItem::getOutputItem(output) == q)
                output->setProperty(DATA_OF_WOUPTUT, QVariant());
        }
    }

    void initForOutput();

    void updateImplicitSize() {
        W_Q(WOutputItem);

        q->privateImplicitWidthChanged();
        q->privateImplicitHeightChanged();

        q->resetWidth();
        q->resetHeight();
    }

    void clearCursors();
    void destroyCursor(const std::pair<WCursor *, WOutputCursor *> &i);
    void updateCursors();
    void updateCursorsVisible();
    void updateCursorVisible(WOutputCursor *cursor);
    void syncCursor(bool imageChanged, bool changed = false);
    void createSoftwareCursor(WOutputCursor *cursor);
    void scheduleCursorImage(QQuickItem *item);

    WOutputCursor *getCursorItemBy(WCursor *cursor) const;

    W_DECLARE_PUBLIC(WOutputItem)
    QPointer<WOutput> output;
    QPointer<WQuickOutputLayout> layout;
    qreal devicePixelRatio = 1.0;

    QQmlComponent *cursorDelegate = nullptr;
    QList<std::pair<WCursor*, WOutputCursor*>> cursors;
    QMetaObject::Connection updateCursorsConnection;
    std::unique_ptr<WOutputCursorRenderWindow> cursorWindow;
    QPointer<WOutputCursor> selectedCursor;
    bool hardwareEnabled = false;
    bool outputDestroying = false;
    bool softwareLocked = false;
    bool hardwareBlocked = false;
    bool softwareRequired = false;
    bool planeFailed = false;
    bool cursorFrame = false;
    QPointer<QQuickItem> pendingImage;
};

void WOutputItemPrivate::initForOutput()
{
    W_Q(WOutputItem);
    Q_ASSERT(output);
    outputDestroying = false;

    if (layout)
        layout->add(q);

    QObject::connect(output, &WOutput::enabledChanged, q, &WOutputItem::updateCursorImage);
    QObject::connect(output, &WOutput::orientationChanged, q, &WOutputItem::updateCursorImage);
    QObject::connect(output, &WOutput::forceSoftwareCursorChanged, q, &WOutputItem::updateCursorImage);
    QObject::connect(output, &WOutput::transformedSizeChanged, q, [this] {
        updateImplicitSize();
    });

    QObject::connect(output, &WOutput::beforeDestroy, q, [this, q] {
        outputDestroying = true;
        cursorWindow.reset();
        selectedCursor.clear();
        if (std::exchange(softwareRequired, false))
            Q_EMIT q->requiresSoftwareCursorChanged();
        if (layout) {
            layout->remove(q);
            layout = nullptr;
        }
    });

    updateImplicitSize();

    clearCursors();
    if (updateCursorsConnection)
        QObject::disconnect(updateCursorsConnection);
    if (output) {
        updateCursorsConnection = QObject::connect(output, SIGNAL(cursorListChanged()),
                                                   q, SLOT(updateCursors()));
        updateCursors();
    }
}

void WOutputItemPrivate::destroyCursor(const std::pair<WCursor *, WOutputCursor *> &i)
{
    W_Q(WOutputItem);
    QObject::disconnect(i.first, nullptr, q, nullptr);
    delete std::exchange(i.second->item, nullptr);
    if (selectedCursor == i.second) {
        cursorWindow.reset();
        selectedCursor.clear();
    }
    i.second->invalidate();
    i.second->deleteLater();
}

void WOutputItemPrivate::clearCursors()
{
    cursorWindow.reset();
    selectedCursor.clear();
    for (auto i : std::as_const(cursors))
        destroyCursor(i);
    cursors.clear();
}

void WOutputItemPrivate::updateCursors()
{
    if (!output || !cursorDelegate)
        return;

    W_Q(WOutputItem);

    QList<std::pair<WCursor*, WOutputCursor*>> tmpCursors;
    tmpCursors.reserve(cursors.size());
    bool cursorsChanged = false;

    const auto cursorList = output->cursorList();
    for (WCursor *cursor : cursorList) {
        auto *oc = getCursorItemBy(cursor);
        if (!oc) {
            oc = new WOutputCursor(q);
            oc->m_cursor = cursor;
            oc->m_visible = cursor->isVisible();
            updateCursorVisible(oc);

            Q_ASSERT(q->window());
            cursor->setEventWindow(q->window());
            cursorsChanged = true;
            QObject::connect(cursor, &WCursor::positionChanged, q, &WOutputItem::updateCursorPosition);
            QObject::connect(cursor, &WCursor::visibleChanged, q, &WOutputItem::updateCursorPosition);
        }

        tmpCursors.append(std::make_pair(cursor, oc));
    }

    tmpCursors.swap(cursors);
    // clean needless cursors
    for (auto i : std::as_const(tmpCursors)) {
        if (cursors.contains(i))
            continue;
        destroyCursor(i);
        cursorsChanged = true;
    }

    if (cursorsChanged)
        syncCursor(true, true);
}

void WOutputItemPrivate::updateCursorsVisible()
{
    for (const auto &i : std::as_const(cursors))
        updateCursorVisible(i.second);
    syncCursor(false);
}

void WOutputItemPrivate::scheduleCursorImage(QQuickItem *item)
{
    W_Q(WOutputItem);
    if (pendingImage == item)
        return;
    pendingImage = item;
    // Defer until the delegate has finished updating its size and hotspot.
    // Destroying the delegate invalidates any outstanding update.
    QMetaObject::invokeMethod(q, [this, source = QPointer<QQuickItem>(item)] {
        if (!source || pendingImage != source)
            return;
        pendingImage.clear();
        syncCursor(true);
    }, Qt::QueuedConnection);
}

void WOutputItemPrivate::createSoftwareCursor(WOutputCursor *cursor)
{
    W_Q(WOutputItem);
    auto *object = cursorDelegate->createWithInitialProperties({
        {"outputCursor", QVariant::fromValue(cursor)},
        {"parent", QVariant::fromValue(q->window()->contentItem())},
    }, qmlContext(q));
    cursor->item = qobject_cast<QQuickItem *>(object);
    if (!cursor->item) {
        delete object;
        return;
    }
    object->setParent(cursor);
    QQmlEngine::setObjectOwnership(object, QQmlEngine::CppOwnership);
    cursor->item->setZ(qreal(WOutputLayout::Layer::Cursor));
    if (auto *item = qobject_cast<WQuickCursor *>(object)) {
        QObject::connect(item, &WQuickCursor::cursorImageChanged, q,
                         [this, cursor, item] {
            if (selectedCursor == cursor)
                scheduleCursorImage(item);
        });
    }
}

void WOutputItemPrivate::syncCursor(bool imageChanged, bool changed)
{
    W_Q(WOutputItem);
    if (outputDestroying)
        return;
    static const bool disabled = qEnvironmentVariableIsSet("WAYLIB_NO_HARDWARE_LAYERS");
    auto *out = output ? output->handle() : nullptr;
    softwareLocked = out && out->software_cursor_locks > 0;
    WOutputCursor *candidate = nullptr;
    int visibleCount = 0;
    for (const auto &entry : std::as_const(cursors)) {
        if (entry.second->visible()) {
            ++visibleCount;
            candidate = entry.second;
        }
    }
    const bool available = hardwareEnabled && !disabled && out && out->enabled
        && !softwareLocked && out->renderer && out->allocator
        && out->impl->set_cursor && out->impl->move_cursor;
    if (!available || visibleCount != 1)
        candidate = nullptr;

    if (selectedCursor != candidate) {
        cursorWindow.reset();
        if (selectedCursor)
            selectedCursor->setHardware(false);
        selectedCursor = candidate;
        imageChanged = true;
        changed = true;
    }

    // A global veto must never become an independent local veto.
    if (imageChanged)
        planeFailed = false;
    if (hardwareBlocked && cursorWindow) {
        cursorWindow.reset();
        candidate->setHardware(false);
        changed = true;
    }
    if (candidate && !hardwareBlocked && !planeFailed && !cursorWindow) {
        imageChanged = true;
        delete std::exchange(candidate->item, nullptr);
        candidate->setHardware(true);
        cursorWindow = std::make_unique<WOutputCursorRenderWindow>(output);
        if (cursorWindow->loadCursor(candidate)) {
            // Never delete a delegate in its own image notification.
            QObject::connect(cursorWindow.get(), &WOutputCursorRenderWindow::imageChanged,
                             q, [this] { scheduleCursorImage(cursorWindow->cursorItem()); });
        } else {
            cursorWindow.reset();
            planeFailed = true;
            candidate->setHardware(false);
        }
        changed = true;
    }
    if (cursorWindow) {
        const bool neededFrame = out->needs_frame;
        if (!cursorWindow->syncCursor(imageChanged)) {
            cursorWindow.reset();
            planeFailed = true;
            candidate->setHardware(false);
            changed = true;
        } else if (out->needs_frame && (!neededFrame || (!imageChanged && candidate->cursor()->layout()))) {
            // Layout cursors move during wlr_cursor_warp(), before positionChanged.
            // The output may already have requested its cursor-only commit.
            cursorFrame = true;
        }
    }
    for (const auto &entry : std::as_const(cursors)) {
        auto *cursor = entry.second;
        if (cursor->hardware())
            continue;
        if (!out || !out->enabled || !cursor->visible()) {
            if (cursor->item) {
                delete std::exchange(cursor->item, nullptr);
                changed = true;
            }
        } else if (!cursor->item) {
            createSoftwareCursor(cursor);
            changed = true;
        }
    }
    const bool required = softwareLocked || (out && out->enabled && visibleCount
        && (!candidate || planeFailed));
    if (std::exchange(softwareRequired, required) != required)
        Q_EMIT q->requiresSoftwareCursorChanged();
    if (changed)
        Q_EMIT q->cursorItemsChanged();
}

void WOutputItemPrivate::updateCursorVisible(WOutputCursor *cursor)
{
    if (!cursor->cursor() || !cursor->cursor()->isVisible()) {
        cursor->setVisible(false);
        return;
    }

    W_QC(WOutputItem);
    const QRectF globalGeometry(q->globalPosition(), q->size());
    cursor->setVisible(globalGeometry.contains(cursor->cursor()->position()));
}

WOutputCursor *WOutputItemPrivate::getCursorItemBy(WCursor *cursor) const
{
    for (auto i : std::as_const(cursors))
        if (i.first == cursor)
            return i.second;
    return nullptr;
}

WOutputCursor::WOutputCursor(WOutputItem *parent)
    : QObject(parent)
    , m_output(parent)
{

}

bool WOutputCursor::visible() const
{
    return m_visible;
}

void WOutputCursor::setHardware(bool hardware)
{
    if (m_hardware == hardware)
        return;
    m_hardware = hardware;
    Q_EMIT hardwareChanged();
}

void WOutputCursor::setVisible(bool newVisible)
{
    if (m_visible == newVisible)
        return;
    m_visible = newVisible;
    Q_EMIT visibleChanged();
}

WCursor *WOutputCursor::cursor() const
{
    return m_cursor;
}

WOutputItem::WOutputItem(QQuickItem *parent)
    : WQuickObserver(parent)
    , WObject(*new WOutputItemPrivate(this))
{
    connect(this, &WOutputItem::maybeGlobalPositionChanged, this, &WOutputItem::updateCursorPosition);
    connect(this, &WOutputItem::devicePixelRatioChanged, this, &WOutputItem::updateCursorImage);
}

void WOutputItem::updateCursorPosition()
{
    d_func()->updateCursorsVisible();
}

void WOutputItem::updateCursorImage()
{
    d_func()->syncCursor(true);
}

bool WOutputItem::hardwareCursorEnabled() const
{
    return d_func()->hardwareEnabled;
}

void WOutputItem::setHardwareCursorEnabled(bool enabled)
{
    W_D(WOutputItem);
    if (d->hardwareEnabled == enabled)
        return;
    d->hardwareEnabled = enabled;
    updateCursorImage();
    Q_EMIT hardwareCursorEnabledChanged();
}

bool WOutputItem::requiresSoftwareCursor() const
{
    return d_func()->softwareRequired;
}

void WOutputItem::setHardwareCursorBlocked(bool blocked)
{
    W_D(WOutputItem);
    if (std::exchange(d->hardwareBlocked, blocked) != blocked && d->output)
        d->syncCursor(false);
}

void WOutputItem::syncCursorLocks()
{
    W_D(WOutputItem);
    if (!d->output)
        return;
    // The delegate may have completed before wlr_output_init_render().
    if (d->softwareLocked != (d->output->handle()->software_cursor_locks > 0)
        || (d->hardwareEnabled && !d->selectedCursor && !d->cursors.isEmpty()))
        d->syncCursor(true);
}

bool WOutputItem::takeCursorFrame()
{
    return std::exchange(d_func()->cursorFrame, false);
}

WOutputItem::~WOutputItem()
{

}

WOutputItem *WOutputItem::getOutputItem(WOutput *output)
{
    return qvariant_cast<WOutputItem*>(output->property(DATA_OF_WOUPTUT)) ;
}

WOutput *WOutputItem::output() const
{
    W_D(const WOutputItem);
    return d->output.get();
}

void WOutputItem::setOutput(WOutput *newOutput)
{
    W_D(WOutputItem);

    Q_ASSERT(!d->output || !newOutput);
    if (d->output) {
        d->clearCursors();
        d->planeFailed = false;
        d->softwareRequired = false;
        disconnect(d->output, nullptr, this, nullptr);
        if (getOutputItem(d->output) == this)
            d->output->setProperty(DATA_OF_WOUPTUT, QVariant());
    }
    d->output = newOutput;

    if (newOutput) {
        newOutput->setProperty(DATA_OF_WOUPTUT, QVariant::fromValue(this));
    }

    if (isComponentComplete()) {
        if (newOutput) {
            d->initForOutput();
        }
    }
    Q_EMIT outputChanged();
}

WQuickOutputLayout *WOutputItem::layout() const
{
    Q_D(const WOutputItem);
    return d->layout.get();
}

void WOutputItem::setLayout(WQuickOutputLayout *layout)
{
    Q_D(WOutputItem);

    if (d->layout == layout)
        return;

    if (d->layout)
        d->layout->remove(this);

    d->layout = layout;
    if (isComponentComplete() && d->layout && d->output)
        d->layout->add(this);

    Q_EMIT layoutChanged();
}

qreal WOutputItem::devicePixelRatio() const
{
    W_DC(WOutputItem);
    return d->devicePixelRatio;
}

void WOutputItem::setDevicePixelRatio(qreal newDevicePixelRatio)
{
    W_D(WOutputItem);

    if (qFuzzyCompare(d->devicePixelRatio, newDevicePixelRatio))
        return;
    d->devicePixelRatio = newDevicePixelRatio;

    if (d->output)
        d->updateImplicitSize();

    Q_EMIT devicePixelRatioChanged();
}

QQmlComponent *WOutputItem::cursorDelegate() const
{
    W_DC(WOutputItem);
    return d->cursorDelegate;
}

void WOutputItem::setCursorDelegate(QQmlComponent *delegate)
{
    W_D(WOutputItem);
    if (d->cursorDelegate == delegate)
        return;

    d->cursorDelegate = delegate;
    d->clearCursors();
    if (isComponentComplete())
        d->updateCursors();

    Q_EMIT cursorDelegateChanged();
}

QList<QQuickItem *> WOutputItem::cursorItems() const
{
    W_DC(WOutputItem);

    QList<QQuickItem *> items;
    items.reserve(d->cursors.size());

    for (const auto &entry : std::as_const(d->cursors)) {
        if (entry.second->hardware() && d->cursorWindow)
            items.append(d->cursorWindow->cursorItem());
        else if (entry.second->item)
            items.append(entry.second->item);
    }

    return items;
}

void WOutputItem::classBegin()
{
    QQuickItem::classBegin();
}

void WOutputItem::componentComplete()
{
    W_D(WOutputItem);

    if (d->output) {
        d->initForOutput();
    }

    WQuickObserver::componentComplete();
}

void WOutputItem::releaseResources()
{
    WQuickObserver::releaseResources();
}

void WOutputItem::itemChange(ItemChange change, const ItemChangeData &data)
{
    WQuickObserver::itemChange(change, data);
}

void WOutputItem::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    Q_EMIT geometryChanged();
    QQuickItem::geometryChange(newGeometry, oldGeometry);
}

qreal WOutputItem::getImplicitWidth() const
{
    W_DC(WOutputItem);
    return d->output->transformedSize().width() / d->devicePixelRatio;
}

qreal WOutputItem::getImplicitHeight() const
{
    W_DC(WOutputItem);
    return d->output->transformedSize().height() / d->devicePixelRatio;
}

WAYLIB_SERVER_END_NAMESPACE

#include "moc_woutputitem.cpp"
