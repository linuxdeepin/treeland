// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import Treeland
import LockScreen
import org.deepin.dtk 1.0 as D
import QtQuick.Controls
import QtQuick.Layouts

FocusScope {
    id: root
    property alias modelChildren: objModel.children

    implicitWidth: layout.width
    implicitHeight: layout.height

    // A hidden or disabled button cannot take the focus (visible already covers
    // hidden ancestors), so fall back to the first button that can: the arrow
    // keys need a starting point. When nothing can, nothing is focused.
    function focusItem(item) {
        if (item.visible && item.enabled) {
            item.forceActiveFocus()
        } else {
            const items = navigableItems()
            if (items.length > 0)
                items[0].forceActiveFocus()
        }
    }

    function focusPowerOff() {
        focusItem(powerOffBtn)
    }

    // Focus the power button the shutdown-menu focus target names. The session
    // buttons (lock / logout) belong to the caller's scope, so the caller
    // handles those and every target that does not resolve here.
    function focusPowerButton(focus) {
        switch (focus) {
        case WaylandServer.ShutdownMenuFocus.PowerOff:  focusItem(powerOffBtn);  return true
        case WaylandServer.ShutdownMenuFocus.Reboot:    focusItem(rebootBtn);    return true
        case WaylandServer.ShutdownMenuFocus.Suspend:   focusItem(suspendBtn);   return true
        case WaylandServer.ShutdownMenuFocus.Hibernate: focusItem(hibernateBtn); return true
        }
        return false
    }

    // The focus chain is the row's buttons in visual order: the power buttons
    // declared here, plus the session buttons (lock / switch user / logout) the
    // view injects through modelChildren. It is the ObjectModel's own children
    // array, hence already in the order the Repeater lays out. A hidden or
    // disabled button steps aside (a disabled button hides itself).
    function navigableItems() {
        return modelChildren.filter(item => item.visible && item.enabled)
    }

    function moveFocus(step) {
        const items = navigableItems()
        if (items.length === 0)
            return
        let index = -1
        for (let i = 0; i < items.length; ++i) {
            if (items[i].activeFocus) {
                index = i
                break
            }
        }
        const next = index < 0 ? (step > 0 ? 0 : items.length - 1)
                               : (index + step + items.length) % items.length
        items[next].forceActiveFocus()
    }

    // The buttons handle neither the arrow keys nor Tab themselves, so the
    // scope moves the focus relative to the current item, wrapping at both ends.
    // Tab is a focus-traversal key: it only reaches the focused button and the
    // window handles it before any ancestor, so the buttons forward it here
    // (Keys.forwardTo) — otherwise Qt would tab out of the row.
    Keys.onLeftPressed: function(event) {
        moveFocus(-1)
        event.accepted = true
    }
    Keys.onRightPressed: function(event) {
        moveFocus(1)
        event.accepted = true
    }
    Keys.onTabPressed: function(event) {
        moveFocus(1)
        event.accepted = true
    }
    Keys.onBacktabPressed: function(event) {
        moveFocus(-1)
        event.accepted = true
    }

    RowLayout {
        id: layout
        spacing: 100
        anchors.centerIn: parent

        // The row is laid out in logical pixels, so a scaled output gives it
        // less room than the design size needs: 200% on a 1920-wide screen
        // leaves 960 logical pixels for a row of 1100. Scale the row down as a
        // whole when it does not fit, and keep the design size when it does.
        readonly property real sideMargin: 24
        scale: Math.min(1, (root.width - 2 * sideMargin) / implicitWidth)
        Repeater {
            model: ObjectModel {
                id: objModel

                ShutdownButton {
                    id: powerOffBtn
                    available: GreeterProxy.canPowerOff
                    Keys.forwardTo: [root]
                    text: qsTr("Shut Down")
                    icon.name: "login_shutdown"
                    onClicked: GreeterProxy.powerOff()
                }

                ShutdownButton {
                    id: rebootBtn
                    available: GreeterProxy.canReboot
                    Keys.forwardTo: [root]
                    text: qsTr("Reboot")
                    icon.name: "login_reboot"
                    onClicked: GreeterProxy.reboot()
                }

                ShutdownButton {
                    id: suspendBtn
                    available: GreeterProxy.canSuspend
                    Keys.forwardTo: [root]
                    text: qsTr("Suspend")
                    icon.name: "login_suspend"
                    onClicked: {
                        GreeterProxy.suspend()
                    }
                }

                ShutdownButton {
                    id: hibernateBtn
                    available: GreeterProxy.canHibernate
                    Keys.forwardTo: [root]
                    text: qsTr("Hibernate")
                    icon.name: "login_hibernate"
                    onClicked: {
                        GreeterProxy.hibernate()
                    }
                }
            }
        }
    }
}
