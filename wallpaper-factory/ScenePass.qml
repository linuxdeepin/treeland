// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick

ShaderEffect {
    id: effect

    required property QtObject scene
    required property var settings
    required property var texture0
    fragmentShader: settings.source ?? ""
    // Qt 6.8 can leave status at Uncompiled on a cache hit for a previously rendered QSB.
    readonly property bool valid: GraphicsInfo.api !== GraphicsInfo.Software
                                  && fragmentShader.toString() !== "" && status !== ShaderEffect.Error
    readonly property vector4d parameters: {
        const values = settings.parameters
        return values ? Qt.vector4d(values[0], values[1], values[2], values[3]) : emptyPoint
    }
    readonly property vector2d resolution: scene.resolution
    readonly property real daytime: scene.daytime
    readonly property bool animated: !!settings.animated
    readonly property real time: animated ? scene.time : 0
    readonly property bool tracksPointer: !!settings.pointer
    readonly property vector2d pointer: tracksPointer ? scene.pointer : Qt.vector2d(0, 0)
    readonly property real pointerActive: tracksPointer ? scene.pointerActive : 0
    readonly property bool interactive: tracksPointer && animated && !!settings.presses
    readonly property vector4d emptyPoint: Qt.vector4d(0, 0, 0, 0)
    property vector4d press0
    property vector4d press1
    property vector4d press2
    property vector4d press3
    property vector4d press4
    property vector4d press5
    property vector4d trail0
    property vector4d trail1
    property vector4d trail2
    property vector4d trail3
    property vector4d trail4
    property vector4d trail5
    property vector4d trail6
    property vector4d trail7
    property vector4d trail8
    property vector4d trail9
    property vector4d trail10
    property vector4d trail11

    function resetWake() {
        trail0 = trail1 = trail2 = trail3 = emptyPoint
        trail4 = trail5 = trail6 = trail7 = emptyPoint
        trail8 = trail9 = trail10 = trail11 = emptyPoint
    }
    function clearHistory() {
        press0 = press1 = press2 = press3 = press4 = press5 = emptyPoint
        resetWake()
    }
    onInteractiveChanged: clearHistory()
    onFragmentShaderChanged: clearHistory()
    onTracksPointerChanged: resetWake()
    onAnimatedChanged: resetWake()
    onPointerActiveChanged: if (pointerActive) resetWake()
    onTimeChanged: if (animated && pointerActive) sampleMotion()
    Connections {
        target: effect.scene
        function onClearHistory() { effect.clearHistory() }
        function onPress(x, y) {
            if (!effect.interactive || effect.scene.paused || effect.scene.rate <= 0) return
            effect.press5 = effect.press4; effect.press4 = effect.press3; effect.press3 = effect.press2
            effect.press2 = effect.press1; effect.press1 = effect.press0
            effect.press0 = Qt.vector4d(x, y, effect.time, 1)
        }
    }
    function sampleMotion() {
        if (trail0.w && time - trail0.z < 0.064) return
        if (trail0.w && pointer.x === trail0.x && pointer.y === trail0.y) return
        // Start a new stroke at the resting cursor without rejuvenating the previous wake.
        if (trail0.w && time - trail0.z > 0.15) {
            shiftWake(Qt.vector4d(trail0.x, trail0.y, time - 0.064, 1))
        }
        shiftWake(Qt.vector4d(pointer.x, pointer.y, time, 1))
    }
    function shiftWake(next) {
        trail11 = trail10; trail10 = trail9; trail9 = trail8; trail8 = trail7
        trail7 = trail6; trail6 = trail5; trail5 = trail4; trail4 = trail3
        trail3 = trail2; trail2 = trail1; trail1 = trail0; trail0 = next
    }
}
