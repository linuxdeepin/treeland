// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "workspace.h"
#include "wallpaper/wallpapermanager.h"
#include "desktop/desktopenvironment.h"

#include "common/treelandlogging.h"
#include "core/rootsurfacecontainer.h"
#include "output/output.h"
#include "core/surfacepolicycoordinator.h"
#include "core/waylandserver.h"
#include "surface/surfacewrapper.h"
#include "treelanduserconfig.hpp"
#include "workspaceanimationcontroller.h"

#include <QRectF>

Workspace::Workspace(TreelandUserConfig *config, QObject *parent)
    : QObject(parent)
    , m_config(config)
    , m_currentIndex(0)
    , m_models(new WorkspaceListModel(this))
    , m_currentFilter(new SurfaceFilterProxyModel(this))
    , m_animationController(new WorkspaceAnimationController(this))
    , m_surfaces(new SurfaceListModel(this))
{
    connect(m_surfaces, &SurfaceListModel::surfaceAdded, this, &Workspace::surfaceAdded);
    connect(m_surfaces, &SurfaceListModel::surfaceRemoved, this, &Workspace::surfaceRemoved);
    Q_ASSERT(m_config);
    m_animationController->setConfig(m_config);
    m_showOnAllWorkspaceModel = new WorkspaceModel(this, ShowOnAllWorkspaceId, {});
    m_showOnAllWorkspaceModel->setName("show-on-all-workspace");
    m_showOnAllWorkspaceModel->setVisible(true);
    const int count = qMax(1, static_cast<int>(m_config->numWorkspace()));
    m_currentIndex = qBound(0, static_cast<int>(m_config->currentWorkspace()), count - 1);
    for (int index = 0; index < count; index++) {
        doCreateModel(QStringLiteral("workspace-%1").arg(index),
                      index == static_cast<int>(m_currentIndex));
    }
    connect(m_config, &TreelandUserConfig::configInitializeSucceed,
            this, &Workspace::reloadFromConfig);
}

Workspace::~Workspace()
{
    if (auto switcher = std::exchange(m_switcher, nullptr)) {
        switcher->disconnect(this);
        switcher->setParentItem(nullptr);
        delete switcher.data();
    }
}

TreelandUserConfig *Workspace::config() const
{
    return m_config;
}

void Workspace::resetView()
{
    stopPreviewing();
    m_swipeActive = false;
    m_swipeFrom = 0;
    m_swipeOffset = 0;
    m_animationController->cancel();
    m_switcherEnabled = true;
    if (auto switcher = std::exchange(m_switcher, nullptr)) {
        switcher->disconnect(this);
        switcher->setVisible(false);
        switcher->deleteLater();
    }
}

void Workspace::moveSurfaceTo(SurfaceWrapper *surface, int workspaceId)
{
    if (!ownsSurface(surface))
        return;
    if (surface->workspaceId() == -1) {
        qCWarning(lcTlWorkspace)
            << "moveSurfaceTo: surface has no workspace membership yet, ignoring move to"
            << workspaceId << surface;
        return;
    }
    if (workspaceId == -1)
        workspaceId = current()->id();

    if (surface->workspaceId() == workspaceId)
        return;

    // Look up the bucket that actually stores the wrapper by workspaceId:
    // showOnAllWorkspace() is also true for popups and privileged overlays that
    // live outside m_showOnAllWorkspaceModel.
    WorkspaceModel *from = modelFromId(surface->workspaceId());
    WorkspaceModel *to = modelFromId(workspaceId);
    if (!to) {
        qCWarning(lcTlWorkspace)
            << "moveSurfaceTo: unknown destination workspace id" << workspaceId
            << "for surface" << surface;
        return;
    }
    if (!from) {
        qCWarning(lcTlWorkspace)
            << "moveSurfaceTo: surface has invalid workspace id" << surface->workspaceId()
            << "for surface" << surface;
        return;
    }
    if (from == to)
        return;

    // Both halves refresh the policy on their own: removeSurface() sets
    // workspaceId to -1 and refreshes, which computes hiddenByWorkspace == false
    // and would make the window flash visible mid-move. One block around the
    // pair applies the policy once, with the destination id already set.
    SurfacePolicyCoordinator::RefreshBlocker blocker(
        WaylandServer::instance() ? WaylandServer::instance()->policyCoordinator() : nullptr);

    from->removeSurface(surface);
    to->addSurface(surface);

    // Transient children follow parent to new workspace (ref: KWin::Window::setDesktops)
    for (auto *child : surface->subSurfaces()) {
        moveSurfaceTo(child, workspaceId);
    }
    // Modal dialog pulls parent along
    if (surface->modal() && surface->parentSurface()) {
        moveSurfaceTo(surface->parentSurface(), workspaceId);
    }

    if (surface->isMinimized())
        surface->restoreFromMinimizedSilently(/*onAnimation=*/false);

    // TODO(rewine): Unified Activation Capability Check
    if (surface->hasActiveCapability()) {
        this->removeActivedSurface(surface);
        this->pushActivedSurface(surface);
    }
}

int Workspace::getLeftWorkspaceId(int workspaceId)
{
    if (workspaceId == ShowOnAllWorkspaceId || workspaceId < 0)
        return -1;

    auto model = modelFromId(workspaceId);
    Q_ASSERT(model);

    auto index = m_models->objects().indexOf(model);
    if (index == 0)
        return -1;
    return modelAt(index - 1)->id();
}

int Workspace::getRightWorkspaceId(int workspaceId)
{
    if (workspaceId == ShowOnAllWorkspaceId || workspaceId < 0)
        return -1;

    auto model = modelFromId(workspaceId);
    Q_ASSERT(model);

    auto index = m_models->objects().indexOf(model);
    if (index == count() - 1)
        return -1;
    return modelAt(index + 1)->id();
}

void Workspace::addSurface(SurfaceWrapper *surface, int workspaceId)
{
    if (!ownsSurface(surface))
        return;
    Q_ASSERT(surface && surface->workspaceId() == -1);

    auto model = modelFromId(workspaceId);
    Q_ASSERT(model);

    model->addSurface(surface);
    m_surfaces->addSurface(surface);

    surface->setInitialized(true);
}

void Workspace::addSurface(SurfaceWrapper *surface)
{
    addSurface(surface, current()->id());
}

const QList<SurfaceWrapper *> &Workspace::surfaces() const
{
    return m_surfaces->surfaces();
}

void Workspace::moveModelTo(int workspaceId, int destinationIndex)
{
    // Current index might change, but current will not change
    auto oldCurrent = current();
    int fromIndex;
    for (fromIndex = 0; fromIndex < count(); ++fromIndex) {
        if (workspaceId == m_models->objects().at(fromIndex)->id()) {
            break;
        }
    }
    Q_ASSERT_X(fromIndex < count(), __func__, "Should pass a valid workspace id here.");
    if (destinationIndex < 0 || destinationIndex >= count() || destinationIndex == fromIndex)
        return;
    m_models->moveRow({}, fromIndex, {}, destinationIndex);
    doSetCurrentIndex(m_models->objects().indexOf(oldCurrent));
    Q_EMIT workspaceMoved(fromIndex, destinationIndex);
    Q_EMIT currentIndexChanged();
}

void Workspace::removeSurface(SurfaceWrapper *surface)
{
    if (!ownsSurface(surface))
        return;

    // Locate the real backing model by workspaceId first, then fall back to a
    // scan across every model so a wrapper whose showOnAllWorkspace() flipped
    // (or was never moved out of a normal bucket) can never stay behind as a
    // dangling pointer.
    WorkspaceModel *from = modelFromId(surface->workspaceId());
    if (!from || !from->hasSurface(surface)) {
        if (m_showOnAllWorkspaceModel->hasSurface(surface)) {
            from = m_showOnAllWorkspaceModel;
        } else {
            from = nullptr;
            for (auto *model : std::as_const(m_models->objects())) {
                if (model->hasSurface(surface)) {
                    from = model;
                    break;
                }
            }
        }
    }

    removeActivedSurface(surface);
    if (from)
        from->removeSurface(surface);
    m_surfaces->removeSurface(surface);
    surface->setInitialized(false);
}

int Workspace::modelIndexOfSurface(SurfaceWrapper *surface) const
{
    for (int i = 0; i < m_models->rowCount(); ++i) {
        if (modelAt(i)->hasSurface(surface))
            return i;
    }

    if (m_showOnAllWorkspaceModel->hasSurface(surface))
        return ShowOnAllWorkspaceId;

    return -1;
}

int Workspace::createModel(const QString &name, bool visible)
{
    auto id = doCreateModel(name, visible);
    m_config->setNumWorkspace(count());
    Q_EMIT countChanged();
    Q_EMIT workspaceAdded();
    return id;
}

void Workspace::removeModel(int index)
{
    Q_ASSERT(m_models->rowCount() > 1); // At least one workspace
    Q_ASSERT(index >= 0 && index < m_models->rowCount());
    doRemoveModel(index);
    m_config->setNumWorkspace(count());
    Q_EMIT workspaceRemoved(index);
    Q_EMIT countChanged();
}

WorkspaceModel *Workspace::modelAt(int index) const
{
    if (index < 0 || index >= m_models->rowCount())
        return nullptr;
    return m_models->objects().at(index);
}

WorkspaceModel *Workspace::modelFromId(int id) const
{
    if (id == ShowOnAllWorkspaceId)
        return m_showOnAllWorkspaceModel;
    auto foundModel = std::find_if(m_models->objects().constBegin(),
                                   m_models->objects().constEnd(),
                                   [id](WorkspaceModel *model) {
                                       return model->id() == id;
                                   });
    return foundModel == m_models->objects().constEnd() ? nullptr : *foundModel;
}

int Workspace::currentIndex() const
{
    return m_currentIndex;
}

void Workspace::setCurrentIndex(int newCurrentIndex)
{
    if (newCurrentIndex < 0 || newCurrentIndex >= m_models->rowCount())
        return;

    if (currentIndex() == newCurrentIndex)
        return;

    doSetCurrentIndex(newCurrentIndex);

    for (int i = 0; i < m_models->rowCount(); ++i) {
        modelAt(i)->setVisible(i == currentIndex());
    }

    // Both changed
    Q_EMIT currentIndexChanged();
    Q_EMIT currentChanged();
}

void Workspace::switchToNext()
{
    if (currentIndex() < m_models->rowCount() - 1) {
        switchTo(currentIndex() + 1);
    } else if (isActive() && m_animationController->bounceEnabled()) {
        createSwitcher();
        m_animationController->bounce(currentIndex(), WorkspaceAnimationController::Right);
    }
}

void Workspace::switchToPrev()
{
    if (currentIndex() > 0) {
        switchTo(currentIndex() - 1);
    } else if (isActive() && m_animationController->bounceEnabled()) {
        createSwitcher();
        m_animationController->bounce(currentIndex(), WorkspaceAnimationController::Left);
    }
}

void Workspace::switchTo(int index, bool animated)
{
    if (index < 0 || index >= m_models->rowCount() || index == currentIndex())
        return;

    // Inactive desktops may update their selection without affecting input or focus.
    if (isActive())
        WaylandServer::instance()->rootSurfaceContainer()->dismissAllPopups();

    auto oldCurrentIndex = currentIndex();
    setCurrentIndex(index);
    if (!isActive())
        return;

    // Browsing workspaces must keep keyboard focus in the multitask view.
    if (WaylandServer::instance()->currentMode() != WaylandServer::CurrentMode::Multitaskview)
        WaylandServer::instance()->activateSurface(current()->latestActiveSurface());

    if (animated) {
        // Skip the switcher layer entirely when the switch animation is off: the
        // workspace change itself is already committed above.
        if (m_animationController->slideEnabled()) {
            createSwitcher();
            m_animationController->slide(oldCurrentIndex, currentIndex());
        }
    }
}

void Workspace::updateSwipe(qreal offset)
{
    if (count() <= 0)
        return;

    offset = qBound(qreal(-1), offset, qreal(1));
    if (m_swipeActive && qFuzzyCompare(offset, m_swipeOffset))
        return;
    if (!m_swipeActive) {
        if (qFuzzyIsNull(offset))
            return;
        m_swipeActive = true;
        m_swipeFrom = currentIndex();
        m_animationController->slideNormal(m_swipeFrom);
        createSwitcher();
        m_animationController->setRunning(true);
    }
    m_swipeOffset = offset;
    const bool bounce = (offset > 0 && m_swipeFrom >= count() - 1)
                     || (offset < 0 && m_swipeFrom <= 0);
    m_animationController->startGestureSlide(offset, bounce);
}

void Workspace::finishSwipe()
{
    if (!m_swipeActive)
        return;

    m_swipeActive = false;
    const qreal offset = m_swipeOffset;
    m_swipeOffset = 0;
    const int workspaceCount = count();
    if (workspaceCount <= 0) {
        m_animationController->cancel();
        return;
    }
    int target = currentIndex();
    // Preserve an external selection change made while the swipe was active.
    if (target == m_swipeFrom) {
        if (offset > 0.3)
            ++target;
        else if (offset <= -0.3)
            --target;
    }
    target = qBound(0, target, workspaceCount - 1);
    m_animationController->slideRunning(target);
    m_animationController->startSlideAnimation();
    switchTo(target, false);
}

WorkspaceModel *Workspace::current() const
{
    return modelAt(currentIndex());
}

SurfaceFilterProxyModel *Workspace::currentFilter()
{
    WorkspaceModel *wmodel = current();
    m_currentFilter->setSourceModel(wmodel);
    m_currentFilter->invalidate();
    m_currentFilter->sort(0);

    auto *activeSurface = wmodel->latestActiveSurface();
    m_currentFilter->setActiveIndex(wmodel->activeHistoryIndex(activeSurface));

    return m_currentFilter;
}

void Workspace::setCurrent(WorkspaceModel *model)
{
    int index = m_models->objects().indexOf(model);
    if (index < 0)
        return;
    setCurrentIndex(index);
}

WorkspaceListModel *Workspace::models()
{
    return m_models;
}

namespace {

// Copy-mode proxies mirror a real output, and a disabled output reports stale
// geometry: neither may own a window.
bool canOwnWindow(Output *candidate)
{
    return candidate && candidate->isSource() && candidate->isActive();
}

// Zero means "no overlap", which must never win: the caller then keeps the
// cursor/primary fallback for a window that is entirely off screen.
qreal windowOverlapArea(Output *candidate, const QRectF &windowGeometry)
{
    const QRectF intersection = candidate->geometry() & windowGeometry;
    return intersection.isEmpty() ? 0.0 : intersection.width() * intersection.height();
}

Output *outputWithLargestOverlap(Output *current, const QList<WOutput *> &outputs,
                                 const QRectF &windowGeometry)
{
    // The current output is tried first, so a window split exactly in half stays
    // put instead of hopping between screens on every pixel moved.
    Output *best = nullptr;
    qreal bestArea = 0.0;
    if (canOwnWindow(current)) {
        const qreal area = windowOverlapArea(current, windowGeometry);
        if (area > 0.0) {
            bestArea = area;
            best = current;
        }
    }

    auto *server = WaylandServer::instance();
    for (WOutput *woutput : outputs) {
        Output *candidate = server->getOutput(woutput);
        if (!canOwnWindow(candidate))
            continue;
        const qreal area = windowOverlapArea(candidate, windowGeometry);
        if (area > bestArea) {
            bestArea = area;
            best = candidate;
        }
    }
    return best;
}

} // namespace

void Workspace::updateSurfaceOwnsOutput(SurfaceWrapper *surface)
{
    if (surface->type() == SurfaceWrapper::Type::InputPopup && !surface->parentSurface())
        return;

    auto outputs = surface->outputs();
    auto *server = WaylandServer::instance();
    auto *current = surface->ownsOutput();

    Output *output = nullptr;
    if (!surface->positionAutomatic())
        output = outputWithLargestOverlap(current, outputs, surface->geometry());

    // ownsOutput() is only ever cleared by invalidate() (WOutput gone), so a
    // non-null native output is exactly "the output this surface points at is
    // still usable".
    if (!output && canOwnWindow(current) && outputs.contains(current->output()))
        return;

    if (!output && !outputs.isEmpty()) {
        auto *first = server->getOutput(outputs.first());
        if (canOwnWindow(first))
            output = first;
    }
    if (!output) {
        auto *cursor = WaylandServer::instance()->rootSurfaceContainer()->cursorOutput();
        if (canOwnWindow(cursor))
            output = cursor;
    }
    if (!output) {
        auto *primary = WaylandServer::instance()->rootSurfaceContainer()->primaryOutput();
        if (canOwnWindow(primary))
            output = primary;
    }
    if (output)
        surface->setOwnsOutput(output);
}

void Workspace::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (!active)
        resetView();
}

void Workspace::createSwitcher()
{
    if (!isActive() || !m_switcherEnabled || m_switcher)
        return;
    auto *server = WaylandServer::instance();
    auto *root = server->rootSurfaceContainer();
    auto engine = server->qmlEngine();
    m_switcher = engine->createWorkspaceSwitcher(this, root);
    if (!m_switcher)
        return;
    root->registerRootUiItem(RootUiRole::WorkspaceSwitcher, m_switcher, objectName());
    QPointer<QQuickItem> switcher = m_switcher;
    connect(m_switcher, &QQuickItem::visibleChanged, this, [this, switcher] {
        if (!switcher || switcher->isVisible())
            return;
        if (m_switcher == switcher)
            m_switcher = nullptr;
        switcher->deleteLater();
    });
}

void Workspace::reloadFromConfig()
{
    m_animationController->setConfig(m_config);
    auto *config = m_config;
    auto targetCount = static_cast<int>(config->numWorkspace());
    if (targetCount < 1){
        targetCount = 1;
        config->setNumWorkspace(1);
    }
    auto targetIndex = static_cast<int>(config->currentWorkspace());
    
    for (int need = targetCount - count(); need > 0; --need)
        doCreateModel(QStringLiteral("workspace-%1").arg(count()), false);

    for (int extra = count() - targetCount; extra > 0; --extra)
        doRemoveModel(count() - 1);

    if (targetIndex >= count())
        targetIndex = count() - 1;
    if (targetIndex < 0)
        targetIndex = 0;
    setCurrentIndex(targetIndex);
}

int Workspace::count() const
{
    return m_models->rowCount();
}

WorkspaceModel *Workspace::showOnAllWorkspaceModel() const
{
    return m_showOnAllWorkspaceModel;
}

void Workspace::doSetCurrentIndex(int newCurrentIndex)
{
    m_currentIndex = newCurrentIndex;
    m_config->setCurrentWorkspace(newCurrentIndex);
}

void Workspace::startPreviewing(SurfaceWrapper *previewingItem)
{
    if (!isActive() || !ownsSurface(previewingItem))
        return;
    auto *policy = WaylandServer::instance() ? WaylandServer::instance()->policyCoordinator() : nullptr;
    if (m_previewingItem && m_previewingItem->shellSurface()) {
        // Check shellSurface() since SurfaceWrapper::aboutToBeInvalidated can't make QPointer null
        // in time
        auto *previous = m_previewingItem.data();
        auto model = modelFromId(previous->workspaceId());
        previous->setOpacity(model->opaque() ? 1.0 : 0.0);
        m_previewingItem = previewingItem;
        // Drop the preview bypass explicitly. Relying on the policy refresh is
        // not enough: for a minimized or show-desktop-hidden surface it only
        // writes setHideByWorkspace(), which early-returns on an unchanged value
        // and would leave the surface stuck temporarily visible.
        previous->setPreviewing(false);
        if (policy)
            policy->refreshSurface(previous);
        else
            previous->setHideByWorkspace(!model->visible());
    } else {
        m_previewingItem = previewingItem;
    }
    current()->setOpaque(false);
    previewingItem->setOpacity(1);
    // Bypass only the minimized / show-desktop terms; every other visibility
    // gate (lock screen, inactive session, disabled socket) still applies.
    previewingItem->setPreviewing(true);
    if (policy)
        policy->refreshSurface(previewingItem);
    else
        previewingItem->setHideByWorkspace(false);
}

void Workspace::stopPreviewing()
{
    auto *policy = WaylandServer::instance() ? WaylandServer::instance()->policyCoordinator() : nullptr;
    current()->setOpaque(true);
    if (m_previewingItem && m_previewingItem->shellSurface()) {
        auto *previous = m_previewingItem.data();
        auto model = modelFromId(previous->workspaceId());
        previous->setOpacity(model->opaque() ? 1.0 : 0.0);
        m_previewingItem = nullptr;
        // Explicit fallback, same reason as in startPreviewing(): the policy
        // refresh alone leaves a minimized or show-desktop-hidden surface stuck
        // visible because setHideByWorkspace() early-returns.
        previous->setPreviewing(false);
        if (policy)
            policy->refreshSurface(previous);
        else
            previous->setHideByWorkspace(!model->visible());
    }
}

void Workspace::pushActivedSurface(SurfaceWrapper *surface)
{
    if (!ownsSurface(surface))
        return;
    if (surface->type() == SurfaceWrapper::Type::XdgPopup) {
        qCWarning(lcTlWorkspace) << "XdgPopup can't participate in focus fallback!";
        return;
    }
    if (surface->showOnAllWorkspace()) [[unlikely]] {
        for (auto wpModel : std::as_const(m_models->objects()))
            wpModel->pushActivedSurface(surface);
        m_showOnAllWorkspaceModel->pushActivedSurface(surface);
    } else {
        auto wpModel = modelFromId(surface->workspaceId());
        if (!wpModel) {
            if (surface->workspaceId() == -1) {
                qCDebug(lcTlWorkspace)
                    << "Surface is not in a workspace yet, skip activation history"
                    << surface;
            } else {
                qCWarning(lcTlWorkspace)
                    << "Surface has invalid workspace id" << surface->workspaceId() << surface;
            }
            return;
        }
        wpModel->pushActivedSurface(surface);
    }
}

void Workspace::removeActivedSurface(SurfaceWrapper *surface)
{
    if (!ownsSurface(surface))
        return;

    const int workspaceId = surface->workspaceId();
    if (workspaceId == -1) {
        qCWarning(lcTlWorkspace)
            << "removeActivedSurface: surface has no workspace membership, "
               "clearing its activation history from every model"
            << surface;
    } else if (!modelFromId(workspaceId)) {
        qCWarning(lcTlWorkspace)
            << "removeActivedSurface: surface has invalid workspace id" << workspaceId
            << "for surface" << surface;
    }

    // Always purge from every model: a wrapper promoted to a global role (e.g.
    // PrivilegedOverlay) may have been pushed into all workspaces and later
    // revoked back to Normal before removal.
    bool removedAny = false;
    for (auto wpModel : std::as_const(m_models->objects())) {
        removedAny = wpModel->removeActivedSurface(surface) || removedAny;
    }
    removedAny = m_showOnAllWorkspaceModel->removeActivedSurface(surface) || removedAny;

    if (!removedAny && workspaceId != -1) {
        qCDebug(lcTlWorkspace)
            << "removeActivedSurface: surface was not present in any activation history"
            << surface << "workspace id" << workspaceId;
    }
}

void Workspace::clearActivedSurface()
{
    for (auto wpModel : std::as_const(m_models->objects()))
        wpModel->clearActivedSurface();
    m_showOnAllWorkspaceModel->clearActivedSurface();
}

void Workspace::setSwitcherEnabled(bool enabled)
{
    m_switcherEnabled = enabled;
}

int Workspace::nextWorkspaceId() const
{
    static int globalWorkspaceId = 0;
    return globalWorkspaceId++;
}

int Workspace::doCreateModel(const QString &name, bool visible)
{
    auto newContainer = new WorkspaceModel(this,
                                           nextWorkspaceId(),
                                           m_showOnAllWorkspaceModel->m_activedSurfaceHistory);
    if (name.isEmpty()) {
        newContainer->setName(QString("workspace-%1").arg(newContainer->id()));
    } else {
        newContainer->setName(name);
    }
    newContainer->setVisible(visible);
    m_models->addObject(newContainer);
    return newContainer->id();
}

void Workspace::doRemoveModel(int index)
{
    auto oldCurrent = this->current();
    auto oldCurrentIndex = this->currentIndex();
    auto model = this->modelAt(index);
    // Move windows to the preceding workspace, or the next one when removing the first.
    auto target = this->modelAt(index > 0 ? index - 1 : 1);
    Q_ASSERT(target);
    m_models->removeObject(model);

    if (oldCurrent == model) {
        // current change, current index might change
        doSetCurrentIndex(m_models->objects().indexOf(target));
    } else {
        // current do not change, current index might change
        doSetCurrentIndex(m_models->objects().indexOf(oldCurrent));
    }

    auto current = this->current();
    Q_ASSERT(current);

    // TODO delete animation here
    const auto tmp = model->surfaces();
    for (auto s : tmp) {
        model->removeSurface(s);
        target->addSurface(s);
        if (s->hasActiveCapability() && !s->showOnAllWorkspace())
            target->pushActivedSurface(s);
    }
    if (isActive()
        && WaylandServer::instance()->currentMode() != WaylandServer::CurrentMode::Multitaskview)
        WaylandServer::instance()->activateSurface(current->latestActiveSurface());

    if (m_switcher) {
        m_switcher->deleteLater();
        m_switcher = nullptr;
    }

    for (int i = 0; i < count(); ++i) {
        this->modelAt(i)->setVisible(i == currentIndex());
    }

    model->deleteLater();

    if (oldCurrentIndex != currentIndex())
        Q_EMIT currentIndexChanged();
    if (oldCurrent != current)
        Q_EMIT currentChanged();
}

WorkspaceListModel::WorkspaceListModel(QObject *parent)
    : ObjectListModel<WorkspaceModel>("workspace", parent)
{
}

WorkspaceAnimationController *Workspace::animationController() const
{
    return m_animationController;
}

bool WorkspaceListModel::moveRows(const QModelIndex &sourceParent,
                                  int sourceRow,
                                  int count,
                                  const QModelIndex &destinationParent,
                                  int destinationChild)
{
    // Do not support complex move
    if (sourceParent.isValid() || destinationParent.isValid() || count != 1)
        return false;
    auto beginSuccess =
        beginMoveRows({},
                      sourceRow,
                      sourceRow,
                      {},
                      destinationChild > sourceRow ? (destinationChild + 1) : destinationChild);
    if (!beginSuccess)
        return false;
    m_objects.move(sourceRow, destinationChild);
    endMoveRows();
    return true;
}

WallpaperManager *Workspace::wallpaperManager() const
{
    return m_wallpaperManager;
}

void Workspace::setWallpaperManager(WallpaperManager *manager)
{
    m_wallpaperManager = manager;
}

bool Workspace::ownsSurface(SurfaceWrapper *surface) const
{
    return surface && (!surface->desktop() || surface->desktop()->workspace() == this);
}
