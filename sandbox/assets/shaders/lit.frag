#version 330 core

#define MAX_CASCADES 4

in vec3  vWorldPos;
in vec3  vRelPos;     // vWorldPos relative to the eye: what derivatives are taken of (lit.vert)
in vec3  vNormal;
in vec2  vUV;
in vec4  vPaint;      // terrain texture-paint weights for layers 0..3 (0 = auto)
in float vViewDepth;
flat in vec3 vModelT;   // the object's origin, world (uWindowLocal)
out vec4 FragColor;

uniform vec3 uViewPos;
uniform vec3 uOrthoFront;   // the view direction under an orthographic lens, else 0
uniform vec3 uLightDir;    // direction *towards* the light, world space
uniform vec3 uLightColor;
uniform vec3 uAmbient;     // sky/fill light (drives day/night darkening)

// Atmospheric fog (aerial perspective + exponential height fog).
uniform vec3  uFogColor;
uniform vec3  uFogSunColor;
uniform float uFogDensity;
uniform float uFogHeightFalloff;
uniform float uFogHeight;

// Output color management.
uniform float uExposure;
uniform int   uTonemap; // 1 = ACES tonemap + gamma (final), 0 = linear

vec3 acesTonemap(vec3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}
vec3 toOutput(vec3 c) {
    if (uTonemap == 1) {
        c = acesTonemap(c * uExposure);
        c = pow(c, vec3(1.0 / 2.2));
    }
    return c;
}

// Shadows (cascaded). A shadow sampler: every read compares, 1 = lit, and the
// hardware filters the four texels around the point (CascadedShadowMap.cpp).
uniform sampler2DArrayShadow uShadowMap;
uniform mat4  uLightSpace[MAX_CASCADES];
uniform float uCascadeSplits[MAX_CASCADES];
uniform int   uCascadeCount;

// Point lights (placed Light entities). Colours are HDR (colour * intensity).
#define MAX_POINT_LIGHTS 16
uniform int   uPointCount;
uniform vec3  uPointPos[MAX_POINT_LIGHTS];
uniform vec3  uPointColor[MAX_POINT_LIGHTS];
uniform float uPointRange[MAX_POINT_LIGHTS];

#define MAX_SPOT_LIGHTS 8
uniform int   uSpotCount;
uniform vec3  uSpotPos[MAX_SPOT_LIGHTS];
uniform vec3  uSpotDir[MAX_SPOT_LIGHTS];      // normalized cone axis
uniform vec3  uSpotColor[MAX_SPOT_LIGHTS];
uniform float uSpotRange[MAX_SPOT_LIGHTS];
uniform float uSpotCosInner[MAX_SPOT_LIGHTS]; // cos(inner half-angle): full bright
uniform float uSpotCosOuter[MAX_SPOT_LIGHTS]; // cos(outer half-angle): fades to zero
// A spot that casts: its slot in the point lights' shadow array (uShadowArr
// below), -1 for none; the cube was drawn round the spot as a point light's.
uniform int   uSpotShadowLayer[MAX_SPOT_LIGHTS];
uniform float uSpotShadowBias[MAX_SPOT_LIGHTS];

// How a lamp falls off with distance (Renderer.hpp, lampFalloff). The range
// comes in signed: positive is the classic (1 - d/r)^2, negative the physical
// inverse square, faded out just before |r| -- the sign instead of a uniform
// of its own, for the browser's uniform budget.
float lampFalloff(float dst, float signedRange) {
    float r = max(abs(signedRange), 1e-3);
    if (signedRange >= 0.0) {
        float a = clamp(1.0 - dst / r, 0.0, 1.0);
        return a * a;
    }
    float q = dst / r;
    float w = clamp(1.0 - q * q * q * q, 0.0, 1.0);
    return w * w / max(dst * dst, 0.0025);   // a 5 cm bulb
}

// Omnidirectional shadows for the first uShadowCount point lights.
#define MAX_SHADOWED_POINTS 8
uniform int   uShadowCount;
// Every light's cube as six layers of one array, in GL's face order: one
// sampler for all of them (sixteen per shader is the browser's limit, and a
// cube per light used four of the desktop's). Light i's faces start at layer
// 6 * uShadowLayer[i] -- its slot in the renderer's cache, which stays put
// while the lights' order changes (Renderer::preparePointShadows).
uniform sampler2DArray uShadowArr;
uniform int   uShadowLayer[MAX_SHADOWED_POINTS];
uniform float uShadowFar[MAX_SHADOWED_POINTS];
// Per-light normalized depth bias. Front-face culling in the cube pass already
// keeps acne away, so this is small: a larger bias detaches the shadow from the
// object ("peter panning", a visible gap at the contact point).
uniform float uShadowBias[MAX_SHADOWED_POINTS];
// How much of each shadow shows (PointLight::shadowStrength): a lamp fades its
// shadow out on its way out of the few shadowed lights.
uniform float uShadowStrength[MAX_SHADOWED_POINTS];

// The cube lookup done by hand (cubeface.glsl): each layer was rendered exactly
// as that cube face would have been, so this fetches the same texel a
// samplerCube would have.
#include "cubeface.glsl"
float cubeShadow(int layer, vec3 toFrag, float far, float bias) {
    float cur = length(toFrag) / far;
    vec3  f = cubeFaceUv(toFrag);
    float closest = texture(uShadowArr, vec3(f.xy, float(layer) * 6.0 + f.z)).r;
    return (cur - bias > closest) ? 1.0 : 0.0; // 1 = shadowed
}
// Soft lamp shadows. A real bulb is no point: the shadow is sharp where the
// thing casting it stands on the ground and widens with the distance between
// the two (percentage-closer soft shadows). First a few looks round the
// fragment's direction find how far away the casters are, then a disc of looks
// as wide as the bulb's half-shadow averages lit against shadowed. The disc
// turns per pixel and per frame (uShadowFrame) so TAA smooths what eight or
// twelve looks leave grainy. Each look compares with where the RECEIVER's own
// plane lies in that direction, not with the fragment's distance, or a floor
// seen at a flat angle shadows itself across the disc.
uniform float uShadowFrame;
const float kLampRadius = 0.05;   // metres; the bulb the highlights assume (widenForLight)
const vec2 kShadowDisc[12] = vec2[](
    vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.696,  0.457), vec2(-0.203,  0.621),
    vec2( 0.962, -0.195), vec2( 0.473, -0.480), vec2( 0.519,  0.767), vec2( 0.185, -0.893),
    vec2( 0.507,  0.064), vec2( 0.896,  0.412), vec2(-0.322, -0.933), vec2(-0.792, -0.598));
float softCubeShadow(int layer, vec3 toFrag, float far, float bias, vec3 n) {
    float dist = length(toFrag);
    vec3  dir  = toFrag / max(dist, 1e-4);
    float dn   = dot(n, dir);
    // Turned away from the lamp: dark anyway, one look will do.
    if (dn > -0.02) return cubeShadow(layer, toFrag, far, bias);
    float base = float(layer) * 6.0;
    vec3  up = abs(dir.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3  t  = normalize(cross(up, dir));
    vec3  b  = cross(dir, t);
    float pd = dot(n, toFrag);                                  // the receiver's plane
    float texel = 2.0 / float(textureSize(uShadowArr, 0).x);    // one texel, as an angle
    vec2  px = gl_FragCoord.xy + 5.588238 * mod(uShadowFrame, 64.0);
    float a  = 6.2831853 * fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
    mat2  rot = mat2(cos(a), sin(a), -sin(a), cos(a));

    // How far are the casters? Looks over the bulb's reach seen from here.
    float search = max(3.0 * texel, kLampRadius / max(dist, 0.3));
    float found = 0.0, sum = 0.0;
    for (int k = 0; k < 6; ++k) {
        vec2  o  = rot * kShadowDisc[2 * k] * search;
        vec3  dk = normalize(dir + t * o.x + b * o.y);
        float rk = clamp(pd / min(dot(n, dk), -0.02), dist * 0.9, dist * 1.1);
        vec3  f  = cubeFaceUv(dk);
        float c  = texture(uShadowArr, vec3(f.xy, base + f.z)).r * far;
        if (rk - bias * far > c) { found += 1.0; sum += c; }
    }
    if (found == 0.0) return 0.0;
    float blocker = sum / found;
    // The half-shadow's width where it lands, as an angle from the lamp.
    float pen = kLampRadius * max(dist - blocker, 0.0) / max(blocker, 0.05) / dist;
    float r = clamp(pen, 1.5 * texel, 0.08);
    float shadowed = 0.0;
    for (int k = 0; k < 12; ++k) {
        vec2  o  = rot * kShadowDisc[k] * r;
        vec3  dk = normalize(dir + t * o.x + b * o.y);
        float rk = clamp(pd / min(dot(n, dk), -0.02), dist * 0.9, dist * 1.1);
        vec3  f  = cubeFaceUv(dk);
        float c  = texture(uShadowArr, vec3(f.xy, base + f.z)).r;
        shadowed += (rk / far - bias > c) ? 1.0 : 0.0;
    }
    return shadowed / 12.0;
}
float pointShadow(int i, vec3 toFrag, float far, float bias, vec3 n) {
    return softCubeShadow(uShadowLayer[i], toFrag, far, bias, n);
}

// Environment reflection (dynamic scene cubemap probe).
uniform samplerCube uEnvProbe;
uniform float uEnvMaxLod;      // coarsest mip level (for rough reflections)
uniform float uReflectivity;   // 0 = matte (no reflection), 1 = mirror
uniform float uRoughness;      // 0 = sharp reflection, 1 = blurry

// Baked indirect light, looked up by WORLD POSITION rather than by a surface
// coordinate. Three volumes, one per colour channel, each texel holding that
// channel's four L1 spherical-harmonic coefficients as RGBA. The bake put the
// cosine convolution into the numbers, so reconstruction here is one dot
// product and a clamp -- there is no spherical-harmonic maths in this shader,
// deliberately, because the constants belong where they can be checked against
// an answer (see pathtrace::bakeProbes and pathcheck).
#ifdef FITZEL_WEB
// One volume in the browser, the three channels and the reach stacked along z
// (R, G, B, reach; LightGrid::upload): three samplers fewer against WebGL2's 16.
uniform sampler3D uLightGrid;
#else
uniform sampler3D uLightGridR;
uniform sampler3D uLightGridG;
uniform sampler3D uLightGridB;
// Each probe's reach along the axes (lightgrid::Grid::reach): which side of a
// wall or a ceiling it stands on.
uniform sampler3D uLightGridReach;
#endif
uniform int   uUseLightGrid;
uniform vec3  uLightGridLo;
uniform vec3  uLightGridHi;
uniform float uLightGridIntensity;

// Probes along each axis.
vec3 lightGridDim() {
#ifdef FITZEL_WEB
    return vec3(textureSize(uLightGrid, 0)) / vec3(1.0, 1.0, 4.0);
#else
    return vec3(textureSize(uLightGridR, 0));
#endif
}

// Where a surface reads the grid: half a cell out along its face normal. A
// floor sits between the probes over it and the probes under it, and the ones
// under it are in the dark void below the floor -- read on the surface itself
// half of every floor came from there, which is black pools wherever a lamp
// did not reach directly. Out along the normal it reads the room it faces.
vec3 lightGridPos(vec3 wp, vec3 faceN) {
    vec3 cell = (uLightGridHi - uLightGridLo) / max(lightGridDim(), vec3(1.0));
    return wp + faceN * 0.5 * max(cell.x, max(cell.y, cell.z));
}

// How much of the grid holds at `wp`: 1 inside its box, fading to 0 over a few
// metres outside it. Past the box the lookup clamps to the outermost probes,
// and those sit in whatever the bake lit -- a mesa half a kilometre out took
// the light of the station's floodlit edge, grey-white under a night sky, and
// the screen-space reflections switching that sheen off and on as the camera
// turned made the hills blink. Out there the flat ambient is the answer.
float lightGridWeight(vec3 wp) {
    vec3  cell = (uLightGridHi - uLightGridLo) / max(lightGridDim(), vec3(1.0));
    float fade = max(4.0, 2.0 * max(cell.x, max(cell.y, cell.z)));
    vec3  out3 = max(uLightGridLo - wp, vec3(0.0)) + max(wp - uLightGridHi, vec3(0.0));
    return 1.0 - smoothstep(0.0, fade, length(out3));
}

// The grid's four coefficients at a point, one vec4 per colour channel.
struct GridSh { vec4 r; vec4 g; vec4 b; };

// The hardware's trilinear blend of the eight probes round `wp`.
GridSh lightGridFiltered(vec3 wp) {
    vec3 dim = lightGridDim();
    vec3 t = (wp - uLightGridLo) / max(uLightGridHi - uLightGridLo, vec3(1e-4));
    // Half a texel in from each face: a sample exactly on the boundary picks up
    // the clamp, and the outermost probes are the ones sitting in whatever the
    // grid was cut off by.
    t = clamp(t, 0.5 / dim, 1.0 - 0.5 / dim);
    GridSh s;
#ifdef FITZEL_WEB
    // The half-texel clamp keeps each lookup inside its own channel's slab.
    s.r = texture(uLightGrid, vec3(t.xy, t.z / 4.0));
    s.g = texture(uLightGrid, vec3(t.xy, (t.z + 1.0) / 4.0));
    s.b = texture(uLightGrid, vec3(t.xy, (t.z + 2.0) / 4.0));
#else
    s.r = texture(uLightGridR, t);
    s.g = texture(uLightGridG, t);
    s.b = texture(uLightGridB, t);
#endif
    return s;
}

// One probe's texel: slab 0-2 its colour channels, 3 its reach.
vec4 lightGridTexel(ivec3 p, int slab) {
#ifdef FITZEL_WEB
    int nz = textureSize(uLightGrid, 0).z / 4;
    return texelFetch(uLightGrid, ivec3(p.xy, p.z + slab * nz), 0);
#else
    if (slab == 0) return texelFetch(uLightGridR, p, 0);
    if (slab == 1) return texelFetch(uLightGridG, p, 0);
    if (slab == 2) return texelFetch(uLightGridB, p, 0);
    return texelFetch(uLightGridReach, p, 0);
#endif
}

// The eight probes round `wp`, but only those on its side of a wall. The
// hardware's blend takes all eight whatever stands between them, and a probe
// over a ceiling sees the open sky: its light ran down the top of every wall in
// the room under it as a bright band, and in through the walls from the garden.
// Each probe knows how far it sees along each axis; one that stops short of
// `wp` on any axis has a surface in between and drops out, and the others
// share its weight. Where all eight see `wp` -- most of the world -- this is
// exactly the hardware's blend, in its three looks.
GridSh lightGridSh(vec3 wp) {
    vec3  dim  = lightGridDim();
    ivec3 idim = ivec3(dim);
#ifndef FITZEL_WEB
    if (textureSize(uLightGridReach, 0) != idim) return lightGridFiltered(wp);
#endif
    // In probes: probe i sits half a cell past i.
    vec3  g  = clamp((wp - uLightGridLo) / max(uLightGridHi - uLightGridLo, vec3(1e-4)) * dim - 0.5,
                     vec3(0.0), dim - 1.0);
    ivec3 i0 = min(ivec3(floor(g)), idim - 2);
    vec3  f  = g - vec3(i0);
    float w[8];
    float kept = 0.0;
    for (int k = 0; k < 8; ++k) {
        ivec3 o     = ivec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        vec3  tri   = mix(1.0 - f, f, vec3(o));
        vec3  d     = g - vec3(i0 + o);              // wp seen from the probe, in cells
        vec4  rc    = lightGridTexel(i0 + o, 3);
        vec3  reach = mix(floor(rc.xyz / 32.0), mod(rc.xyz, 32.0), step(d, vec3(0.0))) / 31.0;
        // Soft over a tenth of a cell, or where a probe drops out is a seam.
        vec3  seen  = clamp((reach - abs(d)) * 10.0 + 1.0, 0.0, 1.0);
        w[k] = tri.x * tri.y * tri.z * seen.x * seen.y * seen.z * rc.w;
        kept += w[k];
    }
    // All eight see it: the hardware's blend. None does (a gap narrower than a
    // cell): the hardware's blend too, the best there is.
    if (kept > 0.9999 || kept < 1e-3) return lightGridFiltered(wp);
    GridSh s;
    s.r = s.g = s.b = vec4(0.0);
    for (int k = 0; k < 8; ++k) {
        if (w[k] <= 0.0) continue;
        ivec3 p = i0 + ivec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        s.r += lightGridTexel(p, 0) * w[k];
        s.g += lightGridTexel(p, 1) * w[k];
        s.b += lightGridTexel(p, 2) * w[k];
    }
    s.r /= kept; s.g /= kept; s.b /= kept;
    return s;
}

// What a Lambertian surface facing `n` receives from the grid, per unit albedo
// -- the same quantity uAmbient is, which is what lets it stand in for it.
vec3 lightGridIrradiance(GridSh s, vec3 n) {
    vec4 basis = vec4(1.0, n.x, n.y, n.z);
    return max(vec3(dot(s.r, basis), dot(s.g, basis), dot(s.b, basis)), vec3(0.0))
           * uLightGridIntensity;
}

// Image-based lighting from an HDRI (diffuse irradiance + specular prefilter).
uniform int         uUseIBL;         // 1 = light ambient from the HDRI, 2 = from the live sky
#ifndef FITZEL_WEB
uniform samplerCube uIrradiance;     // diffuse convolution
#endif
uniform samplerCube uPrefilter;      // specular, mipped by roughness
uniform float       uPrefilterMaxLod;
uniform float       uIBLIntensity;

// Karis' analytic environment BRDF (split-sum approximation, no LUT texture):
// the scale and bias on F0 of the specular lobe's directional albedo.
vec2 envBRDFTerms(float rough, float NoV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4( 1.0,  0.0425,  1.040, -0.04);
    vec4 r = rough * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}
vec3 envBRDFApprox(vec3 F0, float rough, float NoV) {
    vec2 ab = envBRDFTerms(rough, NoV);
    return F0 * ab.x + ab.y;
}

// --- Microfacet specular ----------------------------------------------------
// Trowbridge-Reitz (GGX) with height-correlated Smith visibility and Schlick's
// Fresnel: term for term the lobe PathTrace.cpp and gputrace.comp evaluate. The
// viewport used to light with a Phong highlight of fixed width and strength, so
// uRoughness only ever blurred the probe reflection and every object caught the
// sun the same way -- and a render then showed materials the viewport had never
// shown. One BRDF for all three renderers is what makes the viewport a preview.
const float PI = 3.14159265;

float D_GGX(float NoH, float a) {
    float a2 = a * a;
    float d  = NoH * NoH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 1e-8);
}
float V_SmithCorrelated(float NoV, float NoL, float a) {
    float a2 = a * a;
    float v  = NoL * sqrt(a2 + (1.0 - a2) * NoV * NoV);
    float l  = NoV * sqrt(a2 + (1.0 - a2) * NoL * NoL);
    return 0.5 / max(v + l, 1e-6);
}
vec3 F_Schlick(vec3 F0, float VoH) {
    return F0 + (1.0 - F0) * pow(1.0 - VoH, 5.0);
}

// The specular part of what a light of colour `c` adds, in this shader's units:
// diffuse is `albedo * c * NoL` (the 1/pi of Lambert folded into the light), so
// the microfacet lobe carries the matching pi. Returns lobe * NoL * pi.
//
// `a` is the GGX alpha AFTER any widening for the light's size; `scale` is the
// energy that widening has to give back, (alpha / a)^2 -- the tracer's
// representative-sphere trick, which keeps a mirror from turning the sun into a
// single white pixel without making the highlight any brighter in total.
vec3 specLobe(vec3 N, vec3 V, vec3 L, vec3 F0, float a, float scale) {
    float NoL = dot(N, L);
    if (NoL <= 0.0) return vec3(0.0);
    vec3  H   = normalize(V + L);
    float NoV = max(dot(N, V), 1e-4);
    float NoH = max(dot(N, H), 0.0);
    float VoH = max(dot(V, H), 0.0);
    return F_Schlick(F0, VoH) *
           (D_GGX(NoH, a) * V_SmithCorrelated(NoV, NoL, a) * PI * NoL * scale);
}

// Widen `alpha` for a light that subtends `angle` (radians, its angular RADIUS)
// and return the energy scale that goes with it.
float widenForLight(float alpha, float angle, out float scale) {
    float a = clamp(alpha + 0.5 * angle, alpha, 1.0);
    float r = alpha / max(a, 1e-6);
    scale = r * r;
    return a;
}

// The dynamic scene probe along R, blurred by roughness. Sanitised on read: the
// probe is an HDR cube that may never have been rendered this run, and a
// reflective surface drawn INTO it samples the previous capture -- so one NaN or
// Inf in it feeds itself and spreads, and bloom then hands the whole pyramid NaN,
// which is what turns the screen into blocks of black.
uniform int uUseProbe;   // 0: the probe is switched off (Look panel)
vec3 probeRadiance(vec3 R, float rough) {
    // Switched off: the sky's average, darker towards the ground.
    if (uUseProbe == 0) return uAmbient * mix(0.35, 1.0, smoothstep(-0.2, 0.3, R.y));
    vec3 env = textureLod(uEnvProbe, R, rough * uEnvMaxLod).rgb;
    if (any(isnan(env)) || any(isinf(env))) env = vec3(0.0);
    return min(env, vec3(64.0));   // a reflection is never brighter than this
}

// --- Screen-space reflections -------------------------------------------------
// The probe is one cube captured at one point: a wet road reflects the sky it
// saw from there, not the car beside it or the building across the street, and
// nothing in it lines up with what it stands next to. So a smooth surface first
// traces its reflection through LAST frame's finished picture (colour + depth,
// kept by the post chain) and falls back on the probe only where the ray leaves
// the screen or finds nothing. Last frame, because in a forward renderer this
// frame's picture does not exist yet while it is being drawn -- and a frame of
// lag in a reflection is invisible. Set only for the main pass (see
// Renderer::setScreenHistory); probe faces and the water mirror look from
// elsewhere and get uSsr = 0.
uniform int       uSsr;
#ifndef FITZEL_WEB
uniform sampler2D uSsrColor;    // last frame, linear HDR (before bloom/tonemap)
uniform sampler2D uSsrDepth;    // last frame's depth
#endif
uniform mat4      uSsrPrevVP;   // the camera that picture was taken with
uniform vec2      uSsrNearFar;

float ssrSceneDepth(vec2 uv) {
#ifdef FITZEL_WEB
    // No history in the browser (sampler budget): screen-space reflections and
    // contact shadows are off there, and nothing calls this.
    return 1.0e6;
#else
    float z = textureLod(uSsrDepth, uv, 0.0).r * 2.0 - 1.0;
    float n = uSsrNearFar.x, f = uSsrNearFar.y;
    return (2.0 * n * f) / (f + n - z * (f - n));   // distance along the view axis
#endif
}

// Where this point of the surface stood LAST frame. The screen-space traces
// below march through last frame's depth, which is right for anything that stood
// still -- but a car driving away from the camera had its rear a few decimetres
// nearer last frame, so a ray from where the rear is NOW starts behind its own old
// picture, finds itself in the way and the whole hatch went black, on and off
// with the frame time. Starting from the old pose, the object meets its old self
// where it should. Renderer sets prevModel * inverse(model) per draw; a program
// that never set it holds zeros, and that means "stood still".
uniform mat4 uPrevFromCur;

// Interleaved gradient noise, 0..1 per pixel: where the traced rays start and
// how the shadow filter below is turned. uNoiseShift moves the pattern every
// frame while temporal AA is on (Renderer::setNoiseFrame), so the resolve
// averages it into a gradient; a pattern that stood still stayed on screen as
// a fine hatching in every penumbra. 0 = the same pattern each frame.
uniform float uNoiseShift;
float pixelNoise() {
    vec2 p = gl_FragCoord.xy + vec2(uNoiseShift);
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

vec3 lastFramePos(vec3 P) {
    if (uPrevFromCur[3][3] == 0.0) return P;
    return (uPrevFromCur * vec4(P, 1.0)).xyz;
}
vec3 lastFrameDir(vec3 D) {
    if (uPrevFromCur[3][3] == 0.0) return D;
    return normalize(mat3(uPrevFromCur) * D);
}

// Radiance along R from `P` found on screen (rgb) and how much to trust it (a).
vec4 ssrTrace(vec3 P, vec3 R, float rough) {
#ifdef FITZEL_WEB
    return vec4(0.0);
#endif
    if (uSsr == 0 || rough > 0.45) return vec4(0.0);
    P = lastFramePos(P);
    R = lastFrameDir(R);
    const int STEPS = 24;
    // A different start per pixel; TAA averages the banding it would leave.
    float t    = 0.12 + 0.3 * pixelNoise();
    float step = 0.3;
    for (int i = 0; i < STEPS; ++i) {
        vec4 c = uSsrPrevVP * vec4(P + R * t, 1.0);
        if (c.w <= 0.05) break;                             // behind the old camera
        vec2 uv = c.xy / c.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
        float dz = c.w - ssrSceneDepth(uv);                 // > 0: the ray is behind it
        if (dz > 0.0) {
            // Bisect back to where it went in: the march only brackets the hit.
            float a = t - step, b = t;
            for (int k = 0; k < 5; ++k) {
                float m  = 0.5 * (a + b);
                vec4  cm = uSsrPrevVP * vec4(P + R * m, 1.0);
                vec2  um = cm.xy / cm.w * 0.5 + 0.5;
                if (cm.w - ssrSceneDepth(um) > 0.0) b = m; else a = m;
            }
            vec4 cb = uSsrPrevVP * vec4(P + R * b, 1.0);
            uv = cb.xy / cb.w * 0.5 + 0.5;
            // A real hit is where the ray meets a surface, not where it passes
            // BEHIND one: a depth buffer is a shell with nothing known behind
            // it, and a ray that slips behind a hill's silhouette is not
            // touching the hill. Only a surface the refined point sits on
            // counts; anything else is unknown, and unknown is the probe's.
            if (cb.w - ssrSceneDepth(uv) > 0.15 + 0.02 * cb.w) break;
#ifdef FITZEL_WEB
            vec3 col = vec3(0.0);
#else
            vec3 col = textureLod(uSsrColor, uv, 0.0).rgb;
#endif
            if (any(isnan(col)) || any(isinf(col))) return vec4(0.0);
            // Trust fades at the screen's edge (what is past it is unknown, and
            // a hard cut there is the tell-tale of SSR), with roughness (this
            // picture has no blurred version to read a rough reflection from),
            // and a little with distance marched.
            vec2  e    = smoothstep(vec2(0.0), vec2(0.07), uv) *
                         smoothstep(vec2(0.0), vec2(0.07), 1.0 - uv);
            float conf = e.x * e.y * (1.0 - smoothstep(0.25, 0.45, rough))
                       * (1.0 - 0.4 * float(i) / float(STEPS));
            return vec4(min(col, vec3(64.0)), conf);
        }
        t    += step;
        step *= 1.18;   // fine near the surface, reaching ~60 m by the end
    }
    return vec4(0.0);
}

// --- Contact shadows ----------------------------------------------------------
// The cascades spread a fixed texture over a hundred metres and more, so a
// shadow texel is several centimetres across: a wheel's shadow on the road, a
// stone's on the ground, the gap under a door all dissolve into the normal
// offset and the filter, and objects float. A short ray towards the sun through
// last frame's depth (the same history the reflections use) finds what the
// cascades cannot resolve. Only close to the camera, where it matters and where
// the depth is precise enough to trust.
uniform int uContactShadows;    // 1 = trace them (needs the history, as uSsr)

float contactShadow(vec3 P, vec3 N, vec3 L) {
#ifdef FITZEL_WEB
    return 0.0;
#endif
    if (uContactShadows == 0) return 0.0;
    float viewDist = length(uViewPos - P);
    if (viewDist > 60.0) return 0.0;
    // The sun stays where it is (L is the world's); the surface goes back to
    // where it stood when the depth being marched was drawn.
    P = lastFramePos(P);
    N = lastFrameDir(N);
    const int STEPS = 12;
    float reach = 0.35 + 0.012 * viewDist;          // metres towards the sun
    float step  = reach / float(STEPS);
    float t     = step * (0.5 + pixelNoise());
    vec3  O = P + N * (0.01 + 0.001 * viewDist);    // off the surface, not through it
    for (int i = 0; i < STEPS; ++i) {
        vec4 c = uSsrPrevVP * vec4(O + L * t, 1.0);
        if (c.w <= 0.05) break;
        vec2 uv = c.xy / c.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
        float dz = c.w - ssrSceneDepth(uv);
        // Behind something, but only just: an occluder right there. Much
        // further behind is a surface far in front of the ray, not touching it.
        if (dz > 0.004 * c.w && dz < 0.25 + 0.01 * c.w)
            return (1.0 - smoothstep(35.0, 60.0, viewDist)) * (1.0 - float(i) / float(STEPS) * 0.5);
        t += step;
    }
    return 0.0;
}

// What a smooth surface sees along R: the screen where it can, `fallback`
// (the probe, the sky) where it cannot.
vec3 reflectedRadiance(vec3 P, vec3 R, float rough, vec3 fallback) {
    vec4 s = ssrTrace(P, R, rough);
    return mix(fallback, s.rgb, s.a);
}

// Surface.
uniform sampler2D uTexture;   // used when uColorMode == 2
uniform int  uColorMode;      // 0 = uAlbedo, 1 = terrain palette, 2 = texture
// Multiplies the sampled base colour (uColorMode == 2). White leaves the map
// alone; every textured material must set it, or the previous draw's tint
// leaks in through the shared program.
uniform vec3 uTint;

// Road edge fade: alpha tapers to 0 over the outer `uRoadFade` metres of the
// ribbon so the road blends into the terrain instead of ending on a hard line.
// 0 disables it (the default for every non-road textured surface). vUV.x runs
// 0..uRoadUMax across the road width, so it maps linearly to metres across.
uniform float uRoadFade;      // fade band width in metres (0 = off)
uniform float uRoadWidth;     // road width in metres
uniform float uRoadUMax;      // vUV.x at the road's far edge (width / texTile)
uniform vec3 uAlbedo;
uniform float uAlpha;         // material opacity (1 = opaque); * texture alpha
// Viewport shading (the editor's Blender-style ladder). 0 is what a game ever
// renders -- the material, in full. The others strip it back so that GEOMETRY
// can be read: what is the shape, where does it sit, is that face inside out.
// They live in this shader rather than in three shaders of their own because
// every one of them still needs its clip plane, its cutout, its cascade choice
// and its fog; only the surface changes, and the surface is one branch.
uniform int   uShade;         // 0 textured, 1 solid, 2 solid lit, 3 wireframe
const vec3 kShadeClay = vec3(0.66, 0.64, 0.61); // one neutral surface for all of them
const vec3 kShadeWire = vec3(0.80, 0.83, 0.88);

uniform int   uDoubleSided;  // 1 = seen from both sides: a back face lights as its front
// Coming apart (game.dissolve): 0 = whole. Above, every fragment whose noise
// (dissolveAt) is below it is gone, and a band just above the cut glows in
// uDissolveGlow -- a surface burning away rather than fading.
uniform float uDissolve;
uniform vec3  uDissolveGlow;
// In blocks (game.dissolve's cell, metres): the pattern holds one value per cube
// of a world grid, so a surface goes a whole cube at a time, and the band before
// the cut shows the cubes themselves -- the surface going black, their edges lit
// in uDissolveGlow. 0 = the noise.
uniform float uDissolveCell;
// In blocks: how far ahead of the cut (in share) a cube already shows its edges
// and goes dark -- the world turning into blocks before it falls apart. 0 = 0.35.
uniform float uDissolveBand;
// A front (game.dissolve's x, y, z, ramp): the share at a point is uDissolve plus
// w for every metre it lies from xyz -- w > 0 the far side goes first, w < 0 the
// near side. 0 = the same share everywhere.
uniform vec4  uDissolveFront;
float dzHash(vec3 p) {
    p = fract(p * 0.3183099 + 0.1) * 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float dzNoise(vec3 x) {
    vec3 i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(dzHash(i), dzHash(i + vec3(1, 0, 0)), f.x),
                   mix(dzHash(i + vec3(0, 1, 0)), dzHash(i + vec3(1, 1, 0)), f.x), f.y),
               mix(mix(dzHash(i + vec3(0, 0, 1)), dzHash(i + vec3(1, 0, 1)), f.x),
                   mix(dzHash(i + vec3(0, 1, 1)), dzHash(i + vec3(1, 1, 1)), f.x), f.y), f.z);
}
// Holes shot in a figure (game.wound, sandbox/src/Wounds.hpp). Each a ball in the
// rest pose, which arrives in vPaint.xyz: inside it the skin is gone, round it a
// torn raw edge, the skin soaked, and blood running down, further the older it is.
// What shows through the hole is the back of the skin across the body, as meat.
const int kMaxWounds = 24;
uniform int   uWounds;
uniform vec4  uWound[kMaxWounds];     // rest x, y, z, radius
uniform float uWoundAge[kMaxWounds];  // seconds since it was made
float gWoundEdge = 1e9;  // how far out of the nearest hole, in radii (< 1: inside)
float gWoundSoak = 0.0;  // 0..1 blood on the skin
vec3  gWoundIn   = vec3(0.0);  // rest pose: towards that hole's middle
float gWoundFine = 0.5;  // its noise, for the colours
float gWoundSize = 1.0;  // its radius
void woundField() {
    vec3 q = vPaint.xyz;
    for (int i = 0; i < uWounds; ++i) {
        vec3  d = q - uWound[i].xyz;
        float r = uWound[i].w;
        float l = length(d);
        float k = l / r;
        if (k > 9.0) continue;
        vec3  s = q / r + float(i) * 3.7;
        float n = dzNoise(s * 2.2) * 0.6 + dzNoise(s * 5.3) * 0.3 + dzNoise(s * 13.0) * 0.1;
        float e = k + (n - 0.5) * 1.1;
        if (e < gWoundEdge) {
            gWoundEdge = e;
            gWoundIn   = -d / max(l, 1e-5);
            gWoundFine = n;
            gWoundSize = r;
        }
        float soak = 1.0 - smoothstep(1.3, 2.3, e);
        // the runs: columns down the rest pose, each its own length
        if (d.y < 0.0) {
            float column = dzNoise(vec3(q.x / r * 4.5, q.z / r * 4.5, float(i) * 5.1));
            float reach  = r * (0.9 + min(uWoundAge[i], 10.0) * 0.45) * (0.35 + column * 1.3);
            float side   = length(d.xz) / r;
            float run    = smoothstep(0.42, 0.62, column) * (1.0 - smoothstep(reach * 0.75, reach, -d.y))
                         * (1.0 - smoothstep(1.0, 1.8, side));
            soak = max(soak, run * 0.95);
        }
        gWoundSoak = max(gWoundSoak, soak);
    }
}

// 0..1 where the surface goes at uDissolve (world space: one object, one pattern
// across its parts); the same in the shadow passes, so the shadow goes with it.
float dissolveAt(vec3 p) {
    return clamp((0.65 * dzNoise(p * 0.7) + 0.35 * dzNoise(p * 2.9) - 0.15) / 0.7, 0.0, 1.0) * 0.98 + 0.01;
}
// The same for the cube with grid index `ci` (uDissolveCell): mostly its own
// throw, a little of its neighbourhood's, so the cubes go scattered but in drifts.
float dissolveCellAt(vec3 ci) {
    return clamp(0.7 * dzHash(ci + vec3(0.31, 0.17, 0.73)) + 0.3 * dzNoise(ci * 0.35), 0.0, 1.0) * 0.98 + 0.01;
}
// How much of the surface is gone at p: uDissolve, moved by the front.
float dissolveShare(vec3 p) {
    return uDissolve + uDissolveFront.w * distance(p, uDissolveFront.xyz);
}

uniform int   uGlass;         // 1 = a dielectric: reflects and refracts by uIor
// Index of refraction. Only read when uGlass is 1, which is why it needs no
// baseline from the renderer: a material that turns glass on sets it, and one
// that does not never looks.
uniform float uIor;           // 1 air .. 1.52 window .. 2.42 diamond
uniform float uGlassThickness;// metres the ray travels inside, = how far it shifts
// The opaque scene, copied out between the opaque and the transparent pass.
// This is what a refracting surface bends: the environment probe knows the sky
// and the neighbours, not the wall two metres behind the pane.
uniform sampler2D uSceneCopy;
uniform int   uHasSceneCopy;  // 0 = no copy this pass (probe faces, no glass)
uniform vec4  uSceneCopyRect; // xy = the viewport's corner, zw = its size, in pixels
uniform mat4  uViewProj;      // declared here too, to place the refracted point
// Water on a pane (GlassDrops): beads and running drops on the glass, as a
// thickness field laid over the object's box. Only glass reads it; the
// renderer's baseline is 0, so a shared program never carries one pane's water
// onto another.
uniform int   uGlassDrops;    // 1 = there is water on this glass
#ifndef FITZEL_WEB
uniform sampler2D uDropMap;   // R wet thickness, G dried; stored with v running UP
#endif
uniform vec3  uDropOrigin;    // the pane's top left corner (world)
uniform vec3  uDropU;         // world -> u across the pane
uniform vec3  uDropV;         // world -> v DOWN the pane
uniform vec2  uDropTexel;     // 1 / the map's size
uniform float uDropHeight;    // world height of one unit of thickness
uniform float uDropReach;     // how far behind the glass a drop's bend is seen
uniform int   uAlphaCutout;   // 1 = discard fragments with texture alpha < uAlphaCutoff
uniform float uAlphaCutoff;   // cutout discard threshold (masked transparency)
uniform sampler2D uNormalMap; // tangent-space normal map (object materials)
uniform int   uHasNormalMap;  // 1 = perturb the normal with uNormalMap
// 1 = the map was stored top row first (every imported model's, glTF's way:
// Texture::bottomUp() false), so v runs DOWN the picture and green is flipped
// (see applyNormalMap). 0 = stored bottom row first (the library's default).
uniform int   uNormalTopDown;
// Metallic-roughness-occlusion map of an imported model, glTF layout: R
// occlusion, G roughness, B metalness. uRoughness / uReflectivity hold the
// map's AVERAGE, uOrmMean what the map averages to, so texel / mean spreads
// the slider's value across the surface without changing what it is overall.
uniform sampler2D uOrmMap;
uniform int   uHasOrmMap;
uniform vec2  uOrmMean;       // mean G, mean B
uniform vec3  uEmission;         // emissive colour (sRGB); 0 = none
uniform float uEmissionStrength; // scales the emission (>1 for a strong glow)
uniform sampler2D uEmissionMap;  // optional emission mask/colour (Unity _Illum)
uniform int   uHasEmissionMap;   // 1 = modulate emission by uEmissionMap
// When the glow shows (MaterialDef::emissionLight): 0 always, 1 only where the
// sun does not reach, 2 only where it does.
uniform int   uEmissionLight;
// Fresnel rim (MaterialDef::rimPower/rimEdge): 0 = off; above, the emission and
// the opacity gather at the silhouette. The edge fades the outermost sliver out.
uniform float uRimPower;
uniform float uRimEdge;
// Scales vUV for the emission map only, so a glow map can tile differently from
// the base colour. (1,1) = same UVs as everything else, which is what object
// materials use. The road sets it so the map spans the carriageway exactly once
// across and repeats along the drive -- that is what keeps a painted centre
// line down the middle instead of tiling sideways with the asphalt.
uniform vec2  uEmissionUVScale;

// --- Procedural window grid -------------------------------------------------
// Lit windows on a facade, hashed straight out of the world position: no texture,
// no UVs and no extra geometry, which is what lets a generated tower stay at ~30
// objects while reading as an inhabited building instead of a smooth prism.
//
// WORLD SPACE, not vUV, and that is the whole reason this exists as a shader
// feature rather than a map: the generator's masses are scaled unit boxes whose
// UVs run 0..1 across a face of any size, so anything driven by them gives one
// building-sized window per facade instead of a facade full of building-scale
// windows. World position also lines the rows up across the setbacks of a stack.
uniform int   uWindowGrid;   // 1 = add window emission on the vertical faces
uniform vec2  uWindowCell;   // metres per window cell (across, up)
uniform float uWindowLit;    // fraction of the windows that are lit (0..1)
uniform float uWindowSeed;   // decorrelates districts that share one material
uniform vec3  uWindowColor;  // the warm end of the interior light (sRGB)
uniform float uWindowGlow;   // emission strength of a lit window
uniform int   uWindowLocal;  // 1 = the grid across the facade from the object's origin (moving scenery)

// Terrain palette (uColorMode == 1).
uniform vec3  uColorSand;
uniform vec3  uColorGrass;
uniform vec3  uColorRock;
uniform vec3  uColorSnow;
uniform float uSnowLevel;      // world height at which snow appears
uniform float uRockSlope;      // slope (normal.y) below which faces turn to rock
uniform float uSlopeSharpness; // blend width of the rock transition

// Data-driven terrain texture layers (uColorMode == 1). Each layer paints where
// a fragment's world height and surface slope both fall inside its band; layers
// with overlapping bands cross-fade. Fed from the terrain editor.
const int MAX_TERRAIN_LAYERS = 6;
#ifdef FITZEL_WEB
// In the browser the layers come as two texture arrays (layer i = uLayerTex[i],
// resampled to one size; TerrainLayerArray): 2 samplers where the desktop's
// twelve would not fit WebGL2's 16. A painted object binds ITS slots to the
// same array sampler -- terrain and paint never share a draw (uColorMode 1 vs.
// the rest), so they never need it at once.
uniform sampler2DArray uLayerArr;
uniform sampler2DArray uLayerNormArr;
#else
uniform sampler2D uLayerTex[MAX_TERRAIN_LAYERS];
#endif
uniform int       uLayerCount;
uniform vec4      uLayerBand[MAX_TERRAIN_LAYERS];  // (hStart, hEnd, slopeStart, slopeEnd deg)
uniform float     uLayerScale[MAX_TERRAIN_LAYERS]; // triplanar tiling per layer
#ifndef FITZEL_WEB
uniform sampler2D uLayerNorm[MAX_TERRAIN_LAYERS];  // optional per-layer normal map
#endif
uniform int       uLayerHasNorm[MAX_TERRAIN_LAYERS]; // 1 = layer i has a normal map
// Mesh texture paint (every uColorMode but 1). An object whose CORNERS carry
// paint weights (EditMesh::paint) blends up to four textures of ITS OWN over its
// material where somebody painted it -- triplanar, so it needs no UV unwrap and
// no texture per object.
//
// These four slots are the object's, not the terrain's. Sharing the terrain's
// layer array (which this did at first) meant choosing a brick to paint a wall
// with put brick on the GROUND, where the height/slope blend would then spread
// it by itself. Only a painted object's material sets uMeshPaint; on every other
// draw the weights are zero anyway, so the shared program cannot leak one
// object's stroke onto another.
uniform int       uMeshPaint;     // 1 = read vPaint as paint-slot weights
#ifndef FITZEL_WEB
uniform sampler2D uPaintTex[4];   // the base-colour texture of each slot
#endif
uniform float     uPaintScale[4]; // world units -> tiling, per slot
uniform int       uPaintHas[4];   // 1 = that slot points at a material
uniform float     uHeightBlend; // 0 = cross-fade terrain layers, 1 = the higher texel wins
uniform float     uTexScale;   // world units -> texture tiling (fallback)
uniform float     uNormalStrength; // 0 = geometry normal, 1 = full normal-map relief
uniform float     uWaterLevel;     // surfaces below this are wet (darker)
uniform float     uWetness;        // rain wetness 0..1 (sky-facing gets dark+glossy)
uniform float     uRainRings;      // drop impacts: strength (0 = off; the road sets it)
uniform float     uTime;           // seconds, for the rings' clock
// Wetness variation: a greyscale map that says where the water stands. Only the
// road sets these; every other draw gets uHasWetMap = 0 from the renderer's
// baseline, so a shared program cannot leak the road's puddles onto a wall.
uniform sampler2D uWetMap;
uniform int       uHasWetMap;      // 1 = modulate the wetness by uWetMap
uniform vec2      uWetMapScale;    // ribbon UV -> map UV (tiles it in metres)
uniform float     uWetVar;         // 0 = even sheen .. 1 = fully map-driven
uniform float     uWetReflect;     // how much wetness mirrors the env probe (0 = off)
uniform float     uRainDensity;    // drop impacts: how many land (0 = none falling)
uniform float     uWetShore;       // puddle edge width in map units (small = hard rim)
// A body under a shower (WetComponent): a water film all over, whichever way the
// surface faces, and drops standing on it. 0 = dry; the renderer's baseline.
uniform float     uBodyWet;
// x = ribbon u at the left kerb, y = 1/(u across the carriageway). y = 0 switches
// the road-shaped pooling (gutter + wheel ruts) off, which is what a bridge deck
// gets: its UVs are not the ribbon's, so the gutters would land anywhere.
uniform vec2      uWetLat;

// Procedural micro-detail (uColorMode == 1).
uniform float uDetailScale;    // frequency of the close-up detail
uniform float uDetailStrength; // how strongly it perturbs the normal
uniform float uTerrainSpec;    // terrain sun-specular strength (0 = matte)

// The meadow past the grass's streamed radius (see meadow.glsl): the ground
// takes the field's colour from uMeadowNear metres out, fully by uMeadowFar.
// uMeadowFar <= 0 switches it off.
uniform float uMeadowNear;
uniform float uMeadowFar;
uniform float uMeadowAmount;   // 0..1, how completely the field hides the soil
uniform float uMeadowLush;     // the field's moisture, as the blades see it
uniform vec3  uGrassTint;      // the grass's own colour multiplier (linear)
uniform float uGrassTop;       // no grass above this height (the snow line)
uniform float uGrassDry;       // thin dry sward on ground too dry for grass (0 = bare)
// The moisture the grass grows by, from the far terrain's finest ring
// (FarTerrain::fineTexture): .w of the rect is the sample count, 0 = none.
uniform sampler2D uMoistTex;
uniform vec4      uMoistRect;  // origin x, origin z, cell, samples
#include "meadow.glsl"
// The forest (ecology.glsl): under the trees the ground is forest floor --
// the terrain layer uForestLayer (-1 = none) takes over there -- and no meadow.
uniform int   uForestLayer;
uniform vec3  uCanopy;         // the trees' mean foliage colour (linear)
#include "ecology.glsl"
#include "cloudshadow.glsl"
float gWoods = 0.0;            // this fragment's forest (0 open .. 1 inside a stand)

int selectCascade() {
    for (int i = 0; i < uCascadeCount; ++i) {
        if (vViewDepth < uCascadeSplits[i]) return i;
    }
    return uCascadeCount - 1;
}

// World size of one shadow texel in `layer` (the light matrix is orthographic, so
// its column length is the world -> light-space scale).
float shadowTexelWorld(int layer) {
    float scale = length(uLightSpace[layer][0].xyz);
    return 2.0 / max(scale * float(textureSize(uShadowMap, 0).x), 1.0e-4);
}

// The PCF kernel along one axis: a tent of radius 3.5 texels centred on the
// lookup, over the eight texels it can touch, paired into four bilinear taps
// (a pair of neighbouring texels with weights a, b is exactly one hardware tap
// at b / (a + b) between their centres, weighted a + b). `t` is the lookup in
// texel-centre units. Out: the taps' offsets from the texel `base` in the same
// units, their weights, and their sum.
void pcfAxis(float t, out float base, out vec4 off, out vec4 w) {
    base = floor(t);
    float f = t - base;
    // tent weights of texels base-3 .. base+4 (distance k - f from the centre)
    float w0 = max(0.0, 0.5 - f), w1 = 1.5 - f, w2 = 2.5 - f, w3 = 3.5 - f;
    float w4 = 2.5 + f, w5 = 1.5 + f, w6 = 0.5 + f, w7 = max(0.0, f - 0.5);
    w   = vec4(w0 + w1, w2 + w3, w4 + w5, w6 + w7);
    off = vec4(-3.0, -1.0, 1.0, 3.0) + vec4(w1, w3, w5, w7) / w;
}

// One cascade's PCF lookup at an already normal-offset world position.
//
// Sixteen hardware-compared taps -- each already a bilinear 2x2 of comparisons
// -- weighted into a separable tent seven texels wide: a smooth penumbra with
// no noise in it. The kernel before was twenty-five point reads on a grid
// rotated per pixel, which made a dither TAA had to blur into a gradient: with
// TAA off (split screen, a non-textured view mode, the camera textures) every
// shadow edge stayed hatched, and with it on the edges crawled while the camera
// moved. Same width as that kernel, so shadows keep their softness.
float shadowPcf(int layer, vec3 wp, float ndl) {
    vec4 lsPos = uLightSpace[layer] * vec4(wp, 1.0);
    vec3 proj  = lsPos.xyz / lsPos.w * 0.5 + 0.5;
    // Outside the cascade: unshadowed. Read on, the lookup clamps to the map's
    // edge texels and hands back whatever lies along the border -- a mesa far
    // past the last cascade went black, speckled or bright as the camera turned
    // and the border swept across different casters.
    if (proj.z > 1.0 || any(lessThan(proj.xy, vec2(0.0))) ||
        any(greaterThan(proj.xy, vec2(1.0)))) return 0.0;

    // Kept small: the normal offset below does the acne work geometrically, and
    // glPolygonOffset in the depth pass covers the rest. A large depth bias only
    // detaches the shadow from its caster (peter-panning).
    float bias = max(0.0010 * (1.0 - ndl), 0.00025) * (1.0 + float(layer) * 0.35);
    float ref  = proj.z - bias;

    vec2  size = vec2(textureSize(uShadowMap, 0).xy);
    vec2  t    = proj.xy * size - 0.5;   // texel-centre units
    float bx, by;
    vec4  ox, oy, wx, wy;
    pcfAxis(t.x, bx, ox, wx);
    pcfAxis(t.y, by, oy, wy);
    vec2 inv = 1.0 / size;

    float lit = 0.0;
    for (int j = 0; j < 4; ++j) {
        float v = (by + oy[j] + 0.5) * inv.y;
        float row = 0.0;
        for (int i = 0; i < 4; ++i) {
            float u = (bx + ox[i] + 0.5) * inv.x;
            row += wx[i] * texture(uShadowMap, vec4(u, v, float(layer), ref));
        }
        lit += wy[j] * row;
    }
    lit /= dot(wx, vec4(1.0)) * dot(wy, vec4(1.0));
    return 1.0 - lit;
}

float computeShadow(int layer, vec3 N, vec3 L) {
    // Past the last cascade there is no shadow to read, and over the last tenth
    // of it the shadow fades out -- where sunshadow.glsl fades the grass's and
    // the trees' -- so the end of the shadowed range is no line on the ground.
    if (uCascadeCount <= 0) return 0.0;
    float reach = uCascadeSplits[uCascadeCount - 1];
    if (vViewDepth >= reach) return 0.0;
    float keep = 1.0 - smoothstep(0.9 * reach, reach, vViewDepth);

    float ndl = clamp(dot(N, L), 0.0, 1.0);

    // Normal offset: move the lookup off the surface by about one shadow texel,
    // more as the light grazes. This is what actually removes acne -- and unlike a
    // depth bias it doesn't slide the shadow away from the object's contact point.
    vec3 wp = vWorldPos + N * shadowTexelWorld(layer) * (1.0 + 2.0 * (1.0 - ndl));
    float shadow = shadowPcf(layer, wp, ndl);

    // Cascade blend: cross-fade into the next cascade over the last stretch of
    // this one. Without it the filter width (and bias) jump at the split, and the
    // jump draws a visible line straight across the ground.
    if (layer + 1 < uCascadeCount) {
        float split = uCascadeSplits[layer];
        float prev  = (layer == 0) ? 0.0 : uCascadeSplits[layer - 1];
        float t = smoothstep(mix(prev, split, 0.85), split, vViewDepth);
        if (t > 0.001) {
            vec3 wp2 = vWorldPos +
                       N * shadowTexelWorld(layer + 1) * (1.0 + 2.0 * (1.0 - ndl));
            shadow = mix(shadow, shadowPcf(layer + 1, wp2, ndl), t);
        }
    }
    return shadow * keep;
}

// --- Cheap procedural value-noise fBm for surface micro-detail -------------
float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 345.45));
    p += dot(p, p + 34.345);
    return fract(p.x * p.y);
}

float vnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1, 0));
    float c = hash21(i + vec2(0, 1));
    float d = hash21(i + vec2(1, 1));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float detailFbm(vec2 p) {
    float sum = 0.0, amp = 0.5;
    for (int i = 0; i < 4; ++i) {
        sum += amp * vnoise(p);
        p   *= 2.0;
        amp *= 0.5;
    }
    return sum;
}

// --- Window grid ------------------------------------------------------------
// The emissive contribution of the procedural windows at this fragment, in
// linear light and already scaled by uWindowGlow. Zero on horizontal faces.
vec3 windowEmission(vec3 wp, vec3 n) {
    // Roofs and soffits get none. A horizontal face has no windows, and a grid
    // running over one is the giveaway the moment a track climbs above the
    // district -- which in this engine it does.
    float wall = 1.0 - smoothstep(0.55, 0.75, abs(n.y));
    if (wall <= 0.0) return vec3(0.0);

    // Run the grid along whichever horizontal axis the wall does NOT face, so
    // the windows read across it on all four sides of a box.
    float across = (abs(n.x) > abs(n.z)) ? wp.z : wp.x;
    vec2  cell   = vec2(across, wp.y) / max(uWindowCell, vec2(0.5));
    vec2  id     = floor(cell);
    vec2  f      = fract(cell);
    // Keep the hash's input small. hash21 is a fract() of a product, so a district
    // laid out a few thousand metres from the origin hands it numbers big enough
    // that float precision collapses the pattern into visible bands of identical
    // windows. Wrapping the cell id repeats the layout every ~1.7 km instead,
    // which is a repeat nobody is going to catch at 500 km/h.
    id = mod(id, 512.0);
    vec2  w      = fwidth(cell) + 1e-5;

    // The pane sits inside the cell; the margin left over is the mullion and the
    // floor slab, and it is that dark border which makes a window a window.
    // Edges softened by their own screen-space width: these are hard rectangles
    // on a facade crossed at 500 km/h, and unfiltered they crawl with sparkle.
    //
    // Thinner margins than the first version: a curtain wall is mostly glass with
    // a slim mullion, and the fat borders that were here turned a facade into a
    // chequerboard of white blocks -- which is what a generated tower looks like
    // and a photographed one never does.
    float pane = smoothstep(0.10 - w.x, 0.10 + w.x, f.x)
               * (1.0 - smoothstep(0.90 - w.x, 0.90 + w.x, f.x))
               * smoothstep(0.15 - w.y, 0.15 + w.y, f.y)
               * (1.0 - smoothstep(0.88 - w.y, 0.88 + w.y, f.y));

    vec3 warm = pow(uWindowColor, vec3(2.2));
    vec3 cold = vec3(0.55, 0.68, 0.95);   // fluorescent office white

    // Whole floors go dark together now and then (plant rooms, empty storeys):
    // a per-ROW draw on top of the per-window one, because fully independent
    // windows read as television static rather than as a building at dusk.
    float rowLit = step(0.12, hash21(vec2(id.y, uWindowSeed * 7.13)));
    // ...and whole COLUMNS: a building has stairs, lifts and risers in it, and
    // they run the full height with no windows worth lighting. Without this the
    // grid is uniform in one axis and reads as wallpaper; with it a facade has
    // vertical structure, which is most of what the eye reads off a real one.
    float colLit = step(0.14, hash21(vec2(uWindowSeed * 3.31, id.x)));
    // Every so often a floor is lit end to end -- a trading floor, a lobby, a
    // cleaning shift. One bright band across an otherwise speckled facade is the
    // single most convincing detail in a night photograph of an office block.
    float rowFull = step(0.955, hash21(vec2(id.y * 1.7, uWindowSeed * 5.1)));
    float lit    = max(rowFull,
                       step(hash21(id + uWindowSeed), uWindowLit) * rowLit * colLit);

    // Per-window variation in brightness and colour temperature, keyed off the
    // same cell through different bands of the hash. The spread is narrower than
    // it was: at 0.45..1.30 the bright windows blew out and the dim ones read as
    // holes, and a facade of holes is the chequerboard again.
    float v    = hash21(id.yx + uWindowSeed * 3.7);
    float cool = hash21(id * 1.37 + uWindowSeed * 11.9);
    // An unlit pane is not black. Glass at night carries the city around it --
    // a faint, cold reflection -- and that floor of light is what stops the grid
    // reading as punched holes in a wall.
    // Contrast, restored. The finer pitch and the slimmer mullions put roughly
    // twice as much glass on a facade as before, so the levels that used to read
    // as "some windows are on" now read as "the wall is a lamp": every value here
    // came down when the grid got denser, and they have to move together.
    float level = mix(0.028, 0.34 + 0.34 * v, lit);
    vec3  near  = mix(warm, cold, mix(0.75, cool * 0.55, lit)) * level * pane;

    // Beyond the distance where a cell covers a pixel, stop resolving individual
    // windows and fade to what the grid integrates to (mean brightness * lit
    // fraction * pane area * the rows that stayed lit). A distant facade should
    // be an even glow, and asking for per-window detail there buys only aliasing.
    // What the grid integrates to, for the distance where a cell is smaller than
    // a pixel: mean brightness x lit fraction x pane area, plus the floor the
    // unlit panes now carry (see `level`).
    vec3  avg = mix(warm, cold, 0.28) * (0.51 * uWindowLit + 0.028) * 0.58 * 0.86;
    float far = clamp(max(w.x, w.y) * 1.6 - 0.35, 0.0, 1.0);
    return mix(near, avg, far) * uWindowGlow * wall;
}

// Triplanar sampling: project the texture along the three world axes and blend
// by the (squared) normal, so steep terrain doesn't stretch a flat UV.
//
// The derivatives are passed IN (dpdx/dpdy of the world position) and the samples
// use textureGrad rather than plain texture(). That is not a micro-optimisation:
// these calls sit inside the layer loop's `if (w > 0.0)`, and a texture() with
// implicit LOD inside non-uniform control flow has *undefined* derivatives --
// neighbouring pixels of a quad take different branches, so the finite difference
// the hardware forms is garbage and it picks a wrong mip. Since the three
// projections mix per pixel, the wrongness lands diagonally and swims as the
// camera turns: the diagonal, view-direction-dependent moire on the terrain.
// Wrap a scaled world-space UV into [0,1). With GL_REPEAT this samples exactly
// the same texels -- but far from the origin the un-wrapped coordinate is a big
// float with barely any sub-texel bits left, which quantises the filter into
// bands. Safe only because the sampling below passes its derivatives explicitly:
// a fract() seam would otherwise wreck the implicit LOD along one pixel row.
vec2 wrapUv(vec2 uv) { return fract(uv); }

// The three projections' weights, with the ones that would add next to nothing
// dropped and the rest renormalised. A meadow is all top projection: sampling
// the two side ones anyway, for every layer and its normal map, was two thirds
// of the terrain's texture fetches for a percent or two of its colour.
vec3 triplanarWeights(vec3 n) {
    vec3 bw = pow(abs(n), vec3(4.0));
    bw /= (bw.x + bw.y + bw.z);
    bw = max(bw - 0.02, 0.0);
    return bw / (bw.x + bw.y + bw.z);
}

vec3 triplanar(sampler2D tex, vec3 wp, vec3 n, float scale, vec3 dpdx, vec3 dpdy) {
    vec3 bw = triplanarWeights(n);
    vec3 c  = vec3(0.0);
    if (bw.x > 0.0)
        c += textureGrad(tex, wrapUv(wp.zy * scale), dpdx.zy * scale, dpdy.zy * scale).rgb * bw.x;
    if (bw.y > 0.0)
        c += textureGrad(tex, wrapUv(wp.xz * scale), dpdx.xz * scale, dpdy.xz * scale).rgb * bw.y;
    if (bw.z > 0.0)
        c += textureGrad(tex, wrapUv(wp.xy * scale), dpdx.xy * scale, dpdy.xy * scale).rgb * bw.z;
    return c;
}

// Triplanar normal mapping (Whiteout blend): reorient each plane's tangent-space
// normal onto the geometry normal, then blend by the (squared) normal. Same
// explicit-derivative treatment as the colour path above.
vec3 triplanarNormal(sampler2D nmap, vec3 wp, vec3 n, float scale,
                     vec3 dpdx, vec3 dpdy) {
    vec3 bw = triplanarWeights(n);
    vec3 sum = vec3(0.0);
    if (bw.x > 0.0) {
        vec3 tx = textureGrad(nmap, wrapUv(wp.zy * scale), dpdx.zy * scale, dpdy.zy * scale).xyz * 2.0 - 1.0;
        tx = vec3(tx.xy + n.zy, abs(tx.z) * n.x);
        sum += tx.zyx * bw.x;
    }
    if (bw.y > 0.0) {
        vec3 ty = textureGrad(nmap, wrapUv(wp.xz * scale), dpdx.xz * scale, dpdy.xz * scale).xyz * 2.0 - 1.0;
        ty = vec3(ty.xy + n.xz, abs(ty.z) * n.y);
        sum += ty.xzy * bw.y;
    }
    if (bw.z > 0.0) {
        vec3 tz = textureGrad(nmap, wrapUv(wp.xy * scale), dpdx.xy * scale, dpdy.xy * scale).xyz * 2.0 - 1.0;
        tz = vec3(tz.xy + n.xy, abs(tz.z) * n.z);
        sum += tz.xyz * bw.z;
    }
    return normalize(sum);
}

#ifdef FITZEL_WEB
// triplanar()/triplanarNormal() for one layer of a texture array.
vec3 triplanarArr(sampler2DArray tex, float layer, vec3 wp, vec3 n, float scale,
                  vec3 dpdx, vec3 dpdy) {
    vec3 bw = triplanarWeights(n);
    vec3 c  = vec3(0.0);
    if (bw.x > 0.0)
        c += textureGrad(tex, vec3(wrapUv(wp.zy * scale), layer), dpdx.zy * scale, dpdy.zy * scale).rgb * bw.x;
    if (bw.y > 0.0)
        c += textureGrad(tex, vec3(wrapUv(wp.xz * scale), layer), dpdx.xz * scale, dpdy.xz * scale).rgb * bw.y;
    if (bw.z > 0.0)
        c += textureGrad(tex, vec3(wrapUv(wp.xy * scale), layer), dpdx.xy * scale, dpdy.xy * scale).rgb * bw.z;
    return c;
}

vec3 triplanarNormalArr(sampler2DArray nmap, float layer, vec3 wp, vec3 n,
                        float scale, vec3 dpdx, vec3 dpdy) {
    vec3 bw = triplanarWeights(n);
    vec3 sum = vec3(0.0);
    if (bw.x > 0.0) {
        vec3 tx = textureGrad(nmap, vec3(wrapUv(wp.zy * scale), layer), dpdx.zy * scale, dpdy.zy * scale).xyz * 2.0 - 1.0;
        tx = vec3(tx.xy + n.zy, abs(tx.z) * n.x);
        sum += tx.zyx * bw.x;
    }
    if (bw.y > 0.0) {
        vec3 ty = textureGrad(nmap, vec3(wrapUv(wp.xz * scale), layer), dpdx.xz * scale, dpdy.xz * scale).xyz * 2.0 - 1.0;
        ty = vec3(ty.xy + n.xz, abs(ty.z) * n.y);
        sum += ty.xzy * bw.y;
    }
    if (bw.z > 0.0) {
        vec3 tz = textureGrad(nmap, vec3(wrapUv(wp.xy * scale), layer), dpdx.xy * scale, dpdy.xy * scale).xyz * 2.0 - 1.0;
        tz = vec3(tz.xy + n.xy, abs(tz.z) * n.z);
        sum += tz.xyz * bw.z;
    }
    return normalize(sum);
}
#endif

// One layer's coverage: 1 inside its [start,end] band, smoothly 0 outside. A
// fixed feather softens both edges so adjacent bands cross-fade.
float band(float x, float start, float end, float feather) {
    return smoothstep(start - feather, start + feather, x) *
           (1.0 - smoothstep(end - feather, end + feather, x));
}

// Triplanar-sample a layer by index using CONSTANT sampler indices only --
// GLSL 3.30 forbids indexing a sampler array with a non-constant expression.
vec3 layerTriplanar(int i, vec3 wp, vec3 n, float scale, vec3 dpdx, vec3 dpdy) {
#ifdef FITZEL_WEB
    return triplanarArr(uLayerArr, float(i), wp, n, scale, dpdx, dpdy);
#else
    if (i == 0) return triplanar(uLayerTex[0], wp, n, scale, dpdx, dpdy);
    if (i == 1) return triplanar(uLayerTex[1], wp, n, scale, dpdx, dpdy);
    if (i == 2) return triplanar(uLayerTex[2], wp, n, scale, dpdx, dpdy);
    if (i == 3) return triplanar(uLayerTex[3], wp, n, scale, dpdx, dpdy);
    if (i == 4) return triplanar(uLayerTex[4], wp, n, scale, dpdx, dpdy);
    return triplanar(uLayerTex[5], wp, n, scale, dpdx, dpdy);
#endif
}

// Same constant-index dispatch for the per-layer normal maps.
vec3 layerTriplanarNormal(int i, vec3 wp, vec3 n, float scale, vec3 dpdx, vec3 dpdy) {
#ifdef FITZEL_WEB
    return triplanarNormalArr(uLayerNormArr, float(i), wp, n, scale, dpdx, dpdy);
#else
    if (i == 0) return triplanarNormal(uLayerNorm[0], wp, n, scale, dpdx, dpdy);
    if (i == 1) return triplanarNormal(uLayerNorm[1], wp, n, scale, dpdx, dpdy);
    if (i == 2) return triplanarNormal(uLayerNorm[2], wp, n, scale, dpdx, dpdy);
    if (i == 3) return triplanarNormal(uLayerNorm[3], wp, n, scale, dpdx, dpdy);
    if (i == 4) return triplanarNormal(uLayerNorm[4], wp, n, scale, dpdx, dpdy);
    return triplanarNormal(uLayerNorm[5], wp, n, scale, dpdx, dpdy);
#endif
}

// Constant-index dispatch for the paint slots, as layerTriplanar does for the
// terrain and for the same reason: GLSL 3.30 will not index a sampler array with
// a value it cannot fold at compile time.
vec3 paintTriplanar(int i, vec3 wp, vec3 n, vec3 dpdx, vec3 dpdy) {
#ifdef FITZEL_WEB
    // The painted object's own slots, bound where the terrain's layers go.
    float scale = i == 0 ? uPaintScale[0] : i == 1 ? uPaintScale[1]
                : i == 2 ? uPaintScale[2] : uPaintScale[3];
    return triplanarArr(uLayerArr, float(i), wp, n, scale, dpdx, dpdy);
#else
    if (i == 0) return triplanar(uPaintTex[0], wp, n, uPaintScale[0], dpdx, dpdy);
    if (i == 1) return triplanar(uPaintTex[1], wp, n, uPaintScale[1], dpdx, dpdy);
    if (i == 2) return triplanar(uPaintTex[2], wp, n, uPaintScale[2], dpdx, dpdy);
    return triplanar(uPaintTex[3], wp, n, uPaintScale[3], dpdx, dpdy);
#endif
}

// The painted slots over an object's own albedo. The cover -- how much of this
// fragment was hand-painted -- comes out of the weights that actually landed on
// a FILLED slot: 0 leaves the material untouched, 1 replaces it. Weight sitting
// in an empty slot counts for nothing, or clearing a slot would fade the object
// away to grey instead of just undoing that colour.
//
// There is deliberately no automatic height/slope blend underneath, as there is
// on the terrain: an object is whatever its material says until somebody paints
// on it, and a wall that turned to grass everywhere it was NOT painted would be
// the opposite of a brush.
void meshPaintOverlay(vec3 wp, vec3 n, vec3 dpdx, vec3 dpdy, inout vec3 albedo) {
    // Never on the terrain: it has weights of its own and its own way of reading
    // them, so a stale uMeshPaint from an object drawn earlier would paint the
    // ground with the last wall's textures.
    if (uMeshPaint != 1 || uColorMode == 1) return;
    vec4  paint = clamp(vPaint, 0.0, 1.0);
    vec3  acc   = vec3(0.0);
    float wsum  = 0.0;
    for (int i = 0; i < 4; ++i) {         // four slots = one vertex vec4
        if (uPaintHas[i] != 1) continue;  // an empty slot paints nothing
        float w = paint[i];
        if (w <= 0.0) continue;
        acc  += paintTriplanar(i, wp, n, dpdx, dpdy) * w;
        wsum += w;
    }
    if (wsum < 1e-4) return;
    albedo = mix(albedo, acc / wsum, clamp(wsum, 0.0, 1.0));
}

// Height- and slope-driven terrain surface: blends the configured texture layers
// by coverage, producing both the albedo and the perturbed normal in one pass.
// Layer coverage (height band x slope band) weights both, so a layer's normal
// map only shows where its texture shows. uNormalStrength dials the relief in.
void terrainSurface(vec3 wp, vec3 n, float detail, out vec3 albedo, out vec3 normalOut) {
    normalOut = n;
    if (uLayerCount == 0) { albedo = uAlbedo; return; } // no layers -> flat base

    // Screen-space derivatives of the world position, taken HERE -- in uniform
    // control flow -- and handed to every triplanar sample below. See triplanar().
    vec3 dpdx = dFdx(vRelPos);   // = dFdx(wp), without wp's lost digits (lit.vert)
    vec3 dpdy = dFdy(vRelPos);

    float slopeDeg = degrees(acos(clamp(n.y, -1.0, 1.0))); // 0 flat .. 90 vertical
    float h        = wp.y + (detail - 0.5) * 3.0;          // jitter the height edges

    // Manual texture paint (layers 0..3): `paintCover` is how much of this fragment
    // was hand-painted. Where painted, the automatic height/slope weights are faded
    // out and the painted layer weights take over; unpainted (paint == 0) leaves the
    // automatic blend untouched, so this is a pure additive override.
    vec4  paint      = clamp(vPaint, 0.0, 1.0);
    float paintCover = clamp(paint.x + paint.y + paint.z + paint.w, 0.0, 1.0);

    vec3  cols[MAX_TERRAIN_LAYERS];
    vec3  nrms[MAX_TERRAIN_LAYERS];
    float ws[MAX_TERRAIN_LAYERS];
    float wsum = 0.0;
    for (int i = 0; i < MAX_TERRAIN_LAYERS; ++i) {
        ws[i] = 0.0; cols[i] = vec3(0.0); nrms[i] = n;
        if (i >= uLayerCount) continue;
        vec4  b = uLayerBand[i];
        float autoW = band(h, b.x, b.y, 1.5) * band(slopeDeg, b.z, b.w, 6.0);
        // In the woods the forest floor layer wins over whatever the height
        // and slope bands would have laid there.
        if (uForestLayer >= 0 && gWoods > 0.0)
            autoW = (i == uForestLayer) ? max(autoW, gWoods * 1.3)
                                        : autoW * (1.0 - 0.85 * gWoods);
        float pw    = (i < 4) ? paint[i] : 0.0;
        float w     = autoW * (1.0 - paintCover) + pw;
        if (w > 0.0) {
            cols[i] = layerTriplanar(i, wp, n, uLayerScale[i], dpdx, dpdy);
            nrms[i] = (uLayerHasNorm[i] == 1)
                    ? layerTriplanarNormal(i, wp, n, uLayerScale[i], dpdx, dpdy) : n;
            ws[i] = w;
            wsum += w;
        }
    }
    if (wsum < 1e-4) { albedo = uAlbedo; return; } // gap between bands -> flat base

    // Height blending. Two layers cross-faded by weight alone are a smear: grass
    // and rock at 50/50 is a muddy olive over the whole band. Real ground does
    // not mix like that -- the rock's high points break through the grass and the
    // grass fills its hollows. Each texel's brightness stands in for its height
    // (a rock face's lit tops, a grass tuft's tips), and within the transition
    // the higher surface wins; `depth` is how far below the top a layer may be
    // and still show. uHeightBlend 0 is the plain cross-fade, as before.
    if (uHeightBlend > 0.0) {
        const float depth = 0.2;
        float top = -1e9;
        for (int i = 0; i < MAX_TERRAIN_LAYERS; ++i)
            if (ws[i] > 0.0)
                top = max(top, ws[i] / wsum + dot(cols[i], vec3(0.299, 0.587, 0.114)));
        float nsum = 0.0;
        for (int i = 0; i < MAX_TERRAIN_LAYERS; ++i) {
            if (ws[i] <= 0.0) continue;
            float lin = ws[i] / wsum;
            float hb  = max(lin + dot(cols[i], vec3(0.299, 0.587, 0.114)) - (top - depth), 0.0);
            ws[i] = mix(lin, hb, clamp(uHeightBlend, 0.0, 1.0));
            nsum += ws[i];
        }
        wsum = max(nsum, 1e-6);
    }
    vec3 acc = vec3(0.0), nacc = vec3(0.0);
    for (int i = 0; i < MAX_TERRAIN_LAYERS; ++i) {
        acc  += cols[i] * ws[i];
        nacc += nrms[i] * ws[i];
    }
    albedo = acc / wsum;
    vec3 mapped = normalize(nacc / wsum);
    normalOut = normalize(mix(n, mapped, clamp(uNormalStrength, 0.0, 1.0)));
}

// Apply exponential height fog with sun-tinted in-scatter to a shaded colour.
vec3 applyFog(vec3 color, vec3 worldPos, vec3 eye, vec3 lightDir) {
    vec3  toFrag = worldPos - eye;
    float dist   = length(toFrag);
    vec3  rd     = toFrag / max(dist, 1e-4);

    float b = uFogHeightFalloff;
    float c = uFogDensity * exp(-(eye.y - uFogHeight) * b);
    float od;
    if (abs(rd.y) > 1e-4) od = c * (1.0 - exp(-b * rd.y * dist)) / (b * rd.y);
    else                  od = c * dist;
    float fog = 1.0 - exp(-max(od, 0.0));

    float sunAmt = pow(max(dot(rd, normalize(lightDir)), 0.0), 4.0);
    vec3  fogCol = mix(uFogColor, uFogSunColor, sunAmt);
    return mix(color, fogCol, clamp(fog, 0.0, 1.0));
}

// Perturb the geometry normal `N` by a tangent-space normal map, building the
// TBN basis from screen-space derivatives (no per-vertex tangents needed).
// --- Rain rings ---------------------------------------------------------------
// Drops landing on wet ground, faked outright: no particles, no geometry, no extra
// draw call. World space is cut into cells, each cell drips once per cycle staggered
// by its own hash, and a ring spreads from a random spot inside it.
//
// The wave's radial slope goes straight into the normal instead of building a height
// field and differencing it -- the derivative of a sine is another sine, so one cheap
// term per drop replaces three samples. Nothing is stored between frames: a drop's
// whole life is a function of the clock and its cell -- hash21 above is the whole
// state.
// `amount` is how hard a drop hits: the standing water under it times the
// surface's own strength dial, so it runs past 1.
// `density` is how many of them there are: the fraction of cells that drip at all
// in a given cycle. It is a separate number from `amount` on purpose. Amount is
// how hard a drop hits -- the wetness under it, the surface's own dial -- and
// density is how much rain is falling, and thinning the RATE is what less rain
// actually looks like. Fading the same drops towards flat instead (which is what
// this did while the rain intensity was folded into `amount`) makes a drizzle
// read as a downpour seen through frosted glass.
vec3 rainRings(vec3 N, vec2 wp, float amount, float density, float time) {
    if (amount * density <= 0.002) return N;   // dry: not a single hash
    const float kCell  = 0.5;           // metres between drops
    const float kFreq  = 34.0;          // ring wavelength
    const float kRate  = 1.9;           // drops per second per cell
    // Tilt at full strength. ~0.4 of lateral push on a unit normal is about 11
    // degrees -- enough to catch the sun. (The first cut used 0.05, i.e. 1.5
    // degrees, which is invisible on anything but a mirror.)
    const float kTilt  = 0.4;
    vec2 cell = floor(wp / kCell);
    vec2 tilt = vec2(0.0);
    // 3x3 neighbourhood: a ring reaches half a cell, so a drop can never expand in
    // from further out than its neighbours -- no popping at the cell borders.
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2  c     = cell + vec2(x, y);
            float phase = time * kRate + hash21(c);     // its own schedule
            float age   = fract(phase);
            // Which drop of that schedule this is, wrapped to keep the hash's
            // input small: an unwrapped counter is in the thousands after ten
            // minutes of uptime, and fract() of a product that large has only a
            // handful of distinct values left -- the scatter would collapse back
            // into a pattern exactly when nobody is watching for it any more.
            float cyc   = mod(floor(phase), 89.0);
            // Not every cell drips every cycle when the rain is light. Its own
            // hash, so which drops survive is stable per cell per cycle rather
            // than flickering; and taken on the CYCLE so a thinned-out rain is
            // still rain everywhere rather than the same sparse pattern.
            if (hash21(c * 1.31 + cyc + 11.0) > density) continue;
            // Where it lands. The cycle has to be in here: hashing the cell alone
            // pins every cell's drop to the same square centimetre for ever, so
            // the rings blink on and off in a fixed grid instead of falling --
            // which is the one thing rain must never look like.
            vec2  at  = (c + vec2(hash21(c + vec2(7.1, 1.3) + cyc * 0.37),
                                  hash21(c + vec2(3.7, 9.2) + cyc * 0.71))) * kCell;
            vec2  d   = wp - at;
            float r   = length(d);
            float f   = age * kCell * 0.5;               // the expanding front
            if (r > f) continue;                          // ahead of it: still flat
            // A decaying ripple behind the front, dying with the drop. The decay is
            // gentle enough that the ring still reads at its outer edge -- at -7 it
            // had lost 83% of its amplitude by the time it got there, so only the
            // very centre of each drop was doing any work.
            float w = cos((r - f) * kFreq) * exp(-4.0 * r) * (1.0 - age);
            tilt += (d / max(r, 1e-4)) * w;
        }
    }
    N.xz += tilt * amount * kTilt; // gated to up-facing ground by the caller
    return normalize(N);
}

// The basis is the direction u grows in, the direction v grows in, and N.
// A normal map's green points UP THE PICTURE (the OpenGL convention glTF and
// the "NormalGL" maps use). That is the direction v grows in only when the
// picture was stored bottom row first; stored top row first -- every imported
// model's maps -- v grows DOWN the picture, and green has to be flipped, or the
// relief leans the wrong way: every ridge lit from its shadowed side. Measured
// in viewcheck with a map whose every texel leans to the picture's top, on a
// model and on a library material side by side.
vec3 applyNormalMap(vec3 N, vec3 relPos, vec2 uv, sampler2D nmap, bool topDown) {
    vec3 nt = texture(nmap, uv).xyz * 2.0 - 1.0; // tangent-space normal
    if (topDown) nt.y = -nt.y;
    vec3 dp1 = dFdx(relPos), dp2 = dFdy(relPos);   // eye-relative: see vRelPos
    vec2 du1 = dFdx(uv),       du2 = dFdy(uv);
    vec3 dp2p = cross(dp2, N), dp1p = cross(N, dp1);
    vec3 T = dp2p * du1.x + dp1p * du2.x;
    vec3 B = dp2p * du1.y + dp1p * du2.y;
    float len2 = max(dot(T, T), dot(B, B));
    // No UVs to lean on -- a model stored without them has every vertex at
    // (0, 0) -- and there is no frame to tilt the map in: inversesqrt(0) would
    // light the pixel with NaN, white sparks the bloom blows up into balls.
    // The surface keeps its own normal (as treeNormalMap does).
    if (!(len2 >= 1e-24)) return N;
    float inv = inversesqrt(len2);
    return normalize(mat3(T * inv, B * inv, N) * nt);
}

// Drops standing on a wet body: one per cell of a grid laid over the UVs (so
// they stay put on a figure that moves, where a world-space grid would swim
// over the skin), each at its own spot and size, and only some cells carry one
// -- more the wetter it is. Returns the tangent-space normal of the dome under
// `uv` and, in `h`, how far into a drop it is (0 = bare film).
vec3 bodyDrops(vec2 uv, float wet, out float h) {
    const float kCells = 70.0;
    vec2 g = uv * kCells, c = floor(g), f = fract(g);
    vec2 slope = vec2(0.0);
    h = 0.0;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            vec2  o = vec2(i, j);
            float k = hash21(c + o);
            if (k > wet * 0.4) continue;                  // a dry cell
            vec2  at = o + 0.2 + 0.6 * vec2(hash21(c + o + 7.1), hash21(c + o + 13.7));
            float r  = mix(0.10, 0.30, hash21(c + o + 29.3));
            vec2  p  = (f - at) / r;
            float d2 = dot(p, p);
            if (d2 >= 1.0) continue;
            float dome = 1.0 - d2;
            if (dome > h) { h = dome; slope = -2.0 * p; }  // the steeper of two overlaps
        }
    return normalize(vec3(slope * 0.45, 1.0));
}

// The material's own metalness, roughness and baked occlusion, before the
// weather has its say: the sliders, an ORM map scaling them, and the two cases
// that override the material (the terrain's one dial, solid-lit view).
// The same trade PathTrace.cpp's surfaceAt() makes, so a render and the
// viewport agree: uReflectivity is metalness (F0 climbs from a dielectric's
// 4% towards the base colour while the diffuse lobe gives way), uRoughness
// the perceptual roughness, squared into the GGX alpha.
void materialBrdf(out float metal, out float rough, out float occlusion) {
    metal = clamp(uReflectivity, 0.0, 1.0);
    rough = clamp(uRoughness, 0.03, 1.0);
    occlusion = 1.0;   // baked cavity darkening; ambient light only
    if (uHasOrmMap == 1) {
        vec3 orm = texture(uOrmMap, vUV).rgb;
        occlusion = orm.r;
        // A map that averages to (nearly) nothing has no shape to hand out, and
        // the slider's value then applies evenly -- which is also what makes a
        // slider raised on an all-dielectric map do anything at all.
        if (uOrmMean.x > 0.004) rough = clamp(rough * orm.g / uOrmMean.x, 0.03, 1.0);
        if (uOrmMean.y > 0.004) metal = clamp(metal * orm.b / uOrmMean.y, 0.0, 1.0);
    }
    if (uColorMode == 1) {
        // The ground keeps its one dial. Gloss (0..0.4) used to scale a Phong
        // highlight; now it sweeps the terrain from bone dry to damp loam. The
        // default 0.05 lands near 0.9, which is what soil and grass actually are.
        metal = 0.0;
        rough = mix(1.0, 0.35, clamp(uTerrainSpec / 0.4, 0.0, 1.0));
    }
    if (uShade == 2) { metal = 0.0; rough = 0.6; } // solid lit: the light, not the paint
}

// A custom surface shader (sandbox CustomShader.hpp): this file compiled again
// with FITZEL_CUSTOM_SURFACE defined and the user's surface() function put in
// at the marker below. main() hands it the material as the standard path has
// it so far, and carries on from whatever it gives back -- weather, wounds,
// lights, reflections, fog and all.
#ifdef FITZEL_CUSTOM_SURFACE
#include "custom/surface.glsl"
// @@FITZEL_CUSTOM_SURFACE_CODE@@
#endif

void main() {
    // The face's own normal, turned to the eye on the back of a double-sided
    // surface -- otherwise a leaf or a grating seen from behind is lit as if
    // the light were on the other side, which is nearly black.
    vec3 faceN = normalize(vNormal);
    if (uDoubleSided == 1 && !gl_FrontFacing) faceN = -faceN;
    vec3 N = faceN; // smooth geometry normal (drives material masks)

    // The frame the drops on a wet body are bent in, taken HERE: derivatives
    // after the cutout's discard below come back undefined (NaN -- a white
    // figure) on the hair cards that share the body's wetness.
    vec3  bwT = vec3(0.0), bwB = vec3(0.0);
    float bwFade = 0.0;
    if (uBodyWet > 0.0) {
        vec3 dp1 = dFdx(vRelPos), dp2 = dFdy(vRelPos);
        vec2 du1 = dFdx(vUV),       du2 = dFdy(vUV);
        vec3 dp2p = cross(dp2, faceN), dp1p = cross(faceN, dp1);
        bwT = dp2p * du1.x + dp1p * du2.x;
        bwB = dp2p * du1.y + dp1p * du2.y;
        float inv = inversesqrt(max(max(dot(bwT, bwT), dot(bwB, bwB)), 1e-20));
        bwT *= inv; bwB *= inv;
        // Drops smaller than a pixel only sparkle: fade them to the bare film.
        vec2 cells = fwidth(vUV * 70.0);
        bwFade = 1.0 - smoothstep(0.3, 0.9, max(cells.x, cells.y));
    }

    // Procedural micro-detail. It has no mip chain to fall back on, so once a
    // pixel covers more than about one noise period it aliases -- a fixed
    // world-space frequency beating against the pixel grid, which is the other
    // half of the terrain's shimmer. Fade it to its mean (0.5, the neutral value
    // for every consumer) exactly where the footprint outruns it.
    float detail = 0.5;
    if (uColorMode == 1) {
        vec2  dp   = fwidth(vRelPos.xz * uDetailScale); // periods per pixel
        float fade = 1.0 - smoothstep(0.35, 1.0, max(dp.x, dp.y));
        detail = mix(0.5, detailFbm(vWorldPos.xz * uDetailScale), fade);
    }

    vec3 albedo;
    vec3 terrainNrm = N; // terrain's perturbed normal (filled in layer mode)
    float texA = 1.0; // texture alpha, folded into the output alpha
    float glassFilm = 0.0; // glass: how much of the pane its picture covers (below)
    // Taken out here, in uniform control flow, for the meadow below.
    float groundPx = length(fwidth(vRelPos.xz));
    if (uColorMode == 1) {
        gWoods = ecoSample(vWorldPos.xz, vWorldPos.y, N.y).y;
        terrainSurface(vWorldPos, N, detail, albedo, terrainNrm);
        // Past the trees' shadow range the canopy still stands over its floor,
        // and between the impostors what shows is shade and crowns, not leaf
        // litter in the sun: the floor goes the canopy's dark green there.
        float canopyShade = gWoods * smoothstep(90.0, 160.0, length(vWorldPos - uViewPos));
        albedo = mix(albedo, pow(uCanopy * 0.55, vec3(1.0 / 2.2)), 0.7 * canopyShade);
        // Past the blades, the field's colour: without it the valley is bare
        // soil from a hundred metres on (see meadow.glsl). The soil's relief
        // goes with it -- a meadow hides the pebbles it grows between.
        if (uMeadowFar > 0.0) {
            float t = smoothstep(uMeadowNear, uMeadowFar, length(vWorldPos - uViewPos))
                    * uMeadowAmount;
            if (t > 0.0) {
                // How wet the ground is where the grass grows: the blades take
                // their colour from it (dry = straw) and thin out where it is
                // too dry for them.
                float lush = uMeadowLush;
                if (uMoistRect.w > 0.0) {
                    vec2 muv = ((vWorldPos.xz - uMoistRect.xy) / uMoistRect.z + 0.5) / uMoistRect.w;
                    if (all(greaterThan(muv, vec2(0.0))) && all(lessThan(muv, vec2(1.0))))
                        lush = textureLod(uMoistTex, muv, 0.0).g;
                }
                float thin = (lush < 0.22) ? uGrassDry * mix(0.35, 0.75, lush / 0.22) : 1.0;
                float cover = t * meadowCover(vWorldPos.xz, vWorldPos.y, N.y,
                                              uWaterLevel, uGrassTop, groundPx)
                            * (1.0 - 0.9 * gWoods) * clamp(thin * 1.4, 0.0, 1.0);
                vec3 m = pow(pow(meadowColour(vWorldPos.xz, lush, groundPx),
                                 vec3(2.2)) * uGrassTint, vec3(1.0 / 2.2));
                albedo     = mix(albedo, m, cover);
                terrainNrm = normalize(mix(terrainNrm, N, cover));
            }
        }
    } else if (uColorMode == 2) {
        vec4 t = texture(uTexture, vUV);
        albedo = t.rgb * uTint; texA = t.a;
        // Glass with a picture: the picture is a film ON the pane -- dust, grime,
        // a smear -- lit like any other surface, its alpha how much of the pane
        // it covers. The tint is then the glass's own colour, the one what is
        // seen through takes (below), and the film's alpha is not the pane's:
        // the pane stays whole where nothing lies on it.
        if (uGlass == 1) { albedo = t.rgb; glassFilm = texA; texA = 1.0; }
    } else {
        albedo = uAlbedo;
    }
    // Hand-painted layers on a modelled object. Guarded by a uniform so the
    // derivatives below are taken in uniform control flow; the sampling inside
    // uses them explicitly (textureGrad), which is what makes it safe to reach
    // for them from a branch that varies per fragment.
    if (uMeshPaint == 1)
        meshPaintOverlay(vWorldPos, N, dFdx(vRelPos), dFdy(vRelPos), albedo);
    // Masked transparency ("transparency map", Cutout mode): drop fully/mostly
    // transparent texels before any lighting so they never write colour or depth.
    if (uAlphaCutout == 1 && texA < uAlphaCutoff) discard;
    // Dissolving: gone below the threshold, glowing just above it.
    float dissolveEdge = 0.0;
    float dissolveDark = 0.0;     // in blocks: how far the surface has gone over to black
    bool  dissolveGone = false;   // in blocks: cut at the end, with the wounds
    if (uDissolveCell > 0.0) {
        // (the derivatives first, while every fragment of the quad is still here)
        // The grid runs from the world's origin, so what is built on it (a wall of
        // blocks at whole metres) comes and goes in its own cubes. A surface lying
        // on one of its planes belongs to the cube behind it -- measured a hair
        // inside -- or it would flicker between the two either side.
        vec3 q  = vWorldPos / uDissolveCell;
        vec3 qw = max(fwidth(q), vec3(1e-5));
        vec3 ci = floor(q - faceN * 0.01);
        // the front measured to the cube's middle: a cube goes whole, never cut by a sphere
        float share = dissolveShare((ci + 0.5) * uDissolveCell);
        float band  = uDissolveBand > 0.0 ? uDissolveBand : 0.35;
        if (share > -band) {          // (a cube shows the band before anything of it goes)
            float dn = dissolveCellAt(ci);
            dissolveGone = dn < share;
            float t = 1.0 - clamp((dn - share) / band, 0.0, 1.0);   // 0 untouched .. 1 at the cut
            dissolveDark = smoothstep(0.0, 0.45, t);
            // The cube's edges where they cross this surface: the grid's planes, in
            // pixels from here, less the planes the surface runs along (a floor is
            // not crossed by the level it lies at). At least a pixel wide, wider near.
            vec3 px   = (0.5 - abs(fract(q) - 0.5)) / qw;
            vec3 hw   = max(vec3(0.75), 0.03 / qw);
            vec3 line = (1.0 - smoothstep(hw, hw + 1.0, px)) * (1.0 - smoothstep(0.7, 0.95, abs(faceN)));
            float edge = max(line.x, max(line.y, line.z));
            dissolveEdge = edge * smoothstep(0.05, 0.5, t) + 0.02 * smoothstep(0.93, 1.0, t);
        }
    } else {
        float share = dissolveShare(vWorldPos);
        if (share > 0.0) {
            float dn = dissolveAt(vWorldPos);
            if (dn < share) discard;
            dissolveEdge = 1.0 - smoothstep(share, share + 0.06, dn);
            dissolveEdge *= dissolveEdge;
        }
    }
    // (cut at the very end: what is thrown away here would leave the derivatives
    // the normal map below takes undefined on its neighbours)
    if (uWounds > 0) woundField();
    float woundRaw = 1.0 - smoothstep(1.02, 1.42, gWoundEdge);   // the torn edge
    bool  woundMeat = uWounds > 0 && !gl_FrontFacing;

    // The modes that do not want the material leave here, before anything is
    // done with it -- after the cutout above, though, or a leaf card would come
    // back as the rectangle it is drawn on.
    if (uShade == 3) {                       // wireframe: the lines, one colour
        FragColor = vec4(toOutput(pow(kShadeWire, vec3(2.2))), 1.0);
        return;
    }
    if (uShade == 1) {
        // Solid: a fixed studio light over the geometry normal, deliberately
        // NOT the scene's sun. A shape has to stay readable while the sun is
        // being moved, at night, and in a scene whose lighting is the thing
        // currently broken.
        const vec3 kStudio = normalize(vec3(0.35, 0.75, 0.55));
        const float wrap = 0.35;             // light that wraps past the terminator
        float ndl = (dot(faceN, kStudio) + wrap) / (1.0 + wrap);
        FragColor = vec4(toOutput(pow(kShadeClay, vec3(2.2)) *
                                  (0.18 + 0.82 * clamp(ndl, 0.0, 1.0))), 1.0);
        return;
    }
    if (uShade == 2) albedo = kShadeClay;    // solid lit: the scene's light, no texture

    albedo = pow(albedo, vec3(2.2)); // sRGB -> linear for correct lighting

    // The material's metalness, roughness and occlusion (the weather adjusts
    // them further down).
    float metal, rough, occlusion;
    materialBrdf(metal, rough, occlusion);

    // The custom surface: everything the material has decided so far goes in,
    // and what comes back is the material from here on. Its alpha clip is
    // carried to the end of main(): derivatives are taken after this point.
    vec3 customEmission = vec3(0.0);
    bool customCut      = false;
#ifdef FITZEL_CUSTOM_SURFACE
    vec3 customN = N;
    if (uShade == 0) {
        Surface sf;
        sf.position       = vWorldPos;
        sf.objectPosition = vModelT;
        sf.viewDir        = dot(uOrthoFront, uOrthoFront) > 0.5 ? -uOrthoFront
                                                                : normalize(uViewPos - vWorldPos);
        sf.geometryNormal = faceN;
        sf.uv             = vUV;
        sf.time           = fz_Time;
        sf.albedo         = albedo;
        sf.alpha          = texA;
        sf.normal         = (uHasNormalMap == 1)
                          ? applyNormalMap(N, vRelPos, vUV, uNormalMap, uNormalTopDown == 1) : N;
        sf.roughness      = rough;
        sf.metallic       = metal;
        sf.occlusion      = occlusion;
        sf.emission       = vec3(0.0);
        surface(sf);
        albedo    = clamp(sf.albedo, vec3(0.0), vec3(1.0));
        texA      = clamp(sf.alpha, 0.0, 1.0);
        customN   = (dot(sf.normal, sf.normal) > 1e-8 && !any(isnan(sf.normal)))
                  ? normalize(sf.normal) : faceN;
        rough     = clamp(sf.roughness, 0.03, 1.0);
        metal     = clamp(sf.metallic, 0.0, 1.0);
        occlusion = clamp(sf.occlusion, 0.0, 1.0);
        customEmission = any(isnan(sf.emission)) ? vec3(0.0) : max(sf.emission, vec3(0.0));
        customCut = uAlphaCutout == 1 && texA < uAlphaCutoff;
    }
#endif

    if (uWounds > 0) {
        float fine = dzNoise(vPaint.xyz / gWoundSize * 9.0);
        vec3  blood = vec3(0.10, 0.004, 0.004) * (0.6 + 0.8 * gWoundFine);
        vec3  raw   = mix(vec3(0.34, 0.025, 0.02), vec3(0.62, 0.20, 0.14), smoothstep(0.55, 0.8, fine));
        if (woundMeat) {
            // the inside: fibres down the body, dark between them
            vec3 f = vPaint.xyz / gWoundSize;
            float fibre = dzNoise(vec3(f.x * 7.0, f.y * 1.4, f.z * 7.0));
            float lump  = dzNoise(f * 1.8);
            albedo = mix(vec3(0.06, 0.003, 0.003), vec3(0.42, 0.035, 0.03), smoothstep(0.25, 0.75, fibre * 0.6 + lump * 0.4));
            albedo = mix(albedo, raw, woundRaw);
        } else {
            albedo = mix(albedo, blood, gWoundSoak * 0.94);
            albedo = mix(albedo, raw, woundRaw);
            albedo *= mix(0.12, 1.0, smoothstep(1.0, 1.1, gWoundEdge));   // where it goes over the edge
        }
    }

    // Submerged (and just-above-waterline) surfaces are wet -> darker, with a
    // narrow damp band reaching slightly above the surface.
    float wet = 1.0 - smoothstep(uWaterLevel - 0.8, uWaterLevel + 0.4, vWorldPos.y);
    albedo *= mix(1.0, 0.42, wet);

    // Surface normal: terrain uses its own path; object materials optionally
    // perturb the geometry normal with a tangent-space normal map.
    if (uColorMode == 1) {
        N = terrainNrm;
#ifdef FITZEL_CUSTOM_SURFACE
    } else if (uShade == 0) {
        N = customN;   // already normal-mapped, or replaced, by surface()
#endif
    } else if (uHasNormalMap == 1) {
        N = applyNormalMap(N, vRelPos, vUV, uNormalMap, uNormalTopDown == 1);
    }
    // The torn edge falls away into the hole, in lumps. (The rest pose's "in" is
    // near enough the posed one over the width of a wound.)
    if (uWounds > 0 && woundRaw > 0.0 && !woundMeat)
        N = normalize(N + (gWoundIn * 0.7 + (vec3(gWoundFine) - 0.5) * 0.8) * woundRaw);

    // Rain wetness, in two parts, because a wet road is two materials at once.
    // `rainWet` is the film: the sheet of water that darkens everything sky-facing
    // and gives it a broad sheen. `wetPuddle` is standing water, and that is the
    // half that mirrors -- water lying in a hollow is FLAT, so it keeps a
    // reflection together, while the film sits on tarmac grain that shatters one.
    // Both are gated by the up-facing normal so walls and undersides stay dry.
    float upFace  = clamp(N.y * 1.3, 0.0, 1.0);
    float rainWet = uWetness * upFace;
    float wetMask = 1.0;   // where water STANDS, independent of how hard it rains
    // Only a surface carrying a wetness map has water standing on it. Everything
    // else -- terrain, props, a road with no map -- keeps the even sheen it had
    // before, which is why the puddle-only terms below are all gated on this.
    bool  wetStands = (uHasWetMap == 1 && uWetVar > 0.0);
    // A road is never evenly wet: water pools where the camber lets it and runs
    // off everywhere else, so a uniformly mirrored carriageway reads as plastic
    // however good the reflection is.
    if (wetStands) {
        // The map is read as a HEIGHT FIELD, not as a wetness multiplier: black is
        // a hollow, white a crown. Water then fills it up to a level the rain
        // raises, which is what gives a puddle a shoreline instead of a soft grey
        // smear -- and what makes puddles grow while it keeps raining.
        //
        // Two taps at incommensurable scales. The fine one is the shape the eye
        // reads close up; the coarse one (a quarter of the frequency) is the
        // large-scale "this stretch drains badly" structure, and it is the only
        // part that survives mipping far down the road -- which is exactly where
        // the reflection is most visible and where a single tap averages out to
        // an even grey, i.e. back to the look this whole map exists to break.
        float h = texture(uWetMap, vUV * uWetMapScale).r * 0.65
                + texture(uWetMap, vUV * uWetMapScale * 0.23 + vec2(0.37, 0.11)).r * 0.35;
        // Where the road itself holds water. Noise alone always reads as a texture
        // laid over the ribbon; the gutter along both kerbs and the two wheel ruts
        // are structure that belongs to the road, and they are what stops the
        // puddles looking printed on.
        if (uWetLat.y > 0.0) {
            float lat    = clamp((vUV.x - uWetLat.x) * uWetLat.y, 0.0, 1.0);
            float gutter = smoothstep(0.14, 0.0, min(lat, 1.0 - lat));
            float ruts   = exp(-pow((abs(lat - 0.5) - 0.22) * 14.0, 2.0));
            h -= 0.35 * gutter + 0.20 * ruts;
        }
        float level = mix(-0.05, 1.05, uWetness);   // the rain fills the hollows
        float depth = clamp((level - h) / max(uWetShore, 0.01), 0.0, 1.0);
        wetMask = mix(1.0, depth, clamp(uWetVar, 0.0, 1.0));
        // The film thins where the water has drained away, but never as far as the
        // puddles do: damp tarmac beside a puddle is still damp.
        rainWet *= mix(1.0, mix(0.45, 1.0, depth), clamp(uWetVar, 0.0, 1.0));
    }
    float wetPuddle = rainWet * wetMask;
    albedo *= mix(1.0, 0.6, rainWet);
    if (wetStands) albedo *= mix(1.0, 0.82, wetPuddle); // water on top, darker still

    // Standing water is a surface in its own right: flat, whatever the tarmac
    // under it does. Pulling the shading normal back towards the geometric one
    // inside a puddle is what actually sells the variation -- the reflection stays
    // coherent in the water and breaks up on the grain beside it. Without this a
    // puddle is only "the same reflection, brighter", which is the plastic look.
    // Never all the way: even standing water has a little relief.
    if (wetStands && wetPuddle > 0.0)
        N = normalize(mix(N, faceN, wetPuddle * 0.9));

    // A body under a shower: the film darkens it a little (water in the pores,
    // less light scattered back out) and drops stand on it. Unlike the rain
    // above this ignores which way the surface faces -- water runs all the way
    // down a figure. The film's gloss is applied with the roughness below.
    float bodyWet = clamp(uBodyWet, 0.0, 1.0);
    float dropH   = 0.0;
    if (bodyWet > 0.0) {
        albedo *= mix(1.0, 0.8, bodyWet);
        if (bwFade > 0.0) {
            vec3 nt = bodyDrops(vUV, bodyWet, dropH);
            dropH *= bwFade;
            nt = normalize(mix(vec3(0.0, 0.0, 1.0), nt, bwFade));
            N = normalize(mat3(bwT, bwB, N) * nt);
        }
    }

    // Drops striking the surface -- only where there is water to ring. After the
    // flattening so the rings sit on the water rather than on the tarmac, and
    // before the lighting so they catch the sheen: that glinting is most of what
    // sells them, and the geometry never moves.
    //
    // uRainRings is the STRENGTH (the wetness and the surface's own dial) and
    // uRainDensity is HOW MANY. They were one number, which is why turning the
    // rain down used to flatten the rings instead of thinning them -- and why a
    // road still wet twenty seconds after a shower had to be kept ringing by an
    // intensity term that no longer meant anything.
    if (uRainRings > 0.002 && uRainDensity > 0.002)
        N = rainRings(N, vWorldPos.xz, uRainRings * upFace * wetMask,
                      uRainDensity, uTime);

    // Water on the glass: the slope of the film tilts the surface, which is all
    // a drop is to the light -- it bends what is behind (below, with the
    // refraction), throws the reflection about and catches the sun. Faded out
    // where a pixel covers several beads: they would only crawl.
    vec3  paneN0    = N;
    float paneCover = 0.0, paneDry = 0.0, paneRim = 0.0;
#ifndef FITZEL_WEB
    if (uGlass == 1 && uGlassDrops == 1) {
        vec3  rel  = vWorldPos - uDropOrigin;
        vec2  puv  = vec2(dot(rel, uDropU), dot(rel, uDropV));
        vec2  pxT  = fwidth(puv) / max(uDropTexel, vec2(1e-6));
        float fine = 1.0 - smoothstep(2.0, 7.0, max(pxT.x, pxT.y));
        if (all(greaterThanEqual(puv, vec2(0.0))) && all(lessThanEqual(puv, vec2(1.0)))) {
            vec2  tc = vec2(puv.x, 1.0 - puv.y);
            vec4  f  = texture(uDropMap, tc);
            vec2  e  = uDropTexel;
            float hx = texture(uDropMap, tc + vec2(e.x, 0.0)).r - texture(uDropMap, tc - vec2(e.x, 0.0)).r;
            float hy = texture(uDropMap, tc + vec2(0.0, e.y)).r - texture(uDropMap, tc - vec2(0.0, e.y)).r;
            // thickness per texel -> height per world unit, along u and down v
            vec2 slope = vec2(hx / (2.0 * e.x) * length(uDropU),
                              -hy / (2.0 * e.y) * length(uDropV)) * uDropHeight;
            vec3 pT = normalize(uDropU), pB = normalize(uDropV);
            vec3 nd = normalize(N - (slope.x * pT + slope.y * pB));
            paneCover = smoothstep(0.02, 0.15, f.r) * fine;
            N = normalize(mix(N, nd, fine));
            paneRim = clamp(length(slope) * 0.45, 0.0, 0.6) * paneCover;
            paneDry = clamp(f.g, 0.0, 1.0);
        }
    }
#endif

    vec3  L   = normalize(uLightDir);
    // Under an orthographic lens every pixel looks along the same line: the
    // eye only stands where the near plane is, and the line from it would make
    // a roof under it mirror the horizon all round.
    vec3  V   = dot(uOrthoFront, uOrthoFront) > 0.5 ? -uOrthoFront
                                                    : normalize(uViewPos - vWorldPos);
    float NoV = max(dot(N, V), 1e-4);

    // --- The surface as the BRDF sees it ----------------------------------
    // metal, rough and occlusion came from materialBrdf() (and a custom
    // surface) above; the weather takes them from there.
    // Water smooths whatever it lies on: a film down to a sheen, standing water
    // to a mirror. This is what the Phong exponents 160 and 600 used to fake.
    rough = mix(rough, min(rough, 0.2), rainWet);
    if (wetStands) rough = mix(rough, 0.05, wetPuddle);
    // A water film is smooth whatever is under it, a drop smoother still.
    rough = mix(rough, min(rough, 0.14), bodyWet);
    rough = mix(rough, 0.04, dropH > 0.0 ? bodyWet : 0.0);

    float glassN  = max(uIor, 1.0);
    float glassF0 = pow((glassN - 1.0) / (glassN + 1.0), 2.0);
    vec3  diffuseCol = albedo * (1.0 - metal);
    vec3  F0 = (uGlass == 1) ? vec3(glassF0) : mix(vec3(0.04), albedo, metal);

    // Geometric specular anti-aliasing. Where the normal swings a lot *within one
    // pixel* -- distant normal-mapped detail, thin or dense geometry, a grazing
    // road -- a tight highlight is smaller than the pixel and turns into crawling
    // sparkle. Widening the lobe by the pixel's normal variance is what
    // integrating over the pixel would have done anyway (Kaplanyan / Tokuyoshi,
    // with their clamp so a noisy normal map cannot turn chrome into felt).
    // Blood and torn flesh are wet.
    if (uWounds > 0) rough = mix(rough, 0.16, max(gWoundSoak, max(woundRaw, woundMeat ? 0.7 : 0.0)));
    float alpha = rough * rough;
    {
        vec3  nx = dFdx(N), ny = dFdy(N);
        float variance = 0.25 * (dot(nx, nx) + dot(ny, ny));
        alpha = sqrt(clamp(alpha * alpha + min(2.0 * variance, 0.18), 0.0, 1.0));
    }

    int   layer  = selectCascade();
    float shadow = computeShadow(layer, N, L);
    // Only where the sun is not already blocked, and only for surfaces that
    // face it -- the far side of an object is in its own shadow anyway.
    if (shadow < 0.99 && dot(faceN, L) > 0.0)
        shadow = max(shadow, contactShadow(vWorldPos, faceN, L));
    // A cloud between the surface and the sun (cloudshadow.glsl).
    shadow = 1.0 - (1.0 - shadow) * cloudLight(vWorldPos);

    // The sun, through its disc: 0.5 degrees of angular radius, the tracer's
    // default, so a mirror shows a sun and not a point. No energy scale here,
    // unlike the lamps below -- the tracer samples the disc itself, so all of the
    // sun's light is reflected, only spread across the disc.
    float aSun   = min(alpha + 0.5 * 0.0087, 1.0);
    // The multiple-scattering energy the single GGX lobe leaves out (see the
    // ambient below), put back on every light's lobe as a plain factor.
    vec2  ab  = envBRDFTerms(rough, NoV);
    float Ess = ab.x + ab.y;
    vec3  specEnergy = 1.0 + F0 * (1.0 / max(Ess, 0.05) - 1.0);
    vec3  direct = uLightColor * (diffuseCol * max(dot(N, L), 0.0) +
                                  specLobe(N, V, L, F0, aSun, 1.0) * specEnergy);

    // --- Ambient: diffuse irradiance + a specular reflection of the world ---
    // Every surface reflects its surroundings, not only the ones marked
    // reflective: a dielectric does it at 4% head-on and nearly all of it at a
    // grazing angle, and that rim of sky along every edge is most of what tells
    // the eye a surface is lit by an environment rather than painted.
    vec3 R = reflect(-V, N);
    // Horizon occlusion: with a bump map, R can point INTO the geometry, and
    // what it would see there is the object itself, not the sky.
    float horizon = clamp(1.0 + dot(R, faceN), 0.0, 1.0);
    horizon *= horizon;

    vec3 ambDiffuse, ambSpecular;
    // The plain sky average, for no grid and no HDRI -- and for where a grid
    // ends (lightGridWeight).
    vec3 flatDiffuse  = uAmbient;
    vec3 flatSpecular = uAmbient * mix(0.35, 1.0, smoothstep(-0.2, 0.3, R.y));
    if (uUseIBL == 1) {
#ifdef FITZEL_WEB
        // No room for the convolution in the browser's sampler budget: the
        // prefilter's roughest level is the same average over the sky, a
        // little less cosine-shaped.
        ambDiffuse  = textureLod(uPrefilter, N, uPrefilterMaxLod).rgb * uIBLIntensity;
#else
        ambDiffuse  = texture(uIrradiance, N).rgb * uIBLIntensity;
#endif
        ambSpecular = textureLod(uPrefilter, R, rough * uPrefilterMaxLod).rgb
                    * uIBLIntensity;
    } else if (uUseIBL == 2) {
        // The sky light (EnvironmentIBL::captureSky): the live sky and the
        // ground under it, convolved -- so a face turned up is lit sky-blue, one
        // turned down by the darker ground, and every surface mirrors the sky
        // along its rim at the Fresnel angle. Scaled so that what faces straight
        // up receives exactly the ambient the scene was tuned with (times the
        // strength): the sky decides direction and colour, the scene brightness.
        // A black sky (the night's, before the stars come out) has no direction
        // to give; there the flat ambient carries on.
        const vec3 lumW = vec3(0.2126, 0.7152, 0.0722);
#ifdef FITZEL_WEB
        vec3 irrUp = textureLod(uPrefilter, vec3(0.0, 1.0, 0.0), uPrefilterMaxLod).rgb;
        vec3 irrN  = textureLod(uPrefilter, N, uPrefilterMaxLod).rgb;
#else
        vec3 irrUp = texture(uIrradiance, vec3(0.0, 1.0, 0.0)).rgb;
        vec3 irrN  = texture(uIrradiance, N).rgb;
#endif
        float upL  = dot(irrUp, lumW);
        float norm = uIBLIntensity * dot(uAmbient, lumW) / max(upL, 1e-6);
        float have = smoothstep(1e-6, 1e-5, upL);
        vec3  pre  = textureLod(uPrefilter, R, rough * uPrefilterMaxLod).rgb;
        ambDiffuse  = mix(flatDiffuse,  irrN * norm, have);
        ambSpecular = mix(flatSpecular, pre  * norm, have);
    } else {
        // No picture of the sky, only its average. uAmbient is what an up-facing
        // surface receives per unit albedo -- the sky's mean radiance -- and a
        // reflection that points at the ground sees the ground, which is darker.
        ambDiffuse  = flatDiffuse;
        ambSpecular = flatSpecular;
    }
    float gridW = (uUseLightGrid == 1) ? lightGridWeight(vWorldPos) : 0.0;
    if (gridW > 0.0) {
        // The baked grid wins over the others where it exists, because it is
        // the only one that knows WHERE the surface is. A flat ambient lights
        // the inside of a tunnel exactly as brightly as an open field; an HDRI
        // or a sky convolution does the same, only in colour. Its L1 lobe
        // looked up along R is a blurred stand-in for radiance from there.
        // Where the grid ends, it fades into whichever of them lights the rest.
        GridSh grid = lightGridSh(lightGridPos(vWorldPos, faceN));
        ambDiffuse  = mix(ambDiffuse,  lightGridIrradiance(grid, N), gridW);
        ambSpecular = mix(ambSpecular, lightGridIrradiance(grid, R), gridW);
    }
    // A surface that asked for the probe reflects the actual scene instead.
    // Same gate the host uses to decide whether a probe is rendered at all
    // (reflectivity > 0), so nobody samples a cube that was never captured.
    if (uReflectivity > 0.0 && uUseProbe == 1) ambSpecular = probeRadiance(R, rough);
    // Anything smooth enough reflects what is actually around it, where that
    // is on screen (see ssrTrace); the source above is the fallback.
    ambSpecular = reflectedRadiance(vWorldPos, R, rough, ambSpecular);
    // Glass does its reflection below, by its index, over what it transmits.
    if (uGlass == 1) ambSpecular = vec3(0.0);

    // The ambient split between its two lobes so that together they never
    // reflect more than came in (Fdez-Aguera's multiple-scattering split sum):
    // the single-scattering GGX lobe loses the light that bounces between
    // microfacets more than once -- a rough metal came out too dark -- so that
    // share is put back (Fms * Ems), and what the specular takes at a grazing
    // angle the diffuse no longer also gives (the rim glowed twice).
    vec3  FssEss = F0 * ab.x + ab.y;
    float Ems   = 1.0 - Ess;
    vec3  Favg  = F0 + (1.0 - F0) / 21.0;
    vec3  Fms   = FssEss * Favg / (1.0 - Ems * Favg);
    vec3  specAlbedo = FssEss + Fms * Ems;
    vec3  diffWeight = (uGlass == 1) ? vec3(1.0) : max(1.0 - specAlbedo, vec3(0.0));
    vec3 color = (diffuseCol * diffWeight * ambDiffuse
                + ambSpecular * specAlbedo * horizon) * occlusion
               + (1.0 - shadow) * direct;

    // Point lights: range-limited falloff (lampFalloff: classic or inverse
    // square, the tracer's either way) with the bulb's size widening the
    // highlight the same way the sun's disc does (a nominal 5 cm bulb).
    for (int i = 0; i < uPointCount; ++i) {
        vec3  d   = uPointPos[i] - vWorldPos;
        float dst = length(d);
        vec3  Lp  = d / max(dst, 1e-4);
        float att = lampFalloff(dst, uPointRange[i]);
        // Out of its reach: nothing to add, and no shadow to look up. Most lamps
        // are out of reach of most of the frame, so this is most of the loop.
        if (att <= 0.0) continue;
        float sh  = 0.0;
        if (i < uShadowCount) {
            sh = pointShadow(i, -d, uShadowFar[i], uShadowBias[i], faceN)
               * uShadowStrength[i];                     // -d = light -> fragment
        }
        float ps;
        float ap = widenForLight(alpha, min(1.0, 0.05 / max(dst, 1e-3)), ps);
        color += uPointColor[i] * att * (1.0 - sh) *
                 (diffuseCol * max(dot(N, Lp), 0.0) + specLobe(N, V, Lp, F0, ap, ps) * specEnergy);
    }

    // Spot lights: point-light falloff gated by a cone around the spot axis. The
    // cone ramps from full bright inside uSpotCosInner to zero past uSpotCosOuter.
    for (int i = 0; i < uSpotCount; ++i) {
        vec3  d   = uSpotPos[i] - vWorldPos;
        float dst = length(d);
        vec3  Lp  = d / max(dst, 1e-4);            // fragment -> light
        float att = lampFalloff(dst, uSpotRange[i]);
        // Angle between the cone axis and the light->fragment direction.
        float cosA = dot(-Lp, normalize(uSpotDir[i]));
        float cone = clamp((cosA - uSpotCosOuter[i]) /
                           max(uSpotCosInner[i] - uSpotCosOuter[i], 1e-3), 0.0, 1.0);
        cone *= cone; // smooth the cone edge
        if (att * cone <= 0.0) continue;   // out of its reach or its cone
        if (uSpotShadowLayer[i] >= 0)   // -d = light -> fragment
            cone *= 1.0 - softCubeShadow(uSpotShadowLayer[i], -d, max(abs(uSpotRange[i]), 0.5),
                                         uSpotShadowBias[i], faceN);
        float ps;
        float ap = widenForLight(alpha, min(1.0, 0.05 / max(dst, 1e-3)), ps);
        color += uSpotColor[i] * att * cone *
                 (diffuseCol * max(dot(N, Lp), 0.0) + specLobe(N, V, Lp, F0, ap, ps) * specEnergy);
    }

    // A wet surface is a mirror in its own right: water fills the pores of the
    // tarmac and what is left is a smooth film, which is why a wet road shows the
    // city back and a dry one only shows the sun. So wetness feeds the same probe
    // path an authored reflective material uses -- but only upward, so a mirror
    // stays a mirror in the rain instead of being dulled by it.
    //
    // uWetReflect gates it, and every draw gets 0 from the renderer's baseline:
    // ONLY the road turns this on. Driving it from uWetness alone made every
    // surface in the scene mirror as soon as it rained -- the terrain, the props,
    // the car -- which is not what a wet road looks like, and which fed the probe
    // its own output frame after frame.
    //
    // Capped well short of 1: water reflects a few percent head-on and only turns
    // properly mirror-like at grazing angles, which the Fresnel term below already
    // does. Pushed higher, a wet road reads as polished chrome.
    //
    // It is a LAYER over the lit surface, not a change to its BRDF: the water
    // film lies on the tarmac, and what it mirrors is the probe, at the road's
    // own art-directed strength (the road panel's Wet-reflection slider).
    //
    // Which half of the wetness mirrors matters more than how much of it there is:
    // the film scatters (blurred and weak), standing water does not (sharp and
    // strong). Driving both from one scalar was why a puddle used to read as
    // nothing more than a brighter patch of the same reflection.
    float wetRefl = clamp(uWetReflect, 0.0, 1.0)
                  * mix(rainWet * 0.25, wetPuddle, wetMask);
    if (wetRefl > 0.0) {
        float wr   = mix(0.55, 0.03, wetPuddle);            // film smeared, puddle sharp
        vec3  env  = reflectedRadiance(vWorldPos, R, wr, probeRadiance(R, wr));
        float Fw0  = mix(0.04, 1.0, wetRefl);
        float fres = Fw0 + (1.0 - Fw0) * pow(1.0 - NoV, 5.0);
        color = mix(color, env, clamp(fres, 0.0, 1.0));
    }

    // What you see THROUGH the glass, and where. Snell's law gives the direction
    // the ray leaves in; the point it lands on is that direction followed for the
    // glass's thickness and projected back to the screen -- exact, one matrix
    // multiply, and no fudge factor on the normal to tune per object.
    //
    // This REPLACES the surface's own shaded colour rather than blending over
    // it, and the alpha goes to 1 below: the background has been composited here
    // by hand, and letting the blend add it a second time is what makes glass
    // look like fog.
    vec3 filmLit = color;   // the film on the pane, lit (laid on top below)
    if (uGlass == 1 && uHasSceneCopy == 1) {
        vec2 uvS = (gl_FragCoord.xy - uSceneCopyRect.xy)
                 / max(uSceneCopyRect.zw, vec2(1.0));
        vec3 T = refract(-V, paneN0, 1.0 / glassN);
        // A drop bends the ray further than the pane does, and what that shows
        // is the scene some way behind -- a small picture of it in every drop.
        // Only the difference to the bare glass: a flat film shifts nothing.
        vec3 Td = refract(-V, N, 1.0 / 1.33);
        vec3 bend = (dot(Td, Td) > 0.0 && paneCover > 0.0)
                  ? (Td - refract(-V, paneN0, 1.0 / 1.33)) * uDropReach * paneCover : vec3(0.0);
        if (dot(T, T) > 0.0 && (uGlassThickness > 0.0 || paneCover > 0.0)) {
            vec4 clip = uViewProj * vec4(vWorldPos + T * uGlassThickness + bend, 1.0);
            if (clip.w > 0.0) {
                vec2 bent = (clip.xy / clip.w) * 0.5 + 0.5;
                // Off the edge of the pane the copy has nothing to say, and a
                // clamped border smeared across the glass reads as a crack.
                // Looking straight through is the honest fallback.
                if (all(greaterThanEqual(bent, vec2(0.0))) &&
                    all(lessThanEqual(bent, vec2(1.0))))
                    uvS = bent;
            }
        }
        vec3 behind = textureLod(uSceneCopy, uvS, 0.0).rgb;
        if (any(isnan(behind)) || any(isinf(behind))) behind = vec3(0.0);
        // Tinted on the way through: white glass is clear, a green bottle is
        // green, and how deep the colour runs is the thickness. Beer's law with
        // the material's own albedo standing in for the absorption, so a glass
        // is coloured by the same field every other material is.
        // Beer's law with the albedo standing in for the absorption: one pass
        // through the tint at zero thickness, deeper as the glass gets thicker.
        // Gentle on purpose -- a pane a centimetre thick is not a bottle, and a
        // response steep enough to make one out of the other turns every tinted
        // material black the moment somebody drags Thickness.
        vec3 through = (uColorMode == 2) ? pow(uTint, vec3(2.2)) : albedo;   // a film's glass: its tint
        behind *= pow(max(through, vec3(0.002)),
                      vec3(1.0 + clamp(uGlassThickness, 0.0, 2.0) * 6.0));
        // The steep edge of a drop sends the light elsewhere: a dark rim. What
        // has dried leaves a faint grey bloom.
        behind *= 1.0 - paneRim;
        behind = mix(behind, vec3(dot(behind, vec3(0.333))) * 1.05 + 0.015, paneDry * 0.5);
        color = behind;
        // The sun's own glint, which the replacement above would otherwise wipe:
        // the same lobe as everywhere else, at the index's reflectance.
        color += (1.0 - shadow) * uLightColor * specLobe(N, V, L, F0, aSun, 1.0);
    }

    // Glass reflects by its INDEX, not by a slider: the reflectance head-on is
    // ((n-1)/(n+1))^2 -- 4% for window glass, 17% for diamond -- and it climbs
    // to 1 at grazing angles all by itself. That single number is what makes a
    // pane read as glass rather than as a dimmed wall, and it is the same number
    // that decides the bend above, which is why there is only one of it.
    // Reflection happens before fog so distant panes haze too.
    if (uGlass == 1) {
        vec3  env  = reflectedRadiance(vWorldPos, R, rough, probeRadiance(R, rough));
        float fres = glassF0 + (1.0 - glassF0) * pow(1.0 - NoV, 5.0);
        color = mix(color, env, clamp(fres, 0.0, 1.0));
        // The film lies on the glass: where it covers the pane it hides both what
        // is behind and the mirror image, and shows itself in the lamps' light.
        color = mix(color, filmLit, glassFilm);
    }

    // Emission: self-illumination added after lighting/reflection (so it isn't
    // dimmed by them) but before fog (distant glows still haze). An emission map
    // (Unity _Illum) restricts the glow to its lit texels.
    vec3 emissive = pow(uEmission, vec3(2.2)) * uEmissionStrength + customEmission;
    if (uHasEmissionMap == 1)
        emissive *= pow(texture(uEmissionMap, vUV * uEmissionUVScale).rgb, vec3(2.2));
    // Windows are ADDED, not multiplied in: they are their own light sources, not
    // a mask over the material's glow, so a facade can carry both (neon band and
    // lit storeys). vNormal, not the normal-mapped N -- which wall this is, is a
    // property of the geometry, not of a bump map.
    if (uWindowGrid == 1)
        emissive += windowEmission(vWorldPos - (uWindowLocal == 1 ? vec3(vModelT.x, 0.0, vModelT.z) : vec3(0.0)),
                                   faceN);
    // Day or night side. The geometry's normal, not the bump-mapped one: which
    // side of a planet faces the sun is a property of the sphere, and a city
    // should not flicker on and off with every hill it stands on. The shadow
    // counts as night too -- the moon's shadow on the earth switches its
    // lights on. A sun that is not shining at all (set, or switched off) is
    // night everywhere.
    if (uEmissionLight != 0) {
        float sunOn = smoothstep(0.02, 0.25, max(max(uLightColor.r, uLightColor.g), uLightColor.b));
        float lit   = smoothstep(-0.10, 0.06, dot(faceN, uLightDir)) * (1.0 - shadow) * sunOn;
        emissive *= (uEmissionLight == 1) ? 1.0 - lit : lit;
    }
    // The rim: how far this point is from facing the eye, sharpened. A sphere's
    // shell seen this way is thin in the middle and thick at the edge, which is
    // all an atmosphere seen from space is.
    float rim = 1.0;
    if (uRimPower > 0.0) {
        float nv = abs(dot(faceN, V));
        rim = pow(1.0 - nv, uRimPower);
        if (uRimEdge > 0.0) rim *= smoothstep(0.0, uRimEdge, nv);
        emissive *= rim;
    }
    if (uShade == 0) color += emissive;  // solid lit shows light, not paintwork
    // The inside gets no light through the skin, and would be black from here: it
    // keeps a little of its colour, the torn edge a little more.
    if (woundMeat) color = color * 0.18 + albedo * (0.05 + 0.2 * woundRaw);
    else if (uWounds > 0 && woundRaw > 0.0) color += albedo * 0.06 * woundRaw;
    if (uWounds > 0 && gWoundEdge < 1.0) discard;
    if (customCut) discard;   // a custom surface's alpha clip (see the hook)
    // the burning edge of a surface coming apart (uDissolve); in blocks, the
    // surface black first and the cubes' edges glowing on it
    if (dissolveGone) discard;
    if (dissolveDark > 0.0) color *= 1.0 - dissolveDark;
    if (dissolveEdge > 0.0) color += uDissolveGlow * dissolveEdge;

    color = applyFog(color, vWorldPos, uViewPos, uLightDir);

    // Nothing leaves here that the target cannot hold. The scene renders into an
    // RGBA16F buffer, and a half float stops at 65504: one pixel above that is
    // stored as +Inf, bloom's bright pass then divides that Inf by its own
    // luminance, and the NaN which comes out spreads across every level of the
    // pyramid -- which is exactly what paints blocks of black around anything
    // bright enough (a strong glow, a reflection of one). Clamped at the one
    // point where every contribution has been added up.
    color = min(color, vec3(50000.0));
    if (any(isnan(color))) color = vec3(0.0);

    // Output alpha. Glass modulates it by a Fresnel term: nearly clear when
    // viewed head-on, rising to opaque at grazing angles so the reflective rim
    // (added above via uReflectivity) stays visible -- reads as real glass.
    float outA = uAlpha * texA * rim;
    if (uGlass == 1) {
        // With a copy of the scene behind it, the transmission was composited
        // above and this fragment IS the finished picture -- blending it again
        // would show the wall twice. Without one (a probe face, a pass with no
        // glass in it) the blend is still the only transmission there is, and
        // the index decides how much of it gets through: 1 - F.
        float NoV = max(dot(N, V), 0.0);
        float F   = glassF0 + (1.0 - glassF0) * pow(1.0 - NoV, 5.0);
        // The Opacity slider does NOT come into this. On glass, how much gets
        // through is the index's business -- 4% stopped head-on, all of it at a
        // grazing angle -- and a pane that needed its opacity turned down as
        // well was two settings for one idea, with the one named "Glass" doing
        // the lesser half of it. Colour it with the albedo, not with alpha.
        outA = (uHasSceneCopy == 1) ? 1.0 : mix(clamp(F, 0.0, 1.0) * texA, 1.0, glassFilm);
    }
    // Road edge fade: distance (in metres) from the nearest ribbon edge, ramped
    // over uRoadFade. Only active on the road material (uRoadFade > 0).
    if (uRoadFade > 0.0 && uRoadUMax > 0.0) {
        float frac  = clamp(vUV.x / uRoadUMax, 0.0, 1.0); // 0 left .. 1 right edge
        float edgeM = min(frac, 1.0 - frac) * uRoadWidth; // metres from nearest edge
        outA *= clamp(edgeM / uRoadFade, 0.0, 1.0);
    }
    FragColor = vec4(toOutput(color), outA);
}
