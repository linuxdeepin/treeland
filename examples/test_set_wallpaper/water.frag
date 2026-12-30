// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#version 440
#extension GL_GOOGLE_include_directive : require
#define WATER_INPUTS
#include "inputs.glsl"
layout(binding = 1) uniform sampler2D texture0;

// xy is the aspect-corrected displacement and z is a small light caustic.
vec3 ripple(vec2 p, vec4 hit)
{
    float age = (time - hit.z) * parameters.y;
    if (hit.w == 0.0 || age < 0.0 || age > 2.8) return vec3(0.0);
    vec2 v = p - hit.xy * aspect();
    float r = length(v);
    float front = r - (0.015 + 0.345 * age);
    float u = front / (0.038 + age * 0.014);
    float envelope = exp(-u*u * (u > 0.0 ? 2.6 : 0.38) - age * 1.05);
    float strength = parameters.x * smoothstep(0.0, 0.055, age) * (1.0 - smoothstep(2.0, 2.8, age));
    float phase = u * 5.7;
    return strength * envelope * vec3(v / max(r, 0.001) * sin(phase) * 0.023, cos(phase) * 0.135);
}

// Travel time varies along the stroke: the oldest part spreads the furthest.
vec3 wake(vec2 p, vec4 a, vec4 b)
{
    float dt = a.z - b.z;
    float elapsed = time - a.z;
    if (b.w < 0.5 || elapsed >= 1.18 || elapsed < 0.0 || dt > 0.155) return vec3(0.0);
    vec2 ab = (a.xy - b.xy) * aspect();
    vec2 v = p - b.xy * aspect();
    float reach = 0.066 + 0.23 * (elapsed + dt);
    if (any(greaterThan(abs(v - 0.5 * ab), 0.5 * abs(ab) + reach))) return vec3(0.0);
    float len = max(length(ab), 0.0001);
    vec2 tangent = ab / len;
    float along = dot(v, tangent);
    float u = clamp(along / len, 0.0, 1.0);
    vec2 radial = v - ab * u;
    float r = length(radial);
    float age = elapsed + dt * (1.0 - u);
    float phase = r - (0.006 + 0.185 * age);
    float spread = 0.013 + 0.014 * age;
    float q = phase / spread;
    float edge = max(0.0, max(-along, along-len));
    float weight = min(1.0, len / 0.035) * exp(-edge*edge / (0.00045 + 0.002 * age));
    float packet = exp(-q*q*(q > 0.0 ? 1.18 : 0.22) - 2.12 * age);
    float amp = parameters.z * packet * weight * (1.0 - smoothstep(0.53,1.18,age));
    float crest = q * 4.45;
    vec2 normal = radial / max(r,0.002);
    return amp * vec3(normal * sin(crest) * 0.012, cos(crest) * (0.061 - 0.044 * normal.y));
}

void main()
{
    vec2 uv = qt_TexCoord0;
    vec2 p = uv * aspect();
    vec3 d = ripple(p,press0) + ripple(p,press1) + ripple(p,press2)
           + ripple(p,press3) + ripple(p,press4) + ripple(p,press5);
    d += wake(p,trail0,trail1) + wake(p,trail1,trail2) + wake(p,trail2,trail3)
       + wake(p,trail3,trail4) + wake(p,trail4,trail5) + wake(p,trail5,trail6)
       + wake(p,trail6,trail7) + wake(p,trail7,trail8) + wake(p,trail8,trail9)
       + wake(p,trail9,trail10) * 0.8 + wake(p,trail10,trail11) * 0.43;
    vec4 color = texture(texture0, uv + d.xy / aspect());
    color.rgb += color.a * d.z * vec3(0.75, 0.92, 1.0);
    fragColor = color * qt_Opacity;
}
