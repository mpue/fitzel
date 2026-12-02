#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

#include "fitzel/graphics/Shader.hpp"
#include "fitzel/graphics/CascadedShadowMap.hpp"
#include "fitzel/graphics/CubeShadowMap.hpp"
#include "fitzel/graphics/CubeRenderTarget.hpp"
#include "fitzel/graphics/Texture3D.hpp"
#include "fitzel/rhi/Types.hpp"

namespace fitzel {

class Camera;
class Mesh;
class Material;
class Texture;
class EnvironmentIBL;
class OcclusionCuller;

struct DirectionalLight {
    glm::vec3 direction{0.5f, 1.0f, 0.35f}; // points *towards* the light
    glm::vec3 color{1.0f, 0.97f, 0.9f};
    glm::vec3 ambient{0.30f, 0.33f, 0.38f}; // sky/fill light
};

// How a lamp's light falls off with distance d, out to its `range` r:
//   classic        (1 - d/r)^2 -- full strength at the bulb, gone at r. Easy to
//                  aim by eye, and what every scene before this was lit with.
//   inverse square (1 - (d/r)^4)^2 / d^2 -- the physical fall-off, faded to
//                  nothing just before r (the window real-time renderers put on
//                  it, so the cut-off is not a ring). `color` is then the
//                  radiant intensity: what a surface 1 m away facing the lamp
//                  receives. This is what a light from Blender is in Fitzel.
// The shaders get the choice in the SIGN of the range they are handed (negative
// = inverse square, see lampFalloff in lit.frag): no extra uniforms, which the
// browser's budget has no room for. On the C++ side it is a plain flag. The
// path tracer has the same formula (pathtrace::lampFalloff, PathTrace.hpp).

// A world-space point light with distance falloff. `color` is HDR radiance
// (already scaled by intensity). Fed to lit-shader surfaces (terrain, roads,
// entities); vegetation shaders are unaffected for now.
struct PointLight {
    glm::vec3 position{0.0f};
    glm::vec3 color{1.0f};
    float     range = 12.0f;
    bool      inverseSquare = false; // physical fall-off (lampFalloff above)
    bool      castShadows = false; // opt-in omnidirectional shadow
    float     shadowBias  = 0.003f; // normalized depth bias for the shadow cube
    // How much of its shadow shows, 0..1. A light handed over as one of the
    // few shadowed ones only while it is among the nearest (the towns' street
    // lamps) fades its shadow in and out with this, instead of popping it.
    float     shadowStrength = 1.0f;
    // Only for a light-grid bake (LightComponent::bakedOnly): never in the
    // frame's lights, only in allPointLights().
    bool      bakedOnly = false;
};

// A world-space spot light: a cone shining along `direction`. `color` is HDR
// radiance (already scaled by intensity). Fed to lit-shader surfaces.
// cosInner/cosOuter are the cosines of the inner (full-bright) and outer
// (fade-to-zero) cone half-angles.
//
// A spot may cast a shadow (a floodlight over a building site wants one; a
// headlight does not need it): it then takes one of the shadowed point lights'
// slots -- the same cached cube, drawn only on the faces the cone reaches --
// after the point lights that cast have taken theirs (preparePointShadows).
struct SpotLight {
    glm::vec3 position{0.0f};
    glm::vec3 direction{0.0f, 0.0f, -1.0f}; // normalized cone axis
    glm::vec3 color{1.0f};
    float     range    = 20.0f;
    float     cosInner = 0.95f;
    float     cosOuter = 0.86f;
    bool      inverseSquare = false; // physical fall-off (lampFalloff above)
    bool      castShadows   = false; // opt-in, in a shadowed point light's slot
    float     shadowBias    = 0.003f; // normalized depth bias, as a point light's
};

// Atmospheric fog: exponential height fog + aerial perspective. `color` is the
// distance haze (match it to the sky horizon); `sunColor` tints the in-scatter
// when looking toward the sun.
struct Fog {
    glm::vec3 color{0.70f, 0.82f, 0.95f};
    glm::vec3 sunColor{1.0f, 0.75f, 0.5f};
    float     density       = 0.006f;
    float     heightFalloff = 0.03f;
    float     height        = 0.0f;
    // How closed the sky is (0 clear .. 1 a shut deck) and the grey its horizon
    // goes to, linear. The sky and the far ranges fade into that grey instead of
    // the clear-sky gradient: under a lid there is no blue horizon left to fade to.
    float     overcast = 0.0f;
    glm::vec3 overcastColor{0.0f};
};

// A submitted object's bounds in world space. Cached for a frame so the shadow
// passes, which ask about the same object up to twenty-four times (six cube
// faces times four shadowed lights), do not retransform eight corners each time.
struct WorldAabb {
    glm::vec3 lo{0.0f}, hi{0.0f};
};

// A camera as camera-relative shaders take it (sandbox/assets/shaders/camrel.glsl):
// its view-projection with the eye's translation taken out -- the projection times
// the view's rotation alone -- and the eye. A shader then transforms with
// viewProj * (world - eye): far from the origin the subtraction of two nearby big
// numbers is exact, where a matrix that subtracts the eye itself rounds, and the
// rounding swims with every frame (a camera that "shakes" kilometres out).
// Built from the projection and the view, never from their product: the product
// has already rounded the eye in.
struct RelCamera {
    glm::mat4 viewProj{1.0f};
    glm::vec3 eye{0.0f};
    static RelCamera of(const glm::mat4& proj, const glm::mat4& view, const glm::vec3& eye) {
        return {proj * glm::mat4(glm::mat3(view)), eye};
    }
};

// A high-level renderer that drives cascaded shadow mapping and a forward lit
// pass. The app submits (mesh, material, model) tuples between begin() and
// end(); the renderer renders all cascades, then the lit scene, feeding the
// shadow uniforms to each material's shader automatically.
//
// Materials' shaders are expected to declare the shadow/lighting uniforms the
// renderer sets (see sandbox/assets/shaders/lit.frag for the contract).
class Renderer {
public:
    // The texture unit the cascade depth array is bound to. Materials must not
    // use this unit for their own textures.
    static constexpr int kShadowMapUnit = 7;
    // Texture unit 12 holds the point-light shadows, all lights' cube faces in
    // one array (units 3-6,8-11 are terrain textures, 7 is the cascade array).
    static constexpr int kPointShadowUnit  = 12;
    // How many point lights cast a shadow at once. Their cubes are cached: a
    // light redraws its six faces only when it moved or something within its
    // reach did (preparePointShadows), so a station full of fixed lamps pays
    // for its shadows once, not every frame.
    static constexpr int kMaxShadowedPoints = 8;
    static constexpr int kPointShadowRes    = 512;
    // The dynamic environment-probe cubemap for reflective materials. Always
    // bound (unit 2) so its samplerCube never aliases a 2D sampler's unit.
    static constexpr int kEnvProbeUnit = 2;
    // Image-based-lighting cubemaps from an HDRI (units 16/17; desktop GL gives
    // >=32 image units). Always bound (probe cube as a fallback) to avoid unit-0
    // aliasing; the shader only uses them when uUseIBL == 1.
    static constexpr int kIrradianceUnit = 16;
    static constexpr int kPrefilterUnit  = 17;
    // The baked light grid: three volumes, one per colour channel, each holding
    // that channel's four spherical-harmonic coefficients in RGBA. Units 24-26
    // because the terrain's layer normal maps run to 23.
    static constexpr int kLightGridUnit = 24;
    // Each probe's reach along the axes (which side of a wall or a ceiling it
    // stands on), beside the three volumes: the last unit the list in
    // docs/invariants.md had free.
    static constexpr int kLightGridReachUnit = 30;
    // A copy of the opaque scene, taken between the opaque and the transparent
    // pass, so a refracting surface can look up what is BEHIND it and bend it.
    // Nothing else can: a transparent draw cannot read the target it is writing,
    // and the environment probe knows the sky and the neighbours but not the
    // wall two metres back. Only taken when the frame actually has something
    // refractive in it (see m_sceneCopy).
    static constexpr int kSceneCopyUnit = 27;
    // Last frame's resolved colour and depth, for screen-space reflections
    // (see setScreenHistory). 28 and 29: the last of the 32 units a desktop GL
    // gives a fragment shader, after everything above.
    static constexpr int kSsrColorUnit = 28;
    static constexpr int kSsrDepthUnit = 29;

    // The roughness a lit draw gets when its material never says. Roads,
    // splines, the city and the rest of the derived geometry do not; with a
    // real GGX lobe that is no longer a blur setting nobody sees but the size of
    // every highlight, and a stale value leaking in from the previous draw's
    // chrome would make asphalt glint. Rough dielectric: tarmac, concrete, paint.
    // The path tracer's capture falls back on the same number.
    static constexpr float kDefaultRoughness = 0.8f;

    // Cube-face resolution of the dynamic environment probe.
    static constexpr int kDefaultEnvProbeRes = 256;
    static constexpr int kMinEnvProbeRes     = 64;
    static constexpr int kMaxEnvProbeRes     = 1024;

    explicit Renderer(int shadowResolution = 2048, int cascades = 4);
    ~Renderer();
    // Pinned in place: m_envRead/m_envWrite point at its own members, and it
    // owns device textures of its own (the point-shadow arrays, the scene copies).
    Renderer(const Renderer&)            = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&)                 = delete;
    Renderer& operator=(Renderer&&)      = delete;

    void setViewport(int width, int height);

    static constexpr int kMaxPointLights = 16;
    static constexpr int kMaxSpotLights  = 8;

    void begin(const Camera& camera, float aspect, const DirectionalLight& light);
    void setFog(const Fog& fog) { m_fog = fog; }
    void setExposure(float exposure) { m_exposure = exposure; }
    // Image-based lighting from an HDRI. Pass a valid, loaded EnvironmentIBL and
    // enabled = true to light lit-shader surfaces from it (replacing the flat
    // ambient); pass nullptr/false to fall back to the directional ambient.
    void setEnvironmentIBL(const EnvironmentIBL* ibl, bool enabled, float intensity) {
        m_ibl = ibl; m_iblEnabled = enabled; m_iblIntensity = intensity;
    }
    // The sky light: the live sky's irradiance and reflection, captured into a
    // small EnvironmentIBL (EnvironmentIBL::captureSky), lighting the ambient of
    // every lit surface where no HDRI and no baked grid does. The flat ambient
    // knows only one colour for every direction, so whatever the sun did not
    // reach came out as one flat tone: no sky-blue on what faces up, no darker
    // ground bounce on what faces down, and no reflection of the sky along the
    // rim of every surface. The light keeps the scene's own brightness -- its
    // straight-up irradiance is scaled to the ambient the scene was tuned with,
    // times `strength` -- and takes only its direction and colour from the sky.
    void setSkyLight(const EnvironmentIBL* sky, bool enabled, float strength) {
        m_skyIbl = sky; m_skyLightOn = enabled; m_skyStrength = strength;
    }
    bool skyLightActive() const;
    // Baked indirect light, sampled by world position (see LightGrid in the
    // sandbox and pathtrace::bakeProbes). Replaces the flat ambient term where
    // it covers: a probe under a bridge has no sky over it and says so, which
    // one ambient colour for the whole world cannot.
    //
    // Three textures rather than one because a colour channel's four
    // coefficients fit an RGBA texel exactly, and that is what lets the hardware
    // interpolate between neighbouring probes correctly -- packing all twelve
    // into one volume would blend across coefficient boundaries.
    //
    // `reach` is the fourth: per probe, how far it sees along each axis, so a
    // surface interpolates only between probes on its own side of a wall
    // (lightGridSh in lit.frag). The browser stacks it into `r` with the rest.
    //
    // Pass nullptr to switch back to the flat ambient. `lo`/`hi` are the grid's
    // world bounds.
    void setLightGrid(const Texture3D* r, const Texture3D* g, const Texture3D* b,
                      const Texture3D* reach,
                      const glm::vec3& lo, const glm::vec3& hi, float intensity) {
        m_gridR = r; m_gridG = g; m_gridB = b; m_gridReach = reach;
        m_gridLo = lo; m_gridHi = hi; m_gridIntensity = intensity;
    }
    bool lightGridEnabled() const { return m_gridR && m_gridG && m_gridB; }

    // Point lights for this frame (applied to lit-shader surfaces in every pass).
    void setPointLights(const std::vector<PointLight>& lights) { m_pointLights = lights; }
    // Every point light of the scene, before the frame picked the ones it draws.
    // What a bake or an offline render reads: they are not limited to kMaxPointLights.
    void setAllPointLights(std::vector<PointLight> lights) { m_allPointLights = std::move(lights); }
    // Spot lights for this frame (applied to lit-shader surfaces in every pass).
    void setSpotLights(const std::vector<SpotLight>& lights) { m_spotLights = lights; }
    // Render omnidirectional shadow cubemaps for the shadow-casting point lights
    // (up to kMaxShadowedPoints). Call after submit() and before renderScene().
    void preparePointShadows();
    // How many shadowed point lights preparePointShadows() redrew from scratch
    // this frame (the rest were still valid in the cache), and over how many it
    // drew only what moved.
    int pointShadowsRedrawn() const { return m_pointShadowsRedrawn; }
    int pointShadowsMoving()  const { return m_pointShadowsMoving; }
    int shadowedPointCount()  const { return m_shadowedCount; }
    // The cubes of every lamp that casts, six layers a slot (R32F distance over
    // the light's range): what the volumetric fog samples to cut a spot's beam
    // where something stands in it. Spot i's slot, or -1 if it casts none.
    rhi::TextureHandle pointShadowArray() const { return m_pointShadowArray; }
    int spotShadowLayer(int i) const {
        return i >= 0 && i < kMaxSpotLights ? m_spotShadowLayer[static_cast<std::size_t>(i)] : -1;
    }
    // `castsPointShadow` false keeps a mesh out of the point-light shadow cubes
    // (e.g. the ground, which should receive but not cast omni shadows).
    // `reflective` true marks a mesh as an environment-probe surface: it is
    // excluded from the probe render (so it doesn't reflect its own interior).
    // `opacity` < 1 marks the mesh transparent: it is drawn after the opaque
    // queue, back-to-front, with alpha blending and depth writes disabled, and
    // the lit shader multiplies its output alpha by it. `forceTransparent` puts
    // the mesh in that same blended queue even when opacity == 1 (for materials
    // whose transparency lives in a texture alpha channel, not the scalar).
    // `castsSunShadow` false keeps a mesh out of the sun's shadow cascades --
    // for detail that lies flat on something already casting the same shadow
    // (a street sign's lettering on its plate), where the depth pass would
    // only redraw the plate's shadow at the cost of every letter's triangles.
    void submit(const Mesh& mesh, const Material& material, const glm::mat4& model,
                bool castsPointShadow = true, bool reflective = false,
                float opacity = 1.0f, bool forceTransparent = false,
                bool castsSunShadow = true, bool inReflections = true,
                bool authoringAid = false);

    // Screen-space motion, for temporal anti-aliasing: draws every opaque
    // surface that MOVED since the last frame into whatever target is bound,
    // depth-tested (LEQUAL, no writes) against the depth the lit pass left.
    // `viewProj` must be the matrix that pass drew with (jitter included), so
    // the test finds its fragments; `curVP` / `prevVP` are this and last
    // frame's matrices WITHOUT jitter, between which the motion is measured.
    // Writes (uvNow - uvThen, 0, 1); what it does not touch is the caller's
    // clear, which the resolve reads as "reproject from depth".
    // `draw`, `cur` and `prev` are the same three cameras as camera-relative
    // shaders take them (RelCamera, camrel.glsl) -- what the vertices are
    // actually transformed with; the plain matrices are for the culling.
    void renderMotion(const glm::mat4& viewProj, const glm::mat4& curVP,
                      const glm::mat4& prevVP, const RelCamera& draw,
                      const RelCamera& cur, const RelCamera& prev);

    // Screen-space reflections for the next renderScene() calls: last frame's
    // resolved colour and depth textures, the view-projection
    // they were drawn with, and that camera's near/far planes. Reflective
    // surfaces then trace their reflection through that picture first and fall
    // back on the probe where the ray leaves it. Set it for the main pass only
    // and clear it after: a probe face or the water mirror looks from
    // somewhere else, and last frame's screen means nothing there.
    // `reflections` and `contactShadows` pick what the history is used for:
    // the traced reflections, and the short rays towards the sun that catch
    // the small shadows the cascades are too coarse for.
    void setScreenHistory(rhi::TextureHandle colorTex, rhi::TextureHandle depthTex,
                          const glm::mat4& prevViewProj, float nearPlane, float farPlane,
                          bool reflections = true, bool contactShadows = true) {
        m_ssrColor = colorTex; m_ssrDepth = depthTex; m_ssrPrevVP = prevViewProj;
        m_ssrNear = nearPlane; m_ssrFar = farPlane;
        m_ssrReflect = reflections; m_ssrContact = contactShadows;
    }
    void clearScreenHistory() { m_ssrColor = m_ssrDepth = rhi::TextureHandle{}; }
    // The per-pixel noise the lit shader turns its shadow filter and its traced
    // rays by: with temporal AA on, a different pattern each frame (`frame`
    // counts them), which the resolve averages into a smooth gradient; off, the
    // same pattern every frame -- a fixed dither rather than a flicker.
    void setNoiseFrame(bool temporal, unsigned frame) {
        m_noiseShift = temporal ? 5.588238f * static_cast<float>(frame % 64u) : 0.0f;
    }
    // Off: the lit shader mirrors no environment probe at all (lit.frag
    // uUseProbe) -- reflective surfaces fall back on the grid / the ambient.
    void setEnvProbeEnabled(bool on) { m_envProbeOn = on; }

    // Render the scene (opaque queue minus reflective surfaces + the sky drawn
    // by `drawSky`) into the environment-probe cubemap from `pos`. Call after
    // submit()/prepareShadows() and before the lit passes so those passes sample
    // a fresh probe. The probe is bound automatically in renderScene().
    //
    // Cost is amortized: one cube face per call, so a sweep takes six frames.
    // The first sweep after construction or a resolution change is done in one
    // go, because until a cube has been filled once there is nothing sensible to
    // sample. `pos` is only read at the start of a sweep -- it usually tracks
    // the camera, and letting it drift mid-sweep would seam the cube.
    using SkyDrawer = std::function<void(const glm::mat4& invViewProj,
                                         const glm::vec3& eye)>;
    void prepareEnvProbe(const glm::vec3& pos, const SkyDrawer& drawSky);

    // Cube-face resolution of that probe. Setting it reallocates both cubes (the
    // old contents are gone -- the next capture fills them, and until then the
    // lit shader's guard treats an unwritten probe as black), so call it when the
    // setting changes, not per frame. Needs the device. Clamped to
    // [kMinEnvProbeRes, kMaxEnvProbeRes] and rounded down to a power of two, both
    // because the mip chain wants one and because a probe is a quality dial, not
    // a free-form number.
    void setEnvProbeResolution(int res);
    int  envProbeResolution() const { return m_envA.resolution(); }

    // How many of the probe's six cube faces prepareEnvProbe() may refresh in one
    // call, at most. 1 is the cheapest and the reason a probe is affordable at
    // all; 6 means the cube is never more than a frame old. The actual rate is
    // picked per call from how fast the viewpoint is moving, up to this cap --
    // see prepareEnvProbe(), which is where the trade is explained.
    void setEnvProbeMaxFaces(int faces);
    int  envProbeMaxFaces() const { return m_envMaxFaces; }

    // Bind the probe's cubemap to `unit` for sampling, and report its coarsest
    // mip level. renderScene() already does this for the lit shader; this is for
    // an APP pass that draws its own reflective surface without going through the
    // queue -- the sandbox's river water, which is a shader of its own because it
    // is at a different height every ten metres and the planar reflection the
    // lake uses assumes exactly one.
    void  bindEnvProbe(std::uint32_t unit) const;
    float envProbeMaxLod() const;

    void end(); // convenience: prepareShadows() + one lit pass from the camera

    // Multi-pass building blocks (for reflection/refraction etc.):
    // render the shadow cascades once from the stored camera + light. The
    // optional callback is invoked per cascade with that cascade's light-space
    // matrix, so the app can add its own casters (e.g. instanced trees).
    //
    // It is also told WHICH cascade this is and how far that cascade reaches, in
    // metres from the eye. A caster that is expensive per instance wants both:
    // the near cascade covers twenty metres and has no use for a forest two
    // hundred metres out, and the far one spreads its texels so thinly that a
    // tree's shadow lands on one of them. Without those two numbers every
    // cascade is handed the same whole scene and the near ones pay for detail
    // that the far ones cannot show.
    using ShadowCaster =
        std::function<void(const glm::mat4& lightSpace, int cascade, float cascadeFar)>;
    void prepareShadows(const ShadowCaster& extra = {});

    // The same, fitted to a DIFFERENT eye than the one begin() was given, and
    // without disturbing the submitted queue. For split screen: cascades are cut
    // to a view frustum, so a second player looking somewhere else needs its own
    // set -- fitting both panes to player one's frustum leaves the second one
    // with shadows that fade out a few metres ahead, or none at all once the two
    // are far apart. It costs a second cascade pass over the queue, which is why
    // it is a separate call and not the default.
    void prepareShadowsFor(const Camera& camera, float aspect,
                           const ShadowCaster& extra = {});
    // Render the submitted opaque queue with an explicit view/projection,
    // eye position and world-space clip plane into the currently bound target
    // (does not clear). Pass kNoClip to disable clipping.
    void renderScene(const glm::mat4& view, const glm::mat4& proj,
                     const glm::vec3& eye, const glm::vec4& clipPlane,
                     bool tonemap = true, bool skipReflective = false);
    // Which half of the queue renderScene draws. The main view draws the solid
    // half, then the host's own geometry (vegetation, water, rivers), then the
    // see-through half: drawn in one go, a blended object -- a smoke puff, an
    // explosion, a bullet -- came out UNDER every tree drawn after it, since it
    // writes no depth for them to fail against.
    enum class ScenePart { All, Opaque, Transparent };
    void setScenePart(ScenePart p) { m_part = p; }

    // A clip plane that keeps every fragment (effectively no clipping).
    static const glm::vec4 kNoClip;

    // Viewport shading mode, uploaded to every lit-shader draw as `uShade`:
    // 0 the material in full, 1 solid, 2 solid lit, 3 wireframe. See lit.frag,
    // which is where the modes actually are -- this only carries the number, so
    // that an app switching modes does not have to reach into every material it
    // ever built. Anything a game renders leaves it at 0.
    void setShadingMode(int mode) { m_shadingMode = mode; }
    int  shadingMode() const      { return m_shadingMode; }

    // Whether the sun casts at all. Off still CLEARS the cascades -- a cleared
    // depth map reads as "nothing between here and the sun", so the scene comes
    // out simply unshadowed rather than black -- and skips the queue replay,
    // which is the part that costs: four passes over every submitted mesh.
    void setShadowsEnabled(bool v) { m_shadowsEnabled = v; }
    bool shadowsEnabled() const    { return m_shadowsEnabled; }

    CascadedShadowMap&       shadows()       { return m_csm; }
    const CascadedShadowMap& shadows() const { return m_csm; }

    // Hiding what is behind something (OcclusionCuller.hpp), for a view's main
    // pass. prepareOcclusion() starts the culler's frame with this queue's moving
    // solids carved out of its depth, trailing back as far as that depth is old;
    // setOcclusion() has the renderScene() calls that follow ask it, until it is
    // set back to null. Never on for a pass from anywhere else: a mirror or a
    // probe face sees what this view's depth has no word on.
    void prepareOcclusion(OcclusionCuller& culler, const glm::mat4& viewProj,
                          const glm::vec3& eye);
    void setOcclusion(const OcclusionCuller* culler) { m_occlusion = culler; }
    // Does what was hidden really not show? With the audit on, renderScene() notes
    // each draw it hid, and this draws those against the depth now in the bound
    // target (with `viewProj`, the one they were rendered with) and returns how many
    // would have reached a pixel, which should be none. Waits for the GPU: for
    // harnesses and FITZEL_OCCLUSION_AUDIT, never a normal frame.
    void setOcclusionAudit(bool on) { m_occlusionAudit = on; }
    int  auditOcclusion(const glm::mat4& viewProj);

    // Culling stats from the most recent renderScene() call: drawn, left out by
    // the frustum or the clip plane, and left out as hidden.
    int lastDrawn()  const { return m_lastDrawn; }
    int lastCulled() const { return m_lastCulled; }
    int lastOccluded() const { return m_lastOccluded; }
    std::size_t queueSize() const { return m_queue.size(); }
    // The face culling the sun's cascades are drawn with: what a caster drawn
    // from outside the renderer restores after changing it.
    rhi::CullMode cascadeCullFace() const { return m_cascadeCull; }

    // What the cascade pass replayed, summed over every cascade of the most
    // recent prepareShadows(). The number that matters is the TRIANGLES: a
    // cascade is culled on four planes only, so the far one covers the whole
    // shadowed range and redraws almost everything loaded. Four modest-looking
    // draw counts can still be millions of triangles a frame.
    int       shadowDraws() const { return m_shadowDraws; }
    long long shadowTris()  const { return m_shadowTris; }

    // What the frame submitted, for a consumer that has to render the scene a
    // SECOND way.
    //
    // The queue is the only place that knows the whole drawn world in one list.
    // Terrain chunks, roads, bridges, loops, decals, splines, city towers and
    // every entity mesh arrive here from a dozen unrelated systems, and by the
    // time they do, all of them are the same thing: a mesh, a surface and a
    // place. An offline renderer that harvested those systems one by one would
    // have to be extended every time a new one is written, and would quietly
    // omit whatever nobody remembered; harvesting the queue cannot, because the
    // queue is what "the scene" means to the picture on screen.
    //
    // Valid between submit() and the next begin(). The pointers are the caller's
    // own meshes and materials -- borrowed, not owned.
    struct Submission {
        const Mesh*     mesh;
        const Material* material;
        glm::mat4       model;
        float           opacity;
        bool            reflective;
        // The caller's forceTransparent: this material's transparency lives in
        // its texture's alpha channel rather than in the scalar. Carried
        // because it is the ONLY thing that separates a map whose alpha means
        // transparency from one whose alpha means nothing -- and a great many
        // opaque materials ship an atlas with an alpha channel in it.
        bool            textureAlphaIsTransparency;
        // Whether the shadow passes draw it. A planet's atmosphere or a sky dome
        // does not, and a second renderer has to know: to its sun they would
        // otherwise be solid walls.
        bool            castsSunShadow;
    };
    std::vector<Submission> submissions() const;

    // The frame's lighting, as it was handed in. Same purpose as submissions():
    // a second renderer needs the sun the first one used, not one reconstructed
    // from the scene file and hoped to match.
    const DirectionalLight&        light()        const { return m_light; }
    const std::vector<PointLight>& pointLights()  const { return m_pointLights; }
    const std::vector<PointLight>& allPointLights() const {
        return m_allPointLights.empty() ? m_pointLights : m_allPointLights;
    }
    const std::vector<SpotLight>&  spotLights()   const { return m_spotLights; }
    const Fog&                     fog()          const { return m_fog; }
    float                          exposure()     const { return m_exposure; }
    bool                           iblEnabled()   const { return m_iblEnabled && m_ibl; }
    float                          iblIntensity() const { return m_iblIntensity; }

private:
    struct Renderable {
        const Mesh*     mesh;
        const Material* material;
        glm::mat4       model;
        bool            castsPointShadow;
        bool            reflective;
        float           opacity;
        bool            forceTransparent;
        // What the SHADOW passes see of this surface, resolved once here at
        // submit() because the depth passes bind no material at all. A pane of
        // glass that is clear to the eye and solid to the sun is the same
        // object described two ways, and only one of them is right.
        float           castCoverage;  // 0 = the light passes straight through
        int             castAlphaMode; // 0 opaque, 1 cutout, 2 blend
        float           castCutoff;    // cutout threshold (mode 1)
        const Texture*  castTex;       // alpha source for modes 1 and 2
        // Where this surface stood last frame (see begin()), for the motion
        // vectors. Equal to `model` for anything that did not move.
        glm::mat4       prevModel;
        bool            castsSunShadow;  // drawn into the shadow cascades
        // Drawn in the passes that look at the world from somewhere else -- the
        // env probe and the water's mirror/refraction. Off for detail that only
        // matters in front of the camera: a crowd of detailed cars far off costs
        // those passes as much as the main one and adds nothing a reflection shows.
        bool            inReflections;
        // Seen from both sides (the material's uDoubleSided): drawn with face
        // culling off in every pass, the shadow passes included.
        bool            doubleSided;
        // An editor marker (a light's glowing cube): drawn, but not part of
        // the world -- left out of submissions(), so a bake or a path-traced
        // still never sees it. Inside a bake it wrapped every lamp in a box.
        bool            authoringAid;
        // Coming apart (the material's uDissolve, game.dissolve): the shadow
        // passes cut the same pattern out of it, so its shadow goes with it.
        float           dissolve = 0.0f;
        // ...in cubes of this size (uDissolveCell, 0 = the noise), along a front
        // (uDissolveFront: xyz, w = share per metre from it)
        float           dissolveCell = 0.0f;
        glm::vec4       dissolveFront{0.0f};
    };
    // Last frame's matrices per mesh, in submission order, and how many of
    // each mesh this frame has submitted so far -- how submit() finds a
    // surface's previous placement without the callers having to name it.
    std::unordered_map<const Mesh*, std::vector<glm::mat4>> m_lastModels;
    std::unordered_map<const Mesh*, int>                    m_meshSeen;
    Shader            m_motionShader;
    // Screen-space reflection inputs (see setScreenHistory); 0 = off.
    rhi::TextureHandle m_ssrColor, m_ssrDepth;
    glm::mat4         m_ssrPrevVP{1.0f};
    float             m_ssrNear = 0.1f, m_ssrFar = 1000.0f;
    bool              m_ssrReflect = true, m_ssrContact = true;
    float             m_noiseShift = 0.0f;   // see setNoiseFrame
    bool              m_envProbeOn = true;

    // The opaque scene, copied out of whatever target is bound just before the
    // transparent pass; 0 until some frame has a refracting surface in it.
    // Textures kept per target size, and several of each, used in turn: the
    // main view, an env-probe face and the water passes each copy at their own
    // size, and a copy INTO a texture that draws still queued on the GPU sample
    // makes the driver wait for them. One texture re-allocated between sizes
    // stalled every sixth frame (the probe face with a bus shelter in it); one
    // per size still cost 12 ms of CPU a frame, the water's reflection and
    // refraction copying into the same one back to back.
    static constexpr int kCopiesPerSize = 3;
    struct SceneCopy { rhi::TextureHandle tex; int w = 0, h = 0; std::uint64_t used = 0; };
    std::array<SceneCopy, 9> m_sceneCopies{};
    std::uint64_t     m_sceneCopyUses  = 0;
    rhi::TextureHandle m_sceneCopy;           // the one this pass copied into
    int               m_sceneCopyW     = 0, m_sceneCopyH = 0;
    int               m_sceneCopyX     = 0, m_sceneCopyY = 0;
    void captureSceneCopy();

    CascadedShadowMap m_csm;
    int               m_shadowDraws    = 0;   // see shadowDraws()
    long long         m_shadowTris     = 0;
    bool              m_shadowsEnabled = true;
    ScenePart         m_part = ScenePart::All;
    int               m_shadingMode    = 0;
    Shader            m_depthShader;
    Shader            m_cubeDistShader;             // point-shadow distance pass
    // World bounds of m_queue, rebuilt at the start of each shadow pass.
    void buildCullBounds();
    // Upload one caster's coverage to the bound depth shader. Both shadow
    // passes need it, and a caster they disagreed about would show up as a
    // shadow the sun casts but the point light does not.
    void uploadCoverage(const Shader& shader, const Renderable& r,
                        float dither) const;
    std::vector<WorldAabb> m_cullBounds;

    // Point shadows. Two arrays of every slot's six faces (slot s, face f is
    // layer 6s+f, R32F distance): the static cache, holding what stood still,
    // and the array lit.frag samples (uShadowArr) -- the cache with whatever
    // moved this frame drawn over it. One framebuffer draws them all.
    std::vector<CubeShadowMap> m_pointShadowTarget;   // 0 or 1, made on first use
    rhi::TextureHandle m_pointShadowArray;
    rhi::TextureHandle m_pointShadowStatic;
    // What a slot holds: the light it was drawn for, a fingerprint of the
    // still casters in its cache, and whether moving ones were drawn over it.
    struct PointShadowSlot {
        bool          valid       = false;
        glm::vec3     position{0.0f};
        float         range       = 0.0f;
        std::uint64_t stillPrint  = 0;
        bool          movingDrawn = false;
        long long     lastUsed    = -1;
        unsigned      faces       = 0x3Fu;   // the faces drawn (a spot's, fewer)
    };
    std::uint64_t casterPrint(std::size_t q) const;
    // `faces`: a bit per cube face to draw (a spot's cone reaches only some).
    void drawPointShadowFaces(const PointLight& l, int slot,
                              const std::vector<std::size_t>& items, bool overStatic,
                              unsigned faces = 0x3Fu);
    std::array<PointShadowSlot, kMaxShadowedPoints> m_shadowSlots{};
    // Shadowed lamp k -> its slot: the shadowed point lights first (k below
    // m_shadowedCount), then the spots that cast.
    std::array<int, kMaxShadowedPoints> m_shadowLayer{};
    std::array<int, kMaxSpotLights> m_spotShadowLayer = [] {   // spot i -> its slot, or -1
        std::array<int, kMaxSpotLights> a{};
        a.fill(-1);
        return a;
    }();
    // Every caster's fingerprint near a shadowed light, last frame and this:
    // in both means it stood still.
    // Every caster's fingerprint near a shadowed light, with how many frames in
    // a row it has stood exactly so: last frame's and this one's.
    std::unordered_map<std::uint64_t, int> m_casterPrev, m_casterNow;
    std::vector<std::uint64_t>        m_itemPrint;          // per queue entry
    long long         m_shadowFrame = 0;
    int               m_pointShadowsRedrawn = 0;
    int               m_pointShadowsMoving  = 0;
    int               m_shadowedCount = 0;
    // Environment probe, ping-ponged: lit passes sample m_envRead (last frame's
    // capture) while prepareEnvProbe() renders into m_envWrite, then they swap.
    // Double-buffering avoids sampling the cubemap that is the current target.
    // 256 a side by default: at 128 a reflected building is a handful of texels
    // and a wet road shows coloured mush. The cost of raising it is fill, not
    // draw calls -- the same six scene passes either way -- so it buys more than
    // it costs until the faces get big.
    CubeRenderTarget  m_envA{kDefaultEnvProbeRes};
    CubeRenderTarget  m_envB{kDefaultEnvProbeRes};
    // Where the running sweep is: which face goes next, the position it started
    // from, and whether a complete cube exists yet to sample.
    int               m_envFace   = 0;
    int               m_envMaxFaces = 3;
    glm::vec3         m_envSweepPos{0.0f};
    // Where the probe was asked for LAST call, which is how the sweep rate reads
    // the viewpoint's speed without the renderer having to be told a delta time.
    glm::vec3         m_envLastPos{0.0f};
    bool              m_envHasLast = false;
    std::uint64_t     m_envCalls   = 0;   // prepareEnvProbe calls, for the standing-still cadence
    bool              m_envPrimed = false;
    CubeRenderTarget* m_envRead  = &m_envA;
    CubeRenderTarget* m_envWrite = &m_envB;
    std::vector<Renderable> m_queue;

    const Camera*    m_camera = nullptr;
    float            m_aspect = 1.0f;
    DirectionalLight m_light;
    std::vector<PointLight> m_pointLights;
    std::vector<PointLight> m_allPointLights;
    std::vector<SpotLight>  m_spotLights;
    Fog              m_fog;
    const Texture3D* m_gridR = nullptr;
    const Texture3D* m_gridG = nullptr;
    const Texture3D* m_gridB = nullptr;
    const Texture3D* m_gridReach = nullptr;
    glm::vec3        m_gridLo{0.0f}, m_gridHi{1.0f};
    float            m_gridIntensity = 1.0f;
    // A 1x1x1 black volume, bound whenever there is no grid. Same reason the
    // env probe is always bound: an unbound sampler3D reads unit 0, which is
    // whatever 2D texture the material happened to leave there.
    mutable Texture3D m_gridFallback;

    const EnvironmentIBL* m_ibl = nullptr;
    bool             m_iblEnabled  = false;
    float            m_iblIntensity = 1.0f;
    const EnvironmentIBL* m_skyIbl = nullptr;   // see setSkyLight
    bool             m_skyLightOn  = false;
    float            m_skyStrength = 1.0f;
    float            m_exposure = 1.0f;
    int              m_vpWidth   = 1;
    int              m_vpHeight  = 1;
    rhi::CullMode    m_cascadeCull = rhi::CullMode::Back;
    int              m_lastDrawn  = 0;
    int              m_lastCulled = 0;
    int              m_lastOccluded = 0;
    const OcclusionCuller* m_occlusion = nullptr;
    bool             m_occlusionAudit = false;
    std::vector<const Renderable*> m_auditHidden;   // see auditOcclusion()
};

} // namespace fitzel
