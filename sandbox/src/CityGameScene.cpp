#include "CityGameScene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <nlohmann/json.hpp>

#include "Component.hpp"
#include "Profiler.hpp"
#include "RoadSet.hpp"
#include "RoadSystem.hpp"
#include "SaveData.hpp"

namespace citygame {

namespace {

// The cells: 250 m squares, four to a town's 500 m chunk (cityplan::buildingChunk),
// so a chunk taken over is exactly its four cells.
constexpr float kCell = 250.0f;
// The tag on a road that is one of the player's streets: cityId = kStreetTag - street id.
constexpr int kStreetTag = -1000;

std::uint32_t hashU(std::uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
float unit(std::uint32_t h) { return static_cast<float>(h & 0xffffffU) / 16777215.0f; }

float segDist(glm::vec2 p, glm::vec2 a, glm::vec2 b) {
    const glm::vec2 ab = b - a;
    const float l2 = glm::dot(ab, ab);
    const float t = l2 > 1e-9f ? glm::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + ab * t));
}

// Degrees about +Y that turn local -Z onto `front` (cityplan's convention).
float yawFacing(glm::vec2 front) { return glm::degrees(std::atan2(-front.x, -front.y)); }

// The rule a cell of town `town` is derived from: the town's own look, its
// buildings only -- no pavements, signs, lamps, stops or wires (the town's
// streets carry those) -- and no cap on how many.
cityplan::Rule cellRule(const cityplan::Rule& town, std::vector<cityplan::Lot> lots, bool withStreets) {
    cityplan::Rule r = town;
    auto data = std::make_shared<cityplan::RealData>();
    if (withStreets && town.real) data->streets = town.real->streets;   // the house numbers' streets
    data->lots = std::move(lots);
    data->rehash();
    r.real = std::move(data);
    r.grid.pattern = 2;
    r.laid.pattern = 2;
    r.enabled      = true;
    r.pavements    = false;
    r.signs        = false;
    r.trafficLights = false;
    r.trafficSigns = false;
    r.powerLines   = false;
    r.manholes     = false;
    r.lampEvery    = 0.0f;
    r.busStopEvery = 0.0f;
    r.binEvery     = 0.0f;
    r.adverts      = 0.0f;
    r.fill         = 1.0f;
    r.budget       = 1 << 20;
    r.traffic      = 0.0f;
    r.people       = 0.0f;
    r.lampPrefabs.clear();
    r.personPrefabs.clear();
    r.vehiclePrefabs.clear();
    return r;
}

} // namespace

Scene::Scene() {
    m_cells.async   = true;
    m_cells.workers = 6;
}
Scene::~Scene() = default;

// --- Starting and stopping ----------------------------------------------------------------

bool Scene::begin(CitySystem& towns, RoadSet& roads, std::vector<MaterialDef>& materials,
                  const std::string& game, const std::string& slot, std::string* why) {
    if (m_active) return true;
    // The towns as they stand -- all of them derived, every building's address
    // known -- are what is taken over.
    bool any = false;
    for (int i = 0; i < towns.count(); ++i) {
        if (!towns.towns[static_cast<std::size_t>(i)].enabled) continue;
        if (!towns.shown(i)) return false;
        any |= towns.towns[static_cast<std::size_t>(i)].built().pattern == 2;
    }
    if (!any) {
        if (why) *why = "Die Szene hat keinen echten Ort (Weltgenerator: Ein echter Ort).";
        return false;
    }
    std::vector<std::vector<cityplan::Placed>> placed;
    for (const CitySystem::Built& b : towns.built()) placed.push_back(b.town.placed);
    takeOver(city, towns.towns, placed, tuning);
    city.startYear = tuning.startYear;
    if (city.plots.empty()) {
        if (why) *why = "Kein Geb\xc3\xa4ude zum \xc3\x9c" "bernehmen.";
        return false;
    }
    m_towns = &towns;
    m_roads = &roads;
    m_game  = game;
    m_slot  = slot;
    m_taken.clear();
    m_pending.clear();
    m_cellIds.clear();
    m_dirtyCells.clear();
    m_cells.clear();
    m_cells.showAllChunks();
    m_cells.hold        = false;
    m_cells.range       = towns.range;
    m_cells.groundAt    = groundAt;
    m_cells.isWater     = isWater;
    m_cells.loadTexture = loadTexture;
    m_cells.roadLines   = [this] { return world.roads; };
    m_cells.protos      = cityplan::makeProtoCache();
    m_rebuiltRoads.clear();
    m_laidStreets = false;
    m_sitesKey    = 0;
    m_siteMeshes.clear();
    m_sitesDistrict.clear();

    // A road made and put away again, for its starting textures (see
    // m_roadTextures): the one decode now, while the town is taken over,
    // rather than one per street the player lays.
    {
        const int keep = roads.selected();
        const int idx  = roads.add("(city game)");
        m_roadTextures = roads.at(idx).heldTextures();
        roads.setAlive(roads.idAt(idx), false);
        roads.select(keep);
    }

    world = World{};
    world.groundAt = groundAt;
    world.isWater  = isWater;
    if (rails) world.rails = rails();
    refreshRoads();

    // The sites' timber, steel and concrete come from the town's civic palette.
    int main = 0;
    for (std::size_t i = 0; i < towns.towns.size(); ++i)
        if (towns.towns[i].name == city.name) main = static_cast<int>(i);
    m_civic      = cityplan::ensurePalettes(materials, towns.towns[static_cast<std::size_t>(main)]).civic;
    m_hasPalette = true;

    // The game so far.
    if (const std::optional<nlohmann::json> j = savedata::read(m_game, m_slot)) {
        if (load(city, *j, tuning)) {
            std::vector<int> ids;
            for (Street& s : city.streets) {
                const std::vector<int> laid = layRoadFor(s);
                ids.insert(ids.end(), laid.begin(), laid.end());
            }
            if (!ids.empty() && buildRoads) {
                buildRoads(ids);
                m_laidStreets = true;
            }
            refreshRoads();
            std::fprintf(stderr, "[Fitzel] city game: %s on %s, %zu plots, %zu streets\n", city.name.c_str(),
                         dateText(city.day, city.startYear).c_str(), city.plots.size(), city.streets.size());
        }
    } else {
        addNews(city, "Willkommen, B\xc3\xbcrgermeister von " + city.name + "!", 1);
        std::fprintf(stderr, "[Fitzel] city game: took over %s, %zu buildings, %d people\n", city.name.c_str(),
                     city.plots.size(), city.stats.residents);
    }
    int d, m, y;
    date(city.day, city.startYear, d, m, y);
    m_lastMonth    = m;
    m_lastRevision = -1;
    m_active       = true;
    index.sync(city, world);
    return true;
}

void Scene::end() {
    if (!m_active) return;
    save();
    teardown();
}

void Scene::teardown() {
    m_active = false;
    if (m_towns) {
        m_towns->showAllChunks();
    }
    // The player's streets leave the scene; the ones they were joined to are
    // re-lofted by main, with the terrain put back.
    if (m_roads) {
        std::vector<int> mine;
        for (int i = 0; i < m_roads->count(); ++i)
            if (m_roads->at(i).cityId <= kStreetTag) mine.push_back(m_roads->idAt(i));
        // There is always one road: a scene of nothing but the player's (not
        // a real place's) keeps it.
        if (static_cast<int>(mine.size()) >= m_roads->count()) mine.pop_back();
        for (int id : mine) m_roads->setAlive(id, false);
    }
    m_cells.clear();
    m_cellIds.clear();
    m_dirtyCells.clear();
    m_taken.clear();
    m_pending.clear();
    m_siteMeshes.clear();
    m_sitesDistrict.clear();
    m_roadTextures.clear();
    m_towns = nullptr;
    m_roads = nullptr;
}

bool Scene::save() {
    if (!m_active && city.plots.empty()) return false;
    nlohmann::json j;
    citygame::save(city, j);
    const bool ok = savedata::write(m_game, m_slot, j);
    if (!ok) std::fprintf(stderr, "[Fitzel] city game: could not save %s/%s\n", m_game.c_str(), m_slot.c_str());
    return ok;
}

void Scene::restart(std::vector<MaterialDef>& materials) {
    if (!m_active) return;
    CitySystem& towns = *m_towns;
    RoadSet&    roads = *m_roads;
    const std::string game = m_game, slot = m_slot;
    const bool laid = m_laidStreets;
    // Away with the save (an empty one does not load), the streets and the
    // cells: then as at the start.
    savedata::write(game, slot, nlohmann::json::object());
    teardown();
    begin(towns, roads, materials, game, slot);
    m_laidStreets = laid;   // the ground they graded is still main's to put back
}

// --- The cells ------------------------------------------------------------------------------

Scene::CellKey Scene::keyOf(const Plot& p) const {
    CellKey k;
    k.town  = std::max(p.town, 0);
    k.grown = p.real < 0 ? 1 : 0;
    k.cx    = static_cast<int>(std::floor(p.lot.pos.x / kCell));
    k.cz    = static_cast<int>(std::floor(p.lot.pos.y / kCell));
    return k;
}

void Scene::refreshCell(const CellKey& k) {
    if (!m_towns || k.town < 0 || k.town >= m_towns->count()) return;
    std::vector<cityplan::Lot> lots;
    for (const Plot& p : city.plots) {
        if (p.state != State::Built) continue;
        const CellKey pk = keyOf(p);
        if (pk.town == k.town && pk.grown == k.grown && pk.cx == k.cx && pk.cz == k.cz) lots.push_back(p.lot);
    }
    const auto it = m_cellIds.find(k);
    if (lots.empty() && it == m_cellIds.end()) return;
    cityplan::Rule r = cellRule(m_towns->towns[static_cast<std::size_t>(k.town)], std::move(lots), k.grown == 0);
    r.name = m_towns->towns[static_cast<std::size_t>(k.town)].name;
    if (it == m_cellIds.end()) {
        const int i = m_cells.add(std::move(r));
        m_cellIds[k] = m_cells.towns[static_cast<std::size_t>(i)].id;
        return;
    }
    for (int i = 0; i < m_cells.count(); ++i) {
        cityplan::Rule& old = m_cells.towns[static_cast<std::size_t>(i)];
        if (old.id != it->second) continue;
        r.id = old.id;
        old  = std::move(r);
        m_cells.markDirty(i);
        return;
    }
}

void Scene::takeChunk(int town, int chunk) {
    if (!m_taken.insert({town, chunk}).second) return;
    m_pending.insert({town, chunk});
    // Until all of its cells are derived, nothing that comes back is shown:
    // the chunk changes in one frame (see update).
    m_cells.hold = true;
    for (const Plot& p : city.plots)
        if (p.real >= 0 && p.town == town && cityplan::buildingChunk(p.lot.pos) == chunk)
            m_dirtyCells.insert(keyOf(p));
}

// --- The roads ---------------------------------------------------------------------------------

void Scene::refreshRoads() {
    if (!m_roads) return;
    world.roads.clear();
    double metres = 0.0;
    for (const RoadSystem* r : *m_roads) {
        if (!r->enabled || r->centerline().size() < 2) continue;
        world.roads.push_back({r->centerline(), r->surfaceHalf(), r->name, r->centerlineY()});
        // The town keeps its streets and the player's; the roads between the
        // places are the county's.
        if (r->cityId != 0) {
            const std::vector<glm::vec2>& cl = r->centerline();
            for (std::size_t k = 1; k < cl.size(); ++k) metres += glm::length(cl[k] - cl[k - 1]);
        }
    }
    ++world.roadsRevision;
    city.roadMetres = metres;
}

std::vector<int> Scene::layRoadFor(Street& s) {
    RoadSet& roads = *m_roads;
    std::vector<int> ids;
    const int keep = roads.selected();
    // Dressed like the town's own streets.
    const RoadSystem* look = nullptr;
    for (const RoadSystem* r : roads)
        if (r->cityId > 0) { look = r; break; }
    // Over water on a bridge, as a town's streets are (cityplan::streetRuns):
    // a control point on each bank and the span between them a deck. A
    // crossing too long for one breaks the street at the banks.
    cityplan::Street line;
    line.pts   = s.pts;
    line.width = s.width;
    const std::vector<cityplan::StreetRun> runs = cityplan::streetRuns(cityplan::Grid{}, line, isWater);
    for (const cityplan::StreetRun& run : runs) {
        if (run.pts.size() < 2) continue;
        const int idx = roads.add(s.name);
        RoadSystem& road = roads.at(idx);
        road.width     = s.width;
        road.edgeWidth = 0.0f;
        road.shoulder  = 2.0f;
        road.crown     = 2.5f;
        road.lines     = 0;
        road.dash      = 3.0f;
        road.setts     = 0.0f;
        road.grade     = 0.5f;
        road.bed       = 0.0f;
        RoadSystem::Shape sh;
        sh.points = run.pts;
        sh.lifts.assign(run.pts.size(), 0.0f);
        sh.banks.assign(run.pts.size(), 0.0f);
        for (const auto& [a, b] : run.bridges) sh.bridges.push_back({a, b});
        sh.label = s.name;
        road.setShape(sh);
        if (look) road.copyLookFrom(*look);
        road.cityId = kStreetTag - s.id;
        ids.push_back(roads.idAt(idx));
    }
    s.roadId = ids.empty() ? -1 : ids.front();
    roads.select(keep);
    return ids;
}

std::vector<int> Scene::inTheWay(const std::vector<glm::vec2>& pts) const {
    std::vector<int> out;
    if (pts.size() < 2) return out;
    const float half = 3.5f + 1.0f;
    for (std::size_t k = 1; k < pts.size(); ++k) {
        const float len = glm::length(pts[k] - pts[k - 1]);
        const int n = std::max(1, static_cast<int>(std::ceil(len / 4.0f)));
        for (int i = 0; i <= n; ++i) {
            const glm::vec2 q = glm::mix(pts[k - 1], pts[k], static_cast<float>(i) / static_cast<float>(n));
            index.plotsNear(q, half + 2.0f, [&](int id) {
                if (std::find(out.begin(), out.end(), id) != out.end()) return;
                const Plot* p = city.plot(id);
                if (!p || p->state == State::Gone) return;
                // A building by its walls, a plot by its ground.
                glm::vec2 c = p->c, u = p->u;
                float hu = p->hu, hv = p->hv;
                if (p->state == State::Built) {
                    c = p->lot.pos;
                    u = {-p->lot.front.y, p->lot.front.x};
                    hu = 0.5f * p->lot.width;
                    hv = 0.5f * p->lot.depth;
                }
                const glm::vec2 d = q - c, v(-u.y, u.x);
                if (std::fabs(glm::dot(d, u)) <= hu + half && std::fabs(glm::dot(d, v)) <= hv + half)
                    out.push_back(id);
            });
        }
    }
    return out;
}

int Scene::layStreet(const std::vector<glm::vec2>& pts, std::string* why) {
    if (!m_active || pts.size() < 2) return -1;
    double len = 0.0;
    for (std::size_t k = 1; k < pts.size(); ++k) len += glm::length(pts[k] - pts[k - 1]);
    if (len < 12.0) {
        if (why) *why = "Die Stra\xc3\x9f" "e ist zu kurz.";
        return -1;
    }
    const std::vector<int> way = inTheWay(pts);
    double cost = streetCost(pts, tuning);
    for (int id : way)
        if (const Plot* p = city.plot(id)) cost += demolishCost(*p, tuning);
    if (city.money < cost) {
        if (why) *why = "Nicht genug Geld.";
        return -1;
    }
    for (int id : way) demolish(id);
    // Pulled down plots of ours go back to zoned -- not under a road.
    for (int id : way) {
        const Plot* p = city.plot(id);
        if (p && p->real < 0 && p->state == State::Zoned) citygame::demolish(city, id, tuning);
    }
    const int sid = addStreet(city, pts, 7.0f, "", tuning);
    if (sid < 0) {
        if (why) *why = "Nicht genug Geld.";
        return -1;
    }
    Street& s = city.streets.back();
    const std::vector<int> ids = layRoadFor(s);
    if (buildRoads && !ids.empty()) buildRoads(ids);
    m_laidStreets = true;
    refreshRoads();
    index.sync(city, world);
    return sid;
}

bool Scene::demolish(int plotId) {
    const bool ok = citygame::demolish(city, plotId, tuning);
    if (ok) index.sync(city, world);
    return ok;
}

int Scene::zoneAt(glm::vec2 at, float radius, Zone z) {
    index.sync(city, world);
    const int n = zone(city, world, candidates(city, world, index, at, radius, z), z, tuning);
    if (n > 0) index.sync(city, world);
    return n;
}

// --- Every frame ---------------------------------------------------------------------------------

void Scene::update(double dt, std::vector<MaterialDef>& materials) {
    if (!m_active) return;
    advance(city, world, tuning, dt);

    // What changed: its cell is derived again; a map building that changed
    // takes its chunk over first.
    if (!city.changed.empty()) {
        std::vector<int> ch;
        ch.swap(city.changed);
        for (int id : ch) {
            const Plot* p = city.plot(id);
            if (!p) continue;
            if (p->real >= 0) takeChunk(p->town, cityplan::buildingChunk(p->lot.pos));
            m_dirtyCells.insert(keyOf(*p));
        }
        ++m_vegRevision;
    }
    for (const CellKey& k : m_dirtyCells) refreshCell(k);
    m_dirtyCells.clear();

    // A chunk taken over changes in one frame: its cells shown, the town's
    // chunk hidden.
    if (!m_pending.empty() && m_cells.settled()) m_cells.hold = false;
    {
        FZ_ZONE("city cells");
        m_cells.update(materials);
    }
    if (!m_pending.empty() && !m_cells.hold) {
        for (const auto& [town, chunk] : m_pending)
            m_towns->hideChunk(m_towns->towns[static_cast<std::size_t>(town)].id, chunk);
        m_pending.clear();
    }

    {
        FZ_ZONE("city sites");
        rebuildSites(materials);
    }
    if (city.revision != m_lastRevision) {
        m_lastRevision = city.revision;
        index.sync(city, world);
    }

    // Saved once a month, and when the game ends.
    int d, m, y;
    date(city.day, city.startYear, d, m, y);
    if (m != m_lastMonth) {
        m_lastMonth = m;
        save();
    }
}

float Scene::groundOf(const Plot& p) const {
    if (p.ground != 0.0f || !groundAt) return p.ground;
    return groundAt(p.c.x, p.c.y);
}

// --- Building sites ---------------------------------------------------------------------------

void Scene::rebuildSites(std::vector<MaterialDef>& materials) {
    (void)materials;
    // A site is drawn anew when it moves on a stage, not every day.
    std::uint64_t key = 1469598103934665603ULL;
    for (const Plot& p : city.plots) {
        if (p.state != State::Site) continue;
        key = (key ^ static_cast<std::uint64_t>(p.id)) * 1099511628211ULL;
        key = (key ^ static_cast<std::uint64_t>(p.progress * 24.0f)) * 1099511628211ULL;
    }
    if (key == m_sitesKey) return;
    m_sitesKey = key;
    m_siteMeshes.clear();
    m_sitesDistrict.clear();
    if (!m_hasPalette || !groundAt) return;
    const civic::Palette& P = m_civic;

    std::vector<city::Piece> pcs;
    std::vector<int>         chunks;
    for (const Plot& p : city.plots) {
        if (p.state != State::Site) continue;
        const cityplan::Lot& l = p.lot;
        const glm::vec2 front = l.front, side(-front.y, front.x);
        const float yaw = yawFacing(front);
        const std::uint32_t h = l.hash;
        // The ground: the footprint's highest point (its corners, edges and
        // middle), as the finished building will stand.
        float base = -1e30f;
        for (int a = -1; a <= 1; ++a)
            for (int b = -1; b <= 1; ++b) {
                const glm::vec2 q = l.pos + side * (a * 0.5f * l.width) + front * (b * 0.5f * l.depth);
                base = std::max(base, groundAt(q.x, q.y));
            }
        auto box = [&](glm::vec2 at, float y0, float y1, float hx, float hz, float yawDeg,
                       const fitzel::AssetId& mat) {
            city::Piece pc;
            pc.center   = glm::vec3(at.x, 0.5f * (y0 + y1), at.y);
            pc.half     = glm::vec3(hx, 0.5f * (y1 - y0), hz);
            pc.yaw      = yawDeg;
            pc.type     = EntityType::Box;
            pc.material = mat;
            pcs.push_back(pc);
        };
        // A point in the building's frame: x along the street, z away from it.
        auto at = [&](float x, float z) { return l.pos + side * x - front * z; };
        const float t = p.progress;
        const float W = l.width, D = l.depth;
        float H = 9.0f;
        switch (p.zone) {
            case Zone::Low:        H = 2.8f * std::max(p.level, 1) + 0.6f; break;
            case Zone::High:       H = 3.0f * std::max(l.floors, 3); break;
            case Zone::Commercial: H = 3.4f * std::max(l.floors, 2); break;
            default:               H = 8.5f; break;
        }
        const bool big = p.zone != Zone::Low;
        // The walls rise from the slab through the middle of the build.
        const float rise    = glm::clamp((t - 0.14f) / 0.66f, 0.0f, 1.0f);
        const float wallTop = base + 0.3f + H * rise;

        // The fence round the plot: red and white boards on posts, a gate at
        // the front.
        {
            const glm::vec2 pu = p.u, pv(-p.u.y, p.u.x);
            const glm::vec2 corner[4] = {p.c - pu * p.hu - pv * p.hv, p.c + pu * p.hu - pv * p.hv,
                                         p.c + pu * p.hu + pv * p.hv, p.c - pu * p.hu + pv * p.hv};
            for (int k = 0; k < 4; ++k) {
                const glm::vec2 a = corner[k], b = corner[(k + 1) % 4];
                const float len = glm::length(b - a);
                const glm::vec2 dir = (b - a) / std::max(len, 1e-3f);
                // The side nearest the road has the gate in its middle.
                const glm::vec2 mid = 0.5f * (a + b);
                const bool streetSide = glm::dot(mid - p.c, front) > 0.5f * std::min(p.hu, p.hv);
                const int posts = std::max(1, static_cast<int>(len / 3.2f));
                for (int i = 0; i < posts; ++i) {
                    const float s0 = len * i / posts, s1 = len * (i + 1) / posts;
                    const float sm = 0.5f * (s0 + s1);
                    if (streetSide && std::fabs(sm - 0.5f * len) < 3.0f) continue;   // the gate
                    const glm::vec2 q0 = a + dir * s0;
                    const glm::vec2 qm = a + dir * sm;
                    const float g0 = groundAt(q0.x, q0.y), gm = groundAt(qm.x, qm.y);
                    const float segYaw = glm::degrees(std::atan2(-dir.y, dir.x));
                    box(q0, g0, g0 + 1.15f, 0.04f, 0.04f, segYaw, P.steel);
                    box(qm, gm + 0.95f, gm + 1.1f, 0.5f * (s1 - s0), 0.02f, segYaw, i % 2 ? P.white : P.fireRed);
                    box(qm, gm + 0.5f, gm + 0.62f, 0.5f * (s1 - s0), 0.02f, segYaw, i % 2 ? P.fireRed : P.white);
                }
            }
        }
        // The site hut by the gate, and the stacks of material.
        {
            const glm::vec2 hut = p.c + p.u * (p.hu - 4.0f) + front * (p.hv - 2.2f);
            const float g = groundAt(hut.x, hut.y);
            box(hut, g, g + 2.6f, 3.0f, 1.2f, glm::degrees(std::atan2(-p.u.y, p.u.x)),
                (h & 1U) ? P.white : P.busYellow);
            const glm::vec2 pile = p.c - p.u * (p.hu - 2.5f) + front * (p.hv - 2.5f);
            const float gp = groundAt(pile.x, pile.y);
            box(pile, gp, gp + 0.15f, 0.6f, 0.5f, yaw, P.wood);
            box(pile, gp + 0.15f, gp + 1.05f, 0.55f, 0.45f, yaw, big ? P.concrete : P.brick);
        }
        if (t < 0.14f) {
            // The pit: earth heaped round a dug footprint, a digger in it.
            box(at(0.0f, 0.0f), base - 0.6f, base + 0.05f, 0.5f * W + 0.6f, 0.5f * D + 0.6f, yaw, P.earth);
            box(at(0.5f * W + 2.2f, 0.0f), base, base + 1.1f, 1.4f, 0.5f * D * 0.8f, yaw, P.earth);
            const glm::vec2 dig = at(-0.25f * W, 0.15f * D);
            box(dig, base + 0.1f, base + 1.0f, 1.3f, 2.0f, yaw + 30.0f, P.darkGrey);   // tracks
            box(dig, base + 1.0f, base + 2.6f, 1.2f, 1.3f, yaw + 30.0f, P.busYellow);  // cab
            box(at(-0.25f * W + 1.8f, 0.15f * D + 2.0f), base + 1.2f, base + 1.6f, 0.25f, 2.0f, yaw + 30.0f,
                P.busYellow);                                                          // the arm
        } else {
            // The slab, then the walls going up storey by storey.
            box(at(0.0f, 0.0f), base - 0.4f, base + 0.3f, 0.5f * W + 0.2f, 0.5f * D + 0.2f, yaw, P.concrete);
            const fitzel::AssetId wallMat = p.zone == Zone::Low ? P.brick : P.concrete;
            if (rise > 0.02f) {
                const float th = 0.18f;
                box(at(0.0f, -0.5f * D + th), base + 0.3f, wallTop, 0.5f * W, th, yaw, wallMat);
                box(at(0.0f, 0.5f * D - th), base + 0.3f, wallTop, 0.5f * W, th, yaw, wallMat);
                box(at(-0.5f * W + th, 0.0f), base + 0.3f, wallTop, th, 0.5f * D - 2.0f * th, yaw, wallMat);
                box(at(0.5f * W - th, 0.0f), base + 0.3f, wallTop, th, 0.5f * D - 2.0f * th, yaw, wallMat);
                // The floors as they are cast.
                const float storey = p.zone == Zone::Low ? 2.8f : 3.0f;
                for (float y = base + 0.3f + storey; y < wallTop - 0.2f; y += storey)
                    box(at(0.0f, 0.0f), y - 0.22f, y, 0.5f * W - 0.1f, 0.5f * D - 0.1f, yaw, P.concrete);
            }
            // The scaffold round it, a storey ahead of the walls.
            if (rise > 0.02f && t < 0.97f) {
                const float top = wallTop + 1.2f;
                const float gap = 0.9f;
                const float hx = 0.5f * W + gap, hz = 0.5f * D + gap;
                for (int sideK = 0; sideK < 4; ++sideK) {
                    const bool alongX = sideK < 2;
                    const float run = alongX ? 2.0f * hx : 2.0f * hz;
                    const int n = std::max(2, static_cast<int>(run / 2.6f));
                    for (int i = 0; i <= n; ++i) {
                        const float s = -0.5f * run + run * i / n;
                        const glm::vec2 q = alongX ? at(s, sideK == 0 ? -hz : hz) : at(sideK == 2 ? -hx : hx, s);
                        box(q, base, top, 0.035f, 0.035f, yaw, P.steel);
                    }
                    const glm::vec2 mid = alongX ? at(0.0f, sideK == 0 ? -hz : hz) : at(sideK == 2 ? -hx : hx, 0.0f);
                    for (float y = base + 2.0f; y < top; y += 2.0f)
                        box(mid, y - 0.05f, y, alongX ? 0.5f * run : 0.35f, alongX ? 0.35f : 0.5f * run, yaw, P.wood);
                }
            }
            // The roof's timber going on, last.
            if (p.zone == Zone::Low && t > 0.8f) {
                const float k = glm::clamp((t - 0.8f) / 0.17f, 0.0f, 1.0f);
                const int rafters = static_cast<int>(std::lround(k * 8.0f));
                for (int i = 0; i < rafters; ++i) {
                    const float x = -0.5f * W + W * (i + 0.5f) / 8.0f;
                    box(at(x, 0.0f), wallTop, wallTop + 2.2f, 0.06f, 0.5f * D, yaw, P.wood);
                }
            }
        }
        // A tower crane over the bigger ones.
        if (big && t > 0.06f && t < 0.96f) {
            const glm::vec2 foot = at(0.5f * W + 4.0f, -0.5f * D + 3.0f);
            const float g = groundAt(foot.x, foot.y);
            const float tower = H + 12.0f;
            box(foot, g, g + 1.0f, 2.0f, 2.0f, yaw, P.concrete);
            box(foot, g + 1.0f, g + tower, 0.8f, 0.8f, yaw, P.busYellow);
            const float slew = yaw + 360.0f * unit(hashU(h ^ 0xc4a9eU));
            const float r = glm::radians(slew), cs = std::cos(r), sn = std::sin(r);
            const glm::vec2 jibDir(cs, -sn);   // local +x after the yaw (cityplan's convention)
            const float jib = 26.0f + 8.0f * unit(hashU(h ^ 0x51bU));
            box(foot + jibDir * (0.5f * jib), g + tower, g + tower + 1.1f, 0.5f * jib, 0.55f, slew, P.busYellow);
            box(foot - jibDir * 5.0f, g + tower, g + tower + 0.9f, 5.0f, 0.5f, slew, P.busYellow);
            box(foot - jibDir * 8.5f, g + tower - 1.6f, g + tower, 1.2f, 1.0f, slew, P.concrete);
            box(foot + jibDir * 1.2f, g + tower - 2.2f, g + tower, 0.9f, 0.9f, slew, P.darkGlass);   // the cab
            box(foot, g + tower + 1.1f, g + tower + 5.0f, 0.4f, 0.4f, slew, P.busYellow);           // the peak
            // The hook, hanging over the building.
            const glm::vec2 hook = foot + jibDir * (0.6f * jib);
            box(hook, wallTop + 3.0f, g + tower, 0.03f, 0.03f, slew, P.darkGrey);
        }
        chunks.resize(pcs.size(), cityplan::buildingChunk(l.pos));
    }
    if (pcs.empty()) return;
    city::merge(pcs, chunks, m_sitesDistrict);
    m_siteMeshes.reserve(m_sitesDistrict.batches.size());
    for (city::Batch& b : m_sitesDistrict.batches) {
        m_siteMeshes.push_back(fitzel::Mesh::create(b.data));
        b.data = fitzel::MeshData{};
    }
}

// --- Drawing and the vegetation -----------------------------------------------------------------

void Scene::forEachDraw(const glm::vec3& eye,
                        const std::function<void(const fitzel::Mesh&, const fitzel::AssetId&, bool)>& draw) const {
    if (!m_active) return;
    m_cells.forEachDraw(eye, draw);
    const float r2 = m_cells.range * m_cells.range;
    const auto& batches = m_sitesDistrict.batches;
    for (std::size_t i = 0; i < batches.size() && i < m_siteMeshes.size(); ++i) {
        const glm::vec3 d = glm::max(glm::max(batches[i].lo - eye, eye - batches[i].hi), glm::vec3(0.0f));
        if (glm::dot(d, d) > r2) continue;
        draw(m_siteMeshes[i], batches[i].material, batches[i].castsShadow);
    }
}

std::vector<glm::vec3> Scene::clearings() const {
    std::vector<glm::vec3> out;
    for (const Plot& p : city.plots)
        if (p.real < 0 && p.state != State::Zoned)
            out.push_back({p.c.x, p.c.y, std::sqrt(p.hu * p.hu + p.hv * p.hv) + 2.0f});
    return out;
}

std::vector<cityplan::Bare> Scene::bare() const {
    std::vector<cityplan::Bare> out = m_cells.bareGround();
    for (const Plot& p : city.plots)
        if (p.state == State::Site) out.push_back({p.c, p.u, p.hu, p.hv});
    return out;
}

} // namespace citygame

// --- The component ---------------------------------------------------------------------------

const std::vector<Property>& CityGameComponent::properties() {
    static const std::vector<Property> props = [] {
        std::vector<Property> p;
        Property slot;
        slot.label = "Save slot";
        slot.key   = "slot";
        slot.kind  = PropKind::Text;
        slot.field = [](void* o) -> void* { return &static_cast<CityGameComponent*>(o)->slot; };
        p.push_back(std::move(slot));
        Property money;
        money.label = "Start money";
        money.key   = "startMoney";
        money.kind  = PropKind::Float;
        money.slider = false;
        money.min = 0.0f;
        money.max = 1.0e8f;
        money.speed = 10000.0f;
        money.fmt = "%.0f EUR";
        money.field = [](void* o) -> void* { return &static_cast<CityGameComponent*>(o)->startMoney; };
        p.push_back(std::move(money));
        Property year;
        year.label = "Start year";
        year.key   = "startYear";
        year.kind  = PropKind::Int;
        year.min = 1900.0f;
        year.max = 2200.0f;
        year.field = [](void* o) -> void* { return &static_cast<CityGameComponent*>(o)->startYear; };
        p.push_back(std::move(year));
        return p;
    }();
    return props;
}

namespace {
struct RegisterCityGame {
    RegisterCityGame() {
        components::registerType({"cityGame", "City game",
                                  [] { return std::unique_ptr<ComponentBase>(std::make_unique<CityGameComponent>()); }});
    }
} g_registerCityGame;
} // namespace
