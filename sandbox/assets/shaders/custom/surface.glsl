// The surface a custom material shader works on (sandbox CustomShader.hpp).
//
// A material shader is one function, written by the user:
//
//     void surface(inout Surface s) { ... }
//
// lit.frag calls it once per pixel with the material as the standard path has it
// -- the base colour (texture times tint, linear), the opacity, the normal
// (normal-mapped), roughness, metalness, baked occlusion -- and lights whatever
// it hands back: sun and cascades, lamps, sky light, probe and screen
// reflections, fog, rain and wounds all still apply. Inputs are the first block,
// outputs the second; an output left alone keeps the material's value.
//
// It is compiled INTO lit.frag, so everything lit.frag declares is in scope too
// (uniforms, helpers, PI). A helper of the user's that happens to share a name
// with one of those is a compile error, reported at the user's line: prefix your
// own (my_noise) and it never happens.

#include "common.glsl"

struct Surface {
    // --- In --------------------------------------------------------------------
    vec3  position;        // world position of this pixel
    vec3  objectPosition;  // the object's origin, world
    vec3  viewDir;         // from the surface towards the eye, unit length
    vec3  geometryNormal;  // the mesh's own normal (world), facing the eye when double-sided
    vec2  uv;              // the mesh's texture coordinates
    float time;            // seconds (= fz_Time)
    // --- Out (start as the material's) ------------------------------------------
    vec3  albedo;          // base colour, LINEAR (fz_srgbToLinear for a picked colour)
    float alpha;           // opacity 0..1 (Blend material: see-through; Cutout: clipped)
    vec3  normal;          // shading normal, world, unit length
    float roughness;       // 0 mirror .. 1 chalk
    float metallic;        // 0 dielectric .. 1 metal
    float occlusion;       // baked cavity darkening of the ambient light, 0..1
    vec3  emission;        // light of its own, linear, added after the lighting
};

// The world-space direction of a tangent-space vector (a normal map's texel,
// unpacked to -1..1): the frame is the mesh's UV directions at this pixel,
// worked out from derivatives -- no tangents need to be stored on the mesh.
vec3 fz_tangentToWorld(vec3 t, Surface s) {
    vec3 dp1 = dFdx(vRelPos), dp2 = dFdy(vRelPos);
    vec2 du1 = dFdx(vUV),     du2 = dFdy(vUV);
    vec3 n   = s.geometryNormal;
    vec3 dp2p = cross(dp2, n), dp1p = cross(n, dp1);
    vec3 T = dp2p * du1.x + dp1p * du2.x;
    vec3 B = dp2p * du1.y + dp1p * du2.y;
    float inv = inversesqrt(max(max(dot(T, T), dot(B, B)), 1e-20));
    return normalize(mat3(T * inv, B * inv, n) * t);
}

// A tangent-space normal map at `uv`, `strength` 0 (flat) .. 1 (as painted) ..
// more (deeper): the world normal it gives this pixel.
vec3 fz_normalMap(sampler2D map, vec2 uv, float strength, Surface s) {
    vec3 t = texture(map, uv).rgb * 2.0 - 1.0;
    t.xy *= strength;
    return fz_tangentToWorld(normalize(t), s);
}

// A texture projected along the three world axes and blended by the normal: a
// rock or a wall with no usable UVs. `scale` = repeats per metre.
vec3 fz_triplanar(sampler2D tex, vec3 pos, vec3 normal, float scale) {
    vec3 w = pow(abs(normal), vec3(4.0));
    w /= max(w.x + w.y + w.z, 1e-5);
    vec3 x = texture(tex, pos.zy * scale).rgb;
    vec3 y = texture(tex, pos.xz * scale).rgb;
    vec3 z = texture(tex, pos.xy * scale).rgb;
    return x * w.x + y * w.y + z * w.z;
}

// How much the surface faces away from the eye: 0 head-on, 1 at the rim.
float fz_fresnel(Surface s, float power) {
    return pow(1.0 - clamp(dot(s.normal, s.viewDir), 0.0, 1.0), power);
}
