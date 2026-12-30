// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "sessionswitcher.h"
#include "modules/shortcut/shortcutrunner.h"
#include "desktop/desktopenvironment.h"
#include "core/qmlengine.h"
#include "core/waylandserver.h"
#include "core/rootsurfacecontainer.h"
#include "workspace/workspace.h"

#include <woutputrenderwindow.h>

SessionSwitcher::SessionSwitcher(Workspace *workspace, QmlEngine *engine, WaylandServer *runtime,
                                 DesktopEnvironment *desktop)
    : QObject(desktop)
    , m_workspace(workspace)
    , m_engine(engine)
    , m_runtime(runtime)
    , m_desktop(desktop)
{
}

SessionSwitcher::~SessionSwitcher()
{
    teardownTaskSwitcher(/*immediate=*/true, /*restoreMode=*/false);
}

void SessionSwitcher::teardown()
{
    teardownTaskSwitcher(/*immediate=*/true, /*restoreMode=*/false);
}

void SessionSwitcher::setShortcutController(ShortcutController *controller, ShortcutManagerV3 *protocol)
{
    Q_ASSERT(!m_shortcuts);
    m_shortcuts = new ShortcutRunner(m_workspace, this, controller, m_desktop->multitaskView(),
                                    m_runtime, m_inputFilter, protocol);
    if (m_running)
        m_shortcuts->start();
}

QQuickItem *SessionSwitcher::taskSwitcher() const
{
    return m_taskSwitcher;
}

QQuickItem *SessionSwitcher::ensureTaskSwitcher(Output *output)
{
    if (!m_taskSwitcher) {
        m_taskSwitcher = m_engine->createTaskSwitcher(
            output, m_runtime->rootSurfaceContainer(), m_desktop);
        m_runtime->rootSurfaceContainer()->registerRootUiItem(
            RootUiRole::TaskSwitcher,
            m_taskSwitcher,
            m_desktop ? m_desktop->objectName() : QString());
        m_desktop->setTaskSwitcherItem(m_taskSwitcher);
        connect(m_taskSwitcher, SIGNAL(switchOnChanged()), this, SLOT(close()));
        connect(m_taskSwitcher, SIGNAL(exiting()), this, SLOT(onTaskSwitcherExiting()));
    }
    return m_taskSwitcher;
}

void SessionSwitcher::onTaskSwitcherExiting()
{
    if (m_runtime->currentMode() == WaylandServer::CurrentMode::WindowSwitch)
        m_runtime->setCurrentMode(WaylandServer::CurrentMode::Normal);
}

void SessionSwitcher::close()
{
    teardownTaskSwitcher(/*immediate=*/false, /*restoreMode=*/true);
}

void SessionSwitcher::teardownTaskSwitcher(bool immediate, bool restoreMode)
{
    if (!m_taskSwitcher)
        return;

    auto switcher = std::exchange(m_taskSwitcher, nullptr);
    disconnect(switcher, nullptr, this, nullptr);
    QMetaObject::invokeMethod(switcher, "cancelExitAnimation");
    QMetaObject::invokeMethod(switcher, "clearAppFilter");
    switcher->setVisible(false);
    switcher->setParentItem(nullptr);
    if (m_desktop)
        m_desktop->setTaskSwitcherItem(nullptr);
    if (immediate)
        delete switcher.data();
    else
        switcher->deleteLater();
    if (restoreMode && m_runtime
        && m_runtime->currentMode() == WaylandServer::CurrentMode::WindowSwitch) {
        m_runtime->setCurrentMode(WaylandServer::CurrentMode::Normal);
    }
}

void SessionSwitcher::deactivate()
{
    m_running = false;
    if (m_shortcuts)
        m_shortcuts->stop();

    close();
}

void SessionSwitcher::activate()
{
    m_running = true;
    if (m_shortcuts)
        m_shortcuts->start();
}

void SessionSwitcher::setInputFilter(CompositorInputFilter *filter)
{
    Q_ASSERT(!m_shortcuts && !m_inputFilter);
    m_inputFilter = filter;
}
