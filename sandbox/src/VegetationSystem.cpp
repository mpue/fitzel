#include "VegetationSystem.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <imgui.h>
#include <nlohmann/json.hpp>

#include <fitzel/world/Usd.hpp>
#include <fitzel/scene/Camera.hpp>
#include <fitzel/asset/Vfs.hpp>
#include <fitzel/render/OcclusionCuller.hpp>
#include <fitzel/rhi/Device.hpp>
#include <fitzel/world/Model.hpp>
#include <fitzel/world/Terrain.hpp>

#include "GrassTrace.hpp"
#include "MeshSimplify.hpp"
#include "Primitives.hpp"
#include "SandboxMath.hpp"
#include "UiStyle.hpp"
#include "UserDir.hpp"

using fitzel::InstancedMesh;
using fitzel::Shader;
using fitzel::Texture;
using fitzel::TerrainSettings;
using fitzel::terrainHeight;
using fitzel::terrainMoisture;
namespace rhi = fitzel::rhi;

// Instance layout shared by the procedural field and the painted layer: a 7-vertex
// blade strip (aBlade x,h01) + per-instance iPos3, iRot, iHeight, iPhase, iLush.
static const float kBlade[] = {
    -0.5f, 0.0f,  0.5f, 0.0f,  -0.45f, 0.33f,  0.45f, 0.33f,
    -0.30f, 0.66f, 0.30f, 0.66f,  0.0f, 1.0f };
static InstancedMesh makeBladeField() {
    return InstancedMesh::create(
        kBlade, sizeof(kBlade) / sizeof(float), 2 * sizeof(float), {{0, 2, 0}},
        7 * sizeof(float),
        {{1, 3, 0}, {2, 1, 3 * sizeof(float)}, {3, 1, 4 * sizeof(float)},
         {4, 1, 5 * sizeof(float)}, {5, 1, 6 * sizeof(float)}});
}

VegetationSystem::VegetationSystem(fitzel::TerrainStreamer& streamer,
                                   fitzel::Camera& camera)
    : m_streamer(streamer), m_camera(camera) {}

bool VegetationSystem::init() {
    // --- Grass: GPU-instanced blades placed on suitable terrain ---
    m_grass = Shader::fromFiles("assets/shaders/grass.vert", "assets/shaders/grass.frag");
    if (!m_grass.isValid()) { std::fprintf(stderr, "Failed to load grass shader\n"); return false; }
    m_paintedGrass = makeBladeField();
    // Base vertex array for the streamed procedural field: just the blade strip
    // (attrib 0). Each tile's instance buffer is pointed into attribs 1..5 at
    // draw time.
    {
        rhi::Device& gpu = rhi::device();
        m_grassBaseVBO = gpu.createBuffer(rhi::BufferKind::Vertex, rhi::BufferUsage::Static,
                                          sizeof(kBlade), kBlade);
        const rhi::VertexAttribute blade{0, m_grassBaseVBO, rhi::VertexFormat::Float2, 0,
                                         2 * sizeof(float), 0};
        rhi::VertexArrayDesc d;
        d.attributes     = &blade;
        d.attributeCount = 1;
        m_grassBaseVAO = gpu.createVertexArray(d);
    }
    // Tile the field ~48 m each way (radius 4 * 12 m tiles) -- a touch wider than
    // the old 46 m disc, but now streamed on a worker pool so the camera never
    // triggers a field-wide regen. The real generator is wired on the first
    // updateGrass; this call just starts the pool with a stable config.
    TiledScatter::Config gc;
    gc.tileSize = 12.0f; gc.radius = 4; gc.floatsPerInstance = 7;
    gc.maxUploadsPerFrame = 2; gc.workerThreads = 0; // auto pool size
    m_grassTiles.configure(gc, {});

    // --- Birds: a small flock of flapping billboards circling overhead ---
    m_bird = Shader::fromFiles("assets/shaders/bird.vert", "assets/shaders/bird.frag");
    if (!m_bird.isValid()) { std::fprintf(stderr, "Failed to load bird shader\n"); return false; }
    // Gull silhouette: small body + swept, bent wings. pos3, flap (flap rises
    // toward the tips so the wings flex when they beat). +Z forward.
    const float bm[] = {
            // body (diamond: nose, shoulders, tail)
             0.00f, 0.0f,  0.45f, 0.0f,  -0.12f, 0.0f, 0.05f, 0.0f,   0.12f, 0.0f, 0.05f, 0.0f,
            -0.12f, 0.0f,  0.05f, 0.0f,   0.00f, 0.0f,-0.55f, 0.0f,   0.12f, 0.0f, 0.05f, 0.0f,
            // left wing (inner + outer panel, trailing to the tail)
            -0.12f, 0.0f,  0.05f, 0.0f,  -0.55f, 0.05f,-0.05f, 0.4f,  0.00f, 0.0f,-0.55f, 0.0f,
            -0.55f, 0.05f,-0.05f, 0.4f,  -1.05f, 0.0f,-0.35f, 1.0f,   0.00f, 0.0f,-0.55f, 0.0f,
            // right wing
             0.12f, 0.0f,  0.05f, 0.0f,   0.00f, 0.0f,-0.55f, 0.0f,   0.55f, 0.05f,-0.05f, 0.4f,
             0.55f, 0.05f,-0.05f, 0.4f,   0.00f, 0.0f,-0.55f, 0.0f,   1.05f, 0.0f,-0.35f, 1.0f };
    // base: pos3 + flap ; instance: iPos3, iYaw, iPhase.
    m_birdField = InstancedMesh::create(
        bm, sizeof(bm) / sizeof(float), 4 * sizeof(float),
        {{0, 3, 0}, {1, 1, 3 * sizeof(float)}},
        5 * sizeof(float),
        {{2, 3, 0}, {3, 1, 3 * sizeof(float)}, {4, 1, 4 * sizeof(float)}});

    // --- Fireflies: additive glowing points that wander the grass at night --
    m_firefly = Shader::fromFiles("assets/shaders/firefly.vert",
                                  "assets/shaders/firefly.frag");
    if (!m_firefly.isValid()) { std::fprintf(stderr, "Failed to load firefly shader\n"); return false; }
    // Instance-only (quad corner comes from gl_VertexID): iPos3, iPhase.
    m_fireflyField = InstancedMesh::create(
        nullptr, 0, 0, {}, 4 * sizeof(float),
        {{0, 3, 0}, {1, 1, 3 * sizeof(float)}});
    // Home xz + blink phase per firefly; homes start "far" so they seed near the
    // camera on the first night frame.
    m_fireflies.assign(256, glm::vec3(1e9f, 1e9f, 0.0f));
    for (auto& f : m_fireflies) f.z = m_flyU(m_flyRng) * 6.2831f;
    return true;
}

void VegetationSystem::drawBirds(const glm::mat4& viewProj, const glm::mat4& viewProjRel,
                                 double time, const glm::vec3& camPos) {
    if (!birdsEnabled || m_birdCount <= 0) return;
    const float cx = camPos.x, cz = camPos.z;
    const float baseY = m_streamer.heightAt(cx, cz) + 95.0f; // fly higher
    std::vector<float> bi;
    bi.reserve(m_birdCount * 5);
    for (int i = 0; i < m_birdCount; ++i) {
        const float ph = static_cast<float>(i) * 2.39996f;
        const float R  = 50.0f + 45.0f * vhash2(static_cast<float>(i), 3.0f);
        const float sp = 0.12f + 0.10f * vhash2(static_cast<float>(i), 9.0f);
        const float hY = baseY + 30.0f * vhash2(static_cast<float>(i), 5.0f);
        const float ang = static_cast<float>(time) * sp + ph;
        const float bx = cx + std::cos(ang) * R;
        const float bz = cz + std::sin(ang) * R;
        const float by = hY + 3.0f * std::sin(ang * 0.7f + ph);
        bi.insert(bi.end(), {bx, by, bz, ang, ph});
    }
    rhi::Device& gpu = rhi::device();
    gpu.setCullEnabled(false);
    m_birdField.upload(bi);
    m_bird.bind();
    m_bird.setMat4("uViewProj", viewProj);
    m_bird.setMat4("uViewProjRel", viewProjRel);   // camrel.glsl
    m_bird.setVec3("uCamPos", camPos);
    m_bird.setFloat("uTime", static_cast<float>(time));
    m_bird.setFloat("uSize", m_birdSize);
    m_bird.setVec3("uColor", glm::vec3(0.02f, 0.02f, 0.03f));
    m_birdField.draw(rhi::Primitive::Triangles, 18);
    gpu.setCullEnabled(true);
}

void VegetationSystem::drawFireflies(const glm::mat4& viewProj, const glm::mat4& viewProjRel,
                                     double time, float night, const glm::vec3& camPos) {
    if (!fireflyEnabled || m_fireflyCount <= 0 || night <= 0.03f) return;
    const glm::vec2 camXZ(camPos.x, camPos.z);
    std::vector<float> fi;
    fi.reserve(m_fireflyCount * 4);
    for (int i = 0; i < m_fireflyCount; ++i) {
        glm::vec3& f = m_fireflies[i];
        glm::vec2 home(f.x, f.y);
        if (glm::length(home - camXZ) > m_fireflyRadius) {
            const float ang = m_flyU(m_flyRng) * 6.2831f;
            const float rad = std::sqrt(m_flyU(m_flyRng)) * m_fireflyRadius;
            home = camXZ + rad * glm::vec2(std::cos(ang), std::sin(ang));
            f.x = home.x; f.y = home.y;
        }
        const float ph = f.z;
        const float t  = static_cast<float>(time);
        const float wx = home.x + std::sin(t * 0.7f + ph) * 1.3f;
        const float wz = home.y + std::cos(t * 0.9f + ph * 1.7f) * 1.3f;
        const float hover = 0.5f + 0.5f * std::sin(t * 1.1f + ph * 2.3f);
        const float wy = m_streamer.heightAt(wx, wz) + 0.4f + hover * 0.9f;
        fi.insert(fi.end(), {wx, wy, wz, ph});
    }
    const glm::vec3 camRight = m_camera.right();
    const glm::vec3 camUp = glm::normalize(glm::cross(camRight, m_camera.front()));
    rhi::Device& gpu = rhi::device();
    gpu.setBlendEnabled(true);
    gpu.setBlendFunc(rhi::BlendFactor::One, rhi::BlendFactor::One); // additive glow
    gpu.setDepthWrite(false);
    gpu.setCullEnabled(false);
    m_fireflyField.upload(fi);
    m_firefly.bind();
    m_firefly.setMat4("uViewProj", viewProj);
    m_firefly.setMat4("uViewProjRel", viewProjRel);   // camrel.glsl
    m_firefly.setVec3("uCamPos", camPos);
    m_firefly.setVec3("uCamRight", camRight);
    m_firefly.setVec3("uCamUp", camUp);
    m_firefly.setFloat("uSize", m_fireflySize);
    m_firefly.setFloat("uTime", static_cast<float>(time));
    m_firefly.setFloat("uNight", night);
    m_firefly.setVec3("uColor", glm::vec3(0.7f, 1.0f, 0.35f));
    m_fireflyField.draw(rhi::Primitive::TriangleStrip, 4);
    gpu.setDepthWrite(true);
    gpu.setBlendEnabled(false);
    gpu.setCullEnabled(true);
}

void VegetationSystem::panelBirdsFireflies() {
    ui::sectionText("Birds");
    ImGui::Checkbox("Birds", &birdsEnabled);
    ImGui::SliderInt("Flock size", &m_birdCount, 0, 60);
    ImGui::SliderFloat("Bird size", &m_birdSize, 0.8f, 5.0f);

    ui::sectionText("Fireflies (night)");
    ImGui::Checkbox("Fireflies", &fireflyEnabled);
    ImGui::SliderInt("Count", &m_fireflyCount, 0, 256);
    ImGui::SliderFloat("Firefly size", &m_fireflySize, 0.03f, 0.25f, "%.2f");
}

// --- Grass ------------------------------------------------------------------

// Cheap stable hash of a road centerline, so the grass field only re-places when
// the road actually moved (not every frame the polyline is passed in).
static std::uint32_t wetHashOf(const std::vector<glm::vec3>& w) {
    std::uint32_t h = 2166136261u ^ static_cast<std::uint32_t>(w.size());
    auto mix = [&](float f) {
        std::uint32_t b;
        std::memcpy(&b, &f, sizeof(b));
        h = (h ^ b) * 16777619u;
    };
    for (const glm::vec3& d : w) { mix(d.x); mix(d.y); mix(d.z); }
    return h;
}

static std::uint32_t bareHashOf(const std::vector<grassfield::Bare>& w) {
    std::uint32_t h = 2166136261u ^ static_cast<std::uint32_t>(w.size());
    auto mix = [&](float f) {
        std::uint32_t b;
        std::memcpy(&b, &f, sizeof(b));
        h = (h ^ b) * 16777619u;
    };
    for (const grassfield::Bare& d : w) { mix(d.c.x); mix(d.c.y); mix(d.u.x); mix(d.u.y); mix(d.hu); mix(d.hv); }
    return h;
}

static std::uint32_t roadHashOf(const std::vector<glm::vec2>& r) {
    std::uint32_t h = 2166136261u ^ static_cast<std::uint32_t>(r.size());
    auto mix = [&](float f) {
        std::uint32_t b;
        std::memcpy(&b, &f, sizeof(b));
        h = (h ^ b) * 16777619u;
    };
    if (!r.empty()) {
        mix(r.front().x); mix(r.front().y);
        mix(r.back().x);  mix(r.back().y);
        const glm::vec2 m = r[r.size() / 2];
        mix(m.x); mix(m.y);
    }
    return h;
}

void VegetationSystem::stampGrass(glm::vec2 c, float radius, std::mt19937& rng,
                                  float brushDensity, float waterLevel, float snowLevel) {
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float area  = 3.14159265f * radius * radius;
    const int   tries = std::max(4, static_cast<int>(
                            area * 2.2f * brushDensity * grassDensity));
    const TerrainSettings& s = m_streamer.settings();
    for (int i = 0; i < tries; ++i) {
        const float ang = u(rng) * 6.2831853f;
        const float rad = std::sqrt(u(rng)) * radius; // uniform in disc
        const float wx  = c.x + std::cos(ang) * rad;
        const float wz  = c.y + std::sin(ang) * rad;
        const float h   = m_streamer.heightAt(wx, wz);
        if (h < waterLevel + 0.5f || h > snowLevel - 1.5f) continue;
        if (inDiscs(wet, wx, wz)) continue;
        const float e = 1.0f;
        const glm::vec3 n = glm::normalize(glm::vec3(
            m_streamer.heightAt(wx - e, wz) - m_streamer.heightAt(wx + e, wz),
            2.0f * e,
            m_streamer.heightAt(wx, wz - e) - m_streamer.heightAt(wx, wz + e)));
        if (n.y < 0.80f) continue; // too steep
        const float lush = glm::clamp(terrainMoisture(s, wx, wz), 0.0f, 1.0f);
        // Store a relative height (per-blade jitter only); the global "Blade
        // height" slider is applied live at draw via uHeightScale.
        const float bh   = glm::mix(0.8f, 1.15f, u(rng));
        paintedBlades.insert(paintedBlades.end(), {
            wx, h, wz,
            u(rng) * 6.2831853f,
            bh,
            u(rng) * 6.2831853f,
            glm::clamp(lush + (u(rng) - 0.5f) * 0.2f, 0.0f, 1.0f)});
    }
    paintedDirty = true;
}

void VegetationSystem::eraseGrass(glm::vec2 c, float radius) {
    const float r2 = radius * radius;
    const int   stride = 7;
    std::vector<float> kept;
    kept.reserve(paintedBlades.size());
    for (std::size_t i = 0; i + stride <= paintedBlades.size(); i += stride) {
        const float dx = paintedBlades[i]     - c.x;
        const float dz = paintedBlades[i + 2] - c.y;
        if (dx * dx + dz * dz <= r2) continue; // inside brush -> remove
        kept.insert(kept.end(), paintedBlades.begin() + i,
                                paintedBlades.begin() + i + stride);
    }
    if (kept.size() != paintedBlades.size()) {
        paintedBlades.swap(kept);
        paintedDirty = true;
    }
}

bool VegetationSystem::updateGrass(glm::vec2 camXZ, const std::vector<glm::vec2>& road,
                                   float roadClear, float waterLevel, float snowLevel) {
    if (!terrainPresent) return false; // nothing to grow on
    bool regenerated = false;

    // (Re)wire the tile generator whenever an input that changes placement moves
    // (sliders, water/snow line, terrain regen via grassDirty, or the road). Each
    // rebuild captures fresh copies so the workers never read live state, then
    // invalidates the resident tiles so the field re-streams with the new look.
    const std::uint32_t rh = roadHashOf(road);
    const auto ecoDiffers = [](const ecology::Params& a, const ecology::Params& b) { return a != b; };
    if (grassDirty || ecoDiffers(eco, m_gEco) || grassDryGrowth != m_gDry ||
        grassDensityNow() != m_gDensity || grassChaos != m_gChaos ||
        grassHeight != m_gHeight || grassRadiusNow() != m_gRadius ||
        waterLevel != m_gWater || snowLevel != m_gSnow ||
        roadClear != m_gRoadClear || rh != m_gRoadHash ||
        wetHashOf(wet) != m_gWetHash || bareHashOf(bare) != m_gBareHash) {
        const float water = waterLevel, snow = snowLevel, gh = grassHeight;
        const float gd = grassDensityNow(), gr = grassRadiusNow();
        const float gc = grassChaos, rc = roadClear;
        // The field, as one value. Kept as a member so the path tracer can ask
        // what the viewport is showing (see traceField) instead of a second
        // place assembling the same parameters and getting one of them wrong.
        m_field.terrain    = m_streamer.settings();
        m_field.waterLevel = water;
        m_field.snowLevel  = snow;
        m_field.height     = gh;
        m_field.density    = gd;
        m_field.chaos      = gc;
        m_field.road       = road;
        m_field.roadIndex  = roadIndex(road);
        m_field.roadClear  = rc;
        m_field.wet        = wet;
        m_field.bare       = bare;
        m_field.eco        = eco;
        m_gEco             = eco;
        m_field.dryGrowth  = grassDryGrowth;
        m_gDry             = grassDryGrowth;
        // The "Grass range" slider (m) maps to a tile radius over the 12 m grid.
        const int tileR = std::clamp(
            static_cast<int>(std::lround(gr / grassfield::Field::kTileSize)),
            1, 12);
        // Copied into the lambda, not captured by reference: the generator runs
        // on TiledScatter's workers, which outlive no particular frame.
        const grassfield::Field fieldCopy = m_field;
        m_grassTiles.configure(
            {grassfield::Field::kTileSize, tileR, 7, 2, 0},
            [fieldCopy](std::int32_t tx, std::int32_t tz, glm::vec2 origin,
                        float size, std::vector<float>& out) {
                grassfield::generateTile(tx, tz, origin, size, fieldCopy, out);
            });
        m_grassTiles.invalidate();
        m_gDensity = gd; m_gChaos = gc; m_gHeight = gh; m_gRadius = gr;
        m_gWater = water; m_gSnow = snow; m_gRoadClear = rc; m_gRoadHash = rh;
        m_gWetHash = wetHashOf(wet);
        m_gBareHash = bareHashOf(bare);
        grassDirty = false;
    }

    // The tint is a shader uniform, not a placement input: changing it moves no
    // blade, so it is not in the dirty test above and is refreshed here instead.
    m_field.tint = grassTint;

    if (grassOn()) m_grassTiles.update(camXZ);
    grassCount = m_grassTiles.instanceCount();

    // The old whole-field pass reported a regen (and its centre) so the caller
    // could regrow flowers to match. Streaming has no single regen event, so fire
    // the same signal on the same ~10 m camera drift the field used to rebuild on.
    if (glm::length(camXZ - m_grassCenter) > 10.0f) {
        m_grassCenter = camXZ;
        regenerated   = true;
    }

    if (paintedDirty) { // painted blades changed -> push to the GPU
        m_paintedGrass.upload(paintedBlades);
        paintedDirty = false;
    }
    return regenerated;
}

// --- Instance culling -------------------------------------------------------
// Why a tree needs this and a blade of grass does not.
//
// grass.vert rejects an off-screen blade in its first four lines, and that is
// enough there: a blade is seven vertices, so the shader that throws it away is
// most of what it would have cost anyway. A tree mesh is not seven vertices --
// the models people actually use run to hundreds of thousands each -- and a
// vertex shader that discards the tree still had to fetch and transform every
// one of them. The only way not to pay for a tree that is behind the camera is
// to not put it in the draw call.
//
// So each pass builds its own visible list. Per pass, not per frame: the water
// reflection looks the other way up and every shadow cascade looks from the sun,
// and a list culled against the camera would put holes in both.

// The six world-space frustum planes of a view-projection matrix (Gribb-Hartmann),
// normalized so a plane test yields a real distance.
static std::array<glm::vec4, 6> frustumPlanesOf(const glm::mat4& m) {
    std::array<glm::vec4, 6> p{};
    for (int i = 0; i < 3; ++i) {
        p[i * 2 + 0] = glm::vec4(m[0][3] + m[0][i], m[1][3] + m[1][i],
                                 m[2][3] + m[2][i], m[3][3] + m[3][i]);
        p[i * 2 + 1] = glm::vec4(m[0][3] - m[0][i], m[1][3] - m[1][i],
                                 m[2][3] - m[2][i], m[3][3] - m[3][i]);
    }
    for (glm::vec4& pl : p) {
        const float len = glm::length(glm::vec3(pl));
        if (len > 1e-6f) pl /= len;
    }
    return p;
}

// Is the sphere at least partly on the inside of the first `count` planes?
//
// `count` is 4 for a shadow cascade: the near and far planes of a light's box
// cut along the direction the light looks, and a caster standing in front of the
// slice -- outside it, but between it and the sun -- still throws its shadow
// into it. Culling on those two planes deletes exactly those shadows. Sideways
// is safe, which is where the saving is anyway.
static bool sphereVisible(const std::array<glm::vec4, 6>& planes, const glm::vec3& c,
                   float r, int count = 6) {
    for (int i = 0; i < count; ++i)
        if (glm::dot(glm::vec3(planes[i]), c) + planes[i].w < -r) return false;
    return true;
}

// Point the grass base vertex array's per-instance attributes (iPos3, iRot,
// iHeight, iPhase, iLush) at one streamed grass tile's instance buffer, the blade
// strip (attrib 0) staying on `blade`. Mirrors the blade instance layout
// makeBladeField() sets up, but re-pointed per tile at draw time.
static void bindGrassInstanceAttribs(rhi::VertexArrayHandle vao, rhi::BufferHandle blade,
                                     rhi::BufferHandle instVBO) {
    constexpr std::uint32_t is = 7 * sizeof(float);
    rhi::VertexAttribute a[6];
    a[0] = {0, blade, rhi::VertexFormat::Float2, 0, 2 * sizeof(float), 0};
    a[1] = {1, instVBO, rhi::VertexFormat::Float3, 0, is, 1};
    for (std::uint32_t loc = 2; loc <= 5; ++loc)
        a[loc] = {loc, instVBO, rhi::VertexFormat::Float,
                  static_cast<std::uint32_t>((3 + (loc - 2)) * sizeof(float)), is, 1};
    rhi::VertexArrayDesc d;
    d.attributes     = a;
    d.attributeCount = 6;
    rhi::device().setVertexArray(vao, d);
}

void VegetationSystem::drawGrass(const FrameContext& c) {
    if (!terrainPresent) return;
    const bool drawProc    = grassOn() && m_grassTiles.instanceCount() > 0;
    const bool drawPainted = m_paintedGrass.count() > 0;
    if (!drawProc && !drawPainted) return;
    rhi::Device& gpu = rhi::device();
    gpu.setCullEnabled(false);
    m_grass.bind();
    m_grass.setMat4("uViewProj", c.viewProj);
    m_grass.setMat4("uViewProjRel", c.viewProjRel);   // camrel.glsl
    m_grass.setVec3("uCamPos", c.camPos);
    wind::apply(m_grass, wind, 0.5f);   // a blade goes further than a trunk
    {
        const int n = static_cast<int>(std::min<std::size_t>(grassPushers.size(), 8));
        m_grass.setInt("uPushCount", n);
        static const char* const kPush[8] = {"uPush[0]", "uPush[1]", "uPush[2]", "uPush[3]",
                                             "uPush[4]", "uPush[5]", "uPush[6]", "uPush[7]"};
        for (int i = 0; i < n; ++i) m_grass.setVec4(kPush[i], grassPushers[i]);
    }
    m_grass.setVec3("uTint", grassTint);
    m_grass.setVec3("uViewPos", c.camPos);
    m_grass.setVec3("uOrthoFront", c.orthoFront);
    m_grass.setVec3("uLightDir", c.lightDir);
    m_grass.setVec3("uLightColor", c.lightColor);
    m_grass.setVec3("uAmbient", c.ambient);
    m_grass.setVec3("uFogColor", c.fogColor);
    m_grass.setVec3("uFogSunColor", c.fogSunColor);
    m_grass.setFloat("uFogDensity", c.fogDensity);
    m_grass.setFloat("uFogHeightFalloff", c.fogHeightFalloff);
    m_grass.setFloat("uFogHeight", c.fogHeight);
    applySunShadows(m_grass, c);   // receives the sun's shadow (sunshadow.glsl)
    // Procedural blades bake absolute height (scale 1); painted blades store a
    // relative height and take the live "Blade height" slider.
    if (drawProc) {
        // Fade the field out over the outermost ~1.5 tiles so streamed tiles grow
        // in from the horizon rather than popping in at full height.
        const float ringEnd = m_grassTiles.radius() * m_grassTiles.tileSize();
        m_grass.setFloat("uFadeEnd", ringEnd);
        m_grass.setFloat("uFadeStart", glm::max(0.0f, ringEnd - m_grassTiles.tileSize() * 1.5f));
        m_grass.setFloat("uHeightScale", 1.0f);
        gpu.bindVertexArray(m_grassBaseVAO);
        // Only the tiles this view can see. The ring is a disc round the camera,
        // so without this every blade behind it -- half the field and more --
        // went through the vertex shader for nothing. The box is the tile's
        // blade roots, grown by the tallest a blade stands and leans.
        const std::array<glm::vec4, 6> planes = frustumPlanesOf(c.viewProj);
        const float reach = 2.5f * std::max(grassHeight, 0.5f) + 1.0f;
        m_grassTiles.draw(
            [&](rhi::BufferHandle vbo, int count, glm::vec2, float) {
                bindGrassInstanceAttribs(m_grassBaseVAO, m_grassBaseVBO, vbo);
                gpu.draw(rhi::Primitive::TriangleStrip, 0, 7, count);
            },
            [&](const glm::vec3& lo, const glm::vec3& hi) {
                const glm::vec3 a = lo - glm::vec3(reach), b = hi + glm::vec3(reach);
                const glm::vec3 cen = 0.5f * (a + b), ext = 0.5f * (b - a);
                for (const glm::vec4& p : planes) {
                    const float r = ext.x * std::abs(p.x) + ext.y * std::abs(p.y) + ext.z * std::abs(p.z);
                    if (glm::dot(glm::vec3(p), cen) + p.w < -r) return false;
                }
                return !(occlusion && occlusion->occluded(a, b));
            });
        gpu.bindVertexArray({});
    }
    if (drawPainted) {
        m_grass.setFloat("uFadeStart", 1e9f); // painted layer: no distance fade
        m_grass.setFloat("uFadeEnd", 1e9f);
        m_grass.setFloat("uHeightScale", grassHeight);
        m_paintedGrass.draw(rhi::Primitive::TriangleStrip, 7);
    }
    gpu.setCullEnabled(true);
}

// --- Trees ------------------------------------------------------------------

VegetationSystem::~VegetationSystem() {
    rhi::Device& gpu = rhi::device();
    if (m_cullVBO)      gpu.destroy(m_cullVBO);
    if (m_grassBaseVBO) gpu.destroy(m_grassBaseVBO);
    if (m_grassBaseVAO) gpu.destroy(m_grassBaseVAO);
    for (TreeSpecies& sp : m_species) {
        for (TreeLOD& lod : sp.lods) {
            if (lod.vbo) gpu.destroy(lod.vbo);
            if (lod.ibo) gpu.destroy(lod.ibo);
            if (lod.vao) gpu.destroy(lod.vao);
        }
        if (sp.instVBO) gpu.destroy(sp.instVBO);
        if (sp.bbVAO)   gpu.destroy(sp.bbVAO);
        if (sp.farVBO)  gpu.destroy(sp.farVBO);
        if (sp.farVAO)  gpu.destroy(sp.farVAO);
        if (sp.impAlbedo) gpu.destroy(sp.impAlbedo);
        if (sp.impNormal) gpu.destroy(sp.impNormal);
        freeAutoLod(sp.mid);
        freeAutoLod(sp.shadow);
        freeAutoLod(sp.shadowFar);
    }
}

// The per-instance attributes (iPos3, iRot, iScale) of a species' instance
// buffer. Same 5-float layout for the mesh and the billboard vertex arrays.
static std::array<rhi::VertexAttribute, 3> treeInstanceAttribs(rhi::BufferHandle instVBO) {
    constexpr std::uint32_t is = 5 * sizeof(float);
    return {{{3, instVBO, rhi::VertexFormat::Float3, 0, is, 1},
             {4, instVBO, rhi::VertexFormat::Float, 3 * sizeof(float), is, 1},
             {5, instVBO, rhi::VertexFormat::Float, 4 * sizeof(float), is, 1}}};
}

namespace {
// The vertex input of one tree mesh level: its welded vertices (pos3 normal3 uv2,
// attributes 0-2) and index buffer, plus the given per-instance attributes.
// Whichever of 6-9 those leave unfed -- the felled trees' turn, stillness, turn
// a frame ago and burn (see bindFelled) -- read (0,0,0,1): no turn, all the
// wind, nothing burnt. Built in place and used at once: `desc` points into the
// object itself, so it is neither copied nor kept.
struct TreeMeshInput {
    rhi::VertexAttribute   attrs[10];
    rhi::ConstantAttribute unfed[4];
    rhi::VertexArrayDesc   desc;

    TreeMeshInput(rhi::BufferHandle vbo, rhi::BufferHandle ibo,
                  const rhi::VertexAttribute* inst, std::size_t instCount) {
        constexpr std::uint32_t ms = 8 * sizeof(float);
        std::size_t n = 0;
        attrs[n++] = {0, vbo, rhi::VertexFormat::Float3, 0, ms, 0};
        attrs[n++] = {1, vbo, rhi::VertexFormat::Float3, 3 * sizeof(float), ms, 0};
        attrs[n++] = {2, vbo, rhi::VertexFormat::Float2, 6 * sizeof(float), ms, 0};
        for (std::size_t i = 0; i < instCount && n < 10; ++i) attrs[n++] = inst[i];
        std::size_t c = 0;
        for (std::uint32_t loc = 6; loc <= 9; ++loc) {
            bool fed = false;
            for (std::size_t i = 0; i < instCount; ++i) fed |= inst[i].location == loc;
            if (!fed) unfed[c++] = {loc, glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)};
        }
        desc.attributes     = attrs;
        desc.attributeCount = n;
        desc.constants      = unfed;
        desc.constantCount  = c;
        desc.indexBuffer    = ibo;
    }
    // ...fed by a species' 5-float instances (its own list or a culled subset).
    TreeMeshInput(rhi::BufferHandle vbo, rhi::BufferHandle ibo, rhi::BufferHandle instVBO)
        : TreeMeshInput(vbo, ibo, treeInstanceAttribs(instVBO).data(), 3) {}

    TreeMeshInput(const TreeMeshInput&)            = delete;
    TreeMeshInput& operator=(const TreeMeshInput&) = delete;
};
} // namespace

// Re-point a tree mesh level's per-instance attributes (iPos3, iRot, iScale) at
// `instVBO` -- a species' buffer or the shared cull buffer. Done before the
// array is bound for a draw: binding it is what puts its 6-9 constants in force.
static void bindTreeInstanceAttribs(rhi::VertexArrayHandle vao, rhi::BufferHandle vbo,
                                    rhi::BufferHandle ibo, rhi::BufferHandle instVBO) {
    rhi::device().setVertexArray(vao, TreeMeshInput(vbo, ibo, instVBO).desc);
}

// A vertex array of a species' per-instance attributes alone: the billboard and
// impostor cards, whose corners come from gl_VertexID.
static rhi::VertexArrayHandle makeTreeInstanceArray(rhi::BufferHandle instVBO) {
    const std::array<rhi::VertexAttribute, 3> a = treeInstanceAttribs(instVBO);
    rhi::VertexArrayDesc d;
    d.attributes     = a.data();
    d.attributeCount = a.size();
    return rhi::device().createVertexArray(d);
}

// --- Trees out of the field: felled, burning ---------------------------------------
VegetationSystem::Felled* VegetationSystem::takeTree(glm::vec2 at) {
    // One already out (a burnt snag, one lying there): that one.
    Felled* loose = nullptr;
    float best = 1.0f;
    for (Felled& f : m_felled) {
        const float d = glm::length(glm::vec2(f.base.x, f.base.z) - at);
        if (d <= best) { best = d; loose = &f; }
    }
    if (loose) return loose;
    if (!(eco.enabled && treeEnabled && treeProcedural && terrainPresent)) return nullptr;
    std::vector<float> near;
    m_treeField.collect(at - glm::vec2(1.0f), at + glm::vec2(1.0f), near);
    std::size_t pick = near.size();
    best = 1.0f;
    for (std::size_t k = 0; k + TreeField::kStride <= near.size(); k += TreeField::kStride) {
        const float d = glm::length(glm::vec2(near[k], near[k + 2]) - at);
        if (d <= best) { best = d; pick = k; }
    }
    if (pick == near.size()) return nullptr;
    const float* t = &near[pick];
    // Out of the field: the trunk alone, its neighbours stand.
    treeClearings.push_back({t[0], t[2], 0.6f});
    if (m_felled.size() >= kMaxFelled) m_felled.erase(m_felled.begin());
    Felled f;
    f.species = static_cast<int>(t[5]);
    f.base    = {t[0], t[1], t[2]};
    f.yaw     = t[3];
    f.scale   = t[4];
    m_felled.push_back(f);
    return &m_felled.back();
}

bool VegetationSystem::fellTree(glm::vec2 at, glm::vec2 dir) {
    Felled* f = takeTree(at);
    if (!f) return false;
    if (f->state != Felled::Standing) return true;   // already down
    glm::vec2 d = dir;
    if (glm::dot(d, d) < 1e-6f) d = {std::sin(f->yaw), std::cos(f->yaw)};
    d = glm::normalize(d);
    // Up turned towards d: about up x d.
    f->axis  = glm::normalize(glm::vec3(d.y, 0.0f, -d.x));
    f->angle = f->prevAngle = 0.03f;
    f->vel   = 0.35f;   // the shove
    f->state = Felled::Falling;
    // Where the crown comes to rest: the first angle at which a point most of
    // the way up meets the ground ahead (downhill it goes past level, uphill it
    // stops short). A crown lies on its branches, not on the trunk's tip -- a
    // burnt one has none left and goes down further.
    const float reach = f->scale * 0.8f;
    const float lift  = 0.06f * f->scale * (1.0f - f->burn);
    const glm::vec2 foot(f->base.x, f->base.z);
    f->rest = 1.95f;
    for (int i = 1; i <= 64; ++i) {
        const float a   = 1.95f * static_cast<float>(i) / 64.0f;
        const glm::vec2 tip = foot + d * (std::sin(a) * reach);
        const float ty  = f->base.y + std::cos(a) * reach;
        if (ty <= m_streamer.heightAt(tip.x, tip.y) + lift) { f->rest = a; break; }
    }
    return true;
}

bool VegetationSystem::burnTree(glm::vec2 at, float seconds) {
    Felled* f = takeTree(at);
    if (!f) return false;
    if (f->burn <= 0.0f && f->burnRate <= 0.0f) f->burnRate = 1.0f / std::max(seconds, 0.5f);
    return true;
}

void VegetationSystem::updateFelled(float dt) {
    dt = std::clamp(dt, 0.0f, 0.05f);
    for (Felled& f : m_felled) {
        f.prevAngle = f.angle;
        if (f.burnRate > 0.0f) {
            f.burn = std::min(1.0f, f.burn + f.burnRate * dt);
            if (f.burn >= 1.0f) f.burnRate = 0.0f;
        }
        if (f.state != Felled::Falling) continue;
        // A pole tipping on its foot: a'' = 3g / 2L * sin a -- slow to start,
        // the last stretch all at once.
        const float L = std::max(f.scale, 1.0f);
        f.vel   += 1.5f * 9.81f / L * std::sin(f.angle) * dt;
        f.angle += f.vel * dt;
        if (f.angle >= f.rest) {
            f.angle = f.rest;
            if (f.vel > 0.6f) f.vel = -0.15f * f.vel;   // the crown bounces once
            else { f.vel = 0.0f; f.state = Felled::Lying; }
        }
    }
}

int VegetationSystem::bindFelled(int s, const glm::vec3& eye, float reach,
                                 rhi::VertexArrayHandle vao, rhi::BufferHandle vbo,
                                 rhi::BufferHandle ibo) {
    m_felledInst.clear();
    const auto quat = [](const glm::vec3& axis, float a, float* out) {
        const float h = 0.5f * a, sh = std::sin(h);
        out[0] = axis.x * sh; out[1] = axis.y * sh; out[2] = axis.z * sh; out[3] = std::cos(h);
    };
    for (const Felled& f : m_felled) {
        if (f.species != s) continue;
        if (glm::length(f.base - eye) > reach + f.scale) continue;
        float v[kFelledStride] = {f.base.x, f.base.y, f.base.z, f.yaw, f.scale};
        quat(f.axis, f.angle, v + 5);
        v[9] = (f.state == Felled::Lying) ? 1.0f : 0.0f;
        quat(f.axis, f.prevAngle, v + 10);
        v[14] = f.burn;
        m_felledInst.insert(m_felledInst.end(), v, v + kFelledStride);
    }
    const int count = static_cast<int>(m_felledInst.size() / kFelledStride);
    if (count == 0) return 0;
    rhi::Device& gpu = rhi::device();
    const std::size_t bytes = m_felledInst.size() * sizeof(float);
    if (!m_felledVBO)
        m_felledVBO = gpu.createBuffer(rhi::BufferKind::Vertex, rhi::BufferUsage::Stream, 0);
    gpu.bufferData(m_felledVBO, bytes, nullptr, rhi::BufferUsage::Stream);
    gpu.bufferData(m_felledVBO, bytes, m_felledInst.data(), rhi::BufferUsage::Stream);
    constexpr std::uint32_t is = kFelledStride * sizeof(float);
    const struct { std::uint32_t loc; rhi::VertexFormat format; std::uint32_t off; } attrs[] = {
        {3, rhi::VertexFormat::Float3, 0}, {4, rhi::VertexFormat::Float, 3},
        {5, rhi::VertexFormat::Float, 4},  {6, rhi::VertexFormat::Float4, 5},
        {7, rhi::VertexFormat::Float, 9},  {8, rhi::VertexFormat::Float4, 10},
        {9, rhi::VertexFormat::Float, 14}};
    rhi::VertexAttribute inst[7];
    for (std::size_t i = 0; i < 7; ++i)
        inst[i] = {attrs[i].loc, m_felledVBO, attrs[i].format,
                   static_cast<std::uint32_t>(attrs[i].off * sizeof(float)), is, 1};
    gpu.setVertexArray(vao, TreeMeshInput(vbo, ibo, inst, 7).desc);
    return count;
}

void VegetationSystem::unbindFelled(int s, rhi::VertexArrayHandle vao, rhi::BufferHandle vbo,
                                    rhi::BufferHandle ibo) const {
    // Back to the forest: no turn, all the wind, nothing burnt (what an unfed
    // attribute reads -- the constants TreeMeshInput gives 6-9).
    rhi::Device& gpu = rhi::device();
    gpu.setVertexArray(vao, TreeMeshInput(vbo, ibo, m_species[s].instVBO).desc);
    // The constants take effect when the array is bound: at once, if it is.
    if (gpu.boundVertexArray() == vao) gpu.bindVertexArray(vao);
}

void VegetationSystem::scanTreeAssets() {
    m_modelFiles.clear();
    m_texFiles.clear();
    m_modelPaths.clear();
    m_texPaths.clear();
    std::unordered_set<std::string> seenModel, seenTex; // dedupe by display name

    auto ext = [](const std::filesystem::path& p) {
        std::string e = p.extension().string();
        std::transform(e.begin(), e.end(), e.begin(),
                       [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        return e;
    };
    auto addModel = [&](const std::filesystem::path& p) {
        const std::string e = ext(p);
        if (e != ".glb" && e != ".gltf") return;
        const std::string name = p.filename().string();
        if (!seenModel.insert(name).second) return;
        m_modelFiles.push_back(name);
        m_modelPaths.push_back(p.generic_string());
    };
    // PNG for billboards (they need alpha); JPG as well, since a replacement
    // bark or leaf map for a species' material is as often one as the other.
    auto addTex = [&](const std::filesystem::path& p) {
        const std::string e = ext(p);
        if (e != ".png" && e != ".jpg" && e != ".jpeg") return;
        const std::string name = p.filename().string();
        if (!seenTex.insert(name).second) return;
        m_texFiles.push_back(name);
        m_texPaths.push_back(p.generic_string());
    };

    // Built-in content dirs (flat scan, as before). Through the VFS: a species
    // names its model and texture, and in an exported game those names have to
    // resolve against the archive.
    for (const std::string& f : fitzel::vfs::listFiles(m_modelDir, false))
        addModel(std::filesystem::path(f));
    for (const std::string& f : fitzel::vfs::listFiles(m_texDir, false))
        addTex(std::filesystem::path(f));
    // Project-local assets (recursive), so a model dropped into the open project
    // is selectable as a species. Names already in content are kept (not shadowed).
    if (!m_projectDir.empty())
        for (const std::string& f : fitzel::vfs::listFiles(m_projectDir, true)) {
            addModel(std::filesystem::path(f));
            addTex(std::filesystem::path(f));
        }

    // Sort display names, keeping the parallel path lists aligned.
    auto sortPair = [](std::vector<std::string>& names, std::vector<std::string>& paths) {
        std::vector<int> order(names.size());
        for (int i = 0; i < static_cast<int>(order.size()); ++i) order[i] = i;
        std::sort(order.begin(), order.end(),
                  [&](int a, int b) { return names[a] < names[b]; });
        std::vector<std::string> sn, sp;
        sn.reserve(order.size()); sp.reserve(order.size());
        for (int i : order) { sn.push_back(names[i]); sp.push_back(paths[i]); }
        names.swap(sn);
        paths.swap(sp);
    };
    sortPair(m_modelFiles, m_modelPaths);
    sortPair(m_texFiles, m_texPaths);
}

std::string VegetationSystem::modelPath(const std::string& file) const {
    for (int i = 0; i < static_cast<int>(m_modelFiles.size()); ++i)
        if (m_modelFiles[i] == file) return m_modelPaths[i];
    return m_modelDir + "/" + file;
}

std::string VegetationSystem::texPath(const std::string& file) const {
    for (int i = 0; i < static_cast<int>(m_texFiles.size()); ++i)
        if (m_texFiles[i] == file) return m_texPaths[i];
    return m_texDir + "/" + file;
}

void VegetationSystem::refreshTreeAssets(const std::string& projectDir) {
    m_projectDir = projectDir;
    scanTreeAssets();
    // Re-resolve what each species already references: a name that used to fall
    // back to content may now live in the project (or the other way round).
    for (int s = 0; s < static_cast<int>(m_species.size()); ++s) {
        TreeSpecies& sp = m_species[s];
        for (TreeLOD& lod : sp.lods)
            if (!lod.model.empty()) loadTreeMesh(modelPath(lod.model), sp, lod);
        if (!sp.billboard.empty()) setBillboard(s, sp.billboard);
    }
}

namespace {
// One tree vertex as a hashable key: the eight floats exactly as they will be
// uploaded, compared bit for bit. See loadTreeMesh.
struct VertexKey {
    float v[8];
    bool operator==(const VertexKey& o) const {
        return std::memcmp(v, o.v, sizeof v) == 0;
    }
};
struct VertexKeyHash {
    std::size_t operator()(const VertexKey& k) const noexcept {
        std::size_t h = 1469598103934665603ull; // FNV-1a over the bit pattern
        std::uint32_t bits[8];
        std::memcpy(bits, k.v, sizeof bits);
        for (std::uint32_t b : bits) { h ^= b; h *= 1099511628211ull; }
        return h;
    }
};
} // namespace

bool VegetationSystem::loadTreeMesh(const std::string& path, TreeSpecies& sp, TreeLOD& lod) {
    rhi::Device& gpu = rhi::device();
    lod.prims.clear();
    if (lod.vbo) { gpu.destroy(lod.vbo); lod.vbo = {}; }
    if (lod.ibo) { gpu.destroy(lod.ibo); lod.ibo = {}; }
    if (lod.vao) { gpu.destroy(lod.vao); lod.vao = {}; }

    // Instanced mesh geometry normalized to unit height (instance scale = size),
    // split into per-material draw groups (combined layout: pos3 normal3 uv2).
    fitzel::ModelData md = fitzel::isUsdPath(path) ? fitzel::loadUsd(path) : fitzel::loadGltf(path);
    if (md.empty() || md.height() < 0.01f) {
        std::fprintf(stderr, "Tree model failed to load: %s\n", path.c_str());
        return false;
    }
    std::vector<float>         verts;
    std::vector<std::uint32_t> indices;
    // Vertex -> its slot in `verts`, so the second triangle to use a corner
    // reuses it instead of appending it again. Keyed on the eight floats' exact
    // bits: two corners that a modelling tool wrote as the same numbers ARE the
    // same corner, and two that differ in the last bit have different normals or
    // UVs and must stay apart -- welding those would visibly seam the leaves.
    std::unordered_map<VertexKey, std::uint32_t, VertexKeyHash> unique;
    const float scale = 1.0f / md.height();
    // The trunk goes on the origin. A model exported where it stood in its
    // artist's scene (tree2.glb sits nine of its own heights off its origin)
    // would otherwise be drawn that far from where the tree was planted --
    // in the river -- and the wind, which bends a tree by the distance from
    // its trunk axis, would fling the whole crown about. The foot of the
    // trunk is the centre of what lies within the lowest few percent.
    float baseX = 0.0f, baseZ = 0.0f;
    {
        const float cut = md.minY + 0.04f * md.height();
        double sx = 0.0, sz = 0.0;
        long long n = 0;
        float bx0 = 1e30f, bx1 = -1e30f, bz0 = 1e30f, bz1 = -1e30f;
        for (const fitzel::ModelPrimitive& p : md.primitives)
            for (std::size_t i = 0; i + 7 < p.vertices.size(); i += 8) {
                const float x = p.vertices[i], y = p.vertices[i + 1], z = p.vertices[i + 2];
                bx0 = std::min(bx0, x); bx1 = std::max(bx1, x);
                bz0 = std::min(bz0, z); bz1 = std::max(bz1, z);
                if (y <= cut) { sx += x; sz += z; ++n; }
            }
        baseX = n > 0 ? static_cast<float>(sx / n) : 0.5f * (bx0 + bx1);
        baseZ = n > 0 ? static_cast<float>(sz / n) : 0.5f * (bz0 + bz1);
    }
    // ...and the sphere that holds the normalized mesh, for the instance culling.
    float boundR2 = 0.0f;
    for (fitzel::ModelPrimitive& p : md.primitives) {
        TreeLOD::Prim tp;
        tp.first  = static_cast<int>(indices.size());
        tp.count  = p.vertexCount();
        tp.cutout = tp.modelCutout = p.alphaCutout;
        tp.baseColor = glm::pow(glm::clamp(glm::vec3(p.baseColor[0], p.baseColor[1],
                                                     p.baseColor[2]), 0.0f, 1.0f),
                                glm::vec3(1.0f / 2.2f));   // glTF factors are linear
        tp.name   = p.materialName;
        tp.hasTex = !p.texPixels.empty();
        if (tp.hasTex)
            tp.tex = Texture::fromPixels(p.texPixels.data(), p.texWidth, p.texHeight, 4);
        // The bark's relief. Every tree in content ships one and until now it
        // was decoded and thrown away.
        tp.hasNrm = !p.normalPixels.empty();
        if (tp.hasNrm)
            tp.nrm = Texture::fromPixels(p.normalPixels.data(), p.normalWidth, p.normalHeight, 4);
        tp.nrmScale = p.normalScale;
        for (std::size_t i = 0; i + 7 < p.vertices.size(); i += 8) {
            VertexKey key{};
            key.v[0] = (p.vertices[i + 0] - baseX) * scale;
            key.v[1] = (p.vertices[i + 1] - md.minY) * scale;
            key.v[2] = (p.vertices[i + 2] - baseZ) * scale;
            for (int k = 3; k < 8; ++k) key.v[k] = p.vertices[i + k];
            const auto it = unique.find(key);
            if (it != unique.end()) { indices.push_back(it->second); continue; }
            const std::uint32_t slot =
                static_cast<std::uint32_t>(verts.size() / 8);
            unique.emplace(key, slot);
            indices.push_back(slot);
            // Around the mesh's mid-height, which is where the instance sphere
            // is centred.
            const float dy = key.v[1] - 0.5f;
            boundR2 = std::max(boundR2,
                               key.v[0] * key.v[0] + dy * dy + key.v[2] * key.v[2]);
            verts.insert(verts.end(), key.v, key.v + 8);
        }
        lod.prims.push_back(std::move(tp));
    }
    lod.boundR = std::max(0.5f, std::sqrt(boundR2));
    lod.vbo = gpu.createBuffer(rhi::BufferKind::Vertex, rhi::BufferUsage::Static,
                               verts.size() * sizeof(float), verts.data());
    // The index buffer belongs to the vertex array, so it is given here and
    // never again -- binding the array at draw time brings it along.
    lod.ibo = gpu.createBuffer(rhi::BufferKind::Index, rhi::BufferUsage::Static,
                               indices.size() * sizeof(std::uint32_t), indices.data());
    lod.vao = gpu.createVertexArray(TreeMeshInput(lod.vbo, lod.ibo, sp.instVBO).desc);
    lod.cpuVerts = std::move(verts);
    lod.cpuIdx   = std::move(indices);
    applyPartMats(sp, lod);
    sp.autoDirty = true;   // the generated levels derive from this
    sp.impDirty  = true;   // ...and so does the impostor
    return true;
}

VegetationSystem::PartMat* VegetationSystem::findPartMat(TreeSpecies& sp,
                                                         const std::string& model,
                                                         int prim, bool make) {
    for (PartMat& m : sp.partMats)
        if (m.prim == prim && m.model == model) return &m;
    if (!make) return nullptr;
    PartMat m;
    m.model = model;
    m.prim  = prim;
    sp.partMats.push_back(m);
    return &sp.partMats.back();
}

std::shared_ptr<Texture> VegetationSystem::partTexture(const std::string& file) {
    for (const auto& [name, tex] : m_partTexCache)
        if (name == file) return tex;
    // Not flipped: glTF textures are decoded top row first, and a replacement
    // has to meet the mesh's UVs the way the map it replaces did.
    auto tex = std::make_shared<Texture>(Texture::fromFile(texPath(file), false));
    if (!tex->isValid())
        std::fprintf(stderr, "Tree texture failed to load: %s\n", file.c_str());
    m_partTexCache.emplace_back(file, tex);
    return tex;
}

void VegetationSystem::applyPartMats(TreeSpecies& sp, TreeLOD& lod) {
    for (int i = 0; i < static_cast<int>(lod.prims.size()); ++i) {
        TreeLOD::Prim& tp = lod.prims[i];
        const PartMat* m = findPartMat(sp, lod.model, i, false);
        tp.tint   = m ? m->tint * m->brightness : glm::vec3(1.0f);
        tp.cutoff = m ? m->cutoff : 0.5f;
        const bool cut = (m && m->cutout >= 0) ? (m->cutout == 1) : tp.modelCutout;
        // The generated levels prune leaf cards and collapse bark, so which of
        // the two a part is decides how they are built.
        if (cut != tp.cutout) { tp.cutout = cut; sp.autoDirty = true; }
        const std::string want = m ? m->texture : std::string{};
        if (want != tp.swapName) {
            tp.swapName = want;
            tp.swapTex  = want.empty() ? nullptr : partTexture(want);
        }
        tp.nrmStrength = m ? m->normalStrength : 1.0f;
        const std::string wantN = m ? m->normal : std::string{};
        if (wantN != tp.nrmSwapName) {
            tp.nrmSwapName = wantN;
            tp.nrmSwapTex  = wantN.empty() ? nullptr : partTexture(wantN);
        }
    }
}

void VegetationSystem::freeAutoLod(AutoLod& a) {
    rhi::Device& gpu = rhi::device();
    if (a.vbo) gpu.destroy(a.vbo);
    if (a.ibo) gpu.destroy(a.ibo);
    if (a.vao) gpu.destroy(a.vao);
    a = AutoLod{};
}

void VegetationSystem::buildAutoLods(TreeSpecies& sp) {
    sp.autoDirty = false;
    freeAutoLod(sp.mid);
    freeAutoLod(sp.shadow);
    freeAutoLod(sp.shadowFar);
    if (sp.lods.empty()) return;
    const TreeLOD& src = sp.lods.back();
    if (src.cpuVerts.empty() || src.cpuIdx.empty()) return;
    const std::size_t nV = src.cpuVerts.size() / 8;

    // One level: solid prims collapsed to `barkRatio` of their triangles, leaf
    // prims thinned to `leafKeep` of their cards (grown to keep the area).
    const auto make = [&](AutoLod& out, float barkRatio, float leafKeep,
                          std::uint32_t seed) {
        std::vector<float>         v = src.cpuVerts;   // pruning moves leaf corners
        std::vector<std::uint32_t> ix;
        for (int p = 0; p < static_cast<int>(src.prims.size()); ++p) {
            const TreeLOD::Prim& pr = src.prims[p];
            std::vector<std::uint32_t> sub(src.cpuIdx.begin() + pr.first,
                                           src.cpuIdx.begin() + pr.first + pr.count);
            if (pr.cutout) {
                meshsimplify::pruneCards(v, 8, sub, leafKeep, seed + p * 7919u);
            } else {
                const std::size_t target = std::max<std::size_t>(
                    12, static_cast<std::size_t>(sub.size() / 3 * barkRatio));
                sub = meshsimplify::simplify(src.cpuVerts.data(), 8, nV, sub.data(),
                                             sub.size(), target);
            }
            if (sub.empty()) continue;
            AutoLod::Range r;
            r.first  = static_cast<int>(ix.size());
            r.count  = static_cast<int>(sub.size());
            r.prim   = p;
            r.cutout = pr.cutout;
            out.ranges.push_back(r);
            out.tris += static_cast<long long>(sub.size() / 3);
            ix.insert(ix.end(), sub.begin(), sub.end());
        }
        if (ix.empty()) return;
        rhi::Device& gpu = rhi::device();
        out.vbo = gpu.createBuffer(rhi::BufferKind::Vertex, rhi::BufferUsage::Static,
                                   v.size() * sizeof(float), v.data());
        out.ibo = gpu.createBuffer(rhi::BufferKind::Index, rhi::BufferUsage::Static,
                                   ix.size() * sizeof(std::uint32_t), ix.data());
        out.vao = gpu.createVertexArray(TreeMeshInput(out.vbo, out.ibo, sp.instVBO).desc);
    };
    const auto t0 = std::chrono::steady_clock::now();
    make(sp.mid,    0.16f, 0.5f,  0x5eedu);
    make(sp.shadow, 0.05f, 0.25f, 0xbeefu);
    // The far cascades' texels are decimetres wide: a tenth of the cards,
    // grown to cast the same shade, is the same grey there at a third of the
    // cost -- and those two cascades drew two thirds of every tree shadow.
    make(sp.shadowFar, 0.03f, 0.10f, 0xfa11u);
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - t0).count();
    long long srcTris = static_cast<long long>(src.cpuIdx.size() / 3);
    std::fprintf(stderr, "tree LODs %s: %lld -> mid %lld, shadow %lld tris (%.0f ms)\n",
                 sp.name.c_str(), srcTris, sp.mid.tris, sp.shadow.tris, ms);
}

int VegetationSystem::addSpecies() {
    TreeSpecies sp;
    sp.name = "Tree " + std::to_string(m_species.size() + 1);
    rhi::Device& gpu = rhi::device();
    sp.instVBO = gpu.createBuffer(rhi::BufferKind::Vertex, rhi::BufferUsage::Dynamic, 0);
    // Billboard LOD vertex array (camera-facing quad; corner from gl_VertexID)
    // reusing the species' instance buffer.
    sp.bbVAO = makeTreeInstanceArray(sp.instVBO);
    // The impostor pass's own instances: the whole forest field, not the near
    // set the meshes draw.
    sp.farVBO = gpu.createBuffer(rhi::BufferKind::Vertex, rhi::BufferUsage::Dynamic, 0);
    sp.farVAO = makeTreeInstanceArray(sp.farVBO);
    // Default LOD0 = first available model, so a fresh species is visible at once.
    TreeLOD lod;
    lod.dist = 45.0f;
    if (!m_modelFiles.empty()) {
        lod.model = m_modelFiles.front();
        loadTreeMesh(modelPath(lod.model), sp, lod);
    }
    sp.lods.push_back(std::move(lod));
    // Default billboard: the classic tree impostor if present, else the first PNG.
    std::string bb;
    for (const std::string& f : m_texFiles)
        if (f == "billboard_tree_bled.png") { bb = f; break; }
    if (bb.empty() && !m_texFiles.empty()) bb = m_texFiles.front();
    if (!bb.empty()) {
        sp.billboard = bb;
        sp.bbTex = Texture::fromFile(texPath(bb));
        if (sp.bbTex.height() > 0)
            sp.bbAspect = static_cast<float>(sp.bbTex.width()) / sp.bbTex.height();
    }
    m_species.push_back(std::move(sp));
    treeCenter = glm::vec2(1e9f); // new species appears on the next regrow
    return static_cast<int>(m_species.size()) - 1;
}

void VegetationSystem::removeSpecies(int s) {
    if (s < 0 || s >= static_cast<int>(m_species.size())) return;
    TreeSpecies& sp = m_species[s];
    rhi::Device& gpu = rhi::device();
    for (TreeLOD& lod : sp.lods) {
        if (lod.vbo) gpu.destroy(lod.vbo);
        if (lod.ibo) gpu.destroy(lod.ibo);
        if (lod.vao) gpu.destroy(lod.vao);
    }
    if (sp.instVBO) gpu.destroy(sp.instVBO);
    if (sp.bbVAO)   gpu.destroy(sp.bbVAO);
    if (sp.farVBO)  gpu.destroy(sp.farVBO);
    if (sp.farVAO)  gpu.destroy(sp.farVAO);
    if (sp.impAlbedo) gpu.destroy(sp.impAlbedo);
    if (sp.impNormal) gpu.destroy(sp.impNormal);
    freeAutoLod(sp.mid);
    freeAutoLod(sp.shadow);
    freeAutoLod(sp.shadowFar);
    m_species.erase(m_species.begin() + s);
    // Fix up painted trees: drop those on the removed species, shift higher ids.
    std::vector<float> kept;
    kept.reserve(paintedTrees.size());
    for (std::size_t t = 0; t + 6 <= paintedTrees.size(); t += 6) {
        int idx = static_cast<int>(std::lround(paintedTrees[t + 5]));
        if (idx == s) continue;
        kept.insert(kept.end(), paintedTrees.begin() + t, paintedTrees.begin() + t + 6);
        if (idx > s) kept[kept.size() - 1] = static_cast<float>(idx - 1);
    }
    paintedTrees.swap(kept);
    paintSpecies = glm::clamp(paintSpecies, 0,
                              std::max(0, static_cast<int>(m_species.size()) - 1));
    treeCenter = glm::vec2(1e9f);
    rebuildTreeBuffers();
}

void VegetationSystem::addLOD(int s) {
    if (s < 0 || s >= static_cast<int>(m_species.size())) return;
    TreeSpecies& sp = m_species[s];
    TreeLOD lod;
    lod.dist = sp.lods.empty() ? 45.0f : sp.lods.back().dist + 25.0f;
    lod.model = sp.lods.empty() ? (m_modelFiles.empty() ? std::string{} : m_modelFiles.front())
                                : sp.lods.back().model;
    if (!lod.model.empty()) loadTreeMesh(modelPath(lod.model), sp, lod);
    sp.lods.push_back(std::move(lod));
}

void VegetationSystem::removeLOD(int s, int lod) {
    if (s < 0 || s >= static_cast<int>(m_species.size())) return;
    TreeSpecies& sp = m_species[s];
    if (lod < 0 || lod >= static_cast<int>(sp.lods.size())) return;
    TreeLOD& L = sp.lods[lod];
    rhi::Device& gpu = rhi::device();
    if (L.vbo) gpu.destroy(L.vbo);
    if (L.ibo) gpu.destroy(L.ibo);
    if (L.vao) gpu.destroy(L.vao);
    sp.lods.erase(sp.lods.begin() + lod);
    sp.autoDirty = true;   // the coarsest level may have changed
}

void VegetationSystem::setLODModel(int s, int lod, const std::string& file) {
    if (s < 0 || s >= static_cast<int>(m_species.size())) return;
    TreeSpecies& sp = m_species[s];
    if (lod < 0 || lod >= static_cast<int>(sp.lods.size())) return;
    sp.lods[lod].model = file;
    loadTreeMesh(modelPath(file), sp, sp.lods[lod]);
}

int VegetationSystem::adoptTreeModel(const std::string& file, const std::string& name,
                                     float height) {
    scanTreeAssets();   // the file may be new since the project was opened
    for (int s = 0; s < static_cast<int>(m_species.size()); ++s) {
        TreeSpecies& sp = m_species[static_cast<std::size_t>(s)];
        if (!sp.lods.empty() && sp.lods.front().model == file) {
            setLODModel(s, 0, file);        // reloads; the levels and impostor follow
            return s;
        }
    }
    const int s = addSpecies();
    TreeSpecies& sp = m_species[static_cast<std::size_t>(s)];
    sp.name = name;
    sp.size = std::max(height, 0.5f);
    // The stock billboard is a picture of some other tree; the impostors are
    // baked from this one's own mesh.
    sp.bbEnabled = false;
    setLODModel(s, 0, file);
    treeCenter = glm::vec2(1e9f);
    return s;
}

void VegetationSystem::setBillboard(int s, const std::string& file) {
    if (s < 0 || s >= static_cast<int>(m_species.size())) return;
    TreeSpecies& sp = m_species[s];
    sp.billboard = file;
    sp.bbTex = Texture::fromFile(texPath(file));
    if (sp.bbTex.height() > 0)
        sp.bbAspect = static_cast<float>(sp.bbTex.width()) / sp.bbTex.height();
}

bool VegetationSystem::initTrees(const std::string& modelDir, const std::string& texDir) {
    // Shaders are shared by every species (bound once, uniforms per draw).
    m_tree      = Shader::fromFiles("assets/shaders/tree.vert", "assets/shaders/tree.frag");
    m_treeDepth = Shader::fromFiles("assets/shaders/treedepth.vert",
                                    "assets/shaders/treedepth.frag");
    if (!m_tree.isValid() || !m_treeDepth.isValid()) {
        std::fprintf(stderr, "Failed to load tree shaders\n"); return false;
    }
    m_billboard = Shader::fromFiles("assets/shaders/billboard.vert",
                                    "assets/shaders/billboard.frag");
    if (!m_billboard.isValid()) {
        std::fprintf(stderr, "Failed to load billboard shader\n"); return false;
    }
    // Optional: a failed impostor shader costs the distant forest, not the trees.
    m_impostor     = Shader::fromFiles("assets/shaders/impostor.vert",
                                       "assets/shaders/impostor.frag");
    m_impostorBake = Shader::fromFiles("assets/shaders/impostorbake.vert",
                                       "assets/shaders/impostorbake.frag");
    if (!m_impostor.isValid() || !m_impostorBake.isValid())
        std::fprintf(stderr, "Failed to load impostor shaders\n");
    m_treeMotion = Shader::fromFiles("assets/shaders/treemotion.vert",
                                     "assets/shaders/treemotion.frag");
    m_impostorShadow = Shader::fromFiles("assets/shaders/impostorshadow.vert",
                                         "assets/shaders/impostorshadow.frag");
    m_modelDir = modelDir;
    m_texDir   = texDir;
    scanTreeAssets();
    // One default species so a fresh scene reproduces the previous single-tree
    // look (tree1.glb + the classic billboard). Scenes with a saved `trees`
    // block replace this via deserializeTrees().
    addSpecies();
    return true;
}

void VegetationSystem::rebuildTreeBuffers() {
    rhi::Device& gpu = rhi::device();
    m_treeInst.clear();
    treeCount = 0;
    for (int i = 0; i < static_cast<int>(m_species.size()); ++i) {
        TreeSpecies& sp = m_species[i];
        sp.inst.resize(sp.proceduralFloats); // keep the procedural prefix, drop old painted
        if (treePainted)
            for (std::size_t t = 0; t + 6 <= paintedTrees.size(); t += 6) {
                if (static_cast<int>(std::lround(paintedTrees[t + 5])) != i) continue;
                sp.inst.insert(sp.inst.end(), paintedTrees.begin() + t,
                                              paintedTrees.begin() + t + 5); // drop speciesIdx
            }
        gpu.bufferData(sp.instVBO, sp.inst.size() * sizeof(float), sp.inst.data(),
                       rhi::BufferUsage::Dynamic);
        sp.count = static_cast<int>(sp.inst.size() / 5);
        treeCount += sp.count;
        m_treeInst.insert(m_treeInst.end(), sp.inst.begin(), sp.inst.end());
    }
}

void VegetationSystem::gatherTrees(glm::vec2 c, float radius,
                                   std::vector<std::vector<float>>& per) const {
    per.assign(m_species.size(), {});
    if (!treeEnabled || !terrainPresent) return;
    const float r2 = radius * radius;
    auto near = [&](const float* t) {
        const float dx = t[0] - c.x, dz = t[2] - c.y;
        return radius <= 0.0f || dx * dx + dz * dz <= r2;
    };
    if (eco.enabled) {
        // The field holds every procedural tree to the forest's edge; the
        // painted ones ride along beside it, as they do into the impostors.
        if (treeProcedural) m_treeField.gather(c, radius, per);
        if (treePainted)
            for (std::size_t t = 0; t + 6 <= paintedTrees.size(); t += 6) {
                const int s = static_cast<int>(std::lround(paintedTrees[t + 5]));
                if (s < 0 || s >= static_cast<int>(per.size())) continue;
                if (!near(&paintedTrees[t])) continue;
                per[static_cast<std::size_t>(s)].insert(
                    per[static_cast<std::size_t>(s)].end(),
                    paintedTrees.begin() + static_cast<std::ptrdiff_t>(t),
                    paintedTrees.begin() + static_cast<std::ptrdiff_t>(t) + 5);
            }
    } else {
        // Without the ecology the species' own lists are the whole forest
        // (procedural prefix + painted), exactly what drawTrees draws.
        for (std::size_t s = 0; s < m_species.size(); ++s) {
            const std::vector<float>& in = m_species[s].inst;
            for (std::size_t t = 0; t + 5 <= in.size(); t += 5)
                if (near(&in[t])) per[s].insert(per[s].end(), in.begin() + static_cast<std::ptrdiff_t>(t),
                                                in.begin() + static_cast<std::ptrdiff_t>(t) + 5);
        }
    }
    for (std::size_t s = 0; s < m_species.size(); ++s)
        if (!m_species[s].enabled || m_species[s].lods.empty()) per[s].clear();
}

// Stable per-cell seed from a lattice cell's integer coords. Same cell -> same
// seed -> same tree, so regrowing the forest never reshuffles what's on screen.
static std::uint32_t treeCellHash(int gx, int gz) {
    std::uint32_t h = static_cast<std::uint32_t>(gx) * 73856093u ^
                      static_cast<std::uint32_t>(gz) * 19349663u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return h ? h : 1u;
}

std::shared_ptr<const LineIndex> VegetationSystem::roadIndex(const std::vector<glm::vec2>& road) {
    if (!m_roadIndex || road != m_indexedRoad) {
        m_indexedRoad = road;
        m_roadIndex   = std::make_shared<const LineIndex>(road);
    }
    return m_roadIndex;
}

void VegetationSystem::regenTrees(glm::vec2 cc, const std::vector<glm::vec2>& road,
                                  float roadWidth, float waterLevel, float snowLevel) {
    for (TreeSpecies& sp : m_species) sp.inst.clear();
    // Enabled, mesh-bearing species and their cumulative distribution weights.
    std::vector<int> active;
    float totalDensity = 0.0f;
    for (int i = 0; i < static_cast<int>(m_species.size()); ++i) {
        const TreeSpecies& sp = m_species[i];
        if (!sp.enabled || sp.lods.empty() || sp.density <= 0.0f) continue;
        active.push_back(i);
        totalDensity += sp.density;
    }
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float spacing = 7.0f;
    // Skip the whole procedural scatter when the generated source is off -- the
    // procedural prefix stays empty and only the painted trees remain.
    if (treeProcedural && !active.empty() && totalDensity > 0.0f) {
        // World-aligned lattice: sample points sit at fixed world coords
        // (gx*spacing) and every random decision in a cell is seeded from its
        // integer coords -- so a cell always drops the SAME tree, regardless of
        // when or from where the forest regrows. Drifting the camera then only
        // adds/removes rim cells; the trees already on screen never move. (The old
        // code sampled a cc-relative grid with a running RNG, so every 25 m the
        // whole forest jumped to new positions.)
        const int gx0 = static_cast<int>(std::floor((cc.x - m_treeRadius) / spacing));
        const int gx1 = static_cast<int>(std::ceil ((cc.x + m_treeRadius) / spacing));
        const int gz0 = static_cast<int>(std::floor((cc.y - m_treeRadius) / spacing));
        const int gz1 = static_cast<int>(std::ceil ((cc.y + m_treeRadius) / spacing));
        const float roadClear = roadWidth * 0.5f + 3.0f; // keep trees clear
        const float R2 = m_treeRadius * m_treeRadius;
        const std::shared_ptr<const LineIndex> roads = roadIndex(road);
        for (int gz = gz0; gz <= gz1; ++gz) {
            for (int gx = gx0; gx <= gx1; ++gx) {
                const float wx = gx * spacing, wz = gz * spacing;
                const float dx = wx - cc.x, dz = wz - cc.y;
                if (dx * dx + dz * dz > R2) continue;
                if (roads->distanceSq(wx, wz, roadClear) < roadClear * roadClear) continue;
                if (inDiscs(wet, wx, wz)) continue;
                const float h = m_streamer.heightAt(wx, wz);
                if (h < waterLevel + 0.8f || h > snowLevel - 2.0f) continue;
                const float e = 1.5f;
                const glm::vec3 n = glm::normalize(glm::vec3(
                    m_streamer.heightAt(wx - e, wz) - m_streamer.heightAt(wx + e, wz),
                    2.0f * e,
                    m_streamer.heightAt(wx, wz - e) - m_streamer.heightAt(wx, wz + e)));
                if (n.y < 0.86f) continue;
                // Forests cluster in moist regions; dry biomes stay open. Overall
                // placement scales with the summed species density.
                const float moist  = terrainMoisture(m_streamer.settings(), wx, wz);
                const float forest = 0.5f + 0.35f * std::sin(wx * 0.03f)
                                          + 0.35f * std::cos(wz * 0.026f + 1.3f);
                const float prob = glm::clamp(forest, 0.0f, 1.0f)
                                 * glm::smoothstep(0.35f, 0.75f, moist)
                                 * 0.6f * totalDensity;
                std::mt19937 crng(treeCellHash(gx, gz)); // stable per-cell randomness
                if (u(crng) > prob) continue;
                // Pick a species weighted by its density.
                float r = u(crng) * totalDensity;
                int pick = active.back();
                for (int idx : active) { r -= m_species[idx].density;
                                         if (r <= 0.0f) { pick = idx; break; } }
                TreeSpecies& sp = m_species[pick];
                const float tx = wx + (u(crng) - 0.5f) * spacing;
                const float tz = wz + (u(crng) - 0.5f) * spacing;
                sp.inst.insert(sp.inst.end(), {
                    tx, m_streamer.heightAt(tx, tz) - 0.3f, tz,
                    u(crng) * 6.2831f,
                    glm::mix(sp.size * 0.75f, sp.size * 1.3f, u(crng))});
            }
        }
    }
    for (TreeSpecies& sp : m_species) sp.proceduralFloats = sp.inst.size();
    rebuildTreeBuffers();  // append the painted trees per species and upload
    treeCenter = cc;
}

void VegetationSystem::updateTrees(glm::vec2 camXZ, const std::vector<glm::vec2>& road,
                                   float roadWidth, float waterLevel, float snowLevel) {
    if (!terrainPresent) return; // nothing to plant on
    if (!eco.enabled) {
        if (treeEnabled && glm::length(camXZ - treeCenter) > 25.0f)
            regenTrees(camXZ, road, roadWidth, waterLevel, snowLevel);
        return;
    }
    if (!treeEnabled) return;

    // --- The forest field ------------------------------------------------------
    // Everything the placement reads, as one value: a change anywhere in it
    // regrows the field (TreeField::configure is a no-op when nothing moved).
    TreeField::Inputs in;
    in.terrain    = m_streamer.settings();
    in.eco        = eco;
    in.waterLevel = waterLevel;
    in.snowLevel  = snowLevel;
    in.road       = road;
    in.roadIndex  = roadIndex(road);
    in.roadClear  = roadWidth * 0.5f + 3.0f;
    in.wet        = wet;
    in.wet.insert(in.wet.end(), treeClearings.begin(), treeClearings.end());
    for (const TreeSpecies& sp : m_species) {
        TreeField::Species s;
        s.density = (treeProcedural && sp.enabled && !sp.lods.empty()) ? sp.density : 0.0f;
        s.size    = sp.size;
        s.shrub   = sp.size < 4.0f;    // a bush, by what it is rather than a flag
        in.species.push_back(s);
    }
    m_treeField.radius = forestRadius;
    m_treeField.configure(in);
    // treeCenter reset to "far away" is how the host says the ground itself
    // changed (a sculpt, a road re-graded) -- which no input above records.
    if (treeCenter.x > 1e8f) {
        m_treeField.invalidate();
        treeCenter = camXZ;
    }
    const bool fieldChanged = m_treeField.update(camXZ);

    // The mesh set: the field's trees near enough to be meshes, plus every
    // painted one (rebuildTreeBuffers appends those). Regathered when the field
    // changed or the eye has walked far enough to bring new ones into range.
    if (fieldChanged || glm::length(camXZ - m_nearCenter) > 8.0f) {
        std::vector<std::vector<float>> near(m_species.size());
        m_treeField.gather(camXZ, impostorStart + 20.0f, near);
        for (std::size_t s = 0; s < m_species.size(); ++s) {
            m_species[s].inst = std::move(near[s]);
            m_species[s].proceduralFloats = m_species[s].inst.size();
        }
        rebuildTreeBuffers();
        m_nearCenter = camXZ;
    }
    // The impostors: the whole field, and the painted trees with it (a brush
    // stroke changes their count, which is all this needs to notice).
    if (fieldChanged || paintedTrees.size() != m_farPainted || treePainted != m_farPaintedOn)
        uploadFar();
}

void VegetationSystem::uploadFar() {
    rhi::Device& gpu = rhi::device();
    m_farPainted   = paintedTrees.size();
    m_farPaintedOn = treePainted;
    std::vector<std::vector<float>> all(m_species.size());
    m_treeField.gather(glm::vec2(0.0f), -1.0f, all);
    for (std::size_t s = 0; s < m_species.size(); ++s) {
        TreeSpecies& sp = m_species[s];
        std::vector<float>& v = all[s];
        if (treePainted)
            for (std::size_t t = 0; t + 6 <= paintedTrees.size(); t += 6)
                if (static_cast<std::size_t>(std::lround(paintedTrees[t + 5])) == s)
                    v.insert(v.end(), paintedTrees.begin() + t, paintedTrees.begin() + t + 5);
        gpu.bufferData(sp.farVBO, v.size() * sizeof(float), v.data(),
                       rhi::BufferUsage::Dynamic);
        sp.farCount = static_cast<int>(v.size() / 5);
    }
}

void VegetationSystem::stampTree(glm::vec2 c, float radius, std::mt19937& rng,
                                 float waterLevel, float snowLevel) {
    if (m_species.empty()) return;
    const int s = glm::clamp(paintSpecies, 0, static_cast<int>(m_species.size()) - 1);
    const TreeSpecies& sp = m_species[s];
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float area  = 3.14159265f * radius * radius;
    const int   tries = std::max(1, static_cast<int>(area * 0.02f * treeBrushDensity));
    const float minSp2 = treeMinSpacing * treeMinSpacing;
    for (int i = 0; i < tries; ++i) {
        const float ang = u(rng) * 6.2831853f;
        const float rad = std::sqrt(u(rng)) * radius; // uniform in disc
        const float wx  = c.x + std::cos(ang) * rad;
        const float wz  = c.y + std::sin(ang) * rad;
        const float h   = m_streamer.heightAt(wx, wz);
        if (h < waterLevel + 0.8f || h > snowLevel - 2.0f) continue;
        const float e = 1.5f;
        const glm::vec3 n = glm::normalize(glm::vec3(
            m_streamer.heightAt(wx - e, wz) - m_streamer.heightAt(wx + e, wz),
            2.0f * e,
            m_streamer.heightAt(wx, wz - e) - m_streamer.heightAt(wx, wz + e)));
        if (n.y < 0.86f) continue; // too steep for a trunk
        bool tooClose = false;
        for (std::size_t t = 0; t + 6 <= paintedTrees.size(); t += 6) {
            const float dx = wx - paintedTrees[t], dz = wz - paintedTrees[t + 2];
            if (dx * dx + dz * dz < minSp2) { tooClose = true; break; }
        }
        if (tooClose) continue;
        const float sc = glm::mix(sp.size * 0.8f, sp.size * 1.25f, u(rng));
        paintedTrees.insert(paintedTrees.end(), {
            wx, m_streamer.heightAt(wx, wz) - 0.3f, wz, u(rng) * 6.2831853f, sc,
            static_cast<float>(s)});
    }
    rebuildTreeBuffers();
}

void VegetationSystem::eraseTree(glm::vec2 c, float radius) {
    const float r2 = radius * radius;
    std::vector<float> kept;
    kept.reserve(paintedTrees.size());
    for (std::size_t i = 0; i + 6 <= paintedTrees.size(); i += 6) {
        const float dx = paintedTrees[i] - c.x, dz = paintedTrees[i + 2] - c.y;
        if (dx * dx + dz * dz <= r2) continue; // inside brush -> remove
        kept.insert(kept.end(), paintedTrees.begin() + i, paintedTrees.begin() + i + 6);
    }
    if (kept.size() != paintedTrees.size()) {
        paintedTrees.swap(kept);
        rebuildTreeBuffers();
    }
}

int VegetationSystem::cullInstances(const TreeSpecies& sp, float boundR,
                                    const glm::mat4& viewProj, int planeCount,
                                    const glm::vec3& eye, bool planar, float lodMin,
                                    float lodMax) {
    const std::array<glm::vec4, 6> planes = frustumPlanesOf(viewProj);
    m_visInst.clear();
    m_visInst.reserve(sp.inst.size());
    for (std::size_t i = 0; i + 5 <= sp.inst.size(); i += 5) {
        const float scale = sp.inst[i + 4];
        // The LOD band, decided here as well as in the vertex shader. The shader
        // still has to do it (a band edge must not depend on who asked), but a
        // tree rejected there has already been fetched and transformed -- which
        // for a mesh of this size is the entire cost. Rejecting it here is what
        // makes a LOD chain worth having. Measured from the eye, not across the
        // ground: seen from a plane 200 m up, the tree straight below is as far
        // off as one 200 m away on foot, and needs no more detail than that.
        const float dy = planar ? 0.0f : sp.inst[i + 1] - eye.y;
        const float d  = glm::length(glm::vec3(sp.inst[i] - eye.x, dy, sp.inst[i + 2] - eye.z));
        if (d < lodMin || d > lodMax) continue;
        const glm::vec3 centre(sp.inst[i], sp.inst[i + 1] + 0.5f * scale,
                               sp.inst[i + 2]);
        // A margin on top of the mesh's own radius: the crown sways in the wind,
        // and a tree that pops out at the edge of the screen is a worse bug than
        // the handful of instances this keeps.
        const float r = boundR * scale + 0.5f;
        if (!sphereVisible(planes, centre, r, planeCount)) continue;
        // Behind a hill or a house. Six planes: a cascade asks with four, and a
        // tree nobody can see still throws its shadow.
        if (occlusion && planeCount == 6 &&
            occlusion->occluded(centre - glm::vec3(r), centre + glm::vec3(r)))
            continue;
        m_visInst.insert(m_visInst.end(), sp.inst.begin() + i,
                                          sp.inst.begin() + i + 5);
    }
    const int count = static_cast<int>(m_visInst.size() / 5);
    m_drawnInstances += count;
    if (count == 0) return 0;
    rhi::Device& gpu = rhi::device();
    if (!m_cullVBO)
        m_cullVBO = gpu.createBuffer(rhi::BufferKind::Vertex, rhi::BufferUsage::Stream, 0);
    const std::size_t bytes = m_visInst.size() * sizeof(float);
    // Orphan first: the buffer was read by the pass before this one, and
    // overwriting it without saying so makes the driver wait for that draw.
    gpu.bufferData(m_cullVBO, bytes, nullptr, rhi::BufferUsage::Stream);
    gpu.bufferData(m_cullVBO, bytes, m_visInst.data(), rhi::BufferUsage::Stream);
    return count;
}

void VegetationSystem::drawTreeShadow(const glm::mat4& lightSpace, double time,
                                      float weather, glm::vec2 camXZ,
                                      float maxDist, float minDist, bool coarse,
                                      rhi::CullMode cascadeCull) {
    if (!terrainPresent || !treeEnabled || treeCount == 0) return;
    const float shadowDistance = maxDist > 0.0f ? maxDist : 1e9f;
    // Backfaces are dropped here even though the lit pass keeps them. A leaf
    // card is two quads' worth of fragments and only the near one decides the
    // depth the sun sees; the far one writes the same shadow a hair later and is
    // discarded by the depth test anyway. With an alpha-cutout shader that costs
    // a texture fetch and a discard per fragment -- which is the pass, not a
    // detail of it. Trunks are closed, so nothing that was solid becomes hollow.
    // Saved and put back: this runs INSIDE the renderer's cascade loop, between
    // that pass's own draws, and whatever it leaves set is what the rest of the
    // cascades -- and the lit pass after them -- are drawn with. Leaving ours
    // set would change how the terrain self-shadows -- an acne bug two files
    // away from anything about trees.
    // (The pass's own state comes in as `cascadeCull` -- see
    // Renderer::cascadeCullFace -- rather than read back, which on OpenGL is a
    // glGet that waits for everything queued so far under the driver's threaded
    // optimisation.)
    rhi::Device& gpu = rhi::device();
    gpu.setCullEnabled(true);
    gpu.setCullFace(rhi::CullMode::Back);
    m_treeDepth.bind();
    m_treeDepth.setMat4("uLightSpace", lightSpace);
    wind::apply(m_treeDepth, wind, 1.0f);   // the same air as the lit pass
    m_treeDepth.setFloat("uTreeHeight", 1.0f); // meshes normalized to unit height
    m_treeDepth.setInt("uTex", 0);
    // Shadows use LOD0 -- but only the instances THIS cascade can see, and only
    // those within treeShadowDistance of the camera. A cascade is a slice of the
    // view, and drawing the whole forest into each of them was the same trees
    // five times over: it is the single most expensive thing a dense forest did.
    for (TreeSpecies& sp : m_species) {
        if (!sp.enabled || sp.count == 0 || sp.lods.empty()) continue;
        if (sp.autoDirty) buildAutoLods(sp);
        // The COARSEST level, not the finest. A shadow is a silhouette: the leaf
        // a lower LOD dropped is worth a texel of the map at best, and this pass
        // draws more tree geometry than the visible frame does -- so it draws the
        // generated shadow level (a twentieth of the bark, a quarter of the
        // leaf cards, grown to cast the same shade) when there is one.
        const TreeLOD& lod = sp.lods.back();
        // Four planes, not six: a tree standing between the sun and the slice is
        // outside the box and still casts into it (see sphereVisible).
        const int vis = cullInstances(sp, lod.boundR, lightSpace, 4,
                                      glm::vec3(camXZ.x, 0.0f, camXZ.y), true, minDist,
                                      shadowDistance);
        if (vis == 0) continue;
        m_shadowInst += vis;
        const AutoLod& level = (coarse && sp.shadowFar.valid()) ? sp.shadowFar : sp.shadow;
        if (level.valid()) {
            bindTreeInstanceAttribs(level.vao, level.vbo, level.ibo, m_cullVBO);
            gpu.bindVertexArray(level.vao);
            for (const AutoLod::Range& r : level.ranges) {
                const TreeLOD::Prim& tp = lod.prims[r.prim];
                tp.bindTex();
                m_treeDepth.setInt("uAlphaCutout", r.cutout ? 1 : 0);
                m_treeDepth.setFloat("uAlphaCutoff", tp.cutoff);
                gpu.drawIndexed(rhi::Primitive::Triangles, r.count, rhi::IndexType::U32,
                                static_cast<std::size_t>(r.first) * sizeof(std::uint32_t), vis);
                m_shadowTris += static_cast<long long>(r.count / 3) * vis;
            }
            continue;
        }
        bindTreeInstanceAttribs(lod.vao, lod.vbo, lod.ibo, m_cullVBO);
        gpu.bindVertexArray(lod.vao);
        for (const TreeLOD::Prim& tp : lod.prims) {
            tp.bindTex();
            m_treeDepth.setInt("uAlphaCutout", tp.cutout ? 1 : 0);
            m_treeDepth.setFloat("uAlphaCutoff", tp.cutoff);
            gpu.drawIndexed(rhi::Primitive::Triangles, tp.count, rhi::IndexType::U32,
                            static_cast<std::size_t>(tp.first) * sizeof(std::uint32_t), vis);
            m_shadowTris += static_cast<long long>(tp.count / 3) * vis;
        }
    }
    // The felled ones: the shadow level as above, turned as they fall.
    for (int s = 0; s < static_cast<int>(m_species.size()) && !m_felled.empty(); ++s) {
        TreeSpecies& sp = m_species[s];
        if (!sp.enabled || sp.lods.empty()) continue;
        const TreeLOD& lod = sp.lods.back();
        const AutoLod& level = (coarse && sp.shadowFar.valid()) ? sp.shadowFar : sp.shadow;
        const rhi::VertexArrayHandle vao = level.valid() ? level.vao : lod.vao;
        const rhi::BufferHandle      vbo = level.valid() ? level.vbo : lod.vbo;
        const rhi::BufferHandle      ibo = level.valid() ? level.ibo : lod.ibo;
        gpu.bindVertexArray(vao);
        const int vis = bindFelled(s, glm::vec3(camXZ.x, 0.0f, camXZ.y),
                                   std::min(shadowDistance, impostorStart + 20.0f), vao, vbo, ibo);
        if (vis > 0) {
            const auto draw = [&](const TreeLOD::Prim& tp, int first, int count, bool cutout) {
                tp.bindTex();
                m_treeDepth.setInt("uAlphaCutout", cutout ? 1 : 0);
                m_treeDepth.setFloat("uAlphaCutoff", tp.cutoff);
                gpu.drawIndexed(rhi::Primitive::Triangles, count, rhi::IndexType::U32,
                                static_cast<std::size_t>(first) * sizeof(std::uint32_t), vis);
            };
            if (level.valid())
                for (const AutoLod::Range& r : level.ranges) draw(lod.prims[r.prim], r.first, r.count, r.cutout);
            else
                for (const TreeLOD::Prim& tp : lod.prims) draw(tp, tp.first, tp.count, tp.cutout);
        }
        unbindFelled(s, vao, vbo, ibo);
    }
    // Past the meshes, the impostors' shadows (TreeImpostor.cpp).
    if (impostorShadowDist > 0.0f && eco.enabled && m_impostorShadow.isValid())
        drawImpostorShadows(lightSpace, camXZ,
                            std::min(shadowDistance, impostorStart + 20.0f));
    gpu.bindVertexArray({});
    gpu.setCullFace(cascadeCull);
}

void VegetationSystem::drawTrees(const FrameContext& c) {
    if (!terrainPresent || !treeEnabled || treeCount == 0) return;
    rhi::Device& gpu = rhi::device();
    gpu.setCullEnabled(false);
    m_tree.bind();
    m_tree.setMat4("uViewProj", c.viewProj);
    m_tree.setMat4("uViewProjRel", c.viewProjRel);   // camrel.glsl
    m_tree.setVec3("uCamPos", c.camPos);
    wind::apply(m_tree, wind, 1.0f);
    m_tree.setFloat("uTreeHeight", 1.0f);
    m_tree.setVec3("uCamPos", c.camPos);
    m_tree.setVec3("uViewPos", c.camPos);
    m_tree.setVec3("uOrthoFront", c.orthoFront);
    m_tree.setVec3("uLightDir", c.lightDir);
    m_tree.setVec3("uLightColor", c.lightColor);
    m_tree.setVec3("uAmbient", c.ambient);
    m_tree.setVec3("uFogColor", c.fogColor);
    m_tree.setVec3("uFogSunColor", c.fogSunColor);
    m_tree.setFloat("uFogDensity", c.fogDensity);
    m_tree.setFloat("uFogHeightFalloff", c.fogHeightFalloff);
    m_tree.setFloat("uFogHeight", c.fogHeight);
    applySunShadows(m_tree, c);   // receives the sun's shadow (sunshadow.glsl)
    m_tree.setFloat("uBrightness", treeBrightness);
    m_tree.setFloat("uContrast", treeContrast);
    m_tree.setFloat("uHue", glm::radians(treeHue));
    m_tree.setInt("uTex", 0);
    m_tree.setInt("uNormalTex", 1);
    // One material group's uniforms, set on every draw: the program is shared by
    // every species, and a value left over from the last part is someone else's.
    const auto setTreePart = [&](const TreeLOD::Prim& tp, bool cutout) {
        tp.bindTex();
        // Relief on the wood only. A leaf card's normal is bent out of the crown
        // (that is what shades the crown as one volume); a leaf map on top of it
        // would put the confetti back.
        const bool relief = !cutout && tp.relief();
        if (relief) tp.bindNormal(1);
        m_tree.setInt("uHasNormal", relief ? 1 : 0);
        m_tree.setFloat("uNormalStrength", relief ? tp.reliefStrength() : 0.0f);
        m_tree.setInt("uAlphaCutout", cutout ? 1 : 0);
        m_tree.setFloat("uAlphaCutoff", tp.cutoff);
        m_tree.setInt("uHasTex", tp.textured() ? 1 : 0);
        m_tree.setVec3("uBaseColor", tp.baseColor);
        m_tree.setVec3("uTint", tp.tint);
    };
    for (TreeSpecies& sp : m_species) {
        if (!sp.enabled || sp.count == 0) continue;
        if (sp.autoDirty) buildAutoLods(sp);
        const int nl = static_cast<int>(sp.lods.size());
        // Past the one authored level, the generated one: an author who gave a
        // single mesh gets it up close and a sixth of it beyond its distance,
        // which is where the silhouette is all that is left to see.
        const bool useMid = (nl == 1) && sp.mid.valid();
        // With the forest field the meshes hand over to the impostors (the
        // same trees -- see drawImpostors), dissolving across the last 15 m.
        const bool imp = eco.enabled && m_impostor.isValid() && sp.impAlbedo.valid();
        const float farEnd = imp ? impostorStart : (sp.bbEnabled ? sp.bbStart : 1e9f);
        m_tree.setFloat("uHandover", impostorStart);
        m_tree.setFloat("uHandoverWidth", imp ? 15.0f : 0.0f);
        for (int k = 0; k < nl; ++k) {
            const TreeLOD& lod = sp.lods[k];
            const float lo = (k == 0) ? 0.0f : sp.lods[k - 1].dist;
            // The last mesh LOD runs out to the billboard start (or the far plane
            // when the species has no billboard).
            float hi = (k + 1 == nl) ? farEnd : lod.dist;
            if (useMid) hi = std::min(lod.dist, farEnd);
            hi = std::max(hi, lo);
            m_tree.setFloat("uLodMin", lo);
            m_tree.setFloat("uLodNear", hi);
            // Only the trees this view can see, and only the ones this LOD is
            // responsible for. Per pass, because the water reflection asks with
            // a different matrix (see cullInstances).
            const int vis = cullInstances(sp, lod.boundR, c.viewProj, 6,
                                          c.camPos, false, lo, hi);
            if (vis == 0) continue;
            bindTreeInstanceAttribs(lod.vao, lod.vbo, lod.ibo, m_cullVBO);
            gpu.bindVertexArray(lod.vao);
            for (const TreeLOD::Prim& tp : lod.prims) {
                setTreePart(tp, tp.cutout);
                gpu.drawIndexed(rhi::Primitive::Triangles, tp.count, rhi::IndexType::U32,
                                static_cast<std::size_t>(tp.first) * sizeof(std::uint32_t),
                                vis);
            }
        }
        if (useMid) {
            const TreeLOD& src = sp.lods.back();
            const float lo = std::min(src.dist, farEnd);
            if (farEnd > lo) {
                m_tree.setFloat("uLodMin", lo);
                m_tree.setFloat("uLodNear", farEnd);
                const int vis = cullInstances(sp, src.boundR, c.viewProj, 6,
                                              c.camPos, false, lo, farEnd);
                if (vis > 0) {
                    bindTreeInstanceAttribs(sp.mid.vao, sp.mid.vbo, sp.mid.ibo, m_cullVBO);
                    gpu.bindVertexArray(sp.mid.vao);
                    for (const AutoLod::Range& r : sp.mid.ranges) {
                        const TreeLOD::Prim& tp = src.prims[r.prim];
                        setTreePart(tp, r.cutout);
                        gpu.drawIndexed(rhi::Primitive::Triangles, r.count, rhi::IndexType::U32,
                                        static_cast<std::size_t>(r.first) * sizeof(std::uint32_t),
                                        vis);
                    }
                }
            }
        }
    }
    // The felled ones, in their finest mesh wherever they lie: no LOD bands, no
    // handover (they are no longer in the field the impostors show).
    m_tree.setFloat("uLodMin", 0.0f);
    m_tree.setFloat("uLodNear", 1e9f);
    m_tree.setFloat("uHandoverWidth", 0.0f);
    for (int s = 0; s < static_cast<int>(m_species.size()) && !m_felled.empty(); ++s) {
        const TreeSpecies& sp = m_species[s];
        if (!sp.enabled || sp.lods.empty()) continue;
        const TreeLOD& lod = sp.lods[0];
        gpu.bindVertexArray(lod.vao);
        const int vis = bindFelled(s, c.camPos, impostorStart + 20.0f, lod.vao, lod.vbo, lod.ibo);
        if (vis > 0)
            for (const TreeLOD::Prim& tp : lod.prims) {
                setTreePart(tp, tp.cutout);
                gpu.drawIndexed(rhi::Primitive::Triangles, tp.count, rhi::IndexType::U32,
                                static_cast<std::size_t>(tp.first) * sizeof(std::uint32_t),
                                vis);
            }
        unbindFelled(s, lod.vao, lod.vbo, lod.ibo);
    }
    gpu.bindVertexArray({});
    gpu.setCullEnabled(true);
}

void VegetationSystem::drawTreeMotion(const fitzel::RelCamera& draw, const fitzel::RelCamera& cur,
                                      const fitzel::RelCamera& prev) {
    const glm::vec3& camPos = draw.eye;
    // The plain matrix, for the culling alone (it needs no digits it has lost).
    const glm::mat4 viewProj = draw.viewProj * glm::translate(glm::mat4(1.0f), -camPos);
    const float prevT = (m_prevWindTime < 0.0f) ? wind.time : m_prevWindTime;
    m_prevWindTime = wind.time;
    if (!terrainPresent || !treeEnabled || treeCount == 0 || !m_treeMotion.isValid()) return;
    // Depth-tested against the finished opaque scene, like Renderer::renderMotion.
    // Restored to the frame's convention (Less) rather than read back: on OpenGL
    // that was a glGet, which waits for everything queued so far under the
    // driver's threaded optimisation, and one in the middle of a frame kept the
    // CPU from ever getting ahead of the GPU.
    rhi::Device& gpu = rhi::device();
    gpu.setDepthTest(true);
    gpu.setDepthFunc(rhi::CompareOp::LessEqual);
    gpu.setDepthWrite(false);
    gpu.setBlendEnabled(false);
    gpu.setCullEnabled(false);
    m_treeMotion.bind();
    m_treeMotion.setMat4("uViewProjRel", draw.viewProj);   // camrel.glsl
    m_treeMotion.setMat4("uCurVPRel", cur.viewProj);
    m_treeMotion.setMat4("uPrevVPRel", prev.viewProj);
    m_treeMotion.setVec3("uPrevCamPos", prev.eye);
    m_treeMotion.setFloat("uPrevWindTime", prevT);
    m_treeMotion.setFloat("uTreeHeight", 1.0f);
    m_treeMotion.setVec3("uCamPos", camPos);
    m_treeMotion.setInt("uTex", 0);
    wind::apply(m_treeMotion, wind, 1.0f);
    // The same bands drawTrees drew, so every lit fragment finds its vector.
    const auto drawRanges = [&](rhi::VertexArrayHandle vao, rhi::BufferHandle vbo,
                                rhi::BufferHandle ibo, const TreeLOD& texLod,
                                const auto& ranges) {
        bindTreeInstanceAttribs(vao, vbo, ibo, m_cullVBO);
        gpu.bindVertexArray(vao);
        for (const auto& r : ranges) {
            const TreeLOD::Prim& tp = texLod.prims[r.prim];
            tp.bindTex();
            m_treeMotion.setInt("uAlphaCutout", r.cutout ? 1 : 0);
            m_treeMotion.setFloat("uAlphaCutoff", tp.cutoff);
            gpu.drawIndexed(rhi::Primitive::Triangles, r.count, rhi::IndexType::U32,
                            static_cast<std::size_t>(r.first) * sizeof(std::uint32_t), r.vis);
        }
    };
    struct R { int first, count, prim; bool cutout; int vis; };
    for (TreeSpecies& sp : m_species) {
        if (!sp.enabled || sp.count == 0 || sp.lods.empty()) continue;
        const int nl = static_cast<int>(sp.lods.size());
        const bool useMid = (nl == 1) && sp.mid.valid();
        const bool imp = eco.enabled && m_impostor.isValid() && sp.impAlbedo.valid();
        // Only the near crowns: past a few dozen metres a leaf's sway is a pixel
        // or two, which the camera's own motion (reprojected from depth) and
        // TAA's clamp cover -- and redrawing every tree out to the impostors a
        // second time, for vectors nobody could see, was a tenth of the frame.
        constexpr float kMotionReach = 60.0f;
        const float farEnd = std::min(imp ? impostorStart : (sp.bbEnabled ? sp.bbStart : 1e9f),
                                      kMotionReach);
        for (int k = 0; k < nl; ++k) {
            const TreeLOD& lod = sp.lods[k];
            const float lo = (k == 0) ? 0.0f : sp.lods[k - 1].dist;
            float hi = (k + 1 == nl) ? farEnd : lod.dist;
            if (useMid) hi = std::min(lod.dist, farEnd);
            hi = std::max(hi, lo);
            m_treeMotion.setFloat("uLodMin", lo);
            m_treeMotion.setFloat("uLodNear", hi);
            const int vis = cullInstances(sp, lod.boundR, viewProj, 6, camPos, false, lo, hi);
            if (vis == 0) continue;
            std::vector<R> rs;
            for (int p = 0; p < static_cast<int>(lod.prims.size()); ++p)
                rs.push_back({lod.prims[p].first, lod.prims[p].count, p,
                              lod.prims[p].cutout, vis});
            drawRanges(lod.vao, lod.vbo, lod.ibo, lod, rs);
        }
        if (useMid) {
            const TreeLOD& src = sp.lods.back();
            const float lo = std::min(src.dist, farEnd);
            if (farEnd <= lo) continue;
            m_treeMotion.setFloat("uLodMin", lo);
            m_treeMotion.setFloat("uLodNear", farEnd);
            const int vis = cullInstances(sp, src.boundR, viewProj, 6, camPos, false, lo,
                                          farEnd);
            if (vis == 0) continue;
            std::vector<R> rs;
            for (const AutoLod::Range& r : sp.mid.ranges)
                rs.push_back({r.first, r.count, r.prim, r.cutout, vis});
            drawRanges(sp.mid.vao, sp.mid.vbo, sp.mid.ibo, src, rs);
        }
    }
    // The felled ones, as drawTrees drew them; a falling one moves the most.
    m_treeMotion.setFloat("uLodMin", 0.0f);
    m_treeMotion.setFloat("uLodNear", 1e9f);
    for (int s = 0; s < static_cast<int>(m_species.size()) && !m_felled.empty(); ++s) {
        const TreeSpecies& sp = m_species[s];
        if (!sp.enabled || sp.lods.empty()) continue;
        const TreeLOD& lod = sp.lods[0];
        gpu.bindVertexArray(lod.vao);
        const int vis = bindFelled(s, camPos, 60.0f, lod.vao, lod.vbo, lod.ibo);
        for (int p = 0; vis > 0 && p < static_cast<int>(lod.prims.size()); ++p) {
            const TreeLOD::Prim& tp = lod.prims[p];
            tp.bindTex();
            m_treeMotion.setInt("uAlphaCutout", tp.cutout ? 1 : 0);
            m_treeMotion.setFloat("uAlphaCutoff", tp.cutoff);
            gpu.drawIndexed(rhi::Primitive::Triangles, tp.count, rhi::IndexType::U32,
                            static_cast<std::size_t>(tp.first) * sizeof(std::uint32_t), vis);
        }
        unbindFelled(s, lod.vao, lod.vbo, lod.ibo);
    }
    gpu.bindVertexArray({});
    gpu.setCullEnabled(true);
    gpu.setDepthWrite(true);
    gpu.setDepthFunc(rhi::CompareOp::Less);
}

void VegetationSystem::drawTreeBillboards(const FrameContext& c,
                                          const glm::vec3& camRight) {
    if (eco.enabled) { drawImpostors(c); return; }
    if (!terrainPresent || !treeEnabled || treeCount == 0) return;
    rhi::Device& gpu = rhi::device();
    gpu.setCullEnabled(false);
    m_billboard.bind();
    m_billboard.setMat4("uViewProj", c.viewProj);
    m_billboard.setMat4("uViewProjRel", c.viewProjRel);   // camrel.glsl
    m_billboard.setVec3("uCamPos", c.camPos);
    m_billboard.setVec3("uCamRight", camRight);
    m_billboard.setVec3("uCamPos", c.camPos);
    m_billboard.setVec3("uViewPos", c.camPos);
    m_billboard.setVec3("uLightDir", c.lightDir);
    m_billboard.setVec3("uLightColor", c.lightColor);
    m_billboard.setVec3("uAmbient", c.ambient);
    m_billboard.setVec3("uFogColor", c.fogColor);
    m_billboard.setVec3("uFogSunColor", c.fogSunColor);
    m_billboard.setFloat("uFogDensity", c.fogDensity);
    m_billboard.setFloat("uFogHeightFalloff", c.fogHeightFalloff);
    m_billboard.setFloat("uFogHeight", c.fogHeight);
    applySunShadows(m_billboard, c);   // receives the sun's shadow (sunshadow.glsl)
    m_billboard.setFloat("uBrightness", treeBrightness);
    m_billboard.setFloat("uContrast", treeContrast);
    m_billboard.setFloat("uHue", glm::radians(treeHue));
    m_billboard.setInt("uTex", 0);
    for (const TreeSpecies& sp : m_species) {
        if (!sp.enabled || sp.count == 0 || !sp.bbEnabled || !sp.bbTex.isValid()) continue;
        m_billboard.setFloat("uLodNear", sp.bbStart);   // billboard only beyond this
        m_billboard.setFloat("uTreeHeight", sp.bbSize); // billboard height factor
        m_billboard.setFloat("uAspect", sp.bbAspect);
        sp.bbTex.bind(0);
        gpu.bindVertexArray(sp.bbVAO);
        gpu.draw(rhi::Primitive::TriangleStrip, 0, 4, sp.count);
    }
    gpu.bindVertexArray({});
    gpu.setCullEnabled(true);
}

void VegetationSystem::panel(bool& show, const BrushSwitches& b) {
    if (!show) return;
    if (ImGui::Begin("Vegetation", &show)) {
        ui::sectionText("Grass");
        ImGui::Checkbox("Grass", &grassEnabled);
        bool regrow = false;
        regrow |= ImGui::SliderFloat("Density", &grassDensity, 0.1f, 3.0f);
        regrow |= ImGui::SliderFloat("Grass range", &grassRadius, 20.0f, 90.0f);
        regrow |= ImGui::SliderFloat("Blade height", &grassHeight, 0.2f, 1.2f);
        regrow |= ImGui::SliderFloat("Chaos", &grassChaos, 0.0f, 2.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Irregularity of height, density and gaps\n"
                              "0 = even lawn, 1 = wild meadow");
        if (regrow) grassDirty = true; // baked per blade -> regrow
        ImGui::ColorEdit3("Tint", &grassTint.x);
        ImGui::Text("Blades: %d", grassCount);

        ui::sectionText("Paint grass (3D brush)");
        ImGui::Checkbox("Paint mode", &b.grass);
        if (b.grass)
            ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.5f, 1.0f), "Drag = paint | hold Alt = erase");
        else
            ImGui::TextDisabled("Enable to paint blades onto the terrain");
        ImGui::Checkbox("Erase", &b.erase);
        ImGui::SliderFloat("Brush size", &b.grassRadius, 0.5f, 40.0f, "%.1f m");
        ImGui::SliderFloat("Brush density", &b.grassDensity, 0.1f, 4.0f);
        ImGui::Text("Painted blades: %d", static_cast<int>(paintedBlades.size() / 7));
        if (ImGui::Button("Clear painted")) {
            paintedBlades.clear();
            paintedDirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Save##grass")) {
            std::ofstream f(userdir::file("grass.txt"));
            for (std::size_t i = 0; i < paintedBlades.size(); ++i)
                f << paintedBlades[i] << ((i % 7 == 6) ? '\n' : ' ');
        }
        ImGui::SameLine();
        if (ImGui::Button("Load##grass")) {
            std::ifstream f(userdir::file("grass.txt"));
            if (f) {
                paintedBlades.clear();
                float v;
                while (f >> v) paintedBlades.push_back(v);
                paintedBlades.resize(paintedBlades.size() / 7 * 7); // whole blades
                paintedDirty = true;
            }
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(grass.txt)");

        panelTrees(b.trees, b.erase);

        ui::sectionText("Flowers");
        ImGui::Checkbox("Flowers", &flowerEnabled);
        if (ImGui::SliderFloat("Flower density", &flowerDensity, 0.0f, 2.0f))
            grassDirty = true; // flowers regenerate with the grass pass
        ImGui::SameLine();
        if (ImGui::SmallButton("Regrow")) grassDirty = true;
        ImGui::Text("Flowers: %d", flowerCount);

        ui::sectionText("Paint flowers (3D brush)");
        ImGui::Checkbox("Paint mode##flower", &b.flowers);
        if (b.flowers)
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.85f, 1.0f), "Drag = plant | hold Alt = erase");
        else
            ImGui::TextDisabled("Enable to plant flowers onto the terrain");
        ImGui::Checkbox("Erase##flower", &b.erase);
        ImGui::SliderFloat("Brush size##flower", &flowerBrushRadius, 1.0f, 30.0f, "%.1f m");
        ImGui::SliderFloat("Density##flower", &flowerBrushDensity, 0.1f, 4.0f);
        ImGui::Text("Painted flowers: %d", static_cast<int>(paintedFlowers.size() / 8));
        ImGui::BeginDisabled(paintedFlowers.empty());
        if (ImGui::Button("Clear painted##flower")) clearPaintedFlowers();
        ImGui::EndDisabled();

        panelBirdsFireflies();
    }
    ImGui::End();
}

void VegetationSystem::panelTrees(bool& treePaintMode, bool& brushErase) {
    // Master toggle + one-line status so the section reads at a glance.
    ImGui::Checkbox("Trees", &treeEnabled);
    ImGui::SameLine();
    ImGui::TextDisabled("%d species  -  %d in range",
                        static_cast<int>(m_species.size()), treeCount);
    // What the frame actually submitted, summed over the main view, the water
    // reflection and every shadow cascade. This is the number that decides the
    // cost -- a forest standing in four cascades is drawn five times over -- and
    // it is invisible everywhere else in the editor.
    if (treeEnabled && treeCount > 0) {
        int tris = 0;
        for (const TreeSpecies& sp : m_species)
            if (!sp.lods.empty())
                for (const TreeLOD::Prim& tp : sp.lods.front().prims)
                    tris = std::max(tris, (tp.first + tp.count) / 3);
        ImGui::TextDisabled("%d instances submitted last frame (%d k triangles each)",
                            m_drawnLast, tris / 1000);
        if (tris > 20000)
            ui::hint("That mesh is %d triangles, and every instance pays all of "
                     "them in every pass it survives. At this size a billboard "
                     "past 60 m and one coarse LOD are worth more than every "
                     "other setting in this panel put together.", tris);
    }

    // The one setting in this panel that costs nothing to look at and everything
    // to leave alone: the cascades cover the whole streamed terrain, so a forest
    // with no limit here is redrawn once per cascade out to the horizon.
    ImGui::BeginDisabled(!treeEnabled);
    ImGui::SliderFloat("Shadow distance", &treeShadowDistance, 0.0f, 600.0f,
                       treeShadowDistance <= 0.0f ? "no limit" : "%.0f m");
    ui::hint("How far a tree still casts a sun shadow. Past it the tree is still "
             "drawn -- it simply stops being redrawn into every cascade, which "
             "at this mesh size is most of the frame. 0 means no limit.");
    ImGui::TextDisabled("%d instances into the cascades last frame (%lld k triangles)",
                        m_shadowInstLast,
                        static_cast<long long>(m_shadowTrisLast / 1000));
    ImGui::EndDisabled();

    // Source toggles: use generated and/or painted trees, in any combination.
    ImGui::BeginDisabled(!treeEnabled);
    if (ImGui::Checkbox("Generated", &treeProcedural))
        treeCenter = glm::vec2(1e9f); // regen the forest with the new setting
    ImGui::SameLine();
    if (ImGui::Checkbox("Painted##src", &treePainted))
        rebuildTreeBuffers();         // just add/drop the painted instances
    ImGui::EndDisabled();

    // === Colour correction (applies to every species' mesh + billboard) =====
    if (ui::header("Color correction")) {
        ImGui::Indent();
        ImGui::SliderFloat("Brightness", &treeBrightness, 0.0f, 2.0f);
        ImGui::SliderFloat("Contrast",   &treeContrast,   0.0f, 2.0f);
        ImGui::SliderFloat("Hue",        &treeHue,     -180.0f, 180.0f, "%.0f deg");
        if (ImGui::SmallButton("Reset##treecc")) {
            treeBrightness = 1.0f; treeContrast = 1.0f; treeHue = 0.0f;
        }
        ImGui::Unindent();
    }

    static int sel = 0;
    sel = glm::clamp(sel, 0, std::max(0, static_cast<int>(m_species.size()) - 1));

    // === Species overview (foldable) =======================================
    if (ui::header("Species", ImGuiTreeNodeFlags_DefaultOpen)) {
        const float rowH = ImGui::GetTextLineHeightWithSpacing();
        const int   rows = glm::clamp(static_cast<int>(m_species.size()), 1, 6);
        if (ImGui::BeginListBox("##species", ImVec2(-FLT_MIN, rows * rowH + 6.0f))) {
            for (int i = 0; i < static_cast<int>(m_species.size()); ++i) {
                TreeSpecies& sp = m_species[i];
                ImGui::PushID(i);
                bool en = sp.enabled;
                if (ImGui::Checkbox("##en", &en)) {
                    sp.enabled = en;
                    treeCenter = glm::vec2(1e9f); // redistribute
                }
                ImGui::SameLine();
                char lbl[160];
                std::snprintf(lbl, sizeof lbl, "%-12s  %dx LOD | BB %s | d%.1f",
                              sp.name.c_str(), static_cast<int>(sp.lods.size()),
                              sp.bbEnabled ? "on" : "off", sp.density);
                if (ImGui::Selectable(lbl, sel == i)) sel = i;
                ImGui::PopID();
            }
            ImGui::EndListBox();
        }
        if (ImGui::Button("+ Add species")) sel = addSpecies();
        ImGui::SameLine();
        ImGui::BeginDisabled(m_species.size() <= 1);
        if (ImGui::Button("- Remove")) {
            removeSpecies(sel);
            sel = glm::clamp(sel, 0, std::max(0, static_cast<int>(m_species.size()) - 1));
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        // Assets are scanned on project switch; this picks up files dropped into
        // the project folder while it is open, without reopening it.
        if (ImGui::Button("Rescan assets")) refreshTreeAssets(m_projectDir);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Re-read models/billboards from content + the open project");
    }

    // === Selected-species editor (foldable) ================================
    if (sel >= 0 && sel < static_cast<int>(m_species.size())) {
        TreeSpecies& sp = m_species[sel];
        // "###edit" keeps a stable id so the fold state survives renames/selection.
        char hdr[96];
        std::snprintf(hdr, sizeof hdr, "Edit: %s###editSpecies", sp.name.c_str());
        if (ui::header(hdr, ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::PushID("editSpecies");
            ImGui::Indent();

            char nb[64];
            std::snprintf(nb, sizeof nb, "%s", sp.name.c_str());
            if (ImGui::InputText("Name", nb, sizeof nb)) sp.name = nb;
            bool retree = false;
            retree |= ImGui::SliderFloat("Density", &sp.density, 0.0f, 2.0f);
            retree |= ImGui::SliderFloat("Avg size", &sp.size, 2.0f, 25.0f, "%.1f m");
            if (retree) treeCenter = glm::vec2(1e9f);

            // --- LOD meshes (nearest first; last mesh runs out to the billboard).
            if (ImGui::TreeNodeEx("LOD meshes", ImGuiTreeNodeFlags_DefaultOpen)) {
                for (int k = 0; k < static_cast<int>(sp.lods.size()); ++k) {
                    ImGui::PushID(k);
                    TreeLOD& lod = sp.lods[k];
                    int cur = -1;
                    for (int m = 0; m < static_cast<int>(m_modelFiles.size()); ++m)
                        if (m_modelFiles[m] == lod.model) { cur = m; break; }
                    ImGui::AlignTextToFramePadding();
                    ImGui::Text("LOD%d", k);
                    ImGui::SameLine();
                    const char* preview = (cur >= 0) ? m_modelFiles[cur].c_str() : "(none)";
                    ImGui::SetNextItemWidth(150.0f);
                    if (ImGui::BeginCombo("##model", preview)) {
                        for (int m = 0; m < static_cast<int>(m_modelFiles.size()); ++m)
                            if (ImGui::Selectable(m_modelFiles[m].c_str(), m == cur))
                                setLODModel(sel, k, m_modelFiles[m]);
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("X")) { removeLOD(sel, k); ImGui::PopID(); break; }
                    if (k + 1 < static_cast<int>(sp.lods.size())) {
                        ImGui::SetNextItemWidth(150.0f);
                        ImGui::SliderFloat("Switch dist", &lod.dist, 5.0f, 200.0f, "%.0f m");
                    } else {
                        ImGui::TextDisabled("   -> billboard / far");
                    }
                    ImGui::PopID();
                }
                if (ImGui::SmallButton("+ Add LOD")) addLOD(sel);
                ImGui::TreePop();
            }

            // --- The mesh's materials, part by part.
            panelPartMats(sel);

            // --- Billboard (far LOD).
            if (ImGui::TreeNodeEx("Billboard", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Checkbox("Enabled##bb", &sp.bbEnabled);
                int cur = -1;
                for (int m = 0; m < static_cast<int>(m_texFiles.size()); ++m)
                    if (m_texFiles[m] == sp.billboard) { cur = m; break; }
                const char* pv = (cur >= 0) ? m_texFiles[cur].c_str() : "(none)";
                if (ImGui::BeginCombo("Texture", pv)) {
                    for (int m = 0; m < static_cast<int>(m_texFiles.size()); ++m) {
                        const std::string& f = m_texFiles[m];
                        if (f.size() < 4 || f.compare(f.size() - 4, 4, ".png") != 0)
                            continue;   // a billboard needs its alpha
                        if (ImGui::Selectable(f.c_str(), m == cur))
                            setBillboard(sel, f);
                    }
                    ImGui::EndCombo();
                }
                ImGui::SliderFloat("Start dist", &sp.bbStart, 20.0f, 300.0f, "%.0f m");
                ImGui::SliderFloat("Aspect", &sp.bbAspect, 0.3f, 2.0f);
                ImGui::SliderFloat("Size##bb", &sp.bbSize, 0.5f, 2.0f);
                ImGui::TreePop();
            }

            ImGui::Unindent();
            ImGui::PopID();
        }
    }

    // === Paint trees (foldable, closed by default) =========================
    if (ui::header("Paint trees (3D brush)")) {
        ImGui::Indent();
        ImGui::Checkbox("Paint mode##tree", &treePaintMode);
        if (treePaintMode)
            ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.6f, 1.0f),
                               "Drag = plant | hold Alt = erase");
        else
            ImGui::TextDisabled("Enable to plant trees onto the terrain");
        if (!m_species.empty()) {
            paintSpecies = glm::clamp(paintSpecies, 0,
                                      static_cast<int>(m_species.size()) - 1);
            if (ImGui::BeginCombo("Paint species", m_species[paintSpecies].name.c_str())) {
                for (int i = 0; i < static_cast<int>(m_species.size()); ++i)
                    if (ImGui::Selectable(m_species[i].name.c_str(), i == paintSpecies))
                        paintSpecies = i;
                ImGui::EndCombo();
            }
        }
        ImGui::Checkbox("Erase##tree", &brushErase);
        ImGui::SliderFloat("Brush size##tree", &treeBrushRadius, 1.0f, 40.0f, "%.1f m");
        ImGui::SliderFloat("Density##tree", &treeBrushDensity, 0.1f, 4.0f);
        ImGui::SliderFloat("Min spacing", &treeMinSpacing, 1.0f, 15.0f, "%.1f m");
        ImGui::Text("Painted trees: %d", static_cast<int>(paintedTrees.size() / 6));
        ImGui::BeginDisabled(paintedTrees.empty());
        if (ImGui::Button("Clear painted##tree")) clearPaintedTrees();
        ImGui::EndDisabled();
        ImGui::Unindent();
    }
}

void VegetationSystem::panelPartMats(int s) {
    if (s < 0 || s >= static_cast<int>(m_species.size())) return;
    TreeSpecies& sp = m_species[s];
    if (!ImGui::TreeNodeEx("Materials", ImGuiTreeNodeFlags_DefaultOpen)) return;
    ui::hint("Per part of the mesh. Kept with the scene, so a reload of the model "
             "keeps them; the shadows, the far forest and the impostors follow.");

    // Each model once, even when two LODs share it: the edit belongs to the
    // file, and showing it twice would be two sliders for one value.
    std::vector<std::string> seen;
    for (int k = 0; k < static_cast<int>(sp.lods.size()); ++k) {
        const TreeLOD& lod = sp.lods[k];
        if (lod.model.empty() || lod.prims.empty()) continue;
        if (std::find(seen.begin(), seen.end(), lod.model) != seen.end()) continue;
        seen.push_back(lod.model);
        if (sp.lods.size() > 1) ui::sectionText(lod.model.c_str());
        ImGui::PushID(lod.model.c_str());
        for (int i = 0; i < static_cast<int>(lod.prims.size()); ++i) {
            const TreeLOD::Prim& tp = lod.prims[i];
            const PartMat* have = findPartMat(sp, lod.model, i, false);
            PartMat cur;
            if (have) cur = *have;
            cur.model = lod.model;
            cur.prim  = i;
            ImGui::PushID(i);
            char label[160];
            std::snprintf(label, sizeof label, "%s  (%s)%s",
                          tp.name.empty() ? ("Part " + std::to_string(i + 1)).c_str()
                                          : tp.name.c_str(),
                          tp.cutout ? "leaves" : "solid", have ? "  *" : "");
            bool edited = false;   // a value changed this frame
            bool commit = false;   // ...and the gesture that changed it is over
            bool reset  = false;
            if (ImGui::TreeNode("##part", "%s", label)) {
                edited |= ImGui::ColorEdit3("Tint", &cur.tint.x);
                commit |= ImGui::IsItemDeactivatedAfterEdit();
                edited |= ImGui::SliderFloat("Brightness", &cur.brightness, 0.0f, 2.0f,
                                             "%.2f");
                commit |= ImGui::IsItemDeactivatedAfterEdit();

                const char* texPv = cur.texture.empty() ? "(model's own)" : cur.texture.c_str();
                if (ImGui::BeginCombo("Texture", texPv)) {
                    if (ImGui::Selectable("(model's own)", cur.texture.empty())) {
                        cur.texture.clear();
                        edited = commit = true;
                    }
                    for (const std::string& f : m_texFiles)
                        if (ImGui::Selectable(f.c_str(), f == cur.texture)) {
                            cur.texture = f;
                            edited = commit = true;
                        }
                    ImGui::EndCombo();
                }
                if (!tp.hasTex && cur.texture.empty())
                    ui::hint("No map in the model: drawn in its base colour.");
                if (tp.cutout && cur.texture.size() > 4 &&
                    cur.texture.compare(cur.texture.size() - 4, 4, ".png") != 0)
                    ui::hint("A JPG has no alpha: every leaf card of this part "
                             "becomes a solid quad. Leaves need a PNG.");

                // Three buttons rather than a checkbox: "as the model says" is a
                // real choice, and the one a reset returns to.
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Alpha");
                const char* modes[] = {"Model", "Solid", "Cut out"};
                for (int m = 0; m < 3; ++m) {
                    ImGui::SameLine();
                    if (ImGui::RadioButton(modes[m], cur.cutout == m - 1) &&
                        cur.cutout != m - 1) {
                        cur.cutout = m - 1;
                        edited = commit = true;
                    }
                }
                ImGui::BeginDisabled(!tp.cutout);
                edited |= ImGui::SliderFloat("Cutoff", &cur.cutoff, 0.05f, 0.95f, "%.2f");
                commit |= ImGui::IsItemDeactivatedAfterEdit();
                ImGui::EndDisabled();
                ui::hint("Alpha below the cutoff is a hole: higher thins the leaves.");

                // The relief (bark parts): the model's own normal map or another,
                // and how strongly it tilts the light.
                if (!tp.cutout) {
                    const char* nPv = cur.normal.empty()
                                          ? (tp.hasNrm ? "(model's own)" : "(none)")
                                          : cur.normal.c_str();
                    if (ImGui::BeginCombo("Normal map", nPv)) {
                        if (ImGui::Selectable(tp.hasNrm ? "(model's own)" : "(none)",
                                              cur.normal.empty())) {
                            cur.normal.clear();
                            edited = commit = true;
                        }
                        for (const std::string& f : m_texFiles)
                            if (ImGui::Selectable(f.c_str(), f == cur.normal)) {
                                cur.normal = f;
                                edited = commit = true;
                            }
                        ImGui::EndCombo();
                    }
                    ImGui::SetItemTooltip("Tangent-space, OpenGL convention (green up), "
                                          "like the NormalGL maps of most texture sites.");
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted("Relief");
                    ImGui::SameLine();
                    if (ui::stepper("##relief", cur.normalStrength, 0.1f, 0.0f, 3.0f, "%.1f")) {
                        edited = commit = true;
                    }
                    if (!tp.hasNrm && cur.normal.empty())
                        ui::hint("No normal map in the model: pick one to give the bark relief.");
                }

                ImGui::BeginDisabled(!have);
                if (ImGui::Button("Reset part")) reset = commit = true;
                ImGui::EndDisabled();
                ImGui::TreePop();
            }
            if (reset && have)
                sp.partMats.erase(sp.partMats.begin() + (have - sp.partMats.data()));
            else if (edited)
                *findPartMat(sp, lod.model, i, true) = cur;
            if (edited || reset)
                for (TreeLOD& l : sp.lods)
                    if (l.model == lod.model) applyPartMats(sp, l);
            // The impostor is rebaked when a gesture ends, not while a slider is
            // still moving: a bake is a render and a readback per species.
            if (commit) sp.impDirty = true;
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    if (seen.empty()) ImGui::TextDisabled("No mesh loaded.");
    ImGui::TreePop();
}

void VegetationSystem::serializeTrees(nlohmann::json& j) const {
    nlohmann::json arr = nlohmann::json::array();
    for (const TreeSpecies& sp : m_species) {
        nlohmann::json lods = nlohmann::json::array();
        for (const TreeLOD& lod : sp.lods)
            lods.push_back({{"model", lod.model}, {"dist", lod.dist}});
        // Only the parts someone changed: an untouched species writes nothing.
        nlohmann::json mats = nlohmann::json::array();
        for (const PartMat& m : sp.partMats) {
            const PartMat d;
            if (m.tint == d.tint && m.brightness == d.brightness && m.texture.empty() &&
                m.cutout == d.cutout && m.cutoff == d.cutoff && m.normal.empty() &&
                m.normalStrength == d.normalStrength)
                continue;
            mats.push_back({{"model", m.model}, {"prim", m.prim},
                            {"tint", {m.tint.r, m.tint.g, m.tint.b}},
                            {"brightness", m.brightness}, {"texture", m.texture},
                            {"cutout", m.cutout}, {"cutoff", m.cutoff},
                            {"normal", m.normal}, {"normalStrength", m.normalStrength}});
        }
        arr.push_back({
            {"materials", mats},
            {"name", sp.name}, {"enabled", sp.enabled},
            {"density", sp.density}, {"size", sp.size},
            {"lods", lods},
            {"billboard", sp.billboard}, {"bbEnabled", sp.bbEnabled},
            {"bbStart", sp.bbStart}, {"bbAspect", sp.bbAspect}, {"bbSize", sp.bbSize}});
    }
    j["trees"]          = arr;
    j["treeEnabled"]    = treeEnabled;
    j["treeProcedural"] = treeProcedural;
    j["treePainted"]    = treePainted;
    j["treeBrightness"] = treeBrightness;
    j["treeContrast"]   = treeContrast;
    j["treeHue"]        = treeHue;
    j["treeShadowDist"] = treeShadowDistance;
}

void VegetationSystem::deserializeTrees(const nlohmann::json& j) {
    if (!j.contains("trees") || !j["trees"].is_array()) return; // keep the default species
    // Free the existing species' GPU resources.
    rhi::Device& gpu = rhi::device();
    for (TreeSpecies& sp : m_species) {
        for (TreeLOD& lod : sp.lods) {
            if (lod.vbo) gpu.destroy(lod.vbo);
            if (lod.ibo) gpu.destroy(lod.ibo);
            if (lod.vao) gpu.destroy(lod.vao);
        }
        if (sp.instVBO) gpu.destroy(sp.instVBO);
        if (sp.bbVAO)   gpu.destroy(sp.bbVAO);
    }
    m_species.clear();
    treeEnabled    = j.value("treeEnabled", true);
    treeProcedural = j.value("treeProcedural", true);
    treePainted    = j.value("treePainted", true);
    treeBrightness = j.value("treeBrightness", 1.0f);
    treeContrast   = j.value("treeContrast", 1.0f);
    treeHue        = j.value("treeHue", 0.0f);
    treeShadowDistance = j.value("treeShadowDist", 120.0f);
    for (const auto& sj : j["trees"]) {
        const int s = addSpecies();           // mints instVBO/bbVAO + a default LOD
        TreeSpecies& sp = m_species[s];
        for (TreeLOD& lod : sp.lods) {         // drop the default LOD; load from JSON
            if (lod.vbo) gpu.destroy(lod.vbo);
            if (lod.ibo) gpu.destroy(lod.ibo);
            if (lod.vao) gpu.destroy(lod.vao);
        }
        sp.lods.clear();
        sp.name    = sj.value("name", sp.name);
        sp.enabled = sj.value("enabled", true);
        sp.density = sj.value("density", 1.0f);
        sp.size    = sj.value("size", 9.0f);
        // Before the meshes: loading one lays these over it.
        if (sj.contains("materials") && sj["materials"].is_array())
            for (const auto& mj : sj["materials"]) {
                PartMat m;
                m.model      = mj.value("model", std::string{});
                m.prim       = mj.value("prim", 0);
                if (mj.contains("tint") && mj["tint"].is_array() && mj["tint"].size() == 3)
                    m.tint = glm::vec3(mj["tint"][0].get<float>(), mj["tint"][1].get<float>(),
                                       mj["tint"][2].get<float>());
                m.brightness = mj.value("brightness", 1.0f);
                m.texture    = mj.value("texture", std::string{});
                m.cutout     = mj.value("cutout", -1);
                m.cutoff     = mj.value("cutoff", 0.5f);
                m.normal     = mj.value("normal", std::string{});
                m.normalStrength = mj.value("normalStrength", 1.0f);
                sp.partMats.push_back(m);
            }
        if (sj.contains("lods") && sj["lods"].is_array()) {
            for (const auto& lj : sj["lods"]) {
                TreeLOD lod;
                lod.model = lj.value("model", std::string{});
                lod.dist  = lj.value("dist", 45.0f);
                if (!lod.model.empty()) loadTreeMesh(modelPath(lod.model), sp, lod);
                sp.lods.push_back(std::move(lod));
            }
        }
        sp.bbEnabled = sj.value("bbEnabled", true);
        sp.bbStart   = sj.value("bbStart", 60.0f);
        sp.bbAspect  = sj.value("bbAspect", 0.93f);
        sp.bbSize    = sj.value("bbSize", 1.05f);
        const std::string bb = sj.value("billboard", std::string{});
        if (!bb.empty()) {
            sp.billboard = bb;
            sp.bbTex = Texture::fromFile(texPath(bb)); // keep the saved aspect
        }
    }
    if (m_species.empty()) addSpecies(); // never leave the scene with zero species
    paintSpecies = glm::clamp(paintSpecies, 0,
                              static_cast<int>(m_species.size()) - 1);
    treeCenter = glm::vec2(1e9f); // force a regrow with the restored config
}

// --- Flowers ----------------------------------------------------------------

bool VegetationSystem::initFlowers() {
    m_flower = Shader::fromFiles("assets/shaders/flower.vert", "assets/shaders/flower.frag");
    if (!m_flower.isValid()) { std::fprintf(stderr, "Failed to load flower shader\n"); return false; }
    // base: pos3, normal3, tint, petalIndex ; instance: iPos3, iYaw, iScale, iColor3.
    const std::vector<float> mesh = makeFlowerMesh();
    m_flowerVerts = static_cast<int>(mesh.size() / 8);
    m_flowerField = InstancedMesh::create(
        mesh.data(), mesh.size(), 8 * sizeof(float),
        {{0, 3, 0}, {1, 3, 3 * sizeof(float)}, {2, 1, 6 * sizeof(float)},
         {7, 1, 7 * sizeof(float)}},
        8 * sizeof(float),
        {{3, 3, 0}, {4, 1, 3 * sizeof(float)}, {5, 1, 4 * sizeof(float)},
         {6, 3, 5 * sizeof(float)}});
    return true;
}

void VegetationSystem::rebuildFlowerBuffer() {
    m_flowerInst.resize(m_proceduralFlowerFloats);
    m_flowerInst.insert(m_flowerInst.end(),
                        paintedFlowers.begin(), paintedFlowers.end());
    m_flowerField.upload(m_flowerInst);
    flowerCount = m_flowerField.count();
    // Where the blooms sit (the stem top, half a flower's scale up), for the
    // butterflies to visit.
    m_flowerHeads.clear();
    for (std::size_t i = 0; i + 8 <= m_flowerInst.size(); i += 8)
        m_flowerHeads.push_back({m_flowerInst[i], m_flowerInst[i + 1] + 0.5f * m_flowerInst[i + 4],
                                 m_flowerInst[i + 2]});
}

// Weighted palette pick plus a small per-bloom colour jitter, so no two flowers
// come out exactly the same shade. Shared by the procedural pass and the brush.
static glm::vec3 flowerColor(std::mt19937& rng) {
    // Natural meadow palette, weighted toward buttercup yellow and white.
    static const glm::vec3 palette[5] = {{0.96f, 0.78f, 0.12f},  // buttercup yellow
                                         {0.94f, 0.55f, 0.12f},  // warm orange
                                         {0.95f, 0.95f, 0.88f},  // daisy white
                                         {0.86f, 0.46f, 0.55f},  // soft pink
                                         {0.60f, 0.55f, 0.82f}}; // pale lavender
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float cr = u(rng);
    const int   ci = cr < 0.42f ? 0 : cr < 0.60f ? 1 : cr < 0.82f ? 2
                   : cr < 0.92f ? 3 : 4;
    glm::vec3 col = palette[ci] * glm::mix(0.86f, 1.10f, u(rng)); // brightness
    col.r *= glm::mix(0.93f, 1.07f, u(rng));                      // slight hue drift
    col.b *= glm::mix(0.90f, 1.10f, u(rng));
    return glm::clamp(col, glm::vec3(0.0f), glm::vec3(1.0f));
}

// Procedural bloom placement over a disc around `c`. Pure + thread-safe (reads
// only its by-value inputs incl. a snapshot of the tree positions), so it runs
// on a worker off the render thread. Returns the procedural flower floats.
//
// Like the forest, the samples sit on a WORLD-aligned lattice and every random
// decision in a cell is seeded from its integer coords -- so a cell always grows
// the same bloom at the same spot no matter where the pass was centred. (The old
// pass swept a c-relative grid with one running RNG, so every camera-follow
// regen re-placed the whole field and the flowers appeared to jump around.)
static std::vector<float> computeFlowers(
    fitzel::TerrainSettings s, glm::vec2 c, std::shared_ptr<const LineIndex> road,
    float roadWidth, float waterLevel, float snowLevel, float R, float flowerDensity,
    std::vector<float> treeInst, std::vector<glm::vec3> wet, std::vector<grassfield::Bare> bare) {
    std::vector<float> out;
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float spacing = 0.9f;
    const float clear = roadWidth * 0.5f + 1.5f;
    const int treeCount = static_cast<int>(treeInst.size() / 5);
    const int gx0 = static_cast<int>(std::floor((c.x - R) / spacing));
    const int gx1 = static_cast<int>(std::ceil ((c.x + R) / spacing));
    const int gz0 = static_cast<int>(std::floor((c.y - R) / spacing));
    const int gz1 = static_cast<int>(std::ceil ((c.y + R) / spacing));
    for (int gz = gz0; gz <= gz1; ++gz) {
        for (int gx = gx0; gx <= gx1; ++gx) {
            const float wx = gx * spacing, wz = gz * spacing;
            const float dx = wx - c.x, dz = wz - c.y;
            if (dx * dx + dz * dz > R * R) continue;
            if (road->distanceSq(wx, wz, clear) < clear * clear) continue;
            // Not on a brook's bed either: the water line cannot see a channel
            // cut above it, and a daisy under a metre of clear water shows.
            // Nor on a town's paved plots.
            if (inDiscs(wet, wx, wz) || grassfield::onBare(bare, wx, wz)) continue;
            const float h = terrainHeight(s, wx, wz);
            if (h < waterLevel + 0.6f || h > snowLevel - 2.0f) continue;
            const float e = 1.0f;
            const glm::vec3 n = glm::normalize(glm::vec3(
                terrainHeight(s, wx - e, wz) - terrainHeight(s, wx + e, wz), 2.0f * e,
                terrainHeight(s, wx, wz - e) - terrainHeight(s, wx, wz + e)));
            if (n.y < 0.9f) continue;
            const float moist = terrainMoisture(s, wx, wz);
            if (moist < 0.3f) continue; // flowers want greener ground

            // Clumps where a mid-frequency noise peaks; a small background chance
            // sprinkles lone flowers between the groups.
            const float clump  = valNoise2(wx * 0.16f + 50.0f, wz * 0.16f + 50.0f);
            const float groupP = glm::smoothstep(0.66f, 0.9f, clump);

            // Flowers gather in the shade around tree trunks.
            float treeP = 0.0f;
            for (int t = 0; t < treeCount; ++t) {
                const float tdx = wx - treeInst[t * 5 + 0];
                const float tdz = wz - treeInst[t * 5 + 2];
                const float dd = tdx * tdx + tdz * tdz;
                if (dd < 30.0f) treeP = std::max(treeP, glm::smoothstep(30.0f, 3.0f, dd));
            }

            const float prob = (0.02f + groupP * 0.9f + treeP * 0.75f)
                             * glm::smoothstep(0.3f, 0.7f, moist) * flowerDensity;
            std::mt19937 crng(treeCellHash(gx, gz) ^ 0x510E5Bu); // stable per cell
            if (u(crng) > prob) continue;
            const float fx = wx + (u(crng) - 0.5f) * spacing;
            const float fz = wz + (u(crng) - 0.5f) * spacing;
            const glm::vec3 col = flowerColor(crng);
            // Meadow flowers are small; squared roll keeps most of them tiny.
            const float sr = u(crng);
            const float scale = glm::mix(0.30f, 0.60f, sr * sr);
            out.insert(out.end(), {fx, terrainHeight(s, fx, fz) - 0.02f, fz,
                                   u(crng) * 6.2831f, scale,
                                   col.r, col.g, col.b});
        }
    }
    return out;
}

void VegetationSystem::regenFlowers(glm::vec2 c, const std::vector<glm::vec2>& road,
                                    float roadWidth, float waterLevel, float snowLevel) {
    if (m_flowerPending) return; // one regen at a time; the next drift retriggers
    m_flowerPending = true;
    m_flowerFuture = std::async(std::launch::async, &computeFlowers,
                                m_streamer.settings(), c, roadIndex(road), roadWidth, waterLevel,
                                snowLevel, grassRadiusNow(), flowerDensity, m_treeInst, wet, bare);
}

void VegetationSystem::updateFlowers() {
    if (!m_flowerPending || !m_flowerFuture.valid() ||
        m_flowerFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    m_flowerInst = m_flowerFuture.get();
    m_proceduralFlowerFloats = m_flowerInst.size();
    m_flowerPending = false;
    rebuildFlowerBuffer(); // append the painted flowers and upload
}

void VegetationSystem::stampFlower(glm::vec2 c, float radius, std::mt19937& rng,
                                   float waterLevel, float snowLevel) {
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    const float area  = 3.14159265f * radius * radius;
    const int   tries = std::max(2, static_cast<int>(area * 0.7f * flowerBrushDensity));
    for (int i = 0; i < tries; ++i) {
        const float ang = u(rng) * 6.2831853f;
        const float rad = std::sqrt(u(rng)) * radius;
        const float wx  = c.x + std::cos(ang) * rad;
        const float wz  = c.y + std::sin(ang) * rad;
        if (inDiscs(wet, wx, wz)) continue;
        const float h   = m_streamer.heightAt(wx, wz);
        if (h < waterLevel + 0.6f || h > snowLevel - 2.0f) continue;
        const float e = 1.0f;
        const glm::vec3 n = glm::normalize(glm::vec3(
            m_streamer.heightAt(wx - e, wz) - m_streamer.heightAt(wx + e, wz),
            2.0f * e,
            m_streamer.heightAt(wx, wz - e) - m_streamer.heightAt(wx, wz + e)));
        if (n.y < 0.90f) continue; // flowers want fairly flat ground
        const glm::vec3 col = flowerColor(rng);
        const float sr = u(rng);
        const float scale = glm::mix(0.30f, 0.60f, sr * sr);
        paintedFlowers.insert(paintedFlowers.end(), {
            wx, m_streamer.heightAt(wx, wz) - 0.02f, wz,
            u(rng) * 6.2831853f, scale, col.r, col.g, col.b});
    }
    rebuildFlowerBuffer();
}

void VegetationSystem::eraseFlower(glm::vec2 c, float radius) {
    const float r2 = radius * radius;
    std::vector<float> kept;
    kept.reserve(paintedFlowers.size());
    for (std::size_t i = 0; i + 8 <= paintedFlowers.size(); i += 8) {
        const float dx = paintedFlowers[i] - c.x, dz = paintedFlowers[i + 2] - c.y;
        if (dx * dx + dz * dz <= r2) continue;
        kept.insert(kept.end(), paintedFlowers.begin() + i,
                                paintedFlowers.begin() + i + 8);
    }
    if (kept.size() != paintedFlowers.size()) {
        paintedFlowers.swap(kept);
        rebuildFlowerBuffer();
    }
}

void VegetationSystem::drawFlowers(const FrameContext& c) {
    if (!terrainPresent || !flowersOn() || flowerCount <= 0) return;
    rhi::Device& gpu = rhi::device();
    gpu.setCullEnabled(false);
    m_flower.bind();
    m_flower.setMat4("uViewProj", c.viewProj);
    m_flower.setMat4("uViewProjRel", c.viewProjRel);   // camrel.glsl
    m_flower.setVec3("uCamPos", c.camPos);
    wind::apply(m_flower, wind, 0.5f);
    m_flower.setVec3("uViewPos", c.camPos);
    m_flower.setVec3("uLightDir", c.lightDir);
    m_flower.setVec3("uLightColor", c.lightColor);
    m_flower.setVec3("uAmbient", c.ambient);
    m_flower.setVec3("uFogColor", c.fogColor);
    m_flower.setVec3("uFogSunColor", c.fogSunColor);
    m_flower.setFloat("uFogDensity", c.fogDensity);
    m_flower.setFloat("uFogHeightFalloff", c.fogHeightFalloff);
    m_flower.setFloat("uFogHeight", c.fogHeight);
    applySunShadows(m_flower, c);   // receives the sun's shadow (sunshadow.glsl)
    m_flowerField.draw(rhi::Primitive::Triangles, m_flowerVerts);
    gpu.setCullEnabled(true);
}
