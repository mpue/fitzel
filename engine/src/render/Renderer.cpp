#include "fitzel/render/Renderer.hpp"

#include "fitzel/graphics/Material.hpp"
#include "fitzel/graphics/Mesh.hpp"
#include "fitzel/graphics/Texture.hpp"
#include "fitzel/graphics/EnvironmentIBL.hpp"
#include "fitzel/render/OcclusionCuller.hpp"
#include "fitzel/scene/Camera.hpp"
#include "fitzel/rhi/Device.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>

namespace fitzel {

namespace {

// Minimal depth-only shader for the shadow passes -- embedded so the engine
// stays self-contained (no app-provided asset required).
//
// "Depth-only" does not mean "geometry-only": how much light a caster stops is
// a property of its SURFACE, and a pass that only knows where the triangles
// are puts a solid black shadow under a pane of glass and a solid rectangle
// under a leaf billboard. The coverage rules below are the ones SceneTypes.hpp
// defines, lit.frag draws with and pathtrace::coverageAt() already follows --
// which is why the offline render has never had this bug and this one did.
constexpr const char* kDepthVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUV;
uniform mat4 uModel;
uniform mat4 uLightSpace;
out vec2 vUV;
out vec3 vWorld;
void main() {
    vUV = aUV;
    vec4 w = uModel * vec4(aPos, 1.0);
    vWorld = w.xyz;
    gl_Position = uLightSpace * w;
}
)";

constexpr const char* kDepthFrag = R"(#version 330 core
in vec2 vUV;
in vec3 vWorld;
uniform sampler2D uTex;
uniform int   uAlphaMode; // 0 = opaque, 1 = cutout, 2 = blend (texture alpha)
uniform float uCutoff;    // cutout threshold (mode 1)
uniform float uCoverage;  // scalar opacity, glass already folded in
uniform float uDither;    // this caster's offset into the dither pattern
uniform float uDissolve;  // coming apart (lit.frag's dissolveAt, the same pattern)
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
// 0..1 where the surface goes at uDissolve (world space: one object, one pattern
// across its parts); the same in the shadow passes, so the shadow goes with it.
float dissolveAt(vec3 p) {
    return clamp((0.65 * dzNoise(p * 0.7) + 0.35 * dzNoise(p * 2.9) - 0.15) / 0.7, 0.0, 1.0) * 0.98 + 0.01;
}
// ...in blocks (uDissolveCell) and along a front (uDissolveFront), as lit.frag has it
uniform float uDissolveCell;
uniform vec4  uDissolveFront;
bool dissolved(vec3 p) {
    if (uDissolveCell > 0.0) {
        vec3 ci = floor(p / uDissolveCell);
        float share = uDissolve + uDissolveFront.w *
                      distance((ci + 0.5) * uDissolveCell, uDissolveFront.xyz);
        float dn = clamp(0.7 * dzHash(ci + vec3(0.31, 0.17, 0.73)) + 0.3 * dzNoise(ci * 0.35), 0.0, 1.0) * 0.98 + 0.01;
        return share > 0.0 && dn < share;
    }
    float share = uDissolve + uDissolveFront.w * distance(p, uDissolveFront.xyz);
    return share > 0.0 && dissolveAt(p) < share;
}
void main() {
    if (dissolved(vWorld)) discard;
    float a = uCoverage;
    if (uAlphaMode == 1) { if (texture(uTex, vUV).a < uCutoff) discard; }
    else if (uAlphaMode == 2) a *= texture(uTex, vUV).a;
    if (a >= 1.0) return;
    // Stochastic transparency. A depth map holds one occluder per texel and has
    // nowhere to write "70% blocked", so let a fraction 1-a of the texels
    // through and leave the averaging to the 5x5 PCF that reads the map back --
    // the filter is already there, and this is the quantity it is summing.
    // Interleaved gradient noise because it spreads the survivors evenly over
    // any small neighbourhood, which is exactly the neighbourhood the kernel
    // covers; a plain hash clumps and comes back as blotches. uDither
    // decorrelates casters from each other, so two panes one behind the other
    // dim the sun twice instead of both keeping the same texels and dimming
    // once.
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy,
                                           vec2(0.06711056, 0.00583715))) + uDither);
    if (n >= a) discard;
}
)";

// Point-shadow pass: write normalized distance-to-light into an R32F cubemap.
constexpr const char* kCubeVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUV;
uniform mat4 uModel;
uniform mat4 uVP;
out vec3 vWorld;
out vec2 vUV;
void main() {
    vec4 w = uModel * vec4(aPos, 1.0);
    vWorld = w.xyz; vUV = aUV; gl_Position = uVP * w;
}
)";

constexpr const char* kCubeFrag = R"(#version 330 core
in vec3 vWorld;
in vec2 vUV;
layout(location = 0) out float oDist;
uniform vec3  uLightPos;
uniform float uFar;
uniform sampler2D uTex;
uniform int   uAlphaMode;
uniform float uCutoff;
uniform float uCoverage;
// Drawing what moved over the light's static cache (preparePointShadows): a
// fragment lands only where it is nearer than the static scene behind it.
uniform int   uOverStatic;
uniform sampler2DArray uStatic;
uniform int   uStaticLayer;
uniform float uDissolve;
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
// 0..1 where the surface goes at uDissolve (world space: one object, one pattern
// across its parts); the same in the shadow passes, so the shadow goes with it.
float dissolveAt(vec3 p) {
    return clamp((0.65 * dzNoise(p * 0.7) + 0.35 * dzNoise(p * 2.9) - 0.15) / 0.7, 0.0, 1.0) * 0.98 + 0.01;
}
// ...in blocks (uDissolveCell) and along a front (uDissolveFront), as lit.frag has it
uniform float uDissolveCell;
uniform vec4  uDissolveFront;
bool dissolved(vec3 p) {
    if (uDissolveCell > 0.0) {
        vec3 ci = floor(p / uDissolveCell);
        float share = uDissolve + uDissolveFront.w *
                      distance((ci + 0.5) * uDissolveCell, uDissolveFront.xyz);
        float dn = clamp(0.7 * dzHash(ci + vec3(0.31, 0.17, 0.73)) + 0.3 * dzNoise(ci * 0.35), 0.0, 1.0) * 0.98 + 0.01;
        return share > 0.0 && dn < share;
    }
    float share = uDissolve + uDissolveFront.w * distance(p, uDissolveFront.xyz);
    return share > 0.0 && dissolveAt(p) < share;
}
void main() {
    if (dissolved(vWorld)) discard;
    // Same rules, hard-edged: this cube is read with a single tap and no
    // filter, so the cascades' dither would come back as per-texel speckle
    // rather than as a grey. A point light gets the cheap honest answer --
    // mostly-there casts, mostly-gone does not -- while the cutout test, which
    // is exact per texel, works here as well as it does there.
    float a = uCoverage;
    if (uAlphaMode == 1) { if (texture(uTex, vUV).a < uCutoff) discard; }
    else if (uAlphaMode == 2) a *= texture(uTex, vUV).a;
    if (a < 0.5) discard;
    float d = length(vWorld - uLightPos) / uFar;
    if (uOverStatic == 1 &&
        d >= texelFetch(uStatic, ivec3(ivec2(gl_FragCoord.xy), uStaticLayer), 0).r) discard;
    oDist = d;
}
)";

// Motion vectors for the temporal anti-aliasing. Drawn only for surfaces that
// moved since the last frame, depth-tested against the finished opaque scene:
// everything else is reprojected from depth and the camera alone, which is
// exact for a world that stands still. The position goes through the SAME
// jittered matrix and the same arithmetic as lit.vert, so the depth test finds
// the very fragments the lit pass wrote; the motion itself is measured between
// the unjittered matrices, because the jitter is not motion.
constexpr const char* kMotionVert = R"(#version 330 core
layout(location = 0) in vec3 aPos;
uniform mat4 uModel;
uniform mat4 uPrevModel;
// Camera-relative, as lit.vert is (RelCamera, camrel.glsl): each camera without
// its eye's translation, and the eyes.
uniform mat4 uViewProjRel;   // this frame's, jittered -- for the depth test
uniform mat4 uCurVPRel;      // this frame's, unjittered
uniform mat4 uPrevVPRel;     // last frame's, unjittered
uniform vec3 uCamPos;        // this frame's eye
uniform vec3 uPrevCamPos;    // last frame's
out vec4 vCur;
out vec4 vPrev;
void main() {
    vec3 world = (uModel * vec4(aPos, 1.0)).xyz;
    vCur  = uCurVPRel * vec4(world - uCamPos, 1.0);
    vPrev = uPrevVPRel * vec4((uPrevModel * vec4(aPos, 1.0)).xyz - uPrevCamPos, 1.0);
    gl_Position = uViewProjRel * vec4(world - uCamPos, 1.0);
}
)";

constexpr const char* kMotionFrag = R"(#version 330 core
in vec4 vCur;
in vec4 vPrev;
out vec4 oMotion;
void main() {
    // UV units (NDC / 2): where this point was on screen, relative to where it
    // is. Alpha 1 marks "measured"; the clear leaves 0, "reproject from depth".
    vec2 cur  = vCur.xy  / vCur.w;
    vec2 prev = vPrev.xy / vPrev.w;
    oMotion = vec4((cur - prev) * 0.5, 0.0, 1.0);
}
)";

// A glass pane refracts the sun rather than stopping it, so it dims what passes
// instead of blocking it. The scalar stand-in pathtrace::shadowFactor() uses
// for the caustics nobody is tracing -- without its tint, which a depth map has
// no room for.
constexpr float kGlassCoverage = 0.15f;

// Below this a caster is not drawn into the shadow map at all: nothing of it
// would survive the dither anyway, and skipping is the cheap path.
constexpr float kMinCoverage = 0.002f;

// "uPointPos[3]" and friends, formatted into a stack buffer.
//
// The renderer sets a dozen indexed uniforms per light per draw call, and
// building those names with std::to_string plus two concatenations cost three
// heap allocations each -- tens of thousands of them a frame once a scene has a
// few hundred objects and a full light budget. The Shader keeps its own copy of
// the name when it caches the location, so the buffer only has to outlive the
// setter call.
class Indexed {
public:
    Indexed(const char* base, int i) {
        char* p = m_buf;
        while (*base) *p++ = *base++;
        *p++ = '[';
        if (i >= 10) *p++ = static_cast<char>('0' + i / 10);
        *p++ = static_cast<char>('0' + i % 10);
        *p++ = ']';
        m_len = static_cast<std::size_t>(p - m_buf);
    }
    operator std::string_view() const { return {m_buf, m_len}; } // NOLINT

private:
    char        m_buf[48]; // longest base here is ~20 chars
    std::size_t m_len;
};

// A 64-bit mixer (splitmix64's finaliser): what the point-shadow cache folds
// its casters through, so near-identical inputs land far apart.
std::uint64_t mix64(std::uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}
std::uint64_t floatBits(float f) {
    std::uint32_t u;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

// Extract the 6 world-space frustum planes from a view-projection matrix
// (Gribb-Hartmann). Each plane is (nx, ny, nz, d) with the normal pointing
// inward, so a point p is inside when dot(plane.xyz, p) + plane.w >= 0.
std::array<glm::vec4, 6> frustumPlanes(const glm::mat4& m) {
    // Rows of the column-major matrix.
    const glm::vec4 r0{m[0][0], m[1][0], m[2][0], m[3][0]};
    const glm::vec4 r1{m[0][1], m[1][1], m[2][1], m[3][1]};
    const glm::vec4 r2{m[0][2], m[1][2], m[2][2], m[3][2]};
    const glm::vec4 r3{m[0][3], m[1][3], m[2][3], m[3][3]};

    std::array<glm::vec4, 6> planes{
        r3 + r0, r3 - r0, // left, right
        r3 + r1, r3 - r1, // bottom, top
        r3 + r2, r3 - r2, // near, far
    };
    for (glm::vec4& p : planes) {
        p /= glm::length(glm::vec3(p));
    }
    return planes;
}

WorldAabb worldAabb(const glm::mat4& model, const glm::vec3& localMin,
                    const glm::vec3& localMax) {
    WorldAabb b{glm::vec3(1e30f), glm::vec3(-1e30f)};
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 corner{
            (i & 1) ? localMax.x : localMin.x,
            (i & 2) ? localMax.y : localMin.y,
            (i & 4) ? localMax.z : localMin.z};
        const glm::vec3 w = glm::vec3(model * glm::vec4(corner, 1.0f));
        b.lo = glm::min(b.lo, w);
        b.hi = glm::max(b.hi, w);
    }
    return b;
}

// Test a world-space AABB against the first `count` frustum planes.
// Conservative (false positives possible, never false negatives).
//
// `count` exists for the shadow cascades: culling a shadow pass against all six
// planes is wrong, because an object BEHIND the light's box still casts into it.
// Testing only the four side planes keeps everything that could reach the
// cascade laterally, however far up or down the light direction it sits.
bool aabbVisible(const std::array<glm::vec4, 6>& planes, const WorldAabb& b,
                 int count = 6) {
    for (int i = 0; i < count; ++i) {
        const glm::vec4& plane = planes[i];
        // Positive vertex: the AABB corner farthest along the plane normal.
        const glm::vec3 pv{
            plane.x >= 0.0f ? b.hi.x : b.lo.x,
            plane.y >= 0.0f ? b.hi.y : b.lo.y,
            plane.z >= 0.0f ? b.hi.z : b.lo.z};
        if (glm::dot(glm::vec3(plane), pv) + plane.w < 0.0f) {
            return false; // fully outside this plane
        }
    }
    return true;
}

// Does the box come within `radius` of `centre`? Used to drop objects that are
// out of a point light's reach: the cube only stores distances out to its range,
// so anything beyond that lies behind everything the light actually lit and
// cannot shadow any of it.
bool aabbNearPoint(const WorldAabb& b, const glm::vec3& centre, float radius) {
    const glm::vec3 closest = glm::clamp(centre, b.lo, b.hi);
    const glm::vec3 d       = closest - centre;
    return glm::dot(d, d) <= radius * radius;
}

// Whether a box can reach into a cone from `apex` along `axis` (unit) with the
// half-angle whose sine and cosine are given: the box's bounding sphere against
// the cone, conservative -- a spot's shadow skips what stands beside its beam.
bool aabbInCone(const WorldAabb& b, const glm::vec3& apex, const glm::vec3& axis,
                float sinHalf, float cosHalf) {
    const glm::vec3 c = 0.5f * (b.lo + b.hi);
    const float     r = 0.5f * glm::length(b.hi - b.lo);
    const glm::vec3 v = c - apex;
    const float along = glm::dot(v, axis);
    const float side  = glm::length(v - along * axis);
    // The sphere is in the cone when its centre is within r of it: distance
    // from the cone's surface line, measured in the plane through the axis.
    return side * cosHalf - along * sinHalf <= r;
}

// The caller's framebuffer, viewport and clear colour, put back when a pass
// that renders into targets of its own is done -- not FBO 0 at the full
// window, which is only right for a caller that happened to have that bound.
struct TargetGuard {
    rhi::FramebufferHandle fbo;
    rhi::Rect              vp;
    glm::vec4              clear{0.0f};
    TargetGuard() {
        const rhi::Device& gpu = rhi::device();
        fbo   = gpu.boundFramebuffer();
        vp    = gpu.viewport();
        clear = gpu.clearColor();
    }
    ~TargetGuard() {
        rhi::Device& gpu = rhi::device();
        gpu.bindFramebuffer(fbo);
        gpu.setViewport(vp);
        gpu.setClearColor(clear);
    }
    TargetGuard(const TargetGuard&)            = delete;
    TargetGuard& operator=(const TargetGuard&) = delete;
};

} // namespace

const glm::vec4 Renderer::kNoClip = glm::vec4(0.0f, 1.0f, 0.0f, 1.0e6f);

bool Renderer::skyLightActive() const {
    return m_skyLightOn && m_skyIbl && m_skyIbl->valid();
}

Renderer::Renderer(int shadowResolution, int cascades)
    : m_csm(shadowResolution, cascades),
      m_depthShader(Shader::fromSource(kDepthVert, kDepthFrag)),
      m_cubeDistShader(Shader::fromSource(kCubeVert, kCubeFrag)),
      m_motionShader(Shader::fromSource(kMotionVert, kMotionFrag)) {
    // (Cube maps filter across their face edges on every device: the OpenGL one
    // switches that on for good. Without it the coarse mips a rough surface
    // reads show each face as its own flat patch.)
}

Renderer::~Renderer() {
    rhi::Device& gpu = rhi::device();
    if (m_pointShadowArray)  gpu.destroy(m_pointShadowArray);
    if (m_pointShadowStatic) gpu.destroy(m_pointShadowStatic);
    for (SceneCopy& c : m_sceneCopies)
        if (c.tex) gpu.destroy(c.tex);
}

// A double-sided surface is drawn with face culling off, whatever pass it is in,
// and the pass's own cull state put back after it.
static void drawMesh(const Mesh& mesh, bool doubleSided) {
    if (!doubleSided) { mesh.draw(); return; }
    rhi::Device& gpu = rhi::device();
    const bool cull = gpu.cullEnabled();
    gpu.setCullEnabled(false);
    mesh.draw();
    if (cull) gpu.setCullEnabled(true);
}

void Renderer::setViewport(int width, int height) {
    m_vpWidth  = width;
    m_vpHeight = height;
}

std::vector<Renderer::Submission> Renderer::submissions() const {
    std::vector<Submission> out;
    out.reserve(m_queue.size());
    for (const Renderable& r : m_queue) {
        if (r.authoringAid) continue;   // the world only, not the editor's markers
        out.push_back({r.mesh, r.material, r.model, r.opacity, r.reflective,
                       r.forceTransparent, r.castsSunShadow});
    }
    return out;
}

void Renderer::begin(const Camera& camera, float aspect,
                     const DirectionalLight& light) {
    m_camera = &camera;
    m_aspect = aspect;
    m_light  = light;
    // Last frame's placements, for the motion vectors: every mesh's matrices in
    // the order they were submitted. The n-th submission of a mesh this frame
    // is taken to be the n-th one last frame -- true for everything that
    // submits the same things in the same order each frame, which is all of it.
    // Meshes not drawn last frame are dropped: the maps would otherwise grow by
    // every mesh ever drawn, and a freed mesh's address, reused by a new one,
    // would hand the newcomer a stranger's past (a smear in the motion blur).
    for (auto& [mesh, models] : m_lastModels) models.clear();
    for (const Renderable& r : m_queue) m_lastModels[r.mesh].push_back(r.model);
    std::erase_if(m_lastModels, [](const auto& e) { return e.second.empty(); });
    std::erase_if(m_meshSeen, [](const auto& e) { return e.second == 0; });
    for (auto& [mesh, n] : m_meshSeen) n = 0;
    m_queue.clear();
}

void Renderer::submit(const Mesh& mesh, const Material& material,
                      const glm::mat4& model, bool castsPointShadow,
                      bool reflective, float opacity, bool forceTransparent,
                      bool castsSunShadow, bool inReflections, bool authoringAid) {
    // Read the surface for the shadow passes once, here, while the material is
    // in hand. AlphaMode as SceneTypes.hpp defines it: Opaque IGNORES the map's
    // alpha (a great many opaque atlases carry one that means nothing, and
    // reading it as transparency punches holes through solid paintwork),
    // Cutout tests the texture against its cutoff, Blend multiplies.
    float          coverage  = opacity;
    int            alphaMode = 0;
    float          cutoff    = 0.5f;
    const Texture* alphaTex  = nullptr;
    if (material.get<int>("uGlass", 0) == 1)
        coverage = std::min(coverage, kGlassCoverage);
    if (const Texture* tex = material.texture("uTexture")) {
        if (material.get<int>("uAlphaCutout", 0) == 1) {
            alphaMode = 1;
            cutoff    = material.get<float>("uAlphaCutoff", 0.5f);
            alphaTex  = tex;
        } else if (forceTransparent) { // transparency lives in the texture
            alphaMode = 2;
            alphaTex  = tex;
        }
    }
    // Where this surface was last frame (see begin()); a first appearance has
    // no past and is treated as having stood still.
    glm::mat4 prevModel = model;
    {
        int& nth = m_meshSeen[&mesh];
        const auto it = m_lastModels.find(&mesh);
        if (it != m_lastModels.end() && nth < static_cast<int>(it->second.size()))
            prevModel = it->second[static_cast<std::size_t>(nth)];
        ++nth;
    }
    m_queue.push_back({&mesh, &material, model, castsPointShadow, reflective,
                       opacity, forceTransparent,
                       coverage, alphaMode, cutoff, alphaTex, prevModel, castsSunShadow,
                       inReflections, material.get<int>("uDoubleSided", 0) == 1,
                       authoringAid, material.get<float>("uDissolve", 0.0f),
                       material.get<float>("uDissolveCell", 0.0f),
                       material.get<glm::vec4>("uDissolveFront", glm::vec4(0.0f))});
}

void Renderer::renderMotion(const glm::mat4& viewProj, const glm::mat4& curVP,
                            const glm::mat4& prevVP, const RelCamera& draw,
                            const RelCamera& cur, const RelCamera& prev) {
    (void)curVP;
    (void)prevVP;
    if (!m_motionShader.isValid()) return;
    const std::array<glm::vec4, 6> planes = frustumPlanes(viewProj);
    // Restored to the frame's convention (Less) rather than read back. (Reading
    // it back is free now that the device remembers it -- under OpenGL a glGet
    // waited for everything queued so far under the driver's threaded
    // optimisation, and one in the middle of a frame kept the CPU from ever
    // getting ahead of the GPU.)
    rhi::Device& gpu = rhi::device();
    gpu.setDepthTest(true);
    gpu.setDepthFunc(rhi::CompareOp::LessEqual);
    gpu.setDepthWrite(false);
    gpu.setBlendEnabled(false);
    gpu.setClipDistance(0, false);
    m_motionShader.bind();
    m_motionShader.setMat4("uViewProjRel", draw.viewProj);
    m_motionShader.setMat4("uCurVPRel", cur.viewProj);
    m_motionShader.setMat4("uPrevVPRel", prev.viewProj);
    m_motionShader.setVec3("uCamPos", draw.eye);
    m_motionShader.setVec3("uPrevCamPos", prev.eye);
    for (const Renderable& r : m_queue) {
        if (r.model == r.prevModel) continue;               // stood still
        if (r.opacity < 0.999f || r.forceTransparent) continue; // wrote no depth
        if (!aabbVisible(planes, worldAabb(r.model, r.mesh->boundsMin(),
                                           r.mesh->boundsMax())))
            continue;
        m_motionShader.setMat4("uModel", r.model);
        m_motionShader.setMat4("uPrevModel", r.prevModel);
        drawMesh(*r.mesh, r.doubleSided);
    }
    gpu.setDepthWrite(true);
    gpu.setDepthFunc(rhi::CompareOp::Less);
}

void Renderer::prepareOcclusion(OcclusionCuller& culler, const glm::mat4& viewProj,
                                const glm::vec3& eye) {
    culler.beginFrame(viewProj, eye);
    const float trail = static_cast<float>(std::max(culler.sourceAge(), 0) + 1);
    for (const Renderable& r : m_queue) {
        if (r.model == r.prevModel) continue;                   // stood still
        if (r.opacity < 0.999f || r.forceTransparent) continue; // wrote no depth
        const WorldAabb now  = worldAabb(r.model, r.mesh->boundsMin(), r.mesh->boundsMax());
        const WorldAabb then = worldAabb(r.prevModel, r.mesh->boundsMin(), r.mesh->boundsMax());
        // As far back as the depth is old, at the speed it is going now.
        culler.carve(glm::min(now.lo, now.lo + (then.lo - now.lo) * trail),
                     glm::max(now.hi, now.hi + (then.hi - now.hi) * trail));
    }
    culler.endCarve();
}

int Renderer::auditOcclusion(const glm::mat4& viewProj) {
    if (m_auditHidden.empty() || !m_depthShader.isValid()) return 0;
    rhi::Device& gpu = rhi::device();
    const rhi::RenderState prev = gpu.renderState();
    gpu.setDepthTest(true);
    gpu.setDepthFunc(rhi::CompareOp::Less);
    gpu.setDepthWrite(false);
    gpu.setBlendEnabled(false);
    gpu.setStencilTest(false);
    gpu.setClipDistance(0, false);
    gpu.setColorWrite(false);
    gpu.setCullEnabled(true);
    gpu.setCullFace(rhi::CullMode::Back);
    m_depthShader.bind();
    m_depthShader.setMat4("uLightSpace", viewProj);
    std::vector<rhi::QueryHandle> queries;
    queries.reserve(m_auditHidden.size());
    for (const Renderable* r : m_auditHidden) {
        const rhi::QueryHandle q = gpu.createQuery(rhi::QueryType::AnySamplesPassed);
        uploadCoverage(m_depthShader, *r, 0.0f);
        m_depthShader.setMat4("uModel", r->model);
        gpu.beginQuery(q);
        drawMesh(*r->mesh, r->doubleSided);
        gpu.endQuery(q);
        queries.push_back(q);
    }
    gpu.setRenderState(prev);
    gpu.finish();
    int seen = 0;
    for (const rhi::QueryHandle q : queries) {
        if (gpu.queryResult(q) != 0) ++seen;
        gpu.destroy(q);
    }
    return seen;
}

void Renderer::uploadCoverage(const Shader& shader, const Renderable& r,
                              float dither) const {
    // A plain viewport mode draws every surface solid (see renderScene), so its
    // shadows are solid too -- a clay pane throwing a quarter of a shadow would
    // be the picture disagreeing with itself. A CUTOUT still cuts: the hole in a
    // leaf card is its shape, and the lit shader keeps it in every mode.
    const bool  plain     = m_shadingMode != 0;
    const int   alphaMode = plain && r.castAlphaMode == 2 ? 0 : r.castAlphaMode;
    const float coverage  = plain ? 1.0f : r.castCoverage;
    shader.setInt("uAlphaMode", alphaMode);
    shader.setFloat("uCoverage", coverage);
    shader.setFloat("uDissolve", r.dissolve);
    shader.setFloat("uDissolveCell", r.dissolveCell);
    shader.setVec4("uDissolveFront", r.dissolveFront);
    if (alphaMode != 0) {
        shader.setFloat("uCutoff", r.castCutoff);
        r.castTex->bind(0);
    }
    // Only translucent casters read it, and only the cascade pass has it.
    if (coverage < 1.0f) shader.setFloat("uDither", dither);
}

void Renderer::buildCullBounds() {
    m_cullBounds.clear();
    m_cullBounds.reserve(m_queue.size());
    for (const auto& r : m_queue) {
        m_cullBounds.push_back(
            worldAabb(r.model, r.mesh->boundsMin(), r.mesh->boundsMax()));
    }
}

void Renderer::prepareShadowsFor(const Camera& camera, float aspect,
                                 const ShadowCaster& extra) {
    // Swap the eye the cascades are cut to, run the pass, put it back. The
    // queue is untouched -- what changes is only which frustum the cascade
    // boxes are fitted around, so both panes cast from the same submitted
    // scene without it having to be built twice.
    const Camera* prevCam = m_camera;
    const float   prevAsp = m_aspect;
    m_camera = &camera;
    m_aspect = aspect;
    prepareShadows(extra);
    m_camera = prevCam;
    m_aspect = prevAsp;
}

void Renderer::prepareShadows(const ShadowCaster& extra) {
    if (!m_camera) return;
    const TargetGuard keep;

    m_csm.update(*m_camera, m_aspect, m_light.direction);

    buildCullBounds();

    // A depth pass with the depth test off writes no depth at all (and the
    // clear below is masked out too), so the cascades come back cleared and
    // nothing in the scene casts. The editor never noticed because its frame
    // loop leaves the test on; a caller that renders through the Renderer
    // without one of its own -- viewcheck -- got shadowless pictures.
    // preparePointShadows() has always set this for itself.
    rhi::Device& gpu = rhi::device();
    gpu.setDepthTest(true);
    gpu.setDepthWrite(true);
    // The cull state the cascades are drawn with, set here rather than
    // inherited: back faces, always. The point-shadow pass culls front faces
    // for its own cubes and puts Back back when it is done, so back faces is
    // what the cascades have always been drawn under. It stays set for the lit
    // pass after them, which is why it must never be anything else: with front
    // faces here (as it briefly was whenever a point light cast shadows) the
    // whole scene was drawn inside out -- the far sides of every object, lit
    // with normals pointing away from the eye. Casters drawn from outside (the
    // trees) restore to cascadeCullFace() instead of asking GL for it.
    m_cascadeCull = rhi::CullMode::Back;
    gpu.setCullEnabled(true);
    gpu.setCullFace(m_cascadeCull);

    m_shadowDraws = 0;
    m_shadowTris  = 0;

    // A sun under the horizon (or a Sun switched off) lights nothing, so there
    // is nothing for its shadow to take away: at night the cascades are only
    // cleared, as with shadows off -- every draw of the pass saved.
    const bool sunLit = std::max({m_light.color.r, m_light.color.g, m_light.color.b}) > 1e-4f;
    const int cascades = m_csm.cascadeCount();
    for (int i = 0; i < cascades; ++i) {
        m_csm.beginCascade(i);   // clears to 1.0, i.e. to "unshadowed"
        // Shadows switched off: the clear above is the whole pass. Leaving the
        // map cleared rather than unbinding it keeps every sampler, uniform and
        // shader branch downstream exactly as they are -- the scene is lit as if
        // nothing casts, and the four replays of the queue are what is saved.
        if (!m_shadowsEnabled || !sunLit) continue;
        m_depthShader.bind();
        const glm::mat4& lightSpace = m_csm.lightMatrices()[i];
        m_depthShader.setMat4("uLightSpace", lightSpace);
        m_depthShader.setInt("uTex", 0); // alpha source for cutout/blend casters
        // Only the four SIDE planes (see aabbVisible): a caster sitting outside
        // the box along the light direction still throws a shadow into it, and
        // culling it on near/far would delete that shadow. Sideways is safe --
        // nothing beside the box can reach into it with the light parallel.
        const std::array<glm::vec4, 6> planes = frustumPlanes(lightSpace);
        for (std::size_t k = 0; k < m_queue.size(); ++k) {
            const Renderable& r = m_queue[k];
            // Invisible to the eye, invisible to the sun -- unless a plain
            // viewport mode is drawing it solid, in which case it is not
            // invisible to the eye at all.
            if (m_shadingMode == 0 && r.castCoverage <= kMinCoverage) continue;
            if (!r.castsSunShadow) continue;
            if (!aabbVisible(planes, m_cullBounds[k], /*count=*/4)) continue;
            // The dither offset is the golden ratio times the caster's index:
            // any two casters get patterns that share as few texels as a low
            // discrepancy sequence can manage, which is what makes stacked
            // panes accumulate.
            uploadCoverage(m_depthShader, r, 0.6180339887f * static_cast<float>(k));
            m_depthShader.setMat4("uModel", r.model);
            drawMesh(*r.mesh, r.doubleSided);
            ++m_shadowDraws;
            m_shadowTris += (r.mesh->indexCount() ? r.mesh->indexCount()
                                                  : r.mesh->vertexCount()) / 3;
        }
        if (extra) extra(lightSpace, i, m_csm.splitDistances()[i]);
    }
    m_csm.end(m_vpWidth, m_vpHeight);
}

void Renderer::captureSceneCopy() {
    // The rectangle the pass is actually drawing into. Not m_vpWidth/Height at
    // the origin: with two panes up, player two's viewport starts halfway across
    // the framebuffer, and copying from (0,0) would hand its glass the other
    // player's view of the world.
    rhi::Device& gpu = rhi::device();
    const rhi::Rect vp = gpu.viewport();
    const int w = vp.w, h = vp.h;
    if (w <= 0 || h <= 0) { m_sceneCopyW = 0; return; }

    // The least recently used texture of this size once there are enough of
    // them to rotate through; until then, the least recently used of all,
    // re-sized (an empty slot is the least recent of all).
    SceneCopy* same = nullptr;
    SceneCopy* any  = &m_sceneCopies[0];
    int count = 0;
    for (SceneCopy& c : m_sceneCopies) {
        if (c.tex && c.w == w && c.h == h) {
            ++count;
            if (!same || c.used < same->used) same = &c;
        } else if (c.used < any->used || (any->tex && any->w == w && any->h == h)) {
            any = &c;
        }
    }
    SceneCopy* slot = (same && count >= kCopiesPerSize) ? same : any;
    slot->used  = ++m_sceneCopyUses;
    m_sceneCopy = slot->tex;
    m_sceneCopyW = slot->w;
    m_sceneCopyH = slot->h;
    // RGBA16F: the scene is HDR at this point, and copying it into an 8-bit
    // texture would clip every highlight the glass then shows -- a sun behind a
    // window would come through as flat white. A slot of another size gets a
    // texture of this one.
    if (!m_sceneCopy || w != m_sceneCopyW || h != m_sceneCopyH) {
        if (m_sceneCopy) gpu.destroy(m_sceneCopy);
        rhi::TextureDesc d;
        d.format = rhi::Format::RGBA16F;
        d.width  = w;
        d.height = h;
        // Clamped, because a refracted lookup that walks off the edge of the
        // pane should smear the edge rather than wrap the far side of the
        // screen in -- which reads as a hole in the glass.
        d.sampler = rhi::SamplerDesc::linearClamp();
        m_sceneCopy = slot->tex = gpu.createTexture(d);
        m_sceneCopyW = slot->w = w;
        m_sceneCopyH = slot->h = h;
    }
    gpu.copyToTexture(gpu.boundFramebuffer(), 0, vp, m_sceneCopy, 0, -1, 0, 0);
    // Left on its unit: the transparent pass samples it from there.
    gpu.bindTexture(kSceneCopyUnit, m_sceneCopy);
    m_sceneCopyX = vp.x;
    m_sceneCopyY = vp.y;
}

std::uint64_t Renderer::casterPrint(std::size_t q) const {
    // One caster as the cube pass sees it: its mesh revision, placement and
    // cut-out. Equal from one frame to the next means it stood still.
    const Renderable& r = m_queue[q];
    std::uint64_t h = mix64(r.mesh->revision());
    const float* m = &r.model[0][0];
    for (int i = 0; i < 16; ++i) h = mix64(h ^ floatBits(m[i]));
    h = mix64(h ^ (static_cast<std::uint64_t>(r.castAlphaMode) << 1) ^
              static_cast<std::uint64_t>(r.doubleSided));
    h = mix64(h ^ floatBits(r.castCutoff) ^ (floatBits(r.castCoverage) << 32));
    h = mix64(h ^ static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(r.castTex)));
    h = mix64(h ^ floatBits(r.dissolve) ^ (floatBits(r.dissolveCell) << 32));
    for (int i = 0; i < 4; ++i) h = mix64(h ^ floatBits(r.dissolveFront[i]));
    return h | 1ull;   // never 0, which marks "not worked out yet"
}

void Renderer::drawPointShadowFaces(const PointLight& l, int slot,
                                    const std::vector<std::size_t>& items, bool overStatic,
                                    unsigned faces) {
    // The six faces of one light, drawing only `items`: into its slot of the
    // static cache, or -- overStatic -- over the copy of that cache in the
    // sampled array, where a fragment only lands if it is nearer than the
    // static scene behind it.
    const glm::vec3* dirs = CubeShadowMap::faceDirs();
    const glm::vec3* ups  = CubeShadowMap::faceUps();
    CubeShadowMap& target = m_pointShadowTarget.front();
    const float far = std::max(l.range, 0.5f);
    const glm::mat4 pr = glm::perspective(glm::radians(90.0f), 1.0f, 0.05f, far);
    m_cubeDistShader.setVec3("uLightPos", l.position);
    m_cubeDistShader.setFloat("uFar", far);
    m_cubeDistShader.setInt("uOverStatic", overStatic ? 1 : 0);
    target.renderIntoLayers(overStatic ? m_pointShadowArray : m_pointShadowStatic, 6 * slot);
    for (int f = 0; f < 6; ++f) {
        if (!(faces & (1u << f))) continue;   // out of a spot's cone: never sampled
        target.beginFace(f, /*clearColour=*/!overStatic);
        m_cubeDistShader.setInt("uStaticLayer", 6 * slot + f);
        const glm::mat4 vp = pr * glm::lookAt(l.position, l.position + dirs[f], ups[f]);
        m_cubeDistShader.setMat4("uVP", vp);
        // The light's reach was tested when the lists were made; the frustum
        // keeps only the face a caster actually falls in. The six faces tile
        // the whole sphere, so anything dropped here is drawn by another.
        const std::array<glm::vec4, 6> planes = frustumPlanes(vp);
        for (std::size_t q : items) {
            const Renderable& r = m_queue[q];
            if (!aabbVisible(planes, m_cullBounds[q])) continue;
            uploadCoverage(m_cubeDistShader, r, 0.0f);
            m_cubeDistShader.setMat4("uModel", r.model);
            drawMesh(*r.mesh, r.doubleSided);
        }
    }
}

// The cube faces a spot's cone reaches. A face's pyramid holds every direction
// within 54.74 degrees (its corners) of the face's axis, so a direction inside
// the cone can only lie in a face whose axis is within that plus the cone's
// half-angle of the spot's own.
static unsigned coneFaces(const SpotLight& sp) {
    const float half  = std::acos(std::clamp(sp.cosOuter, -1.0f, 1.0f));
    const float reach = std::min(glm::radians(54.7357f) + half, 3.14159265f);
    const glm::vec3 d = glm::normalize(sp.direction);
    const glm::vec3* dirs = CubeShadowMap::faceDirs();
    unsigned faces = 0;
    for (int f = 0; f < 6; ++f)
        if (glm::dot(d, dirs[f]) >= std::cos(reach) - 1e-4f) faces |= 1u << f;
    return faces;
}

void Renderer::preparePointShadows() {
    rhi::Device& gpu = rhi::device();
    const TargetGuard keep;   // put back after the 512^2 cube faces
    // Shadow-casting point lights first, so their indices line up with the
    // lit shader's first uShadowCount lights.
    std::stable_partition(m_pointLights.begin(), m_pointLights.end(),
                          [](const PointLight& l) { return l.castShadows; });
    m_shadowedCount = 0;
    for (const PointLight& l : m_pointLights)
        if (l.castShadows) ++m_shadowedCount;
    m_shadowedCount = std::min(m_shadowedCount, kMaxShadowedPoints);
    m_pointShadowsRedrawn = 0;
    m_pointShadowsMoving  = 0;
    ++m_shadowFrame;

    // Every lamp that casts, as the cube it is drawn into: the point lights,
    // then the spots that cast in the slots those leave -- a spot's cube is a
    // point light's at the same place, drawn only on the faces its cone reaches.
    std::vector<PointLight> lamps(m_pointLights.begin(), m_pointLights.begin() + m_shadowedCount);
    std::vector<unsigned>   lampFaces(lamps.size(), 0x3Fu);
    std::vector<int>        lampSpot(lamps.size(), -1);
    m_spotShadowLayer.fill(-1);
    const int spots = std::min(static_cast<int>(m_spotLights.size()), kMaxSpotLights);
    for (int i = 0; i < spots && static_cast<int>(lamps.size()) < kMaxShadowedPoints; ++i) {
        const SpotLight& sp = m_spotLights[i];
        if (!sp.castShadows) continue;
        PointLight l;
        l.position    = sp.position;
        l.range       = sp.range;
        l.castShadows = true;
        l.shadowBias  = sp.shadowBias;
        lamps.push_back(l);
        lampFaces.push_back(coneFaces(sp));
        lampSpot.push_back(i);
    }
    const int lampCount = static_cast<int>(lamps.size());
    if (lampCount == 0) {
        m_casterPrev.clear();
        return;
    }

    // Two arrays of every slot's six faces (layer 6s+f, R32F distance): the
    // static cache, and the one lit.frag samples (uShadowArr) -- the cache with
    // whatever moves this frame drawn over it. Made the first time a light casts.
    const auto makeArray = [](rhi::TextureHandle& tex) {
        rhi::TextureDesc d;
        d.type    = rhi::TextureType::Tex2DArray;
        d.format  = rhi::Format::R32F;
        d.width   = kPointShadowRes;
        d.height  = kPointShadowRes;
        d.depth   = 6 * kMaxShadowedPoints;
        d.sampler = rhi::SamplerDesc::nearestClamp();
        tex = rhi::device().createTexture(d);
    };
    if (!m_pointShadowArray)  makeArray(m_pointShadowArray);
    if (!m_pointShadowStatic) makeArray(m_pointShadowStatic);
    if (m_pointShadowTarget.empty()) m_pointShadowTarget.emplace_back(kPointShadowRes);

    buildCullBounds();

    // Each light keeps the slot that already holds its picture -- the lights
    // arrive sorted by how much they matter this frame, and that order shifts
    // with every step, so slot k for light k would redraw on every reshuffle.
    // A light is known by where it stands and how far it reaches.
    std::array<bool, kMaxShadowedPoints> taken{};
    for (int k = 0; k < lampCount; ++k) {
        const PointLight& l = lamps[k];
        const float far = std::max(l.range, 0.5f);
        m_shadowLayer[k] = -1;
        for (int s = 0; s < kMaxShadowedPoints; ++s) {
            const PointShadowSlot& slot = m_shadowSlots[s];
            if (!taken[s] && slot.valid && slot.position == l.position && slot.range == far &&
                slot.faces == lampFaces[k]) {
                m_shadowLayer[k] = s;
                taken[s] = true;
                break;
            }
        }
    }
    // Newcomers take a free slot: an empty one, else the one unused longest.
    for (int k = 0; k < lampCount; ++k) {
        if (m_shadowLayer[k] >= 0) continue;
        int best = -1;
        for (int s = 0; s < kMaxShadowedPoints; ++s) {
            if (taken[s]) continue;
            if (!m_shadowSlots[s].valid) { best = s; break; }
            if (best < 0 || m_shadowSlots[s].lastUsed < m_shadowSlots[best].lastUsed)
                best = s;
        }
        m_shadowLayer[k] = best;
        taken[best] = true;
        m_shadowSlots[best].valid = false;   // holds another light's faces
    }
    for (int k = m_shadowedCount; k < lampCount; ++k)
        m_spotShadowLayer[static_cast<std::size_t>(lampSpot[k])] = m_shadowLayer[k];

    // Sort every light's casters into the ones standing exactly as they have
    // stood for some frames -- the static cache -- and the ones that moved (a
    // walking figure, a spinning pickup, a swinging door), drawn fresh each frame
    // over a copy of it. A caster that stops joins the cache with one redraw.
    m_itemPrint.assign(m_queue.size(), 0);
    m_casterNow.clear();
    // Still means still for a while, not for one frame. A figure posed at the
    // game's tick rather than every drawn frame stands unchanged for a frame
    // now and then; counted as still at once it joined the static cache, and the
    // tick after left it again -- the whole cache redrawn, for every light in
    // reach, most frames. So a caster joins only after this many frames unmoved.
    constexpr int kStillFrames = 8;
    std::array<std::vector<std::size_t>, kMaxShadowedPoints> still, moving;
    std::array<std::uint64_t, kMaxShadowedPoints> stillPrint{};
    for (int k = 0; k < lampCount; ++k) {
        const PointLight& l = lamps[k];
        const float far = std::max(l.range, 0.5f);
        std::uint64_t sum = 0, count = 0;
        for (std::size_t q = 0; q < m_queue.size(); ++q) {
            const Renderable& r = m_queue[q];
            if (!r.castsPointShadow) continue; // e.g. the ground
            // Half gone or more is gone here (see kCubeFrag): the cube is
            // sampled unfiltered, so it can only answer yes or no, and a
            // window is a great deal closer to no than to yes.
            if (m_shadingMode == 0 && r.castCoverage < 0.5f) continue;
            // Out of the light's reach: in none of its six faces. This is what
            // stops a missile blast with a twenty-metre range from redrawing a
            // city block two dozen times.
            if (!aabbNearPoint(m_cullBounds[q], l.position, far)) continue;
            // ...and for a spot, out of its beam: nothing there it can shade. Nor
            // does its own housing: a spot is placed in its lamp's head as often as
            // not, and a caster round the light would put the whole cone in shadow.
            if (lampSpot[k] >= 0) {
                const SpotLight& sp = m_spotLights[static_cast<std::size_t>(lampSpot[k])];
                const WorldAabb& bb = m_cullBounds[q];
                if (glm::all(glm::lessThanEqual(bb.lo, sp.position)) &&
                    glm::all(glm::lessThanEqual(sp.position, bb.hi)))
                    continue;
                const float cosHalf = std::clamp(sp.cosOuter, -1.0f, 1.0f);
                const float sinHalf = std::sqrt(std::max(0.0f, 1.0f - cosHalf * cosHalf));
                if (!aabbInCone(m_cullBounds[q], sp.position, glm::normalize(sp.direction),
                                sinHalf, cosHalf))
                    continue;
            }
            if (!m_itemPrint[q]) {
                m_itemPrint[q] = casterPrint(q);
                const auto prev = m_casterPrev.find(m_itemPrint[q]);
                m_casterNow[m_itemPrint[q]] = prev != m_casterPrev.end() ? prev->second + 1 : 1;
            }
            if (m_casterNow[m_itemPrint[q]] >= kStillFrames) {
                still[k].push_back(q);
                sum += m_itemPrint[q];
                ++count;
            } else {
                moving[k].push_back(q);
            }
        }
        stillPrint[k] = mix64(sum ^ mix64(count) ^
                              (static_cast<std::uint64_t>(m_shadingMode) << 56));
    }
    m_casterPrev.swap(m_casterNow);

    bool stateSet = false;
    for (int k = 0; k < lampCount; ++k) {
        const PointLight& l = lamps[k];
        const int s = m_shadowLayer[k];
        PointShadowSlot& slot = m_shadowSlots[s];
        slot.lastUsed = m_shadowFrame;
        const bool staticDirty = !slot.valid || slot.stillPrint != stillPrint[k];
        const bool hasMoving   = !moving[k].empty();
        // The sampled faces equal the cache unless something moved in them,
        // this frame or the last.
        const bool refresh = staticDirty || hasMoving || slot.movingDrawn;
        if (!refresh) continue;

        if (!stateSet) {
            stateSet = true;
            // Nothing may sample an array while it is being rendered into
            // (WebGL drops such a draw as a feedback loop).
            gpu.bindTexture(kPointShadowUnit, rhi::TextureHandle{});
            gpu.setClipDistance(0, false);
            gpu.setDepthTest(true);
            // Cull front faces so single-sided ground doesn't self-shadow (only
            // closed casters write their far side); avoids acne blacking out
            // the lit surface.
            gpu.setCullEnabled(true);
            gpu.setCullFace(rhi::CullMode::Front);
            m_cubeDistShader.bind();
            m_cubeDistShader.setInt("uTex", 0);
            m_cubeDistShader.setInt("uStatic", 1);
        }
        if (staticDirty) {
            gpu.bindTexture(1, rhi::TextureHandle{});
            drawPointShadowFaces(l, s, still[k], false, lampFaces[k]);
            slot.valid      = true;
            slot.position   = l.position;
            slot.range      = std::max(l.range, 0.5f);
            slot.faces      = lampFaces[k];
            slot.stillPrint = stillPrint[k];
            ++m_pointShadowsRedrawn;
        }
        CubeShadowMap& target = m_pointShadowTarget.front();
        for (int f = 0; f < 6; ++f)
            target.copyLayer(m_pointShadowStatic, m_pointShadowArray, 6 * s + f);
        if (hasMoving) {
            gpu.bindTexture(1, m_pointShadowStatic);
            drawPointShadowFaces(l, s, moving[k], true, lampFaces[k]);
            gpu.bindTexture(1, rhi::TextureHandle{});
            ++m_pointShadowsMoving;
        }
        slot.movingDrawn = hasMoving;
    }
    if (!stateSet) return;
    gpu.setCullFace(rhi::CullMode::Back);
}

void Renderer::setEnvProbeResolution(int res) {
    // Down to a power of two: the cube carries a mip chain, and a rough
    // reflection sampling a chain built off an odd size is a blurry mess at the
    // coarse end.
    int r = std::clamp(res, kMinEnvProbeRes, kMaxEnvProbeRes);
    int p = kMinEnvProbeRes;
    while (p * 2 <= r) p *= 2;
    if (p == m_envA.resolution()) return;   // nothing to do (this reallocates)

    m_envA = CubeRenderTarget(p);
    m_envB = CubeRenderTarget(p);
    m_envRead  = &m_envA;
    m_envWrite = &m_envB;
    // Both cubes are empty again, so the next capture has to be a full one and
    // any half-finished sweep is void.
    m_envFace   = 0;
    m_envPrimed = false;
}

void Renderer::bindEnvProbe(std::uint32_t unit) const {
    m_envRead->bindTexture(unit);
}

float Renderer::envProbeMaxLod() const {
    return static_cast<float>(m_envRead->mipLevels() - 1);
}

void Renderer::setEnvProbeMaxFaces(int faces) {
    m_envMaxFaces = glm::clamp(faces, 1, 6);
}

void Renderer::prepareEnvProbe(const glm::vec3& pos, const SkyDrawer& drawSky) {
    if (!m_camera) return;

    // A full capture is six complete scene renders. Paying that every frame is
    // what made a wet carriageway cost more than everything else in the frame
    // put together, so a sweep is spread one face per call. A face is then at
    // most six frames stale, which nobody can pick out of a reflection on
    // asphalt, and because the faces accumulate in the write cube and only swap
    // in once the set is complete, the lit passes never sample a half-updated
    // probe -- they keep reading the previous, consistent one.
    //
    // Until a cube has been filled once there is nothing sensible to sample, so
    // the first sweep is done in one go.
    // The sweep position is frozen once and reused for the remaining faces:
    // it usually tracks the camera, and a viewpoint that drifts between faces
    // puts a seam down the cube. Restarting when it has moved a long way covers
    // a camera cut, and a sweep that was interrupted because nothing asked for
    // a probe for a while and then resumed somewhere else entirely.
    constexpr float kSweepRestartDist = 25.0f; // metres; normal driving stays under
    if (m_envFace == 0 ||
        glm::distance(pos, m_envSweepPos) > kSweepRestartDist) {
        m_envSweepPos = pos;
        m_envFace     = 0;
    }
    // How many faces to refresh this call.
    //
    // One face per frame is what makes a probe affordable, but it is also a
    // latency budget, and the budget is bigger than it looks: a face captured
    // now is not sampled until the sweep completes and the cubes swap, so by the
    // time the lit passes read it, it is between six and twelve frames old. At
    // walking pace nobody can see that. At 500 km/h twelve frames is twenty
    // metres, and a reflection that trails the car by twenty metres is exactly
    // the reflection visibly dragging behind it.
    //
    // So the rate is bought where it is needed: from how far the viewpoint moved
    // since the last call. Standing in the editor costs one face as before; at
    // racing speed the sweep finishes in two frames (or one, if the cap allows),
    // which cuts the lag to a few frames. `moved` is per CALL, not per second,
    // which is the right measure -- what matters is how stale the cube is in
    // FRAMES, and a lower frame rate walks further between captures by itself.
    const float moved  = m_envHasLast ? glm::distance(pos, m_envLastPos) : 0.0f;
    m_envLastPos = pos;
    m_envHasLast = true;
    // ~0.45 m per frame is 100 km/h at 60 Hz; ~2.3 m is 500 km/h. So a city
    // street buys a second face and racing speed asks for everything the cap
    // gives it.
    const int  want  = 1 + static_cast<int>(moved / 0.45f);
    const int  rate  = glm::clamp(want, 1, glm::clamp(m_envMaxFaces, 1, 6));
    int        faces = m_envPrimed ? rate : 6;
    // ...and the other end: an eye that is standing still (or strolling) needs
    // no face every frame. A face is a whole render of the scene -- every
    // object's draw -- and at a frame each it was the single most expensive
    // pass after the main view. Standing, a face every third frame: the cube is
    // then at most eighteen frames old, a third of a second, for reflections of
    // a world that is not moving relative to them.
    ++m_envCalls;
    if (m_envPrimed && moved < 0.02f && m_envCalls % 3 != 0) faces = 0;

    const glm::mat4 proj = CubeRenderTarget::faceProjection(0.2f, 4000.0f);

    const TargetGuard keep;
    // What a face shows where no sky is drawn: black, not whatever colour the
    // caller last cleared with (a white one lit every mirror up).
    rhi::Device& gpu = rhi::device();
    gpu.setClearColor(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    gpu.setClipDistance(0, false);
    gpu.setDepthTest(true);
    gpu.setDepthWrite(true);
    bool completed = false;   // the sweep closed in THIS call (faces can be 0)
    for (int i = 0; i < faces; ++i) {
        const int f = m_envFace;
        m_envWrite->beginFace(f);
        gpu.clear(rhi::ClearColor | rhi::ClearDepth);
        const glm::mat4 view = CubeRenderTarget::faceView(m_envSweepPos, f);
        if (drawSky) drawSky(glm::inverse(proj * view), m_envSweepPos);
        // Linear (untonemapped) so reflections match the HDR scene; skip the
        // reflective surfaces themselves and sample last frame's probe.
        renderScene(view, proj, m_envSweepPos, kNoClip, /*tonemap=*/false,
                    /*skipReflective=*/true);
        m_envFace = (m_envFace + 1) % 6;
        if (m_envFace == 0) completed = true;
    }

    if (completed) { // sweep complete
        m_envWrite->generateMipmaps();
        // The freshly captured cube becomes the one the lit passes sample.
        std::swap(m_envRead, m_envWrite);
        m_envPrimed = true;
    }
}

void Renderer::renderScene(const glm::mat4& view, const glm::mat4& proj,
                           const glm::vec3& eye, const glm::vec4& clipPlane,
                           bool tonemap, bool skipReflective) {
    const glm::mat4 viewProj = proj * view;
    // The camera-relative transform (RelCamera): the eye the view was built
    // from. Every caller passes it; one that ever passes another (a light, a
    // look-from point) would draw the scene somewhere else, so the view's own
    // origin stands in when the two disagree by more than its rounding.
    glm::vec3 relEye = eye;
    {
        const glm::vec3 own = glm::vec3(glm::inverse(view)[3]);
        if (glm::distance(own, eye) > 0.05f + 1e-6f * glm::length(eye)) relEye = own;
    }
    const RelCamera rel = RelCamera::of(proj, view, relEye);
    // An orthographic lens looks the same way through every pixel, so that is
    // the view direction shading wants (lit.frag), not the line from the eye --
    // which, with the eye a metre over a roof, swings out to the horizon and
    // mirrors it. Zero for a perspective lens.
    const glm::vec3 orthoFront = proj[2][3] == 0.0f
        ? -glm::normalize(glm::vec3(view[0][2], view[1][2], view[2][2])) : glm::vec3(0.0f);
    const int cascades = m_csm.cascadeCount();

    const std::array<glm::vec4, 6> planes = frustumPlanes(viewProj);
    if (m_part != ScenePart::Transparent) {   // the second half adds to the count
        m_lastDrawn  = 0;
        m_lastCulled = 0;
        m_lastOccluded = 0;
        m_auditHidden.clear();
    }

    rhi::Device& gpu = rhi::device();
    m_csm.bindTextureArray(kShadowMapUnit);
    gpu.setClipDistance(0, true);

    // The clip plane culls as well as clips: the water's passes keep one side of
    // the surface, and an object wholly on the other side would be sent down
    // the pipe only for every one of its fragments to be clipped away. Seen from
    // a plane above a lake that is everything flying -- the refraction pass
    // drew each of them for nothing.
    std::array<glm::vec4, 6> clipOnly{};
    clipOnly[0] = clipPlane;
    auto drawOne = [&](const Renderable& r) {
        const WorldAabb box = worldAabb(r.model, r.mesh->boundsMin(), r.mesh->boundsMax());
        if (!aabbVisible(planes, box) || !aabbVisible(clipOnly, box, 1)) {
            ++m_lastCulled;
            return;
        }
        if (m_occlusion && m_occlusion->occluded(box.lo, box.hi)) {
            ++m_lastOccluded;
            if (m_occlusionAudit) m_auditHidden.push_back(&r);
            return;
        }
        ++m_lastDrawn;

        Shader* s = r.material->shader();
        // Baseline: reflection off + fully opaque. A Material only uploads the
        // uniforms it defines, so without these a reflective/transparent material
        // would leave uReflectivity/uAlpha set on the shared program and later
        // draws (terrain, road) would inherit it. uAlpha carries per-object
        // opacity (1 for the opaque queue).
        s->bind();
        s->setFloat("uReflectivity", 0.0f);
        s->setFloat("uRoughness", kDefaultRoughness);
        s->setFloat("uAlpha", r.opacity);
        s->setInt("uGlass", 0);
        s->setInt("uDoubleSided", 0);   // baseline, like uGlass
        s->setInt("uWounds", 0);        // and the holes of a figure (lit.frag)
        // Whether there IS a picture of the scene behind this surface to bend.
        // Baseline like uGlass, and for the same reason: a program that kept
        // last pass's 1 would sample a copy taken from another viewport. The
        // sampler and the rectangle only matter when there is one.
        const int hasCopy = (m_sceneCopyW > 0 && m_sceneCopy) ? 1 : 0;
        s->setInt("uHasSceneCopy", hasCopy);
        if (hasCopy) {
            s->setInt("uSceneCopy", kSceneCopyUnit);
            s->setVec4("uSceneCopyRect",
                       glm::vec4(static_cast<float>(m_sceneCopyX),
                                 static_cast<float>(m_sceneCopyY),
                                 static_cast<float>(m_sceneCopyW),
                                 static_cast<float>(m_sceneCopyH)));
        }
        s->setInt("uHasNormalMap", 0);
        s->setInt("uNormalTopDown", 0);
        s->setInt("uHasOrmMap", 0);   // baseline: roughness/metal from the sliders alone
        s->setInt("uEmissionLight", 0);   // baseline: glow regardless of the sun
        s->setFloat("uRimPower", 0.0f);   // baseline: no Fresnel rim
        s->setInt("uAlphaCutout", 0); // baseline: material re-enables if Cutout
        s->setInt("uShade", m_shadingMode); // viewport shading; 0 = the material
        s->setFloat("uRoadFade", 0.0f); // baseline: no edge fade (road re-enables)
        s->setFloat("uRainRings", 0.0f); // baseline: no drop impacts (road re-enables)
        s->setFloat("uRainDensity", 0.0f); // ...and nothing falling on them
        s->setInt("uHasWetMap", 0);      // baseline: even wetness (road re-enables)
        s->setFloat("uWetReflect", 0.0f);// baseline: wet surfaces don't mirror
                                         // (only the road turns this on)
        s->setFloat("uBodyWet", 0.0f);   // baseline: dry (a wet figure re-enables)
        s->setFloat("uDissolve", 0.0f);  // baseline: whole (game.dissolve re-enables)
        s->setFloat("uDissolveCell", 0.0f);           // ...in noise, not in blocks
        s->setFloat("uDissolveBand", 0.0f);           // ...the blocks' own lead
        s->setVec4("uDissolveFront", glm::vec4(0.0f)); // ...and with no front
        s->setInt("uGlassDrops", 0);     // baseline: dry glass (GlassDrops re-enables)
        s->setVec3("uEmission", glm::vec3(0.0f)); // baseline: no glow
        s->setFloat("uEmissionStrength", 1.0f);
        s->setInt("uHasEmissionMap", 0);
        s->setVec2("uEmissionUVScale", glm::vec2(1.0f)); // baseline: the mesh's own UVs
        s->setInt("uWindowGrid", 0);              // baseline: no procedural windows
        s->setInt("uWindowLocal", 0);             // ...hashed from the world position

        r.material->apply(); // binds shader + material params/textures

        s->setMat4("uModel", r.model);
        // From this frame's pose back to last frame's, for the traces that march
        // through last frame's depth (lit.frag, lastFramePos). Set on every draw:
        // the programs are shared, and a moving car's value left standing would
        // be applied to whatever is drawn next.
        s->setMat4("uPrevFromCur", (r.model == r.prevModel)
                                       ? glm::mat4(1.0f)
                                       : r.prevModel * glm::inverse(r.model));
        s->setMat4("uView", view);
        s->setMat4("uViewProj", viewProj);
        s->setMat4("uViewProjRel", rel.viewProj);
        s->setVec3("uCamPos", rel.eye);
        s->setVec3("uViewPos", eye);
        s->setVec3("uOrthoFront", orthoFront);
        s->setVec4("uClipPlane", clipPlane);
        s->setVec3("uLightDir", m_light.direction);
        s->setVec3("uLightColor", m_light.color);
        s->setVec3("uAmbient", m_light.ambient);
        s->setVec3("uFogColor", m_fog.color);
        s->setVec3("uFogSunColor", m_fog.sunColor);
        s->setFloat("uFogDensity", m_fog.density);
        s->setFloat("uFogHeightFalloff", m_fog.heightFalloff);
        s->setFloat("uFogHeight", m_fog.height);
        s->setFloat("uExposure", m_exposure);
        s->setInt("uTonemap", tonemap ? 1 : 0);
        s->setInt("uCascadeCount", cascades);
        s->setInt("uShadowMap", kShadowMapUnit);

        // Point lights (no-ops on shaders that don't declare these uniforms).
        const int pc = std::min(static_cast<int>(m_pointLights.size()), kMaxPointLights);
        s->setInt("uPointCount", pc);
        for (int i = 0; i < pc; ++i) {
            s->setVec3(Indexed("uPointPos", i), m_pointLights[i].position);
            s->setVec3(Indexed("uPointColor", i), m_pointLights[i].color);
            // Negative: inverse-square fall-off (lampFalloff, lit.frag).
            s->setFloat(Indexed("uPointRange", i), m_pointLights[i].inverseSquare
                                                       ? -m_pointLights[i].range
                                                       :  m_pointLights[i].range);
        }

        // Spot lights (cone lights: headlights, floodlights). The ones that cast
        // read their shadow from the point lights' array, in the slot
        // preparePointShadows gave them.
        const int sc = std::min(static_cast<int>(m_spotLights.size()), kMaxSpotLights);
        bool spotShadows = false;
        s->setInt("uSpotCount", sc);
        for (int i = 0; i < sc; ++i) {
            s->setVec3(Indexed("uSpotPos", i), m_spotLights[i].position);
            s->setVec3(Indexed("uSpotDir", i), m_spotLights[i].direction);
            s->setVec3(Indexed("uSpotColor", i), m_spotLights[i].color);
            s->setFloat(Indexed("uSpotRange", i), m_spotLights[i].inverseSquare
                                                      ? -m_spotLights[i].range
                                                      :  m_spotLights[i].range);
            s->setFloat(Indexed("uSpotCosInner", i), m_spotLights[i].cosInner);
            s->setFloat(Indexed("uSpotCosOuter", i), m_spotLights[i].cosOuter);
            const int layer = m_spotLights[i].castShadows ? m_spotShadowLayer[static_cast<std::size_t>(i)] : -1;
            s->setInt(Indexed("uSpotShadowLayer", i), layer);
            s->setFloat(Indexed("uSpotShadowBias", i), m_spotLights[i].shadowBias);
            spotShadows = spotShadows || layer >= 0;
        }
        // Point shadows: one array for all of them (lit.frag, uShadowArr), and
        // per light its slot in it plus the numbers it was drawn with.
        s->setInt("uShadowCount", m_shadowedCount);
        if (m_shadowedCount > 0 || spotShadows) gpu.bindTexture(kPointShadowUnit, m_pointShadowArray);
        s->setInt("uShadowArr", kPointShadowUnit);
        // Turns the soft shadows' disc of looks each frame, for TAA to average.
        s->setFloat("uShadowFrame", static_cast<float>(m_shadowFrame % 64));
        for (int k = 0; k < m_shadowedCount; ++k) {
            s->setInt(Indexed("uShadowLayer", k), m_shadowLayer[k]);
            s->setFloat(Indexed("uShadowFar", k), std::max(m_pointLights[k].range, 0.5f));
            s->setFloat(Indexed("uShadowBias", k), m_pointLights[k].shadowBias);
            s->setFloat(Indexed("uShadowStrength", k),
                        std::clamp(m_pointLights[k].shadowStrength, 0.0f, 1.0f));
        }

        // Environment probe for reflective materials. Bound for every lit draw
        // (even non-reflective ones) so this samplerCube never aliases unit 0.
        m_envRead->bindTexture(kEnvProbeUnit);
        s->setInt("uEnvProbe", kEnvProbeUnit);
        s->setFloat("uEnvMaxLod", static_cast<float>(m_envRead->mipLevels() - 1));
        s->setInt("uUseProbe", m_envProbeOn ? 1 : 0);

        // Image-based lighting from an HDRI, or else from the live sky (see
        // setSkyLight). Bind the irradiance + prefilter cubemaps (or the probe
        // cube as a harmless fallback so these samplerCubes never alias unit 0);
        // the shader reads them when uUseIBL is 1 (HDRI) or 2 (sky light).
        const bool useIbl = m_ibl && m_ibl->valid() && m_iblEnabled;
        const bool useSky = !useIbl && skyLightActive();
        const EnvironmentIBL* ambientIbl = useIbl ? m_ibl : (useSky ? m_skyIbl : nullptr);
        if (ambientIbl) {
            ambientIbl->bindIrradiance(kIrradianceUnit);
            ambientIbl->bindPrefilter(kPrefilterUnit);
        } else {
            m_envRead->bindTexture(kIrradianceUnit);
            m_envRead->bindTexture(kPrefilterUnit);
        }
        s->setInt("uIrradiance", kIrradianceUnit);
        s->setInt("uPrefilter", kPrefilterUnit);
        s->setInt("uUseIBL", useIbl ? 1 : (useSky ? 2 : 0));
        s->setFloat("uIBLIntensity", useSky ? m_skyStrength : m_iblIntensity);
        s->setFloat("uPrefilterMaxLod",
                    ambientIbl ? static_cast<float>(ambientIbl->prefilterMipLevels() - 1) : 0.0f);

        // The baked light grid. Always bound, for the same reason as the probe
        // cube above.
        if (!m_gridFallback.isValid())
            m_gridFallback = Texture3D::create(1, 1, 1, std::vector<float>(4, 0.0f));
        const bool useGrid = lightGridEnabled();
#ifdef __EMSCRIPTEN__
        // One volume in the browser, the channels stacked along z (lit.frag).
        (useGrid ? *m_gridR : m_gridFallback).bind(kLightGridUnit);
        s->setInt("uLightGrid", kLightGridUnit);
#else
        (useGrid ? *m_gridR : m_gridFallback).bind(kLightGridUnit);
        (useGrid ? *m_gridG : m_gridFallback).bind(kLightGridUnit + 1);
        (useGrid ? *m_gridB : m_gridFallback).bind(kLightGridUnit + 2);
        // No reach (a grid handed over without one): the black fallback reads as
        // every probe buried, and the shader then interpolates them all as before.
        (useGrid && m_gridReach && m_gridReach->isValid() ? *m_gridReach : m_gridFallback)
            .bind(kLightGridReachUnit);
        s->setInt("uLightGridR", kLightGridUnit);
        s->setInt("uLightGridG", kLightGridUnit + 1);
        s->setInt("uLightGridB", kLightGridUnit + 2);
        s->setInt("uLightGridReach", kLightGridReachUnit);
#endif
        s->setInt("uUseLightGrid", useGrid ? 1 : 0);
        s->setVec3("uLightGridLo", m_gridLo);
        s->setVec3("uLightGridHi", m_gridHi);
        s->setFloat("uLightGridIntensity", m_gridIntensity);

        for (int i = 0; i < cascades; ++i) {
            s->setMat4(Indexed("uLightSpace", i), m_csm.lightMatrices()[i]);
            s->setFloat(Indexed("uCascadeSplits", i), m_csm.splitDistances()[i]);
        }

        // Screen-space reflections out of last frame's picture. Both samplers
        // always get their units, like the cubes above, so neither is ever
        // left pointing at unit 0; they are only read when uSsr is 1.
        const bool ssr = m_ssrColor && m_ssrDepth;
        s->setInt("uSsr", (ssr && m_ssrReflect) ? 1 : 0);
        s->setInt("uContactShadows", (ssr && m_ssrContact) ? 1 : 0);
        s->setFloat("uNoiseShift", m_noiseShift);
        s->setInt("uSsrColor", kSsrColorUnit);
        s->setInt("uSsrDepth", kSsrDepthUnit);
        if (ssr) {
            gpu.bindTexture(kSsrColorUnit, m_ssrColor);
            gpu.bindTexture(kSsrDepthUnit, m_ssrDepth);
            s->setMat4("uSsrPrevVP", m_ssrPrevVP);
            s->setVec2("uSsrNearFar", glm::vec2(m_ssrNear, m_ssrFar));
        }

        drawMesh(*r.mesh, r.doubleSided);
    };

    // Opaque queue first, then transparent surfaces back-to-front with alpha
    // blending and depth writes off (so they blend over the opaque scene and
    // each other without occluding). Reflective probe pass still excludes them.
    std::vector<const Renderable*> opaque, transparent;
    const bool elsewhere = skipReflective || clipPlane != kNoClip;   // probe or water
    for (const auto& r : m_queue) {
        if (skipReflective && r.reflective) continue;
        if (elsewhere && !r.inReflections) continue;
        // A plain viewport mode has nothing to blend: those modes are there to
        // show where the geometry IS, and a pane you can see through is a pane
        // you cannot point at. It is also what stops a blended surface from
        // coming back BLACK in them -- the transparent pass turns depth writes
        // off, so with one flat colour and no alpha to soften it, whichever of
        // the two faces happened to be drawn last won, and half the time that
        // is the one facing away from the light.
        const bool blended = m_shadingMode == 0 &&
                             (r.opacity < 0.999f || r.forceTransparent);
        (blended ? transparent : opaque).push_back(&r);
    }
    if (m_part != ScenePart::Transparent)
        for (const Renderable* r : opaque) drawOne(*r);
    if (m_part != ScenePart::Opaque && !transparent.empty()) {
        // Refraction needs the picture behind the glass, and the only moment it
        // exists is here: the opaque scene is finished and nothing transparent
        // has been drawn over it yet. Copied only when the frame has a
        // refracting surface -- every other frame, and every probe face and
        // water pass without one, pays a scan of a short list.
        // Only glass this pass can see: one glazed window anywhere in the scene
        // used to have every pass copy its picture, visible or not.
        bool refracts = false;
        for (const Renderable* r : transparent) {
            if (refracts) break;
            if (!r->material || r->material->get<int>("uGlass", 0) != 1) continue;
            const WorldAabb box = worldAabb(r->model, r->mesh->boundsMin(), r->mesh->boundsMax());
            refracts = aabbVisible(planes, box) && aabbVisible(clipOnly, box, 1) &&
                       !(m_occlusion && m_occlusion->occluded(box.lo, box.hi));
        }
        if (refracts) captureSceneCopy();
        else          m_sceneCopyW = 0;   // the shader falls back on its own
        // Sort by where the GEOMETRY is, not by where its model matrix says it
        // is. A mesh baked in world space -- a contrail, a city chunk, the road
        // ribbon -- is submitted with an identity matrix, so model[3] is the
        // origin for every one of them: they all got the same sort key, and
        // which one drew first was then decided by std::sort on equal keys and
        // by the order the frame's culling happened to leave them in. That order
        // changes as the camera moves, and a blended surface swapping places
        // with another between two frames is exactly the flicker you see on
        // glass facades and on the trail of the craft ahead.
        //
        // The bounds centre through the model matrix is right for both cases: it
        // is the object's own centre for a placed mesh, and the real world
        // position for a baked one.
        auto keyOf = [&](const Renderable* r) {
            const glm::vec3 c = 0.5f * (r->mesh->boundsMin() + r->mesh->boundsMax());
            const glm::vec3 d = glm::vec3(r->model * glm::vec4(c, 1.0f)) - eye;
            return glm::dot(d, d);
        };
        std::sort(transparent.begin(), transparent.end(),
            [&](const Renderable* a, const Renderable* b) {
                const float da = keyOf(a), db = keyOf(b);
                // Ties broken deterministically, so two surfaces at the same
                // distance cannot trade places from one frame to the next.
                if (da != db) return da > db;   // farthest first
                return a < b;
            });
        gpu.setBlendEnabled(true);
        gpu.setBlendFunc(rhi::BlendFactor::SrcAlpha, rhi::BlendFactor::OneMinusSrcAlpha);
        gpu.setDepthWrite(false);
        for (const Renderable* r : transparent) {
            // Glass with a copy behind it composites the background ITSELF and
            // comes out opaque, so it writes depth like an opaque surface would.
            // Without that, the far side of a glass sphere paints over the near
            // side: the sort orders objects, never the triangles inside one, and
            // with depth writes off whichever half happens to be drawn last is
            // the half you see. Every other transparent surface still relies on
            // the sort and must not write.
            const bool solidGlass = refracts && r->material &&
                                    r->material->get<int>("uGlass", 0) == 1;
            gpu.setDepthWrite(solidGlass);
            drawOne(*r);
        }
        gpu.setDepthWrite(true);
        gpu.setBlendEnabled(false);
    }

    gpu.setClipDistance(0, false);
}

void Renderer::end() {
    if (!m_camera) return;
    prepareShadows();
    renderScene(m_camera->viewMatrix(),
                m_camera->projectionMatrix(m_aspect),
                m_camera->position(), kNoClip);
    m_queue.clear();
}

} // namespace fitzel
