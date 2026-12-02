#version 330 core

// Volumetric fog: ONE box of participating medium, raymarched against the
// scene's depth buffer. Run once per volume, over that volume's proxy box.
//
// This is not the atmospheric fog in lit.frag. That one is a per-pixel closed
// form -- exponential height haze over the whole world, no shape, no shadows,
// and no way to say "the mist sits in THIS archway". This is the other kind: a
// placed volume with an inside and an outside, whose density comes out of an
// animated 3D noise field, and which is marched step by step so the sun can be
// occluded along the way. That is what buys the two things the closed form can
// never have -- structure (banks, wisps, holes drifting through) and shafts.
//
// Output is NOT a finished image: rgb is the light scattered toward the eye and
// a is how much of what is BEHIND this volume survives. Volumes accumulate into
// one buffer back to front under src + dst*srcAlpha, and the buffer is then
// blended over the HDR scene under the same rule. Both are the integration this
// march already did, which is why the operator is the same at both steps.
//
// Runs at a fraction of the pane resolution (see VolumetricFog::Settings) and is
// tent-filtered on the way back up. Fog is low-frequency by nature, so the
// resolution worth paying for here is far below the one the scene needs.

out vec4 FragColor;

uniform sampler2D      uDepth;      // the scene depth, to stop the march
uniform sampler3D      uNoise;      // RGBA: R/G/B value-fBm bands, A worley
uniform sampler2DArrayShadow uShadowMap;  // the sun cascades, for the shafts (compares: 1 = lit)

uniform mat4  uInvViewProj;
uniform vec2  uTargetSize;  // the fog buffer, to turn gl_FragCoord into NDC
uniform vec3  uCamPos;
uniform vec3  uCamFwd;      // for the view depth a cascade is picked by
uniform float uTime;

// --- The volume ------------------------------------------------------------
// The box is the UNIT CUBE under uInvModel, so everything below works in that
// space: |p| <= 0.5 on every axis is inside, whatever the world-space box was
// translated, rotated and scaled to. One inverse-transform of the ray at the top
// pays for the whole march -- no per-sample matrix, and rotation costs nothing.
uniform mat4  uInvModel;
uniform float uEdge;          // fraction of each half-extent that fades to nothing
uniform float uHeightFalloff; // how fast the medium thins toward the box top

// --- The medium ------------------------------------------------------------
uniform float uDensity;       // extinction per metre where the noise is solid
uniform vec3  uColor;         // the fog albedo/tint
uniform float uCoverage;      // noise level below which there is no fog at all

// --- The noise -------------------------------------------------------------
uniform float uNoiseScale;    // world metres -> noise space
uniform float uNoiseVertical; // how much finer the field is vertically
uniform float uDetail;        // how hard the worley band breaks the shape up
uniform float uWarp;          // domain warp: the swirl in the banks
uniform vec3  uWind;          // metres per second the field drifts

// --- Lighting --------------------------------------------------------------
uniform vec3  uSunDir;        // points *towards* the sun (world space)
uniform vec3  uSunDirLocal;   // ..the same step, in the box's space
uniform vec3  uSunColor;
uniform vec3  uAmbient;
uniform float uG;             // Henyey-Greenstein anisotropy
uniform float uSunIntensity;
uniform float uAmbientIntensity;
uniform int   uSelfShadow;    // short march toward the sun (depth inside a bank)
// The frame's point lights scattering in the medium (FogMedium::lampIntensity).
// Same range falloff as the surfaces' (lit.frag), unshadowed.
#define MAX_LAMPS 16
uniform int   uLampCount;
uniform vec3  uLampPos[MAX_LAMPS];
uniform vec3  uLampColor[MAX_LAMPS];
uniform float uLampRange[MAX_LAMPS];
uniform float uLampIntensity;
// The frame's spots, lighting the medium in their cones, marched per step (a
// beam has a hard edge and the shadows of what stands in it). A spot that casts
// reads its cube from the renderer's point-shadow array, at its slot.
#define MAX_SPOTS 8
uniform int   uSpotCount;
uniform vec3  uSpotPos[MAX_SPOTS];
uniform vec3  uSpotDir[MAX_SPOTS];
uniform vec3  uSpotColor[MAX_SPOTS];
uniform float uSpotRange[MAX_SPOTS];      // negative: inverse-square fall-off
uniform float uSpotCosInner[MAX_SPOTS];
uniform float uSpotCosOuter[MAX_SPOTS];
uniform int   uSpotShadowLayer[MAX_SPOTS];
uniform float uSpotShadowBias[MAX_SPOTS];
uniform sampler2DArray uShadowArr;
uniform float uLightStep;     // its step length, in metres

#define MAX_CASCADES 4
uniform mat4  uLightSpace[MAX_CASCADES];
uniform float uCascadeSplits[MAX_CASCADES];
uniform int   uCascadeCount;
uniform int   uShafts;        // sample the cascades at all?

uniform int   uSteps;

const float PI = 3.14159265;

// A direction with no exact zero in it, so the slab test below can divide by it.
vec3 safeDir(vec3 d) {
    return vec3(abs(d.x) < 1e-9 ? 1e-9 : d.x,
                abs(d.y) < 1e-9 ? 1e-9 : d.y,
                abs(d.z) < 1e-9 ? 1e-9 : d.z);
}

float phaseHG(float c, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(1.0 + g2 - 2.0 * g * c, 1.5));
}

// A spot's light arriving at pw, cone, fall-off and shadow as the surfaces get
// it (lit.frag), times the phase toward the eye. The fall-off's inverse-square
// core is softened to a 30 cm bulb: in a medium the singularity is a march
// step away from becoming a white blot.
#include "cubeface.glsl"
vec3 spotsAt(vec3 pw, vec3 rd) {
    vec3 sum = vec3(0.0);
    for (int k = 0; k < uSpotCount; ++k) {
        vec3  d   = pw - uSpotPos[k];                 // light -> sample
        float dst = length(d);
        float R   = abs(uSpotRange[k]);
        if (dst >= R) continue;
        vec3  Ld   = d / max(dst, 1e-4);
        float cone = clamp((dot(Ld, uSpotDir[k]) - uSpotCosOuter[k]) /
                           max(uSpotCosInner[k] - uSpotCosOuter[k], 1e-3), 0.0, 1.0);
        if (cone <= 0.0) continue;
        cone *= cone;
        float att;
        if (uSpotRange[k] >= 0.0) {
            float a = 1.0 - dst / R;
            att = a * a;
        } else {
            float q = dst / R;
            float w = clamp(1.0 - q * q * q * q, 0.0, 1.0);
            att = w * w / max(dst * dst, 0.09);
        }
        if (uSpotShadowLayer[k] >= 0) {
            vec3  f = cubeFaceUv(d);
            float closest = texture(uShadowArr, vec3(f.xy, float(uSpotShadowLayer[k]) * 6.0 + f.z)).r;
            if (dst / R - uSpotShadowBias[k] > closest) continue;
        }
        sum += uSpotColor[k] * (att * cone * phaseHG(dot(rd, -Ld), uG));
    }
    return sum;
}

// Interleaved gradient noise -- the per-pixel offset of the first sample. Without
// it a fixed step lands on the same planes for every pixel and the march shows as
// concentric shells; with it the error becomes a fine dither that the upsample
// tent filter resolves.
float ign(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

// How much of the box a point is inside, `pl` being in unit-cube space: 1 in the
// middle, easing to 0 across the outer `uEdge` of every half-extent. Multiplying
// the three axes keeps the corners from seaming.
float boxFade(vec3 pl) {
    vec3 t = clamp((vec3(0.5) - abs(pl)) / max(vec3(0.5 * uEdge), vec3(1e-4)),
                   0.0, 1.0);
    float e = t.x * t.y * t.z;
    return e * e * (3.0 - 2.0 * e);
}

// The coverage threshold AT THIS HEIGHT -- how high the noise has to reach here
// for there to be fog at all. This is where the vertical thinning lives now, and
// moving it here from a multiply is the difference between a layer with a top
// and a layer with a fade.
//
// Multiplying the density by exp(-k*h) thins every column by the same curve, so
// whatever shape the noise had is still there at every height, just fainter: the
// lid of the fog ends up an analytic surface, perfectly smooth, identical over a
// bank and over a hole. Raising the THRESHOLD instead means the top of the fog
// is a contour of the noise field -- ragged where the field is ragged, higher
// over a bank than over a hole, with peaks that stick out alone. That contour is
// most of what makes a layer read as a body of air rather than as a gradient.
float coverageAt(vec3 pl) {
    float hRel = clamp(pl.y + 0.5, 0.0, 1.0);   // 0 at the box floor, 1 at its lid
    return uCoverage + hRel * uHeightFalloff * 0.55;
}

// World position -> noise space, squashed vertically. One place, because the
// warp band, the shape band and the detail band all have to agree about it --
// three bands squashed by three different amounts is three fields, and the warp
// would drag the shape sideways relative to its own detail.
vec3 noiseCoord(vec3 pw) {
    vec3 p = pw - uWind * uTime;
    p.y *= uNoiseVertical;
    return p * uNoiseScale;
}

// The full medium: three fetches -- a low-frequency vector field that warps the
// lookup (the swirl), the shape band it warps, and a worley band that breaks
// that shape into billows. `pw` is world space (so neighbouring volumes share
// one field), `pl` the box's own (so the walls are the box's).
float density(vec3 pw, vec3 pl) {
    float s = boxFade(pl);
    if (s <= 0.002) return 0.0;
    float cov = coverageAt(pl);
    if (cov >= 1.0) return 0.0;   // above the layer: nothing can clear the bar
    vec3 q = noiseCoord(pw);
    vec3 w = (texture(uNoise, q * 0.30).rgb - 0.5) * uWarp;
    float base  = texture(uNoise, q + w).r;
    float shape = smoothstep(cov, cov + 0.32, base);
    float det   = texture(uNoise, q * 3.1 + w).a;
    // The worley band SCALES the shape rather than being subtracted from it.
    // Subtracting is the cloud recipe, and it is wrong here: a cloud's core sits
    // near 1, so only its fringe is low enough for the subtraction to bite. Fog
    // is a low, wide field whose typical value is already small -- subtract a
    // detail band from that and the whole volume clears, which is what the first
    // version of this did (an empty scene, and every knob in it doing nothing).
    // Scaling keeps the bank and breaks it up instead.
    float f = shape * mix(1.0, det, uDetail);
    return uDensity * f * s;
}

// The same field with the detail bands left out -- one fetch. Used only by the
// light march, where the difference is invisible and the cost is threefold.
float coarseDensity(vec3 pw, vec3 pl) {
    float s = boxFade(pl);
    if (s <= 0.002) return 0.0;
    float cov = coverageAt(pl);
    if (cov >= 1.0) return 0.0;
    float base = texture(uNoise, noiseCoord(pw)).r;
    return uDensity * smoothstep(cov, cov + 0.32, base) * s;
}

// How much sun reaches a point through the fog itself. Three taps toward the
// sun: enough to darken the inside of a bank against its lit rim, which is the
// whole reason to bother -- an evenly lit volume looks like coloured glass.
// The local step is the world step through the same affine map, so the two stay
// on the same point without a matrix per tap.
float selfShadow(vec3 pw, vec3 pl) {
    float sum = 0.0;
    for (int j = 1; j <= 3; ++j) {
        float d = uLightStep * float(j);
        sum += coarseDensity(pw + uSunDir * d, pl + uSunDirLocal * d);
    }
    return exp(-sum * uLightStep);
}

int cascadeFor(float viewDepth) {
    for (int i = 0; i < uCascadeCount; ++i) {
        if (viewDepth < uCascadeSplits[i]) return i;
    }
    return max(uCascadeCount - 1, 0);
}

// Is this point in the sun, according to the same cascades the surfaces use?
// One tap (the sampler's bilinear 2x2 of comparisons), no PCF: the march averages
// dozens of them along the ray and the start offset is dithered per pixel, so the
// filtering happens for free -- a wide kernel here would buy a slower shaft with
// the same edge.
float sunVisibility(vec3 p) {
    if (uShafts == 0 || uCascadeCount == 0) return 1.0;
    int l = cascadeFor(dot(p - uCamPos, uCamFwd));
    vec4 ls = uLightSpace[l] * vec4(p, 1.0);
    vec3 pr = ls.xyz / ls.w * 0.5 + 0.5;
    if (pr.z > 1.0 || any(lessThan(pr.xy, vec2(0.0))) ||
        any(greaterThan(pr.xy, vec2(1.0))))
        return 1.0;   // outside the cascade: unshadowed rather than black
    return texture(uShadowMap, vec4(pr.xy, float(l), pr.z - 0.0015));
}

void main() {
    // NDC from the fragment's own position rather than from a varying: the box
    // is real geometry, so an interpolated clip position would need a perspective
    // divide per pixel to say the same thing, and this needs no varying at all.
    vec2 ndc = (gl_FragCoord.xy / uTargetSize) * 2.0 - 1.0;
    vec2 uv  = ndc * 0.5 + 0.5;

    // The view ray, and how far along it the scene stands. The eye, the
    // near-plane point and the far-plane point are collinear under a perspective
    // projection, so the ray can start at the eye and the depth buffer gives its
    // end.
    vec4 farH = uInvViewProj * vec4(ndc, 1.0, 1.0);
    vec3 rd   = normalize(farH.xyz / farH.w - uCamPos);

    float d = texture(uDepth, uv).r;
    float tScene = 1.0e9;                    // sky: nothing stops the march
    if (d < 1.0) {
        vec4 h = uInvViewProj * vec4(ndc, d * 2.0 - 1.0, 1.0);
        tScene = length(h.xyz / h.w - uCamPos);
    }

    // The ray in the box's own space. rdl is deliberately NOT re-normalised: it
    // is the image of a one-metre world step, so `t` below stays in metres and
    // the density, which is per metre, means the same thing in every volume
    // whatever it was scaled to.
    vec3 rol = (uInvModel * vec4(uCamPos, 1.0)).xyz;
    vec3 rdl = mat3(uInvModel) * rd;

    vec3 inv = 1.0 / safeDir(rdl);
    vec3 a = (vec3(-0.5) - rol) * inv;
    vec3 b = (vec3( 0.5) - rol) * inv;
    vec3 lo = min(a, b), hi = max(a, b);
    float t0 = max(max(max(lo.x, lo.y), lo.z), 0.0);
    float t1 = min(min(min(hi.x, hi.y), hi.z), tScene);
    // Nothing of this volume is visible here. Fully transparent, so the
    // accumulation buffer keeps whatever the volumes behind it put there --
    // discard would do as well and costs the early-z the box does not have.
    if (t1 <= t0) { FragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }

    int   steps = clamp(uSteps, 8, 128);
    float dt    = (t1 - t0) / float(steps);
    // The dither moves every frame (golden-ratio steps through the pattern), so
    // the temporal filter averages it away instead of it standing still on the
    // screen while the world turns behind it -- which reads as a moire.
    float frameNo = floor(uTime * 60.0);
    vec2  shift   = vec2(fract(frameNo * 0.618034), fract(frameNo * 0.754878)) * 64.0;
    float t     = t0 + dt * ign(gl_FragCoord.xy + shift);

    float phase   = phaseHG(dot(rd, uSunDir), uG);
    // No sun in-scatter once the sun is down; the ambient term carries the night.
    float sunUp   = smoothstep(-0.12, 0.15, uSunDir.y);
    vec3  ambient = uAmbient * uAmbientIntensity;

    vec3  scatter = vec3(0.0);
    float T = 1.0;
    float densSum = 0.0;          // for the lamps' closed-form term below
    for (int i = 0; i < steps; ++i) {
        vec3 pw = uCamPos + rd  * t;
        vec3 pl = rol     + rdl * t;
        float dens = density(pw, pl);
        densSum += dens * dt;
        if (dens > 0.0005) {
            float ext = dens * dt;
            float lit = sunVisibility(pw) *
                        (uSelfShadow == 1 ? selfShadow(pw, pl) : 1.0);
            vec3  L = (uSunColor * (uSunIntensity * phase * sunUp * lit) + ambient) * uColor;
            if (uLampIntensity > 0.0 && uSpotCount > 0)
                L += spotsAt(pw, rd) * (uLampIntensity * 4.0 * PI) * uColor;
            // Analytic integration of one segment: what this slab scatters is
            // tied to what it absorbs, so the two can never disagree and the fog
            // stays energy-conserving however coarse the steps are.
            scatter += T * L * (1.0 - exp(-ext));
            T *= exp(-ext);
            if (T < 0.004) break;   // saturated: the rest is invisible
        }
        t += dt;
    }

    // The lamps, in closed form rather than per step. A halo is a sharp thing
    // -- a bright core a metre across -- and a march with metre-long steps
    // samples it at a dithered handful of points: the halo turns into a
    // moving moire. Instead, each lamp's light along the WHOLE ray is
    // integrated analytically (the classic airlight integral for a soft
    // inverse-square kernel, cut to the lamp's range), and lit by the average
    // density the march found on the way. Smooth by construction.
    if (uLampIntensity > 0.0 && uLampCount > 0) {
        float len = max(t1 - t0, 1e-3);
        float sigma = densSum / len;               // mean extinction along the ray
        float trans = 0.5 * (1.0 + T);             // rough mean transmittance
        const float C = 1.0;                       // the kernel's soft core, m^2
        vec3 lamps = vec3(0.0);
        for (int k = 0; k < uLampCount; ++k) {
            vec3  toL = uLampPos[k] - uCamPos;
            float tc  = dot(toL, rd);                       // closest approach
            float h2  = max(dot(toL, toL) - tc * tc, 0.0);
            float R   = uLampRange[k];
            float half_ = sqrt(max(R * R - h2, 0.0));       // the range sphere's chord
            float ta = max(t0, tc - half_), tb = min(t1, tc + half_);
            if (tb <= ta) continue;
            float hh = sqrt(h2 + C);
            float I  = (atan((tb - tc) / hh) - atan((ta - tc) / hh)) / hh
                     - (tb - ta) / (R * R + C);             // kernel zero at the range
            if (I <= 0.0) continue;
            // phase at the closest point: forward glow when looking past a lamp
            float cosT = clamp(-tc / sqrt(h2 + tc * tc + 1e-4), -1.0, 1.0);
            lamps += uLampColor[k] * I * C * phaseHG(-cosT, uG * 0.5) * (4.0 * PI);
        }
        scatter += lamps * uLampIntensity * uColor * sigma * trans * 0.25;
    }

    FragColor = vec4(scatter, T);
}
