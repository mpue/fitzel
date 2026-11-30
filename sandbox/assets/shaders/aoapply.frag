#version 330 core

// Ambient occlusion, laid onto the HDR frame BEFORE the temporal resolve.
//
// The composite used to multiply it into the resolved picture. But the AO is
// worked out from this frame's depth, and with TAA that depth is jittered: every
// frame the occlusion along a silhouette moved by a fraction of a pixel, and laid
// on after the resolve nothing averaged it -- the AO's edges shimmered while
// everything around them stood still. Here the resolve averages it with the rest.
//
// The AO is half resolution. Brought up with one bilinear tap it smeared the
// occlusion of whatever stood behind a silhouette over the silhouette itself --
// a dark rim round a pole against a wall. Of the four AO texels around a pixel,
// this weighs each by how close its depth is to the pixel's own, so occlusion
// stays on the surface it belongs to.
//
// And it follows the sun: AO describes how much SKY a point sees, and in full sun
// the sky is a small part of what lights it. Darkening everything by it put grey
// halos into sunlit corners and made a bright day look dirty. So where the
// cascades say the sun reaches, only the ambient's share of the light
// (uAoSunlitShare) is occluded; in shade, all of it.

in vec2 vNdc;
out vec4 FragColor;

uniform sampler2D uHdr;        // the lit frame, linear HDR
uniform sampler2D uAO;         // half resolution, already denoised
uniform sampler2D uDepth;      // full-resolution depth
uniform vec2  uAoSize;         // the AO target, in texels
uniform float uNear;
uniform float uFar;
uniform int   uOrtho;          // 1: orthographic view -- the depth buffer is linear already
uniform float uAoStrength;
uniform float uAoSunlitShare;  // 1 = occlude everything alike
uniform vec3  uAoSunDir;
uniform mat4  uInvViewProj;

#include "sunshadow.glsl"

float linearDepth(float d) {
    d = d * 2.0 - 1.0;
    if (uOrtho == 1) return uNear + (d * 0.5 + 0.5) * (uFar - uNear);
    return (2.0 * uNear * uFar) / (uFar + uNear - d * (uFar - uNear));
}

void main() {
    vec2  uv = vNdc * 0.5 + 0.5;
    vec4  c  = texture(uHdr, uv);
    float d  = texture(uDepth, uv).r;
    if (d >= 1.0 || uAoStrength <= 0.0) { FragColor = c; return; }   // sky: nothing to occlude
    float z0 = linearDepth(d);

    // The four AO texels around this pixel: bilinear weight times depth
    // agreement. The tolerance grows with distance, where one texel spans more
    // depth; a pixel whose four neighbours all disagree (a thin thing in front
    // of a far wall) takes the closest of them.
    vec2  t = uv * uAoSize - 0.5;
    vec2  b = floor(t);
    vec2  f = t - b;
    float sum = 0.0, wsum = 0.0;
    float best = 1.0, bestDz = 1e30;
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 2; ++i) {
            vec2  tuv = (b + vec2(float(i), float(j)) + 0.5) / uAoSize;
            float a   = texture(uAO, tuv).r;
            float dz  = abs(linearDepth(texture(uDepth, tuv).r) - z0);
            float rel = dz / max(0.02 * z0, 0.02);
            float wb  = (i == 0 ? 1.0 - f.x : f.x) * (j == 0 ? 1.0 - f.y : f.y);
            float w   = wb / (1.0 + rel * rel);
            sum  += a * w;
            wsum += w;
            if (dz < bestDz) { bestDz = dz; best = a; }
        }
    }
    float aoTex = (wsum > 1e-3) ? sum / wsum : best;

    float strength = uAoStrength;
    if (uAoSunlitShare < 0.999) {
        vec4 wp = uInvViewProj * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
        wp /= wp.w;
        float sunlit = 1.0 - sunShadow(wp.xyz, normalize(uAoSunDir), 2.0);
        strength *= mix(1.0, uAoSunlitShare, sunlit);
    }
    float ao = mix(1.0, aoTex, strength);
    FragColor = vec4(c.rgb * ao, c.a);
}
