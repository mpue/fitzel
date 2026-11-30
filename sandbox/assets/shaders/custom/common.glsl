// What every custom shader can call (sandbox CustomShader.hpp): noise, hashes,
// colour. Material shaders get it through surface.glsl, post shaders through
// post.frag. Everything here starts with fz_, so a user's own helpers never
// collide with it -- the rest of the namespace is theirs (and lit.frag's: a
// surface shader lives inside it, see surface.glsl).

uniform float fz_Time;   // seconds since the scene started (Play) or the editor did

const float fz_PI = 3.14159265358979;

// --- Hashes -------------------------------------------------------------------
// Integer hashes (PCG, Jarzynski & Olano 2020), not fract(sin(x) * 43758): the
// sine's argument runs to thousands of radians across a world, where a float has
// no randomness left, and the two compilers (OpenGL's, Vulkan's) round it apart.
uint fz_pcg(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word  = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
float fz_hash(float p) { return float(fz_pcg(uint(int(floor(p))))) / 4294967295.0; }
float fz_hash(vec2 p) {
    uvec2 q = uvec2(ivec2(floor(p)));
    return float(fz_pcg(q.x + fz_pcg(q.y))) / 4294967295.0;
}
float fz_hash(vec3 p) {
    uvec3 q = uvec3(ivec3(floor(p)));
    return float(fz_pcg(q.x + fz_pcg(q.y + fz_pcg(q.z)))) / 4294967295.0;
}
vec2 fz_hash2(vec2 p) {
    uvec2 q = uvec2(ivec2(floor(p)));
    uint a = fz_pcg(q.x + fz_pcg(q.y));
    return vec2(float(a), float(fz_pcg(a))) / 4294967295.0;
}

// --- Noise --------------------------------------------------------------------
// Value noise, 0..1, smooth (quintic) between the lattice points.
float fz_noise(vec2 p) {
    vec2 i = floor(p), f = p - i;
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float a = fz_hash(i), b = fz_hash(i + vec2(1.0, 0.0));
    float c = fz_hash(i + vec2(0.0, 1.0)), d = fz_hash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}
float fz_noise(vec3 p) {
    vec3 i = floor(p), f = p - i;
    vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float n000 = fz_hash(i),                    n100 = fz_hash(i + vec3(1, 0, 0));
    float n010 = fz_hash(i + vec3(0, 1, 0)),    n110 = fz_hash(i + vec3(1, 1, 0));
    float n001 = fz_hash(i + vec3(0, 0, 1)),    n101 = fz_hash(i + vec3(1, 0, 1));
    float n011 = fz_hash(i + vec3(0, 1, 1)),    n111 = fz_hash(i + vec3(1, 1, 1));
    return mix(mix(mix(n000, n100, u.x), mix(n010, n110, u.x), u.y),
               mix(mix(n001, n101, u.x), mix(n011, n111, u.x), u.y), u.z);
}
// Fractal sums of the above, 0..1: `octaves` layers, each twice as fine and half
// as strong.
float fz_fbm(vec2 p, int octaves) {
    float sum = 0.0, amp = 0.5, norm = 0.0;
    for (int i = 0; i < 12; ++i) {
        if (i >= octaves) break;
        sum  += amp * fz_noise(p);
        norm += amp;
        p = mat2(1.6, 1.2, -1.2, 1.6) * p + vec2(17.3, 9.1);
        amp *= 0.5;
    }
    return sum / max(norm, 1e-6);
}
float fz_fbm(vec3 p, int octaves) {
    float sum = 0.0, amp = 0.5, norm = 0.0;
    for (int i = 0; i < 12; ++i) {
        if (i >= octaves) break;
        sum  += amp * fz_noise(p);
        norm += amp;
        p = p * 2.03 + vec3(17.3, 9.1, 5.7);
        amp *= 0.5;
    }
    return sum / max(norm, 1e-6);
}
// Cellular (Worley) noise: x = distance to the nearest cell point (0..~1),
// y = that cell's own random value (0..1).
vec2 fz_voronoi(vec2 p) {
    vec2 i = floor(p), f = p - i;
    float best = 8.0, id = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 g = vec2(float(x), float(y));
            vec2 o = fz_hash2(i + g);
            vec2 r = g + o - f;
            float d = dot(r, r);
            if (d < best) { best = d; id = fz_hash(i + g + vec2(31.7, 11.3)); }
        }
    }
    return vec2(sqrt(best), id);
}

// --- Colour -------------------------------------------------------------------
float fz_luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
// A colour picked on screen (sRGB) as the shader computes with it (linear), and back.
vec3 fz_srgbToLinear(vec3 c) { return pow(max(c, vec3(0.0)), vec3(2.2)); }
vec3 fz_linearToSrgb(vec3 c) { return pow(max(c, vec3(0.0)), vec3(1.0 / 2.2)); }
vec3 fz_rgbToHsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + 1e-10)), d / (q.x + 1e-10), q.x);
}
vec3 fz_hsvToRgb(vec3 c) {
    vec3 p = abs(fract(c.xxx + vec3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0);
    return c.z * mix(vec3(1.0), clamp(p - 1.0, 0.0, 1.0), c.y);
}

// --- Shaping ------------------------------------------------------------------
float fz_remap(float v, float inLo, float inHi, float outLo, float outHi) {
    return outLo + (v - inLo) * (outHi - outLo) / max(inHi - inLo, 1e-6);
}
vec2 fz_rotate(vec2 p, float angle, vec2 centre) {
    float s = sin(angle), c = cos(angle);
    p -= centre;
    return vec2(c * p.x - s * p.y, s * p.x + c * p.y) + centre;
}
