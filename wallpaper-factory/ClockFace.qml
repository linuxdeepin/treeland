// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick

Item {
    id: face
    required property string styleName
    required property real unit
    required property date now
    readonly property string digits: Qt.formatTime(now, "HH:mm:ss")
    readonly property color ivory: "#fffaf2"
    readonly property color gold: "#ffdc9d"
    implicitWidth: unit * 3.93
    implicitHeight: unit * 1.71

    Loader {
        anchors.fill: parent
        sourceComponent: {
            switch (face.styleName) {
            case "dial": return dial
            case "serif": return serif
            case "flip": return flip
            case "horizon": return horizon
            default: return rolling
            }
        }
    }
    Component {
        id: rolling
        Item {
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: Qt.formatDate(face.now, "ddd  /  MMM d").toUpperCase()
                font.pixelSize: Math.max(9, face.unit * 0.145)
                font.letterSpacing: face.unit * 0.038
                font.weight: Font.DemiBold
                color: "#fff7e8"
                style: Text.Raised
                styleColor: "#88081824"
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                y: face.unit * 0.21
                Repeater {
                    model: 8
                    delegate: Item {
                        id: roller
                        required property int index
                        readonly property bool seconds: index > 5
                        readonly property bool colon: index === 2 || index === 5
                        readonly property string digit: face.digits.charAt(index)
                        readonly property real size: face.unit * (seconds ? 0.42 : 1.0)
                        width: colon ? face.unit * 0.28 : size * 0.64
                        height: size * 1.18
                        y: seconds ? face.unit * 0.54 : 0
                        clip: true
                        property real progress: 1
                        property string previous
                        property string activeDigit
                        onDigitChanged: {
                            if (activeDigit.length && !colon) {
                                previous = activeDigit
                                progress = 0
                                slide.restart()
                            }
                            activeDigit = digit
                        }
                        NumberAnimation {
                            id: slide
                            target: roller
                            property: "progress"
                            to: 1
                            duration: 460
                            easing.type: Easing.OutCubic
                        }
                        component Numeral: Text {
                            width: roller.width
                            height: roller.height
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            font.pixelSize: Math.round(roller.size)
                            font.weight: roller.seconds ? Font.DemiBold : Font.Light
                            color: roller.seconds ? "#ffdea3" : "#fffaf2"
                            style: Text.Raised
                            styleColor: "#80081824"
                            visible: !roller.colon
                        }
                        Numeral {
                            text: roller.previous
                            y: -roller.height * roller.progress
                            opacity: 1 - roller.progress
                        }
                        Numeral {
                            text: roller.activeDigit
                            y: roller.height * (1-roller.progress)
                            opacity: roller.progress
                        }
                        Column {
                            visible: roller.index === 2
                            anchors.centerIn: parent
                            spacing: roller.size * 0.18
                            opacity: face.now.getSeconds() % 2 ? 0.42 : 1
                            Behavior on opacity { NumberAnimation { duration: 710 } }
                            Repeater {
                                model: 2
                                Rectangle {
                                    width: roller.size * 0.068
                                    height: width
                                    radius: width / 2
                                    color: "#ffe5b4"
                                }
                            }
                        }
                    }
                }
            }
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: face.unit * 3.55
                y: face.unit * 1.48
                height: Math.max(1, face.unit * 0.011)
                color: "#59fff8ea"
                Rectangle {
                    height: parent.height
                    width: parent.width * (face.now.getSeconds() + 1) / 60
                    color: "#ffdda2"
                    Behavior on width { NumberAnimation { duration: 470; easing.type: Easing.OutCubic } }
                    Rectangle {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(3,face.unit * 0.047)
                        height: width
                        rotation: 45
                        color: "#fff3d5"
                    }
                }
            }
        }
    }
    Component {
        id: serif
        Item {
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: face.unit * 0.095
                Text { text: face.digits.slice(0, 2); font: minutes.font; color: face.ivory }
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(1, face.unit * 0.017)
                    height: face.unit * 0.8
                    color: face.gold
                    rotation: 17
                    Rectangle {
                        width: face.unit * 0.069
                        height: width
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: (parent.height - height) * (face.now.getSeconds() / 59)
                        rotation: 28
                        color: face.ivory
                        Behavior on y { NumberAnimation { duration: 580; easing.type: Easing.OutCubic } }
                    }
                }
                Text {
                    id: minutes
                    text: face.digits.slice(3, 5)
                    font.family: "serif"
                    font.pixelSize: Math.max(1,Math.round(face.unit * 1.12))
                    font.letterSpacing: -face.unit * 0.05
                    color: face.ivory
                }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: face.unit * 1.29
                text: Qt.formatDate(face.now, "dddd   ·   dd MMM").toUpperCase()
                font.pixelSize: Math.max(9,face.unit * 0.15)
                font.letterSpacing: face.unit * 0.034
                color: face.ivory
            }
        }
    }
    Component {
        id: flip
        Item {
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                height: face.unit * 1.32
                spacing: face.unit * 0.075
                Repeater {
                    model: 3
                    delegate: Item {
                        id: pair
                        required property int index
                        readonly property bool seconds: index === 1
                        readonly property int offset: seconds ? 6 : index === 0 ? 0 : 3
                        readonly property string digits: face.digits.slice(offset, offset + 2)
                        readonly property real size: face.unit * (seconds ? 0.32 : 1.39)
                        property string previous
                        property string current
                        property real turn: 1
                        width: face.unit * (seconds ? 0.69 : 1.45)
                        height: parent.height
                        onDigitsChanged: {
                            previous = current
                            current = digits
                            if (previous.length) fold.restart()
                        }
                        NumberAnimation {
                            id: fold
                            target: pair
                            property: "turn"
                            from: 0
                            to: 1
                            duration: pair.seconds ? 360 : 560
                            easing.type: Easing.InOutCubic
                        }
                        Repeater {
                            model: pair.seconds ? 60 : 0
                            delegate: Item {
                                required property int index
                                anchors.centerIn: parent
                                rotation: index * 6
                                Rectangle {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    y: -pair.width / 2
                                    width: Math.max(1, face.unit * 0.009)
                                    height: face.unit * (index % 5 ? 0.022 : 0.057)
                                    color: face.ivory
                                    opacity: index % 5 ? 0.52 : 1
                                }
                            }
                        }
                        Item {
                            visible: pair.seconds
                            anchors.centerIn: parent
                            rotation: pair.seconds ? face.now.getSeconds() * 6 : 0
                            Behavior on rotation {
                                RotationAnimation { duration: 520; direction: RotationAnimation.Shortest; easing.type: Easing.OutCubic }
                            }
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: face.unit * 0.065
                                height: width
                                y: -pair.width / 2 - width / 2
                                radius: width / 2
                                color: face.gold
                            }
                        }
                        component Leaf: Item {
                            required property bool lower
                            required property string number
                            width: pair.width
                            height: pair.size * 0.45
                            y: pair.height / 2 - (lower ? 0 : height)
                            clip: true
                            Text {
                                width: parent.width
                                height: parent.height * 2
                                y: parent.lower ? -parent.height : 0
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                text: parent.number
                                font.family: "Liberation Serif"
                                font.pixelSize: Math.max(1, Math.round(pair.size))
                                font.weight: pair.seconds ? Font.Bold : Font.Normal
                                color: pair.seconds ? face.gold : face.ivory
                                style: Text.Raised
                                styleColor: "#990e1721"
                            }
                        }
                        Leaf {
                            lower: false
                            number: pair.current
                            opacity: Math.min(1, pair.turn * 2)
                        }
                        Leaf {
                            lower: true
                            number: fold.running ? pair.previous : pair.current
                            opacity: fold.running ? Math.min(1, (1 - pair.turn) * 2) : 1
                        }
                        Leaf {
                            id: page
                            visible: fold.running
                            lower: pair.turn >= 0.5
                            number: lower ? pair.current : pair.previous
                            opacity: Math.abs(2 * pair.turn - 1)
                            transform: Rotation {
                                origin.y: page.lower ? 0 : page.height
                                origin.x: page.width / 2
                                axis { x: 1; y: 0; z: 0 }
                                angle: (pair.turn - (page.lower ? 1 : 0)) * 180
                            }
                        }
                    }
                }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: face.unit * 1.32
                text: Qt.formatDate(face.now, "dddd   ·   MMM d").toUpperCase()
                font.pixelSize: Math.max(8, face.unit * 0.155)
                font.letterSpacing: face.unit * 0.036
                font.weight: Font.DemiBold
                color: face.ivory
                style: Text.Raised
                styleColor: "#990e1721"
            }
        }
    }
    Component {
        id: horizon
        Item {
            id: sky
            readonly property int minute: face.now.getHours() * 60 + face.now.getMinutes()
            readonly property bool day: minute >= 360 && minute < 1080
            readonly property color light: day ? face.gold : "#c5eaff"
            Canvas {
                width: parent.width
                height: face.unit * 1.18
                readonly property real phase: ((sky.minute + 360) % 720) / 720
                onPhaseChanged: requestPaint()
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.clearRect(0, 0, width, height)
                    const u = face.unit
                    const arc = t => 0.19 + 0.84 * (2 * t - 1) ** 2
                    ctx.fillStyle = sky.light
                    for (let i = 0; i <= 48; ++i) {
                        const t = i / 48
                        if (Math.abs(t - phase) < 0.043) continue
                        ctx.globalAlpha = t <= phase ? 1 : 0.48
                        ctx.beginPath()
                        ctx.arc((0.19 + 3.55 * t) * u, arc(t) * u, Math.max(0.8, u * (i % 4 ? 0.009 : 0.022)), 0, Math.PI * 2, false)
                        ctx.fill()
                    }
                    ctx.translate((0.19 + 3.55 * phase) * u, arc(phase) * u)
                    ctx.globalAlpha = 0.22
                    ctx.beginPath()
                    ctx.arc(0, 0, 0.16 * u, 0, Math.PI * 2, false)
                    ctx.fill()
                    ctx.globalAlpha = 1
                    ctx.beginPath()
                    const r = 0.097 * u
                    if (sky.day) {
                        ctx.arc(0, 0, r, 0, Math.PI * 2, false)
                    } else {
                        ctx.rotate(-0.55)
                        ctx.arc(0, 0, r, Math.PI / 3, 5 * Math.PI / 3, false)
                        ctx.arc(r, 0, r, 4 * Math.PI / 3, 2 * Math.PI / 3, true)
                    }
                    ctx.fill()
                }
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                y: face.unit * 0.45
                spacing: face.unit * 0.09
                component TimePart: Text {
                    color: face.ivory
                    font.pixelSize: face.unit * 0.85
                    font.weight: Font.Light
                    style: Text.Raised
                    styleColor: "#88212a35"
                }
                TimePart { text: face.digits.slice(0, 2) }
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: face.unit * 0.086
                    height: width
                    rotation: 45
                    color: sky.light
                    opacity: face.now.getSeconds() % 2 ? 0.34 : 1
                    Behavior on opacity { NumberAnimation { duration: 760 } }
                }
                TimePart { text: face.digits.slice(3, 5) }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: face.unit * 1.48
                text: Qt.formatDate(face.now, "ddd  ·  MMM d").toUpperCase()
                font.pixelSize: Math.max(8, face.unit * 0.145)
                font.letterSpacing: face.unit * 0.028
                font.weight: Font.DemiBold
                color: sky.light
                style: Text.Raised
                styleColor: "#88212a35"
            }
        }
    }
    Component {
        id: dial
        Item {
            id: dialFace
            readonly property real radius: face.unit * 0.91
            Repeater {
                model: 60
                delegate: Item {
                    required property int index
                    anchors.centerIn: parent
                    rotation: index * 6
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: -dialFace.radius
                        width: Math.max(1, face.unit * (index % 5 ? 0.008 : 0.022))
                        height: face.unit * (index % 5 ? 0.031 : 0.099)
                        opacity: index % 5 ? 0.62 : 1
                        color: face.ivory
                    }
                }
            }
            Text {
                anchors.centerIn: parent
                anchors.verticalCenterOffset: face.unit * 0.37
                text: Qt.formatDate(face.now,"ddd dd").toUpperCase()
                font.letterSpacing: face.unit * 0.014
                font.pixelSize: Math.max(7, face.unit * 0.115)
                color: face.ivory
            }
            Repeater {
                model: 3
                delegate: Item {
                    required property int index
                    anchors.centerIn: parent
                    readonly property real angle: index === 0 ? face.now.getHours() * 30 + face.now.getMinutes() / 2
                        : index === 1 ? face.now.getMinutes() * 6 + face.now.getSeconds() / 10
                                      : face.now.getSeconds() * 6
                    rotation: angle
                    Behavior on rotation {
                        RotationAnimation { duration: 350; direction: RotationAnimation.Shortest; easing.type: Easing.OutCubic }
                    }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.max(1,face.unit * [0.044,0.026,0.012][index])
                        height: face.unit * [0.42,0.68,0.94][index]
                        y: -height + (index === 2 ? face.unit * 0.18 : 0)
                        radius: width / 2
                        color: index === 2 ? face.gold : face.ivory
                    }
                }
            }
            Rectangle {
                anchors.centerIn: parent
                width: face.unit * 0.089
                height: width
                radius: width/2
                color: face.gold
            }
        }
    }
}
