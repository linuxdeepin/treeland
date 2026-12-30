// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import QtQuick as Quick

Item {
    id: root

    required property QtObject controls
    required property var layers
    property bool paused: false
    property real rate: controls ? 0 : 1
    property real time: 0
    property date wallTime: new Date()
    readonly property real daytime: (wallTime.getHours() * 3600 + wallTime.getMinutes() * 60
                                     + wallTime.getSeconds()) / 86400
    readonly property vector2d resolution: Qt.vector2d(width * Screen.devicePixelRatio,
                                                      height * Screen.devicePixelRatio)
    property vector2d pointer: Qt.vector2d(0, 0)
    property real pointerActive: 0
    signal press(real x, real y)
    signal clearHistory()
    clip: true

    // Only a texture reader starts a new pass. Keep the repeaters' models numeric
    // so editing uniforms doesn't recreate their delegates or erase input history.
    readonly property var plan: {
        const groups = [[]]
        let shaders = 0
        let animated = false
        let clock = false
        if (layers.length > 8) return null
        for (let i = 0; i < layers.length; ++i) {
            const layer = layers[i]
            if (layer.type === "shader" && ++shaders > 4) return null
            if (!layer.visible || layer.opacity <= 0) continue
            if (layer.type === "shader") {
                if (layer.textured) groups.push([])
                if (layer.animated) animated = true
            }
            if (layer.type === "clock") clock = true
            groups[groups.length - 1].push(layer)
        }
        // An empty first pass means either nothing is visible or texture0 has no input.
        return groups[0].length ? { groups, animated, clock } : null
    }

    readonly property bool valid: {
        if (!plan || passes.count !== plan.groups.length) return false
        for (let i = 0; i < passes.count; ++i) {
            if (!passes.itemAt(i)?.valid) return false
        }
        return true
    }

    Repeater {
        id: passes
        model: root.plan?.groups.length ?? 0
        delegate: Item {
            id: pass
            required property int index
            anchors.fill: parent
            readonly property var entries: root.plan?.groups[index] ?? []
            readonly property bool valid: {
                if (!entries.length || items.count !== entries.length) return false
                for (let i = 0; i < items.count; ++i) {
                    if (!items.itemAt(i)?.item?.valid) return false
                }
                return true
            }

            ShaderEffectSource {
                id: lower
                anchors.fill: parent
                sourceItem: pass.index > 0 ? passes.itemAt(pass.index - 1) : null
                hideSource: true
                smooth: true
                // A partially opaque effect blends over the unfiltered lower pass.
                visible: pass.index > 0 && pass.entries[0]?.opacity < 1
                textureSize: Qt.size(Math.max(1, Math.round(root.resolution.x)),
                                     Math.max(1, Math.round(root.resolution.y)))
            }

            Repeater {
                id: items
                model: pass.entries.length
                delegate: Loader {
                    id: entry
                    required property int index
                    readonly property var settings: pass.entries[index] ?? ({})
                    anchors.fill: parent
                    opacity: settings.opacity ?? (settings.type === "clock" ? 0.72 : 1)
                    sourceComponent: {
                        switch (settings.type) {
                        case "image": return photo
                        case "color": return fill
                        case "clock": return clock
                        case "shader": return effect
                        default: return null
                        }
                    }
                    Component {
                        id: photo
                        Quick.Image {
                            source: entry.settings.source ?? ""
                            readonly property bool valid: status === Quick.Image.Ready
                        }
                    }
                    Component {
                        id: fill
                        Rectangle {
                            color: entry.settings.color ?? "transparent"
                            readonly property bool valid: color.a > 0
                        }
                    }
                    Component {
                        id: clock
                        Item {
                            readonly property bool valid: true
                            ClockFace {
                                x: parent.width * (entry.settings.x ?? 0.5) - width / 2
                                y: parent.height * (entry.settings.y ?? 0.115)
                                styleName: entry.settings.style ?? "rolling"
                                now: root.wallTime
                                unit: Math.min(root.height * 0.127, root.width * 0.2)
                                      * (entry.settings.scale ?? 1)
                            }
                        }
                    }
                    Component {
                        id: effect
                        ScenePass {
                            scene: root
                            settings: entry.settings
                            texture0: settings.textured ? lower : null
                        }
                    }
                }
            }
        }
    }

    Timer {
        interval: root.plan?.clock ? 250 : 10000
        running: root.visible && root.valid && root.rate > 0 && !root.paused
        repeat: true
        triggeredOnStart: true
        onTriggered: {
            const current = new Date()
            if (Math.floor(current.getTime()/1000) !== Math.floor(root.wallTime.getTime()/1000))
                root.wallTime = current
        }
    }
    FrameAnimation {
        running: root.visible && root.valid && !root.paused && root.rate > 0 && !!root.plan?.animated
        onTriggered: root.time += frameTime * root.rate
    }
    NumberAnimation {
        id: decelerate
        target: root
        property: "rate"
        to: 0
    }
    Connections {
        target: root.controls
        function onPlayChanged(play) {
            decelerate.stop()
            root.rate = play ? 1 : 0
        }
        function onPlaybackRateChanged(rate) {
            decelerate.stop()
            root.rate = rate
        }
        function onSlowDownChanged(duration) {
            decelerate.duration = duration
            decelerate.restart()
        }
        function onDesktopPressed(x, y) { root.press(x, y) }
        function onPointerPositionChanged(x, y, inside) {
            root.pointer = inside ? Qt.vector2d(x, y) : Qt.vector2d(0, 0)
            root.pointerActive = inside ? 1 : 0
        }
    }
}
