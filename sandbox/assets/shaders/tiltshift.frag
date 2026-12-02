#version 330 core

// Tilt-shift: the picture blurred away from a sharp band, as through a tilted
// lens -- what makes a town seen from above look like a model railway. One
// direction of a separable Gaussian; PostChain runs it twice (across, then
// down), on the linear HDR picture before the tonemap, so a bright window or a
// lamp spreads as a bright soft disc instead of a grey smudge.
//
// The width follows tiltCoc() pixel by pixel. A separable blur of varying width
// is not exact -- the second pass reads rows the first blurred a little more or
// less -- but the width changes slowly across the picture, and the error is
// far below what anyone sees in a blur.
//
// Two texels per tap: the bilinear filter reads the weighted middle of a pair
// (Rakos' linear sampling), so 3 sigma costs 1.5 sigma taps a side.

in vec2 vNdc;
out vec4 FragColor;

uniform sampler2D uSrc;
uniform vec2  uTexel;      // 1 / resolution
uniform vec2  uDir;        // (1, 0) across, (0, 1) down
uniform float uTiltBlur;   // full blur radius, pixels at 1080 lines

#include "tiltshift.glsl"

void main() {
    vec2 uv = vNdc * 0.5 + 0.5;
    vec3 c0 = texture(uSrc, uv).rgb;
    // pixels of THIS picture, so 4K blurs as far as 1080p does
    float res   = max(1.0, 1.0 / (uTexel.y * 1080.0));
    float sigma = 0.5 * uTiltBlur * res * tiltCoc(uv);
    if (sigma < 0.3) { FragColor = vec4(c0, 1.0); return; }   // the band: untouched

    float k     = -0.5 / (sigma * sigma);
    int   pairs = min(int(ceil(1.5 * sigma)), 64);
    vec2  stp   = uDir * uTexel;
    vec3  sum   = c0;
    float wsum  = 1.0;
    for (int i = 1; i <= pairs; ++i) {
        float a  = float(2 * i - 1), b = float(2 * i);
        float ga = exp(a * a * k), gb = exp(b * b * k);
        float w  = ga + gb;
        float o  = (a * ga + b * gb) / w;
        sum  += (texture(uSrc, uv + stp * o).rgb + texture(uSrc, uv - stp * o).rgb) * w;
        wsum += 2.0 * w;
    }
    FragColor = vec4(sum / wsum, 1.0);
}
