// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float time;
    vec2 resolution;
    vec2 pointer;
    float pointerActive;
    vec4 parameters;
#ifdef TIDE_INPUTS
    float daytime;
#endif
#if defined(WATER_INPUTS) || defined(PRESS_INPUTS)
    vec4 press0;
    vec4 press1;
    vec4 press2;
    vec4 press3;
    vec4 press4;
    vec4 press5;
#endif
#if defined(WATER_INPUTS) || defined(RAIN_INPUTS)
    vec4 trail0;
    vec4 trail1;
    vec4 trail2;
    vec4 trail3;
    vec4 trail4;
    vec4 trail5;
    vec4 trail6;
    vec4 trail7;
    vec4 trail8;
    vec4 trail9;
    vec4 trail10;
    vec4 trail11;
#endif
};

vec2 center() { return mix(vec2(0.5), pointer, pointerActive); }
vec2 aspect() { return resolution / resolution.y; }
