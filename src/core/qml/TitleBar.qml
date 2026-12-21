// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick.Controls
import QtQuick.Shapes
import Waylib.Server
import Treeland
import org.deepin.dtk 1.0 as D

Control {
    id: root

    required property SurfaceWrapper surface
    readonly property SurfaceItem surfaceItem: surface.surfaceItem
    readonly property bool canToggleMaximize: surface.surfaceState === SurfaceWrapper.State.Maximized || surface.isMaximizable
    readonly property bool noRadius: surface.frameGeometry.radius === 0
    clip: true
    containmentMask: noRadius ? null : titleMask

    FrameInputMask {
        id: titleMask
        geometry: root.surface.frameGeometry
        frameItem: root.surface.frameItem
        target: root
    }
    property D.Palette backgroundColor: D.Palette {
        normal: ("#ffffff")
        normalDark: ("#282828")
    }
    property D.Palette textColor: D.Palette {
        normal: ("#303030")
        normalDark: ("#8c8c8c")
        pressed: ("#0081FF")
        pressedDark: ("#0081FF")
    }
    D.ColorSelector.inactived: !surface.isActivated
    D.ColorSelector.hovered: false

    height: root.surface.desktop?.config.windowTitlebarHeight ?? 30
    width: surfaceItem.width

    // Ensure title bar does not accept keyboard focus
    focusPolicy: Qt.NoFocus

    HoverHandler {
        // block hover events to resizing mouse area, avoid cursor change
        cursorShape: Qt.ArrowCursor
        blocking: true
    }

    // Left mouse button handler
    TapHandler {
        acceptedButtons: Qt.LeftButton
        onTapped: {
            WaylandServer.activateSurface(surface)
        }
        onDoubleTapped: {
            if (root.canToggleMaximize)
                surface.toggleMaximized()
        }
    }

    DragHandler {
        acceptedButtons: Qt.LeftButton
        target: null
        dragThreshold: Qt.styleHints.startDragDistance
        onActiveChanged: {
            if (active)
                surface.moveRequested()
        }
    }

    // Right mouse button handler
    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: {
            surface.windowMenuRequested(eventPoint.position)
        }
    }

    // Touch screen click
    TapHandler {
        acceptedButtons: Qt.NoButton
        acceptedDevices: PointerDevice.TouchScreen
        onDoubleTapped: {
            if (root.canToggleMaximize)
                surface.toggleMaximized()
        }
        onLongPressed: surface.windowMenuRequested(point.position)
    }

    Rectangle {
        id: titlebar
        anchors.fill: parent
        color: root.D.ColorSelector.backgroundColor
        layer.enabled: !root.noRadius
        layer.smooth: !root.noRadius
        opacity: !root.noRadius ? 0 : parent.opacity
        Text {
            readonly property int spacenum: 4
            anchors {
                fill: parent
                leftMargin: spacenum * root.height
                rightMargin: spacenum * root.height
            }
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: surface.shellSurface.title
            elide: Text.ElideRight
            color: root.D.ColorSelector.textColor
            font.family: D.DTK.fontManager.t6.family
            font.pixelSize: D.DTK.fontManager.t6.pixelSize
            font.weight: Font.Medium
        }

        Row {
            anchors {
                verticalCenter: parent.verticalCenter
                right: parent.right
                rightMargin: root.surface.frameGeometry.radius
            }

            Loader {
                objectName: "minimizeBtn"
                sourceComponent: Item {
                    height: root.height
                    width: minimizeBtn.implicitWidth
                    D.WindowButton {
                        id: minimizeBtn
                        icon.name: "window_minimize"
                    textColor: root.textColor
                        height: parent.height
                    focusPolicy: Qt.NoFocus
                    D.ColorSelector.inactived: !surface.isActivated

                    onClicked: {
                        surface.minimize()
                    }
                    }
                }
            }

            Loader {
                id: maxOrWindedBtn
                objectName: "maxOrWindedBtn"
                active: root.canToggleMaximize
                sourceComponent: Item {
                    height: root.height
                    width: maximizeBtn.implicitWidth
                    D.WindowButton {
                        id: maximizeBtn
                        icon.name: surface.shellSurface.isMaximized ? "window_restore" : "window_maximize"
                    textColor: root.textColor
                        height: parent.height
                    focusPolicy: Qt.NoFocus
                    D.ColorSelector.inactived: !surface.isActivated

                    onClicked: {
                        WaylandServer.activateSurface(surface)
                        surface.toggleMaximized()
                    }
                    }
                }
            }

            Loader {
                objectName: "closeBtn"
                sourceComponent: Item {
                    height: root.height
                    width: closeBtn.implicitWidth
                    Rectangle {
                        anchors.fill: closeBtn
                        color: closeBtn.hovered ? "red" : "transparent"
                    }
                    D.WindowButton {
                        id: closeBtn
                        icon.name: "window_close"
                        textColor: root.textColor
                        height: parent.height
                        focusPolicy: Qt.NoFocus
                        D.ColorSelector.inactived: !surface.isActivated

                        onClicked: {
                            surface.closeSurface()
                        }
                    }
                }
            }
        }
    }

    Loader {
        anchors.fill: parent
        active: !root.noRadius
        sourceComponent: FrameClip {
            source: titlebar
            geometry: root.surface.frameGeometry
        }
    }
}
