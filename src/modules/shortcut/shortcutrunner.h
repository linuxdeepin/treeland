// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <optional>
#include <qcoreevent.h>
#include "shortcutcontroller.h"

class Workspace;
class SessionSwitcher;
class SessionMultitaskView;
class WaylandServer;
class CompositorInputFilter;
class ShortcutManagerV3;
class SurfaceWrapper;

class ShortcutRunner : public QObject
{
    Q_OBJECT
public:
    ShortcutRunner(Workspace *workspace, SessionSwitcher *switcher, ShortcutController *controller,
                   SessionMultitaskView *multitaskView, WaylandServer *runtime,
                   CompositorInputFilter *inputFilter, ShortcutManagerV3 *protocol);
    void start();
    void stop();

public Q_SLOTS:
    void onActionTrigger(ShortcutAction action, const QString &name, bool isGesture, ShortcutController::KeyFlags keyFlags = {});
    void onActionProgress(ShortcutAction action, qreal progress, const QString &name);
    void onActionFinish(ShortcutAction action, const QString &name, bool isTriggered);

private Q_SLOTS:
    void onModifierReleased(QKeyEvent *event);
    void onQuickSwitchTimeout();

private:
    void taskswitchAction(ShortcutAction action, bool isRepeat);
    void resetQuickSwitch();
    void stepTaskSwitcher(bool isSameApp, bool isPrev);
    void performQuickSwitch();
    void updateMaximizeSwipe(ShortcutAction action, const QString &name, qreal progress);
    void finishMaximizeSwipe(ShortcutAction action, const QString &name, bool triggered);
    void invalidateMaximizeSwipe();
    void resetMaximizeSwipe();

    struct MaximizeSwipe {
        QString name;
        QPointer<SurfaceWrapper> surface;
        bool preview = false;
        qreal progress = 0;
    };
    std::optional<MaximizeSwipe> m_maximizeSwipe;

    Workspace *const m_workspace;
    SessionSwitcher *const m_switcher;
    SessionMultitaskView *const m_multitaskView;
    WaylandServer *const m_runtime;
    CompositorInputFilter *const m_inputFilter;
    ShortcutController *const m_controller;
    ShortcutManagerV3 *const m_protocol;

    QTimer *m_quickSwitchTimer = nullptr;
    ShortcutAction m_currentAction;
    bool m_quickSwitchPending = false;
    quint32 m_taskAltCount = 0;
};
