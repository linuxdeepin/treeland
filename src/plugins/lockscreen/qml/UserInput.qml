// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import org.deepin.dtk 1.0 as D
import Treeland
import LockScreen

Item {
    id: loginGroup
    width: 220
    height: Math.max(300, userCol.height + hintText.height + 48)

    property string normalHint: qsTr("Please enter password")
    property bool enteringOtherUser: false
    property bool showUserNotFoundError: false
    property bool noPasswdLogin: false

    /**************/
    /* Components */
    /**************/

    Item {
        width: 32
        height: 32
        // Only a real lockscreen (an active session that got locked) shows the
        // lock badge; the greeter (login / switch-user) must not.
        // Manual user name login is a login screen too, whatever the user shown
        // before had a session.
        visible: GreeterProxy.isLocked && GreeterProxy.hasActiveSession
                 && !loginGroup.enteringOtherUser
        anchors {
            horizontalCenter: parent.horizontalCenter
            bottom: parent.top
            bottomMargin: 56
        }
        D.DciIcon {
            name: "login_lock"
            anchors.centerIn: parent
            sourceSize {
                width: 18
                height: 22
            }
        }
    }

    Column {
        id: userCol
        width: loginGroup.width
        spacing: 15
        anchors.centerIn: parent

        Rectangle {
            width: 120
            height: 120
            anchors.horizontalCenter: parent.horizontalCenter
            color: "transparent"
            radius: 20
            border {
                width: 2
                color: Qt.rgba(1, 1, 1, 0.1)
            }

            D.QtIcon {
                id: avatar
                anchors.fill: parent
                visible: false
            }

            Rectangle {
                id: maskSource
                radius: 20
                anchors.fill: avatar
                visible: false
            }
            D.OpacityMask {
                anchors.fill: avatar
                source: avatar
                maskSource: maskSource
                invert: false
                visible: !loginGroup.enteringOtherUser
            }
            D.DciIcon {
                anchors.centerIn: parent
                name: "login_user"
                sourceSize { width: 96; height: 96 }
                visible: loginGroup.enteringOtherUser
            }
            Rectangle {
                radius: 20
                anchors.fill: avatar
                color: "transparent"
                border {
                    width: 1
                    color: Qt.rgba(0, 0, 0, 0.2)
                }
            }
        }

        Text {
            text: "User"
            id: username
            width: loginGroup.width
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            font.bold: true
            font.pixelSize: D.DTK.fontManager.t2.pixelSize
            font.family: D.DTK.fontManager.t2.family
            color: palette.windowText
            anchors.horizontalCenter: parent.horizontalCenter
        }

        Item {
            id: passwordSlot
            width: loginGroup.width
            height: Math.max(30, loginGroup.noPasswdLogin ? noPwdLoginBtn.implicitHeight
                                                        : passwordField.implicitHeight)
            anchors.horizontalCenter: parent.horizontalCenter
            enabled: !GreeterProxy.authPending

            TextField {
                id: passwordField

                property bool capsIndicatorVisible: false

                visible: !loginGroup.noPasswdLogin

                anchors.fill: parent

                cursorDelegate: Rectangle {
                    id: cursor

                    width: 1
                    height: 18
                    color: palette.windowText

                    visible: parent.activeFocus && !parent.readOnly && parent.selectionStart === parent.selectionEnd

                    Connections {
                        target: cursor.parent
                        function onCursorPositionChanged() {
                            // keep a moving cursor visible
                            cursor.opacity = 1
                            cursorTimer.restart()
                        }
                    }

                    Timer {
                        id: cursorTimer
                        running: cursor.parent.activeFocus && !cursor.parent.readOnly && interval != 0
                        repeat: true
                        // TODO: Application.styleHints.cursorFlashTime / 2, waylib is not supports
                        // Application.styleHints now.
                        interval: 600
                        onTriggered: cursor.opacity = !cursor.opacity ? 1 : 0
                        // force the cursor visible when gaining focus
                        onRunningChanged: cursor.opacity = 1
                    }
                }

                horizontalAlignment: TextInput.AlignHCenter
                echoMode: loginGroup.enteringOtherUser ? TextInput.Normal
                          : (showPasswordBtn.hiddenPWD ? TextInput.Password : TextInput.Normal)
                rightPadding: 22
                leftPadding: {
                    var remaining = loginGroup.width - contentWidth - rightPadding
                    if (capsIndicator.visible)
                        return rightPadding
                    return Math.max(8, remaining > rightPadding ? rightPadding : remaining)
                }
                maximumLength: 510
                placeholderText: loginGroup.enteringOtherUser ? qsTr("Username") : qsTr("Password")
                placeholderTextColor: Qt.rgba(1.0, 1.0, 1.0, 0.6)
                color: palette.windowText
                font: D.DTK.fontManager.t8
                Keys.onPressed: function (event) {
                    if (!loginGroup.enteringOtherUser
                            && (event.matches(StandardKey.Undo)
                                || event.matches(StandardKey.Redo))) {
                        event.accepted = true
                    } else if (event.key === Qt.Key_CapsLock) {
                        capsIndicatorVisible = !capsIndicatorVisible
                        event.accepted = true
                    } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                        if (loginGroup.enteringOtherUser)
                            confirmOtherUser()
                        else
                            userLogin()
                        event.accepted = true
                    }
                }

                D.ActionButton {
                    id: capsIndicator
                    height: parent.height
                    anchors {
                        left: parent.left
                        leftMargin: 3
                        verticalCenter: parent.verticalCenter
                    }
                    visible: passwordField.capsIndicatorVisible && !loginGroup.enteringOtherUser
                    palette.windowText: undefined
                    icon {
                        name: "login_capslock"
                        height: 10
                        width: 10
                    }
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 16
                    implicitHeight: 16
                }

                D.ActionButton {
                    id: showPasswordBtn
                    anchors {
                        right: parent.right
                        rightMargin: 3
                        verticalCenter: parent.verticalCenter
                    }
                    property bool hiddenPWD: true
                    visible: !loginGroup.enteringOtherUser
                    icon {
                        name: hiddenPWD ? "login_display_password" : "login_hidden_password"
                        height: 10
                        width: 10
                    }
                    Layout.alignment: Qt.AlignHCenter
                    implicitWidth: 16
                    implicitHeight: 16
                    hoverEnabled: true

                    background: Rectangle {
                        anchors.fill: parent
                        radius: 4
                        color: showPasswordBtn.hovered ? Qt.rgba(
                                                            0, 0, 0,
                                                            0.1) : "transparent"
                    }

                    onClicked: hiddenPWD = !hiddenPWD
                }

                background: RoundBlur {
                    objectName: "passwordBlur"
                    color: Qt.rgba(1, 1, 1, 0.4)
                    radius: 6
                }
            }

            D.ActionButton {
                id: noPwdLoginBtn
                visible: loginGroup.noPasswdLogin
                anchors.fill: parent
                icon {
                    name: "login_open"
                    width: 16
                    height: 16
                }
                background: RoundBlur {
                    anchors.fill: parent
                    color: Qt.rgba(1.0, 1.0, 1.0, 0.4)
                    radius: parent.height / 2
                }

                onClicked: userLogin()
            }
        }
    }

    D.ActionButton {
        id: loginBtn
        visible: !loginGroup.noPasswdLogin
        icon {
            name: "login_open"
            width: 16
            height: 16
        }
        height: passwordField.height
        width: height
        anchors {
            left: userCol.right
            bottom: userCol.bottom
            leftMargin: 20
        }
        enabled: passwordField.length != 0 && !GreeterProxy.authPending
        font: D.DTK.fontManager.t8
        background: RoundBlur {
            objectName: "loginBtnBlur"
            anchors.fill: parent
            color: Qt.rgba(1.0, 1.0, 1.0, 0.4)
            radius: parent.height / 2
        }

        onClicked: loginGroup.enteringOtherUser ? confirmOtherUser() : userLogin()
    }

    RowLayout {
        spacing: 10
        anchors {
            right: userCol.left
            bottom: userCol.bottom
            rightMargin: 10
        }
        height: passwordField.height

        RoundButton {
            id: langBtn
            text: 'L' // TODO: replace with icon
            visible: false
            Layout.fillHeight: true
            Layout.preferredWidth: passwordField.height
            background: Rectangle {
                anchors.fill: parent
                color: Qt.rgba(1.0, 1.0, 1.0, 0.4)
                radius: parent.height / 2
            }

            onClicked: {
                // TODO: impl language switch
                console.log("need impl langBtn")
            }
        }

        RoundButton {
            id: hintBtn
            icon {
                name: "login_hint"
                width: 10
                height: 10
            }
            visible: hintLabel.hintText.length != 0
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            background: Rectangle {
                id: hintBtnBackground
                visible: hintBtn.hovered
                anchors.fill: parent
                color: Qt.rgba(1.0, 1.0, 1.0, 0.1)
                radius: 4
            }

            HintLabel {
                id: hintLabel
                x: hintBtn.width - hintLabel.width
                y: hintBtn.height + 11
                hintText: {
                    let user = UserModel.get(UserModel.currentUserName)
                    return user.passwordHint
                }
            }

            onClicked: hintLabel.open()
        }
    }

    Text {
        id: hintText
        visible: !loginGroup.enteringOtherUser || loginGroup.showUserNotFoundError
        font: D.DTK.fontManager.t8
        color: Qt.rgba(1.0, 1.0, 1.0, 0.7)
        anchors {
            horizontalCenter: parent.horizontalCenter
            top: userCol.bottom
            topMargin: 16
        }
    }

    /*****************************/
    /* Functions and Connections */
    /*****************************/

    function resetHint() {
        hintText.text = Qt.binding(function() {
            return loginGroup.noPasswdLogin ? "" : loginGroup.normalHint
        })
    }

    // A closing popup hands the focus back to the button that opened it, so
    // after the user list the input would need a click before it accepts typing.
    // The popup calls this when it closes.
    function focusInput() {
        if (loginGroup.noPasswdLogin)
            noPwdLoginBtn.forceActiveFocus()
        else
            passwordField.forceActiveFocus()
    }

    function updateUser() {
        loginGroup.enteringOtherUser = false
        loginGroup.showUserNotFoundError = false
        let currentUser = UserModel.get(UserModel.currentUserName)
        username.text = currentUser.realName.length === 0 ? currentUser.name : currentUser.realName
        passwordField.text = ''
        avatar.fallbackSource = currentUser.icon
        loginGroup.noPasswdLogin = currentUser.noPassword === true
        resetHint()
        if (loginGroup.noPasswdLogin)
            noPwdLoginBtn.forceActiveFocus()
    }

    function startOtherUserMode() {
        loginGroup.enteringOtherUser = true
        loginGroup.noPasswdLogin = false
        loginGroup.showUserNotFoundError = false
        username.text = qsTr("Enter username")
        passwordField.text = ""
        passwordField.forceActiveFocus()
    }

    function confirmOtherUser() {
        let name = passwordField.text.trim()
        if (name.length === 0) return
        if (UserModel.tryAddNssUser(name)) {
            UserModel.currentUserName = name
            // updateUser() fires via currentUserNameChanged, resets enteringOtherUser
        } else {
            loginGroup.showUserNotFoundError = true
            hintText.text = qsTr("User not found.")
            passwordField.selectAll()
            passwordField.forceActiveFocus()
        }
    }

    function userLogin() {
        if (!loginGroup.noPasswdLogin && passwordField.length === 0)
            return

        let user = UserModel.get(UserModel.currentUserName)
        let pwd = loginGroup.noPasswdLogin ? "" : passwordField.text
        if (user.loggedIn)
            GreeterProxy.unlock(user.name, pwd)
        else
            GreeterProxy.login(user.name, pwd, SessionModel.currentIndex)
    }

    Connections {
        target: GreeterProxy
        function onFailedAttemptsChanged (attempts) {
            if (attempts > 0) {
                passwordField.selectAll()
                if (loginGroup.activeFocus) {
                    passwordField.forceActiveFocus()
                }
                hintText.text = qsTr("Password is incorrect.")
            } else {
                passwordField.text = ""
                resetHint()
            }
        }
    }

    Connections {
        target: UserModel

        function onCurrentUserNameChanged(name) {
            updateUser()
        }
    }

    Component.onCompleted: {
        updateUser()
    }

    onActiveFocusChanged: {
        if (activeFocus) passwordField.forceActiveFocus()
    }
}
