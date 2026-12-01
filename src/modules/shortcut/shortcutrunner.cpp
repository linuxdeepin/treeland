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
#include "output/output.h"
#include "shortcutcontroller.h"
#include "shortcutmanager.h"
#include "treelandconfig.hpp"
#include "treelanduserconfig.hpp"
#include "workspace/workspace.h"
#include "workspaceanimationcontroller.h"
#include "woutputrenderwindow.h"
#include <wcursor.h>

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
}

void ShortcutRunner::start()
{
    connect(m_controller, &ShortcutController::actionTriggered, this, &ShortcutRunner::onActionTrigger, Qt::UniqueConnection);
    connect(m_controller, &ShortcutController::actionProgress, this, &ShortcutRunner::onActionProgress, Qt::UniqueConnection);
    connect(m_controller, &ShortcutController::actionFinished, this, &ShortcutRunner::onActionFinish, Qt::UniqueConnection);
    connect(m_inputFilter, &CompositorInputFilter::modifierKeyReleased,
            this, &ShortcutRunner::onModifierReleased, Qt::UniqueConnection);
}

void ShortcutRunner::stop()
{
    disconnect(m_controller, nullptr, this, nullptr);
    disconnect(m_inputFilter, &CompositorInputFilter::modifierKeyReleased,
               this, &ShortcutRunner::onModifierReleased);
    resetQuickSwitch();
    m_slideEnable = false;
    m_taskSwitchOutput = nullptr;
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

    Q_UNUSED(name);
    switch (action) {
    case ShortcutAction::PrevWorkspace:
        updateWorkspaceSwipe(-progress);
        break;
    case ShortcutAction::NextWorkspace:
        updateWorkspaceSwipe(progress);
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
    if (!m_workspace->isEnabled())
        return;

    Q_UNUSED(name);
    switch (action) {
    case ShortcutAction::PrevWorkspace:
    case ShortcutAction::NextWorkspace:
        finishWorkspaceSwipe();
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

void ShortcutRunner::updateWorkspaceSwipe(qreal cb)
{
    if (qFuzzyCompare(cb, m_desktopOffset))
        return;

    Q_ASSERT(m_workspace);

    WorkspaceAnimationController *controller = m_workspace->animationController();
    Q_ASSERT(controller);

    m_desktopOffset = cb;

    if (!m_slideEnable) {
        m_slideEnable = true;
        m_fromId = m_workspace->currentIndex();
        controller->slideNormal(m_fromId);
        m_workspace->createSwitcher();
        controller->setRunning(true);
    }

    controller->startGestureSlide(
        cb,
        isWorkspaceBounce(cb, m_workspace->currentIndex(), m_workspace->count()));
}

void ShortcutRunner::finishWorkspaceSwipe()
{
    if (!m_slideEnable)
        return;
    m_slideEnable = false;
    int currentIdx = m_workspace->currentIndex();
    int wsCount = m_workspace->count();

    // determine target based on offset threshold, but never cross boundary
    m_toId = currentIdx;
    if (m_desktopOffset > 0.3) {
        if (!isWorkspaceBounce(m_desktopOffset, currentIdx, wsCount))
            m_toId = currentIdx + 1;
    } else if (m_desktopOffset <= -0.3) {
        if (!isWorkspaceBounce(m_desktopOffset, currentIdx, wsCount))
            m_toId = currentIdx - 1;
    }

    // final safety bounds check
    m_toId = qBound(0, m_toId, wsCount - 1);

    auto controller = m_workspace->animationController();
    controller->slideRunning(m_toId);
    controller->startSlideAnimation();
    m_workspace->switchTo(m_toId, false);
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
        ensureTaskSwitcher();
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

    // Only the windows of the screen that triggered the switch take part in it.
    const bool onlyCurrentOutput = m_workspace->config()->taskSwitchOnlyCurrentOutput();
    Output *output = onlyCurrentOutput ? taskSwitchOutput() : nullptr;

    if (auto *current = m_workspace->current()) {
        if (auto *next = current->findNextActivedSurface(output))
            m_runtime->forceActivateSurface(next, Qt::TabFocusReason);
    }
}

void ShortcutRunner::taskswitchAction(ShortcutAction action, bool isRepeat)
{
    const auto mode = m_runtime->currentMode();
    if (mode != WaylandServer::CurrentMode::Normal && mode != WaylandServer::CurrentMode::WindowSwitch)
        return;

    // A new switch cycle picks its screen once; the repeats, the quick-switch timeout and
    // the same-application switching keep acting on it when the pointer moves meanwhile.
    if (mode == WaylandServer::CurrentMode::Normal && !m_quickSwitchPending)
        m_taskSwitchOutput = nullptr;

    if (mode == WaylandServer::CurrentMode::Normal && !m_quickSwitchPending) {
        if (isRepeat)
            return;
        if (action == ShortcutAction::TaskSwitchNext) {
            m_quickSwitchPending = true;
            m_quickSwitchTimer->start(m_runtime->globalConfig()->quickSwitchTimeout());
            return;
        }
    }

    if (isRepeat && ++m_taskAltCount < 3)
        return;
    m_taskAltCount = 0;

    if (m_quickSwitchPending) {
        resetQuickSwitch();
        stepTaskSwitcher(false, false);
    }

    const bool isSameApp = (action == ShortcutAction::TaskSwitchSameAppNext
                            || action == ShortcutAction::TaskSwitchSameAppPrev);
    const bool isPrev = (action == ShortcutAction::TaskSwitchPrev
                         || action == ShortcutAction::TaskSwitchSameAppPrev);
    stepTaskSwitcher(isSameApp, isPrev);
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

Output *ShortcutRunner::defaultSwitchOutput() const
{
    auto *root = m_runtime->rootSurfaceContainer();
    if (auto *output = root->cursorOutput())
        return output;
    return root->primaryOutput();
}

Output *ShortcutRunner::taskSwitchOutput()
{
    if (!m_taskSwitchOutput) {
        auto *root = m_runtime->rootSurfaceContainer();
        // The screen of the cursor of the seat whose device triggered the switch.
        if (auto *seat = m_inputFilter->currentEventSeat()) {
            if (auto *cursor = seat->cursor())
                m_taskSwitchOutput = root->outputAt(cursor->position());
        }
        if (!m_taskSwitchOutput)
            m_taskSwitchOutput = defaultSwitchOutput();
    }
    return m_taskSwitchOutput;
}

void ShortcutRunner::ensureTaskSwitcher()
{
    const bool onlyCurrentOutput = m_workspace->config()->taskSwitchOnlyCurrentOutput();
    auto *output = onlyCurrentOutput ? taskSwitchOutput() : defaultSwitchOutput();
    m_workspace->currentFilter()->setFilterOutput(onlyCurrentOutput ? output : nullptr);
    m_switcher->ensureTaskSwitcher(output);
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
