// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "shortcutrunner.h"
#include "input/compositorinputfilter.h"
#include "session/sessionswitcher.h"
#include "session/sessionmultitaskview.h"

#include "common/shellaction.h"
#include "core/qmlengine.h"
#include "core/rootsurfacecontainer.h"
#include "interfaces/multitaskviewinterface.h"
#include "core/waylandserver.h"
#include "shortcutcontroller.h"
#include "shortcutmanager.h"
#include "surface/surfacewrapper.h"
#include "treelandconfig.hpp"
#include "workspace/workspace.h"
#include "woutputrenderwindow.h"

#include <optional>

// Maps the shortcut-manager action enum (ShortcutAction) onto the shared
// ShellAction vocabulary. Notify and the task-switch stepping actions are
// producer-local and return std::nullopt.
static std::optional<ShellAction> mapShortcutAction(ShortcutAction action)
{
    switch (action) {
    case ShortcutAction::Workspace1:
        return ShellAction::SwitchWorkspace1;
    case ShortcutAction::Workspace2:
        return ShellAction::SwitchWorkspace2;
    case ShortcutAction::Workspace3:
        return ShellAction::SwitchWorkspace3;
    case ShortcutAction::Workspace4:
        return ShellAction::SwitchWorkspace4;
    case ShortcutAction::Workspace5:
        return ShellAction::SwitchWorkspace5;
    case ShortcutAction::Workspace6:
        return ShellAction::SwitchWorkspace6;
    case ShortcutAction::Workspace7:
        return ShellAction::SwitchWorkspace7;
    case ShortcutAction::Workspace8:
        return ShellAction::SwitchWorkspace8;
    case ShortcutAction::Workspace9:
        return ShellAction::SwitchWorkspace9;
    case ShortcutAction::Workspace10:
        return ShellAction::SwitchWorkspace10;
    case ShortcutAction::Workspace11:
        return ShellAction::SwitchWorkspace11;
    case ShortcutAction::Workspace12:
        return ShellAction::SwitchWorkspace12;
    case ShortcutAction::PrevWorkspace:
        return ShellAction::PreviousWorkspace;
    case ShortcutAction::NextWorkspace:
        return ShellAction::NextWorkspace;
    case ShortcutAction::ShowDesktop:
        return ShellAction::ToggleShowDesktop;
    case ShortcutAction::OpenMultiTaskView:
        return ShellAction::OpenMultitaskView;
    case ShortcutAction::CloseMultiTaskView:
        return ShellAction::CloseMultitaskView;
    case ShortcutAction::ToggleMultitaskView:
        return ShellAction::ToggleMultitaskView;
    case ShortcutAction::ToggleFpsDisplay:
        return ShellAction::ToggleFpsDisplay;
    case ShortcutAction::Lockscreen:
        return ShellAction::LockScreen;
    case ShortcutAction::ShutdownMenu:
        return ShellAction::ShowShutdownMenu;
    case ShortcutAction::Maximize:
        return ShellAction::Maximize;
    case ShortcutAction::CancelMaximize:
        return ShellAction::CancelMaximize;
    case ShortcutAction::Minimize:
        return ShellAction::Minimize;
    case ShortcutAction::MoveWindow:
        return ShellAction::MoveWindow;
    case ShortcutAction::CloseWindow:
        return ShellAction::CloseWindow;
    case ShortcutAction::ShowWindowMenu:
        return ShellAction::ShowWindowMenu;
    case ShortcutAction::TileLeft:
        return ShellAction::TileLeft;
    case ShortcutAction::TileRight:
        return ShellAction::TileRight;
    case ShortcutAction::TileTopLeft:
        return ShellAction::TileTopLeft;
    case ShortcutAction::TileTopRight:
        return ShellAction::TileTopRight;
    case ShortcutAction::TileBottomLeft:
        return ShellAction::TileBottomLeft;
    case ShortcutAction::TileBottomRight:
        return ShellAction::TileBottomRight;
    case ShortcutAction::ZoomIn:
        return ShellAction::ZoomIn;
    case ShortcutAction::ZoomOut:
        return ShellAction::ZoomOut;
    case ShortcutAction::ZoomReset:
        return ShellAction::ZoomReset;
    case ShortcutAction::MoveWindowToPrevWorkspace:
        return ShellAction::MoveWindowToPrevWorkspace;
    case ShortcutAction::MoveWindowToNextWorkspace:
        return ShellAction::MoveWindowToNextWorkspace;
    // Intentionally unsupported for now: producer-local notify, task-switch
    // stepping, and actions whose execution plumbing has not landed yet.
    // Kept as explicit cases so -Wswitch fires when the enum gains a member.
    case ShortcutAction::Notify:
    case ShortcutAction::ResizeWindow:
    case ShortcutAction::TileTop:
    case ShortcutAction::TileBottom:
    case ShortcutAction::TaskSwitchNext:
    case ShortcutAction::TaskSwitchPrev:
    case ShortcutAction::TaskSwitchSameAppNext:
    case ShortcutAction::TaskSwitchSameAppPrev:
        return std::nullopt;
    }
    return std::nullopt;
}

ShortcutRunner::ShortcutRunner(Workspace *workspace, SessionSwitcher *switcher,
                               ShortcutController *controller, SessionMultitaskView *multitaskView,
                               WaylandServer *runtime,
                               CompositorInputFilter *inputFilter, ShortcutManagerV3 *protocol)
    : QObject(switcher)
    , m_workspace(workspace)
    , m_switcher(switcher)
    , m_multitaskView(multitaskView)
    , m_runtime(runtime)
    , m_inputFilter(inputFilter)
    , m_controller(controller)
    , m_protocol(protocol)
{
    m_quickSwitchTimer = new QTimer(this);
    m_quickSwitchTimer->setSingleShot(true);
    connect(m_quickSwitchTimer, &QTimer::timeout, this, &ShortcutRunner::onQuickSwitchTimeout);
    connect(m_runtime, &WaylandServer::activatedSurfaceChanged, this, &ShortcutRunner::invalidateMaximizeSwipe);
    connect(m_runtime, &WaylandServer::currentModeChanged, this, &ShortcutRunner::invalidateMaximizeSwipe);
}

void ShortcutRunner::start()
{
    connect(m_controller, &ShortcutController::actionTriggered, this, &ShortcutRunner::onActionTrigger, Qt::UniqueConnection);
    connect(m_controller, &ShortcutController::actionProgress, this, &ShortcutRunner::onActionProgress, Qt::UniqueConnection);
    connect(m_controller, &ShortcutController::actionFinished, this, &ShortcutRunner::onActionFinish, Qt::UniqueConnection);
    connect(m_controller, &ShortcutController::swipeInterrupted, this, &ShortcutRunner::resetMaximizeSwipe, Qt::UniqueConnection);
    connect(m_controller, &ShortcutController::shortcutUnregistered, this, [this](const QString &name) {
        if (m_maximizeSwipe && m_maximizeSwipe->name == name)
            resetMaximizeSwipe();
    });
    connect(m_inputFilter, &CompositorInputFilter::modifierKeyReleased,
            this, &ShortcutRunner::onModifierReleased, Qt::UniqueConnection);
}

void ShortcutRunner::stop()
{
    disconnect(m_controller, nullptr, this, nullptr);
    disconnect(m_inputFilter, &CompositorInputFilter::modifierKeyReleased,
               this, &ShortcutRunner::onModifierReleased);
    resetQuickSwitch();
    resetMaximizeSwipe();
    m_workspace->finishSwipe();
}

void ShortcutRunner::onActionTrigger(ShortcutAction action, const QString &name, bool isGesture, ShortcutController::KeyFlags keyFlags)
{
    if (!m_workspace->isEnabled())
        return;

    Q_UNUSED(isGesture)
    auto *server = m_runtime;

    if (server->currentMode() == WaylandServer::CurrentMode::LockScreen) {
        return;
    }

    m_currentAction = action;

    if (const auto shellAction = mapShortcutAction(action)) {
        ShellActionExecutor::execute(*shellAction);
        return;
    }

    switch (action) {
    case ShortcutAction::Notify:
        m_protocol->sendActivated(name, keyFlags);
        break;
    case ShortcutAction::TaskSwitchNext:
    case ShortcutAction::TaskSwitchPrev:
    case ShortcutAction::TaskSwitchSameAppNext:
    case ShortcutAction::TaskSwitchSameAppPrev:
        taskswitchAction(action, keyFlags.testFlag(ShortcutController::Repeat));
        break;
    default:
        break;
    }
}

void ShortcutRunner::onActionProgress(ShortcutAction action, qreal progress, const QString &name)
{
    if (!m_workspace->isEnabled())
        return;

    switch (action) {
    case ShortcutAction::Maximize:
    case ShortcutAction::CancelMaximize:
        updateMaximizeSwipe(action, name, progress);
        break;
    case ShortcutAction::PrevWorkspace:
        m_workspace->updateSwipe(-progress);
        break;
    case ShortcutAction::NextWorkspace:
        m_workspace->updateSwipe(progress);
        break;
    case ShortcutAction::OpenMultiTaskView:
    {
        auto server = m_runtime;
        if (!m_multitaskView || !server->isNormalOrMultitaskview())
            break;
        if (server->currentMode() == WaylandServer::CurrentMode::Normal
            && qFuzzyIsNull(m_multitaskView->partialFactor())) {
            m_multitaskView->toggleMultitaskView(IMultitaskView::ActiveReason::Gesture);
        }
        if (server->currentMode() == WaylandServer::CurrentMode::Multitaskview) {
            break;
        }
        m_multitaskView->updatePartialFactor(progress);
        break;
    }
    case ShortcutAction::CloseMultiTaskView:
    {
        auto server = m_runtime;
        if (!m_multitaskView || !server->isNormalOrMultitaskview())
            break;
        if (server->currentMode() != WaylandServer::CurrentMode::Multitaskview) {
            break;
        }
        m_multitaskView->updatePartialFactor(1 - progress);
        break;
    }
    default:
        break;
    }
}

void ShortcutRunner::onActionFinish(ShortcutAction action, const QString &name, bool isTriggered)
{
    if (action == ShortcutAction::Maximize || action == ShortcutAction::CancelMaximize) {
        finishMaximizeSwipe(action, name, isTriggered);
        return;
    }
    if (!m_workspace->isEnabled())
        return;

    switch (action) {
    case ShortcutAction::PrevWorkspace:
    case ShortcutAction::NextWorkspace:
        m_workspace->finishSwipe();
        break;
    case ShortcutAction::OpenMultiTaskView:
    {
        auto server = m_runtime;
        if (!m_multitaskView || !server->isNormalOrMultitaskview())
            break;
        const bool triggered = m_multitaskView->partialFactor() > 0.5;
        m_multitaskView->setStatus(triggered ? IMultitaskView::Active
                                       : IMultitaskView::Exited);
        m_multitaskView->toggleMultitaskView(IMultitaskView::ActiveReason::Gesture);
        m_multitaskView->commitGesture(triggered);
        break;
    }
    case ShortcutAction::CloseMultiTaskView:
    {
        auto server = m_runtime;
        if (!m_multitaskView || !server->isNormalOrMultitaskview())
            break;
        const bool triggered = (1.0 - m_multitaskView->partialFactor()) > 0.5;
        if (qFuzzyCompare(m_multitaskView->partialFactor(), 0.0)
            && server->currentMode() != WaylandServer::CurrentMode::Multitaskview)
            break;
        m_multitaskView->setStatus(triggered ? IMultitaskView::Exited
                                       : IMultitaskView::Active);
        m_multitaskView->toggleMultitaskView(IMultitaskView::ActiveReason::Gesture);
        m_multitaskView->commitGesture(!triggered);
        break;
    }
    default:
        if (isTriggered) {
            onActionTrigger(action, name, true, ShortcutController::KeyFlag::None);
        }
        break;
    }
}

void ShortcutRunner::updateMaximizeSwipe(ShortcutAction action, const QString &name, qreal progress)
{
    if (m_runtime->currentMode() != WaylandServer::CurrentMode::Normal)
        return;

    if (!m_maximizeSwipe) {
        auto *surface = m_runtime->activatedSurface();
        auto &swipe = m_maximizeSwipe.emplace();
        swipe.name = name;
        if (!surface || m_runtime->rootSurfaceContainer()->isInMoveResize())
            return;
        swipe.surface = surface;
        swipe.preview = surface->beginMaximizeSwipe(action == ShortcutAction::Maximize);
    }

    auto &swipe = *m_maximizeSwipe;
    if (swipe.name != name || !swipe.surface || !swipe.preview)
        return;
    swipe.progress = progress;
    swipe.surface->updateMaximizeSwipe(progress);
}

void ShortcutRunner::finishMaximizeSwipe(ShortcutAction action, const QString &name, bool triggered)
{
    if (!m_maximizeSwipe || m_maximizeSwipe->name != name)
        return;

    const auto swipe = *m_maximizeSwipe;
    m_maximizeSwipe.reset();
    if (!swipe.surface)
        return;
    if (!m_workspace->isEnabled() || m_runtime->currentMode() != WaylandServer::CurrentMode::Normal
        || swipe.surface != m_runtime->activatedSurface() || m_runtime->rootSurfaceContainer()->isInMoveResize()) {
        swipe.surface->cancelMaximizeSwipe();
        return;
    }

    if (swipe.preview)
        swipe.surface->finishMaximizeSwipe(swipe.progress > 0.5);
    else if (triggered)
        onActionTrigger(action, name, true);
}

void ShortcutRunner::invalidateMaximizeSwipe()
{
    if (!m_maximizeSwipe || !m_maximizeSwipe->surface)
        return;
    m_maximizeSwipe->surface->cancelMaximizeSwipe();
    m_maximizeSwipe->surface.clear();
}

void ShortcutRunner::resetMaximizeSwipe()
{
    invalidateMaximizeSwipe();
    m_maximizeSwipe.reset();
}

void ShortcutRunner::resetQuickSwitch()
{
    m_quickSwitchTimer->stop();
    m_quickSwitchPending = false;
    m_taskAltCount = 0;
}

void ShortcutRunner::stepTaskSwitcher(bool isSameApp, bool isPrev)
{
    if (m_runtime->currentMode() == WaylandServer::CurrentMode::Normal && m_switcher->taskSwitcher())
        m_switcher->close();

    if (!m_switcher->taskSwitcher()) {
        auto *output = m_runtime->rootSurfaceContainer()->cursorOutput();
        if (!output)
            output = m_runtime->rootSurfaceContainer()->primaryOutput();
        m_switcher->ensureTaskSwitcher(output);
        m_runtime->restoreFromShowDesktop();
    }

    m_runtime->setCurrentMode(WaylandServer::CurrentMode::WindowSwitch);
    QMetaObject::invokeMethod(m_switcher->taskSwitcher(),
                              isPrev ? "previous" : "next",
                              Q_ARG(QVariant, isSameApp));
}

void ShortcutRunner::performQuickSwitch()
{
    if (m_switcher->taskSwitcher())
        m_switcher->close();

    if (auto *current = m_workspace->current()) {
        if (auto *next = current->findNextActivedSurface())
            m_runtime->forceActivateSurface(next, Qt::TabFocusReason);
    }
}

void ShortcutRunner::taskswitchAction(ShortcutAction action, bool isRepeat)
{
    const auto mode = m_runtime->currentMode();
    const bool isMultitaskView = mode == WaylandServer::CurrentMode::Multitaskview;
    const bool isSameAppSwitch = action == ShortcutAction::TaskSwitchSameAppNext
        || action == ShortcutAction::TaskSwitchSameAppPrev;
    const bool isPrev = action == ShortcutAction::TaskSwitchPrev
        || action == ShortcutAction::TaskSwitchSameAppPrev;

    if (mode != WaylandServer::CurrentMode::Normal
        && mode != WaylandServer::CurrentMode::WindowSwitch
        && !isMultitaskView)
        return;

    // The registered shortcut is consumed here, so the multitask view never
    // sees the key press; move its selection for the same-app actions.
    if (isMultitaskView && (!m_multitaskView || !isSameAppSwitch))
        return;

    if (mode == WaylandServer::CurrentMode::Normal && !m_quickSwitchPending) {
        if (isRepeat)
            return;
        if (action == ShortcutAction::TaskSwitchNext) {
            m_quickSwitchPending = true;
            m_quickSwitchTimer->start(m_runtime->globalConfig()->quickSwitchTimeout());
            return;
        }
    }

    // One throttle for both modes, so holding the key does not cycle past the
    // windows on every auto-repeat.
    if (isRepeat && ++m_taskAltCount < 3)
        return;
    m_taskAltCount = 0;

    if (isMultitaskView) {
        m_multitaskView->switchSameApp(isPrev);
        return;
    }

    if (m_quickSwitchPending) {
        resetQuickSwitch();
        stepTaskSwitcher(false, false);
    }

    stepTaskSwitcher(isSameAppSwitch, isPrev);
}

void ShortcutRunner::onQuickSwitchTimeout()
{
    if (!m_quickSwitchPending || m_runtime->currentMode() != WaylandServer::CurrentMode::Normal) {
        resetQuickSwitch();
        return;
    }

    resetQuickSwitch();
    stepTaskSwitcher(false, false);
}

void ShortcutRunner::onModifierReleased(QKeyEvent *event)
{
    auto *server = m_runtime;

    const QList<ShortcutAction> taskSwitchActions = {
        ShortcutAction::TaskSwitchNext,
        ShortcutAction::TaskSwitchPrev,
        ShortcutAction::TaskSwitchSameAppNext,
        ShortcutAction::TaskSwitchSameAppPrev,
    };

    if (taskSwitchActions.contains(m_currentAction)) {
        auto *controller = m_controller;
        const auto currentModifiers = controller->modifierForAction(m_currentAction);

        constexpr auto supportedModifiers =
            Qt::AltModifier | Qt::MetaModifier | Qt::ControlModifier | Qt::ShiftModifier;

        auto keyCombination = QKeyCombination(Qt::NoModifier,static_cast<Qt::Key>(event->key()));
        const auto releasedModifier = ShortcutController::normalizeKeyCombination(keyCombination).keyboardModifiers() & supportedModifiers;

        if (!(currentModifiers & releasedModifier))
            return;

        auto remainingModifiers = event->modifiers() & supportedModifiers;
        remainingModifiers &= ~releasedModifier;

        const bool hasActiveTaskSwitchModifiers =
            std::any_of(taskSwitchActions.cbegin(), taskSwitchActions.cend(), [
                controller,
                currentModifiers,
                remainingModifiers](auto action) {
            const auto modifiers = controller->modifierForAction(action);
            if (modifiers == Qt::NoModifier)
                return false;
            if ((modifiers & currentModifiers) != modifiers)
                return false;
            return (remainingModifiers & modifiers) == modifiers;
        });
        if (hasActiveTaskSwitchModifiers)
            return;

        if (m_quickSwitchPending && server->currentMode() == WaylandServer::CurrentMode::Normal) {
            resetQuickSwitch();
            performQuickSwitch();
            return;
        }

        if (server->currentMode() == WaylandServer::CurrentMode::WindowSwitch && m_switcher->taskSwitcher()) {
            server->setCurrentMode(WaylandServer::CurrentMode::Normal);
            resetQuickSwitch();
            QMetaObject::invokeMethod(m_switcher->taskSwitcher(), "exit");
        }
    }
}
