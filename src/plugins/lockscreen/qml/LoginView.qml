// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
import QtQuick
import Treeland
import LockScreen

// Global login UI container. Unlike Greeter (created once per output), this
// component is a single instance owned by the LockScreen container and
// repositioned to follow the output the cursor is on. It is created when the
// lock screen becomes visible and destroyed when it hides, so the login UI
// does not outlive the lock session.
FocusScope {
    id: root

    property Item greeter
    property bool shutdownMenuActive: false

    palette.windowText: Qt.rgba(1.0, 1.0, 1.0, 1.0)

    signal animationPlayed
    signal animationPlayFinished

    LockView {
        id: lockView
        anchors.fill: parent
        enabled: !root.shutdownMenuActive || GreeterProxy.isLocked
        onAnimationPlayFinished: function () {
            if (lockView.state === LoginAnimation.Hide) {
                root.animationPlayFinished()
            }
        }
    }

    Loader {
        id: shutdownViewLoader
        anchors.fill: parent
        active: root.shutdownMenuActive
        opacity: root.greeter ? root.greeter.fadeOpacity : 0
        enabled: GreeterProxy.showShutdownView
        sourceComponent: shutdownViewComponent
    }

    Component {
        id: shutdownViewComponent
        ShutdownView {
            id: shutdownView
            anchors.fill: parent
            onSwitchUser: {
                root.switchUser()
            }
        }
    }

    /*****************************/
    /* Functions and Connections */
    /*****************************/

    function switchUser() {
        GreeterProxy.lock()
        lockView.showUserView()
    }

    Connections {
        target: GreeterProxy

        function onLockChanged(isLocked) {
            if (!isLocked)
                root.animationPlayed()
        }

        function onShowShutdownViewChanged(show) {
            if (!show && !GreeterProxy.isLocked && !GreeterProxy.preparingForSleep) {
                // Restore the normal mode promptly, but do not hide the lock
                // screen container here: the Greeter background still needs to
                // fade out. LockScreen hides the container when that fade ends.
                root.animationPlayed()
            }
        }

        function onPreparingForSleepChanged() {
            if (GreeterProxy.preparingForSleep)
                GreeterProxy.showShutdownView = false
        }

        function onSwitchUser() {
            root.switchUser()
        }
    }
}
