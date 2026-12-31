// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#version 440
#extension GL_GOOGLE_include_directive : require
#define PRESS_INPUTS
#include "inputs.glsl"

float random(float n) { return fract(sin(n*78.233)*43758.5453); }

// Polar sectors keep the cost independent of the number of sparks.
float sparks(vec2 delta, float age, float radius, float count, float seed)
{
    float theta = atan(delta.y,delta.x+0.00001) / 6.2831853 + 0.5;
    float sector = floor(theta*count);
    float jitter = random(sector+seed);
    float r = length(delta);
    float side = (fract(theta*count)-0.25-0.5*jitter)*6.2831853*r/count;
    float tip = radius*(0.72+0.28*random(sector*3.1+seed));
    float along = tip-r;
    float trail = max(0.0,along)/max(0.002,tip*0.23);
    float core = exp(-abs(along)*260.0);
    float line = exp(-trail*2.0)*smoothstep(-0.002,0.001,along);
    float blink = 0.75+0.25*sin(age*17.0+seed+sector*40.0);
    return (core + line*0.8)*exp(-abs(side)*670.0)*blink;
}

vec3 bloom(vec2 p, vec4 hit)
{
    float age = (time-hit.z)*parameters.y;
    if (hit.w < 0.5 || age < 0.0 || age > 2.8) return vec3(0.0);
    vec2 d = p - hit.xy*aspect();
    d.y -= 0.042*age*age;
    float radius = parameters.x*(1.0-exp(-2.1*age));
    float r = length(d);
    if (r > radius+0.055) return vec3(0.0);
    float seed = 13.0*hit.x+29.0*hit.y+hit.z;
    vec3 hue = 0.65+0.35*cos(6.2831853*(random(seed)+vec3(0.0,0.28,0.57)));
    float outer = sparks(d,age,radius,64.0,seed);
    float inner = sparks(d.yx,age,radius*0.58,37.0,seed+3.4);
    vec3 gold = vec3(1.0,0.69,0.31);
    vec3 light = hue*(outer*2.5+0.086*exp(-28.0*abs(r-radius*0.78)))+gold*inner*2.1;
    light += vec3(1.0,0.92,0.8)*exp(-r*74.0-age*8.0);
    return light*(1.0-smoothstep(0.38,2.8,age));
}

void main()
{
    vec2 uv = qt_TexCoord0;
    vec2 p = uv*aspect();
    vec3 sky = mix(vec3(0.022,0.032,0.095),vec3(0.30,0.125,0.245),uv.y*uv.y);
    vec2 cell = p*67.0;
    float id = random(dot(floor(cell),vec2(47.0,1.0)));
    sky += step(0.94,id)*exp(-length(fract(cell)-0.5)*18.0)*(0.32+0.18*sin(time+id*17.0));
    float height = 0.84-uv.y;
    if (height < 0.0) {
        p.y += height*2.0;
        p.x += 0.036*sin(uv.y*322.0+time)*sin(uv.y*137.0-time*1.5);
    }
    vec3 fire = bloom(p,press0)+bloom(p,press1)+bloom(p,press2)
              + bloom(p,press3)+bloom(p,press4)+bloom(p,press5);
    if (parameters.z > 0.0) {
        float cycle = time*parameters.y/3.45;
        float start = floor(cycle);
        fire += parameters.z*bloom(p,vec4(0.19+0.62*random(start+2.0),
            0.2+0.32*random(start+3.0),start*3.45/parameters.y,1.0));
    }
    vec2 cursor = (uv-pointer)*aspect();
    sky += vec3(0.35,0.17,0.05)*pointerActive*exp(-length(cursor)*38.0);
    if (height < 0.0) {
        sky *= vec3(0.39,0.42,0.55);
        fire *= 0.45+0.32*sin(uv.y*1050.0+time*2.5);
    } else {
        float lot = floor(p.x*62.0);
        float tower = 0.014+0.079*pow(random(lot),3.0);
        if (height < tower) {
            float lamps = step(0.85, random(lot*21.0+floor(uv.y*190.0))) * step(0.55,fract(uv.y*190.0));
            sky = vec3(0.024,0.025,0.069)+vec3(0.58,0.29,0.1)*lamps*step(0.7,fract(p.x*434.0));
            fire *= 0.15;
        }
    }
    fragColor = vec4(sky+fire,1.0)*qt_Opacity;
}
