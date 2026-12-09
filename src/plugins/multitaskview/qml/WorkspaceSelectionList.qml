// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick.Controls
import QtQuick.Shapes
import org.deepin.dtk as D
import org.deepin.dtk.style as DS
import Treeland
import MultitaskView

Item {
    id: root

    required property QtObject output
    required property QtObject dragManager
    required property Multitaskview multitaskview
    readonly property real whRatio: output.outputItem.width / output.outputItem.height
    readonly property real workspaceDelegateHeight: (root.multitaskview.desktop.config.workspaceThumbHeight + 2 * root.multitaskview.desktop.config.workspaceThumbMargin) / output.outputItem.devicePixelRatio
    readonly property real workspaceThumbHeight: root.multitaskview.desktop.config.workspaceThumbHeight / output.outputItem.devicePixelRatio
    readonly property real workspaceThumbMargin: root.multitaskview.desktop.config.workspaceThumbMargin / output.outputItem.devicePixelRatio
    readonly property real highlightBorderWidth: root.multitaskview.desktop.config.highlightBorderWidth / output.outputItem.devicePixelRatio
    readonly property real workspaceThumbCornerRadius: root.multitaskview.desktop.config.workspaceThumbCornerRadius / output.outputItem.devicePixelRatio


    height: workspaceDelegateHeight
    width: parent.width
    z: Multitaskview.Overlay
    transform: [
        Translate {
            y: height * (multitaskview.taskviewVal - 1.0)
        }
    ]

    Item {
        id: animationMask
        property real localAnimationFactor: (workspaceThumbHeight * root.whRatio+ 2 * workspaceThumbMargin)
                                            / root.multitaskview.desktop.workspace.animationController.refWrap
        visible: root.multitaskview.desktop.workspace.animationController.running
        anchors.fill: workspaceList
        anchors.margins: workspaceThumbMargin - highlightBorderWidth
        Rectangle {
            width: workspaceThumbHeight * root.whRatio + 2 * highlightBorderWidth
            height: workspaceDelegateHeight + 2 * highlightBorderWidth - 2 * workspaceThumbMargin
            border.width: highlightBorderWidth
            border.color: WaylandServer.config.activeColor
            color: "transparent"
            radius: workspaceThumbCornerRadius + highlightBorderWidth
            x: root.multitaskview.desktop.workspace.animationController.viewportPos * animationMask.localAnimationFactor
        }
    }

    Timer {
        id: switchTimer
        interval: 500
        property int switchToIndex: -1
        property WorkspaceModel switchToModel: null
        onTriggered: {
            if (dragManager.doNotRestoreAccept) {
                // Substitute switch workspace
                dragManager.accept = () => {
                    switchTimer.stop()
                    if (dragManager.item?.wrapper && switchTimer.switchToModel) {
                        root.multitaskview.desktop.workspace.moveSurfaceTo(dragManager.item.wrapper, switchTimer.switchToModel.id)
                    }
                }
            } else {
                dragManager.doNotRestoreAccept = true
            }
            root.multitaskview.desktop.workspace.switchTo(switchTimer.switchToIndex)
        }
    }

    function restartSwitchTimer(index: int, workspace: WorkspaceModel) {
        switchTimer.switchToIndex = index
        switchTimer.switchToModel = workspace
        switchTimer.restart()
    }

    DelegateModel {
        id: visualModel
        model: root.multitaskview.desktop.workspace.models
        delegate: Item {
            required property WorkspaceModel workspace
            required property int index
            id: workspaceThumbDelegate
            height: workspaceDelegateHeight
            width: workspaceThumbHeight * root.whRatio + 2 * workspaceThumbMargin
            Drag.active: hdrg.active
            z: Drag.active ? 1 : 0
            Drag.onActiveChanged: {
                if (Drag.active) {
                    dragManager.item = this
                    dragManager.destPoint = Qt.point(x, y)
                } else {
                    if (dragManager.accept) {
                        dragManager.accept()
                    }
                    x = dragManager.destPoint.x
                    y = dragManager.destPoint.y
                    dragManager.item = null
                    dragManager.doNotRestoreAccept = false
                }
            }

            Text {
                id: deleteHint
                text: qsTr("Release to delete")
                anchors.fill: parent
                horizontalAlignment: Qt.AlignHCenter
                verticalAlignment: Qt.AlignVCenter
                font.pixelSize: 30
                visible: -vdrg.activeTranslation.y > (height / 2)
            }

            DelegateModel.inPersistedItems: true
            Rectangle {
                id: container
                anchors {
                    fill: parent
                    margins: workspaceThumbMargin - highlightBorderWidth
                }
                border.width: (!root.multitaskview.desktop.workspace.animationController.running && workspace.visible) ? highlightBorderWidth : 0
                border.color: WaylandServer.config.activeColor
                color: "transparent"
                radius: workspaceThumbCornerRadius + highlightBorderWidth
                states: [
                    State {
                        name: "dragging"
                        when: vdrg.active || hdrg.active
                        PropertyChanges {
                            container {
                                anchors.fill: undefined
                            }
                        }
                    }
                ]

                Item {
                    id: content
                    anchors {
                        fill: parent
                        margins: highlightBorderWidth
                    }
                    clip: true

                    Wallpaper {
                        id: wallpaper
                        output: root.output.outputItem.output
                        workspace: workspaceThumbDelegate.workspace
                    }

                    ShaderEffectSource {
                        id: wallpaperSource
                        sourceItem: wallpaper
                        anchors.fill: parent
                        recursive: false
                        hideSource: visible
                        smooth: true
                        opacity: 0
                    }

                    Shape {
                        anchors.fill: parent
                        preferredRendererType: Shape.CurveRenderer
                        ShapePath {
                            strokeWidth: 0
                            fillItem: wallpaperSource
                            fillTransform: PlanarTransform.fromScale(content.width / wallpaper.width, content.height / wallpaper.height, 0, 0)
                            PathRectangle {
                                width: content.width
                                height: content.height
                                radius: workspaceThumbCornerRadius
                            }
                        }
                    }

                    WorkspaceProxy {
                        id: wp
                        workspace: workspaceThumbDelegate.workspace
                        output: root.output
                        opacity: 0
                        smooth: true
                        layer.enabled: true
                    }

                    Shape {
                        anchors.fill: parent
                        preferredRendererType: Shape.CurveRenderer
                        ShapePath {
                            strokeWidth: 0
                            fillItem: wp
                            fillTransform: PlanarTransform.fromScale(content.width / wp.width, content.height / wp.height, 0, 0)
                            PathRectangle {
                                width: content.width
                                height: content.height
                                radius: workspaceThumbCornerRadius
                            }
                        }
                    }

                    HoverHandler {
                        id: hvrhdlr
                        enabled: !hdrg.active
                        onHoveredChanged: {
                            if (hovered) {
                                if (dragManager.item) {
                                    if (dragManager.item.workspace) {  // is dragging workspace
                                        dragManager.destPoint = Qt.point(workspaceThumbDelegate.x, workspaceThumbDelegate.y)
                                        visualModel.items.move(dragManager.item.DelegateModel.itemsIndex, workspaceThumbDelegate.DelegateModel.itemsIndex)
                                        dragManager.accept = () => {
                                            const fromIndex = dragManager.item.index
                                            const destIndex = workspaceThumbDelegate.index
                                            root.multitaskview.desktop.workspace.moveModelTo(dragManager.item.workspace.id, destIndex)
                                        }
                                    } else {    // is dragging surface
                                        restartSwitchTimer(workspaceThumbDelegate.index, workspaceThumbDelegate.workspace)
                                        if (workspace.id !== dragManager.item.wrapper.workspaceId && !dragManager.doNotRestoreAccept) {
                                            dragManager.accept = () => {
                                                switchTimer.stop()
                                                if (dragManager.item?.wrapper) {
                                                    root.multitaskview.desktop.workspace.moveSurfaceTo(dragManager.item.wrapper, workspace.id)
                                                }
                                            }
                                        }
                                    }
                                }
                            } else {
                                switchTimer.stop()
                                if (dragManager.item?.wrapper && !dragManager.doNotRestoreAccept) // is dragging surface, workspace always lose hover
                                    dragManager.accept = null
                            }
                        }
                    }

                    TapHandler {
                        id: taphdlr
                        acceptedButtons: Qt.LeftButton
                        enabled: !hdrg.active
                        gesturePolicy: TapHandler.WithinBounds
                        onTapped: {
                            if (workspace === root.multitaskview.desktop.workspace.current) {
                                multitaskview.exit()
                            } else {
                                root.multitaskview.desktop.workspace.switchTo(index)
                            }
                        }
                    }

                    TapHandler {
                        id: quickHdlr
                        acceptedButtons: Qt.RightButton
                        enabled: !hdrg.active
                        gesturePolicy: TapHandler.WithinBounds
                        onTapped: {
                            root.multitaskview.desktop.workspace.switchTo(index)
                            multitaskview.exit()
                        }
                    }

                    DragHandler {
                        id: hdrg
                        enabled: !vdrg.active
                        target: workspaceThumbDelegate
                        yAxis.enabled: false
                    }

                    DragHandler {
                        id: vdrg
                        enabled: !hdrg.active && root.multitaskview.desktop.workspace.count > 1
                        property bool commitDeletion: deleteHint.visible
                        target: container
                        xAxis.enabled: false
                        yAxis {
                            maximum: workspaceThumbMargin - highlightBorderWidth
                            minimum: -container.height
                        }
                        onActiveChanged: {
                            if (!active && commitDeletion) {
                                root.multitaskview.desktop.workspace.removeModel(workspaceThumbDelegate.index)
                            }
                        }
                    }
                }

                RoundButton {
                    id: wsDestroyBtn
                    icon.name: "multitaskview_close"
                    icon.width: 26
                    icon.height: 26
                    height: 26
                    width: height
                    visible: (root.multitaskview.desktop.workspace.count > 1)
                             && (hvrhdlr.hovered || hovered) && dragManager.item === null && !vdrg.active
                    anchors {
                        top: parent.top
                        right: parent.right
                        topMargin: -8
                        rightMargin: -8
                    }
                    Item {
                        id: control
                        property D.Palette textColor: DS.Style.button.text
                    }
                    palette.buttonText: control.textColor
                    background: Rectangle {
                        anchors.fill: parent
                        color: "transparent"
                    }
                    onClicked: {
                        root.multitaskview.desktop.workspace.removeModel(workspaceThumbDelegate.index)
                    }
                }
            }
        }
    }

    ListView {
        id: workspaceList
        anchors {
            top: parent.top
            bottom: parent.bottom
            horizontalCenter: parent.horizontalCenter
        }

        interactive: false
        highlightFollowsCurrentItem: false
        displaced: Transition {
            enabled: multitaskview.enableAnimation
            NumberAnimation {
                property: "x"
                duration: root.multitaskview.desktop.config.multitaskviewAnimationDuration
                easing.type: root.multitaskview.desktop.config.multitaskviewEasingCurveType
            }
        }
        width: Math.min(parent.width,
                        root.multitaskview.desktop.workspace.count * (workspaceThumbHeight * root.whRatio + 2 * workspaceThumbMargin))
        orientation: ListView.Horizontal
        height: workspaceDelegateHeight
        model: visualModel
        HoverHandler {
            id: workspaceHoverHandler
            enabled: workspaceWheelHandler.enabled
            blocking: false
            onHoveredChanged: {
                if (!hovered && workspaceWheelHandler.swiping) {
                    workspaceWheelHandler.swipeCanceled = true
                    workspaceWheelHandler.finishSwipe(false)
                }
            }
        }
        WheelHandler {
            id: workspaceWheelHandler

            readonly property QtObject workspace: root.multitaskview.desktop.workspace
            // WSeat turns continuous scroll distance into angle units with a factor of 12;
            // the four-finger swipe recognizer commits after 200 units of travel.
            readonly property real scrollTravelPerCommit: 12 * 200
            enabled: root.visible && root.multitaskview.status === Multitaskview.Active
            property bool swiping: false
            property bool swipeCanceled: false
            property int fromIndex: -1
            property real offset: 0

            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            target: null

            function finishSwipe(commit: bool) {
                if (!swiping)
                    return
                swiping = false
                const ws = workspace
                if (!ws || ws.count <= 0)
                    return
                const count = ws.count
                let destination = Math.max(0, Math.min(ws.currentIndex, count - 1))
                // Match the four-finger workspace swipe's commit threshold.
                if (commit && ws.currentIndex === fromIndex) {
                    if (offset > 0.3)
                        destination = Math.min(fromIndex + 1, count - 1)
                    else if (offset <= -0.3)
                        destination = Math.max(fromIndex - 1, 0)
                }
                const controller = ws.animationController
                controller.slideRunning(destination)
                controller.startSlideAnimation()
                ws.switchTo(destination, false)
                offset = 0
            }

            function handleWheel(event) {
                if (event.phase === Qt.NoScrollPhase) {
                    // Preserve the existing discrete mouse-wheel behavior.
                    finishSwipe(false)
                    const delta = event.inverted ? -event.angleDelta.y : event.angleDelta.y
                    if (delta < 0)
                        workspace.switchToNext()
                    else
                        workspace.switchToPrev()
                    return
                }

                if (event.phase === Qt.ScrollBegin) {
                    swipeCanceled = false
                    finishSwipe(false)
                }
                if (event.phase === Qt.ScrollEnd) {
                    finishSwipe(!swipeCanceled)
                    swipeCanceled = false
                    return
                }
                // Ignore the remainder of a gesture canceled by leaving the list.
                if (swipeCanceled)
                    return
                const delta = event.inverted ? -event.angleDelta.y : event.angleDelta.y
                if (delta === 0 || workspace.count <= 0)
                    return
                const controller = workspace.animationController
                if (!swiping) {
                    fromIndex = workspace.currentIndex
                    offset = 0
                    controller.slideNormal(fromIndex)
                    swiping = true
                    controller.setRunning(true)
                }
                // WSeat converts continuous scroll distance to angle units with a factor
                // of 12. Use the same 200-unit travel as the four-finger swipe recognizer.
                offset = Math.max(-1, Math.min(1, offset - delta / scrollTravelPerCommit))
                const bounce = (fromIndex === 0 && offset < 0)
                            || (fromIndex === workspace.count - 1 && offset > 0)
                controller.startGestureSlide(offset, bounce)
            }

            onWheel: event => handleWheel(event)
            onEnabledChanged: {
                if (!enabled)
                    finishSwipe(false)
            }
            Component.onDestruction: finishSwipe(false)
        }
    }

    RoundButton {
        id: wsCreateBtn
        visible: root.multitaskview.desktop.workspace.count < root.multitaskview.desktop.config.maxWorkspace
        anchors {
            right: parent.right
            verticalCenter: parent.verticalCenter
            margins: 40
        }
        height: 64
        width: 64
        icon.name: "add"
        icon.height: 22
        icon.width: 22
        background: Item {
            Rectangle {
                id: bgRect
                color: Qt.rgba(16, 16, 16, .1)
                anchors.fill: parent
                radius: 10
            }
            Blur {
                anchors.fill: bgRect
                effectConfig: root.multitaskview.desktop.config
                radius: 10
            }
            Border {
                anchors.fill: parent
                radius: 10
                insideColor: Qt.rgba(255, 255, 255, 0.05)
            }
        }
        onClicked: {
            root.multitaskview.desktop.workspace.createModel()
            root.multitaskview.desktop.workspace.switchTo(root.multitaskview.desktop.workspace.count - 1)
        }
    }

    Item {
        id: newWorkspaceDropArea
        anchors {
            left: workspaceList.right
            right: root.right
            top: root.top
            bottom: root.bottom
        }
        visible: root.multitaskview.desktop.workspace.count < root.multitaskview.desktop.config.maxWorkspace
        HoverHandler {
            onHoveredChanged: {
                if (hovered) {
                    if (dragManager.item?.wrapper && !dragManager.doNotRestoreAccept) {
                        dragManager.accept = () => {
                            const wid = root.multitaskview.desktop.workspace.createModel()
                            root.multitaskview.desktop.workspace.switchTo(root.multitaskview.desktop.workspace.count - 1)
                            root.multitaskview.desktop.workspace.moveSurfaceTo(dragManager.item.wrapper, wid)
                        }
                    }
                } else {
                    if (dragManager.item?.wrapper && !dragManager.doNotRestoreAccept)
                        dragManager.accept = null
                }
            }
        }
    }
}
