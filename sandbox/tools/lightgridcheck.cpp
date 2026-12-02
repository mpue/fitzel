// The baked light grid's check: the layout, each probe's reach, the smoothing
// after the bake, and the file.
//
// What it guards is light where it does not belong. A probe grid is read by
// blending the probes round a point, and a probe over a ceiling sees the open
// sky: the villa's upstairs had a bright band along the top of every wall from
// exactly that, made worse by a layout whose cells had grown 1.23 m tall while
// staying 0.47 m wide. The answers here are geometry -- how far a probe is from
// a slab, whether a closed room stays dark -- so they are numbers, not looks.
//
// The shader half (lightGridSh in lit.frag, which drops the probes that cannot
// see the point) needs a GPU and is judged in the editor; what it reads is
// checked here.
//
// Console program, non-zero on failure.
//   build/linux/bin/lightgridcheck

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "../src/LightGrid.hpp"
#include "TraceScenes.hpp"

namespace {

using namespace tracescenes;

int g_failures = 0;

void check(bool ok, const char* what, const std::string& detail = {}) {
    std::printf("  [%s] %s%s%s\n", ok ? " ok " : "FAIL", what,
                detail.empty() ? "" : " -- ", detail.c_str());
    if (!ok) ++g_failures;
}

// White sky over the horizon, black under it (pathcheck's hemisphere).
std::shared_ptr<pathtrace::Scene> skyScene() {
    auto sc = std::make_shared<pathtrace::Scene>();
    sc->sun.enabled = false;
    sc->env.width  = 64;
    sc->env.height = 32;
    sc->env.pixels.assign(static_cast<std::size_t>(64) * 32 * 3, 0.0f);
    for (int y = 16; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            const std::size_t o = (static_cast<std::size_t>(y) * 64 + x) * 3;
            sc->env.pixels[o] = sc->env.pixels[o + 1] = sc->env.pixels[o + 2] = 1.0f;
        }
    sc->env.intensity = 1.0f;
    pathtrace::Material m;
    m.albedo = glm::vec3(0.5f);
    m.roughness = 1.0f;
    sc->materials.push_back(m);
    return sc;
}

// A solid block wound outwards on all six faces. The bake tells a buried probe
// by the winding of what its rays meet (ProbeSh::valid), and TraceScenes'
// addBox winds its top and bottom inside out -- harmless for the pictures it is
// made for, wrong for a slab, which is nearly all top and bottom.
void addBlock(pathtrace::Scene& sc, const glm::vec3& c, const glm::vec3& h, int mat) {
    const glm::vec3 lo = c - h, hi = c + h;
    addQuad(sc, {lo.x, hi.y, lo.z}, {lo.x, hi.y, hi.z}, {hi.x, hi.y, hi.z}, {hi.x, hi.y, lo.z}, { 0,  1,  0}, mat);
    addQuad(sc, {lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z}, {lo.x, lo.y, hi.z}, { 0, -1,  0}, mat);
    addQuad(sc, {lo.x, lo.y, hi.z}, {lo.x, hi.y, hi.z}, {lo.x, hi.y, lo.z}, {lo.x, lo.y, lo.z}, {-1,  0,  0}, mat);
    addQuad(sc, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {hi.x, lo.y, hi.z}, { 1,  0,  0}, mat);
    addQuad(sc, {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, { 0,  0,  1}, mat);
    addQuad(sc, {hi.x, lo.y, lo.z}, {lo.x, lo.y, lo.z}, {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}, { 0,  0, -1}, mat);
}

// A closed room, 6 x 3 x 6 m inside, walls 0.2 m and a 0.3 m slab over it, on
// open ground under the sky. Nothing gets in: inside it must be dark.
std::shared_ptr<pathtrace::Scene> roomScene() {
    auto sc = skyScene();
    addBlock(*sc, {3.0f, -0.15f, 3.0f}, {12.0f, 0.15f, 12.0f}, 0);   // ground, top at 0
    addBlock(*sc, {3.0f, 3.15f, 3.0f}, {3.2f, 0.15f, 3.2f}, 0);      // slab, 3.0 .. 3.3
    addBlock(*sc, {-0.1f, 1.5f, 3.0f}, {0.1f, 1.5f, 3.2f}, 0);       // walls
    addBlock(*sc, {6.1f, 1.5f, 3.0f}, {0.1f, 1.5f, 3.2f}, 0);
    addBlock(*sc, {3.0f, 1.5f, -0.1f}, {3.0f, 1.5f, 0.1f}, 0);
    addBlock(*sc, {3.0f, 1.5f, 6.1f}, {3.0f, 1.5f, 0.1f}, 0);
    return sc;
}

float level(const pathtrace::ProbeSh& p) { return (p.sh0.r + p.sh0.g + p.sh0.b) / 3.0f; }

} // namespace

int main() {
    std::printf("lightgridcheck\n\n");

    // --- 1. Layout ------------------------------------------------------------
    std::printf("layout (cells stay cubic under the probe budget)\n");
    {
        // The villa: 37.7 x 8.5 x 31.6 m of geometry, baked at 256 across. The
        // budget forces bigger cells; they must grow alike on every axis.
        auto sc = skyScene();
        addBlock(*sc, {-6.14f, 4.26f, 10.11f}, {18.85f, 4.26f, 15.79f}, 0);
        lightgrid::Settings s;
        s.resolution = 256;
        const lightgrid::Grid g = lightgrid::layout(*sc, s);
        const glm::vec3 cell = (g.hi - g.lo) / glm::vec3(g.nx, g.ny, g.nz);
        const float most  = std::max(cell.x, std::max(cell.y, cell.z));
        const float least = std::min(cell.x, std::min(cell.y, cell.z));
        char d[160];
        std::snprintf(d, sizeof(d), "%d x %d x %d, cells %.3f x %.3f x %.3f m",
                      g.nx, g.ny, g.nz, cell.x, cell.y, cell.z);
        check(g.count() <= lightgrid::kMaxProbes, "within the probe budget", d);
        check(most < least * 1.05f, "and the cells as tall as they are wide", d);
        check(g.count() > lightgrid::kMaxProbes * 0.85f, "and the budget used, not wasted", d);

        // A wide flat world at a draft density: the asked-for count across.
        auto flat = skyScene();
        addBlock(*flat, {0.0f, 5.0f, 0.0f}, {1000.0f, 5.0f, 600.0f}, 0);
        s.resolution = 24;
        const lightgrid::Grid f = lightgrid::layout(*flat, s);
        check(f.nx == 24, "a draft of a wide world gets 24 across", std::to_string(f.nx));
    }

    // --- 2. Reach -------------------------------------------------------------
    std::printf("\nreach (how far each probe sees along the axes)\n");
    pathtrace::BakeSettings b;
    b.rays = 64; b.maxBounces = 1; b.seed = 3u;
    {
        auto sc = roomScene();
        const std::vector<glm::vec3> pts = {
            {3.0f, 3.6f, 3.0f},   // 0.3 m over the slab
            {3.0f, 2.6f, 3.0f},   // 0.4 m under the ceiling
            {5.7f, 1.5f, 3.0f},   // 0.3 m from the +x wall, inside
            {3.0f, 3.15f, 3.0f},  // inside the slab
        };
        const auto p = pathtrace::bakeProbes(*sc, pts, b);
        check(std::fabs(p[0].reachNeg.y - 0.3f) < 0.01f, "over a slab it sees down to the slab",
              std::to_string(p[0].reachNeg.y));
        check(p[0].reachPos.y > 1000.0f, "and up into the open sky",
              std::to_string(p[0].reachPos.y));
        check(std::fabs(p[1].reachPos.y - 0.4f) < 0.01f, "under a ceiling it sees up to it",
              std::to_string(p[1].reachPos.y));
        check(std::fabs(p[1].reachNeg.y - 2.6f) < 0.01f, "and down to the floor",
              std::to_string(p[1].reachNeg.y));
        check(std::fabs(p[2].reachPos.x - 0.3f) < 0.01f, "beside a wall it sees up to the wall",
              std::to_string(p[2].reachPos.x));
        check(!p[3].valid && p[3].reachNeg == glm::vec3(0.0f) && p[3].reachPos == glm::vec3(0.0f),
              "buried in the slab it sees nothing");
    }
    {
        // A railing post 4 cm thick, 0.3 m in front of the probe: one of the five
        // rays meets it, the others pass. A post is not a wall.
        auto sc = skyScene();
        addBlock(*sc, {0.3f, 0.0f, 0.0f}, {0.02f, 3.0f, 0.02f}, 0);
        const auto p = pathtrace::bakeProbes(*sc, {glm::vec3(0.0f)}, b);
        check(p[0].reachPos.x > 100.0f, "a thin post does not cut the reach",
              std::to_string(p[0].reachPos.x));
    }

    // --- 3. The bake: a closed room stays dark ---------------------------------
    std::printf("\nbake (filling and smoothing keep to their side of a wall)\n");
    {
        auto sc = roomScene();
        lightgrid::Settings s;
        s.resolution = 24;
        s.rays = 256;
        s.bounces = 1;
        s.useBox = true;
        s.boxLo = {-3.0f, -1.0f, -3.0f};
        s.boxHi = {9.0f, 6.0f, 9.0f};
        lightgrid::Grid g = lightgrid::layout(*sc, s);
        const bool baked = lightgrid::bake(g, *sc, s);
        check(baked && g.valid(), "bakes");
        float inside = 0.0f, outside = 0.0f;
        int nIn = 0;
        for (int z = 0; z < g.nz; ++z)
            for (int y = 0; y < g.ny; ++y)
                for (int x = 0; x < g.nx; ++x) {
                    const glm::vec3 P = g.positionOf(x, y, z);
                    const float v = level(g.probes[static_cast<std::size_t>((z * g.ny + y) * g.nx + x)]);
                    if (P.x > 0.05f && P.x < 5.95f && P.y > 0.05f && P.y < 2.95f &&
                        P.z > 0.05f && P.z < 5.95f) {
                        inside = std::max(inside, v);
                        ++nIn;
                    }
                    if (P.y > 3.4f) outside = std::max(outside, v);
                }
        char d[128];
        std::snprintf(d, sizeof(d), "brightest inside %.4f, outside %.3f (%d probes inside)",
                      inside, outside, nIn);
        check(nIn > 100 && outside > 0.3f, "probes inside and outside the room", d);
        check(inside < outside * 0.01f, "no light gets into the closed room", d);
    }

    // --- 4. The file and the shader's view of the reach ------------------------
    std::printf("\nfile (FGRID2, and FGRID1 still loads)\n");
    {
        lightgrid::Grid g;
        g.nx = g.ny = g.nz = 2;
        g.lo = glm::vec3(0.0f);
        g.hi = glm::vec3(2.0f);   // 1 m cells
        g.probes.assign(8, pathtrace::ProbeSh{});
        for (int i = 0; i < 8; ++i) g.probes[static_cast<std::size_t>(i)].sh0 = glm::vec3(0.1f * i);
        g.probes[0].reachNeg = {0.5f, 0.25f, 0.0f};
        g.probes[0].reachPos = {2.0f, 1.0f, 0.0f};
        g.probes[7].reachNeg = g.probes[7].reachPos = glm::vec3(0.0f);   // buried

        const std::vector<float> r = g.reach();
        // The shader: neg = mod(v, 32) / 31, pos = floor(v / 32) / 31.
        const float v = r[0];
        const float neg = std::fmod(v, 32.0f) / 31.0f, pos = std::floor(v / 32.0f) / 31.0f;
        check(std::fabs(neg - 0.5f) < 0.02f && pos == 1.0f, "reach packs -x and +x into one channel",
              std::to_string(v));
        check(r[3] == 1.0f && r[7 * 4 + 3] == 0.0f, "open probes say so, buried ones do not");
        check(r[1 * 4 + 0] == 31.0f + 32.0f * 31.0f, "a probe seeing everything reads a whole cell");

        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "lightgridcheck";
        std::filesystem::create_directories(dir);
        const std::filesystem::path f2 = dir / "v2.fgrid";
        lightgrid::Grid back;
        const bool ok = lightgrid::save(g, f2) && lightgrid::load(back, f2);
        check(ok && back.count() == 8 && back.probes[0].reachNeg == g.probes[0].reachNeg &&
                  back.probes[7].reachPos == glm::vec3(0.0f) &&
                  back.probes[5].sh0 == g.probes[5].sh0,
              "saved and loaded, reach and all");

        // An FGRID1 file as the old code wrote it: twelve floats a probe.
        const std::filesystem::path f1 = dir / "v1.fgrid";
        {
            std::ofstream out(f1, std::ios::binary);
            out.write("FGRID1", 6);
            const int dims[3] = {2, 2, 2};
            out.write(reinterpret_cast<const char*>(dims), sizeof(dims));
            out.write(reinterpret_cast<const char*>(&g.lo), sizeof(glm::vec3));
            out.write(reinterpret_cast<const char*>(&g.hi), sizeof(glm::vec3));
            for (int i = 0; i < 8; ++i) {
                float c[12] = {};
                c[0] = c[1] = c[2] = 0.1f * i;
                out.write(reinterpret_cast<const char*>(c), sizeof(c));
            }
        }
        lightgrid::Grid old;
        const bool loaded = lightgrid::load(old, f1);
        const std::vector<float> oldReach = loaded ? old.reach() : std::vector<float>{};
        check(loaded && std::fabs(old.probes[3].sh0.r - 0.3f) < 1e-6f && oldReach.size() == 32 &&
                  oldReach[0] == 31.0f + 32.0f * 31.0f && oldReach[3] == 1.0f,
              "an FGRID1 grid loads as probes that see everything (lit as before)");
        std::filesystem::remove_all(dir);
    }

    std::printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "passed",
                g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
