#include "RoadSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <sstream>
#include <system_error>
#include <unordered_set>

#include <nlohmann/json.hpp>

#include <fitzel/asset/AssetDatabase.hpp>
#include <fitzel/asset/Vfs.hpp>
#include <fitzel/graphics/Shader.hpp>
#include <fitzel/world/Terrain.hpp>

#include "SandboxMath.hpp" // sampleSpline()

namespace {
// Roughly the distance between two centreline samples (sampleSpline aims for
// one every this many metres). Kept here because the corridor smoothing converts
// a metric sigma into a number of filter passes and needs the sample spacing to
// do it -- change it there and this must follow.
constexpr float kSampleStep = 2.0f;

// A road surface must be a colour/albedo map. We can't require "diff" in the
// name (the content folder's PNGs are all support maps and its albedos are .jpg,
// so that would hide every PNG); instead reject the known non-colour maps so
// custom jpg/png road textures still show up.
bool isRoadAlbedo(const std::string& filename) {
    const std::string ext = std::filesystem::path(filename).extension().string();
    if (ext != ".jpg" && ext != ".jpeg" && ext != ".png") return false;
    for (const char* tok : {"_nor", "_disp", "_spec", "_rough", "_ao", "_arm",
                            "_metal", "_height", "_bump", "_mask", "_gl",
                            "translucent", "billboar", "tree"})
        if (filename.find(tok) != std::string::npos) return false;
    return true;
}

// Baseline clearance kept between the graded ground and the asphalt, on top of
// the measured sub-cell bulge (see baseBulge).
constexpr float kRoadClear = 0.02f;

// How far the carriageway may be rolled about its centreline. Well short of
// vertical, because the cross-fall enters the corridor grading as a tangent and
// that has to stay finite -- and because a road that wants to go past this is
// asking to be a loop, which a ribbon over an XZ centreline cannot express at
// all (its surface would need two heights over one ground position).
constexpr float kMaxBankDeg = 60.0f;

// A corridor's blend is a smoothstep, whose steepest point is 1.5 times its
// mean slope: a side slope of 1:`batter` needs the blend that much wider.
constexpr float kBatterSpread = 1.5f;

// How far the base terrain bulges above its own linear interpolation on a `cell`
// grid, at the four edge midpoints around `p`. This is exactly the part of the
// ground the edit field cannot flatten away: the terrain mesh samples the deltas
// bilinearly but evaluates the base noise exactly, at vertices finer than the
// grid. Never negative -- a dip below the interpolation is harmless.
float baseBulge(const fitzel::TerrainSettings& s, glm::vec2 p, float cell) {
    const float h0 = terrainBaseHeight(s, p.x, p.y);
    float bulge = 0.0f;
    const glm::vec2 dirs[4] = {{cell, 0.0f}, {-cell, 0.0f},
                               {0.0f, cell}, {0.0f, -cell}};
    for (const glm::vec2& d : dirs) {
        const float hn = terrainBaseHeight(s, p.x + d.x, p.y + d.y);
        const float hm = terrainBaseHeight(s, p.x + d.x * 0.5f, p.y + d.y * 0.5f);
        bulge = std::max(bulge, hm - 0.5f * (h0 + hn));
    }
    return bulge;
}

// Low-pass a longitudinal profile in place, ends held (anchored to the terrain).
void smooth(std::vector<float>& prof, int passes) {
    std::vector<float> tmp = prof;
    for (int p = 0; p < passes; ++p) {
        for (std::size_t i = 1; i + 1 < prof.size(); ++i)
            tmp[i] = 0.5f * prof[i] + 0.25f * (prof[i - 1] + prof[i + 1]);
        std::swap(prof, tmp);
    }
}

// The tokens texture packs use to mark a normal map. "_gl" alone isn't enough --
// the OpenGL-vs-DirectX suffix rides along on other maps too.
const char* const kNormalTokens[] = {"_nor", "_normal", "_nrm", "normalgl"};

// A normal map, and one we can actually decode: EXR normal maps sit next to the
// PNGs in the content pack, but the texture loader wants an LDR image here.
bool isRoadNormal(const std::string& filename) {
    const std::string ext = std::filesystem::path(filename).extension().string();
    if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".tga") return false;
    std::string low = filename;
    std::transform(low.begin(), low.end(), low.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* tok : kNormalTokens)
        if (low.find(tok) != std::string::npos) return true;
    return false;
}

// Cumulative arc length along a sampled centreline, one entry per sample. What
// a junction is measured in: the sample spacing is not uniform (sampleSpline
// gives a short span at least six subdivisions), so anything that means "this
// far along the road" has to count metres rather than samples.
std::vector<float> arcLengths(const std::vector<glm::vec2>& center) {
    std::vector<float> arc(center.size(), 0.0f);
    for (std::size_t i = 1; i < center.size(); ++i)
        arc[i] = arc[i - 1] + glm::length(center[i] - center[i - 1]);
    return arc;
}

// Squared distance from point p to segment [a,b], plus the projection param t.
float distToSeg(glm::vec2 p, glm::vec2 a, glm::vec2 b, float& t) {
    const glm::vec2 ab = b - a;
    const float len2 = glm::dot(ab, ab);
    t = (len2 > 1e-8f) ? glm::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    const glm::vec2 proj = a + ab * t;
    return glm::dot(p - proj, p - proj);
}
} // namespace

RoadSystem::RoadSystem(fitzel::Shader& lit, fitzel::AssetDatabase& assetDb,
                       fitzel::TerrainStreamer& streamer, const std::string& texDir)
    : m_assetDb(assetDb), m_streamer(streamer), m_texDir(texDir), m_mat(lit),
      m_bridgeMat(lit), m_junctionMat(lit), m_lineMat(lit), m_settsMat(lit) {
    // uTint is written for the same reason as uRoadFade below: the shared lit
    // program keeps the last draw's tint otherwise.
    m_mat.set("uColorMode", 2).set("uTint", glm::vec3(1.0f));
    // Populate the picker from the built-in content textures (no project yet).
    refreshTextures(std::string());
    // Default surface. Loaded through the asset database (cached/deduplicated);
    // held as a shared handle so it stays alive while the material binds it.
    m_tex = m_assetDb.loadTexture(m_texDir + "/asphalt_02_diff_4k.jpg");
    if (m_tex) m_mat.setTexture("uTexture", *m_tex, 0);
    for (int i = 0; i < static_cast<int>(texFiles.size()); ++i)
        if (texFiles[i].find("asphalt") != std::string::npos) texSel = i;
    // ...and its grain, if the pack ships one. Asphalt is nearly flat shading
    // without it: a ribbon lit only by its geometry normal reads as painted-on.
    if (texSel >= 0 && texSel < static_cast<int>(texFiles.size())) {
        const std::string n = normalFor(texFiles[texSel]);
        if (!n.empty()) {
            setNormal(n);
            for (int i = 0; i < static_cast<int>(normFiles.size()); ++i)
                if (normFiles[i] == n) normSel = i;
        }
    }

    // No glow until the user asks for one, but the uniforms are written anyway so
    // the material never inherits another draw's emission (see the Renderer's
    // baseline note).
    applyEmission();

    // Bridges are cast concrete, and not user-selectable: a deck is structure, not
    // surface. uRoadFade is pinned off here on purpose -- the road turns the shared
    // lit program's edge fade on, and a material that never writes a uniform
    // inherits whatever the last one left in it.
    m_bridgeMat.set("uColorMode", 2).set("uRoadFade", 0.0f)
               .set("uTint", glm::vec3(1.0f));
    m_bridgeTex = m_assetDb.loadTexture(m_texDir + "/cracked_concrete_02_diff_4k.jpg");
    if (m_bridgeTex) m_bridgeMat.setTexture("uTexture", *m_bridgeTex, 0);

    // A junction apron is the same asphalt as the road, but it is not the road's
    // MESH: its UVs are world space, not across-and-along the carriageway. So it
    // gets its own material, pinned like the deck's -- uRoadFade in particular,
    // because the ribbon's edge fade is a function of the across-road u and would
    // dissolve the apron in stripes on any road that uses it.
    m_junctionMat.set("uColorMode", 2).set("uRoadFade", 0.0f)
                 .set("uTint", glm::vec3(1.0f));
    // The painted lines: road paint, a worn off-white rather than the white of
    // a fresh sheet, and the asphalt's grain under it (bound with the apron's,
    // see syncJunctionSurface) -- paint is a skin on the road, not a ribbon.
    m_lineMat.set("uColorMode", 0).set("uAlbedo", glm::vec3(0.72f, 0.72f, 0.69f))
             .set("uRoadFade", 0.0f).set("uTint", glm::vec3(1.0f));
    // The edge setts: granite, its own grain. Loaded whether or not a road has
    // any -- one small texture, shared through the asset database.
    m_settsMat.set("uColorMode", 2).set("uRoadFade", 0.0f).set("uTint", glm::vec3(1.0f));
    m_settsTex     = m_assetDb.loadTexture(m_texDir + "/setts_01_diff_1k.jpg");
    m_settsNormTex = m_assetDb.loadTexture(m_texDir + "/setts_01_nor_gl_1k.png");
    if (m_settsTex) m_settsMat.setTexture("uTexture", *m_settsTex, 0);
    if (m_settsNormTex) {
        m_settsMat.setTexture("uNormalMap", *m_settsNormTex, 1);
        m_settsMat.set("uHasNormalMap", 1).set("uNormalTopDown", m_settsNormTex->bottomUp() ? 0 : 1);
    }
    syncJunctionSurface();

    // Same reasoning as applyEmission above: no puddle map yet, but all three
    // materials say so themselves rather than inheriting it from a neighbour.
    applyWetness();
}

std::vector<std::shared_ptr<fitzel::Texture>> RoadSystem::heldTextures() const {
    std::vector<std::shared_ptr<fitzel::Texture>> out;
    for (const std::shared_ptr<fitzel::Texture>& t :
         {m_tex, m_normTex, m_emisTex, m_wetTex, m_junctionTex, m_junctionGlowTex,
          m_bridgeTex, m_settsTex, m_settsNormTex})
        if (t) out.push_back(t);
    return out;
}

void RoadSystem::syncJunctionSurface() {
    // Without an image of its own the apron follows the carriageway's surface --
    // it IS the carriageway where two of them meet, and asphalt that changed on
    // one and not the other would show as a patch. Re-bound from the road's own
    // handles rather than loaded again, so the two share one texture.
    const bool fitted = m_junctionTex != nullptr;
    if (fitted)         m_junctionMat.setTexture("uTexture", *m_junctionTex, 0);
    else if (m_tex)     m_junctionMat.setTexture("uTexture", *m_tex, 0);
    // The grain, but only while the apron is tiled like the road. A fitted image
    // spans the whole plate in one repeat of its UVs, and the road's normal map
    // stretched across ten metres of that is not grain, it is a smear.
    // The material only points at its textures: one let go is cleared here,
    // or every draw binds a destroyed texture.
    if (!fitted && m_normTex) m_junctionMat.setTexture("uNormalMap", *m_normTex, 1);
    else                      m_junctionMat.clearTexture("uNormalMap");
    m_junctionMat.set("uHasNormalMap", (!fitted && m_normTex) ? 1 : 0);
    m_junctionMat.set("uNormalTopDown", (m_normTex && !m_normTex->bottomUp()) ? 1 : 0);
    if (m_wetTex) m_junctionMat.setTexture("uWetMap", *m_wetTex, 4);
    else          m_junctionMat.clearTexture("uWetMap");
    // The lines lie on the ribbon's own UVs, so they take its grain and its
    // puddles as they are.
    if (m_normTex) m_lineMat.setTexture("uNormalMap", *m_normTex, 1);
    else           m_lineMat.clearTexture("uNormalMap");
    m_lineMat.set("uHasNormalMap", m_normTex ? 1 : 0);
    m_lineMat.set("uNormalTopDown", (m_normTex && !m_normTex->bottomUp()) ? 1 : 0);
    if (m_wetTex) m_lineMat.setTexture("uWetMap", *m_wetTex, 4);
    else          m_lineMat.clearTexture("uWetMap");
    if (m_wetTex) m_settsMat.setTexture("uWetMap", *m_wetTex, 4);
    else          m_settsMat.clearTexture("uWetMap");
    if (m_junctionGlowTex)
        m_junctionMat.setTexture("uEmissionMap", *m_junctionGlowTex, 3);
    else
        m_junctionMat.clearTexture("uEmissionMap");
    applyEmission();
}

void RoadSystem::setJunctionTex(const std::string& file) {
    junctionTex = file;
    if (file.empty()) m_junctionTex.reset();
    else if (auto t = m_assetDb.loadTexture(resolveTexPath(file))) m_junctionTex = t;
    syncJunctionSurface();
}

void RoadSystem::setJunctionGlow(const std::string& file) {
    junctionGlow = file;
    if (file.empty()) m_junctionGlowTex.reset();
    else if (auto t = m_assetDb.loadTexture(resolveTexPath(file)))
        m_junctionGlowTex = t;
    syncJunctionSurface();
}

void RoadSystem::refreshTextures(const std::string& projectDir) {
    // Remember the current selections so a project switch doesn't reset them.
    const std::string prevSel =
        (texSel >= 0 && texSel < static_cast<int>(texFiles.size()))
            ? texFiles[texSel] : std::string();
    const std::string prevNorm =
        (normSel >= 0 && normSel < static_cast<int>(normFiles.size()))
            ? normFiles[normSel] : std::string();

    const std::string prevEmis =
        (emisSel >= 0 && emisSel < static_cast<int>(emisFiles.size()))
            ? emisFiles[emisSel] : std::string();

    texFiles.clear();
    m_texPaths.clear();
    normFiles.clear();
    m_normPaths.clear();
    emisFiles.clear();
    m_emisPaths.clear();
    std::unordered_set<std::string> seen;     // dedupe by display name
    std::unordered_set<std::string> seenNorm;
    std::unordered_set<std::string> seenEmis;

    auto add = [&](const std::filesystem::path& p) {
        const std::string name = p.filename().string();
        const std::string ext = p.extension().string();
        const bool decodable = (ext == ".png" || ext == ".jpg" ||
                                ext == ".jpeg" || ext == ".tga");
        // Normal maps: EVERY image the loader can decode, not just the ones whose
        // name carries a known token. Packs name them anything -- "..._n.png",
        // "bump.png", "surface-normalmap.png" -- and a picker that silently drops
        // what it doesn't recognise leaves the author staring at a list that is
        // missing the exact file they can see on disk, with nothing to say why.
        // isRoadNormal still earns its keep below: it decides what is ALSO a
        // surface or a glow map, and it drives the automatic partner lookup in
        // normalFor(), which is where guessing belongs.
        if (decodable && seenNorm.insert(name).second) {
            normFiles.push_back(name);
            m_normPaths.push_back(p.generic_string());
        }
        // A file marked as a normal map is not offered as a surface or a glow.
        if (isRoadNormal(name)) return;
        // Any other image can serve as a glow map -- a hand-painted stripe, a
        // "_mask", a whole neon pattern -- so this list is deliberately wider
        // than the surface list, which only wants tileable colour maps.
        if (decodable && seenEmis.insert(name).second) {
            emisFiles.push_back(name);
            m_emisPaths.push_back(p.generic_string());
        }
        if (!isRoadAlbedo(name) || !seen.insert(name).second) return;
        texFiles.push_back(name);
        m_texPaths.push_back(p.generic_string());
    };

    // Built-in content textures (flat scan, as before). Through the VFS, so an
    // exported game lists what the archive holds -- the scene stores a texture by
    // NAME, and a name nothing resolves to is a road without a surface.
    for (const std::string& f : fitzel::vfs::listFiles(m_texDir, false))
        add(std::filesystem::path(f));
    // Project-local textures (recursive), so surfaces dropped into the open
    // project show up too. Names already present in content are kept (not shadowed).
    if (!projectDir.empty())
        for (const std::string& f : fitzel::vfs::listFiles(projectDir, true))
            add(std::filesystem::path(f));

    // Sort display names and keep the parallel path lists aligned.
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
    sortPair(texFiles, m_texPaths);
    sortPair(normFiles, m_normPaths);
    sortPair(emisFiles, m_emisPaths);

    // Restore the selections by name (else fall back: first surface, no normal).
    texSel = 0;
    for (int i = 0; i < static_cast<int>(texFiles.size()); ++i)
        if (texFiles[i] == prevSel) { texSel = i; break; }
    normSel = -1;
    for (int i = 0; i < static_cast<int>(normFiles.size()); ++i)
        if (normFiles[i] == prevNorm) { normSel = i; break; }
    emisSel = -1;
    for (int i = 0; i < static_cast<int>(emisFiles.size()); ++i)
        if (emisFiles[i] == prevEmis) { emisSel = i; break; }
    // A glow map that is no longer on disk (project switched away from it) has to
    // be dropped from the material too, or the road keeps glowing through a
    // texture the picker says isn't selected.
    if (emisSel < 0 && !prevEmis.empty()) setEmission(std::string());
}

std::string RoadSystem::normalFor(const std::string& file) const {
    // Swap the colour token for each normal token and see what the pack has:
    // asphalt_02_diff_4k.jpg -> asphalt_02_nor_gl_4k.png. Packs are consistent
    // about this, and it saves picking the obvious partner by hand every time.
    const std::string stem = std::filesystem::path(file).stem().string();
    for (const char* colour : {"_diff", "_diffuse", "_albedo", "_basecolor", "_col"}) {
        const std::size_t at = stem.find(colour);
        if (at == std::string::npos) continue;
        const std::string head = stem.substr(0, at);
        const std::string tail = stem.substr(at + std::strlen(colour));
        for (int i = 0; i < static_cast<int>(normFiles.size()); ++i) {
            // The picker's list holds every image (see refreshTextures), the
            // colour map itself included -- and asphalt_04_diff_4k sorts before
            // asphalt_04_nor_gl_4k, so the road got its own albedo as a normal
            // map and went black. Only what is named a normal map is a partner.
            if (!isRoadNormal(normFiles[i])) continue;
            const std::string ns = std::filesystem::path(normFiles[i]).stem().string();
            // Same pack (head) and same resolution/variant suffix (tail): the "4k"
            // in asphalt_02_nor_gl_4k has to match, or a 1k normal lands on a 4k
            // colour and the grain comes out the wrong size.
            if (ns.rfind(head, 0) == 0 && ns.size() >= tail.size() &&
                ns.compare(ns.size() - tail.size(), tail.size(), tail) == 0)
                return normFiles[i];
        }
    }
    return std::string();
}

std::string RoadSystem::crossingFor(const std::string& file) const {
    // Searched in the WIDE list, not the surface list: a junction sheet is a
    // painted image far more often than it is a tileable albedo, and the wide
    // list is the one that keeps those (see refreshTextures).
    const std::string stem = std::filesystem::path(file).stem().string();
    auto named = [&](const std::string& want) {
        for (const std::string& f : emisFiles)
            if (std::filesystem::path(f).stem().string() == want) return f;
        return std::string();
    };
    if (std::string hit = named(stem + "_crossing"); !hit.empty()) return hit;
    for (const char* colour : {"_diff", "_diffuse", "_albedo", "_basecolor", "_col"}) {
        const std::size_t at = stem.find(colour);
        if (at == std::string::npos) continue;
        // Keep the tail, so a 4k sheet lands on a 4k surface -- the same reason
        // normalFor matches it rather than taking the first partial hit.
        std::string hit = named(stem.substr(0, at) + "_crossing" +
                                stem.substr(at + std::strlen(colour)));
        if (!hit.empty()) return hit;
    }
    return std::string();
}

void RoadSystem::setNormal(const std::string& file) {
    if (file.empty()) {
        m_normTex.reset();
        m_mat.clearTexture("uNormalMap").set("uHasNormalMap", 0);
        syncJunctionSurface();
        normSel = -1;
        return;
    }
    std::string path;
    for (std::size_t i = 0; i < normFiles.size(); ++i)
        if (normFiles[i] == file) { path = m_normPaths[i]; break; }
    if (path.empty()) path = m_texDir + "/" + file;
    if (auto t = m_assetDb.loadTexture(path)) {
        m_normTex = t;
        m_mat.setTexture("uNormalMap", *m_normTex, 1); // unit 1: uTexture holds 0
        m_mat.set("uHasNormalMap", 1);
        m_mat.set("uNormalTopDown", m_normTex->bottomUp() ? 0 : 1);   // green's sign
        syncJunctionSurface();
    }
}

void RoadSystem::setEmission(const std::string& file) {
    if (file.empty()) {
        m_emisTex.reset();
        m_mat.clearTexture("uEmissionMap");
        emisSel = -1;
        applyEmission();
        return;
    }
    std::string path;
    for (std::size_t i = 0; i < emisFiles.size(); ++i)
        if (emisFiles[i] == file) { path = m_emisPaths[i]; break; }
    if (path.empty()) path = m_texDir + "/" + file;
    if (auto t = m_assetDb.loadTexture(path)) {
        m_emisTex = t;
        // Unit 3: 0 is the surface, 1 its normal map, 7 the shadow array -- the
        // same slot object materials use for their _Illum maps.
        m_mat.setTexture("uEmissionMap", *m_emisTex, 3);
    }
    applyEmission();
}

std::string RoadSystem::resolveTexPath(const std::string& name) const {
    const std::vector<std::string>* names[] = {&texFiles, &normFiles, &emisFiles};
    const std::vector<std::string>* paths[] = {&m_texPaths, &m_normPaths, &m_emisPaths};
    for (int l = 0; l < 3; ++l)
        for (std::size_t i = 0; i < names[l]->size() && i < paths[l]->size(); ++i)
            if ((*names[l])[i] == name) return (*paths[l])[i];
    return m_texDir + "/" + name;
}

void RoadSystem::setWetMap(const std::string& file) {
    wetMap = file;
    if (file.empty()) {
        m_wetTex.reset();
        m_mat.clearTexture("uWetMap");
        syncJunctionSurface();
        applyWetness();
        return;
    }
    if (auto t = m_assetDb.loadTexture(resolveTexPath(file))) {
        m_wetTex = t;
        // Unit 4: 0 is the surface, 1 its normal, 2 the env probe, 3 the glow
        // map, 7 the shadow array. (3..6 are terrain units, and the terrain is a
        // different material -- units only have to be unique within one draw.)
        m_mat.setTexture("uWetMap", *m_wetTex, 4);
        m_bridgeMat.setTexture("uWetMap", *m_wetTex, 4);
        m_junctionMat.setTexture("uWetMap", *m_wetTex, 4);
        m_lineMat.setTexture("uWetMap", *m_wetTex, 4);
        m_settsMat.setTexture("uWetMap", *m_wetTex, 4);
    }
    applyWetness();
}

void RoadSystem::applyWetness() {
    const int   has = m_wetTex ? 1 : 0;
    const float var = std::clamp(wetVar, 0.0f, 1.0f);
    // The ribbon's UVs run 0..width/texTile across and metres/texTile along (see
    // loft), so one factor undoes the asphalt's tiling and re-tiles in metres.
    // `wetStretch` then lowers the frequency ALONG the drive only, which is the
    // shape real puddles have: water runs down the grade and the traffic drags it,
    // so a patch ends up longer than it is wide. 1 keeps them round.
    const float s   = (wetTile > 1e-4f) ? texTile / wetTile : 1.0f;
    const float str = std::max(wetStretch, 0.05f);
    const glm::vec2 scale(s, s / str);
    // Where the carriageway sits in the ribbon's u, so the shader can put the
    // gutter at the kerbs and the ruts under the wheels rather than at whatever u
    // happens to be. u runs from 0 at the outer edge of the left lip, so the
    // carriageway starts at edgeReach() metres and spans `width` -- both divided
    // by texTile, because that is what loft does to every column.
    const float lipU  = (texTile > 1e-4f) ? edgeReach() / texTile : 0.0f;
    const float spanU = (width > 1e-4f && texTile > 1e-4f) ? texTile / width : 0.0f;
    // uWetReflect is written HERE and nowhere else: the renderer's baseline
    // clears it for every other draw, so the carriageway is the only thing in the
    // scene that mirrors when it is wet.
    const float refl = std::clamp(wetReflect, 0.0f, 1.0f);
    m_mat.set("uHasWetMap", has).set("uWetVar", var)
         .set("uWetMapScale", scale).set("uWetReflect", refl)
         .set("uWetShore", std::max(wetShore, 0.01f))
         .set("uWetLat", glm::vec2(lipU, spanU));
    // The deck is a different mesh with its own UVs (see roadbridge::build), so it
    // gets the noise but not the road-shaped pooling: a gutter placed by the
    // ribbon's u would land somewhere arbitrary on it. y = 0 is that switch.
    m_bridgeMat.set("uHasWetMap", has).set("uWetVar", var)
               .set("uWetMapScale", scale).set("uWetReflect", refl)
               .set("uWetShore", std::max(wetShore, 0.01f))
               .set("uWetLat", glm::vec2(0.0f, 0.0f));
    // The apron is asphalt and pools like it, but its UVs are world space rather
    // than across-and-along, so it takes the noise without the road-shaped
    // gutters -- the same bargain the deck makes one line up.
    m_junctionMat.set("uHasWetMap", has).set("uWetVar", var)
                 .set("uWetMapScale", scale).set("uWetReflect", refl)
                 .set("uWetShore", std::max(wetShore, 0.01f))
                 .set("uWetLat", glm::vec2(0.0f, 0.0f));
    // The paint is ON the ribbon's UVs: its puddles are the road's, gutters and all.
    m_lineMat.set("uHasWetMap", has).set("uWetVar", var)
             .set("uWetMapScale", scale).set("uWetReflect", refl)
             .set("uWetShore", std::max(wetShore, 0.01f))
             .set("uWetLat", glm::vec2(lipU, spanU));
    // The setts' UVs are metres of stone, not the ribbon's: the noise, no gutters.
    m_settsMat.set("uHasWetMap", has).set("uWetVar", var)
              .set("uWetMapScale", glm::vec2(1.0f / std::max(wetTile, 1e-3f)))
              .set("uWetReflect", refl).set("uWetShore", std::max(wetShore, 0.01f))
              .set("uWetLat", glm::vec2(0.0f, 0.0f));
}

void RoadSystem::applyEmission() {
    m_mat.set("uEmission", emission)
         .set("uEmissionStrength", std::max(emissionStrength, 0.0f))
         .set("uHasEmissionMap", m_emisTex ? 1 : 0);
    // The ribbon's own UVs run 0..width/texTile across and metres/texTile along
    // (see loft). Undo both so the glow map spans the carriageway exactly once
    // across -- a stripe at the centre of the image lands on the centre line --
    // and repeats every `emissionTile` metres along the drive.
    const float uScale = (width > 1e-4f) ? texTile / width : 1.0f;
    const float vScale = (emissionTile > 1e-4f) ? texTile / emissionTile : 1.0f;
    m_mat.set("uEmissionUVScale", glm::vec2(uScale, vScale));
    // The apron glows through its OWN map or not at all -- see junctionGlow. The
    // map is already fitted across the plate by the geometry, so the scale here
    // is 1: one repeat, which is the whole point of a fitted image.
    const bool jglow = m_junctionGlowTex != nullptr;
    m_junctionMat.set("uEmission", emission)
                 .set("uEmissionStrength", jglow ? std::max(emissionStrength, 0.0f)
                                                 : 0.0f)
                 .set("uHasEmissionMap", jglow ? 1 : 0)
                 .set("uEmissionUVScale", glm::vec2(1.0f));
    m_lineMat.set("uEmission", glm::vec3(0.0f)).set("uEmissionStrength", 0.0f)
             .set("uHasEmissionMap", 0);
    m_settsMat.set("uEmission", glm::vec3(0.0f)).set("uEmissionStrength", 0.0f)
              .set("uHasEmissionMap", 0);
}

void RoadSystem::setSurface(const std::string& file) {
    // Resolve the display name to a full path via the scanned list; fall back to
    // the content dir for names not in the list (e.g. a scene saved with a
    // texture that is no longer present, or loaded before the list is built).
    std::string path;
    for (std::size_t i = 0; i < texFiles.size(); ++i)
        if (texFiles[i] == file) { path = m_texPaths[i]; break; }
    if (path.empty()) path = m_texDir + "/" + file;
    if (auto t = m_assetDb.loadTexture(path)) {
        m_tex = t;
        m_mat.setTexture("uTexture", *m_tex, 0);
        syncJunctionSurface();
    }
}

void RoadSystem::crownAt(float off, float& w, float& s) const {
    const float half = width * 0.5f;
    w = 0.0f;
    s = 0.0f;
    if (half <= 1e-4f) return;
    if (oneway) {
        // One plane, high on the driver's left (the median's side), falling
        // across to the hard shoulder on the right. The section's positive
        // offsets are the driver's LEFT: `side` is up x forward.
        w = (glm::clamp(off, -half, half) + half) / width;
        s = -1.0f / width;
        return;
    }
    const float ridge = glm::clamp(0.5f * median, 0.0f, half - 0.5f);
    if (ridge > 1e-4f) {
        // The median level at the top, each carriageway a plane falling outward.
        const float r = std::fabs(off);
        if (r <= ridge) { w = 1.0f; return; }
        const float run = half - ridge;
        w = glm::clamp((half - r) / run, 0.0f, 1.0f);
        s = (off > 0.0f ? 1.0f : -1.0f) / run;
        return;
    }
    // The rounded roof: a parabola, its fall to each edge twice its mean.
    const float q = glm::clamp(off / half, -1.0f, 1.0f);
    w = 1.0f - q * q;
    s = 2.0f * q / half;
}

float RoadSystem::crownTop() const {
    const float half = width * 0.5f;
    if (oneway) return std::max(crown, 0.0f) * 0.01f * width;
    const float ridge = glm::clamp(0.5f * median, 0.0f, half - 0.5f);
    if (ridge > 1e-4f) return std::max(crown, 0.0f) * 0.01f * (half - ridge);
    return std::max(crown, 0.0f) * 0.01f * half;
}

float RoadSystem::laneEnd() const {
    if (lanes <= 0) return 0.0f;
    const float run = std::max(laneWidth, 1.0f) * static_cast<float>(lanes);
    if (oneway) return width * 0.5f - 0.75f - run;   // measured out to the right: negative
    return glm::clamp(0.5f * median, 0.0f, std::max(width * 0.5f - 0.5f, 0.0f)) + run;
}

const char* RoadSystem::kindName(Kind k) {
    switch (k) {
    case Kind::Custom:   return "Custom";
    case Kind::Country:  return "Country road";
    case Kind::Street:   return "Town street";
    case Kind::Lane:     return "Village lane";
    case Kind::Motorway: return "Autobahn";
    default:             return "?";
    }
}

void RoadSystem::applyKind(Kind k) {
    kind = k;
    if (k == Kind::Custom) return;   // the knobs as they stand ARE the road
    // What every kind but the Autobahn shares: one carriageway, following the
    // ground, meeting other roads on the level, on ordinary bridges.
    edgeWidth  = 0.0f;
    edgeDrop   = 0.3f;
    median     = 0.0f;
    oneway     = false;
    lanes      = 0;
    maxGrade   = 0.0f;
    batter     = 0.0f;
    bed        = 0.0f;
    setts      = 0.0f;
    crown      = 2.5f;
    junctionStyle.enabled = true;
    bridgeStyle = roadbridge::Params{};
    switch (k) {
    case Kind::Country:
        // A Landstrasse: roof profile, edge lines and the centre line dashed
        // 6 m on, 12 off -- what the world generator lays between its places.
        width    = 7.0f;
        grade    = 0.7f;    // flatter than the ground...
        shoulder = 6.0f;    // ...and blended well into it
        lines    = kLineCentre | kLineEdges;
        dash     = 6.0f;
        break;
    case Kind::Street:
        // A town's through street: the centre line dashed 3 on, 6 off.
        width    = 7.0f;
        grade    = 0.5f;
        shoulder = 2.5f;
        lines    = kLineCentre;
        dash     = 3.0f;
        break;
    case Kind::Lane:
        // A village lane: narrow, unpainted, edged with two rows of setts.
        width    = 4.5f;
        grade    = 0.5f;
        shoulder = 2.5f;
        lines    = 0;
        setts    = 0.24f;
        break;
    case Kind::Motorway:
        // An Autobahn of two lanes a direction, after the German standard
        // section (RQ 31): 3.75 m lanes, a hard shoulder of about three metres,
        // 3.5 m of median between the inner edge lines with a concrete step
        // barrier in it, 25.5 m of asphalt across. A grade line of at most 4 %
        // through the land (crests and sags rounded off), its cuttings and
        // banks at 1:1.5 behind a 1.5 m verge; it meets no road on the level,
        // and its viaducts stand on two columns per pier line under a deep deck.
        width      = 25.5f;
        median     = 3.5f;
        medianWall = true;
        lanes      = 2;
        laneWidth  = 3.75f;
        lines      = kLineCentre | kLineEdges;
        dash       = 6.0f;
        grade      = 0.9f;
        maxGrade   = 4.0f;
        batter     = 1.5f;
        shoulder   = 4.0f;
        bed        = 1.5f;
        junctionStyle.enabled = false;
        bridgeStyle.deckThick   = 2.2f;
        bridgeStyle.overhang    = 0.6f;
        bridgeStyle.pierSpacing = 36.0f;
        bridgeStyle.pierWidth   = 2.4f;
        bridgeStyle.pierCols    = 2;
        bridgeStyle.abutment    = 8.0f;
        break;
    default:
        break;
    }
    needsBuild = true;
}

void RoadSystem::copyLookFrom(const RoadSystem& o) {
    if (&o == this) return;
    // Everything goes by NAME, not by index: each road scans its own picker
    // lists, and two roads need not have listed the same files in the same order.
    auto nameAt = [](const std::vector<std::string>& files, int sel) {
        return (sel >= 0 && sel < static_cast<int>(files.size())) ? files[sel] : std::string();
    };
    auto indexOf = [](const std::vector<std::string>& files, const std::string& f) {
        for (int i = 0; i < static_cast<int>(files.size()); ++i)
            if (files[i] == f) return i;
        return -1;
    };

    const std::string surf = nameAt(o.texFiles, o.texSel);
    if (!surf.empty()) {
        setSurface(surf);
        const int i = indexOf(texFiles, surf);
        if (i >= 0) texSel = i;
    }
    const std::string nrm = nameAt(o.normFiles, o.normSel);
    setNormal(nrm);                      // "" clears it
    normSel = nrm.empty() ? -1 : indexOf(normFiles, nrm);
    texTile   = o.texTile;
    fadeWidth = o.fadeWidth;

    emission         = o.emission;
    emissionStrength = o.emissionStrength;
    emissionTile     = o.emissionTile;
    const std::string glow = nameAt(o.emisFiles, o.emisSel);
    setEmission(glow);                   // also re-applies the glow uniforms
    emisSel = glow.empty() ? -1 : indexOf(emisFiles, glow);

    rainRings  = o.rainRings;
    wetness    = o.wetness;
    wetTile    = o.wetTile;
    wetVar     = o.wetVar;
    wetShore   = o.wetShore;
    wetStretch = o.wetStretch;
    wetReflect = o.wetReflect;
    setWetMap(o.wetMap);                 // also re-applies the wet uniforms

    setJunctionTex(o.junctionTex);
    setJunctionGlow(o.junctionGlow);
}

void RoadSystem::insertPoint(int at, glm::vec2 p, float lift, float bank) {
    at = std::clamp(at, 0, static_cast<int>(roadPts.size()));
    ptLift.resize(roadPts.size(), 0.0f); // heal a short array before indexing it
    ptBank.resize(roadPts.size(), 0.0f);
    roadPts.insert(roadPts.begin() + at, p);
    ptLift.insert(ptLift.begin() + at, lift);
    ptBank.insert(ptBank.begin() + at, bank);
    needsBuild = true;
}

void RoadSystem::erasePoint(int at) {
    if (at < 0 || at >= static_cast<int>(roadPts.size())) return;
    ptLift.resize(roadPts.size(), 0.0f);
    ptBank.resize(roadPts.size(), 0.0f);
    roadPts.erase(roadPts.begin() + at);
    ptLift.erase(ptLift.begin() + at);
    ptBank.erase(ptBank.begin() + at);
    needsBuild = true;
}

void RoadSystem::clearPoints() {
    roadPts.clear();
    ptLift.clear();
    ptBank.clear();
    needsBuild = true;
}

float RoadSystem::liftOf(int i) const {
    return (i >= 0 && i < static_cast<int>(ptLift.size())) ? ptLift[i] : 0.0f;
}

void RoadSystem::setLift(int i, float lift) {
    if (i < 0 || i >= static_cast<int>(roadPts.size())) return;
    ptLift.resize(roadPts.size(), 0.0f);
    ptLift[i] = lift;
    needsBuild = true;
}

float RoadSystem::bankOf(int i) const {
    return (i >= 0 && i < static_cast<int>(ptBank.size())) ? ptBank[i] : 0.0f;
}

void RoadSystem::setBank(int i, float deg) {
    if (i < 0 || i >= static_cast<int>(roadPts.size())) return;
    ptBank.resize(roadPts.size(), 0.0f);
    // Clamped well short of vertical: the cross-fall is applied as a tangent in
    // the corridor grading, and it has to stay finite. A road that wants to go
    // past this is asking to be a loop, which this model cannot express.
    ptBank[i] = std::clamp(deg, -kMaxBankDeg, kMaxBankDeg);
    needsBuild = true;
}

void RoadSystem::save(nlohmann::json& j) const {
    // Control points as a compact "x z x z ..." blob rather than an array of pairs:
    // a road is hundreds of points and this keeps the scene file readable.
    std::ostringstream rs;
    rs.precision(7);
    for (const glm::vec2& p : roadPts) rs << p.x << ' ' << p.y << ' ';
    // Heights ride in their own blob rather than as a third number per point, so
    // a scene written here still loads in a build that predates them.
    std::ostringstream ls;
    ls.precision(4);
    for (std::size_t i = 0; i < roadPts.size(); ++i) ls << liftOf(static_cast<int>(i)) << ' ';
    // Cross-fall rides in its own blob for the same reason the heights do: a
    // scene written here still loads in a build that predates banking.
    std::ostringstream bs;
    bs.precision(4);
    for (std::size_t i = 0; i < roadPts.size(); ++i) bs << bankOf(static_cast<int>(i)) << ' ';

    nlohmann::json bridges_ = nlohmann::json::array();
    for (const BridgeSpec& b : bridges) bridges_.push_back({b.a, b.b});
    nlohmann::json tunnels_ = nlohmann::json::array();
    for (const BridgeSpec& t : tunnels) tunnels_.push_back({t.a, t.b});

    nlohmann::json loops_ = nlohmann::json::array();
    for (const roadloop::Spec& l : loops)
        loops_.push_back({{"a", l.a}, {"b", l.b}, {"radius", l.radius}});

    nlohmann::json side_ = nlohmann::json::array();
    for (const roadside::Line& l : sideLines)
        side_.push_back({
            {"enabled",  l.enabled},
            {"kind",     static_cast<int>(l.kind)},
            {"model",    l.model},
            {"side",     l.side},
            {"onRoad",   l.onRoad},
            {"offset",   l.offset},
            {"spacing",  l.spacing},
            {"lift",     l.lift},
            {"sink",     l.sink},
            {"yaw",      l.yaw},
            {"scale",    l.scale},
            {"faceRoad", l.faceRoad},
            {"knockable",l.knockable},
            {"mass",     l.mass},
        });

    // Decals. One object per rule; the patches they produce are derived and never
    // written, exactly like the side objects above.
    nlohmann::json decals_ = nlohmann::json::array();
    for (const roaddecal::Decal& d : decals)
        decals_.push_back({
            {"enabled", d.enabled},
            {"texture", d.texture},
            {"dist",    d.dist},
            {"offset",  d.offset},
            {"length",  d.length},
            {"width",   d.width},
            {"repeat",  d.repeat},
            {"spacing", d.spacing},
            {"spin",    d.spin},
            {"blend",   static_cast<int>(d.blend)},
            {"opacity", d.opacity},
            {"cutoff",  d.cutoff},
            {"tint",    {d.tint.r, d.tint.g, d.tint.b}},
            {"glow",    {d.glow.r, d.glow.g, d.glow.b}},
            {"glowStrength", d.glowStrength},
            {"lift",    d.lift},
        });

    // City biomes. One object per biome; the buildings they produce are derived
    // and never written -- the whole point of CityGen (a four-hundred-tower
    // district costs these few hundred bytes in the scene file).
    nlohmann::json city_ = nlohmann::json::array();
    for (const city::Biome& b : biomes) {
        nlohmann::json mix = nlohmann::json::array();
        for (int i = 0; i < city::kStyleCount; ++i) mix.push_back(b.styleMix[i]);
        city_.push_back({
            {"enabled", b.enabled},   {"name", b.name},
            {"from", b.from},         {"to", b.to},          {"blend", b.blend},
            {"side", b.side},
            {"setback", b.setback},   {"setbackVar", b.setbackVar},
            {"frontage", b.frontage}, {"frontageVar", b.frontageVar},
            {"gap", b.gap},
            {"depth", b.depth},       {"depthVar", b.depthVar},
            {"fill", b.fill},
            {"blockLength", b.blockLength}, {"blockGap", b.blockGap},
            {"maxSlope", b.maxSlope}, {"maxDrop", b.maxDrop},
            {"floorsMin", b.floorsMin}, {"floorsMax", b.floorsMax},
            {"floorHeight", b.floorHeight},
            {"skylineScale", b.skylineScale}, {"skylineBias", b.skylineBias},
            {"twist", b.twist},
            {"styleMix", mix},
            {"skywayEvery", b.skywayEvery}, {"skywayHeight", b.skywayHeight},
            {"skywayWidth", b.skywayWidth}, {"signChance", b.signChance},
            {"palette", b.palette},
            {"glassTint", {b.glassTint.r, b.glassTint.g, b.glassTint.b}},
            {"frameTint", {b.frameTint.r, b.frameTint.g, b.frameTint.b}},
            {"accentColor", {b.accentColor.r, b.accentColor.g, b.accentColor.b}},
            {"baseTint", {b.baseTint.r, b.baseTint.g, b.baseTint.b}},
            {"accentStrength", b.accentStrength},
            {"neon", b.neon}, {"collider", b.collider}, {"seed", b.seed},
            {"weathering", b.weathering}, {"grime", b.grime},
            {"clutter", b.clutter}, {"clutterVar", b.clutterVar},
            {"deadNeon", b.deadNeon}, {"windowLit", b.windowLit},
            {"windowColor", {b.windowColor.r, b.windowColor.g, b.windowColor.b}},
        });
    }

    j = {
        {"name",      name},
        {"points",    rs.str()},
        {"lifts",     ls.str()},
        {"banks",     bs.str()},
        {"closed",    closed},
        {"enabled",   enabled},
        {"width",     width},
        {"edgeWidth", edgeWidth},
        {"edgeAngle", edgeAngle},
        {"texTile",   texTile},
        {"fadeWidth", fadeWidth},
        {"rainRings", rainRings},
        {"wetness",   wetness},
        {"wetMap",    wetMap},
        {"wetTile",   wetTile},
        {"wetVar",    wetVar},
        {"wetShore",  wetShore},
        {"wetStretch", wetStretch},
        {"wetReflect", wetReflect},
        {"grade",     grade},
        {"shoulder",  shoulder}, {"bed", bed},
        {"crown",     crown}, {"edgeDrop", edgeDrop},
        {"lines",     lines}, {"dash", dash}, {"setts", setts},
        // The surface goes by name, not index: the texture list is rebuilt from
        // disk each run, so an index would point somewhere else next time.
        {"surface",   (texSel >= 0 && texSel < static_cast<int>(texFiles.size()))
                          ? texFiles[texSel] : std::string()},
        {"normal",    (normSel >= 0 && normSel < static_cast<int>(normFiles.size()))
                          ? normFiles[normSel] : std::string()},
        {"glowMap",   (emisSel >= 0 && emisSel < static_cast<int>(emisFiles.size()))
                          ? emisFiles[emisSel] : std::string()},
        {"glow",      {emission.r, emission.g, emission.b}},
        {"glowStrength", emissionStrength},
        {"glowTile",     emissionTile},
        {"bridges",   bridges_},
        {"tunnels",   tunnels_},
        {"tunnelStyle", {
            {"clearHeight", tunnelStyle.clearHeight},
            {"sideClear",   tunnelStyle.sideClear},
            {"skirt",       tunnelStyle.skirt},
            {"portal",      tunnelStyle.portal},
            {"abutment",    tunnelStyle.abutment},
        }},
        {"loops",     loops_},
        {"bridgeStyle", {
            {"deckThick",   bridgeStyle.deckThick},
            {"overhang",    bridgeStyle.overhang},
            {"railHeight",  bridgeStyle.railHeight},
            {"railWidth",   bridgeStyle.railWidth},
            {"pierSpacing", bridgeStyle.pierSpacing},
            {"pierWidth",   bridgeStyle.pierWidth},
            {"abutment",    bridgeStyle.abutment},
        }},
        {"junctionStyle", {
            {"enabled",     junctionStyle.enabled},
            {"clearance",   junctionStyle.clearance},
            {"blend",       junctionStyle.blend},
            {"margin",      junctionStyle.margin},
            {"minAngleDeg", junctionStyle.minAngleDeg},
        }},
        // By NAME, like every other texture on the road: the picker lists are
        // rescanned each run, so an index would not survive a project change.
        {"junctionTex",  junctionTex},
        {"junctionGlow", junctionGlow},
        {"sideObjects", side_},
        {"decals",      decals_},
        {"cityEnabled", cityEnabled},
        {"cityBudget",  cityBudget},
        {"cityRange",   cityRange},
        {"cityMinPixels", cityMinPixels},
        {"biomes",      city_},
    };
    // Only written for a street the town generator laid, so every road saved
    // before towns existed (and every hand-drawn one since) stays byte-identical.
    if (cityId != 0) j["town"] = cityId;
    // The same for the kind, the lanes and the grade line: only where a road
    // has them.
    if (kind != Kind::Custom) j["kind"] = static_cast<int>(kind);
    if (median > 0.0f) { j["median"] = median; j["medianWall"] = medianWall; }
    if (oneway) j["oneway"] = true;
    if (lanes > 0) { j["lanes"] = lanes; j["laneWidth"] = laneWidth; }
    if (maxGrade > 0.0f) j["maxGrade"] = maxGrade;
    if (batter > 0.0f) j["batter"] = batter;
    if (bridgeStyle.pierCols != 1) j["bridgeStyle"]["pierCols"] = bridgeStyle.pierCols;
}

void RoadSystem::load(const nlohmann::json& j) {
    // Every field defaults to what a fresh road has, so a scene saved before a
    // param existed loads as the road it was built as.
    //
    // The name is one of those: a scene from before roads were plural has none,
    // and comes back "" so RoadSet can number it by position instead.
    name = j.value("name", std::string());
    cityId = j.value("town", 0);
    roadPts.clear();
    ptLift.clear();
    if (j.contains("points") && j["points"].is_string()) {
        std::istringstream rs(j["points"].get<std::string>());
        glm::vec2 p;
        while (rs >> p.x >> p.y) roadPts.push_back(p);
    }
    if (j.contains("lifts") && j["lifts"].is_string()) {
        std::istringstream ls(j["lifts"].get<std::string>());
        float h;
        while (ls >> h) ptLift.push_back(h);
    }
    ptBank.clear();
    if (j.contains("banks") && j["banks"].is_string()) {
        std::istringstream bs(j["banks"].get<std::string>());
        float b;
        while (bs >> b) ptBank.push_back(b);
    }
    // A scene from before heights or banking (or a truncated/overlong blob) is
    // filled out to match the points, so nothing downstream has to bounds-check
    // the triple.
    ptLift.resize(roadPts.size(), 0.0f);
    ptBank.resize(roadPts.size(), 0.0f);
    closed    = j.value("closed",    false);
    enabled   = j.value("enabled",   true);
    width     = j.value("width",     5.0f);
    // 0 for a road saved before raised edges existed -- it loads flat, as it was.
    edgeWidth = j.value("edgeWidth", 0.0f);
    edgeAngle = j.value("edgeAngle", 35.0f);
    texTile   = j.value("texTile",   8.0f);
    fadeWidth = j.value("fadeWidth", 0.0f);
    rainRings = j.value("rainRings", 1.0f);
    // 0 for a road saved before its own wetness existed: dry unless it rains.
    wetness   = j.value("wetness",   0.0f);
    // ...and an even sheen for one saved before the puddle map existed.
    wetTile   = j.value("wetTile",   26.0f);
    wetVar    = j.value("wetVar",     0.0f);
    // Roads saved before the puddles had shores load with the shape the first
    // version had: a soft edge and no stretch along the drive.
    wetShore   = j.value("wetShore",   0.18f);
    wetStretch = j.value("wetStretch", 1.0f);
    wetReflect = j.value("wetReflect", 0.45f);
    setWetMap(j.value("wetMap", std::string())); // loads it + applies the uniforms
    grade     = j.value("grade",     0.55f);
    shoulder  = j.value("shoulder",  3.0f);
    bed       = j.value("bed",       0.0f);
    // A road saved before its section had a shape is flat and unpainted, as it
    // was -- but its edge rolls into the ground like any other's: that is no
    // look the author chose, it is the gap the old ribbon left under its edge.
    crown     = j.value("crown",     0.0f);
    edgeDrop  = j.value("edgeDrop",  0.3f);
    lines     = j.value("lines",     0);
    dash      = j.value("dash",      3.0f);
    setts     = j.value("setts",     0.0f);
    // One carriageway, no lanes, following the ground: every road saved before
    // the Autobahn.
    const int k = j.value("kind", 0);
    kind       = (k >= 0 && k < static_cast<int>(Kind::Count)) ? static_cast<Kind>(k) : Kind::Custom;
    median     = j.value("median",     0.0f);
    medianWall = j.value("medianWall", true);
    oneway     = j.value("oneway",     false);
    lanes      = j.value("lanes",      0);
    laneWidth  = j.value("laneWidth",  3.75f);
    maxGrade   = j.value("maxGrade",   0.0f);
    batter     = j.value("batter",     0.0f);

    const std::string surf = j.value("surface", std::string());
    if (!surf.empty()) {
        setSurface(surf);
        for (int i = 0; i < static_cast<int>(texFiles.size()); ++i)
            if (texFiles[i] == surf) texSel = i;
    }

    // Normal map. Absent in scenes saved before it existed -- those get the one
    // that matches their surface, which is what they would have picked anyway.
    // An explicit "" means the user cleared it, and that is honoured.
    if (const auto n = j.find("normal"); n != j.end()) {
        const std::string nf = n->get<std::string>();
        setNormal(nf);
        for (int i = 0; i < static_cast<int>(normFiles.size()); ++i)
            if (normFiles[i] == nf) normSel = i;
    } else if (!surf.empty()) {
        const std::string nf = normalFor(surf);
        if (!nf.empty()) {
            setNormal(nf);
            for (int i = 0; i < static_cast<int>(normFiles.size()); ++i)
                if (normFiles[i] == nf) normSel = i;
        }
    }

    // Glow. Absent in scenes saved before it existed, and its default strength is
    // 0 -- so an older track loads exactly as dark as it was built.
    emissionStrength = j.value("glowStrength", 0.0f);
    emissionTile     = j.value("glowTile",     40.0f);
    emission         = glm::vec3(1.0f);
    if (const auto g = j.find("glow"); g != j.end() && g->is_array() && g->size() == 3)
        emission = glm::vec3((*g)[0].get<float>(), (*g)[1].get<float>(),
                             (*g)[2].get<float>());
    setEmission(j.value("glowMap", std::string())); // also (re)applies the uniforms
    for (int i = 0; i < static_cast<int>(emisFiles.size()); ++i)
        if (emisFiles[i] == j.value("glowMap", std::string())) emisSel = i;

    // Bridges are absent from scenes saved before they existed -- those roads
    // simply have none, which is exactly how they were built.
    tunnels.clear();
    if (j.contains("tunnels") && j["tunnels"].is_array())
        for (const auto& t : j["tunnels"])
            if (t.is_array() && t.size() == 2)
                tunnels.push_back({t[0].get<int>(), t[1].get<int>()});
    const roadtunnel::Params td;
    tunnelStyle = td;
    if (const auto st = j.find("tunnelStyle"); st != j.end()) {
        tunnelStyle.clearHeight = st->value("clearHeight", td.clearHeight);
        tunnelStyle.sideClear   = st->value("sideClear",   td.sideClear);
        tunnelStyle.skirt       = st->value("skirt",       td.skirt);
        tunnelStyle.portal      = st->value("portal",      td.portal);
        tunnelStyle.abutment    = st->value("abutment",    td.abutment);
    }

    bridges.clear();
    if (j.contains("bridges") && j["bridges"].is_array())
        for (const auto& b : j["bridges"])
            if (b.is_array() && b.size() == 2)
                bridges.push_back({b[0].get<int>(), b[1].get<int>()});

    // Loops. Absent in scenes saved before they existed -> none, which is how
    // those roads drove.
    loops.clear();
    if (const auto lj = j.find("loops"); lj != j.end() && lj->is_array())
        for (const auto& e : *lj) {
            roadloop::Spec sp;
            sp.a      = e.value("a", 0);
            sp.b      = e.value("b", 0);
            sp.radius = e.value("radius", 12.0f);
            loops.push_back(sp);
        }

    const roadbridge::Params bd;
    bridgeStyle = bd;
    if (const auto st = j.find("bridgeStyle"); st != j.end()) {
        bridgeStyle.deckThick   = st->value("deckThick",   bd.deckThick);
        bridgeStyle.overhang    = st->value("overhang",    bd.overhang);
        bridgeStyle.railHeight  = st->value("railHeight",  bd.railHeight);
        bridgeStyle.railWidth   = st->value("railWidth",   bd.railWidth);
        bridgeStyle.pierSpacing = st->value("pierSpacing", bd.pierSpacing);
        bridgeStyle.pierWidth   = st->value("pierWidth",   bd.pierWidth);
        bridgeStyle.abutment    = st->value("abutment",    bd.abutment);
        bridgeStyle.pierCols    = st->value("pierCols",    bd.pierCols);
    }

    // Junctions. Absent in every scene saved before they existed, and the
    // defaults are deliberately what those scenes should get: a figure-of-eight
    // drawn back then was drivable, so its two branches already clear the 2.5 m
    // that keeps a crossing an over/under, and it loads unchanged. Two roads that
    // genuinely met on the level did not work before this and will now.
    const roadjunction::Params jd;
    junctionStyle = jd;
    if (const auto st = j.find("junctionStyle"); st != j.end()) {
        junctionStyle.enabled     = st->value("enabled",     jd.enabled);
        junctionStyle.clearance   = st->value("clearance",   jd.clearance);
        junctionStyle.blend       = st->value("blend",       jd.blend);
        junctionStyle.margin      = st->value("margin",      jd.margin);
        junctionStyle.minAngleDeg = st->value("minAngleDeg", jd.minAngleDeg);
    }
    // The junction's own sheet, on the same tri-state as the normal map above:
    // absent (a scene from before this existed) means take the one that matches
    // the carriageway by name, which is what the author would have picked; an
    // explicit "" means they chose plain asphalt, and that is honoured.
    if (const auto jt = j.find("junctionTex"); jt != j.end() && jt->is_string())
        setJunctionTex(jt->get<std::string>());
    else
        setJunctionTex(crossingFor(surf));
    setJunctionGlow(j.value("junctionGlow", std::string()));

    // Side objects. Absent in scenes saved before they existed -> none, which is
    // how those roads looked. Each field defaults to its Kind's preset, so a blob
    // written by an older/leaner build still loads as a sensible line.
    sideLines.clear();
    if (const auto so = j.find("sideObjects"); so != j.end() && so->is_array())
        for (const auto& e : *so) {
            roadside::Line l =
                roadside::preset(static_cast<roadside::Kind>(e.value("kind", 0)));
            l.enabled  = e.value("enabled",  l.enabled);
            l.model    = e.value("model",    std::string());
            l.side     = e.value("side",     l.side);
            l.onRoad   = e.value("onRoad",   l.onRoad);
            l.offset   = e.value("offset",   l.offset);
            l.spacing  = e.value("spacing",  l.spacing);
            l.lift     = e.value("lift",     l.lift);
            l.sink     = e.value("sink",     l.sink);
            l.yaw       = e.value("yaw",       l.yaw);
            l.scale     = e.value("scale",     l.scale);
            l.faceRoad  = e.value("faceRoad",  l.faceRoad);
            l.knockable = e.value("knockable", l.knockable);
            l.mass      = e.value("mass",      l.mass);
            sideLines.push_back(std::move(l));
        }

    // Decals. Absent in scenes saved before they existed -> none, which is how
    // those roads looked. Every field falls back to a default Decal's.
    decals.clear();
    if (const auto dc = j.find("decals"); dc != j.end() && dc->is_array())
        for (const auto& e : *dc) {
            roaddecal::Decal d;
            d.enabled = e.value("enabled", d.enabled);
            d.texture = e.value("texture", std::string());
            d.dist    = e.value("dist",    d.dist);
            d.offset  = e.value("offset",  d.offset);
            d.length  = e.value("length",  d.length);
            d.width   = e.value("width",   d.width);
            d.repeat  = e.value("repeat",  d.repeat);
            d.spacing = e.value("spacing", d.spacing);
            d.spin    = e.value("spin",    d.spin);
            d.blend   = static_cast<roaddecal::Blend>(
                e.value("blend", static_cast<int>(d.blend)));
            d.opacity = e.value("opacity", d.opacity);
            d.cutoff  = e.value("cutoff",  d.cutoff);
            if (const auto t = e.find("tint"); t != e.end() && t->is_array() && t->size() == 3)
                d.tint = glm::vec3((*t)[0].get<float>(), (*t)[1].get<float>(),
                                   (*t)[2].get<float>());
            if (const auto g = e.find("glow"); g != e.end() && g->is_array() && g->size() == 3)
                d.glow = glm::vec3((*g)[0].get<float>(), (*g)[1].get<float>(),
                                   (*g)[2].get<float>());
            d.glowStrength = e.value("glowStrength", d.glowStrength);
            d.lift         = e.value("lift",         d.lift);
            decals.push_back(std::move(d));
        }

    // City biomes. Absent in scenes saved before they existed -> no city, which
    // is how those tracks looked. Every field falls back to a default Biome's, so
    // a blob from a leaner build still loads as something buildable.
    cityEnabled = j.value("cityEnabled", true);
    cityBudget  = j.value("cityBudget",  400);
    cityRange   = j.value("cityRange",   1200.0f);
    // A road saved before the screen-size cull gets it anyway (the struct's own
    // default, not 0): it exists because honouring cityRange to the metre made
    // every old scene pay for buildings too small to make out, and leaving those
    // scenes on the slow path would be shipping the bug with an opt-out.
    cityMinPixels = j.value("cityMinPixels", 7.0f); // keep in step with the header
    biomes.clear();
    auto vec3Of = [](const nlohmann::json& o, const char* key, glm::vec3 def) {
        const auto it = o.find(key);
        if (it == o.end() || !it->is_array() || it->size() != 3) return def;
        return glm::vec3((*it)[0].get<float>(), (*it)[1].get<float>(),
                         (*it)[2].get<float>());
    };
    if (const auto cb = j.find("biomes"); cb != j.end() && cb->is_array())
        for (const auto& e : *cb) {
            city::Biome b;
            b.enabled     = e.value("enabled", b.enabled);
            b.name        = e.value("name", b.name);
            b.from        = e.value("from", b.from);
            b.to          = e.value("to", b.to);
            b.blend       = e.value("blend", b.blend);
            b.side        = e.value("side", b.side);
            b.setback     = e.value("setback", b.setback);
            b.setbackVar  = e.value("setbackVar", b.setbackVar);
            b.frontage    = e.value("frontage", b.frontage);
            b.frontageVar = e.value("frontageVar", b.frontageVar);
            b.gap         = e.value("gap", b.gap);
            b.depth       = e.value("depth", b.depth);
            b.depthVar    = e.value("depthVar", b.depthVar);
            b.fill        = e.value("fill", b.fill);
            b.blockLength = e.value("blockLength", b.blockLength);
            b.blockGap    = e.value("blockGap", b.blockGap);
            b.maxSlope    = e.value("maxSlope", b.maxSlope);
            b.maxDrop     = e.value("maxDrop", b.maxDrop);
            b.floorsMin   = e.value("floorsMin", b.floorsMin);
            b.floorsMax   = e.value("floorsMax", b.floorsMax);
            b.floorHeight = e.value("floorHeight", b.floorHeight);
            b.skylineScale = e.value("skylineScale", b.skylineScale);
            b.skylineBias  = e.value("skylineBias", b.skylineBias);
            b.twist        = e.value("twist", b.twist);
            if (const auto m = e.find("styleMix"); m != e.end() && m->is_array())
                for (int i = 0; i < city::kStyleCount &&
                                i < static_cast<int>(m->size()); ++i)
                    b.styleMix[i] = (*m)[i].get<float>();
            b.skywayEvery  = e.value("skywayEvery", b.skywayEvery);
            b.skywayHeight = e.value("skywayHeight", b.skywayHeight);
            b.skywayWidth  = e.value("skywayWidth", b.skywayWidth);
            b.signChance   = e.value("signChance", b.signChance);
            b.palette      = e.value("palette", b.palette);
            b.glassTint    = vec3Of(e, "glassTint",   b.glassTint);
            b.frameTint    = vec3Of(e, "frameTint",   b.frameTint);
            b.accentColor  = vec3Of(e, "accentColor", b.accentColor);
            b.baseTint     = vec3Of(e, "baseTint",    b.baseTint);
            b.accentStrength = e.value("accentStrength", b.accentStrength);
            b.neon         = e.value("neon", b.neon);
            b.collider     = e.value("collider", b.collider);
            b.seed         = e.value("seed", b.seed);
            b.weathering   = e.value("weathering", b.weathering);
            b.grime        = e.value("grime", b.grime);
            b.clutter      = e.value("clutter", b.clutter);
            b.clutterVar   = e.value("clutterVar", b.clutterVar);
            b.deadNeon     = e.value("deadNeon", b.deadNeon);
            b.windowLit    = e.value("windowLit", b.windowLit);
            if (e.contains("windowColor") && e["windowColor"].is_array() &&
                e["windowColor"].size() == 3)
                b.windowColor = glm::vec3(e["windowColor"][0].get<float>(),
                                          e["windowColor"][1].get<float>(),
                                          e["windowColor"][2].get<float>());
            biomes.push_back(std::move(b));
        }
}

std::vector<glm::vec2> RoadSystem::sampleCenterlineXZ(
        std::vector<int>* ptSample) const {
    // The curve itself lives in SandboxMath (sampleSpline), shared with the
    // fence/wall/track paths -- one definition of how a spline bends, so a wall
    // laid alongside a road cannot drift away from it through a corner.
    return sampleSpline(roadPts, closed, ptSample);
}

void RoadSystem::loft(const std::vector<glm::vec2>& center,
                      const std::vector<float>& height,
                      const std::vector<float>& bank,
                      const std::vector<roadloop::Loop>& loops,
                      const std::vector<char>& jcut,
                      const roadjunction::Plan* jp) {
    fitzel::MeshData md;
    m_centerline = center; // flat centre for vegetation masking
    m_centerlineBox = glm::vec4(1e30f, 1e30f, -1e30f, -1e30f);
    for (const glm::vec2& c : center)
        m_centerlineBox = glm::vec4(glm::min(glm::vec2(m_centerlineBox), c),
                                    glm::max(glm::vec2(m_centerlineBox.z, m_centerlineBox.w), c));
    m_centerlineY = height; // road surface height per sample (deck top over bridges)
    m_centerlineBank = bank;
    m_centerlineBank.resize(center.size(), 0.0f);

    // Along-road UV wrap. `v` is metres/texTile accumulated from the start line,
    // so on a few-kilometre circuit it climbs into the hundreds -- and a float
    // has no bits to spare there. Two things break at that magnitude, both of
    // them subtle and both of them view-dependent: the sampler quantises
    // sub-texel positions, and dFdx(vUV) -- which selects the mip level and
    // builds the normal-map basis -- loses most of its precision to
    // cancellation, so the chosen mip flickers between quads. The result is a
    // fine banding across the carriageway that shifts as you turn: moire.
    //
    // Restarting `v` periodically keeps the numbers small. The restart is only
    // invisible if it happens after a WHOLE number of repeats -- of the surface
    // texture *and* of the emission map, which tiles independently every
    // `emissionTile` metres (see applyEmission). So the wrap distance is picked
    // in metres as a common multiple of both. If the two tilings have no small
    // common multiple (arbitrary user values), the wrap is pushed out to a
    // distance no real track reaches, i.e. it simply doesn't happen -- a track
    // that long would show a seam, which is worse than the banding.
    const float wrapDist = [&] {
        float period = texTile;                    // always a whole surface repeat
        if (emissionTile > 1e-4f) {
            bool found = false;
            for (int k = 1; k <= 64 && !found; ++k) {
                const float m = static_cast<float>(k) * texTile / emissionTile;
                if (std::fabs(m - std::round(m)) < 1e-3f) {
                    period = static_cast<float>(k) * texTile;
                    found  = true;
                }
            }
            if (!found) return 1.0e6f; // incommensurable tilings: never wrap
        }
        if (period < 1e-4f) return 1.0e6f;
        // Round up to ~256 m of road per wrap: small enough to keep v in the low
        // tens, large enough that the duplicated rungs stay negligible.
        return period * std::max(1.0f, std::floor(256.0f / period));
    }();

    const float half = width * 0.5f;

    // --- The cross-section ---------------------------------------------------
    // A list of columns across the road, each an offset from the centreline, a
    // rise above it and the surface normal there -- all in the SECTION's own 2D
    // frame, so the bank rolls the whole profile by rotating two vectors rather
    // than by special-casing each piece.
    //
    // Plain road: two columns, the left and right edges. With raised edges: six,
    // because the lip needs its own normal. The carriageway edge appears twice at
    // the same point, once carrying the flat road's normal and once the lip's --
    // that duplicate is what puts a crease where the wall starts instead of a
    // smeared fillet, and it costs two vertices per rung.
    //
    // The carriageway itself is a curve when the road has a crown: seven columns
    // on a parabola, which shade as a rounded roof profile rather than a ridge.
    // Their rise and normal scale with the crown's height at each station (it
    // eases out before an apron, see crownRise below), so those columns carry the
    // parabola's weight and slope instead of a fixed rise.
    //
    // Without raised edges the section ends in the rolled edge: two more columns,
    // creased like the lip's, running outward and DOWN past the ground beside
    // the road. The ribbon is lofted a few centimetres over its graded bed (see
    // build), and a bare edge hangs those centimetres in the air -- a gap any low
    // camera finds. Rolled down it ends in the ground, the way an asphalt layer's
    // edge does. It keeps the edge's own u, so it wears the edge's colour.
    struct Col {
        float off, rise; glm::vec2 n; float u;
        bool  crowned = false;   // on the carriageway's parabola
        float cw = 0.0f, cs = 0.0f; // its weight (1 - q^2) and slope factor (2q/half)
    };
    std::vector<Col> section;
    {
        const float reach = edgeReach(), rise = edgeRise();
        const bool  lip   = reach > 1e-4f || rise > 1e-4f;
        const glm::vec2 flat(0.0f, 1.0f);
        // The carriageway, edge to edge, u measured from the section's left end.
        std::vector<Col> way;
        const float u0 = lip ? reach : 0.0f;
        const float ridge = oneway ? 0.0f : glm::clamp(0.5f * median, 0.0f, half - 0.5f);
        auto crowned = [&](float off) {
            Col c{off, 0.0f, flat, u0 + off + half};
            c.crowned = true;
            crownAt(off, c.cw, c.cs);
            return c;
        };
        if (crown > 1e-4f && oneway) {
            // One plane across, falling left to right.
            way = {crowned(-half), crowned(half)};
        } else if (crown > 1e-4f && ridge > 1e-4f) {
            // A plane each way off the median, the median itself level: the
            // ridge is creased on both sides, each column carrying the normal
            // of its own side (the median's is flat, crownAt's answer AT the
            // ridge; the carriageway's is its plane's).
            Col lo = crowned(-ridge), hi = crowned(ridge);
            Col loWay = lo, hiWay = hi;
            loWay.cs = -1.0f / (half - ridge);
            hiWay.cs =  1.0f / (half - ridge);
            way = {crowned(-half), loWay, lo, hi, hiWay, crowned(half)};
        } else if (crown > 1e-4f) {
            constexpr int kCrownCols = 7;
            for (int k = 0; k < kCrownCols; ++k) {
                const float q = -1.0f + 2.0f * static_cast<float>(k) / (kCrownCols - 1);
                Col c{q * half, 0.0f, flat, u0 + (q + 1.0f) * half};
                c.crowned = true;
                c.cw = 1.0f - q * q;
                c.cs = half > 1e-4f ? 2.0f * q / half : 0.0f;
                way.push_back(c);
            }
        } else {
            way = {{-half, 0.0f, flat, u0}, {half, 0.0f, flat, u0 + width}};
        }
        if (lip) {
            // Outward-and-up on the right is (cos a, sin a); its normal leans back
            // over the road, which is what makes the lip catch a craft rather than
            // launch it. Mirrored on the left.
            const glm::vec2 nR = glm::normalize(glm::vec2(-rise, reach));
            const glm::vec2 nL = glm::vec2(-nR.x, nR.y);
            section.push_back({-half - reach, rise, nL, 0.0f});
            section.push_back({-half,         0.0f, nL, reach});
            section.insert(section.end(), way.begin(), way.end());
            section.push_back({ half,         0.0f, nR, reach + width});
            section.push_back({ half + reach, rise, nR, reach + width + reach});
        } else if (edgeDrop > 1e-3f) {
            const float drop = edgeDrop, out = 0.5f * edgeDrop;
            const glm::vec2 nR = glm::normalize(glm::vec2(drop, out));
            const glm::vec2 nL = glm::vec2(-nR.x, nR.y);
            section.push_back({-half - out, -drop, nL, 0.0f});
            section.push_back({-half,        0.0f, nL, 0.0f});
            section.insert(section.end(), way.begin(), way.end());
            section.push_back({ half,        0.0f, nR, width});
            section.push_back({ half + out, -drop, nR, width});
        } else {
            section = way;
        }
        for (Col& c : section) c.u /= texTile;   // metres across -> texture u
    }
    const int cols = static_cast<int>(section.size());

    float vlen = 0.0f;
    float mOff = 0.0f;          // metres already wrapped away
    std::vector<bool> link;     // link[k]: is there a quad between rung k and k+1?

    // Stations a loop stands in place of. The turn advances exactly the distance
    // between its two control points while it goes round, so the ground it covers
    // is not road the loop happens to fly over -- it is the same stretch of road,
    // stood on end. Leaving the ribbon in as well drew a flat carriageway running
    // straight through the middle of the turn, which is what made a loop read as a
    // hoop parked beside the road. The centreline itself is untouched: the grading,
    // the lap timing, the roadside instancing and the rivals all still follow it.
    //
    // A junction apron is left out for the same reason and answered by the same
    // predicate: the crossing IS the road there, and two ribbons plus a plate over
    // one patch of ground is two surfaces too many. `jcut` is a per-sample flag
    // rather than a run because a road can meet several others, and because it is
    // read here per SAMPLE it survives the UV wrap below -- which pushes two rungs
    // for one sample -- without knowing about it.
    auto standsOnEnd = [&](std::size_t i) {
        const int k = static_cast<int>(i);
        if (i < jcut.size() && jcut[i]) return true;
        for (const roadloop::Loop& lp : loops)
            if (lp.sa >= 0 && k >= lp.sa && k < lp.sb) return true;
        return false;
    };

    // One rung = the whole section placed at this station. The normals are no
    // longer a constant up: a banked section leans, and a ribbon that leans while
    // claiming to face straight up is lit as if it were flat -- the one thing that
    // would give the whole feature away at a glance.
    // The crown's rise at the middle, per station: `crown` percent of the half
    // width, eased out over the last metres before an apron or a loop takes
    // over. A plate is level, and a crowned ribbon running into it at full
    // height would stand its middle a step proud of the junction.
    std::vector<float> crownRise(center.size(), 0.0f);
    {
        const float top = crownTop();
        constexpr float kCrownEase = 6.0f;   // metres
        if (top > 1e-5f) {
            std::vector<float> gap(center.size(), 1e9f);
            float run = 1e9f;
            for (std::size_t i = 0; i < center.size(); ++i) {
                if (i > 0) run += glm::length(center[i] - center[i - 1]);
                if (standsOnEnd(i)) run = 0.0f;
                gap[i] = run;
            }
            run = 1e9f;
            for (std::size_t i = center.size(); i-- > 0;) {
                if (i + 1 < center.size()) run += glm::length(center[i + 1] - center[i]);
                if (standsOnEnd(i)) run = 0.0f;
                gap[i] = std::min(gap[i], run);
            }
            for (std::size_t i = 0; i < center.size(); ++i) {
                const float e = glm::clamp(gap[i] / kCrownEase, 0.0f, 1.0f);
                crownRise[i] = top * e * e * (3.0f - 2.0f * e);
            }
        }
    }
    m_centerlineCrown = crownRise;

    // One rung = the whole section placed at this station. The normals are no
    // longer a constant up: a banked section leans, and a ribbon that leans while
    // claiming to face straight up is lit as if it were flat -- the one thing that
    // would give the whole feature away at a glance. `cr` is the crown's rise here.
    auto pushRung = [&](const glm::vec3& C, const glm::vec3& sideDir,
                        const glm::vec3& up, float v, bool linkNext, float cr) {
        for (const Col& c : section) {
            const glm::vec2 n = c.crowned ? glm::normalize(glm::vec2(cr * c.cs, 1.0f)) : c.n;
            md.vertices.push_back({C + sideDir * c.off + up * (c.rise + cr * c.cw),
                                   sideDir * n.x + up * n.y,
                                   {c.u, v}});
        }
        link.push_back(linkNext);
    };
    // Each station's frame, kept for the painted lines below.
    std::vector<glm::vec3> frameC, frameSide, frameUp;
    frameC.reserve(center.size()); frameSide.reserve(center.size()); frameUp.reserve(center.size());

    for (std::size_t i = 0; i < center.size(); ++i) {
        glm::vec2 fwd = (i == 0)                 ? center[1] - center[0]
                      : (i + 1 == center.size()) ? center[i] - center[i - 1]
                                                 : center[i + 1] - center[i - 1];
        if (glm::length(fwd) < 1e-4f) fwd = glm::vec2(0, 1);
        fwd = glm::normalize(fwd);
        // Perpendicular in XZ, matching cross((0,1,0), fwd) so the ribbon winds
        // front-face-up (see the index order below).
        const glm::vec2 side(fwd.y, -fwd.x);
        if (i > 0) vlen += glm::length(center[i] - center[i - 1]);

        // Roll the section about the centreline. Positive bank drops the RIGHT
        // edge, so a right-hand corner banks into the turn. The centreline keeps
        // its profile height -- the two edges move oppositely around it, which is
        // what makes banking a tilt rather than a lift.
        const float br = glm::radians((i < bank.size()) ? bank[i] : 0.0f);
        const float cb = std::cos(br), sb = std::sin(br);
        const glm::vec3 sideDir(side.x * cb, -sb, side.y * cb);  // centre -> right
        const glm::vec3 C(center[i].x, height[i], center[i].y);
        // Perpendicular to sideDir in the plane it shares with world up, i.e. the
        // section's "up", rolled by the same angle.
        const glm::vec3 nrm(side.x * sb, cb, side.y * sb);

        frameC.push_back(C); frameSide.push_back(sideDir); frameUp.push_back(nrm);
        const bool linkNext = (i + 1 < center.size()) && !standsOnEnd(i);
        const float cr = crownRise[i];
        float v = (vlen - mOff) / texTile;
        if (vlen - mOff >= wrapDist && i + 1 < center.size()) {
            pushRung(C, sideDir, nrm, v, /*linkNext=*/false, cr); // closes the running strip
            mOff += wrapDist;
            v     = (vlen - mOff) / texTile;
            pushRung(C, sideDir, nrm, v, linkNext, cr);           // ...and restarts it here
        } else {
            pushRung(C, sideDir, nrm, v, linkNext, cr);
        }
    }
    // Two triangles per linked rung pair per column pair, wound CCW-from-above
    // (front faces up). The duplicated carriageway edges are skipped: their two
    // columns sit at the same point, so the quad between them has no area.
    for (std::size_t k = 0; k + 1 < link.size(); ++k) {
        if (!link[k]) continue;
        for (int c = 0; c + 1 < cols; ++c) {
            if (section[c].off == section[c + 1].off &&
                section[c].rise == section[c + 1].rise)
                continue;                       // the crease seam, not a surface
            const auto l0 = static_cast<std::uint32_t>(k * cols + c);
            const auto l1 = static_cast<std::uint32_t>((k + 1) * cols + c);
            md.indices.insert(md.indices.end(),
                              {l0, l1, l0 + 1, l0 + 1, l1, l1 + 1});
        }
    }
    m_mesh  = fitzel::Mesh::create(md);
    m_verts = static_cast<int>(md.vertices.size());

    // Keep the CPU geometry for the physics mesh collider (Play mode).
    m_collVerts.clear();
    m_collVerts.reserve(md.vertices.size());
    for (const fitzel::Vertex& vtx : md.vertices) m_collVerts.push_back(vtx.position);
    m_collIndices = md.indices;

    // --- Bands on the carriageway: the painted lines and the edge setts --------
    // Both are laid on the ribbon's own stations and its own crown and
    // cross-fall, a little over it, so a line follows the road's roof instead of
    // cutting into one side of it. A band stops a station short of wherever the
    // ribbon gives way to an apron or a loop -- a crossing is not painted
    // through -- and off the apron's plate itself, which reaches past the cut
    // stations wherever a road comes in at a slant. Dashes run on the road's own
    // arc length, so they keep their rhythm through the stations and the bends.
    //
    // A band is a few columns across, like the ribbon's section: `off` metres
    // right of the middle, `rise` over the surface there, and either the crown's
    // normal or a fixed one in the section frame (the rolled edge's).
    struct BandCol { float off, rise; glm::vec2 n; bool crowned; };
    std::vector<float> arc(center.size(), 0.0f);
    for (std::size_t i = 1; i < center.size(); ++i)
        arc[i] = arc[i - 1] + glm::length(center[i] - center[i - 1]);
    auto bandVert = [&](std::size_t i, float t, const BandCol& c, float lift) {
        const glm::vec3 C    = glm::mix(frameC[i], frameC[i + 1], t);
        const glm::vec3 side = glm::normalize(glm::mix(frameSide[i], frameSide[i + 1], t));
        const glm::vec3 up   = glm::normalize(glm::mix(frameUp[i], frameUp[i + 1], t));
        float rise = c.rise;
        glm::vec3 n;
        if (c.crowned) {
            const float cr = glm::mix(crownRise[i], crownRise[i + 1], t);
            float w, sl;
            crownAt(c.off, w, sl);
            rise += cr * w;
            n = glm::normalize(side * (cr * sl) + up);
        } else {
            n = glm::normalize(side * c.n.x + up * c.n.y);
        }
        return fitzel::Vertex{C + side * c.off + up * (rise + lift), n, {0.0f, 0.0f}};
    };
    auto onPlate = [&](std::size_t i, float s, float o) {
        if (!jp || jp->grade.empty()) return false;
        const float span = arc[i + 1] - arc[i];
        const float t = span > 1e-4f ? (s - arc[i]) / span : 0.0f;
        const glm::vec3 C = glm::mix(frameC[i], frameC[i + 1], t);
        const glm::vec3 side = glm::mix(frameSide[i], frameSide[i + 1], t);
        const glm::vec2 p(C.x + side.x * o, C.z + side.z * o);
        for (const roadjunction::Crossing& x : jp->grade)
            if (roadjunction::insidePlate(x.plate, p)) return true;
        return false;
    };
    // How a band is textured: u across from its columns' own u, v along in
    // `vPerMetre`, both counted from the wrap a piece starts in (see wrapDist).
    struct BandLook { std::vector<float> u; float vPerMetre; float wrap; };
    // The piece from s0 to s1 metres along segment i: a quad between each pair
    // of columns that are not the same point (the crease of the rolled edge).
    auto piece = [&](fitzel::MeshData& md, std::size_t i, float s0, float s1,
                     const std::vector<BandCol>& cols, float lift, const BandLook& look) {
        const float span = arc[i + 1] - arc[i];
        if (span < 1e-4f || s1 - s0 < 1e-3f) return;
        const float t0 = (s0 - arc[i]) / span, t1 = (s1 - arc[i]) / span;
        const float base = std::floor(s0 / look.wrap) * look.wrap;
        for (std::size_t k = 0; k + 1 < cols.size(); ++k) {
            if (cols[k].off == cols[k + 1].off && cols[k].rise == cols[k + 1].rise) continue;
            const auto b = static_cast<std::uint32_t>(md.vertices.size());
            fitzel::Vertex a0 = bandVert(i, t0, cols[k], lift), a1 = bandVert(i, t0, cols[k + 1], lift);
            fitzel::Vertex b0 = bandVert(i, t1, cols[k], lift), b1 = bandVert(i, t1, cols[k + 1], lift);
            a0.uv = {look.u[k], (s0 - base) * look.vPerMetre};
            a1.uv = {look.u[k + 1], (s0 - base) * look.vPerMetre};
            b0.uv = {look.u[k], (s1 - base) * look.vPerMetre};
            b1.uv = {look.u[k + 1], (s1 - base) * look.vPerMetre};
            md.vertices.insert(md.vertices.end(), {a0, a1, b0, b1});
            // Same winding as the ribbon: left/right across, then along.
            md.indices.insert(md.indices.end(), {b, b + 2, b + 1, b + 1, b + 2, b + 3});
        }
    };
    // The band down the whole road, `on` metres at a time with twice that
    // between (0 = unbroken), off the aprons: in pieces of half a metre at most
    // where a plate is near, a piece left out if either end of it is on one.
    // `probe` is the offset the plates are tested at.
    auto band = [&](fitzel::MeshData& md, const std::vector<BandCol>& cols, float lift,
                    const BandLook& look, float on, float probe) {
        const float period = 3.0f * on;
        for (std::size_t i = 0; i + 1 < center.size(); ++i) {
            if (standsOnEnd(i) || standsOnEnd(i + 1)) continue;
            const float a0 = arc[i], a1 = arc[i + 1];
            auto run = [&](float s0, float s1) {
                if (!jp || jp->grade.empty()) { piece(md, i, s0, s1, cols, lift, look); return; }
                const int pieces = std::max(1, static_cast<int>(std::ceil((s1 - s0) / 0.5f)));
                float from = -1.0f;
                bool  prevOn = onPlate(i, s0, probe);
                for (int k = 0; k < pieces; ++k) {
                    const float lo = s0 + (s1 - s0) * static_cast<float>(k) / pieces;
                    const float hi = s0 + (s1 - s0) * static_cast<float>(k + 1) / pieces;
                    const bool nextOn = onPlate(i, hi, probe);
                    const bool clear  = !prevOn && !nextOn;
                    if (clear && from < 0.0f) from = lo;
                    if (!clear && from >= 0.0f) { piece(md, i, from, lo, cols, lift, look); from = -1.0f; }
                    prevOn = nextOn;
                }
                if (from >= 0.0f) piece(md, i, from, s1, cols, lift, look);
            };
            if (on <= 1e-3f) { run(a0, a1); continue; }
            for (float m = std::floor(a0 / period) * period; m < a1; m += period)
                if (std::min(a1, m + on) > std::max(a0, m)) run(std::max(a0, m), std::min(a1, m + on));
        }
    };

    // The setts: a row of granite stones along each edge, flush with the
    // asphalt -- what a village lane is edged with -- and down over the rolled
    // edge, so it is stone and not asphalt that meets the grass. A sett is ten
    // centimetres: the texture is a metre of them.
    fitzel::MeshData smd;
    const float settW = glm::clamp(setts, 0.0f, half - 0.5f);
    if (settW > 0.02f && m_settsTex && center.size() >= 2) {
        constexpr float kSettLift = 0.012f;   // over the ribbon, and over an apron's 1 cm
        const bool  roll = edgeReach() <= 1e-4f && edgeRise() <= 1e-4f && edgeDrop > 1e-3f;
        const float drop = edgeDrop, out = 0.5f * edgeDrop;
        const glm::vec2 nR = glm::normalize(glm::vec2(drop, out));
        const glm::vec2 nL(-nR.x, nR.y), flat(0.0f, 1.0f);
        const float slope = std::sqrt(drop * drop + out * out);
        std::vector<BandCol> left, right;
        BandLook lookL{{}, 1.0f, 64.0f}, lookR{{}, 1.0f, 64.0f};
        if (roll) {
            left.push_back({-half - out, -drop, nL, false});
            left.push_back({-half, 0.0f, nL, false});
            lookL.u = {0.0f, slope};
        }
        left.push_back({-half, 0.0f, flat, true});
        left.push_back({-half + settW, 0.0f, flat, true});
        lookL.u.push_back(roll ? slope : 0.0f);
        lookL.u.push_back(lookL.u.back() + settW);
        right.push_back({half - settW, 0.0f, flat, true});
        right.push_back({half, 0.0f, flat, true});
        lookR.u = {0.0f, settW};
        if (roll) {
            right.push_back({half, 0.0f, nR, false});
            right.push_back({half + out, -drop, nR, false});
            lookR.u.push_back(settW);
            lookR.u.push_back(settW + slope);
        }
        band(smd, left, kSettLift, lookL, 0.0f, -half + 0.5f * settW);
        band(smd, right, kSettLift, lookR, 0.0f, half - 0.5f * settW);
    }
    m_settsVerts = static_cast<int>(smd.vertices.size());
    m_settsMesh  = smd.vertices.empty() ? fitzel::Mesh() : fitzel::Mesh::create(smd);

    // The painted lines, in from the setts where there are some.
    fitzel::MeshData lmd;
    if (lines != 0 && center.size() >= 2 && half > 0.5f) {
        // A hair over an apron's 7 cm against the ribbon's 6 (see RoadJunction),
        // so paint stopped short at a plate's edge is not half under it.
        constexpr float kPaintLift = 0.015f, kLineW = 0.12f;
        const float edgeIn = settW > 0.02f ? settW + 0.15f : 0.25f;
        const float u0 = edgeReach();   // the carriageway's left edge, in metres of u
        // A line from `a` to `b` metres right of the middle, tested against the
        // aprons at `probe`.
        auto paintBand = [&](float a, float b, float on, float probe) {
            if (a < -half + 0.05f || b > half - 0.05f) return;   // off the asphalt
            const std::vector<BandCol> cols{{a, 0.0f, {0.0f, 1.0f}, true},
                                            {b, 0.0f, {0.0f, 1.0f}, true}};
            const BandLook look{{(u0 + half + a) / texTile, (u0 + half + b) / texTile},
                                1.0f / texTile, wrapDist};
            band(lmd, cols, kPaintLift, look, on, probe);
        };
        auto paintW = [&](float o, float on, float w) {
            paintBand(o - 0.5f * w, o + 0.5f * w, on, o);
        };
        auto paint = [&](float o, float on) { paintW(o, on, kLineW); };
        auto solid = [&](float a, float b) { paintBand(a, b, 0.0f, 0.5f * (a + b)); };
        if (lanes > 0) {
            // Lanes, as an Autobahn is painted (RMS): the lane lines a narrow
            // 15 cm, dashed; the carriageway's edges a broad 30 cm, solid --
            // along the median, and where the outermost lane meets the hard
            // shoulder. Each run of lanes starts at `from` and goes `dir`.
            constexpr float kThin = 0.15f, kBroad = 0.30f;
            const float lw = std::max(laneWidth, 1.0f);
            const float on = std::max(dash, 0.0f);
            auto run = [&](float from, float dir, int outerBit) {
                if (lines & kLineCentre)
                    for (int k = 1; k < lanes; ++k) paintW(from + dir * lw * k, on, kThin);
                const float end = from + dir * lw * lanes;
                if (lines & outerBit)
                    solid(std::min(end, end + dir * kBroad), std::max(end, end + dir * kBroad));
            };
            const float ridge = glm::clamp(0.5f * median, 0.0f, half - 0.5f);
            if (oneway) {
                // From the driver's left across -- the section's positive side:
                // a broad line on the margin by the median, the lanes, the hard
                // shoulder on the right.
                const float from = half - 0.75f;
                if (lines & kLineRight) solid(from, from + kBroad);
                run(from, -1.0f, kLineLeft);
            } else if (ridge > 1e-4f) {
                // A carriageway each side of the median, each with the solid
                // line along the median and its lanes outward.
                if (lines & kLineCentre) {
                    solid(-ridge, -ridge + kBroad);
                    solid(ridge - kBroad, ridge);
                }
                run(-ridge, -1.0f, kLineLeft);
                run(ridge, 1.0f, kLineRight);
            } else {
                // Both directions on one carriageway: the centre line between
                // them, as on any road, and the lanes outward from it.
                if (lines & kLineCentre) paint(0.0f, on);
                run(0.0f, -1.0f, kLineLeft);
                run(0.0f, 1.0f, kLineRight);
            }
        } else {
            if (lines & kLineCentre) paint(0.0f, std::max(dash, 0.0f));
            // Edge lines only where the road is wide enough to keep a lane between them.
            if (half - edgeIn > 2.1f) {
                if (lines & kLineLeft)  paint(-(half - edgeIn), 0.0f);
                if (lines & kLineRight) paint( (half - edgeIn), 0.0f);
            }
        }
    }
    m_lineVerts = static_cast<int>(lmd.vertices.size());
    m_lineMesh  = lmd.vertices.empty() ? fitzel::Mesh() : fitzel::Mesh::create(lmd);

    // --- The median's barrier ----------------------------------------------------
    // A concrete step barrier (Betonschutzwand) down the middle of a dual
    // carriageway: 0.60 m across its foot, 0.24 m across its top, 0.81 m tall,
    // one slope a side over a short upright toe. Stood on the median's level
    // top -- the crown's full rise -- and sunk a few centimetres into it, on the
    // ribbon's own stations, so it rolls with the cross-fall and rides over a
    // deck like the asphalt does. Broken where the ribbon is (a loop, an apron),
    // with an end face each side. buildConcrete() adds it to the concrete.
    m_wallMd = fitzel::MeshData();
    const float ridge = oneway ? 0.0f : glm::clamp(0.5f * median, 0.0f, half - 0.5f);
    if (medianWall && ridge >= 0.4f && center.size() >= 2) {
        static const glm::vec2 kWall[] = {{0.30f, -0.05f}, {0.30f, 0.06f}, {0.12f, 0.81f},
                                          {-0.12f, 0.81f}, {-0.30f, 0.06f}, {-0.30f, -0.05f}};
        constexpr int kWallPts = static_cast<int>(sizeof(kWall) / sizeof(kWall[0]));
        constexpr float kWallTile = 3.0f;   // metres of concrete per texture repeat
        std::vector<float> wu(kWallPts, 0.0f);
        for (int k = 1; k < kWallPts; ++k) wu[k] = wu[k - 1] + glm::length(kWall[k] - kWall[k - 1]);
        auto at = [&](std::size_t i, glm::vec2 q) {
            return frameC[i] + frameSide[i] * q.x + frameUp[i] * (crownRise[i] + q.y);
        };
        // One quad, wound so its front faces `n` whichever way the frame turns.
        auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n,
                        glm::vec2 ua, glm::vec2 ub, glm::vec2 uc, glm::vec2 ud) {
            const auto o = static_cast<std::uint32_t>(m_wallMd.vertices.size());
            m_wallMd.vertices.push_back({a, n, ua});
            m_wallMd.vertices.push_back({b, n, ub});
            m_wallMd.vertices.push_back({c, n, uc});
            m_wallMd.vertices.push_back({d, n, ud});
            if (glm::dot(glm::cross(b - a, c - a), n) >= 0.0f)
                m_wallMd.indices.insert(m_wallMd.indices.end(), {o, o + 1, o + 2, o, o + 2, o + 3});
            else
                m_wallMd.indices.insert(m_wallMd.indices.end(), {o, o + 2, o + 1, o, o + 3, o + 2});
        };
        auto cap = [&](std::size_t i, float facing) {
            const glm::vec3 fwd = glm::normalize(frameC[std::min(i + 1, center.size() - 1)] -
                                                 frameC[i > 0 ? i - 1 : 0]) * facing;
            const glm::vec3 c0 = at(i, kWall[0]);
            for (int k = 1; k + 1 < kWallPts; ++k)
                quad(c0, at(i, kWall[k]), at(i, kWall[k + 1]), at(i, kWall[k + 1]), fwd,
                     kWall[0] / kWallTile, kWall[k] / kWallTile, kWall[k + 1] / kWallTile,
                     kWall[k + 1] / kWallTile);
        };
        auto open = [&](std::size_t i) {
            return !standsOnEnd(i) && !(jp && !jp->grade.empty() && onPlate(std::min(i, center.size() - 2),
                                                                              arc[i], 0.0f));
        };
        bool running = false;
        for (std::size_t i = 0; i + 1 < center.size(); ++i) {
            const bool on = open(i) && open(i + 1);
            if (on && !running) cap(i, -1.0f);
            if (!on && running) cap(i, 1.0f);
            running = on;
            if (!on) continue;
            const float v0 = arc[i] / kWallTile, v1 = arc[i + 1] / kWallTile;
            for (int k = 0; k + 1 < kWallPts; ++k) {
                const glm::vec2 e = kWall[k + 1] - kWall[k];
                const glm::vec2 n2 = glm::normalize(glm::vec2(e.y, -e.x));
                const glm::vec3 n = glm::normalize(
                    glm::mix(frameSide[i], frameSide[i + 1], 0.5f) * n2.x +
                    glm::mix(frameUp[i], frameUp[i + 1], 0.5f) * n2.y);
                quad(at(i, kWall[k]), at(i + 1, kWall[k]), at(i + 1, kWall[k + 1]), at(i, kWall[k + 1]), n,
                     {wu[k] / kWallTile, v0}, {wu[k] / kWallTile, v1},
                     {wu[k + 1] / kWallTile, v1}, {wu[k + 1] / kWallTile, v0});
            }
        }
        if (running) cap(center.size() - 1, 1.0f);
    }
}

void RoadSystem::buildLoops(const Layout& lo) {
    m_loops = lo.loops;
    fitzel::MeshData md;
    roadloop::build(m_loops, width, texTile, md);
    m_loopVerts = static_cast<int>(md.vertices.size());
    m_loopMesh  = fitzel::Mesh::create(md);
    if (md.vertices.empty()) return;
    // Merge into the road's collider, exactly as the bridge decks do -- a loop is
    // something you crash into as much as something you drive on.
    const auto base = static_cast<std::uint32_t>(m_collVerts.size());
    m_collVerts.reserve(m_collVerts.size() + md.vertices.size());
    for (const fitzel::Vertex& v : md.vertices) m_collVerts.push_back(v.position);
    m_collIndices.reserve(m_collIndices.size() + md.indices.size());
    for (std::uint32_t i : md.indices) m_collIndices.push_back(base + i);
}

void RoadSystem::buildJunctions(const roadjunction::Plan& jp) {
    // Every crossing this road takes part in is remembered, drawn or not: the
    // panel and the viewport want to list what was found, and the road that does
    // not own the apron is still standing in the junction.
    m_junctions = jp.grade;
    fitzel::MeshData md;
    roadjunction::build(jp.plates, texTile, !junctionTex.empty(), md);
    m_junctionVerts = static_cast<int>(md.vertices.size());
    m_junctionMesh  = fitzel::Mesh::create(md);
    syncJunctionSurface();
    if (md.vertices.empty()) return;
    // Merged into the collider the same way the decks and the loops are, so the
    // apron is something a craft stands on and not just something it sees.
    const auto base = static_cast<std::uint32_t>(m_collVerts.size());
    for (const fitzel::Vertex& v : md.vertices) m_collVerts.push_back(v.position);
    for (std::uint32_t i : md.indices) m_collIndices.push_back(base + i);
}

void RoadSystem::buildConcrete(const Layout& lo) {
    fitzel::MeshData md;
    // The deck carries the whole section: with raised edges the carriageway is
    // wider than `width`, and a deck built to the bare width would leave the lip
    // hanging over thin air.
    const fitzel::TerrainSettings& ts = m_streamer.settings();
    roadbridge::build(lo.center, lo.prof, lo.ground, lo.bank, lo.spans,
                      surfaceHalf() * 2.0f, bridgeStyle, md, pierBlocked,
                      [&ts](glm::vec2 q) { return terrainBaseHeight(ts, q.x, q.y); });
    // The bores go into the same mesh: same concrete, same material, same collider
    // merge below. Also built to the full section width, for the mirrored reason a
    // deck is -- walls set to the bare width would stand on the raised edges.
    roadtunnel::build(lo.center, lo.prof, lo.bank, lo.bores,
                      surfaceHalf() * 2.0f, tunnelStyle, md);
    // ...and the median's barrier, which loft() laid on the ribbon: the same
    // concrete again, and something to crash into like a parapet.
    {
        const auto base = static_cast<std::uint32_t>(md.vertices.size());
        md.vertices.insert(md.vertices.end(), m_wallMd.vertices.begin(), m_wallMd.vertices.end());
        for (std::uint32_t idx : m_wallMd.indices) md.indices.push_back(base + idx);
    }
    m_bridgeVerts = static_cast<int>(md.vertices.size());
    if (md.indices.empty()) { m_bridgeMesh = fitzel::Mesh(); return; }
    m_bridgeMesh = fitzel::Mesh::create(md);

    // The concrete collides as part of the one static road mesh: a deck because it
    // is the only ground there is up here, its parapets because they are what keep
    // a car from driving off the side, and a bore's walls because a tunnel you can
    // drive out through the side of is a corridor with scenery in it.
    const auto base = static_cast<std::uint32_t>(m_collVerts.size());
    for (const fitzel::Vertex& vtx : md.vertices) m_collVerts.push_back(vtx.position);
    m_collIndices.reserve(m_collIndices.size() + md.indices.size());
    for (std::uint32_t idx : md.indices) m_collIndices.push_back(base + idx);
}

std::vector<float> RoadSystem::pointRamp(const std::vector<float>& perPoint,
                                         const std::vector<int>& ptSample,
                                         std::size_t samples) const {
    if (samples == 0 || std::none_of(perPoint.begin(), perPoint.end(),
                                     [](float v) { return v != 0.0f; }))
        return {}; // nothing set: the caller skips the whole addition
    const int n = static_cast<int>(roadPts.size());
    auto at = [&](int i) {
        return (i >= 0 && i < static_cast<int>(perPoint.size())) ? perPoint[i] : 0.0f;
    };
    std::vector<float> off(samples, 0.0f);
    // Linear between control points -- predictable, and unlike a spline it cannot
    // overshoot and dip a raised stretch back into the ground it is meant to
    // clear (or roll a bank past the angle the user asked for).
    for (std::size_t k = 0; k + 1 < ptSample.size(); ++k) {
        const int a = ptSample[k], b = ptSample[k + 1];
        if (b <= a) continue;
        const float la = at(static_cast<int>(k));
        // The closing entry wraps to point 0 on a loop and repeats the last point
        // on an open road; the modulo covers both.
        const float lb = at(n > 0 ? static_cast<int>(k + 1) % n : 0);
        for (int i = a; i <= b && i < static_cast<int>(off.size()); ++i)
            off[i] = glm::mix(la, lb, static_cast<float>(i - a) / (b - a));
    }
    // Round off the kink each control point leaves in the ramp. Ends are held, so
    // a road that starts or ends lifted (or banked) keeps that value exactly.
    smooth(off, 5);
    return off;
}

RoadSystem::Layout RoadSystem::layout(const roadjunction::Plan* jp) const {
    Layout lo;
    std::vector<int> ptSample;
    lo.center = sampleCenterlineXZ(&ptSample);
    if (lo.center.size() < 2) return lo;

    const fitzel::TerrainSettings& s = m_streamer.settings();

    // Smoothing below counts filter passes, but samples are ~kSampleStep metres
    // apart, so express the passes as the world-space distance they should blur
    // over: a [1/4,1/2,1/4] pass has variance spacing^2/2, so P passes reach
    // sigma = spacing*sqrt(P/2). Keeps the grade slider metric rather than tied
    // to the sample density.
    auto passesFor = [](float sigmaMetres) {
        const float p = 2.0f * (sigmaMetres / kSampleStep) *
                                (sigmaMetres / kSampleStep);
        return std::clamp(static_cast<int>(std::lround(p)), 1, 600);
    };

    // Longitudinal profile: start from the *base* (procedural) terrain height under
    // each sample, then low-pass it so the road grades smoothly instead of
    // following every bump. Anchor the ends to the ground so the road meets the
    // terrain where it begins/ends. Working from the base makes rebuilds idempotent
    // (independent of any corridor already baked in), and gives the piers ground to
    // stand on that doesn't move when the road is rebuilt.
    lo.ground.resize(lo.center.size());
    for (std::size_t i = 0; i < lo.center.size(); ++i)
        lo.ground[i] = terrainBaseHeight(s, lo.center[i].x, lo.center[i].y);

    lo.prof = lo.ground;
    smooth(lo.prof, passesFor(3.0f + grade * 15.0f));
    // A limit on the climb turns that into a grade line (see maxGrade): cut
    // through the rises, banked over the dips, crests and sags rounded off over
    // a stretch the smoothing slider sets -- 20 m at 0, 80 m at 1.
    if (maxGrade > 0.0f)
        lo.prof = gradeLine(arcLengths(lo.center), lo.prof, maxGrade * 0.01f, 20.0f + 60.0f * grade);

    // Per-point height offsets, added *after* the smoothing -- smoothing them
    // together with the ground would flatten the very edit the user just made.
    const std::vector<float> off = pointRamp(ptLift, ptSample, lo.center.size());
    if (!off.empty())
        for (std::size_t i = 0; i < lo.prof.size(); ++i) lo.prof[i] += off[i];

    // Cross-fall, ramped the same way. Kept out of `prof` deliberately: the
    // profile is the height of the CENTRELINE, and banking tilts the section
    // about it -- folding the two together would raise the whole road instead of
    // rolling it.
    lo.bank = pointRamp(ptBank, ptSample, lo.center.size());
    if (lo.bank.empty()) lo.bank.assign(lo.center.size(), 0.0f);

    // Each bridge the user asked for, as a run of samples, looked up through the
    // control point -> sample map. Specs naming points that have since been
    // deleted are skipped rather than clamped: silently bridging somewhere else
    // is worse than nothing. A bridge always runs the low-to-high way round, so
    // on a closed loop one drawn across the seam takes the long way instead of
    // the short one.
    std::vector<roadbridge::Span> cores;
    const int pts  = std::min(static_cast<int>(roadPts.size()),
                              static_cast<int>(ptSample.size()));
    const int last = static_cast<int>(lo.center.size()) - 1;
    for (const BridgeSpec& spec : bridges) {
        const int p0 = std::min(spec.a, spec.b), p1 = std::max(spec.a, spec.b);
        if (p0 < 0 || p1 >= pts || p0 == p1) continue;
        const int sa = ptSample[p0], sb = ptSample[p1];
        if (sa >= last || sb > last) continue;
        cores.push_back({sa, sb});
    }

    // Fly the road along each bridge and work out where the terrain must stop being
    // pulled up to it.
    lo.spans = roadbridge::plan(lo.center, lo.prof, cores, bridgeStyle, lo.gradeW);

    // Then bore the tunnels, by exactly the same bookkeeping.
    std::vector<roadtunnel::Span> tcores;
    for (const BridgeSpec& spec : tunnels) {
        const int p0 = std::min(spec.a, spec.b), p1 = std::max(spec.a, spec.b);
        if (p0 < 0 || p1 >= pts || p0 == p1) continue;
        const int sa = ptSample[p0], sb = ptSample[p1];
        if (sa >= last || sb > last) continue;
        tcores.push_back({sa, sb});
    }
    // AFTER the bridges, and that order decides a stretch asked to be both: the
    // deck lifts the profile with max(), the bore then holds it down with min(),
    // so the tunnel wins. Which is the right way round -- a road cannot fly over
    // a hill it is also driving through, and the hill is the thing that is there.
    std::vector<float> boreW;
    lo.bores = roadtunnel::plan(lo.center, lo.prof, tcores, tunnelStyle, boreW);
    // Both weights ASSIGN, so they have to be combined here rather than chained:
    // the terrain must stop being graded wherever EITHER structure says so, which
    // is the elementwise minimum.
    for (std::size_t i = 0; i < lo.gradeW.size() && i < boreW.size(); ++i)
        lo.gradeW[i] = std::min(lo.gradeW[i], boreW[i]);
    // Loops ride on the profile the bridges have already settled, so a loop on a
    // bridged stretch leaves from the deck rather than from the gorge below it.
    lo.loops = roadloop::plan(lo.center, lo.prof, ptSample, loops, width);
    // The chords meet the road at an angle; round those two kinks off so a bridge
    // entrance isn't a bump. A straight chord is a fixed point of this filter, so
    // only the tangents move.
    if (!lo.spans.empty() || !lo.bores.empty()) smooth(lo.prof, passesFor(5.0f));

    // Junctions last, and deliberately AFTER that final smoothing: the ramp is
    // specified in metres, and a filter run over it afterwards would quietly turn
    // it into a different length. The two never actually meet anyway -- a crossing
    // on a deck or in a bore is refused while it is still being detected.
    if (jp && !jp->empty()) {
        const std::vector<float> arc = arcLengths(lo.center);
        std::vector<float> off, fade;
        roadjunction::profile(*jp, lo.center, lo.prof, arc, surfaceHalf(), closed,
                              off, fade, lo.jcut);
        for (std::size_t i = 0; i < lo.prof.size() && i < off.size(); ++i)
            lo.prof[i] += off[i];
        // The apron is one flat polygon at one height. A branch still banked
        // under it would grade a tilted bed, poke out of its low side and
        // contradict the other branch's cross-fall where the two overlap.
        for (std::size_t i = 0; i < lo.bank.size() && i < fade.size(); ++i)
            lo.bank[i] *= fade[i];
    }
    return lo;
}

roadjunction::Trace RoadSystem::trace() const {
    roadjunction::Trace t;
    const Layout lo = layout();          // unpulled, always: RoadJunction.hpp rule 1
    t.center = lo.center;
    t.prof   = lo.prof;
    t.gradeW = lo.gradeW;
    t.arc    = arcLengths(lo.center);
    t.standing.assign(lo.center.size(), 0);
    for (const roadloop::Loop& lp : lo.loops)
        for (int k = std::max(lp.sa, 0);
             k < lp.sb && k < static_cast<int>(t.standing.size()); ++k)
            t.standing[k] = 1;
    t.half    = surfaceHalf();
    t.closed  = closed;
    t.enabled = enabled;
    t.params  = junctionStyle;
    return t;
}

bool RoadSystem::surfaceHeightAt(const glm::vec2& xz, float halfWidth, float& outY,
                                 float maxY, float* outDist2) const {
    const std::size_t n = m_centerline.size();
    if (n < 2 || m_centerlineY.size() != n) return false;
    // Nowhere near the line at all: every segment lies in its box, so none of
    // them is within halfWidth of a point that far outside it. RoadSet asks
    // every road in turn, and a real place has six hundred of them -- the
    // town traffic asking every two metres of every lane walked all their
    // segments for each, eighteen seconds of a project's opening.
    if (xz.x < m_centerlineBox.x - halfWidth || xz.x > m_centerlineBox.z + halfWidth ||
        xz.y < m_centerlineBox.y - halfWidth || xz.y > m_centerlineBox.w + halfWidth)
        return false;
    const std::size_t segs = closed ? n : n - 1;
    const float lim = halfWidth * halfWidth;
    // NEAREST among the surfaces at or below the ceiling. Both halves of that are
    // load-bearing.
    //
    // Nearest, because anything that picked by HEIGHT would make the answer
    // depend on the caller's own height -- and the caller is a hover craft whose
    // height depends on the answer. That loop bounces: a road sample two metres
    // uphill slips in and out of the ceiling as the craft bobs, the ground under
    // it moves by the slope, and the hover spring chases it. (It did; this
    // function used to return the highest, and gliders juddered on every
    // gradient.)
    //
    // The ceiling only REJECTS, never selects. A branch out of reach overhead --
    // a flyover -- is skipped and the next-nearest answers instead, which is what
    // an underpass needs, and it costs no feedback because the two storeys are
    // metres apart rather than a bob apart.
    float bestD2 = 0.0f, bestY = 0.0f;
    bool  found = false;
    for (std::size_t i = 0; i < segs; ++i) {
        const glm::vec2 a = m_centerline[i], b = m_centerline[(i + 1) % n];
        const glm::vec2 ab = b - a;
        const float L2 = glm::dot(ab, ab);
        const float t = L2 > 1e-8f ? glm::clamp(glm::dot(xz - a, ab) / L2, 0.0f, 1.0f) : 0.0f;
        const glm::vec2 p = a + ab * t;
        const float d2 = glm::dot(xz - p, xz - p);
        if (d2 > lim) continue;
        float y = glm::mix(m_centerlineY[i], m_centerlineY[(i + 1) % n], t);
        // Follow the cross-fall out to where the question was actually asked. The
        // sign matches loft's: `side` is the road's right, positive bank drops
        // that edge, so the surface FALLS across a positive offset. Clamped to the
        // carriageway, or a query beyond the edge would extrapolate the tilt off
        // into the scenery.
        const float reach = edgeReach();
        const bool  crowned = m_centerlineCrown.size() == n;
        if (i < m_centerlineBank.size() || reach > 1e-4f || crowned) {
            const float bk = (i < m_centerlineBank.size())
                ? glm::mix(m_centerlineBank[i], m_centerlineBank[(i + 1) % n], t)
                : 0.0f;
            const float L = std::sqrt(L2);
            const glm::vec2 dir = (L > 1e-5f) ? ab / L : glm::vec2(0.0f, 1.0f);
            const glm::vec2 rel = xz - p;
            const float half = width * 0.5f;
            const float across = rel.x * dir.y - rel.y * dir.x;   // signed, to the right
            if (bk != 0.0f)
                y -= glm::clamp(across, -half, half) * std::tan(glm::radians(bk));
            // ...and the crown: the middle stands up to a few centimetres over
            // the edges, on a parabola (see loft).
            if (crowned && half > 1e-4f) {
                const float cr = glm::mix(m_centerlineCrown[i], m_centerlineCrown[(i + 1) % n], t);
                float w, sl;
                crownAt(across, w, sl);
                y += cr * w;
            }
            // ...and climb the raised edge beyond the carriageway, so a craft that
            // rides up the lip is lifted by it. Without this the wall is something
            // you collide with but hover straight through, which is the difference
            // between a banked track and a fence.
            if (reach > 1e-4f) {
                const float up = glm::clamp(std::abs(across) - half, 0.0f, reach);
                y += up * (edgeRise() / reach);
            }
        }
        if (y > maxY) continue;                       // out of reach overhead
        if (!found || d2 < bestD2) { bestD2 = d2; bestY = y; found = true; }
    }
    if (found) {
        outY = bestY;
        if (outDist2) *outDist2 = bestD2;
    }
    return found;
}

void RoadSystem::clearGeometry() {
    m_mesh = fitzel::Mesh(); m_verts = 0;
    m_bridgeMesh = fitzel::Mesh(); m_bridgeVerts = 0;
    m_loopMesh = fitzel::Mesh(); m_loopVerts = 0;
    m_loops.clear();
    m_junctionMesh = fitzel::Mesh(); m_junctionVerts = 0;
    m_lineMesh = fitzel::Mesh(); m_lineVerts = 0;
    m_settsMesh = fitzel::Mesh(); m_settsVerts = 0;
    m_wallMd = fitzel::MeshData();
    m_junctions.clear();
    m_collVerts.clear(); m_collIndices.clear(); m_centerline.clear();
    m_centerlineBox = glm::vec4(1e30f, 1e30f, -1e30f, -1e30f);
    m_centerlineY.clear();
    m_centerlineBank.clear();
    m_centerlineCrown.clear();
    m_sideBatches.clear();
}

std::vector<roadside::Instance> RoadSystem::placeLine(const roadside::Line& line) const {
    if (m_centerline.size() < 2) return {}; // placements follow a committed road
    // Drape on the current terrain (which holds the graded corridor), so a post
    // stands on the ground the road actually sits on. An on-road line instead
    // stands on the carriageway, so it also gets the road's own profile (deck
    // height + cross-fall per sample) -- draping it on the terrain would bury it
    // in the asphalt and drop it off every bridge.
    auto ground = [this](float x, float z) { return m_streamer.heightAt(x, z); };
    return roadside::generate(line, m_centerline, width * 0.5f, ground,
                              m_centerlineY, m_centerlineBank);
}

void RoadSystem::rebuildSideObjects() {
    m_sideBatches.clear();
    if (m_centerline.size() < 2) return; // side objects follow a committed road
    for (const roadside::Line& line : sideLines) {
        auto inst = placeLine(line);
        if (inst.empty()) continue;
        m_sideBatches.push_back({line.model, line.scale, line.knockable,
                                 line.mass, std::move(inst)});
    }
}

void RoadSystem::rebuildDecals() {
    m_decalBatches.clear();
    if (m_centerline.size() < 2) return; // decals follow a committed road
    fitzel::Shader* lit = m_mat.shader();
    if (!lit) return;

    // The images this pass actually uses, which becomes the cache afterwards:
    // an image nobody names any more is released, one that is still named is
    // carried over rather than re-decoded.
    std::unordered_map<std::string, std::shared_ptr<fitzel::Texture>> keep;

    for (const roaddecal::Decal& d : decals) {
        fitzel::MeshData md = roaddecal::generate(d, m_centerline, m_centerlineY,
                                                  m_centerlineBank, &m_centerlineCrown,
                                                  width * 0.5f);
        if (md.vertices.empty()) continue;
        std::shared_ptr<fitzel::Texture> tex;
        if (const auto it = m_decalTex.find(d.texture); it != m_decalTex.end())
            tex = it->second;
        else
            tex = m_assetDb.loadTexture(resolveTexPath(d.texture));
        if (!tex) continue;   // the image is gone: draw nothing, not a white patch
        keep[d.texture] = tex;

        DecalBatch b{fitzel::Mesh::create(md), fitzel::Material(*lit), std::move(tex),
                     d.blend == roaddecal::Blend::Blend,
                     std::clamp(d.opacity, 0.0f, 1.0f)};

        // Every uniform the decal depends on is written HERE, including the ones
        // it wants at their default: the lit program is shared, so a uniform a
        // material never writes keeps whatever the previous draw left in it (the
        // Renderer's baseline covers some of these, but not uColorMode, uTint or
        // uAlphaCutoff -- and a decal that inherited the road's tint or the
        // terrain's colour mode would be a mystery to debug).
        b.mat.set("uColorMode", 2)
             .set("uTint", d.tint)
             .set("uRoadFade", 0.0f)      // the ribbon's edge fade is not ours
             .set("uHasNormalMap", 0)
             .set("uAlphaCutout", d.blend == roaddecal::Blend::Cutout ? 1 : 0)
             .set("uAlphaCutoff", std::clamp(d.cutoff, 0.0f, 1.0f));
        b.mat.setTexture("uTexture", *b.tex, 0);

        // Glow. The image is its own emission map, so only its painted texels
        // light up -- which is what makes a boost pad read as a lit strip on dark
        // tarmac rather than a glowing rectangle. Unit 3 is the slot the road's
        // own glow map uses; units only have to be unique within one draw.
        const float glow = std::max(d.glowStrength, 0.0f);
        b.mat.set("uEmission", d.glow)
             .set("uEmissionStrength", glow)
             .set("uHasEmissionMap", glow > 0.0f ? 1 : 0)
             .set("uEmissionUVScale", glm::vec2(1.0f)); // the patch's own 0..1 UVs
        if (glow > 0.0f) b.mat.setTexture("uEmissionMap", *b.tex, 3);

        m_decalBatches.push_back(std::move(b));
    }
    m_decalTex.swap(keep);
}

void RoadSystem::applyDecalWetness(float wetness, float waterLevel) {
    // Neither uniform is in the Renderer's baseline, so they carry over from
    // whatever drew last -- and a decal is painted ON the carriageway, so the
    // answer it wants is the carriageway's own. Markings on a soaked track are
    // soaked; left at someone else's value they read as dry paint on wet tarmac.
    for (DecalBatch& b : m_decalBatches)
        b.mat.set("uWetness", wetness).set("uWaterLevel", waterLevel);
}

void RoadSystem::rebuildCity() {
    m_city.clear();
    m_cityMeshes.clear();
    if (!cityEnabled || biomes.empty() || !cityPalettes) return;
    if (m_centerline.size() < 2) return; // the city follows a committed road
    // Terrain heights come from the LIVE streamer, which already holds the graded
    // corridor: a facade meets the ground the road actually cut, not the hillside
    // that was there before Build. Same reason rebuildSideObjects samples here.
    auto ground = [this](float x, float z) { return m_streamer.heightAt(x, z); };
    m_city = city::generate(m_centerline, m_centerlineY, width * 0.5f, biomes,
                            cityPalettes(biomes), ground, std::max(cityBudget, 0));

    // Upload the merged geometry and drop the CPU copy: a district's vertices are
    // tens of megabytes, and nothing reads them again (bake() re-runs the
    // generator from the stored params rather than scavenging triangles).
    m_cityMeshes.reserve(m_city.batches.size());
    for (city::Batch& b : m_city.batches) {
        m_cityMeshes.push_back(fitzel::Mesh::create(b.data));
        b.data = fitzel::MeshData{};
    }
}

void RoadSystem::rebuildMeshWith(const roadjunction::Plan& jp) {
    needsBuild = false;
    const Layout lo = layout(&jp);
    if (lo.center.size() < 2) { clearGeometry(); return; }

    // Loft the ribbon on the road's own profile (+ a hair), exactly as build()
    // does -- deliberately NOT on the sampled terrain height. build() grades the
    // corridor to sit a clearance (kRoadClear + the sub-cell bulge) BELOW this
    // profile so the ground can't poke through the asphalt; draping the ribbon
    // back down onto that sunk terrain (as this once did) drops it by that
    // clearance and lets the bulges show through again. That was the bug where a
    // road came up clean on Build but had the terrain poking through after a
    // reload -- a reload re-lofts the mesh through this path, not build(). The
    // profile already tracks terrain regen (layout() recomputes it from the base
    // each call), so following it here still adapts to a changed landscape, and it
    // stays level across a bridge span where the terrain drops into the gap.
    std::vector<float> h(lo.center.size());
    for (std::size_t i = 0; i < lo.center.size(); ++i)
        h[i] = lo.prof[i] + 0.06f; // lifted a touch so the ribbon reads above the ground
    loft(lo.center, h, lo.bank, lo.loops, lo.jcut, &jp);
    buildConcrete(lo);
    buildLoops(lo);
    buildJunctions(jp);
    rebuildSideObjects();
    rebuildCity();
    rebuildDecals();
}

bool RoadSystem::buildWith(const roadjunction::Plan& jp,
                           fitzel::TerrainEditField& edit, glm::vec2& outMin,
                           glm::vec2& outMax, GradeClaims* claims) {
    needsBuild = false;
    vegDirty   = true; // vegetation must re-evaluate against the new road

    // 1) The road's profile over the bare terrain, and the gaps it has to span.
    const Layout L = layout(&jp);
    if (L.center.size() < 2) { clearGeometry(); return false; }

    const fitzel::TerrainSettings& s = m_streamer.settings();

    // 2) Loft the ribbon on the graded profile (lifted a hair above the surface),
    //    then hang the decks under wherever it crosses a gap.
    std::vector<float> surf(L.prof.size());
    for (std::size_t i = 0; i < L.prof.size(); ++i) surf[i] = L.prof[i] + 0.06f;
    loft(L.center, surf, L.bank, L.loops, L.jcut, &jp);
    buildConcrete(L);
    buildLoops(L);
    buildJunctions(jp);
    // Side objects are generated by the caller AFTER it republishes the graded
    // terrain (rebuildSideObjects), so posts drape on the corridor this build
    // just cut -- not on the pre-grade ground. loft() has set m_centerline for it.
    //
    // Decals do not wait for that: they lie on the ROAD, whose profile loft() has
    // just published, and never touch the ground the corridor is being cut into.
    rebuildDecals();

    // 3) Grade a corridor into the terrain edit field: cells within half-width get
    //    the road height; a `shoulder` band eases back to the natural ground. All
    //    deltas are stored relative to the base terrain, so the corridor is fully
    //    owned/overwritten here (repeatable, and it flattens whatever was under it).
    //    Under a bridge the grading is weighted out entirely -- the ground keeps its
    //    natural shape and the deck does the crossing.
    // The corridor is cut to the whole section, raised edges included: the lip
    // stands ABOVE the road, but its footprint is still road, and ground left
    // ungraded under it would poke through the outer half of the wall.
    const float half   = surfaceHalf();
    // With side slopes the corridor reaches as far as the deepest cutting or
    // the highest bank along the road takes its slope (see batter), plus a few
    // metres for ground that rises or falls across the line on its way out.
    float slopeRun = 0.0f;
    if (batter > 0.0f) {
        float dh = 0.0f;
        for (std::size_t i = 0; i < L.prof.size(); ++i)
            dh = std::max(dh, L.gradeW[i] * std::fabs(L.prof[i] - L.ground[i]));
        slopeRun = std::min(kBatterSpread * batter * (dh + 4.0f), 150.0f);   // with room to spare
    }
    const float reach  = half + bed + std::max(shoulder, slopeRun);
    m_gradeReach = reach;
    glm::vec2 lo(L.center[0]), hi(L.center[0]);
    for (const glm::vec2& c : L.center) {
        lo = glm::min(lo, c); hi = glm::max(hi, c);
    }
    lo -= glm::vec2(reach); hi += glm::vec2(reach);
    // An apron at a shallow crossing reaches well past this road's own corridor,
    // and ground outside the swept rectangle is never visited -- so the natural
    // terrain would rise straight through the plate's far corners.
    for (const roadjunction::Crossing& x : jp.grade)
        for (const glm::vec2& p : x.plate) {
            lo = glm::min(lo, p - glm::vec2(bed + shoulder));
            hi = glm::max(hi, p + glm::vec2(bed + shoulder));
        }

    // Which segments can reach each 32 m tile, so a cell asks only those -- in
    // their own order, so it gets the answer asking all of them gave. A long
    // road's box is mostly empty ground: a three-kilometre Autobahn across the
    // map is nine million cells, and every one of them asked all fifteen
    // hundred segments. A tile no segment and no apron reaches is skipped.
    constexpr float kBin = 32.0f;
    const int tx0 = static_cast<int>(std::floor(lo.x / kBin)), tz0 = static_cast<int>(std::floor(lo.y / kBin));
    const int tnx = static_cast<int>(std::floor(hi.x / kBin)) - tx0 + 2;
    const int tnz = static_cast<int>(std::floor(hi.y / kBin)) - tz0 + 2;
    std::vector<std::vector<std::uint32_t>> bins(static_cast<std::size_t>(tnx) * static_cast<std::size_t>(tnz));
    std::vector<char> live(bins.size(), 0);
    auto tileOf = [&](float v, int t0, int tn) {
        return std::clamp(static_cast<int>(std::floor(v / kBin)) - t0, 0, tn - 1);
    };
    auto mark = [&](glm::vec2 a, glm::vec2 b, float pad, std::uint32_t seg, bool isSeg) {
        const int xa = tileOf(std::min(a.x, b.x) - pad, tx0, tnx), xb = tileOf(std::max(a.x, b.x) + pad, tx0, tnx);
        const int za = tileOf(std::min(a.y, b.y) - pad, tz0, tnz), zb = tileOf(std::max(a.y, b.y) + pad, tz0, tnz);
        for (int z = za; z <= zb; ++z)
            for (int x = xa; x <= xb; ++x) {
                const std::size_t t = static_cast<std::size_t>(z) * tnx + x;
                live[t] = 1;
                if (isSeg) bins[t].push_back(seg);
            }
    };
    for (std::size_t k = 0; k + 1 < L.center.size(); ++k)
        mark(L.center[k], L.center[k + 1], reach, static_cast<std::uint32_t>(k), true);
    for (const roadjunction::Crossing& x : jp.grade) {
        glm::vec2 pa(1e30f), pb(-1e30f);
        for (const glm::vec2& p : x.plate) { pa = glm::min(pa, p); pb = glm::max(pb, p); }
        if (pa.x <= pb.x) mark(pa, pb, bed + shoulder, 0, false);
    }

    const float cell = edit.cell;
    const int ix0 = static_cast<int>(std::floor(lo.x / cell));
    const int ix1 = static_cast<int>(std::ceil (hi.x / cell));
    const int iz0 = static_cast<int>(std::floor(lo.y / cell));
    const int iz1 = static_cast<int>(std::ceil (hi.y / cell));
    for (int iz = iz0; iz <= iz1; ++iz) {
        const int tz = tileOf(static_cast<float>(iz) * cell, tz0, tnz);
        for (int ix = ix0; ix <= ix1; ++ix) {
            const glm::vec2 w(ix * cell, iz * cell);
            const std::size_t tile = static_cast<std::size_t>(tz) * tnx + tileOf(w.x, tx0, tnx);
            if (!live[tile]) continue;
            // Which stretch of road owns this cell.
            //
            // "The nearest one in plan view" is wrong wherever the road crosses
            // itself -- a figure-of-eight's underpass being the case that matters.
            // There, two branches sit over the same ground at different heights,
            // and the nearer one in XZ is not the one the ground belongs to: the
            // ground belongs to the LOWER branch, because the upper is on a deck
            // that wants no grading at all (its gradeW is 0). Deciding by distance
            // graded the underpass floor up to the flyover's height, which is
            // exactly what made a working figure-of-eight look broken.
            //
            // So: any branch whose CARRIAGEWAY covers this cell claims it, lowest
            // wins. Only if none does -- the cell is in a shoulder and nothing
            // else -- does distance decide, which is the old behaviour and the
            // right one for a road that does not cross itself.
            float bestD2 = reach * reach + 1.0f;   // for the shoulder fallback
            float roadH = 0.0f, gradeW = 1.0f, lateral = 0.0f, bankDeg = 0.0f;
            float ownD2 = 0.0f;
            bool  owned = false;                   // a carriageway covers the cell
            const float half2 = half * half;
            for (const std::uint32_t sg : bins[tile]) {
                const std::size_t k = sg;
                float t;
                const float d2 = distToSeg(w, L.center[k], L.center[k + 1], t);
                if (d2 > reach * reach) continue;
                const float h = glm::mix(L.prof[k], L.prof[k + 1], t);
                const bool  under = d2 <= half2;
                if (under ? (owned && h >= roadH)
                          : (owned || d2 >= bestD2)) continue;
                // Signed offset across the road, so a banked section grades the
                // bed it actually needs rather than a level one its low edge then
                // pokes through. Sign matches loft's `side` = (fwd.y, -fwd.x),
                // i.e. positive is the right-hand edge.
                const glm::vec2 seg = L.center[k + 1] - L.center[k];
                const float     len = glm::length(seg);
                const glm::vec2 dir = (len > 1e-5f) ? seg / len : glm::vec2(0.0f, 1.0f);
                const glm::vec2 rel = w - (L.center[k] + seg * t);
                roadH   = h;
                gradeW  = glm::mix(L.gradeW[k], L.gradeW[k + 1], t);
                bankDeg = L.bank.empty() ? 0.0f
                                         : glm::mix(L.bank[k], L.bank[k + 1], t);
                lateral = rel.x * dir.y - rel.y * dir.x; // dot(rel, (dir.y,-dir.x))
                ownD2   = d2;
                if (under) owned = true;
                else       bestD2 = d2;
            }
            // A junction apron owns every cell it covers outright, flat and level
            // at its own height. Both roads of a crossing are handed the SAME
            // polygon and the SAME height (roadjunction::Plan::grade), so whichever
            // of them happens to write this cell last writes the same number --
            // which makes the ground under a junction independent of the order the
            // list is built in, and not merely repeatable.
            for (const roadjunction::Crossing& x : jp.grade) {
                if (!roadjunction::insidePlate(x.plate, w)) continue;
                if (owned && x.y >= roadH) continue;   // lowest wins, as above
                roadH   = x.y;
                gradeW  = 1.0f;
                bankDeg = 0.0f;
                lateral = 0.0f;
                ownD2   = 0.0f;
                owned   = true;
            }
            if (!owned && bestD2 > reach * reach) continue; // outside the corridor
            const float d = std::sqrt(ownD2);
            const float base = terrainBaseHeight(s, w.x, w.y);
            // The surface a banked section presents at this offset. Positive bank
            // drops the RIGHT edge (loft rolls sideDir's y to -sin), and `lateral`
            // is positive to the right -- so the surface FALLS across the offset,
            // hence the minus. Getting this backwards grades the bed the mirror
            // image of the road above it, which buries one edge and leaves the
            // other hanging.
            const float surfH = roadH - lateral * std::tan(glm::radians(bankDeg));
            float target = surfH;
            float flat   = 1.0f; // 1 = flattened onto the road, 0 = natural ground
            bool  sunk   = false; // the bulge already taken off (an earthwork's slope)
            if (d > half + bed) {
                const float x = d - half - bed;
                const float e = glm::clamp(x / std::max(shoulder, 1e-3f), 0.0f, 1.0f);
                float k = e * e * (3.0f - 2.0f * e);
                target = glm::mix(surfH, base, k);
                if (batter > 0.0f) {
                    // An earthwork: a straight slope of 1:batter off the verge
                    // until it meets the land, as a cutting or a bank is built
                    // -- or the shoulder's blend wherever that is gentler (a
                    // road a few decimetres off the ground). It starts from the
                    // verge as the bed is really graded, sunk under its bulge
                    // (below), the sink let go over the slope's first two
                    // metres -- the slope is ground, nothing lies on it to poke
                    // through, and a per-cell sink all the way up would leave
                    // it as rough as the bulges are. Ended over the last fifth
                    // of the corridor whatever the land does.
                    const float let  = glm::clamp(x / 2.0f, 0.0f, 1.0f);
                    const float foot = surfH - kRoadClear -
                                       baseBulge(s, w, cell) * (1.0f - let * let * (3.0f - 2.0f * let));
                    const float sh   = glm::mix(foot, base, k);
                    const float cone = base > foot ? std::min(base, foot + x / batter)
                                                   : std::max(base, foot - x / batter);
                    target = base > foot ? std::min(sh, cone) : std::max(sh, cone);
                    const float span = reach - half - bed;
                    const float out = glm::clamp((x - 0.8f * span) / std::max(0.2f * span, 1e-3f), 0.0f, 1.0f);
                    target = glm::mix(target, base, out * out * (3.0f - 2.0f * out));
                    k = std::fabs(base - foot) > 1e-3f
                            ? glm::clamp((target - foot) / (base - foot), 0.0f, 1.0f) : 1.0f;
                    sunk = true;
                }
                flat   = 1.0f - k;
            }
            // Ease the whole corridor back to the bare ground across a bridge's
            // abutments, and let it go completely under the span itself.
            target = glm::mix(base, target, gradeW);
            flat  *= gradeW;
            // The terrain mesh adds the *exact* base noise to a bilinear sample of
            // this delta field, and its vertices are finer than our cell grid. So
            // whatever the base bulges between our nodes survives the flattening
            // and pokes up through the asphalt. Sink the node by that bulge,
            // measured as the base's linear-interpolation error at the four edge
            // midpoints: both nodes of an edge measure the same error there, so
            // their average always covers it.
            if (flat > 0.0f && !sunk) target -= flat * (kRoadClear + baseBulge(s, w, cell));
            const std::int64_t key = fitzel::TerrainEditField::cellKey(ix, iz);
            if (claims) {
                GradeClaim& c = claims->try_emplace(key, GradeClaim{base}).first->second;
                if (owned && flat >= 0.999f) {
                    c.ownY  = c.owned ? std::min(c.ownY, target) : target;
                    c.owned = true;
                } else if (flat > 0.0f) {
                    // How hard this road holds the cell (see GradeClaim): `past`
                    // is how far into the shoulder, `edge` how far off the
                    // carriageway. A metre into the shoulder weighs a few hundred
                    // times less than the bed; between two beds the nearer
                    // carriageway leads.
                    const float past = std::max(d - half - bed, 0.0f) + 0.25f;
                    const float edge = std::max(d - half, 0.0f) + 0.5f;
                    const float w    = flat / (past * past * past * past * edge * edge);
                    c.wSum += w;
                    c.wY   += w * target;
                    c.lastY = target;
                    ++c.n;
                }
            }
            // Drop the cell rather than storing a zero, so a stretch that used to be
            // an embankment and is now bridged gives its ground back (and the map
            // doesn't fill up with no-ops under every span).
            if (std::fabs(target - base) < 1e-4f) edit.deltas.erase(key);
            else                                  edit.deltas[key] = target - base;
        }
    }

    outMin = lo - glm::vec2(cell);
    outMax = hi + glm::vec2(cell);
    return true;
}

bool RoadSystem::releaseCorridor(fitzel::TerrainEditField& edit,
                                 const std::function<float(std::int64_t)>& keep,
                                 glm::vec2& outMin, glm::vec2& outMax) const {
    // The centreline the last Build graded along (loft() published it), or the
    // control points' curve for a road that was never built.
    const std::vector<glm::vec2> center =
        m_centerline.size() >= 2 ? m_centerline : sampleCenterlineXZ(nullptr);
    if (center.size() < 2) return false;

    // Exactly the reach buildWith() writes: carriageway, lip and shoulder --
    // plus every junction apron the road graded, which at an oblique crossing
    // reaches past the corridor.
    const float reach = gradeReach();
    glm::vec2 lo(center[0]), hi(center[0]);
    for (const glm::vec2& c : center) { lo = glm::min(lo, c); hi = glm::max(hi, c); }
    lo -= glm::vec2(reach); hi += glm::vec2(reach);
    for (const roadjunction::Crossing& x : m_junctions)
        for (const glm::vec2& p : x.plate) {
            lo = glm::min(lo, p - glm::vec2(bed + shoulder));
            hi = glm::max(hi, p + glm::vec2(bed + shoulder));
        }

    const float cell = edit.cell;
    const int ix0 = static_cast<int>(std::floor(lo.x / cell));
    const int ix1 = static_cast<int>(std::ceil (hi.x / cell));
    const int iz0 = static_cast<int>(std::floor(lo.y / cell));
    const int iz1 = static_cast<int>(std::ceil (hi.y / cell));
    bool any = false;
    for (int iz = iz0; iz <= iz1; ++iz) {
        for (int ix = ix0; ix <= ix1; ++ix) {
            const glm::vec2 w(ix * cell, iz * cell);
            bool mine = false;
            for (std::size_t k = 0; k + 1 < center.size() && !mine; ++k) {
                float t;
                mine = distToSeg(w, center[k], center[k + 1], t) <= reach * reach;
            }
            for (std::size_t j = 0; j < m_junctions.size() && !mine; ++j)
                mine = roadjunction::insidePlate(m_junctions[j].plate, w);
            if (!mine) continue;
            const std::int64_t key = fitzel::TerrainEditField::cellKey(ix, iz);
            // The corridor overwrote whatever was here with an absolute height,
            // so the ground under it is gone either way; what is given back is
            // the natural terrain plus what another system says it still owns.
            const float k = keep ? keep(key) : 0.0f;
            if (std::fabs(k) < 1e-4f) any |= edit.deltas.erase(key) > 0;
            else { edit.deltas[key] = k; any = true; }
        }
    }
    outMin = lo - glm::vec2(cell);
    outMax = hi + glm::vec2(cell);
    return any;
}

RoadSystem::Preview RoadSystem::previewGeometry() const {
    Preview pv;
    std::vector<int> ptSample;
    const std::vector<glm::vec2> center = sampleCenterlineXZ(&ptSample);
    if (center.size() < 2) return pv;
    // Draped on the *current* ground (cheap, and after a build that ground is
    // the graded corridor) plus the height offsets, so raising a point shows up
    // in the preview immediately instead of only after Build.
    const std::vector<float> off  = pointRamp(ptLift, ptSample, center.size());
    const std::vector<float> roll = pointRamp(ptBank, ptSample, center.size());
    pv.ptSample = ptSample;
    const float half = width * 0.5f;
    pv.center.reserve(center.size());
    pv.left.reserve(center.size());
    pv.right.reserve(center.size());
    for (std::size_t i = 0; i < center.size(); ++i) {
        glm::vec2 fwd = (i == 0)                 ? center[1] - center[0]
                      : (i + 1 == center.size()) ? center[i] - center[i - 1]
                                                 : center[i + 1] - center[i - 1];
        if (glm::length(fwd) < 1e-4f) fwd = glm::vec2(0, 1);
        fwd = glm::normalize(fwd);
        const glm::vec2 side(fwd.y, -fwd.x);
        const glm::vec2 c = center[i];
        const float lift = off.empty() ? 0.0f : off[i];
        // The edges tilt with the section, exactly as loft() will build them --
        // the preview is the only thing the user sees while setting the cross-fall,
        // so it has to show the roll rather than two level rails.
        const float br = glm::radians(roll.empty() ? 0.0f : roll[i]);
        const float cb = std::cos(br), sb = std::sin(br);
        const glm::vec2 l = c - side * (half * cb);
        const glm::vec2 r = c + side * (half * cb);
        const float cy = m_streamer.heightAt(c.x, c.y) + 0.10f + lift;
        // Edges ride off the CENTRE's height once banked -- draping each rail on
        // its own ground would cancel the tilt on a slope.
        const float drop = half * sb;
        pv.center.push_back({c.x, cy, c.y});
        pv.left.push_back  ({l.x, (br != 0.0f) ? cy + drop
                                    : m_streamer.heightAt(l.x, l.y) + 0.10f + lift, l.y});
        pv.right.push_back ({r.x, (br != 0.0f) ? cy - drop
                                    : m_streamer.heightAt(r.x, r.y) + 0.10f + lift, r.y});
    }
    return pv;
}
