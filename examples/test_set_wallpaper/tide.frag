// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#version 440
#extension GL_GOOGLE_include_directive : require
#define TIDE_INPUTS
#include "inputs.glsl"
float hash(vec2 p) {
    vec3 h = fract(p.xyx * vec3(0.1031, 0.11369, 0.13787));
    h += dot(h, h.yzx + 19.19);
    return fract((h.x + h.y) * h.z);
}
float noise(vec2 p) {
    vec2 a = floor(p), b = fract(p);
    b = b*b*(3.0-2.0*b);
    return mix(mix(hash(a), hash(a+vec2(1,0)), b.x), mix(hash(a+vec2(0,1)), hash(a+1.0), b.x), b.y);
}

void main()
{
    vec2 uv = qt_TexCoord0;
    vec2 p = (uv - 0.5) * aspect();
    float t = time * parameters.y;
    float h = uv.y - 0.604;
    vec2 drift = center() - 0.5;

    // A local civil-day cycle: east at 06:00, zenith at noon, west at 18:00.
    float phase = (daytime - 0.25) * 6.2831853;
    float elevation = sin(phase);
    float light = smoothstep(-0.27, 0.30, elevation);
    float twilight = 1.0 - smoothstep(0.02, 0.43, abs(elevation));
    float night = 1.0 - smoothstep(-0.48, -0.21, elevation);
    float extent = min(0.62, aspect().x * 0.34);
    vec2 sun = vec2(-cos(phase)*extent, 0.104 - 0.245*elevation);
    vec2 moon = vec2(-sun.x, 0.104 + 0.224*elevation);
    float r = length(p - sun);
    vec2 lunar = (p - moon) / 0.059;
    float m = length(lunar);
    vec3 warm = mix(vec3(0.93,0.48,0.53), vec3(1.0,0.42,0.14), parameters.x);
    vec3 upper = mix(vec3(0.013,0.024,0.090), vec3(0.055,0.28,0.57), light);
    vec3 horizon = mix(vec3(0.14,0.22,0.39), vec3(0.79,0.93,0.97), light);
    horizon = mix(horizon, warm, twilight * 0.90);
    vec3 sunColor = mix(vec3(1.0,0.94,0.77),warm,twilight);
    float sunUp = smoothstep(-0.23,0.0,elevation);
    vec3 sky;
    if (h <= 0.0) {
        sky = mix(upper, horizon, smoothstep(-0.44,0.0,h));
        sky += vec3(0.21,0.046,0.11) * twilight * exp(-6.0*abs(h+0.16));
        if (night > 0.0) {
            vec2 stars = p * 75.0;
            float id = hash(floor(stars));
            float point = 1.0 - smoothstep(0.0,0.091,length(fract(stars)-0.5));
            sky += night*step(0.946,id)*point*(0.47+0.19*sin(t+id*617.0));
        }
        float clouds = noise(vec2(p.x*4.0 + t*0.014 + drift.x*0.15,uv.y*32.0)) * 0.72
                     + noise(vec2(p.x*9.0+t*0.025,uv.y*80.0))*0.28;
        sky += (0.04+0.14*light)*smoothstep(0.42,0.82,clouds)*smoothstep(0.16,0.56,uv.y)
             * mix(vec3(0.94,0.97,1.0), vec3(1.0,0.73,0.6),twilight);
        sky += sunColor * (0.28*exp(-7.0*r)+0.49*exp(-19.0*r)) * sunUp;
        sky = mix(sky,vec3(1.0,0.97,0.84),1.0-smoothstep(0.044,0.046,r));
        if (night > 0.0) {
            sky += night * vec3(0.16,0.28,0.56) * (exp(-0.45*m) + 0.25*exp(-2.0*abs(m-1.0)));
            if (m < 1.04) {
                float z = sqrt(max(0.0,1.0-m*m));
                float sunlight = smoothstep(-0.05,0.08,dot(vec3(lunar,z),vec3(-0.85,-0.26,0.36)));
                float maria = 0.65*noise(lunar*4.1) + 0.35*noise(lunar*13.5);
                vec3 disk = mix(vec3(0.095,0.16,0.31),vec3(0.99,0.97,0.83),sunlight);
                disk *= 0.79 + 0.22*maria + 0.08*z;
                sky = mix(sky,disk,night*(1.0-smoothstep(0.97,1.02,m)));
            }
        }
        for (int i=0; i<3; ++i) {
            float k = float(i);
            float x = p.x * (3.0+k) + k*18.6 + drift.x*k*0.11;
            float ridge = 0.078*noise(vec2(x,3.2)) + 0.032*noise(vec2(x*3.0,1.5)) + 0.009*noise(vec2(x*12.0,1.3));
            ridge *= smoothstep(0.035,0.72,abs(p.x)) * 1.12;
            ridge *= mix(0.24,1.0,smoothstep(0.0,0.18,abs(abs(p.x)-extent)));
            vec3 rock = mix(vec3(0.022,0.045,0.114),horizon*0.6,light*(1.0-0.4*k));
            sky = mix(sky,rock,smoothstep(-0.002,0.002,h+ridge-0.022*k));
        }
    } else {
        float z = h + 0.042;
        vec2 sea = vec2(p.x*5.0/z, 36.0*log(z)) + drift*0.8;
        float waves = noise(sea + vec2(t*0.35,t*0.77)) * 0.65 + noise(sea*2.6-vec2(t*0.25,t))*0.35;
        float dx = p.x + (waves-0.5)*(0.28+0.86*h);
        float sunPath = exp(-abs(dx-sun.x)/(0.031+z*0.12));
        float moonPath = exp(-abs(dx-moon.x)/(0.018+z*0.09));
        sky = mix(horizon*vec3(0.57,0.70,0.86),mix(vec3(0.005,0.023,0.066),vec3(0.015,0.18,0.29),light),sqrt(h*2.38));
        sky += vec3(0.18,0.25,0.32)*(waves-0.48)*(0.45+light*0.55);
        vec3 reflection = sunUp*sunColor*sunPath + night*vec3(0.58,0.74,0.97)*moonPath;
        sky += reflection*(0.47+parameters.z*2.8*smoothstep(0.43,0.66,waves));
    }
    sky += (hash(gl_FragCoord.xy)-0.5)*0.018;
    fragColor = vec4(sky,1.0)*qt_Opacity;
}
