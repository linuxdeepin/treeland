// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#version 440
#extension GL_GOOGLE_include_directive : require
#define RAIN_INPUTS
#include "inputs.glsl"
layout(binding = 1) uniform sampler2D texture0;

vec3 seed(vec2 cell)
{
    vec3 h = fract(cell.xyx * vec3(0.1031,0.1030,0.0973));
    h += dot(h, h.yzx + 33.33);
    return fract((h.xxy + h.yzz) * h.zyx);
}

float fog(vec2 p)
{
    vec2 i = floor(p), u = fract(p);
    u = u*u*(3.0-2.0*u);
    return mix(mix(seed(i).x, seed(i+vec2(1,0)).x, u.x),
               mix(seed(i+vec2(0,1)).x, seed(i+1.0).x, u.x), u.y);
}

// Blend the surfaces before shading: meeting drops share a meniscus, not two rims.
// xy is the local surface slope, z the radius, w the signed height above the glass.
void joinDrop(inout vec4 surface, vec2 q, float radius)
{
    float rr = dot(q,q);
    if (rr > 1.6) return;
    float height = (1.0-rr)*radius;
    float k = 0.48 * min(surface.z,radius);
    float weight = clamp(0.5 + 0.5*(height-surface.w)/k, 0.0, 1.0);
    surface = mix(surface,vec4(q,radius,height),weight);
    surface.w += k*weight*(1.0-weight);
}

vec4 lens(vec4 surface)
{
    float rr = 1.0-surface.w/surface.z;
    if (rr > 1.15) return vec4(0.0);
    vec2 q = surface.xy;
    float z = sqrt(max(0.0, 1.0-rr));
    float mask = 1.0-smoothstep(0.89,1.12,rr);
    vec2 glint = (q + vec2(0.31,0.57))*vec2(0.75,1.4);
    float shine = exp(-100.0*dot(glint,glint));
    float lower = smoothstep(0.0,0.7,q.y+0.22*q.x);
    float caustic = exp(-42.0*(rr-0.64)*(rr-0.64))*lower;
    float rim = smoothstep(0.56,0.99,rr);
    vec2 normal = q + vec2(0.0,0.1*z);
    return mask*vec4(-normal*surface.z*(0.6+2.6*z),
                     0.93*shine + 0.38*caustic - 0.22*rim + 0.06*q.y, 1.0);
}

void beads(inout vec4 surface, vec2 p, float scale, float density, float wet)
{
    vec2 g = p*scale;
    vec3 rnd = seed(floor(g)+scale);
    if (rnd.z > density) return;
    float size = (0.042+0.104*pow(rnd.x,4.0))*(1.0-0.93*wet);
    vec2 offset = seed(floor(g)-scale).xy;
    vec2 q = (fract(g)-mix(vec2(0.23),vec2(0.77),offset))/size;
    q.y *= 0.95+0.12*rnd.y;
    q.x += 0.085*q.y*q.y*(rnd.y-0.5);
    joinDrop(surface,q,size/scale);
}

void rivulet(inout vec4 surface, inout vec4 stain, vec2 p, float scale, float speed)
{
    vec2 g = p*scale;
    float lane = seed(vec2(floor(g.x),scale)).y;
    float travel = time * speed * (0.78+lane*0.44) + 59.0*lane;
    float row = floor((g.y-travel+0.38)/3.9);
    vec3 rnd = seed(vec2(floor(g.x)+scale,row));
    if (rnd.x > parameters.z*1.05) return;

    // Cubic B-spline displacement keeps acceleration continuous. Its derivative
    // is a weighted average of knot differences, so speed stays within ±50%.
    float rate = 0.65 + 0.6*rnd.y;
    float t = travel*rate + rnd.z*37.0;
    vec2 knot = vec2(floor(t), rnd.z*91.0 + lane);
    float a = seed(knot-vec2(1,0)).x;
    float b = seed(knot).x;
    float c = seed(knot+vec2(1,0)).x;
    float d = seed(knot+vec2(2,0)).x;
    float u = fract(t), v = 1.0-u;
    float drift = (a*v*v*v + b*(4.0-6.0*u*u+3.0*u*u*u)
                 + c*(4.0-6.0*v*v+3.0*v*v*v) + d*u*u*u)/6.0;
    float slope = 0.4*rate*mix(mix(b-a,c-b,0.5+0.5*u), mix(c-b,d-c,0.5*u), u);
    float head = 3.9*row + travel + 2.86 + 0.4*(rnd.x+drift-1.0);
    float past = head-g.y;
    if (past < -0.24 || past > 2.81) return;
    float bend = sin(g.y*3.3 + rnd.z*30.0)*0.032 + sin(g.y*13.0+lane*23.0)*0.009;
    float x = fract(g.x) - (0.26 + 0.48*rnd.y + bend);
    float radius = 0.031 + 0.059*pow(rnd.z,3.0);
    float width = radius*(0.57+0.19*sin(19.0*g.y+lane*92.0));
    float wet = smoothstep(0.0,0.12,past)*(1.0-smoothstep(0.15,2.78,past));
    float path = (1.0-smoothstep(0.27,1.32,abs(x)/width))*wet;
    vec2 q = vec2(x,-past)/radius;
    q.y *= 0.78 - 0.13*slope;
    q.x *= 1.0-0.21*clamp(q.y,-1.0,1.0);
    joinDrop(surface,q,radius/scale);
    if (wet > 0.01) {
        vec3 bead = seed(floor(g*vec2(1.0,4.0)));
        vec2 pos = vec2(x+radius*(bead.x-0.5), (fract(g.y*4.0)-0.32-0.34*bead.y)*0.25);
        float size = (0.008+0.028*bead.z*bead.z)*wet;
        joinDrop(surface,pos/size,size/scale);
    }
    stain += (1.0-stain.w)*vec4(-x*0.42/scale,0.0,0.015,0.85)*path;
}

float stroke(vec2 p, vec4 a, vec4 b)
{
    float age = time-a.z;
    if (b.w < 0.5 || age < 0.0 || age > 2.6 || a.z-b.z > 0.16) return 0.0;
    vec2 ab = (a.xy-b.xy)*aspect();
    vec2 v = p-b.xy*aspect();
    float u = clamp(dot(v,ab)/max(dot(ab,ab),0.000001),0.0,1.0);
    float dist = length(v-ab*u);
    return (1.0-smoothstep(0.028,0.072,dist))*(1.0-smoothstep(0.35,2.6,age));
}

float wipeMask(vec2 p)
{
    if (trail1.w == 0.0 || time-trail0.z > 2.6) return 0.0;
    float mask = stroke(p,trail0,trail1);
    mask = max(mask,stroke(p,trail1,trail2));
    mask = max(mask,stroke(p,trail2,trail3));
    mask = max(mask,stroke(p,trail3,trail4));
    mask = max(mask,stroke(p,trail4,trail5));
    mask = max(mask,stroke(p,trail5,trail6));
    mask = max(mask,stroke(p,trail6,trail7));
    mask = max(mask,stroke(p,trail7,trail8));
    mask = max(mask,0.82*stroke(p,trail8,trail9));
    mask = max(mask,0.54*stroke(p,trail9,trail10));
    return max(mask,0.26*stroke(p,trail10,trail11));
}

void main()
{
    vec2 uv = qt_TexCoord0;
    vec2 p = uv*aspect();
    float cloud = fog(p*3.65+3.1)*0.67 + fog(p*11.4)*0.33;
    float grain = seed(floor(gl_FragCoord.xy)).x - 0.5;
    float wipe = wipeMask(p+0.005*vec2(grain,cloud-0.5));
    vec4 surface = vec4(0.0,0.0,1.0,-1.0);
    vec4 stain = vec4(0.0);
    rivulet(surface,stain,p,6.8,parameters.y*0.67);
    rivulet(surface,stain,p+0.29,10.6,parameters.y*0.51);
    beads(surface,p+0.74,15.4,parameters.z*0.22,stain.w);
    beads(surface,p,36.6,parameters.z*0.77,stain.w);
    beads(surface,p+0.18,84.2,parameters.z*cloud,stain.w);
    vec4 d = lens(surface);
    d += (1.0-d.w)*stain;
    d *= 1.0-wipe;
    float density = parameters.w * (0.45+0.88*cloud);
    float mist = density*(1.0-d.w)*(1.0-wipe);
    vec2 st = uv + d.xy*parameters.x/aspect();
    vec2 blur = 0.0105*mist/aspect();
    vec4 photo = texture(texture0,st);
    if (blur.y*resolution.y > 0.35) {
        vec2 tap = vec2(0.96,0.28);
        photo *= 0.16;
        for (int i=0; i<12; ++i) {
            photo += 0.07*texture(texture0,st+tap*blur*(0.23+0.076*float(i)));
            tap = mat2(-0.737,0.676,-0.676,-0.737)*tap;
        }
    }
    // Reflections are fixed to the pane. Wiping reveals detail without dimming the image.
    float stripe = p.x+0.31*p.y;
    float skylight = 0.038*exp(-15.0*abs(stripe-0.32))+0.026*exp(-10.0*abs(stripe-0.58));
    float haze = density*(0.083+0.047*(1.0-uv.y));
    photo.rgb = mix(photo.rgb, photo.a*vec3(0.78,0.86,0.94), haze);
    photo.rgb += photo.a*(d.z*vec3(0.94,0.97,1.0)+skylight+grain*mist*0.043);
    fragColor = photo*qt_Opacity;
}
