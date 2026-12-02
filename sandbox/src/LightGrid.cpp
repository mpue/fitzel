#include "LightGrid.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>

#include <fitzel/asset/Vfs.hpp>
#include <fitzel/render/Renderer.hpp>

namespace lightgrid {
namespace {

// FGRID2 adds each probe's reach. A FGRID1 file still loads, as probes that see
// everything -- lit exactly as before reach existed, until it is baked again.
const char kMagic[6]   = {'F', 'G', 'R', 'I', 'D', '2'};
const char kMagicV1[6] = {'F', 'G', 'R', 'I', 'D', '1'};

} // namespace

glm::vec3 Grid::positionOf(int ix, int iy, int iz) const {
    const glm::vec3 n(static_cast<float>(nx), static_cast<float>(ny),
                      static_cast<float>(nz));
    const glm::vec3 t((static_cast<float>(ix) + 0.5f) / n.x,
                      (static_cast<float>(iy) + 0.5f) / n.y,
                      (static_cast<float>(iz) + 0.5f) / n.z);
    return lo + t * (hi - lo);
}

std::vector<float> Grid::channel(int c) const {
    std::vector<float> out(static_cast<std::size_t>(count()) * 4, 0.0f);
    for (int i = 0; i < count(); ++i) {
        const pathtrace::ProbeSh& p = probes[static_cast<std::size_t>(i)];
        const std::size_t o = static_cast<std::size_t>(i) * 4;
        out[o + 0] = p.sh0[c];
        out[o + 1] = p.shX[c];
        out[o + 2] = p.shY[c];
        out[o + 3] = p.shZ[c];
    }
    return out;
}

std::vector<float> Grid::reach() const {
    const glm::vec3 cell = (hi - lo) / glm::vec3(static_cast<float>(nx),
                                                 static_cast<float>(ny),
                                                 static_cast<float>(nz));
    auto steps = [](float metres, float cellSize) {
        return std::round(std::clamp(metres / std::max(cellSize, 1e-4f), 0.0f, 1.0f) * 31.0f);
    };
    std::vector<float> out(static_cast<std::size_t>(count()) * 4, 0.0f);
    for (int i = 0; i < count(); ++i) {
        const pathtrace::ProbeSh& p = probes[static_cast<std::size_t>(i)];
        const std::size_t o = static_cast<std::size_t>(i) * 4;
        for (int a = 0; a < 3; ++a)
            out[o + a] = steps(p.reachNeg[a], cell[a]) + 32.0f * steps(p.reachPos[a], cell[a]);
        // Buried: fillBuried has given it its neighbours' light by now, but it
        // still stands inside a wall, and neither side of that wall is its side.
        const glm::vec3 most = glm::max(p.reachNeg, p.reachPos);
        out[o + 3] = std::max(most.x, std::max(most.y, most.z)) > 0.0f ? 1.0f : 0.0f;
    }
    return out;
}

bool save(const Grid& grid, const std::filesystem::path& file) {
    if (!grid.valid()) return false;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary);
    if (!out) return false;

    out.write(kMagic, sizeof(kMagic));
    const int dims[3] = {grid.nx, grid.ny, grid.nz};
    out.write(reinterpret_cast<const char*>(dims), sizeof(dims));
    out.write(reinterpret_cast<const char*>(&grid.lo), sizeof(glm::vec3));
    out.write(reinterpret_cast<const char*>(&grid.hi), sizeof(glm::vec3));
    for (const pathtrace::ProbeSh& p : grid.probes) {
        const float v[18] = {p.sh0.x, p.sh0.y, p.sh0.z, p.shX.x, p.shX.y, p.shX.z,
                             p.shY.x, p.shY.y, p.shY.z, p.shZ.x, p.shZ.y, p.shZ.z,
                             p.reachNeg.x, p.reachNeg.y, p.reachNeg.z,
                             p.reachPos.x, p.reachPos.y, p.reachPos.z};
        out.write(reinterpret_cast<const char*>(v), sizeof(v));
    }
    return static_cast<bool>(out);
}

bool load(Grid& grid, const std::filesystem::path& file) {
    // Through the VFS: in an exported game the grid is an archive entry, and an
    // ifstream finds nothing there -- the scene then fell back to the HDRI's
    // ambient without a word, a different colour of light than it was baked
    // with (the scaper town went yellow in the export).
    const std::vector<std::uint8_t> bytes = fitzel::vfs::read(file.generic_string());
    std::size_t at = 0;
    auto take = [&](void* dst, std::size_t n) {
        if (bytes.size() - at < n) return false;
        std::memcpy(dst, bytes.data() + at, n);
        at += n;
        return true;
    };

    char magic[sizeof(kMagic)] = {};
    if (!take(magic, sizeof(magic))) return false;
    const bool withReach = std::memcmp(magic, kMagic, sizeof(kMagic)) == 0;
    if (!withReach && std::memcmp(magic, kMagicV1, sizeof(kMagicV1)) != 0) return false;

    int dims[3] = {0, 0, 0};
    if (!take(dims, sizeof(dims))) return false;
    Grid g;
    g.nx = dims[0]; g.ny = dims[1]; g.nz = dims[2];
    if (g.nx < 2 || g.ny < 2 || g.nz < 2) return false;
    // A cap on trust as much as on memory: this file may be older than the code
    // reading it, and a corrupt header should fail rather than allocate.
    if (static_cast<long long>(g.nx) * g.ny * g.nz > kMaxProbes) return false;

    if (!take(&g.lo, sizeof(glm::vec3)) || !take(&g.hi, sizeof(glm::vec3))) return false;
    g.probes.resize(static_cast<std::size_t>(g.count()));
    for (pathtrace::ProbeSh& p : g.probes) {
        float v[18] = {};
        if (!take(v, (withReach ? 18 : 12) * sizeof(float))) return false;
        p.sh0 = {v[0], v[1], v[2]};
        p.shX = {v[3], v[4], v[5]};
        p.shY = {v[6], v[7], v[8]};
        p.shZ = {v[9], v[10], v[11]};
        if (withReach) {
            p.reachNeg = {v[12], v[13], v[14]};
            p.reachPos = {v[15], v[16], v[17]};
        }
        p.valid = true;
    }
    grid = std::move(g);
    return true;
}

std::filesystem::path pathFor(const std::filesystem::path& scenePath) {
    if (scenePath.empty()) return {};
    return scenePath.parent_path() / "lightgrids" /
           (scenePath.stem().string() + ".fgrid");
}

void Runtime::upload() {
    if (!grid.valid()) {
        for (fitzel::Texture3D& t : tex) t = fitzel::Texture3D{};
        return;
    }
#ifdef __EMSCRIPTEN__
    // The browser's lit shader has room for one volume (FITZEL_WEB): the three
    // channels and the reach go into tex[0] one after another along z -- R, G,
    // B, reach -- which, GL's texel order being x fastest and z slowest, is just
    // the four arrays end to end.
    std::vector<float> all;
    for (int c = 0; c < 4; ++c) {
        const std::vector<float> ch = c < 3 ? grid.channel(c) : grid.reach();
        all.insert(all.end(), ch.begin(), ch.end());
    }
    tex[0] = fitzel::Texture3D::create(grid.nx, grid.ny, grid.nz * 4, all);
    tex[1] = fitzel::Texture3D{};
    tex[2] = fitzel::Texture3D{};
    tex[3] = fitzel::Texture3D{};
#else
    for (int c = 0; c < 3; ++c)
        tex[c] = fitzel::Texture3D::create(grid.nx, grid.ny, grid.nz,
                                           grid.channel(c));
    tex[3] = fitzel::Texture3D::create(grid.nx, grid.ny, grid.nz, grid.reach());
#endif
}

void Runtime::apply(fitzel::Renderer& renderer) const {
    const bool on = enabled && grid.valid() && tex[0].isValid();
    renderer.setLightGrid(on ? &tex[0] : nullptr, on ? &tex[1] : nullptr,
                          on ? &tex[2] : nullptr, on ? &tex[3] : nullptr,
                          grid.lo, grid.hi, intensity);
}

void Runtime::syncTo(const std::filesystem::path& scenePath,
                     fitzel::Renderer& renderer) {
    // Checked against the path every frame rather than hooked into the loader:
    // the grid belongs to the scene, and a single frame of the previous scene's
    // light lying over the new one is the kind of thing that gets hunted as a
    // lighting bug for an hour.
    const std::string key = scenePath.string();
    if (key != scene) {
        scene = key;
        grid  = Grid{};
        const std::filesystem::path f = pathFor(scenePath);
        if (!f.empty() && load(grid, f)) {
            char msg[128];
            std::snprintf(msg, sizeof(msg), "%d x %d x %d baked probes loaded",
                          grid.nx, grid.ny, grid.nz);
            status = msg;
        } else {
            status.clear();
        }
        upload();
    }
    apply(renderer);
}

} // namespace lightgrid
