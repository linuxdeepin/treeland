// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include <utility>
#include "desktopenvironment.h"
#include "core/waylandserver.h"
#include "core/qmlengine.h"
#include "core/shellhandler.h"
#include "core/rootsurfacecontainer.h"
#include "session/sessionswitcher.h"
#include "session/sessioninputchannel.h"
#include "session/sessionoutputmanager.h"
#include "modules/foreign-toplevel/foreigntoplevelmanagerv3.h"
#include "surface/surfacewrapper.h"
#include "workspace/workspace.h"
#include "workspace/workspaceanimationcontroller.h"
#include <woutputrenderwindow.h>

DesktopEnvironment::DesktopEnvironment(TreelandUserConfig *config, Workspace *workspace,
                                       WaylandServer *runtime,
                                       InputManager::ConfigProvider seatConfiguration,
                                       InputManager::SeatProvider seats,
                                       WallpaperManager::LibraryProvider library, QObject *parent)
    : QObject(parent)
    , m_config(config)
    , m_workspace(workspace)
    , m_runtime(runtime)
    , m_windows(new DesktopSurfaceModel(this))
    , m_surfaces(new DesktopSurfaceModel(this))
    , m_input(new InputManager(std::move(seatConfiguration), std::move(seats), runtime->seatManager(), runtime->backend(), this))
    , m_wallpaper(new WallpaperManager(config, workspace, {
        std::move(library),
        [runtime]() -> const QList<Output *> & { return runtime->outputs(); },
        [runtime] { return runtime->wallpaperNotifier(); },
        runtime->shellHandler()->wallpaperShell()
      }, this))
    , m_switcher(new SessionSwitcher(workspace, runtime->qmlEngine(), runtime, this))
{
    m_workspace->setWallpaperManager(m_wallpaper);
    connect(runtime, &WaylandServer::activatedSurfaceChanged,
            this, &DesktopEnvironment::updateActivatedWindow);
    connect(m_workspace->animationController(), &WorkspaceAnimationController::runningChanged,
            this, &DesktopEnvironment::updateWorkspaceSwitcher);
    connect(m_workspace->models(), &QAbstractItemModel::rowsRemoved,
            this, &DesktopEnvironment::onWorkspaceModelRemoved);
}

DesktopEnvironment::~DesktopEnvironment()
{
    if (m_switcher)
        m_switcher->teardown();
    destroyWorkspaceSwitcher(/*immediate=*/true);
    if (m_dockPreview) {
        m_dockPreview->setParentItem(nullptr);
        delete m_dockPreview.data();
        m_dockPreview = nullptr;
    }
}

TreelandUserConfig *DesktopEnvironment::config() const { return m_config; }
Workspace *DesktopEnvironment::workspace() const { return m_workspace; }
DesktopSurfaceModel *DesktopEnvironment::windows() const { return m_windows; }
InputManager *DesktopEnvironment::input() const { return m_input; }
WallpaperManager *DesktopEnvironment::wallpaper() const { return m_wallpaper; }
SessionSwitcher *DesktopEnvironment::switcher() const { return m_switcher; }
SessionMultitaskView *DesktopEnvironment::multitaskView() const { return m_multitaskView; }


SessionOutputManager *DesktopEnvironment::outputs() const { return m_outputs; }
ForeignToplevelManagerInterfaceV3 *DesktopEnvironment::windowManagement() const { return m_windowManagement; }
SurfaceWrapper *DesktopEnvironment::activatedWindow() const { return m_activatedWindow; }

void DesktopEnvironment::attachMultitaskView(SessionMultitaskView *view)
{
    Q_ASSERT(!m_multitaskView && view);
    m_multitaskView = view;
}

void DesktopEnvironment::attachOutputs(SessionOutputManager *outputs)
{
    Q_ASSERT(!m_outputs && outputs);
    m_outputs = outputs;
    outputs->setParent(this);
}

void DesktopEnvironment::attachWindowManagement(ForeignToplevelManagerInterfaceV3 *manager)
{
    Q_ASSERT(!m_windowManagement && manager);
    m_windowManagement = manager;
    // Views are permanently wired to this desktop's models and protocol.
    // Desktop UI lives directly under root in its explicit band; per-session
    // visibility is driven by activate()/deactivate(), not a container wrapper.
    m_dockPreview = m_runtime->qmlEngine()->createDockPreview(
        m_runtime->rootSurfaceContainer(), this);
    m_dockPreview->setParent(this);
    m_runtime->rootSurfaceContainer()->registerRootUiItem(RootUiRole::DockPreview,
                                                          m_dockPreview,
                                                          objectName());
    m_dockPreview->setEnabled(m_active);
    connect(manager, &ForeignToplevelManagerInterfaceV3::requestDockClose,
            this, &DesktopEnvironment::closeDockPreview);
    connect(manager, &ForeignToplevelManagerInterfaceV3::requestDockPreview,
            this, &DesktopEnvironment::showDockPreview);
    connect(manager, &ForeignToplevelManagerInterfaceV3::requestDockPreviewTooltip,
            this, &DesktopEnvironment::showDockTooltip);
}

void DesktopEnvironment::activate()
{
    m_active = true;
    setUiVisible(true);
    m_switcher->activate();
    m_wallpaper->refresh();
    updateActivatedWindow();
}

void DesktopEnvironment::deactivate()
{
    m_active = false;
    m_switcher->deactivate();
    // Restore default on deactivate so a later session activation never inherits
    // a stale disabled state left behind by an interrupted view transition.
    m_workspaceSwitcherEnabled = true;
    destroyWorkspaceSwitcher();
    closeDockPreview();
    setUiVisible(false);
}

void DesktopEnvironment::setUiVisible(bool visible)
{
    // The dock preview has its own show/close lifecycle: it must not be forced
    // visible on activate, only torn down on deactivate.
    if (m_dockPreview)
        m_dockPreview->setEnabled(visible);
    for (QQuickItem *item : { m_taskSwitcherItem.data(), m_multitaskViewItem.data() }) {
        if (!item)
            continue;
        item->setEnabled(visible);
        if (!visible)
            item->setVisible(false);
    }
}

void DesktopEnvironment::setTaskSwitcherItem(QQuickItem *item)
{
    if (m_taskSwitcherItem == item)
        return;
    m_taskSwitcherItem = item;
    if (item) {
        item->setEnabled(m_active);
        item->setVisible(m_active && item->isVisible());
    }
}

void DesktopEnvironment::setMultitaskViewItem(QQuickItem *item)
{
    if (m_multitaskViewItem == item)
        return;
    m_multitaskViewItem = item;
    if (item) {
        item->setEnabled(m_active);
        item->setVisible(m_active && item->isVisible());
    }
}

void DesktopEnvironment::setWorkspaceSwitcherEnabled(bool enabled)
{
    m_workspaceSwitcherEnabled = enabled;
    if (!enabled)
        destroyWorkspaceSwitcher();
}

void DesktopEnvironment::onWorkspaceModelRemoved()
{
    destroyWorkspaceSwitcher();
}

void DesktopEnvironment::updateWorkspaceSwitcher()
{
    auto *controller = m_workspace ? m_workspace->animationController() : nullptr;
    if (!m_active || !m_workspaceSwitcherEnabled || !controller || !controller->running()) {
        destroyWorkspaceSwitcher();
        return;
    }
    if (m_workspaceSwitcherItem)
        return;
    auto *root = m_runtime->rootSurfaceContainer();
    auto *engine = m_runtime->qmlEngine();
    if (!root || !engine)
        return;
    m_workspaceSwitcherItem = engine->createWorkspaceSwitcher(m_workspace, root);
    if (!m_workspaceSwitcherItem)
        return;
    root->registerRootUiItem(RootUiRole::WorkspaceSwitcher, m_workspaceSwitcherItem, objectName());
    m_workspaceSwitcherItem->setEnabled(m_active);
}

void DesktopEnvironment::destroyWorkspaceSwitcher(bool immediate)
{
    if (auto switcher = std::exchange(m_workspaceSwitcherItem, nullptr)) {
        switcher->setVisible(false);
        switcher->setParentItem(nullptr);
        // Destructor teardown passes immediate=true because it cannot wait for
        // the event loop and must finish before Workspace is destroyed.
        if (immediate)
            delete switcher.data();
        else
            switcher->deleteLater();
    }
}

void DesktopEnvironment::activateWindow(SurfaceWrapper *window, int reason)
{
    if (m_windows->hasObject(window))
        m_runtime->forceActivateSurface(window, static_cast<Qt::FocusReason>(reason));
}

void DesktopEnvironment::updateActivatedWindow()
{
    auto *window = m_runtime->activatedSurface();
    if (!m_windows->hasObject(window))
        window = nullptr;
    if (m_activatedWindow == window)
        return;
    m_activatedWindow = window;
    Q_EMIT activatedWindowChanged();
}

void DesktopEnvironment::closeDockPreview()
{
    if (m_dockPreview)
        QMetaObject::invokeMethod(m_dockPreview, "close");
}

void DesktopEnvironment::showDockPreview(std::vector<SurfaceWrapper *> surfaces, WSurface *target,
                                        QPoint position, ForeignToplevelManagerInterfaceV3::PreviewDirection direction,
                                        ForeignToplevelManagerInterfaceV3::PreviewLayout layout)
{
    auto *window = m_runtime->rootContainer()->getSurface(target);
    if (!m_surfaces->hasObject(window))
        return;
    QMetaObject::invokeMethod(m_dockPreview, "show", QVariant::fromValue(surfaces),
        QVariant::fromValue(window), QVariant::fromValue(position), QVariant::fromValue(direction),
        QVariant::fromValue(layout == ForeignToplevelManagerInterfaceV3::PreviewLayout::list));
}

void DesktopEnvironment::showDockTooltip(WSurface *surface, WSurface *target, QPoint position,
                                        ForeignToplevelManagerInterfaceV3::PreviewDirection direction)
{
    auto *window = m_runtime->rootContainer()->getSurface(target);
    if (!m_surfaces->hasObject(window))
        return;
    QMetaObject::invokeMethod(m_dockPreview, "showTooltip", QVariant::fromValue(surface),
        QVariant::fromValue(window), QVariant::fromValue(position), QVariant::fromValue(direction));
}

void DesktopEnvironment::registerWindow(SurfaceWrapper *window)
{
    m_windows->addObject(window);
}

void DesktopEnvironment::unregisterWindow(SurfaceWrapper *window)
{
    m_windows->removeObject(window);
    m_surfaces->removeObject(window);
    if (m_activatedWindow == window) {
        m_activatedWindow = nullptr;
        Q_EMIT activatedWindowChanged();
    }
}

DesktopSurfaceModel *DesktopEnvironment::surfaces() const { return m_surfaces; }
void DesktopEnvironment::registerSurface(SurfaceWrapper *surface) { m_surfaces->addObject(surface); }

SessionInputChannel *DesktopEnvironment::inputChannel() const { return m_inputChannel; }
void DesktopEnvironment::attachInputChannel(SessionInputChannel *channel)
{
    Q_ASSERT(!m_inputChannel && channel);
    m_inputChannel = channel;
    m_switcher->setInputFilter(channel->filter());
    m_switcher->setShortcutController(channel->shortcuts(), channel->shortcutProtocol());
}
