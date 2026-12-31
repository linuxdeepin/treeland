// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Treeland
import org.deepin.dtk 1.0 as D

FocusScope {
    id: root
    visible: false
    property int state: LoginAnimation.Show
    readonly property bool powerVisible: controlAction.powerVisible
    signal animationPlayFinished()

    // A VT switch can lock the session before its outputs return. Wait for
    // the anchors to settle before the animators capture their destinations.
    readonly property bool readyToShow: GreeterProxy.isLocked && width > 0 && height > 0
    onReadyToShowChanged: {
        if (readyToShow)
            Qt.callLater(show)
    }

    /**************/
    /* Components */
    /**************/

    function show() {
        if (!readyToShow || (visible && state === LoginAnimation.Show))
            return

        root.visible = true
        root.forceActiveFocus()
        root.state = LoginAnimation.Show
        leftAnimation.item.start({x: root.x - quickAction.width, y: quickAction.y}, {x: quickAction.x, y: quickAction.y})
        logoAnimation.item.start({x: root.x - logo.width, y: logo.y}, {x: logo.x, y: logo.y})
        rightAnimation.item.start({x: root.width + userInput.width, y: userInput.y}, {x: userInput.x, y: userInput.y})
        bottomAnimation.item.start({x: controlAction.x, y: controlAction.y + controlAction.height}, {x: controlAction.x, y: controlAction.y})
    }

    function hide() {
        root.state = LoginAnimation.Hide
        leftAnimation.item.start({x: quickAction.x, y: quickAction.y}, {x: root.x - quickAction.width, y: quickAction.y})
        logoAnimation.item.start({x: logo.x, y: logo.y}, {x: root.x - logo.width, y: logo.y})
        rightAnimation.item.start({x: userInput.x, y: userInput.y}, {x: root.width + userInput.width, y: userInput.y})
        bottomAnimation.item.start({x: controlAction.x, y: controlAction.y}, {x: controlAction.x, y: controlAction.y + controlAction.height})
    }

    Loader {
        id: leftAnimation
        anchors.fill: parent
        sourceComponent: LoginAnimation {
            anchors.fill: parent
            target: quickAction
            state: root.state
        }
    }

    Loader {
        id: logoAnimation
        anchors.fill: parent
        sourceComponent: LoginAnimation {
            anchors.fill: parent
            target: logo
            state: root.state
        }
    }

    Loader {
        id: rightAnimation
        anchors.fill: parent
        sourceComponent: LoginAnimation {
            state: root.state
            target: userInput
            anchors.fill: parent
            onStopped: {
                root.animationPlayFinished()
            }
        }
    }

    Loader {
        id: bottomAnimation
        anchors.fill: parent
        sourceComponent: LoginAnimation {
            state: root.state
            target: controlAction
            anchors.fill: parent
        }
    }

    Item {
        id: leftComp
        z: -1
        width: parent.width * 0.4
        anchors {
            left: parent.left
            top: parent.top
            bottom: parent.bottom
            leftMargin: 30
            topMargin: 30
            bottomMargin: 30
        }
    }

    Item {
        id: rightComp
        z: -1
        anchors {
            left: leftComp.right
            right: parent.right
            top: parent.top
            bottom: parent.bottom
            leftMargin: 30
            rightMargin: 30
            topMargin: 30
            bottomMargin: 30
        }
    }

    QuickAction {
        id: quickAction
        visible: !root.powerVisible
        width: Math.max(400, implicitWidth)
        anchors {
            verticalCenter : parent.verticalCenter
            right: leftComp.right
            // The column's ninth leaves the time off the left edge when the
            // output is scaled (200% gives half the logical width, the widget
            // keeps its size), so stop at the left inset of the column.
            rightMargin: Math.min(leftComp.width / 9, leftComp.width - quickAction.width)
        }
    }

    Row {
        id: logo
        anchors {
            bottom: leftComp.bottom
            left: leftComp.left
        }

        LogoProvider {
            id: logoProvider
        }

        Image {
            id: logoPic
            source: logoProvider.logo
            height: 32
            fillMode: Image.PreserveAspectFit
        }

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: logoProvider.version
            font: D.DTK.fontManager.t6
            color: Qt.rgba(1, 1, 1, 153 / 255)
        }
    }

    UserInput {
        id: userInput
        visible: !root.powerVisible
        anchors {
            verticalCenter: parent.verticalCenter
            left: rightComp.left
            leftMargin: rightComp.width / 5
        }

        focus: true
    }

    ControlAction {
        id: controlAction
        anchors {
            bottom: rightComp.bottom
            right: rightComp.right
        }
        rootItem: root
    }

    /*****************************/
    /* Functions and Connections */
    /*****************************/

    Connections {
        target: controlAction
        function onOtherUserRequested() {
            userInput.startOtherUserMode()
        }
        function onInputFocusRequested() {
            userInput.focusInput()
        }
    }

    Connections {
        target: GreeterProxy
        function onLockChanged(isLocked) {
            if (!isLocked)
                root.hide()
        }
    }

    onAnimationPlayFinished: {
        if (!GreeterProxy.isLocked) {
            root.visible = false
        }
    }

    function showUserView() {
        root.animationPlayFinished.connect(root.__showUserList)
    }

    function __showUserList() {
        controlAction.showUserList()
        root.animationPlayFinished.disconnect(root.__showUserList)
    }
}
