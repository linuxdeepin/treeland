// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "multitaskview.h"
#include "desktop/desktopenvironment.h"

#include "common/treelandlogging.h"
#include "output/output.h"
#include "core/waylandserver.h"
#include "core/rootsurfacecontainer.h"
#include "surface/surfacecontainer.h"
#include "treelanduserconfig.hpp"
#include "workspace/workspace.h"

#include <woutputitem.h>
#include <woutputrenderwindow.h>

#include <QtConcurrentMap>
#include <QQuickWindow>

#include <linux/input-event-codes.h>

#include <iterator>
#include <ranges>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
// WSeat reports the evdev key code shifted by 8 as QKeyEvent::nativeScanCode.
constexpr int XkbKeycodeOffset = 8;

// Workspace shortcuts on the keypad, i.e. workspace 1 to 9. Workspaces that do not exist are
// rejected by the caller of workspaceIndexForShortcut().
constexpr int KeypadWorkspaceScanCodes[] = {
    KEY_KP1 + XkbKeycodeOffset,
    KEY_KP2 + XkbKeycodeOffset,
    KEY_KP3 + XkbKeycodeOffset,
    KEY_KP4 + XkbKeycodeOffset,
    KEY_KP5 + XkbKeycodeOffset,
    KEY_KP6 + XkbKeycodeOffset,
    KEY_KP7 + XkbKeycodeOffset,
    KEY_KP8 + XkbKeycodeOffset,
    KEY_KP9 + XkbKeycodeOffset
};

// The same shortcut on the number row, where the key is the digit or its shifted symbol depending
// on the layout.
constexpr int WorkspaceNumKeys[] = { Qt::Key_1, Qt::Key_2, Qt::Key_3, Qt::Key_4, Qt::Key_5,
                                     Qt::Key_6, Qt::Key_7, Qt::Key_8, Qt::Key_9 };
constexpr int WorkspaceNumComposedKeys[] = { Qt::Key_Exclam,
                                            Qt::Key_At,
                                            Qt::Key_NumberSign,
                                            Qt::Key_Dollar,
                                            Qt::Key_Percent,
                                            Qt::Key_AsciiCircum,
                                            Qt::Key_Ampersand,
                                            Qt::Key_Asterisk,
                                            Qt::Key_ParenLeft };
} // namespace

Multitaskview::Multitaskview(QQuickItem *parent)
    : QQuickItem(parent)
    , m_status(Uninitialized)
    , m_activeReason(ShortcutKey)
{
}

int Multitaskview::workspaceIndexForShortcut(quint32 nativeScanCode,
                                             int key,
                                             Qt::KeyboardModifiers modifiers) const
{
    const Qt::KeyboardModifiers shortcutModifiers = Qt::MetaModifier | Qt::ShiftModifier;
    // Ignore modifiers that take no part in the shortcut, such as Qt::KeypadModifier.
    const auto relevantModifiers = Qt::AltModifier | Qt::ControlModifier | shortcutModifiers;
    if ((modifiers & relevantModifiers) != shortcutModifiers)
        return -1;

    // Shift turns a keypad digit into a navigation key (KP1 becomes KP_End), so the physical key is
    // matched through its scan code instead.
    for (int i = 0; i < int(std::size(KeypadWorkspaceScanCodes)); ++i) {
        if (nativeScanCode == quint32(KeypadWorkspaceScanCodes[i]))
            return i;
    }

    for (int i = 0; i < int(std::size(WorkspaceNumKeys)); ++i) {
        if (key == WorkspaceNumKeys[i] || key == WorkspaceNumComposedKeys[i])
            return i;
    }

    return -1;
}

DesktopEnvironment *Multitaskview::desktop() const
{
    return m_desktop;
}

void Multitaskview::setDesktop(DesktopEnvironment *desktop)
{
    if (m_desktop == desktop)
        return;
    Q_ASSERT(!m_desktop && desktop);
    m_desktop = desktop;
    Q_EMIT desktopChanged();
}

void Multitaskview::setStatus(IMultitaskView::Status status)
{
    setStatus(static_cast<Status>(status));
}

void Multitaskview::toggleMultitaskView(IMultitaskView::ActiveReason reason)
{
    if (m_status == Uninitialized || m_status == Initialized) {
        enter(static_cast<ActiveReason>(reason));
        if (reason == IMultitaskView::ShortcutKey)
            updatePartialFactor(1.0);
        return;
    }
    const bool exiting = reason == IMultitaskView::Gesture
        ? m_status == Exited : m_status != Exited;
    if (exiting)
        exit();
    else
        enter(static_cast<ActiveReason>(reason));
    updatePartialFactor(exiting ? 0.0 : 1.0);
}

void Multitaskview::switchSameApp(bool prev)
{
    Q_EMIT sameAppSwitchRequested(prev);
}

void Multitaskview::immediatelyExit()
{
    exit(nullptr, true, false);
}

Multitaskview::Status Multitaskview::status() const
{
    return m_status;
}

void Multitaskview::setStatus(Status status)
{
    if (status != m_status)
        m_status = status;
    Q_EMIT actionFinished();
}

Multitaskview::ActiveReason Multitaskview::activeReason() const
{
    return m_activeReason;
}

void Multitaskview::setActiveReason(ActiveReason activeReason)
{
    if (activeReason == m_activeReason)
        return;
    m_activeReason = activeReason;
    Q_EMIT activeReasonChanged();
}

qreal Multitaskview::partialFactor() const
{
    return m_partialFactor;
}

void Multitaskview::updatePartialFactor(qreal progress)
{
    qreal newPartialFactor = qBound(0.0, progress, 1.0);
    if (qFuzzyCompare(newPartialFactor, m_partialFactor))
        return;
    m_partialFactor = newPartialFactor;
    Q_EMIT partialFactorChanged();
}

void Multitaskview::exit(SurfaceWrapper *surface, bool immediately, bool restoreFocus)
{
    // Stop tracking keyboard focus before handing it back to a client surface,
    // otherwise forceActivateSurface() would re-enter exit() recursively.
    if (auto *w = window()) {
        disconnect(w,
                   &QQuickWindow::activeFocusItemChanged,
                   this,
                   &Multitaskview::onActiveFocusItemChanged);
    }

    const bool ownsInput = m_desktop && WaylandServer::instance()->desktop() == m_desktop;
    if (ownsInput)
        WaylandServer::instance()->setBlockActivateSurface(false);

    if (restoreFocus && ownsInput) {
        if (!surface)
            surface = m_desktop->workspace()->current()->latestActiveSurface();
        if (surface)
            m_desktop->activateWindow(surface);
    }

    if (ownsInput && WaylandServer::instance()->currentMode() == WaylandServer::CurrentMode::Multitaskview) {
        WaylandServer::instance()->setCurrentMode(WaylandServer::CurrentMode::Normal);
    }
    // TODO: handle taskview gesture
    Q_EMIT aboutToExit();

    if (immediately) {
        setVisible(false);
    } else {
        setStatus(Exited);
    }
}

void Multitaskview::enter(ActiveReason reason)
{
    if (!m_desktop || WaylandServer::instance()->desktop() != m_desktop)
        return;
    WaylandServer::instance()->cancelShowDesktop();
    WaylandServer::instance()->activateSurface(nullptr);
    if (reason == ActiveReason::ShortcutKey)
        WaylandServer::instance()->setCurrentMode(WaylandServer::CurrentMode::Multitaskview);
    setActiveReason(reason);
    setStatus(Active);

    // Auto-exit when keyboard focus moves outside the view, including when
    // a client surface is activated.
    if (auto *w = window()) {
        connect(w,
                &QQuickWindow::activeFocusItemChanged,
                this,
                &Multitaskview::onActiveFocusItemChanged,
                Qt::UniqueConnection);
    }
}

bool Multitaskview::hasKeyboardFocus() const
{
    auto *w = window();
    auto *item = w ? w->activeFocusItem() : nullptr;
    if (!item)
        return false;

    const auto *view = static_cast<const QQuickItem *>(this);
    return item == view || view->isAncestorOf(item);
}

void Multitaskview::onActiveFocusItemChanged()
{
    if (m_status != Active || !isVisible())
        return;

    auto *w = window();
    auto *item = w ? w->activeFocusItem() : nullptr;
    // Ignore transient null focus and focus changes within the view.
    if (!item || item == this || isAncestorOf(item))
        return;

    // Unplugging an output destroys the grid that had the focus, and Qt then passes it
    // to RootSurfaceContainer, an ancestor of this view. Another grid takes the focus
    // back, so stay open: exiting here would swallow the next key press.
    if (item->isAncestorOf(this)) {
        qCDebug(lcTlPlugin) << "Multitask view lost keyboard focus to its container" << item
                            << "- keeping the multitask view open";
        QMetaObject::invokeMethod(this,
                                  &Multitaskview::notifyKeyboardFocusLostToContainer,
                                  Qt::QueuedConnection);
        return;
    }

    qCDebug(lcTlPlugin) << "Multitask view lost keyboard focus to" << item
                        << "- exiting the multitask view";
    exit(nullptr, /*immediately=*/false, /*restoreFocus=*/false);
}

void Multitaskview::notifyKeyboardFocusLostToContainer()
{
    if (m_status == Active && isVisible())
        Q_EMIT keyboardFocusLostToContainer();
}

void Multitaskview::commitGesture(bool triggered)
{
    if (!m_desktop || WaylandServer::instance()->desktop() != m_desktop)
        return;
    if (m_gestureCommitted == triggered)
        return;
    m_gestureCommitted = triggered;
    if (triggered) {
        WaylandServer::instance()->setCurrentMode(WaylandServer::CurrentMode::Multitaskview);
    } else if (WaylandServer::instance()->currentMode() == WaylandServer::CurrentMode::Multitaskview) {
        WaylandServer::instance()->setCurrentMode(WaylandServer::CurrentMode::Normal);
    }
}
MultitaskviewSurfaceModel::MultitaskviewSurfaceModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

void MultitaskviewSurfaceModel::initializeModel()
{
    if (!workspace() || !output() || m_layoutArea.isEmpty())
        return;
    beginResetModel();
    m_data.clear();
    QList<SurfaceWrapper *> surfaces(workspace()->surfaces());
    surfaces << workspace()->workspaceManager()->showOnAllWorkspaceModel()->surfaces();
    for (const auto &surface : std::as_const(surfaces)) {
        if (surface->skipMutiTaskView())
            continue;
        if (surface->ownsOutput() == output()) {
            if (surfaceReady(surface)) {
                m_data.push_back(std::make_shared<SurfaceModelData>(
                    surface,
                    surfaceGeometry(surface)
                        .translated(-output()->geometry().topLeft())
                        .translated(-layoutArea().topLeft()),
                    false,
                    surface->isMinimized()));
                connect(surface,
                        &SurfaceWrapper::minimizedChanged,
                        this,
                        &MultitaskviewSurfaceModel::handleMinimizedChanged,
                        Qt::UniqueConnection);
                connect(surface,
                        &QQuickItem::widthChanged,
                        this,
                        &MultitaskviewSurfaceModel::handleWrapperSizeChanged,
                        Qt::UniqueConnection);
                connect(surface,
                        &QQuickItem::heightChanged,
                        this,
                        &MultitaskviewSurfaceModel::handleWrapperSizeChanged,
                        Qt::UniqueConnection);
                if (auto wsurface = surface->surface()) {
                    connect(wsurface,
                            &WSurface::mappedChanged,
                            this,
                            &MultitaskviewSurfaceModel::handleSurfaceMappedChanged,
                            Qt::UniqueConnection);
                }
            } else {
                monitorUnreadySurface(surface);
            }
        }
        connect(surface,
                &SurfaceWrapper::ownsOutputChanged,
                this,
                &MultitaskviewSurfaceModel::handleWrapperOutputChanged,
                Qt::UniqueConnection);
    }
    std::sort(m_data.begin(),
              m_data.end(),
              [this](const ModelDataPtr &lhs, const ModelDataPtr &rhs) -> bool {
                  return laterActiveThan(lhs->wrapper, rhs->wrapper);
              });
    doUpdateZOrder(m_data);
    endResetModel();
    m_modelReady = true;
    Q_EMIT countChanged();
    Q_EMIT modelReadyChanged();
}

int MultitaskviewSurfaceModel::rowCount([[maybe_unused]] const QModelIndex &parent) const
{
    return m_data.count();
}

QVariant MultitaskviewSurfaceModel::data(const QModelIndex &index, int role) const
{
    auto r = index.row();
    if (r < 0 || r >= rowCount(index.parent()))
        return QVariant();
    switch (role) {
    case SurfaceWrapperRole:
        return QVariant::fromValue(m_data[r]->wrapper);
    case GeometryRole:
        return QVariant::fromValue(m_data[r]->geometry);
    case PaddingRole:
        return QVariant::fromValue(m_data[r]->padding);
    case ZOrderRole:
        return QVariant::fromValue(m_data[r]->zorder);
    case MinimizedRole:
        return QVariant::fromValue(m_data[r]->minimized);
    case UpIndexRole:
        return QVariant::fromValue(m_data[r]->upIndex);
    case DownIndexRole:
        return QVariant::fromValue(m_data[r]->downIndex);
    case LeftIndexRole:
        return QVariant::fromValue(m_data[r]->leftIndex);
    case RightIndexRole:
        return QVariant::fromValue(m_data[r]->rightIndex);
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> MultitaskviewSurfaceModel::roleNames() const
{
    return QHash<int, QByteArray>{
        { SurfaceWrapperRole, "wrapper" }, { GeometryRole, "geometry" },
        { PaddingRole, "padding" },        { ZOrderRole, "zorder" },
        { MinimizedRole, "minimized" },    { UpIndexRole, "upIndex" },
        { DownIndexRole, "downIndex" },    { LeftIndexRole, "leftIndex" },
        { RightIndexRole, "rightIndex" }
    };
}

QModelIndex MultitaskviewSurfaceModel::index(int row, int column, [[maybe_unused]] const QModelIndex &parent) const
{
    if (row < 0 || row >= m_data.size())
        return QModelIndex();
    return QAbstractItemModel::createIndex(row, column, &m_data[row]);
}

bool MultitaskviewSurfaceModel::modelReady() const
{
    return m_modelReady;
}

void MultitaskviewSurfaceModel::calcLayout()
{
    doCalculateLayout(m_data);
    auto [beginIndex, endIndex] = commitAndGetUpdateRange(m_data);
    if (beginIndex <= endIndex) {
        Q_EMIT dataChanged(index(beginIndex),
                           index(endIndex),
                           { GeometryRole,
                             PaddingRole,
                             UpIndexRole,
                             DownIndexRole,
                             LeftIndexRole,
                             RightIndexRole });
    }
    Q_EMIT rowsChanged();
    Q_EMIT contentHeightChanged();
}

void MultitaskviewSurfaceModel::updateZOrder()
{
    doUpdateZOrder(m_data);
    Q_EMIT dataChanged(index(0), index(rowCount() - 1), { ZOrderRole });
}

uint MultitaskviewSurfaceModel::prevSameAppIndex(uint index)
{
    if (index >= count()) {
        qCWarning(lcTlPlugin) << "prevSameAppIndex: invalid index" << index << "count:" << count();
        return index;
    }

    // An unknown app id equals every other unknown one; keep the selection.
    if (m_data[index]->wrapper->appId().isEmpty())
        return index;
    auto circularPrev = [this](uint i) {
        return (i + count() - 1) % count();
    };
    auto i = circularPrev(index);
    for (; i != index; i = circularPrev(i)) {
        if (m_data[i]->wrapper->appId()
            == m_data[index]->wrapper->appId()) {
            break;
        }
    }
    return i;
}

uint MultitaskviewSurfaceModel::nextSameAppIndex(uint index)
{
    if (index >= count()) {
        qCWarning(lcTlPlugin) << "nextSameAppIndex: invalid index" << index << "count:" << count();
        return index;
    }

    // An unknown app id equals every other unknown one; keep the selection.
    if (m_data[index]->wrapper->appId().isEmpty())
        return index;
    auto circularNext = [this](uint i) {
        return (i + 1) % count();
    };
    auto i = circularNext(index);
    for (; i != index; i = circularNext(i)) {
        if (m_data[i]->wrapper->appId()
            == m_data[index]->wrapper->appId()) {
            break;
        }
    }
    return i;
}

QRectF MultitaskviewSurfaceModel::layoutArea() const
{
    return m_layoutArea;
}

void MultitaskviewSurfaceModel::setLayoutArea(const QRectF &newLayoutArea)
{
    if (m_layoutArea == newLayoutArea)
        return;
    m_layoutArea = newLayoutArea;
    if (!m_modelReady)
        initializeModel();
    else if (output() && !m_layoutArea.isEmpty())
        calcLayout();
    Q_EMIT layoutAreaChanged();
}

bool MultitaskviewSurfaceModel::tryLayout(const QList<ModelDataPtr> &rawData,
                                          qreal rowH,
                                          bool ignoreOverlap)
{
    int nrows = 1;
    qreal acc = 0;
    auto devicePixelRatio = output()->outputItem()->devicePixelRatio();
    auto topContentMargin =
        workspace()->workspaceManager()->config()->multitaskviewTopContentMargin() / devicePixelRatio;
    auto bottomContentMargin =
        workspace()->workspaceManager()->config()->multitaskviewBottomContentMargin() / devicePixelRatio;
    auto cellPadding = workspace()->workspaceManager()->config()->multitaskviewCellPadding() / devicePixelRatio;
    auto horizontalMargin =
        workspace()->workspaceManager()->config()->multitaskviewHorizontalMargin() / devicePixelRatio;
    auto availWidth = std::max(0.0, layoutArea().width() - 2 * horizontalMargin);
    auto availHeight =
        std::max(0.0, layoutArea().height() - topContentMargin - bottomContentMargin);
    if (availWidth <= 0)
        return false;
    QList<QList<ModelDataPtr>> rowstmp;
    QList<ModelDataPtr> currow;
    for (auto &modelData : rawData) {
        auto surface = modelData->wrapper;
        auto whRatio = surface->width() / surface->height();
        modelData->pendingPadding = surface->height() < (rowH - 2 * cellPadding);
        auto curW = std::min(availWidth,
                             whRatio * std::min(rowH - 2 * cellPadding, surface->height())
                                 + 2 * cellPadding);
        modelData->pendingGeometry.setWidth(curW - 2 * cellPadding);
        auto newAcc = acc + curW;
        if (newAcc <= availWidth) {
            acc = newAcc;
            currow.append(modelData);
        } else if (newAcc / availWidth > workspace()->workspaceManager()->config()->multitaskviewLoadFactor()) {
            acc = curW;
            nrows++;
            rowstmp.append(currow);
            currow = { modelData };
        } else {
            // Just scale the last element
            curW = availWidth - acc;
            modelData->pendingGeometry.setWidth(curW - 2 * cellPadding);
            currow.append(modelData);
            acc = newAcc;
        }
    }
    if (nrows * rowH <= availHeight || ignoreOverlap) {
        if (currow.length()) {
            rowstmp.append(currow);
        }
        m_rowHeight = rowH;
        m_rows = rowstmp;
        return true;
    }
    return false;
}

void MultitaskviewSurfaceModel::calcDisplayPos(const QList<ModelDataPtr> &rawData)
{
    auto devicePixelRatio = output()->outputItem()->devicePixelRatio();
    auto topContentMargin =
        workspace()->workspaceManager()->config()->multitaskviewTopContentMargin() / devicePixelRatio;
    auto bottomContentMargin =
        workspace()->workspaceManager()->config()->multitaskviewBottomContentMargin() / devicePixelRatio;
    auto cellPadding = workspace()->workspaceManager()->config()->multitaskviewCellPadding() / devicePixelRatio;
    auto horizontalMargin =
        workspace()->workspaceManager()->config()->multitaskviewHorizontalMargin() / devicePixelRatio;
    auto availWidth = std::max(0.0, layoutArea().width() - 2 * horizontalMargin);
    auto availHeight =
        std::max(0.0, layoutArea().height() - topContentMargin - bottomContentMargin);
    auto contentHeight = m_rows.length() * m_rowHeight;
    auto curY = std::max(availHeight - contentHeight, 0.0) / 2 + topContentMargin;
    const auto hCenter = availWidth / 2;
    for (auto i = 0; i < m_rows.size(); ++i) {
        auto row = m_rows[i];
        const auto totW = QtConcurrent::blockingMappedReduced(
            row,
            [cellPadding](ModelDataPtr data) {
                return data->pendingGeometry.width() + 2 * cellPadding;
            },
            [](qreal &acc, const qreal &cur) {
                acc += cur;
            });
        auto curX = hCenter - totW / 2 + cellPadding + horizontalMargin;
        for (auto j = 0; j < row.size(); ++j) {
            auto window = row[j];
            window->pendingGeometry.moveLeft(curX);
            window->pendingGeometry.moveTop(curY);
            window->pendingGeometry.setHeight(m_rowHeight - 2 * cellPadding);
            if (j == 0) {
                int prevRow = (i > 0) ? i - 1 : static_cast<int>(m_rows.size()) - 1;
                window->pendingLeftIndex = rawData.indexOf(m_rows[prevRow].last());
            } else {
                window->pendingLeftIndex = rawData.indexOf(row[j - 1]);
            }
            if (j == static_cast<int>(row.size()) - 1) {
                int nextRow = (i < static_cast<int>(m_rows.size()) - 1) ? i + 1 : 0;
                window->pendingRightIndex = rawData.indexOf(m_rows[nextRow].first());
            } else {
                window->pendingRightIndex = rawData.indexOf(row[j + 1]);
            }
            auto lastRow = m_rows[std::max(0, i - 1)];
            auto lastRowIndex = std::min(static_cast<int>(lastRow.size()) - 1, j);
            window->pendingUpIndex = rawData.indexOf(lastRow[lastRowIndex]);
            auto nextRow = m_rows[std::min(static_cast<int>(m_rows.size()) - 1, i + 1)];
            auto nextRowIndex = std::min(static_cast<int>(nextRow.size()) - 1, j);
            window->pendingDownIndex = rawData.indexOf(nextRow[nextRowIndex]);
            curX += window->pendingGeometry.width() + 2 * cellPadding;
        }
        curY += m_rowHeight;
    }
    m_contentHeight = curY;
}

void MultitaskviewSurfaceModel::doCalculateLayout(const QList<ModelDataPtr> &rawData)
{
    auto devicePixelRatio = output()->outputItem()->devicePixelRatio();
    auto maxWindowHeight =
        std::min(layoutArea().height(),
                 static_cast<qreal>(workspace()->workspaceManager()->config()->normalWindowHeight() / devicePixelRatio));
    auto minWindowHeight = workspace()->workspaceManager()->config()->minMultitaskviewSurfaceHeight() / devicePixelRatio;
    auto windowHeightStep = workspace()->workspaceManager()->config()->windowHeightStep() / devicePixelRatio;
    auto rowH = maxWindowHeight;
    while (rowH > minWindowHeight) {
        if (tryLayout(rawData, rowH)) {
            break;
        }
        rowH -= windowHeightStep;
    }
    if (rowH <= minWindowHeight) {
        tryLayout(rawData, minWindowHeight, true);
    }
    calcDisplayPos(rawData);
}

void MultitaskviewSurfaceModel::doUpdateZOrder(const QList<ModelDataPtr> &rawData)
{
    // Z order comes from the explicit stacking table, not from QtQuick paint
    // order: workspaces are logic objects and no longer own wrapper items.
    QList<SurfaceWrapper *> surfaces;
    auto *server = WaylandServer::instance();
    auto *root = server->rootSurfaceContainer();
    const int wsId = workspace()->id();
    auto *activeDesktop = server->desktop();
    for (QObject *obj : root->stackingOrder().ordered()) {
        auto *surfaceWrapper = qobject_cast<SurfaceWrapper *>(obj);
        if (!surfaceWrapper || surfaceWrapper->desktop() != activeDesktop)
            continue;
        if (surfaceWrapper->showOnWorkspace(wsId))
            surfaces.append(surfaceWrapper);
    }
    std::for_each(rawData.begin(), rawData.end(), [&surfaces](ModelDataPtr modelData) {
        modelData->zorder = surfaces.indexOf(modelData->wrapper);
    });
}

std::pair<int, int> MultitaskviewSurfaceModel::commitAndGetUpdateRange(
    [[maybe_unused]] const QList<ModelDataPtr> &rawData)
{
    // TODO: better algorithm
    int beginIndex = 0, endIndex = -1;
    bool unchanged = true;
    for (int i = 0; i < m_data.size(); ++i) {
        if (m_data[i]->padding != m_data[i]->pendingPadding
            || m_data[i]->geometry != m_data[i]->pendingGeometry
            || m_data[i]->upIndex != m_data[i]->pendingUpIndex
            || m_data[i]->downIndex != m_data[i]->pendingDownIndex
            || m_data[i]->leftIndex != m_data[i]->pendingLeftIndex
            || m_data[i]->rightIndex != m_data[i]->pendingRightIndex) {
            endIndex = i;
            unchanged = false;
        } else {
            if (unchanged) {
                beginIndex = i + 1;
            }
        }
        m_data[i]->commit();
    }
    return { beginIndex, endIndex };
}

void MultitaskviewSurfaceModel::handleWrapperGeometryChanged()
{
    auto wrapper = qobject_cast<SurfaceWrapper *>(sender());
    Q_ASSERT(wrapper);
    if (surfaceReady(wrapper)) {
        addReadySurface(wrapper);
    }
}

void MultitaskviewSurfaceModel::handleWrapperSizeChanged()
{
    auto *wrapper = qobject_cast<SurfaceWrapper *>(sender());
    Q_ASSERT(wrapper);
    // Nothing to keep in sync while the view is closed: resizing windows then is ordinary work
    // that must not pay for a layout of the thumbnails.
    if (!m_active || !m_modelReady || !output() || m_layoutArea.isEmpty())
        return;

    // A thumbnail draws its image from the live window size while the rect around it is a
    // snapshot, so a window resized under the open view has to be laid out again.
    calcLayout();
}

void MultitaskviewSurfaceModel::handleWrapperOutputChanged()
{
    auto wrapper = qobject_cast<SurfaceWrapper *>(sender());
    Q_ASSERT(wrapper);
    if (wrapper->ownsOutput() == output()) {
        if (surfaceReady(wrapper)) {
            addReadySurface(wrapper);
        } else {
            monitorUnreadySurface(wrapper);
        }
    } else {
        // Keep tracking output changes so the window can return to this output.
        disconnectOutputSurfaceSignals(wrapper);
        removeReadySurface(wrapper);
    }
}

void MultitaskviewSurfaceModel::handleMinimizedChanged()
{
    auto surface = qobject_cast<SurfaceWrapper *>(sender());
    Q_ASSERT(surface);
    auto dataPtr =
        std::find_if(m_data.begin(), m_data.end(), [surface](const ModelDataPtr &modelData) {
            return modelData->wrapper == surface;
        });
    if (dataPtr == m_data.end())
        return;
    if (surface->isMinimized() != (*dataPtr)->minimized) {
        (*dataPtr)->minimized = surface->isMinimized();
        int i = std::distance(m_data.begin(), dataPtr);
        Q_EMIT dataChanged(index(i), index(i), { MinimizedRole });
    }
}

void MultitaskviewSurfaceModel::handleSurfaceMappedChanged()
{
    auto surface = qobject_cast<WSurface *>(sender());
    if (!surface) {
        qCWarning(lcTlPlugin) << "handleSurfaceMappedChanged: sender is not a WSurface";
        return;
    }

    auto findWrapper = [surface](const QList<SurfaceWrapper *> &surfaces) -> SurfaceWrapper * {
        auto it = std::ranges::find(surfaces, surface, [](SurfaceWrapper *wrapper) {
            return wrapper->surface();
        });
        return it != surfaces.end() ? *it : nullptr;
    };

    SurfaceWrapper *wrapper = findWrapper(workspace()->surfaces());
    if (!wrapper) {
        wrapper =
            findWrapper(workspace()->workspaceManager()->showOnAllWorkspaceModel()->surfaces());
    }
    Q_ASSERT_X(wrapper, __func__, "Monitoring mapped of a removed surface wrapper.");

    if (surface->mapped()) {
        if (surfaceReady(wrapper)) {
            addReadySurface(wrapper);
        }
    } else { // unmapped
        removeReadySurface(wrapper);
        if (wrapper->ownsOutput() == output()) {
            monitorUnreadySurface(wrapper);
        }
    }
}

void MultitaskviewSurfaceModel::handleSurfaceAdded(SurfaceWrapper *surface)
{
    if (surface->skipMutiTaskView())
        return;
    connect(surface,
            &SurfaceWrapper::ownsOutputChanged,
            this,
            &MultitaskviewSurfaceModel::handleWrapperOutputChanged,
            Qt::UniqueConnection);
    if (surface->ownsOutput() == output()) {
        if (surfaceReady(surface)) {
            addReadySurface(surface);
        } else {
            monitorUnreadySurface(surface);
        }
    }
}

void MultitaskviewSurfaceModel::handleSurfaceRemoved(SurfaceWrapper *surface)
{
    disconnectSurface(surface);

    removeReadySurface(surface);
}

void MultitaskviewSurfaceModel::addReadySurface(SurfaceWrapper *surface)
{
    Q_ASSERT_X(surfaceReady(surface),
               __func__,
               "Surface wrapper should be ready before adding to multitaskview model.");
    auto existingIt =
        std::find_if(m_data.begin(), m_data.end(), [surface](const ModelDataPtr &modelData) {
            return modelData->wrapper == surface;
        });
    if (existingIt != m_data.end())
        return;

    disconnect(surface,
               &SurfaceWrapper::normalGeometryChanged,
               this,
               &MultitaskviewSurfaceModel::handleWrapperGeometryChanged);
    disconnect(surface,
               &SurfaceWrapper::geometryChanged,
               this,
               &MultitaskviewSurfaceModel::handleWrapperGeometryChanged);
    connect(surface,
            &SurfaceWrapper::minimizedChanged,
            this,
            &MultitaskviewSurfaceModel::handleMinimizedChanged,
            Qt::UniqueConnection);
    connect(surface,
            &QQuickItem::widthChanged,
            this,
            &MultitaskviewSurfaceModel::handleWrapperSizeChanged,
            Qt::UniqueConnection);
    connect(surface,
            &QQuickItem::heightChanged,
            this,
            &MultitaskviewSurfaceModel::handleWrapperSizeChanged,
            Qt::UniqueConnection);
    if (auto wsurface = surface->surface()) {
        connect(wsurface,
                &WSurface::mappedChanged,
                this,
                &MultitaskviewSurfaceModel::handleSurfaceMappedChanged,
                Qt::UniqueConnection);
    }
    auto toBeInserted =
        std::make_shared<SurfaceModelData>(surface,
                                           surfaceGeometry(surface)
                                               .translated(-output()->geometry().topLeft())
                                               .translated(-layoutArea().topLeft()),
                                           false,
                                           surface->isMinimized());
    QList<ModelDataPtr> pendingData{ m_data };
    auto it = pendingData.begin();
    for (; it != pendingData.end() && laterActiveThan((*it)->wrapper, surface); ++it)
        ;
    auto insertedIt = pendingData.insert(it, toBeInserted);
    int insertedIndex = std::distance(pendingData.begin(), insertedIt);
    Q_ASSERT(insertedIndex >= 0 && insertedIndex < pendingData.size());
    doCalculateLayout(pendingData);
    auto [beginIndex, endIndex] = commitAndGetUpdateRange(m_data);
    if (beginIndex <= endIndex) {
        Q_ASSERT(beginIndex < m_data.size());
        Q_EMIT dataChanged(index(beginIndex),
                           index(endIndex),
                           { GeometryRole,
                             PaddingRole,
                             UpIndexRole,
                             DownIndexRole,
                             LeftIndexRole,
                             RightIndexRole });
    }
    toBeInserted->commit();
    beginInsertRows({}, insertedIndex, insertedIndex);
    m_data = pendingData;
    pendingData.clear();
    endInsertRows();
    Q_EMIT rowsChanged();
    Q_EMIT countChanged();
    Q_EMIT contentHeightChanged();
}

bool MultitaskviewSurfaceModel::removeReadySurface(SurfaceWrapper *surface)
{
    auto toBeRemovedIt =
        std::find_if(m_data.begin(), m_data.end(), [surface](ModelDataPtr modelData) {
            return modelData->wrapper == surface;
        });
    if (toBeRemovedIt == m_data.end())
        return false;
    int toRemove = std::distance(m_data.begin(), toBeRemovedIt);
    beginRemoveRows({}, toRemove, toRemove);
    m_data.remove(toRemove);
    endRemoveRows();
    doCalculateLayout(m_data);
    auto [beginIndex, endIndex] = commitAndGetUpdateRange(m_data);
    if (beginIndex <= endIndex) {
        Q_ASSERT(beginIndex < m_data.size());
        Q_EMIT dataChanged(index(beginIndex),
                           index(endIndex),
                           { GeometryRole,
                             PaddingRole,
                             UpIndexRole,
                             DownIndexRole,
                             LeftIndexRole,
                             RightIndexRole });
    }
    Q_EMIT rowsChanged();
    Q_EMIT countChanged();
    Q_EMIT contentHeightChanged();
    return true;
}

void MultitaskviewSurfaceModel::monitorUnreadySurface(SurfaceWrapper *surface)
{
    Q_ASSERT_X(!surfaceReady(surface), __func__, "Surface is ready.");
    connect(surface,
            &SurfaceWrapper::normalGeometryChanged,
            this,
            &MultitaskviewSurfaceModel::handleWrapperGeometryChanged,
            Qt::UniqueConnection);
    connect(surface,
            &SurfaceWrapper::geometryChanged,
            this,
            &MultitaskviewSurfaceModel::handleWrapperGeometryChanged,
            Qt::UniqueConnection);
    connect(surface->surface(),
            &WSurface::mappedChanged,
            this,
            &MultitaskviewSurfaceModel::handleSurfaceMappedChanged,
            Qt::UniqueConnection);
}

void MultitaskviewSurfaceModel::disconnectSurface(SurfaceWrapper *surface)
{
    disconnect(surface,
               &SurfaceWrapper::ownsOutputChanged,
               this,
               &MultitaskviewSurfaceModel::handleWrapperOutputChanged);
    disconnectOutputSurfaceSignals(surface);
}

void MultitaskviewSurfaceModel::disconnectOutputSurfaceSignals(SurfaceWrapper *surface)
{
    disconnect(surface,
               &SurfaceWrapper::minimizedChanged,
               this,
               &MultitaskviewSurfaceModel::handleMinimizedChanged);
    disconnect(surface,
               &SurfaceWrapper::normalGeometryChanged,
               this,
               &MultitaskviewSurfaceModel::handleWrapperGeometryChanged);
    disconnect(surface,
               &SurfaceWrapper::geometryChanged,
               this,
               &MultitaskviewSurfaceModel::handleWrapperGeometryChanged);
    disconnect(surface,
               &QQuickItem::widthChanged,
               this,
               &MultitaskviewSurfaceModel::handleWrapperSizeChanged);
    disconnect(surface,
               &QQuickItem::heightChanged,
               this,
               &MultitaskviewSurfaceModel::handleWrapperSizeChanged);

    if (auto wsurface = surface->surface()) {
        disconnect(wsurface,
                   &WSurface::mappedChanged,
                   this,
                   &MultitaskviewSurfaceModel::handleSurfaceMappedChanged);
    }
}

bool MultitaskviewSurfaceModel::surfaceReady(SurfaceWrapper *surface)
{
    if (surface->type() != SurfaceWrapper::Type::SplashScreen) {
        auto surf = surface->surface();
        if (!surf || !surf->mapped()) {
            return false;
        }
    }
    return surfaceGeometry(surface).isValid();
}

QRectF MultitaskviewSurfaceModel::surfaceGeometry(SurfaceWrapper *surface)
{
    return surface->geometry();
}

bool MultitaskviewSurfaceModel::laterActiveThan(SurfaceWrapper *a, SurfaceWrapper *b)
{
    return workspace()->laterActiveThan(a, b);
}

void MultitaskviewSurfaceModel::connectWorkspace(WorkspaceModel *workspace)
{
    connect(workspace,
            &WorkspaceModel::surfaceAdded,
            this,
            &MultitaskviewSurfaceModel::handleSurfaceAdded);
    connect(workspace,
            &WorkspaceModel::surfaceRemoved,
            this,
            &MultitaskviewSurfaceModel::handleSurfaceRemoved);
}

void MultitaskviewSurfaceModel::disconnectWorkspace(WorkspaceModel *workspace)
{
    disconnect(workspace,
               &WorkspaceModel::surfaceAdded,
               this,
               &MultitaskviewSurfaceModel::handleSurfaceAdded);
    disconnect(workspace,
               &WorkspaceModel::surfaceRemoved,
               this,
               &MultitaskviewSurfaceModel::handleSurfaceRemoved);
}

uint MultitaskviewSurfaceModel::rows() const
{
    return m_rows.count();
}

WorkspaceModel *MultitaskviewSurfaceModel::workspace() const
{
    return m_workspace;
}

void MultitaskviewSurfaceModel::setWorkspace(WorkspaceModel *newWorkspace)
{
    if (m_workspace == newWorkspace)
        return;
    if (m_workspace) {
        disconnectWorkspace(m_workspace);
        disconnectWorkspace(m_workspace->workspaceManager()->showOnAllWorkspaceModel());
        const auto surfaces = m_workspace->surfaces()
            + m_workspace->workspaceManager()->showOnAllWorkspaceModel()->surfaces();
        for (auto *surface : surfaces)
            disconnectSurface(surface);
    }
    m_workspace = newWorkspace;
    if (m_workspace) {
        connectWorkspace(m_workspace);
        connectWorkspace(m_workspace->workspaceManager()->showOnAllWorkspaceModel());
    }
    initializeModel();
    Q_EMIT workspaceChanged();
}

qreal MultitaskviewSurfaceModel::contentHeight() const
{
    return m_contentHeight;
}

Output *MultitaskviewSurfaceModel::output() const
{
    return m_output;
}

void MultitaskviewSurfaceModel::setOutput(Output *newOutput)
{
    if (m_output == newOutput)
        return;
    m_output = newOutput;
    initializeModel();
    Q_EMIT outputChanged();
}

bool MultitaskviewSurfaceModel::isActive() const
{
    return m_active;
}

void MultitaskviewSurfaceModel::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    // The rects go stale while the view is closed, so lay out once on the way back in.
    if (m_active && m_modelReady && output() && !m_layoutArea.isEmpty())
        calcLayout();
    Q_EMIT activeChanged();
}

uint MultitaskviewSurfaceModel::count() const
{
    return rowCount();
}
