#version 330 core

in vec2 vUv;
in vec2 vUvA, vUvB;
in float vBlend;
in vec4 vColor;
in vec3 vWorld;

uniform sampler2D uTex;
uniform int   uHasTex;
uniform int   uAdditive;
uniform vec3  uCamPos;
uniform vec3  uFogColor;
uniform float uFogDensity;
// Soft particles: the scene's depth (a copy -- see ParticleSystem::draw) and how
// many metres in front of it a particle takes to fade out. 0 = hard.
uniform sampler2D uDepth;
uniform float uSoft;
uniform mat4  uInvViewProjRel;
uniform vec2  uTargetSize;

out vec4 FragColor;

void main() {
    vec4 t;
    if (uHasTex == 1) {
        // Two neighbouring frames of the sheet, blended: footage at 24 frames a
        // second then plays as smoothly as the game runs. A plain sprite is a
        // one-frame sheet, so both samples are the same texel.
        t = mix(texture(uTex, vUvA), texture(uTex, vUvB), vBlend);
    } else {
        // A soft round dot, generated rather than sampled, so a freshly added
        // emitter looks like something before any sprite has been chosen. The
        // squared falloff keeps the edge from reading as a hard disc.
        float d = length(vUv - 0.5) * 2.0;
        float a = clamp(1.0 - d * d, 0.0, 1.0);
        t = vec4(1.0, 1.0, 1.0, a * a);
    }
    vec4 c = t * vColor;
    if (uSoft > 0.0) {
        // Fade out as the scene comes up behind: the quad's distance against the
        // depth buffer's along the same ray, camera-relative like the rest.
        vec2  uv = gl_FragCoord.xy / uTargetSize;
        float d  = texture(uDepth, uv).r;
        if (d < 1.0) {
            vec4 h = uInvViewProjRel * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
            float behind = length(h.xyz / h.w) - length(vWorld - uCamPos);
            c.a *= clamp(behind / uSoft, 0.0, 1.0);
        }
    }
    if (c.a < 0.004) discard;   // cheaper than blending a fully faded quad

    // Fog. Additive particles cannot fade TOWARD a colour -- they only ever add
    // light, so distance has to take that light away instead. Mixing them toward
    // the fog colour would make far-off sparks brighter than near ones.
    float d = length(vWorld - uCamPos);
    float f = clamp(1.0 - exp(-d * uFogDensity), 0.0, 1.0);
    if (uAdditive == 1) c.rgb *= (1.0 - f);
    else                c.rgb  = mix(c.rgb, uFogColor, f);

    FragColor = c;
}
