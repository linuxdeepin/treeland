// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick

ShaderEffect {
    required property ShaderEffectSource fromSource
    required property ShaderEffectSource toSource
    property real progress: 0

    // Decorations can extend beyond the window on only one side of the transition.
    x: Math.min(fromSource.x, toSource.x)
    y: Math.min(fromSource.y, toSource.y)
    width: Math.max(fromSource.x + fromSource.width, toSource.x + toSource.width) - x
    height: Math.max(fromSource.y + fromSource.height, toSource.y + toSource.height) - y

    function textureTransform(item: Item): vector4d {
        if (item.width <= 0 || item.height <= 0)
            return Qt.vector4d(-1, -1, 0, 0);
        return Qt.vector4d((x - item.x) / item.width, (y - item.y) / item.height,
                           width / item.width, height / item.height);
    }

    readonly property vector4d fromUV: textureTransform(fromSource)
    readonly property vector4d toUV: textureTransform(toSource)
    fragmentShader: "qrc:/shaders/crossfade.frag.qsb"
}
