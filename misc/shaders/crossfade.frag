// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float progress;
    vec4 fromUV;
    vec4 toUV;
} ubuf;

layout(binding = 1) uniform sampler2D fromSource;
layout(binding = 2) uniform sampler2D toSource;

vec4 sampleLayer(sampler2D layer, vec4 transform)
{
    vec2 uv = qt_TexCoord0 * transform.zw + transform.xy;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
        return vec4(0.0);
    return texture(layer, uv);
}

void main()
{
    vec4 fromColor = sampleLayer(fromSource, ubuf.fromUV);
    vec4 toColor = sampleLayer(toSource, ubuf.toUV);
    fragColor = mix(fromColor, toColor, ubuf.progress) * ubuf.qt_Opacity;
}
