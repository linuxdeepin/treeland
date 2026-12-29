// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import Treeland
import MultitaskView
import Waylib.Server
import QtQuick.Effects
import QtQuick.Controls
import org.deepin.dtk as D
import org.deepin.dtk.style as DS

Item {
    id: root
    readonly property bool enableAnimation: multitaskview.enableAnimation
    required property QtObject output
    required property WorkspaceModel workspace
    required property real workspaceListPadding
    required property real highlightBorderWidth
    required property Item draggedParent
    required property QtObject dragManager
    required property Multitaskview multitaskview
    required property bool exited
    required property real partialGestureFactor
    required property bool inProgress

    readonly property real delegateCornerRadius: (ros.rows >= 1 && ros.rows <= 3) ? ros.cornerRadiusList[ros.rows - 1] : ros.cornerRadiusList[2]

    property int loadedWindowCount: 0
    property bool loaderFinished: windowLoader.status === Loader.Ready
    focus: true
    onVisibleChanged: {
        if (visible)
            forceActiveFocus()
    }

    QtObject {
        id: ros // readonly state
        property list<real> cornerRadiusList: [18,12,8] // Should get from system preference
        readonly property int rows: surfaceModel.rows
    }

    MultitaskviewSurfaceModel {
        id: surfaceModel
        workspace: root.workspace
        output: root.output
        active: multitaskview.status === Multitaskview.Active
        layoutArea: root.mapToItem(output.outputItem, Qt.rect(surfaceGridView.x, surfaceGridView.y, surfaceGridView.width, surfaceGridView.height))
    }

    Connections {
        target: multitaskview
        function onAboutToExit() {
            surfaceModel.updateZOrder()
        }
        function onSameAppSwitchRequested(prev) {
            root.switchSameApp(prev)
        }
        function onKeyboardFocusLostToContainer() {
            root.regainKeyboardFocus()
        }
    }

    function regainKeyboardFocus() {
        if (!visible || multitaskview.status !== Multitaskview.Active)
            return
        // Of several surviving grids, the first to run takes the focus.
        if (multitaskview.hasKeyboardFocus())
            return
        root.forceActiveFocus()
    }

    // Move the highlight to the next/previous window of the same application.
    // The shortcut path uses this too, since it consumes the key press.
    function switchSameApp(prev) {
        const repeater = windowLoader.item
        // The delegates animate through Behavior with the same duration as this
        // transition, so its running state is the completion signal.
        if (!visible || !loaderFinished || !repeater
                || surfaceGridView.state !== "taskview" || enterTransition.running)
            return
        // Focus can sit on a delegate (hover or a previous switch) and a non
        // FocusScope root reports activeFocus false then, so find the selected
        // delegate first. Only the grid holding the selection may switch: focus
        // is unique per QML window, while several output grids can be visible.
        let base = -1
        for (let i = 0; i < repeater.count; ++i) {
            const delegate = repeater.itemAt(i)
            if (delegate && delegate.activeFocus) {
                base = i
                break
            }
        }
        // Without a focused delegate, count from the most recently used window
        // (model row 0) so a plain keyboard entry still moves the highlight.
        if (base < 0) {
            if (!root.activeFocus)
                return
            base = 0
        }
        const target = prev ? surfaceModel.prevSameAppIndex(base)
                            : surfaceModel.nextSameAppIndex(base)
        repeater.itemAt(target)?.forceActiveFocus()
    }

    Flickable {
        id: surfaceGridView
        // Do not use anchors here, geometry should be stable as soon as the item is created
        y: workspaceListPadding
        contentHeight: Math.max(height, surfaceModel.contentHeight)
        width: parent.width
        height: parent.height - workspaceListPadding

        // Scrolling moves other delegates under a stationary pointer. Ignore
        // the resulting hover changes until the new frame is rendered.
        property bool positioning: false
        Connections {
            target: surfaceGridView.Window.window
            enabled: surfaceGridView.positioning
            function onAfterRendering() {
                surfaceGridView.positioning = false
            }
        }

        function ensureVisible(bounds: rect, margin: real) {
            if (contentHeight <= height)
                return
            const top = bounds.y - margin
            const bottom = bounds.y + bounds.height + margin
            let target
            if (top < contentY)
                target = top
            else if (bottom > contentY + height)
                target = bottom - height
            else
                return

            cancelFlick()
            const bounded = Math.max(0, Math.min(target, contentHeight - height))
            if (bounded !== contentY) {
                positioning = true
                contentY = bounded
            }
        }

        states: [
            State {
                name: "initial"
                PropertyChanges {
                    surfaceGridView {
                        clip: false
                    }
                }
            },
            State {
                name: "partial"
                PropertyChanges {
                    surfaceGridView {
                        clip: false
                    }
                }
            },
            State {
                name: "taskview"
                PropertyChanges {
                    surfaceGridView {
                        clip: true
                    }
                }
            }
        ]
        transitions: [
            Transition {
                id: enterTransition
                to: "taskview"
                enabled: root.enableAnimation
                SequentialAnimation {
                    PauseAnimation { duration: root.multitaskview.desktop.config.multitaskviewAnimationDuration }
                    PropertyAction { target: surfaceGridView; property: "clip" }
                }
            }
        ]
        state: {
            if (exited || status === Multitaskview.Uninitialized)
                return "initial";

            if (root.inProgress) return "partial";

            if (root.partialGestureFactor > 0.5) return "taskview";

            return "initial";
        }
        visible: surfaceModel.modelReady

        Loader {
            id: windowLoader
            sourceComponent: Repeater {
                id: surfaceRepeater
                model: surfaceModel
                Item {
                    id: surfaceItemDelegate
                    readonly property bool enableAnimation: state !== "dragging" && state !== "partial" && root.enableAnimation

                    required property int index
                    required property SurfaceWrapper wrapper
                    required property rect geometry
                    required property bool padding
                    required property int zorder
                    required property bool minimized
                    required property int upIndex
                    required property int downIndex
                    required property int leftIndex
                    required property int rightIndex

                    property bool needPadding
                    property real paddingOpacity
                    readonly property rect initialGeometry: surfaceGridView.mapFromItem(multitaskview, wrapper.geometry)
                    property real ratio: wrapper.width / wrapper.height
                    property real fullY
                    property bool focusingFromHover: false

                    focus: true
                    onActiveFocusChanged: {
                        if (activeFocus && !focusingFromHover && state === "taskview")
                            surfaceGridView.ensureVisible(geometry, -surfaceCloseBtn.anchors.topMargin)
                    }
                    visible: multitaskview.status == Multitaskview.Exited ? !minimized : true
                    clip: false
                    state:  {
                        drg.active ? "dragging" : surfaceGridView.state
                    }
                    x: geometry.x
                    y: geometry.y
                    z: zorder
                    width: geometry.width
                    height: geometry.height
                    states: [
                        State {
                            name: "initial"
                            PropertyChanges {
                                surfaceItemDelegate {
                                    x: initialGeometry.x
                                    y: initialGeometry.y
                                    width: initialGeometry.width
                                    height: initialGeometry.height
                                    scale: 1.0
                                    paddingOpacity: 0
                                    needPadding: false
                                }
                            }
                        },
                        State {
                            name: "partial"
                            PropertyChanges {
                                surfaceItemDelegate {
                                    x: (geometry.x - initialGeometry.x) * multitaskview.taskviewVal + initialGeometry.x
                                    y: (geometry.y - initialGeometry.y) * multitaskview.taskviewVal + initialGeometry.y
                                    width: (geometry.width - initialGeometry.width) * multitaskview.taskviewVal + initialGeometry.width
                                    height: (geometry.height - initialGeometry.height) * multitaskview.taskviewVal + initialGeometry.height
                                    scale: 1.0
                                    paddingOpacity: root.multitaskview.desktop.config.multitaskviewPaddingOpacity * multitaskview.taskviewVal
                                    needPadding: true
                                }
                            }
                        },
                        State {
                            name: "taskview"
                            PropertyChanges {
                                surfaceItemDelegate {
                                    x: geometry.x
                                    y: geometry.y
                                    width: geometry.width
                                    height: geometry.height
                                    needPadding: padding
                                    scale: 1.0
                                    paddingOpacity: root.multitaskview.desktop.config.multitaskviewPaddingOpacity
                                }
                            }
                        },
                        State {
                            name: "dragging"
                            PropertyChanges {
                                // restoreEntryValues: true // FIXME: does this restore propery binding?
                                surfaceItemDelegate {
                                    parent: draggedParent
                                    x: mapToItem(draggedParent, 0, 0).x
                                    y: mapToItem(draggedParent, 0, 0).y
                                    z: Multitaskview.FloatingItem
                                    scale: (Math.max(0, Math.min(drg.activeTranslation.y / fullY, 1)) * (100 - width) + width) / width
                                    paddingOpacity: root.multitaskview.desktop.config.multitaskviewPaddingOpacity
                                    transformOrigin: Item.Center
                                    needPadding: false
                                }
                            }
                        }
                    ]

                    Behavior on x {enabled:surfaceItemDelegate.enableAnimation; XAnimator {duration: root.multitaskview.desktop.config.multitaskviewAnimationDuration; easing.type: root.multitaskview.desktop.config.multitaskviewEasingCurveType} }
                    Behavior on y {enabled:surfaceItemDelegate.enableAnimation; YAnimator {duration: root.multitaskview.desktop.config.multitaskviewAnimationDuration; easing.type: root.multitaskview.desktop.config.multitaskviewEasingCurveType} }
                    Behavior on width {enabled:surfaceItemDelegate.enableAnimation; NumberAnimation {duration: root.multitaskview.desktop.config.multitaskviewAnimationDuration; easing.type: root.multitaskview.desktop.config.multitaskviewEasingCurveType} }
                    Behavior on height {enabled:surfaceItemDelegate.enableAnimation; NumberAnimation {duration: root.multitaskview.desktop.config.multitaskviewAnimationDuration; easing.type: root.multitaskview.desktop.config.multitaskviewEasingCurveType} }
                    Behavior on paddingOpacity {enabled:surfaceItemDelegate.enableAnimation; NumberAnimation {duration: root.multitaskview.desktop.config.multitaskviewAnimationDuration; easing.type: root.multitaskview.desktop.config.multitaskviewEasingCurveType} }
                    Behavior on scale {enabled:surfaceItemDelegate.enableAnimation; ScaleAnimator {duration: root.multitaskview.desktop.config.multitaskviewAnimationDuration; easing.type: root.multitaskview.desktop.config.multitaskviewEasingCurveType} }

                    D.BoxShadow {
                        id: paddingRectShadow
                        anchors.fill: paddingRect
                        visible: needPadding
                        cornerRadius: delegateCornerRadius
                        shadowColor: Qt.rgba(0, 0, 0, 0.3)
                        shadowOffsetY: 16
                        shadowBlur: 32
                        hollow: true
                    }

                    Rectangle {
                        id: paddingRect
                        visible: needPadding
                        radius: delegateCornerRadius
                        anchors.fill: parent
                        color: "white"
                        opacity: paddingOpacity
                    }

                    WindowHighlight {
                        frameRadius: surfaceProxy.effectiveRadius
                        padded: surfaceItemDelegate.needPadding
                        paddingRadius: paddingRect.radius
                        border.width: root.highlightBorderWidth
                        visible: highlighted
                        anchors.margins: -root.highlightBorderWidth
                        anchors.fill: parent
                    }

                    function conv(y, item = parent) { // convert to draggedParent's coord
                        return mapToItem(draggedParent, mapFromItem(item, 0, y)).y
                    }

                    property bool hovered: hvhdlr.hovered || surfaceCloseBtn.hovered
                    // During animation/exit, hover is driven by geometry changes;
                    // skip focus handling to avoid interfering with normal focus restoration.
                    onHoveredChanged: {
                        if (root.exited || root.inProgress || surfaceGridView.positioning)
                            return;
                        if (hovered) {
                            focusingFromHover = true
                            surfaceItemDelegate.forceActiveFocus()
                            focusingFromHover = false
                        } else if (surfaceItemDelegate.activeFocus) {
                            root.forceActiveFocus()
                        }
                    }

                    property bool highlighted: dragManager.item === null && activeFocus && surfaceItemDelegate.state === "taskview"
                    SurfaceProxy {
                        id: surfaceProxy
                        surface: surfaceItemDelegate.wrapper
                        live: true
                        fullProxy: true
                        width: parent.width
                        height: width / surfaceItemDelegate.ratio
                        anchors.centerIn: parent
                    }
                    HoverHandler {
                        id: hvhdlr
                        enabled: !drg.active // Disable during drag to avoid conflict with hover
                        blocking: true
                    }
                    TapHandler {
                        gesturePolicy: TapHandler.WithinBounds
                        onTapped: {
                            surfaceModel.updateZOrder()
                            multitaskview.exit(wrapper)
                        }
                    }
                    DragHandler {
                        id: drg
                        onActiveChanged: {
                            if (active) {
                                dragManager.item = surfaceItemDelegate
                            } else {
                                dragManager.doNotRestoreAccept = false
                                if (dragManager.accept) {
                                    dragManager.accept()
                                }
                                dragManager.item = null
                            }
                        }
                        onGrabChanged: (transition, eventPoint) => {
                                           switch (transition) {
                                               case PointerDevice.GrabExclusive:
                                               fullY = conv(workspaceListPadding, root) - conv(mapToItem(surfaceItemDelegate, eventPoint.position).y, surfaceItemDelegate)
                                               break
                                           }
                                       }
                    }
                    RoundButton {
                        id: surfaceCloseBtn
                        icon.name: "multitaskview_close"
                        icon.width: 26
                        icon.height: 26
                        height: 26
                        width: height
                        focusPolicy: Qt.NoFocus // Should not steal focus from delegate
                        visible: surfaceItemDelegate.highlighted
                        anchors {
                            top: parent.top
                            right: parent.right
                            topMargin: -8
                            rightMargin: -8
                        }
                        Item {
                            id: surfaceCloseBtnControl
                            property D.Palette textColor: DS.Style.button.text
                        }
                        palette.buttonText: surfaceCloseBtnControl.textColor
                        background: Rectangle {
                            anchors.fill: parent
                            color: "transparent"
                        }
                        // The client may reject the close request; the model removes
                        // the thumbnail when the surface actually unmaps or is removed.
                        onClicked: surfaceItemDelegate.wrapper.closeSurface()
                    }
                    Keys.onPressed: function (event) {
                        const workspace = root.multitaskview.desktop.workspace
                        const workspaceIndex = root.multitaskview.workspaceIndexForShortcut(
                            event.nativeScanCode, event.key, event.modifiers)
                        // Only move to a workspace that exists; otherwise the key keeps its
                        // navigation meaning.
                        const targetWorkspace = workspaceIndex >= 0 && wrapper
                            ? workspace.modelAt(workspaceIndex) : null
                        if (targetWorkspace) {
                            // KeyNavigation would move the focus here, because Shift turns a keypad
                            // digit into a navigation key; accept the event and move the window.
                            event.accepted = true
                            workspace.moveSurfaceTo(wrapper, targetWorkspace.id)
                            return
                        }
                        if ((event.modifiers & ~Qt.KeypadModifier) === Qt.NoModifier) {
                            if (event.key === Qt.Key_Enter || event.key === Qt.Key_Return) {
                                multitaskview.exit(wrapper)
                            } else if (event.key === Qt.Key_Delete) {
                                wrapper.closeSurface()
                            }
                        }
                    }
                    KeyNavigation.right: (loaderFinished && loadedWindowCount > 0) ? surfaceRepeater.itemAt(rightIndex) : null
                    KeyNavigation.left: (loaderFinished && loadedWindowCount > 0) ? surfaceRepeater.itemAt(leftIndex) : null
                    KeyNavigation.up: (loaderFinished && loadedWindowCount > 0) ? surfaceRepeater.itemAt(upIndex) : null
                    KeyNavigation.down: (loaderFinished && loadedWindowCount > 0) ? surfaceRepeater.itemAt(downIndex) : null
                    KeyNavigation.tab: (loaderFinished && loadedWindowCount > 0) ? surfaceRepeater.itemAt((index + 1) % surfaceRepeater.count) : null
                    KeyNavigation.backtab: (loaderFinished && loadedWindowCount > 0) ? surfaceRepeater.itemAt((index + surfaceRepeater.count - 1) % surfaceRepeater.count) : null

                    Control {
                        id: titleBox
                        anchors {
                            bottom: parent.bottom
                            horizontalCenter: parent.horizontalCenter
                            margins: 10
                        }
                        width: Math.min(implicitContentWidth + 2 * padding, parent.width)
                        padding: 10
                        visible: surfaceItemDelegate.state === "taskview" && wrapper.shellSurface.title !== ""

                        contentItem: Text {
                            text: wrapper.shellSurface.title
                            elide: Qt.ElideRight
                            font: D.DTK.fontManager.t6
                        }
                        background: Item {
                            Rectangle {
                                id: bgRect
                                anchors.fill: parent
                                color: Qt.rgba(16, 16, 16, .1)
                                radius: root.multitaskview.desktop.config.titleBoxCornerRadius
                            }
                            Blur {
                                anchors.fill: bgRect
                                effectConfig: root.multitaskview.desktop.config
                                radius: root.multitaskview.desktop.config.titleBoxCornerRadius
                            }
                            Border {
                                anchors.fill: parent
                                radius: root.multitaskview.desktop.config.titleBoxCornerRadius
                                insideColor: Qt.rgba(255, 255, 255, 0.05)
                            }
                        }
                    }
                }
                onItemAdded: loadedWindowCount++
                onItemRemoved: loadedWindowCount--
            }
        }

        Loader {
            active: surfaceModel.count === 0
            anchors.centerIn: parent
            sourceComponent: Control {
                id: emptyWindowHint
                width: 200
                height: 50
                padding: 10
                Behavior on opacity {
                    enabled: state !== "partial" && root.enableAnimation
                    OpacityAnimator {
                        duration: root.multitaskview.desktop.config.multitaskviewAnimationDuration
                        easing.type: root.multitaskview.desktop.config.multitaskviewEasingCurveType
                    }
                }
                state: multitaskview.state
                states: [
                    State {
                        name: "initial"
                        PropertyChanges {
                            emptyWindowHint {
                                opacity: 0
                            }
                        }
                    },
                    State {
                        name: "partial"
                        PropertyChanges {
                            emptyWindowHint {
                                opacity: multitaskview.taskviewVal
                            }
                        }
                    },
                    State {
                        name: "taskview"
                        PropertyChanges {
                            emptyWindowHint {
                                opacity: 1
                            }
                        }
                    }
                ]
                opacity: multitaskview.taskviewVal
                contentItem: Text {
                    text: qsTr("No windows")
                    font: D.DTK.fontManager.t4
                    elide: Qt.ElideRight
                    anchors.fill: parent
                    horizontalAlignment: Qt.AlignHCenter
                    verticalAlignment: Qt.AlignVCenter
                }
                background: Item {
                    Rectangle {
                        id: hintBgRect
                        anchors.fill: parent
                        color: Qt.rgba(16, 16, 16, .1)
                        radius: root.multitaskview.desktop.config.titleBoxCornerRadius
                    }
                    Blur {
                        anchors.fill: hintBgRect
                        effectConfig: root.multitaskview.desktop.config
                        radius: root.multitaskview.desktop.config.titleBoxCornerRadius
                    }
                    D.BoxShadow {
                        anchors.fill: parent
                        visible: true
                        cornerRadius: root.multitaskview.desktop.config.titleBoxCornerRadius
                        shadowColor: Qt.rgba(0, 0, 0, 0.15)
                        shadowOffsetY: 8
                        shadowBlur: 20
                        hollow: true
                    }
                    Border {
                        anchors.fill: parent
                        radius: root.multitaskview.desktop.config.titleBoxCornerRadius
                        insideColor: Qt.rgba(255, 255, 255, 0.05)
                    }
                }
            }
        }

        TapHandler {
            acceptedButtons: Qt.LeftButton
            onTapped: {
                multitaskview.exit()
            }
        }
    }
    Keys.onPressed: function (event) {
        const modifiers = event.modifiers & ~Qt.KeypadModifier
        if (modifiers === Qt.NoModifier) {
            if (event.key === Qt.Key_Home) {
                windowLoader.item.itemAt(0)?.forceActiveFocus()
            } else if (event.key === Qt.Key_End) {
                windowLoader.item.itemAt(windowLoader.item.count - 1)?.forceActiveFocus()
            } else if (event.key === Qt.Key_Escape) {
                multitaskview.exit()
            }
        } else if (modifiers === Qt.AltModifier) {
            if (event.key === Qt.Key_Minus && root.multitaskview.desktop.workspace.count > 1) {
                root.multitaskview.desktop.workspace.removeModel(root.multitaskview.desktop.workspace.currentIndex)
            } else if ((event.key === Qt.Key_Equal || event.key === Qt.Key_Plus) && root.multitaskview.desktop.workspace.count < root.multitaskview.desktop.config.maxWorkspace) {
                root.multitaskview.desktop.workspace.createModel()
                root.multitaskview.desktop.workspace.switchTo(root.multitaskview.desktop.workspace.count - 1)
            }
        }
    }
    KeyNavigation.tab: (loaderFinished && loadedWindowCount > 0) ? windowLoader.item.itemAt(0) : null
    KeyNavigation.backtab: (loaderFinished && loadedWindowCount > 0) ? windowLoader.item.itemAt(loadedWindowCount - 1) : null
    KeyNavigation.right: (loaderFinished && loadedWindowCount > 0) ? windowLoader.item.itemAt(0) : null
    KeyNavigation.left: (loaderFinished && loadedWindowCount > 0) ? windowLoader.item.itemAt(loadedWindowCount - 1) : null
    KeyNavigation.down: (loaderFinished && loadedWindowCount > 0) ? windowLoader.item.itemAt(0) : null
    KeyNavigation.up:  (loaderFinished && loadedWindowCount > 0) ? windowLoader.item.itemAt(loadedWindowCount - 1) : null

    Component.onCompleted: {
        surfaceModel.calcLayout()
        forceActiveFocus()
    }
}
