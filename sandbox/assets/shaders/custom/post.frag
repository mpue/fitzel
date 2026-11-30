#version 330 core

// A custom post-process pass (sandbox CustomShader.hpp, PostChain::setUserPasses).
//
// The user writes one function,
//
//     vec4 effect(vec2 uv) { ... }
//
// called for every pixel of the frame, uv 0..1 from the bottom left. rgb is the
// new colour; alpha is how much of it replaces the picture underneath (1 = all
// of it, 0.5 = half way, 0 = the effect is invisible there) -- a strength that
// costs the user nothing to wire up.
//
// It runs at one of two places in the chain: before the tonemap, where the
// picture is linear HDR (a lamp is 20, a white wall in sun 3) -- the place for
// anything physical (fog, a heat haze, a colour cast that the tonemap should
// still roll off) -- or after it, where it is display values 0..1 (fz_Display
// == 1): the place for a look (a grade, a vignette, scan lines, pixelation).

in vec2 vNdc;
out vec4 FragColor;

uniform sampler2D fz_Scene;       // the frame so far
uniform sampler2D fz_Depth;       // its depth buffer (0 near .. 1 far / sky)
uniform vec2  fz_Resolution;      // pixels
uniform vec2  fz_Texel;           // 1 / fz_Resolution
uniform float fz_Near;
uniform float fz_Far;
uniform int   fz_Ortho;           // 1: orthographic view (depth is linear already)
uniform mat4  fz_InvViewProj;     // clip -> world, this frame's camera
uniform vec3  fz_CameraPos;
uniform int   fz_Display;         // 0: linear HDR (before the tonemap), 1: display values

#include "common.glsl"

// The frame's colour at uv.
vec3 fz_scene(vec2 uv) { return texture(fz_Scene, uv).rgb; }
// The depth buffer's value at uv, and the same as metres from the eye.
float fz_depth(vec2 uv) { return texture(fz_Depth, uv).r; }
float fz_linearDepth(vec2 uv) {
    float d = fz_depth(uv) * 2.0 - 1.0;
    if (fz_Ortho == 1) return fz_Near + (d * 0.5 + 0.5) * (fz_Far - fz_Near);
    return (2.0 * fz_Near * fz_Far) / (fz_Far + fz_Near - d * (fz_Far - fz_Near));
}
// Nothing drawn there but the sky.
bool fz_isSky(vec2 uv) { return fz_depth(uv) >= 1.0; }
// The world position of what is drawn at uv.
vec3 fz_worldPos(vec2 uv) {
    vec4 p = fz_InvViewProj * vec4(uv * 2.0 - 1.0, fz_depth(uv) * 2.0 - 1.0, 1.0);
    return p.xyz / p.w;
}

// @@FITZEL_CUSTOM_POST_CODE@@

void main() {
    vec2 uv = vNdc * 0.5 + 0.5;
    vec3 under = fz_scene(uv);
    vec4 c = effect(uv);
    if (any(isnan(c)) || any(isinf(c))) c = vec4(under, 1.0);
    vec3 col = mix(under, c.rgb, clamp(c.a, 0.0, 1.0));
    // Nothing leaves that the targets cannot hold (see lit.frag's clamp).
    FragColor = vec4(fz_Display == 1 ? clamp(col, 0.0, 1.0) : clamp(col, 0.0, 50000.0), 1.0);
}
