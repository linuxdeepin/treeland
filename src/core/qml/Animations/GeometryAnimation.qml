// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import Treeland
import Waylib.Server
import QtQuick.Effects

Item {
    id: root

    required property SurfaceWrapper surface
    required property rect fromGeometry
    required property rect toGeometry
    property int duration: 200 * WaylandServer.animationSpeed
    property var enableBlur: false

    signal ready
    signal finished

    x: fromGeometry.x
    y: fromGeometry.y
    width: fromGeometry.width
    height: fromGeometry.height

    function start() {
        animation.start();
    }

    XdgShadow {
        anchors.fill: parent
        visible: surface.visibleDecoration && !surface.noDecoration && surface.shadowVisible
        cornerRadius: surface.presentationFrameGeometry.radius
        shadowBlur: surface.shadowBlurRadius
        shadowOffsetX: surface.shadowOffsetX
        shadowOffsetY: surface.shadowOffsetY
        shadowColor: surface.shadowColor
    }

    Loader {
        active: root.enableBlur
        anchors.fill: parent
        sourceComponent: Blur {
            anchors.fill: parent
            effectConfig: root.surface.desktop?.config ?? WaylandServer.config
            radius: surface.presentationFrameGeometry.radius
        }
    }

    ShaderEffectSource {
        id: backgroundEffect
        visible: !blend.visible

        readonly property real xScale: root.width / surface.width
        readonly property real yScale: root.height / surface.height

        live: true
        sourceItem: surface
        hideSource: true
        sourceRect: surface.boundingRect
        width: sourceRect.width * xScale
        height: sourceRect.height * yScale
        x: sourceRect.x * xScale
        y: sourceRect.y * yScale
    }

    ShaderEffectSource {
        id: frontEffect
        visible: false

        readonly property real xScale: root.width / fromGeometry.width
        readonly property real yScale: root.height / fromGeometry.height

        live: false
        sourceItem: surface
        width: sourceRect.width * xScale
        height: sourceRect.height * yScale
        x: sourceRect.x * xScale
        y: sourceRect.y * yScale

        onScheduledUpdateCompleted: {
            root.ready();
        }

        Component.onCompleted: {
            sourceRect = surface.boundingRect
        }
    }

    CrossFade {
        id: blend
        visible: GraphicsInfo.api !== GraphicsInfo.Software
        fromSource: frontEffect
        toSource: backgroundEffect
    }

    ParallelAnimation {
        id: animation

        // Keep position in sync with size and backdrop sampling on the GUI thread.
        NumberAnimation {
            target: root
            property: "x"
            duration: root.duration
            easing.type: Easing.OutCubic
            from: root.fromGeometry.x
            to: root.toGeometry.x
        }

        NumberAnimation {
            target: root
            property: "y"
            duration: root.duration
            easing.type: Easing.OutCubic
            from: root.fromGeometry.y
            to: root.toGeometry.y
        }

        PropertyAnimation {
            target: root
            property: "width"
            duration: root.duration
            easing.type: Easing.OutCubic
            from: root.fromGeometry.width
            to: root.toGeometry.width
        }

        PropertyAnimation {
            target: root
            property: "height"
            duration: root.duration
            easing.type: Easing.OutCubic
            from: root.fromGeometry.height
            to: root.toGeometry.height
        }

        NumberAnimation {
            target: blend
            property: "progress"
            duration: root.duration / 2
            easing.type: Easing.Linear
            from: 0.0
            to: 1.0
        }

        onFinished: {
            // Defer the signal emission to avoid deleting animation objects in the same callback stack.
            Qt.callLater(function() {
                root.finished();
            })
        }
    }
}
