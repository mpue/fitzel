#include "RoadSet.hpp"

#include <cmath>

#include <utility>

#include <nlohmann/json.hpp>

#include "SandboxMath.hpp"   // kLineBreak

RoadSet::RoadSet(fitzel::Shader& lit, fitzel::AssetDatabase& assetDb,
                 fitzel::TerrainStreamer& streamer, std::string texDir)
    : m_lit(lit), m_assetDb(assetDb), m_streamer(streamer),
      m_texDir(std::move(texDir)) {
    // The scene always has a road to edit, even before the author draws one --
    // see the header comment. Named here rather than in add() because add() is
    // an authored gesture and this one is not.
    emplace().name = "Road";
    relist();
}

RoadSystem& RoadSet::emplace() {
    Slot s;
    s.road = std::make_unique<RoadSystem>(m_lit, m_assetDb, m_streamer, m_texDir);
    s.id   = m_nextId++;
    RoadSystem& r = *s.road;
    m_slots.push_back(std::move(s));
    r.pierBlocked = [this, &r](glm::vec2 foot, float deckY, float rad, float& floor) {
        return pierBlocked(&r, foot, deckY, rad, floor);
    };
    if (onCreate) onCreate(r);
    return r;
}

bool RoadSet::pierBlocked(const RoadSystem* self, glm::vec2 foot, float deckY, float r, float& floor) const {
    // Under the deck by more than a storey (the deck's own approach is not in
    // the way) and within its section of the foot: a column on that road.
    // Further out, within the reach its cuttings could have, the column goes
    // down to that road's level: buried where the ground is still there,
    // standing on the slope where it was dug away. Deeper than needed costs
    // nothing anyone sees.
    constexpr float kStorey = 3.0f, kEarthworks = 80.0f;
    bool blocked = false;
    for (const PierKeep& k : m_pierKeep) {
        if (k.road == self) continue;
        const float pad = r + kEarthworks;
        if (foot.x < k.box.x - pad || foot.x > k.box.z + pad || foot.y < k.box.y - pad || foot.y > k.box.w + pad) continue;
        const float lim = (k.half + r) * (k.half + r), far = (k.half + pad) * (k.half + pad);
        for (std::size_t i = 0; i + 1 < k.center.size(); ++i) {
            const glm::vec2 a = k.center[i], ab = k.center[i + 1] - a;
            const float L2 = glm::dot(ab, ab);
            const float t = L2 > 1e-8f ? glm::clamp(glm::dot(foot - a, ab) / L2, 0.0f, 1.0f) : 0.0f;
            const glm::vec2 d = foot - (a + ab * t);
            const float d2 = glm::dot(d, d);
            if (d2 > far) continue;
            const float y = glm::mix(k.prof[i], k.prof[i + 1], t);
            if (deckY - y <= kStorey) continue;
            if (d2 <= lim) blocked = true;
            floor = std::min(floor, y - 1.0f);
        }
    }
    return blocked;
}

void RoadSet::relist() {
    m_live.clear();
    for (const Slot& s : m_slots)
        if (s.alive) m_live.push_back(s.road.get());
    m_sel = clampIndex(m_sel);
}

int RoadSet::add(const std::string& name) {
    RoadSystem& r = emplace();
    r.name = name.empty() ? ("Road " + std::to_string(m_slots.back().id)) : name;
    relist();
    m_sel = static_cast<int>(m_live.size()) - 1;
    return m_sel;
}

bool RoadSet::remove(int i) {
    if (m_live.size() < 2) return false;          // there is always one road
    if (i < 0 || i >= static_cast<int>(m_live.size())) return false;
    RoadSystem* victim = m_live[i];
    for (Slot& s : m_slots)
        if (s.road.get() == victim) s.alive = false;
    relist();
    m_sel = clampIndex(i);                        // the next road down the list
    return true;
}

int RoadSet::idAt(int i) const {
    if (i < 0 || i >= static_cast<int>(m_live.size())) return -1;
    const RoadSystem* r = m_live[i];
    for (const Slot& s : m_slots)
        if (s.road.get() == r) return s.id;
    return -1;
}

int RoadSet::indexOfId(int id) const {
    for (int i = 0; i < static_cast<int>(m_live.size()); ++i)
        if (idAt(i) == id) return i;
    return -1;
}

RoadSystem* RoadSet::byId(int id) {
    for (Slot& s : m_slots)
        if (s.id == id) return s.road.get();
    return nullptr;
}

void RoadSet::setAlive(int id, bool alive) {
    for (Slot& s : m_slots)
        if (s.id == id) s.alive = alive;
    relist();
}

std::vector<roadjunction::Plan> RoadSet::planJunctions() {
    std::vector<roadjunction::Trace> traces;
    traces.reserve(m_live.size());
    for (const RoadSystem* r : m_live) traces.push_back(r->trace());
    m_pierKeep.clear();
    for (std::size_t i = 0; i < traces.size(); ++i) {
        const roadjunction::Trace& t = traces[i];
        if (!t.enabled || t.center.size() < 2) continue;
        PierKeep k;
        k.road = m_live[i];
        glm::vec2 lo(1e30f), hi(-1e30f);
        for (const glm::vec2& c : t.center) { lo = glm::min(lo, c); hi = glm::max(hi, c); }
        k.box    = glm::vec4(lo - glm::vec2(t.half), hi + glm::vec2(t.half));
        k.center = t.center;
        k.prof   = t.prof;
        k.half   = t.half;
        m_pierKeep.push_back(std::move(k));
    }
    m_junctions = roadjunction::find(traces);
    return roadjunction::assign(m_junctions, traces);
}

bool RoadSet::buildAll(fitzel::TerrainEditField& edit, glm::vec2& outMin,
                       glm::vec2& outMax) {
    const std::vector<roadjunction::Plan> plans = planJunctions();
    bool any = false;
    RoadSystem::GradeClaims claims;
    for (std::size_t i = 0; i < m_live.size(); ++i) {
        glm::vec2 mn, mx;
        if (!m_live[i]->buildWith(plans[i], edit, mn, mx, &claims)) continue;
        if (!any) { outMin = mn; outMax = mx; any = true; }
        else      { outMin = glm::min(outMin, mn); outMax = glm::max(outMax, mx); }
    }
    // Each road writes its whole corridor, and the one written last owned every
    // cell they share -- its shoulder too, which eases the ground back to the
    // natural terrain. A road laid a few metres beside another brought the hill
    // up through its neighbour's asphalt that way; and where the neighbour stood
    // on a bank, its shoulder dug the other road's bed out from under the
    // pavement, so the slabs stood half a metre over the grass and the asphalt's
    // rolled edge hung down beside them like a wall. So the cells are settled
    // only once every road has said what it wants of them (GradeClaim).
    for (const auto& [key, c] : claims) {
        const float h = c.height();
        if (std::fabs(h - c.base) < 1e-4f) edit.deltas.erase(key);
        else                               edit.deltas[key] = h - c.base;
    }
    return any;
}

bool RoadSet::buildNear(const std::vector<int>& ids, fitzel::TerrainEditField& edit,
                        glm::vec2& outMin, glm::vec2& outMax, std::vector<RoadSystem*>* rebuilt) {
    // The ground the new roads reach: their control points, padded by the
    // corridor and a junction apron's worth.
    glm::vec2 lo(1e30f), hi(-1e30f);
    for (int id : ids) {
        const int i = indexOfId(id);
        if (i < 0) continue;
        const RoadSystem& r = *m_live[static_cast<std::size_t>(i)];
        const float reach = r.gradeReach() + 16.0f;
        for (const glm::vec2& p : r.roadPts) {
            lo = glm::min(lo, p - glm::vec2(reach));
            hi = glm::max(hi, p + glm::vec2(reach));
        }
    }
    if (lo.x > hi.x) return false;
    // Every road with ground in there is built again: the new road's junctions
    // are theirs too, and a cell in the box is settled from all of them.
    const std::vector<roadjunction::Plan> plans = planJunctions();
    RoadSystem::GradeClaims claims;
    bool any = false;
    for (std::size_t i = 0; i < m_live.size(); ++i) {
        RoadSystem& r = *m_live[i];
        const float reach = r.gradeReach();
        glm::vec2 a(1e30f), z(-1e30f);
        for (const glm::vec2& p : r.roadPts) { a = glm::min(a, p); z = glm::max(z, p); }
        if (a.x - reach > hi.x || z.x + reach < lo.x || a.y - reach > hi.y || z.y + reach < lo.y) continue;
        glm::vec2 mn, mx;
        if (!r.buildWith(plans[i], edit, mn, mx, &claims)) continue;
        any = true;
        if (rebuilt) rebuilt->push_back(&r);
    }
    // Settled inside the box only. Out there the roads built again are what
    // they were -- and their cells may be shared with roads this build did not
    // ask, whose wishes a settle from these claims alone would overrule.
    const float cell = edit.cell;
    for (const auto& [key, c] : claims) {
        const int ix = static_cast<int>(key >> 32);
        const int iz = static_cast<int>(static_cast<std::int32_t>(key & 0xffffffff));
        const glm::vec2 w(ix * cell, iz * cell);
        if (w.x < lo.x || w.x > hi.x || w.y < lo.y || w.y > hi.y) continue;
        const float h = c.height();
        if (std::fabs(h - c.base) < 1e-4f) edit.deltas.erase(key);
        else                               edit.deltas[key] = h - c.base;
    }
    outMin = lo;
    outMax = hi;
    return any;
}

void RoadSet::rebuildMeshes() {
    // The junctions are planned here too, not only in buildAll. A scene load
    // comes through this path and never touches the terrain (the graded corridor
    // rides in with the scene's terrain edits), so a plan made only by Build would
    // mean every junction vanished on reload and came back on the next Build.
    const std::vector<roadjunction::Plan> plans = planJunctions();
    for (std::size_t i = 0; i < m_live.size(); ++i)
        m_live[i]->rebuildMeshWith(plans[i]);
}

void RoadSet::rebuildSideObjects() {
    for (RoadSystem* r : m_live) r->rebuildSideObjects();
}

void RoadSet::refreshTextures(const std::string& projectDir) {
    // Every slot, dead ones included: a road that comes back through undo after
    // the project changed would otherwise show the old project's picker.
    for (const Slot& s : m_slots) s.road->refreshTextures(projectDir);
}

bool RoadSet::anyNeedsBuild() const {
    for (const RoadSystem* r : m_live)
        if (r->needsBuild) return true;
    return false;
}

void RoadSet::markNeedsBuild() {
    for (RoadSystem* r : m_live) r->needsBuild = true;
}

bool RoadSet::surfaceHeightAt(const glm::vec2& xz, float& outY, float maxY) const {
    bool  hit    = false;
    float best   = 0.0f;
    float bestD2 = 0.0f;
    for (const RoadSystem* r : m_live) {
        if (!r->enabled) continue;
        float y = 0.0f, d2 = 0.0f;
        if (!r->surfaceHeightAt(xz, r->surfaceHalf(), y, maxY, &d2)) continue;
        if (!hit || d2 < bestD2) { best = y; bestD2 = d2; hit = true; }
    }
    if (hit) outY = best;
    return hit;
}

namespace {
// A dual carriageway (or one half of one): its own clearance, not the set's.
bool ownClearance(const RoadSystem& r) { return r.median > 0.0f || r.oneway; }
} // namespace

std::vector<glm::vec2> RoadSet::centerlines() const {
    std::vector<glm::vec2> out;
    const float base = 0.5f * maxWidth();
    for (const RoadSystem* r : m_live) {
        const std::vector<glm::vec2>& cl = r->centerline();
        if (cl.size() < 2) continue;
        if (!out.empty()) out.push_back(kLineBreak);
        if (ownClearance(*r)) {
            const float pad = r->surfaceHalf() + r->bed - base;
            if (pad > 0.0f) out.push_back(lineWiden(pad));
        }
        out.insert(out.end(), cl.begin(), cl.end());
    }
    return out;
}

float RoadSet::maxWidth() const {
    float w = 0.0f;
    for (const RoadSystem* r : m_live)
        if (!ownClearance(*r)) w = glm::max(w, r->width);
    return w;
}

void RoadSet::save(nlohmann::json& j) const {
    nlohmann::json arr = nlohmann::json::array();
    for (const RoadSystem* r : m_live) {
        nlohmann::json one;
        r->save(one);
        arr.push_back(std::move(one));
    }
    j["roads"] = std::move(arr);
    // ...and the first road where a build that predates this class looks for the
    // only one it knows about. A scene made here still opens there, minus the
    // roads that version could not have held anyway.
    if (!m_live.empty()) m_live.front()->save(j["road"]);
}

RoadSystem& RoadSet::slotForLoad(int n) {
    // Reuse rather than recreate: a RoadSystem* handed to the undo history has to
    // stay valid, and a scene load is exactly when it is tempting to throw them
    // all away.
    if (n < static_cast<int>(m_slots.size())) {
        m_slots[n].alive = true;
        return *m_slots[n].road;
    }
    return emplace();
}

void RoadSet::load(const nlohmann::json& j) {
    int n = 0;
    if (j.contains("roads") && j["roads"].is_array()) {
        // The textures a new road starts with -- asphalt, its grain, the deck's
        // concrete, the setts -- held while the scene's roads are made. Each new
        // road loads them and its saved surface replaces them right after,
        // which let go of the last hold on them: the asset cache forgot them,
        // and the next road decoded the same 4K images again. 0.9 s a road; a
        // real place's six hundred streets took ten minutes to open.
        std::vector<std::shared_ptr<fitzel::Texture>> starting;
        for (const nlohmann::json& one : j["roads"]) {
            if (!one.is_object()) continue;
            const bool fresh = n >= static_cast<int>(m_slots.size());
            RoadSystem& road = slotForLoad(n++);
            if (fresh && starting.empty()) starting = road.heldTextures();
            road.load(one);
        }
    } else if (j.contains("road") && j["road"].is_object()) {
        // A scene from before roads could be plural: one road, as it was saved.
        slotForLoad(n++).load(j["road"]);
    }
    if (n == 0) { clear(); return; }
    // Whatever the scene did not fill goes dead -- its RoadSystem stays put for
    // the history's sake, but it is not in this scene.
    for (int i = n; i < static_cast<int>(m_slots.size()); ++i) m_slots[i].alive = false;
    for (int i = 0; i < n; ++i) {
        m_slots[i].alive = true;
        // A road saved before roads had names loads as the road it is.
        if (m_slots[i].road->name.empty())
            m_slots[i].road->name = "Road " + std::to_string(i + 1);
    }
    relist();
    m_sel = 0;
}

void RoadSet::clear() {
    for (int i = 0; i < static_cast<int>(m_slots.size()); ++i)
        m_slots[i].alive = (i == 0);
    if (m_slots.empty()) emplace();
    RoadSystem& first = *m_slots.front().road;
    first.clearPoints();
    first.bridges.clear();
    first.tunnels.clear();
    first.loops.clear();
    first.sideLines.clear();
    first.biomes.clear();
    first.decals.clear();
    first.closed     = false;
    first.name       = "Road";
    first.cityId     = 0;
    first.needsBuild = false;
    first.rebuildSideObjects();
    first.rebuildCity();
    first.rebuildDecals();
    m_junctions.clear();
    relist();
    m_sel = 0;
}
