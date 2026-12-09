// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
import QtQuick

Window {
    id: root
    width: 1000
    height: 300
    visible: true
    property alias workspace: ws
    property alias controller: animation
    property alias handler: workspaceWheelHandler
    property alias flickable: grid
    property QtObject multitaskview: QtObject {
        property int status: 1
        property QtObject desktop: QtObject {
            property QtObject workspace: ws
        }
    }
    QtObject {
        id: animation
        property real position: 0
        property real destination: 0
        property bool running: false
        property bool bounce: false
        property int initial: 0
        function slideNormal(index) { initial = index; position = index }
        function setRunning(value) { running = value }
        function startGestureSlide(offset, obstruct) {
            position = initial + offset
            bounce = obstruct
        }
        function slideRunning(index) { destination = index }
        function startSlideAnimation() { position = destination; running = false }
    }
    QtObject {
        id: ws
        property int count: 3
        property int currentIndex: 1
        property QtObject animationController: animation
        function switchTo(index, animated) { currentIndex = index }
        function switchToNext() { currentIndex = Math.min(count - 1, currentIndex + 1) }
        function switchToPrev() { currentIndex = Math.max(0, currentIndex - 1) }
    }
    Flickable {
        id: grid
        x: 500
        width: 500
        height: 300
        contentWidth: width
        contentHeight: 1500
    }
    Item {
        width: 500
        height: 300
        // WORKSPACE_WHEEL_HANDLER
    }
}
