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
    property real progress: 0

    signal ready
    signal finished

    x: fromGeometry.x + (toGeometry.x - fromGeometry.x) * progress
    y: fromGeometry.y + (toGeometry.y - fromGeometry.y) * progress
    width: fromGeometry.width + (toGeometry.width - fromGeometry.width) * progress
    height: fromGeometry.height + (toGeometry.height - fromGeometry.height) * progress

    function start() {
        animation.from = progress;
        animation.to = 1;
        animation.duration = Math.round(duration * (1 - progress));
        animation.start();
    }

    function rollback() {
        animation.from = progress;
        animation.to = 0;
        animation.duration = Math.round(duration * progress);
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
            sourceRect = surface.boundingRect;
            scheduleUpdate();
        }
    }

    CrossFade {
        id: blend
        visible: GraphicsInfo.api !== GraphicsInfo.Software
        fromSource: frontEffect
        toSource: backgroundEffect
        // Invert OutCubic to keep the original linear fade over half the duration.
        progress: Math.min(1, 2 * (1 - Math.pow(1 - root.progress, 1 / 3)))
    }

    NumberAnimation {
        id: animation
        target: root
        property: "progress"
        easing.type: Easing.OutCubic

        onFinished: {
            // Defer the signal emission to avoid deleting animation objects in the same callback stack.
            Qt.callLater(function() {
                root.finished();
            })
        }
    }
}
