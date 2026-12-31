// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick.Controls
import Waylib.Server
import Treeland

OutputItem {
    id: rootOutputItem
    readonly property OutputViewport screenViewport: outputViewport
    // Treeland::Output wrapper, assigned by Output::create().
    property QtObject treelandOutput
    property bool forceSoftwareCursor: false

    devicePixelRatio: output?.scale ?? devicePixelRatio
    hardwareCursorEnabled: !forceSoftwareCursor && !screenViewport.disableHardwareLayers
                           && !screenViewport.offscreen && !rotationAnimator.running

    cursorDelegate: Cursor {
        id: cursorItem

        required property QtObject outputCursor
        readonly property point rawPosition: outputCursor.hardware || !visible
                                             ? Qt.point(0, 0)
                                             : parent.mapFromGlobal(cursor.position.x, cursor.position.y)
        readonly property real effectiveScale: rootOutputItem.devicePixelRatio || 1.0

        // Align cursor position to pixel grid to prevent blur on fractional DPR displays
        function alignToPixelGrid(value) {
            return Math.round(value * effectiveScale) / effectiveScale
        }

        readonly property point position: Qt.point(
            alignToPixelGrid(rawPosition.x),
            alignToPixelGrid(rawPosition.y)
        )

        cursor: outputCursor.cursor
        output: outputCursor.output.output
        // Hardware motion must not dirty the main window's item tree.
        x: outputCursor.hardware || !visible ? 0 : position.x - hotSpot.x
        y: outputCursor.hardware || !visible ? 0 : position.y - hotSpot.y
        visible: valid && outputCursor.visible
        OutputLayer.enabled: visible && !outputCursor.hardware && !rootOutputItem.forceSoftwareCursor
        OutputLayer.keepLayer: true
        OutputLayer.outputs: outputCursor.hardware ? [] : [screenViewport]
        OutputLayer.flags: OutputLayer.Cursor
        OutputLayer.cursorHotSpot: hotSpot

        themeName: WaylandServer.config.cursorThemeName
        sourceSize: Qt.size(WaylandServer.config.cursorSize, WaylandServer.config.cursorSize)
    }

    OutputViewport {
        id: outputViewport

        output: rootOutputItem.output
        devicePixelRatio: parent.devicePixelRatio
        anchors.centerIn: parent

        RotationAnimation {
            id: rotationAnimator

            target: outputViewport
            duration: 200
            alwaysRunToEnd: true
        }

        Timer {
            id: setTransform

            property var scheduleTransform
            onTriggered: treelandOutput.setTransform(scheduleTransform)
            interval: rotationAnimator.duration / 2
        }

        // Rotation requests (protocol or menu) go through
        // Output::rotationOutput(); this handler provides the animation.
        Component.onCompleted: {
            treelandOutput.rotationOutputHandler = function(transform) {
                outputViewport.rotationOutput(transform)
            }
        }

        function rotationAngle(orientation) {
            switch(orientation) {
            case WaylandOutput.R90:
                return 90
            case WaylandOutput.R180:
                return 180
            case WaylandOutput.R270:
                return -90
            default:
                return 0
            }
        }

        function rotationOutput(orientation) {
            setTransform.stop()

            if (!(WaylandServer.config?.animationOutputRotation ?? true)) {
                // Apply the visual value and the real transform together instead
                // of waiting for the half-way timer.
                rotationAnimator.complete()
                rotation = rotationAngle(orientation)
                treelandOutput.setTransform(orientation)
                return
            }

            setTransform.scheduleTransform = orientation
            setTransform.start()
            rotationAnimator.to = rotationAngle(orientation)
            rotationAnimator.from = rotation
            rotationAnimator.start()
        }
    }

    Item {
        clip: true
        anchors.fill: parent
        WallpaperSwitcher {
            id: wallpaper
            readonly property bool enableAnimation: WaylandServer.config?.animationWallpaperScale ?? true

            clip: true
            anchors.fill: parent
            output: rootOutputItem.output
            workspace: WaylandServer.workspace.current

            readonly property int duration: 1000
            states: [
                State {
                    name: "Normal"
                    PropertyChanges {
                        target: wallpaper
                        scale: 1
                    }
                },
                State {
                    name: "Scale"
                    PropertyChanges {
                        target: wallpaper
                        scale: 1.4
                    }
                },
                State {
                    name: "ScaleTo1.2"
                    PropertyChanges {
                        target: wallpaper
                        scale: 1.2
                    }
                },
                State {
                    name: "ScaleWithoutAnimation"
                    PropertyChanges {
                        target: wallpaper
                        scale: 1.4
                    }
                }
            ]

            transitions: [
                Transition {
                    from: "*"
                    to: "Normal"
                    enabled: wallpaper.enableAnimation
                    PropertyAnimation {
                        property: "scale"
                        duration: wallpaper.duration
                        easing.type: Easing.OutExpo
                    }
                },
                Transition {
                    from: "*"
                    to: "Scale"
                    enabled: wallpaper.enableAnimation
                    PropertyAnimation {
                        property: "scale"
                        duration: wallpaper.duration
                        easing.type: Easing.OutExpo
                    }
                },
                Transition {
                    from: "*"
                    to: "ScaleTo1.2"
                    enabled: wallpaper.enableAnimation
                    PropertyAnimation {
                        property: "scale"
                        duration: wallpaper.duration
                        easing.type: Easing.OutExpo
                    }
                },
                Transition {
                    from: "*"
                    to: "ScaleWithoutAnimation"
                    PropertyAnimation {
                        property: "scale"
                        duration: 0
                    }
                }
            ]

            Connections {
                target: WaylandServer
                function onLaunchpadMappedChanged(output, mapped) {
                    if (output !== rootOutputItem.output) {
                        return;
                    }

                    wallpaper.state = mapped ? "Scale" : "Normal"
                }

                function onShowDesktopRequested(output) {
                    if (output !== rootOutputItem.output) {
                        return;
                    }

                    wallpaper.state = "Normal"
                    wallpaper.play = true
                    wallpaper.slowDown()
                }

                function onStartLockscreened(output, showAnimation) {
                    if (output !== rootOutputItem.output) {
                        return;
                    }

                    wallpaper.play = false
                    wallpaper.state = showAnimation ? "ScaleTo1.2" : "ScaleWithoutAnimation"
                }
            }

            Connections {
                target: WaylandServer.config
                function onWallpaperPlaybackChanged() {
                    if (GreeterProxy.isLocked) {
                        return;
                    }

                    wallpaper.forcePlay(WaylandServer.config.wallpaperPlayback === "loop")
                }
            }
        }
    }

    function setTransform(transform) {
        treelandOutput.rotationOutput(transform)
    }

    function setScale(scale) {
        WaylandServer.setOutputScale(rootOutputItem.output, scale)
    }

    function invalidate() {
        screenViewport.invalidate()
    }
}
