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

    function updateSoftwareCursor() {
        if (output)
            output.forceSoftwareCursor = forceSoftwareCursor
    }

    onOutputChanged: updateSoftwareCursor()
    onForceSoftwareCursorChanged: updateSoftwareCursor()

    cursorDelegate: Cursor {
        id: cursorItem

        required property QtObject outputCursor
        readonly property point rawPosition: parent.mapFromGlobal(cursor.position.x, cursor.position.y)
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
        x: position.x - hotSpot.x
        y: position.y - hotSpot.y
        visible: valid && outputCursor.visible
        OutputLayer.enabled: true
        OutputLayer.keepLayer: true
        OutputLayer.outputs: [screenViewport]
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
            workspace: WaylandServer.workspace?.current ?? null
            readonly property var config: workspace?.workspaceManager.config
            readonly property bool loopPlayback: config?.wallpaperPlayback === "loop"
            readonly property bool covered: !!config?.wallpaperPauseOnMaximized
                    && (hasCover(workspace) || hasCover(workspace.workspaceManager.showOnAllWorkspaceModel))
            play: loopPlayback && !covered
                  && WaylandServer.currentMode !== WaylandServer.CurrentMode.LockScreen
            onCoveredChanged: {
                if (covered)
                    wallpaper.forcePlay(false)
            }

            function hasCover(model) {
                for (const window of model.windows) {
                    if (window.ownsOutput === rootOutputItem.treelandOutput && window.visible && !window.minimized
                            && (window.surfaceState === SurfaceWrapper.State.Maximized
                                || window.surfaceState === SurfaceWrapper.State.Fullscreen))
                        return true
                }
                return false
            }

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
                    if (!wallpaper.loopPlayback && !wallpaper.covered)
                        wallpaper.slowDown()
                }

                function onStartLockscreened(output, showAnimation) {
                    if (output !== rootOutputItem.output) {
                        return;
                    }

                    wallpaper.state = showAnimation ? "ScaleTo1.2" : "ScaleWithoutAnimation"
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
