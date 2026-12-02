#include "CitySystem.hpp"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <map>

#include <nlohmann/json.hpp>

#include <fitzel/world/Terrain.hpp>

#include "RoadSet.hpp"

int CitySystem::add(cityplan::Rule r) {
    r.id = m_nextId++;
    towns.push_back(std::move(r));
    sync();
    m_built.back().dirty = true;
    return count() - 1;
}

void CitySystem::erase(int i) {
    if (i < 0 || i >= count()) return;
    towns.erase(towns.begin() + i);
    m_built.erase(m_built.begin() + i);
}

void CitySystem::sync() {
    if (m_built.size() != towns.size()) {
        m_built.resize(towns.size());
        for (Built& b : m_built) b.dirty = true;
    }
}

void CitySystem::markDirty() {
    sync();
    for (Built& b : m_built) b.dirty = true;
}

void CitySystem::markDirty(int i) {
    sync();
    if (i >= 0 && i < count()) m_built[static_cast<std::size_t>(i)].dirty = true;
}

void CitySystem::update(std::vector<MaterialDef>& materials) {
    sync();
    if (async) { updateAsync(materials); return; }
    bool any = false;
    for (const Built& b : m_built) any |= b.dirty;
    if (!any) return;

    // The roads are asked once for every town that re-derives this frame.
    cityplan::Context ctx;
    ctx.groundAt = groundAt;
    ctx.isWater  = isWater;
    if (roadLines) ctx.roads = roadLines();
    ctx.modelBounds = modelBounds;

    for (std::size_t i = 0; i < towns.size(); ++i) {
        Built& b = m_built[i];
        if (!b.dirty) continue;
        b.dirty = false;
        b.town.clear();
        b.meshes.clear();
        if (!towns[i].enabled) continue;
        const auto t0 = std::chrono::steady_clock::now();
        const cityplan::Palettes pal = cityplan::ensurePalettes(materials, towns[i]);
        m_civic    = pal.civic;
        m_hasCivic = true;
        m_litWindows = pal.houseGlassLit;
        m_litWindows.insert(m_litWindows.end(), {pal.props.glowWhite, pal.props.glowWarm, pal.civic.neon});
        // Palettes may name textures by GUID (see civic::ensurePalette); load
        // the pixels the first time a material asks for them.
        if (loadTexture)
            for (MaterialDef& m : materials) {
                if (m.texId.valid() && !m.tex) m.tex = loadTexture(m.texId);
                if (m.normalTexId.valid() && !m.normalTex) m.normalTex = loadTexture(m.normalTexId);
            }
        b.town = cityplan::derive(towns[i], pal, ctx);
        // Upload and drop the CPU copy, as the roadside city does: a town's
        // vertices are tens of megabytes nothing reads again.
        b.meshes.reserve(b.town.district.batches.size());
        for (city::Batch& batch : b.town.district.batches) {
            b.meshes.push_back(fitzel::Mesh::create(batch.data));
            batch.data = fitzel::MeshData{};
        }
        b.ms = std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - t0).count();
        b.shown = true;
    }
    ++m_revision;
}

// --- Deriving off this thread ------------------------------------------------------

namespace {

// Where a town can reach: its plots and streets, or its grid. The roads a derive
// measures against are only ever the ones beside its lots and streets, so the
// rest of the scene's need not be copied to the worker.
bool townBox(const cityplan::Rule& r, glm::vec2& lo, glm::vec2& hi) {
    lo = glm::vec2(1e30f);
    hi = glm::vec2(-1e30f);
    const cityplan::Grid& g = r.built();
    if (g.pattern == 2) {
        if (!r.real) return false;
        for (const cityplan::Lot& l : r.real->lots) {
            lo = glm::min(lo, l.pos);
            hi = glm::max(hi, l.pos);
        }
        for (const cityplan::Street& s : r.real->streets)
            for (const glm::vec2& p : s.pts) {
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
        return lo.x <= hi.x;
    }
    const float reach = 0.75f * std::max(g.sizeX, g.sizeZ);
    lo = g.center - glm::vec2(reach);
    hi = g.center + glm::vec2(reach);
    return true;
}

} // namespace

CitySystem::~CitySystem() { stopWorkers(); }

void CitySystem::startWorkers() {
    if (!m_threads.empty()) return;
    m_quit = false;
    for (int k = 0; k < std::max(workers, 1); ++k)
        m_threads.emplace_back([this] {
            for (;;) {
                Job job;
                {
                    std::unique_lock<std::mutex> lock(m_jobMutex);
                    m_jobCv.wait(lock, [this] { return m_quit || !m_jobs.empty(); });
                    if (m_quit) return;
                    job = std::move(m_jobs.front());
                    m_jobs.pop_front();
                    ++m_running;
                }
                const auto t0 = std::chrono::steady_clock::now();
                Result r;
                r.townId = job.townId;
                r.token  = job.token;
                r.town   = cityplan::derive(job.rule, job.pal, job.ctx);
                r.ms     = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - t0).count();
                std::lock_guard<std::mutex> lock(m_jobMutex);
                m_results.push_back(std::move(r));
                --m_running;
            }
        });
}

void CitySystem::stopWorkers() {
    {
        std::lock_guard<std::mutex> lock(m_jobMutex);
        m_quit = true;
        m_jobs.clear();
    }
    m_jobCv.notify_all();
    for (std::thread& t : m_threads) t.join();
    m_threads.clear();
}

bool CitySystem::busy() const {
    for (const Built& b : m_built)
        if (b.dirty || b.inflight) return true;
    if (!m_waiting.empty()) return true;
    std::lock_guard<std::mutex> lock(m_jobMutex);
    return !m_jobs.empty() || m_running > 0 || !m_results.empty();
}

bool CitySystem::settled() const {
    for (const Built& b : m_built)
        if (b.dirty) return false;
    std::lock_guard<std::mutex> lock(m_jobMutex);
    return m_jobs.empty() && m_running == 0;
}

bool CitySystem::shown(int i) const {
    return i >= 0 && i < static_cast<int>(m_built.size()) && m_built[static_cast<std::size_t>(i)].shown;
}

void CitySystem::updateAsync(std::vector<MaterialDef>& materials) {
    startWorkers();
    // What came back: uploaded now (this is the GL thread) and its CPU copy let
    // go, then put in place -- or kept waiting while held.
    std::vector<Result> back;
    {
        std::lock_guard<std::mutex> lock(m_jobMutex);
        back.swap(m_results);
    }
    for (Result& r : back) {
        r.meshes.reserve(r.town.district.batches.size());
        for (city::Batch& batch : r.town.district.batches) {
            r.meshes.push_back(fitzel::Mesh::create(batch.data));
            batch.data = fitzel::MeshData{};
        }
        r.uploaded = true;
        m_waiting.push_back(std::move(r));
    }
    if (!hold && !m_waiting.empty()) {
        bool any = false;
        for (Result& r : m_waiting)
            for (std::size_t i = 0; i < towns.size() && i < m_built.size(); ++i) {
                if (towns[i].id != r.townId) continue;
                Built& b = m_built[i];
                // A result for a town that has since been reset (an undo, a
                // load) is stale: that town is dirty again and goes out anew.
                if (b.inflight == r.token) {
                    b.town     = std::move(r.town);
                    b.meshes   = std::move(r.meshes);
                    b.ms       = r.ms;
                    b.inflight = 0;
                    b.shown    = true;
                    any = true;
                }
                break;
            }
        m_waiting.clear();
        if (any) ++m_revision;
    }

    // What is dirty and not already out goes out -- at most one job per town:
    // the edits made while it is away wait for the next.
    bool anyDirty = false;
    for (const Built& b : m_built) anyDirty |= b.dirty && !b.inflight;
    if (!anyDirty) return;
    const std::vector<cityplan::RoadLine> lines = roadLines ? roadLines() : std::vector<cityplan::RoadLine>{};
    for (std::size_t i = 0; i < towns.size(); ++i) {
        Built& b = m_built[i];
        if (!b.dirty || b.inflight) continue;
        b.dirty = false;
        const cityplan::Rule& rule = towns[i];
        if (!rule.enabled) {
            b.town.clear();
            b.meshes.clear();
            b.shown = true;
            ++m_revision;
            continue;
        }
        Job job;
        job.townId = rule.id;
        job.token  = m_nextToken++;
        job.rule   = rule;
        job.pal    = cityplan::ensurePalettes(materials, rule);
        m_civic    = job.pal.civic;
        m_hasCivic = true;
        m_litWindows = job.pal.houseGlassLit;
        m_litWindows.insert(m_litWindows.end(), {job.pal.props.glowWhite, job.pal.props.glowWarm,
                                                 job.pal.civic.neon});
        if (loadTexture)
            for (MaterialDef& m : materials) {
                if (m.texId.valid() && !m.tex) m.tex = loadTexture(m.texId);
                if (m.normalTexId.valid() && !m.normalTex) m.normalTex = loadTexture(m.normalTexId);
            }
        job.ctx.groundAt = groundAt;
        job.ctx.isWater  = isWater;
        job.ctx.protos   = protos;
        glm::vec2 lo, hi;
        if (townBox(rule, lo, hi)) {
            constexpr float kReach = 150.0f;
            lo -= glm::vec2(kReach);
            hi += glm::vec2(kReach);
            for (const cityplan::RoadLine& l : lines) {
                glm::vec2 a(1e30f), z(-1e30f);
                for (const glm::vec2& p : l.pts) { a = glm::min(a, p); z = glm::max(z, p); }
                if (a.x <= hi.x && z.x >= lo.x && a.y <= hi.y && z.y >= lo.y) job.ctx.roads.push_back(l);
            }
        }
        if (modelBounds) {
            std::map<std::string, std::pair<glm::vec3, glm::vec3>> known;
            for (const cityplan::CivicSlot& slot : rule.civic) {
                glm::vec3 a, z;
                if (!slot.model.empty() && !known.count(slot.model) && modelBounds(slot.model, a, z))
                    known[slot.model] = {a, z};
            }
            job.ctx.modelBounds = [known](const std::string& m, glm::vec3& a, glm::vec3& z) {
                const auto it = known.find(m);
                if (it == known.end()) return false;
                a = it->second.first;
                z = it->second.second;
                return true;
            };
        }
        b.inflight = job.token;
        {
            std::lock_guard<std::mutex> lock(m_jobMutex);
            m_jobs.push_back(std::move(job));
        }
        m_jobCv.notify_one();
    }
}

void CitySystem::forEachDraw(const glm::vec3& eye,
                             const std::function<void(const fitzel::Mesh&, const fitzel::AssetId&,
                                                      bool castsShadow)>& draw) const {
    const float r2 = range * range;
    for (std::size_t t = 0; t < m_built.size() && t < towns.size(); ++t) {
        if (!towns[t].enabled) continue;
        const Built& b = m_built[t];
        const auto& batches = b.town.district.batches;
        for (std::size_t i = 0; i < batches.size() && i < b.meshes.size(); ++i) {
            // Nearest point of the chunk's box, so a big chunk is not dropped
            // because its centre happens to be far.
            const glm::vec3 d = glm::max(glm::max(batches[i].lo - eye, eye - batches[i].hi),
                                         glm::vec3(0.0f));
            if (glm::dot(d, d) > r2) continue;
            if (!m_hidden.empty() && m_hidden.count({towns[t].id, batches[i].chunk})) continue;
            draw(b.meshes[i], batches[i].material, batches[i].castsShadow);
        }
    }
}

void CitySystem::forEachCollider(const std::function<void(const city::Piece&)>& fn) const {
    for (std::size_t t = 0; t < m_built.size() && t < towns.size(); ++t) {
        if (!towns[t].enabled) continue;
        for (const city::Piece& pc : m_built[t].town.district.colliders) {
            if (!m_hidden.empty() &&
                m_hidden.count({towns[t].id, cityplan::buildingChunk({pc.center.x, pc.center.z})}))
                continue;
            fn(pc);
        }
    }
}

void CitySystem::forEachModel(
    const glm::vec3& eye, const std::function<void(const std::string&, const glm::mat4&)>& fn) const {
    const float r2 = range * range;
    for (std::size_t t = 0; t < m_built.size() && t < towns.size(); ++t) {
        if (!towns[t].enabled) continue;
        for (const cityplan::ModelPlacement& m : m_built[t].town.models) {
            const glm::vec3 d = glm::vec3(m.transform[3]) - eye;
            if (glm::dot(d, d) > r2) continue;
            if (!m_hidden.empty() &&
                m_hidden.count({towns[t].id, cityplan::buildingChunk({m.transform[3].x, m.transform[3].z})}))
                continue;
            fn(m.model, m.transform);
        }
    }
}

void CitySystem::forEachSignalLamp(
    double t, const std::function<void(const fitzel::AssetId&, float)>& fn) const {
    if (!m_hasCivic) return;
    civic::SignalLamps lit[2];
    civic::signalPhase(t, lit[0], lit[1]);
    for (int a = 0; a < 2; ++a) {
        fn(m_civic.signalRed[a],   lit[a].red   ? civic::kSignalGlow : 0.0f);
        fn(m_civic.signalAmber[a], lit[a].amber ? civic::kSignalGlow : 0.0f);
        fn(m_civic.signalGreen[a], lit[a].green ? civic::kSignalGlow : 0.0f);
    }
}

float CitySystem::kerbReach() const {
    float reach = 0.0f;
    for (const cityplan::Rule& r : towns) {
        if (!r.enabled || !r.pavements) continue;
        const cityplan::Grid& g = r.built();
        reach = std::max(reach, 0.5f * std::max(g.streetWidth, g.avenueWidth) + r.sidewalk + 0.5f);
    }
    return reach;
}

std::vector<cityplan::Bare> CitySystem::bareGround() const {
    std::vector<cityplan::Bare> out;
    for (std::size_t t = 0; t < m_built.size() && t < towns.size(); ++t)
        if (towns[t].enabled)
            out.insert(out.end(), m_built[t].town.bare.begin(), m_built[t].town.bare.end());
    return out;
}

std::vector<glm::vec3> CitySystem::clearings(int i) const {
    std::vector<glm::vec3> out;
    if (i < 0 || i >= static_cast<int>(m_built.size()) || i >= count()) return out;
    for (const cityplan::Placed& p : m_built[static_cast<std::size_t>(i)].town.placed)
        out.push_back({p.pos.x, p.pos.y, p.radius});
    return out;
}

std::vector<glm::vec3> CitySystem::clearings() const {
    std::vector<glm::vec3> out;
    for (std::size_t t = 0; t < m_built.size() && t < towns.size(); ++t) {
        if (!towns[t].enabled) continue;
        for (const cityplan::Placed& p : m_built[t].town.placed)
            out.push_back({p.pos.x, p.pos.y, p.radius});
        for (const cityplan::Placed& p : m_built[t].town.furniture)
            out.push_back({p.pos.x, p.pos.y, p.radius});
    }
    return out;
}

// --- Streets ---------------------------------------------------------------------

int CitySystem::streetCount(int townId, const RoadSet& roads) const {
    int n = 0;
    for (const RoadSystem* r : roads)
        if (r->cityId == townId) ++n;
    return n;
}

std::vector<int> CitySystem::removeStreets(int townId, RoadSet& roads,
                                           std::vector<int>* added) {
    std::vector<int> ids;
    for (int i = 0; i < roads.count(); ++i)
        if (roads.at(i).cityId == townId) ids.push_back(roads.idAt(i));
    if (ids.empty()) return ids;
    // There is always one road (see RoadSet): if the town's streets are all
    // there is, leave an empty one behind for the editor to draw into.
    if (roads.count() - static_cast<int>(ids.size()) < 1) {
        const int idx = roads.add();
        if (added) added->push_back(roads.idAt(idx));
    }
    for (int id : ids) roads.setAlive(id, false);
    retire(ids);
    return ids;
}

void CitySystem::retire(const std::vector<int>& roadIds) {
    if (roadIds.empty()) return;
    m_retired.insert(m_retired.end(), roadIds.begin(), roadIds.end());
    requestBuild();
}

bool CitySystem::releaseRetired(RoadSet& roads, fitzel::TerrainEditField& edit,
                                const std::function<float(std::int64_t)>& keep,
                                glm::vec2& outMin, glm::vec2& outMax) {
    bool any = false;
    std::vector<int> ids;
    ids.swap(m_retired);
    for (int id : ids) {
        if (roads.indexOfId(id) >= 0) continue;   // back in the scene: Build re-cuts it
        RoadSystem* r = roads.byId(id);
        glm::vec2 mn, mx;
        if (!r || !r->releaseCorridor(edit, keep, mn, mx)) continue;
        if (!any) { outMin = mn; outMax = mx; any = true; }
        else      { outMin = glm::min(outMin, mn); outMax = glm::max(outMax, mx); }
    }
    return any;
}

CitySystem::Laid CitySystem::layStreets(int i, RoadSet& roads) {
    Laid out;
    if (i < 0 || i >= count()) return out;
    // Laying is what makes the draft real: from here on the buildings follow it.
    cityplan::Rule& r = towns[static_cast<std::size_t>(i)];
    r.laid    = r.grid;
    r.hasLaid = true;
    const int keepSel = roads.selected();

    // New streets first, THEN the old ones out: removeStreets would otherwise
    // have to add an empty placeholder road whenever the town is all there is.
    std::vector<int> fresh;
    // The streets being replaced set the look of the new ones -- a surface the
    // author gave them ("Same look on all roads") survives a re-lay. Found by id
    // before anything is added, so the index cannot shift under it.
    int lookId = -1;
    for (int k = 0; k < roads.count() && lookId < 0; ++k)
        if (roads.at(k).cityId == r.id) lookId = roads.idAt(k);
    const cityplan::Layout L = cityplan::layout(r, r.laid);
    // A village's main street has its pavement on one side (see derive); the
    // other side, a verge, gets the edge line.
    float walkFrom[2], walkTo[2];
    cityplan::villageWalks(r, L, walkFrom, walkTo);
    const bool walkL = walkTo[0] > walkFrom[0], walkR = walkTo[1] > walkFrom[1];
    int avenueN = 0, streetN = 0;
    for (std::size_t si = 0; si < L.streets.size(); ++si) {
        const cityplan::Street& s = L.streets[si];
        const std::vector<cityplan::StreetRun> runs = cityplan::streetRuns(r.laid, s, isWater);
        if (runs.size() > 1) out.breaks += static_cast<int>(runs.size()) - 1;
        // The street's own name, the one its signs carry. A street broken by
        // wide water keeps it on both halves -- it is still the one street.
        const std::string base = s.name.empty()
            ? r.name + (s.avenue ? " Avenue " : " Street ") +
                  std::to_string(s.avenue ? ++avenueN : ++streetN)
            : s.name;
        for (std::size_t k = 0; k < runs.size(); ++k) {
            const cityplan::StreetRun& run = runs[k];
            const std::string& name = base;
            const int idx = roads.add(name);
            RoadSystem& road = roads.at(idx);
            road.width     = run.width;
            road.edgeWidth = 0.0f;
            road.shoulder  = 2.5f;
            // A street's roof profile, and the paint a German town puts on its
            // through roads: a dashed centre line, 3 m on and 6 off, down the
            // avenues and down a village's main street (the Ortsdurchfahrt) --
            // there with an edge line along the verge opposite its one
            // pavement. The side streets and the lanes are left bare.
            road.crown     = 2.5f;
            const bool main = L.organic && static_cast<int>(si) == L.main;
            road.lines     = s.avenue || main ? RoadSystem::kLineCentre : 0;
            // The road runs the way the street is drawn: its left is the
            // street's side 0.
            if (main && walkL != walkR)
                road.lines |= walkL ? RoadSystem::kLineRight : RoadSystem::kLineLeft;
            road.dash      = 3.0f;
            // A village's lanes are edged with two rows of setts; its main
            // street has a kerb or an edge line instead.
            road.setts     = L.organic && !main ? 0.24f : 0.0f;
            // The pavement lies on level ground at the road's own height; the
            // shoulder eases back to the terrain only behind it.
            road.bed       = towns[static_cast<std::size_t>(i)].pavements
                                 ? std::max(towns[static_cast<std::size_t>(i)].sidewalk, 0.0f) + 0.5f
                                 : 0.0f;
            if (s.cls >= 0) {
                // A real street (geoplan::RoadClass), painted as its class is in
                // Germany: through roads with a dashed centre line (6 on, 12 off
                // and edge lines between the places, 3 on, 6 off in them), the
                // side streets bare, living streets and pedestrian zones edged in
                // setts, service roads and tracks narrow and flat.
                const int c = s.cls;
                const bool through = c <= 4;            // motorway .. tertiary
                road.crown    = c <= 6 ? 2.5f : c <= 8 ? 1.5f : 0.8f;
                road.lines    = through ? (RoadSystem::kLineCentre | (s.rural || c <= 1 ? RoadSystem::kLineEdges : 0)) : 0;
                road.dash     = s.rural || c <= 1 ? 6.0f : 3.0f;
                road.setts    = (c == 7 || c == 8) ? 0.24f : 0.0f;
                road.shoulder = s.rural ? (c <= 4 ? 5.0f : 3.0f) : 2.0f;
                road.grade    = s.rural ? 0.65f : 0.5f;
                road.bed      = 0.0f;
                if (c == 0) {
                    // An Autobahn. The map draws each direction as a way of
                    // its own, in the direction it is driven -- one carriageway
                    // with its lanes from the left, the hard shoulder on the
                    // right and the cross-fall out to it -- or, where it does
                    // not, both of them about a median with its barrier. It
                    // meets the streets crossing it on the level all the same:
                    // the map's bridges over roads are not laid (GeoPlan).
                    road.kind      = RoadSystem::Kind::Motorway;
                    road.laneWidth = 3.75f;
                    road.lines     = RoadSystem::kLineCentre | RoadSystem::kLineEdges;
                    road.dash      = 6.0f;
                    road.crown     = 2.5f;
                    road.setts     = 0.0f;
                    road.bed       = 1.0f;
                    road.shoulder  = 4.0f;
                    if (run.width <= 14.0f) {
                        road.oneway = true;
                        road.lanes  = std::clamp(static_cast<int>(std::lround((run.width - 3.25f) / 3.75f)), 1, 4);
                    } else {
                        road.lanes      = run.width >= 28.0f ? 3 : 2;
                        road.median     = std::clamp(run.width - 2.0f * (road.lanes * 3.75f + 2.5f), 1.0f, 4.0f);
                        road.medianWall = true;
                    }
                }
            }
            RoadSystem::Shape sh;
            sh.points = run.pts;
            sh.lifts.assign(run.pts.size(), 0.0f);
            sh.banks.assign(run.pts.size(), 0.0f);
            for (const auto& [a, b] : run.bridges) sh.bridges.push_back({a, b});
            sh.label = name;
            road.setShape(sh);
            if (const RoadSystem* look = lookId >= 0 ? roads.byId(lookId) : nullptr)
                road.copyLookFrom(*look);
            fresh.push_back(roads.idAt(idx));
            out.bridges += static_cast<int>(run.bridges.size());
        }
        ++out.streets;
    }
    // Tag after laying, so the removal below does not take the new ones too.
    const std::vector<int> old = removeStreets(r.id, roads, &out.added);
    for (int id : fresh) {
        const int idx = roads.indexOfId(id);
        if (idx >= 0) roads.at(idx).cityId = r.id;
    }
    out.removed = old;
    out.added.insert(out.added.end(), fresh.begin(), fresh.end());
    roads.select(keepSel);
    markDirty(i);
    requestBuild();
    return out;
}

// --- Undo ------------------------------------------------------------------------

void CitySystem::restore(const Snapshot& s) {
    towns    = s.towns;
    m_nextId = s.nextId;
    m_built.clear();
    sync();
}

// --- Persistence -------------------------------------------------------------------

void CitySystem::save(nlohmann::json& j) const {
    nlohmann::json arr = nlohmann::json::array();
    for (const cityplan::Rule& r : towns) {
        nlohmann::json one;
        cityplan::save(one, r);
        arr.push_back(std::move(one));
    }
    j = {{"towns", std::move(arr)}, {"nextId", m_nextId}, {"range", range}};
}

void CitySystem::load(const nlohmann::json& j) {
    clear();
    if (j.contains("towns") && j["towns"].is_array())
        for (const nlohmann::json& one : j["towns"]) {
            if (!one.is_object()) continue;
            cityplan::Rule r;
            cityplan::load(one, r);
            towns.push_back(std::move(r));
        }
    m_nextId = j.value("nextId", 1);
    for (const cityplan::Rule& r : towns) m_nextId = std::max(m_nextId, r.id + 1);
    range = j.value("range", range);
    sync();
}

void CitySystem::clear() {
    towns.clear();
    m_built.clear();
    m_nextId = 1;
}
