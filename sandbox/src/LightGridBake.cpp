#include "LightGrid.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

// The bake, kept out of the runtime half on purpose.
//
// Filling a grid needs the whole path tracer; sampling one needs a texture
// lookup. A shipped game only ever does the second, so this file is compiled
// into the editor and not into the player -- which is what keeps two thousand
// lines of renderer out of a binary that would never call a line of it.
namespace lightgrid {
namespace {

// Probes that landed inside solid geometry have nothing worth keeping: they saw
// the inside of a shell. Left alone they are black spots that the hardware's
// interpolation then smears into every surface near them, which reads as dirt
// along the foot of every wall. Filled from whatever valid neighbours they
// have, repeatedly, so the fill reaches a few cells into a wall.
void fillBuried(Grid& g) {
    const auto index = [&](int x, int y, int z) {
        return static_cast<std::size_t>((z * g.ny + y) * g.nx + x);
    };
    for (int pass = 0; pass < 4; ++pass) {
        std::vector<pathtrace::ProbeSh> next = g.probes;
        bool changed = false;
        for (int z = 0; z < g.nz; ++z)
            for (int y = 0; y < g.ny; ++y)
                for (int x = 0; x < g.nx; ++x) {
                    const std::size_t i = index(x, y, z);
                    if (g.probes[i].valid) continue;
                    pathtrace::ProbeSh sum;
                    int n = 0;
                    for (int dz = -1; dz <= 1; ++dz)
                        for (int dy = -1; dy <= 1; ++dy)
                            for (int dx = -1; dx <= 1; ++dx) {
                                const int cx = x + dx, cy = y + dy, cz = z + dz;
                                if (cx < 0 || cy < 0 || cz < 0 ||
                                    cx >= g.nx || cy >= g.ny || cz >= g.nz)
                                    continue;
                                const pathtrace::ProbeSh& p =
                                    g.probes[index(cx, cy, cz)];
                                if (!p.valid) continue;
                                sum.sh0 += p.sh0;
                                sum.shX += p.shX;
                                sum.shY += p.shY;
                                sum.shZ += p.shZ;
                                ++n;
                            }
                    if (n == 0) continue;
                    const float inv = 1.0f / static_cast<float>(n);
                    next[i].sh0   = sum.sh0 * inv;
                    next[i].shX   = sum.shX * inv;
                    next[i].shY   = sum.shY * inv;
                    next[i].shZ   = sum.shZ * inv;
                    next[i].valid = true;
                    changed = true;
                }
        g.probes.swap(next);
        if (!changed) break;
    }
}

// Monte Carlo noise, evened out. A room lit through two windows or by a strip
// of emissive light is found by few of a probe's rays, and how many is luck:
// two neighbouring probes there differ by half their value, which on a wall
// reads as grey blotches a cell wide. Two passes of averaging each probe with
// the six beside it take most of that out -- only with those it can see and
// that see it back, by the same reach the lit shader trusts, so no light is
// carried through a wall. What is lost is detail finer than a cell, which the
// grid could not show anyway.
void smoothProbes(Grid& g) {
    const glm::vec3 cell = (g.hi - g.lo) / glm::vec3(static_cast<float>(g.nx),
                                                     static_cast<float>(g.ny),
                                                     static_cast<float>(g.nz));
    const int n[3] = {g.nx, g.ny, g.nz};
    const auto index = [&](const int c[3]) {
        return static_cast<std::size_t>((c[2] * g.ny + c[1]) * g.nx + c[0]);
    };
    const auto open = [](const pathtrace::ProbeSh& p) {
        const glm::vec3 m = glm::max(p.reachNeg, p.reachPos);
        return std::max(m.x, std::max(m.y, m.z)) > 0.0f;
    };
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<pathtrace::ProbeSh> next = g.probes;
        for (int z = 0; z < g.nz; ++z)
            for (int y = 0; y < g.ny; ++y)
                for (int x = 0; x < g.nx; ++x) {
                    const int c[3] = {x, y, z};
                    const pathtrace::ProbeSh& p = g.probes[index(c)];
                    if (!open(p)) continue;
                    pathtrace::ProbeSh sum;
                    sum.sh0 = p.sh0 * 2.0f;
                    sum.shX = p.shX * 2.0f;
                    sum.shY = p.shY * 2.0f;
                    sum.shZ = p.shZ * 2.0f;
                    float w = 2.0f;
                    for (int a = 0; a < 3; ++a)
                        for (int s = -1; s <= 1; s += 2) {
                            int o[3] = {x, y, z};
                            o[a] += s;
                            if (o[a] < 0 || o[a] >= n[a]) continue;
                            const pathtrace::ProbeSh& q = g.probes[index(o)];
                            const float there = (s < 0 ? p.reachNeg : p.reachPos)[a];
                            const float back  = (s < 0 ? q.reachPos : q.reachNeg)[a];
                            if (there < cell[a] || back < cell[a]) continue;
                            sum.sh0 += q.sh0;
                            sum.shX += q.shX;
                            sum.shY += q.shY;
                            sum.shZ += q.shZ;
                            w += 1.0f;
                        }
                    pathtrace::ProbeSh& out = next[index(c)];
                    out.sh0 = sum.sh0 / w;
                    out.shX = sum.shX / w;
                    out.shY = sum.shY / w;
                    out.shZ = sum.shZ / w;
                }
        g.probes.swap(next);
    }
}

} // namespace

// Laying a grid over a harvested scene is part of the bake: it reads the
// tracer's Scene (instances and all), which a shipped game never links.
Grid layout(const pathtrace::Scene& scene, const Settings& settings) {
    Grid g;
    // Instances included: a scene can be all placed copies and no world
    // triangles at all, and its grid still has to cover it.
    glm::vec3 lo, hi;
    if (!scene.bounds(lo, hi)) return g;

    if (settings.useBox) {
        // The author's box, as it is: they drew it round where the light matters.
        lo = glm::min(settings.boxLo, settings.boxHi);
        hi = glm::max(settings.boxLo, settings.boxHi);
    } else {
        const float pad = std::max(0.0f, settings.padding);
        lo -= glm::vec3(pad);
        hi += glm::vec3(pad);
        // Vertically the grid is cut to what a surface can actually sample: from a
        // little below the lowest geometry to a little above the highest. A racing
        // world is wide and shallow, and probes far over the tarmac are probes
        // nothing will ever look up.
        hi.y = (hi.y - pad) + std::max(0.0f, settings.headroom);
    }

    const glm::vec3 size = glm::max(hi - lo, glm::vec3(1.0f));
    const int res = std::clamp(settings.resolution, 2, 256);

    // Cells kept roughly cubic: the longest HORIZONTAL axis gets `res`, and the
    // others are scaled to match its cell size. Horizontal rather than longest
    // overall, because a scene with one tall tower in it should not spend its
    // whole budget on the tower.
    const float horizontal = std::max(size.x, size.z);
    float cell = horizontal / static_cast<float>(res);
    auto fit = [&] {
        g.nx = std::clamp(static_cast<int>(std::lround(size.x / cell)), 2, 256);
        g.ny = std::clamp(static_cast<int>(std::lround(size.y / cell)), 2, 64);
        g.nz = std::clamp(static_cast<int>(std::lround(size.z / cell)), 2, 256);
    };
    fit();

    // Over the budget: a bigger cell, on every axis alike. Scaling the COUNTS
    // instead kept a height already clipped to 64 shrinking with the others --
    // a villa baked at 256 across came out 0.47 m wide and 1.23 m tall a cell,
    // and the layer of probes over its roof, lit by the open sky, ran down the
    // top half metre of every wall upstairs as a bright band.
    while (g.nx * g.ny * g.nz > kMaxProbes) {
        cell *= 1.02f;
        fit();
    }

    g.lo = lo;
    g.hi = hi;
    g.probes.assign(static_cast<std::size_t>(g.count()), pathtrace::ProbeSh{});
    return g;
}


bool bake(Grid& grid, const pathtrace::Scene& scene, const Settings& settings,
          const std::function<bool(float)>& progress) {
    if (!grid.valid()) return false;

    std::vector<glm::vec3> points;
    points.reserve(static_cast<std::size_t>(grid.count()));
    for (int z = 0; z < grid.nz; ++z)
        for (int y = 0; y < grid.ny; ++y)
            for (int x = 0; x < grid.nx; ++x)
                points.push_back(grid.positionOf(x, y, z));

    pathtrace::BakeSettings b;
    b.rays       = std::max(8, settings.rays);
    b.maxBounces = std::max(1, settings.bounces);
    b.includeSun = false;   // see the header: the sun does not hold still

    bool cancelled = false;
    auto forward = [&](float p) {
        if (!progress) return true;
        const bool go = progress(p);
        if (!go) cancelled = true;
        return go;
    };

    grid.probes = pathtrace::bakeProbes(scene, points, b, forward);
    if (cancelled || grid.probes.size() != points.size()) {
        // A half-baked grid is worse than none: the finished half would light
        // its part of the world and the rest would go black, which reads as a
        // lighting bug rather than as an interrupted bake.
        grid.probes.clear();
        return false;
    }
    fillBuried(grid);
    smoothProbes(grid);
    return true;
}

} // namespace lightgrid
