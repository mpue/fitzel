#include "CityGame.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>

#include <nlohmann/json.hpp>

namespace citygame {

namespace {

std::uint32_t hashU(std::uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
float unit(std::uint32_t h) { return static_cast<float>(h & 0xffffffU) / 16777215.0f; }

std::uint32_t next(City& c) {
    std::uint32_t x = c.rng ? c.rng : 0x9e3779b9U;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    c.rng = x;
    return x;
}

// A rectangle in the plane: centre, unit axis of its first side, half-sizes
// along that axis and across it.
struct Box {
    glm::vec2 c{0.0f}, u{1.0f, 0.0f};
    float     hu = 0.0f, hv = 0.0f;
    void corners(glm::vec2 out[4]) const {
        const glm::vec2 v(-u.y, u.x);
        out[0] = c - u * hu - v * hv;
        out[1] = c + u * hu - v * hv;
        out[2] = c + u * hu + v * hv;
        out[3] = c - u * hu + v * hv;
    }
    bool contains(glm::vec2 p, float pad = 0.0f) const {
        const glm::vec2 d = p - c, v(-u.y, u.x);
        return std::fabs(glm::dot(d, u)) <= hu + pad && std::fabs(glm::dot(d, v)) <= hv + pad;
    }
    float radius() const { return std::sqrt(hu * hu + hv * hv); }
};

// Separating axes: two rectangles overlap unless one of their four side
// directions keeps them apart.
bool overlaps(const Box& a, const Box& b) {
    const glm::vec2 axes[4] = {a.u, {-a.u.y, a.u.x}, b.u, {-b.u.y, b.u.x}};
    glm::vec2 ca[4], cb[4];
    a.corners(ca);
    b.corners(cb);
    for (const glm::vec2& ax : axes) {
        float a0 = 1e30f, a1 = -1e30f, b0 = 1e30f, b1 = -1e30f;
        for (int k = 0; k < 4; ++k) {
            const float pa = glm::dot(ca[k], ax), pb = glm::dot(cb[k], ax);
            a0 = std::min(a0, pa); a1 = std::max(a1, pa);
            b0 = std::min(b0, pb); b1 = std::max(b1, pb);
        }
        if (a1 < b0 || b1 < a0) return false;
    }
    return true;
}

float segDist(glm::vec2 p, glm::vec2 a, glm::vec2 b) {
    const glm::vec2 ab = b - a;
    const float l2 = glm::dot(ab, ab);
    const float t = l2 > 1e-9f ? glm::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + ab * t));
}

// The building's footprint as a box.
Box footprint(const cityplan::Lot& l) {
    Box b;
    b.c  = l.pos;
    b.u  = glm::vec2(-l.front.y, l.front.x);
    b.hu = 0.5f * l.width;
    b.hv = 0.5f * l.depth;
    return b;
}
Box plotBox(const Plot& p) { return Box{p.c, p.u, p.hu, p.hv}; }

std::int64_t posKey(glm::vec2 p) {
    std::uint32_t x, z;
    std::memcpy(&x, &p.x, 4);
    std::memcpy(&z, &p.y, 4);
    return (static_cast<std::int64_t>(x) << 32) | z;
}

Zone zoneOfCivic(int k) {
    switch (static_cast<civic::Kind>(k)) {
        case civic::Kind::Industry:
        case civic::Kind::PowerPlant:
        case civic::Kind::Landfill:        return Zone::Industrial;
        case civic::Kind::Supermarket:
        case civic::Kind::DepartmentStore:
        case civic::Kind::Cinema:
        case civic::Kind::Hotel:
        case civic::Kind::PetrolStation:
        case civic::Kind::ParkingGarage:   return Zone::Commercial;
        default:                           return Zone::Service;
    }
}

Zone zoneOfLot(const cityplan::Lot& l) {
    if (l.civic >= 0) return zoneOfCivic(l.civic);
    switch (l.zone) {
        case cityplan::Zone::Houses:
        case cityplan::Zone::Rows:     return Zone::Low;
        case cityplan::Zone::Blocks:   return l.kind == cityplan::kShopBlock ? Zone::Commercial : Zone::High;
        case cityplan::Zone::Towers:   return Zone::Commercial;
        case cityplan::Zone::Industry: return Zone::Industrial;
        default:                       return Zone::Low;
    }
}

// Jobs at a public building, and what it costs a month to keep it open.
int serviceJobs(int k) {
    switch (static_cast<civic::Kind>(k)) {
        case civic::Kind::Church:       return 3;
        case civic::Kind::Police:       return 45;
        case civic::Kind::FireStation:  return 30;
        case civic::Kind::Hospital:     return 380;
        case civic::Kind::TownHall:     return 90;
        case civic::Kind::School:       return 70;
        case civic::Kind::Kindergarten: return 16;
        case civic::Kind::Library:      return 9;
        case civic::Kind::Museum:       return 12;
        case civic::Kind::Theatre:      return 35;
        case civic::Kind::Pool:         return 18;
        case civic::Kind::Station:      return 14;
        default:                        return 10;
    }
}
double serviceUpkeep(int k) {
    switch (static_cast<civic::Kind>(k)) {
        case civic::Kind::Church:       return 800.0;
        case civic::Kind::Police:       return 26000.0;
        case civic::Kind::FireStation:  return 21000.0;
        case civic::Kind::Hospital:     return 95000.0;
        case civic::Kind::TownHall:     return 30000.0;
        case civic::Kind::School:       return 36000.0;
        case civic::Kind::Kindergarten: return 11000.0;
        case civic::Kind::Library:      return 6000.0;
        case civic::Kind::Museum:       return 9000.0;
        case civic::Kind::Theatre:      return 18000.0;
        case civic::Kind::Pool:         return 15000.0;
        case civic::Kind::Station:      return 4000.0;
        default:                        return 3000.0;
    }
}

// How many people (housing) or jobs a lot holds, and how tall it is.
void capacityOf(Plot& p, const Tuning& t) {
    const cityplan::Lot& l = p.lot;
    const float area = std::max(l.width * l.depth, 20.0f);
    cityplan::RealHouse h;
    switch (p.zone) {
        case Zone::Low: {
            int storeys = 2;
            float a = area;
            if (cityplan::decodeRealHouse(l.kind, h)) { storeys = h.storeys; a = h.width * h.depth; }
            p.level = storeys;
            // The roof storey counts half: most houses have rooms up there.
            p.capacity = std::max(1, static_cast<int>(std::lround(a * (storeys + 0.5f) / t.floorAreaPerResident)));
            p.jobs = static_cast<int>(std::lround(p.capacity * t.mixedJobsHouse));
            break;
        }
        case Zone::High: {
            const int floors = l.floors > 0 ? l.floors : 4;
            p.level = floors;
            p.capacity = std::max(4, static_cast<int>(std::lround(area * floors / t.floorAreaPerResident)));
            p.jobs = static_cast<int>(std::lround(p.capacity * t.mixedJobsBlock));
            break;
        }
        case Zone::Commercial: {
            if (l.civic >= 0) {
                p.level = 1;
                // A shed of a supermarket fills a third of its plot, its car
                // park the rest.
                p.capacity = std::max(6, static_cast<int>(std::lround(area * 0.35f / t.floorAreaPerJobC)));
            } else {
                const int floors = l.floors > 0 ? l.floors : (l.zone == cityplan::Zone::Towers ? 12 : 3);
                p.level = floors;
                p.capacity = std::max(4, static_cast<int>(std::lround(area * floors / t.floorAreaPerJobC)));
            }
            break;
        }
        case Zone::Industrial: {
            p.level = 1;
            const float built = l.civic == static_cast<int>(civic::Kind::Industry) ? 0.45f : 0.3f;
            p.capacity = std::max(5, static_cast<int>(std::lround(area * built / t.floorAreaPerJobI)));
            if (l.civic == static_cast<int>(civic::Kind::PowerPlant)) p.capacity = 60;
            if (l.civic == static_cast<int>(civic::Kind::Landfill))   p.capacity = 25;
            break;
        }
        case Zone::Service:
            p.level = 1;
            p.capacity = serviceJobs(l.civic);
            break;
        default:
            p.capacity = 0;
            break;
    }
}

const char* const kMonths[12] = {"Januar", "Februar", "M\xc3\xa4rz", "April", "Mai", "Juni", "Juli",
                                  "August", "September", "Oktober", "November", "Dezember"};

bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
int  monthDays(int m, int y) {
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && leap(y) ? 29 : d[m - 1];
}

std::string euros(double v) {
    const long long n = std::llround(std::fabs(v));
    std::string digits = std::to_string(n), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += '.';
        out += digits[i];
    }
    return (v < 0 ? "-" : "+") + out + " \xe2\x82\xac";
}

// What the brush lays along a road for each zone: the plot's frontage and
// depth, and how much the ground may fall across it -- as a gradient and in
// metres. A house stands on a hillside on its plinth (the Black Forest is
// full of them); a block or a hall wants level ground.
struct Shape { float w, d, grade, drop; };
Shape shapeOf(Zone z) {
    switch (z) {
        case Zone::Low:        return {17.0f, 30.0f, 0.32f, 4.0f};
        case Zone::High:       return {32.0f, 30.0f, 0.18f, 2.5f};
        case Zone::Commercial: return {27.0f, 28.0f, 0.18f, 2.5f};
        case Zone::Industrial: return {46.0f, 44.0f, 0.10f, 2.0f};
        default:               return {20.0f, 20.0f, 0.2f, 2.0f};
    }
}
// From the carriageway's edge to the plot: the verge, or the pavement (a
// town's is up to three metres wide).
constexpr float kVerge = 3.5f;

// What stands on a fresh plot: the lot the town generator builds, worked out
// from the plot and a seed. `front` points from the plot to its road.
cityplan::Lot lotFor(Zone z, glm::vec2 frontEdge, glm::vec2 front, glm::vec2 along, float plotW,
                     float plotD, std::uint32_t seed) {
    cityplan::Lot l;
    l.front = front;
    l.block = -1;
    l.hash  = seed | 1U;
    const glm::vec2 in = -front;   // from the road into the plot
    switch (z) {
        case Zone::Low: {
            using housegen::Preset;
            static const Preset kTypes[6] = {Preset::Classic, Preset::TownVilla, Preset::Bungalow,
                                             Preset::CountryHouse, Preset::LargeFamily, Preset::Classic};
            const Preset pr = kTypes[hashU(seed ^ 0x11U) % 6U];
            const int storeys = pr == Preset::Bungalow ? 1 : pr == Preset::TownVilla ? 2
                              : 1 + static_cast<int>(hashU(seed ^ 0x12U) % 2U);
            const float w = 9.5f + 2.5f * unit(hashU(seed ^ 0x13U));
            const float d = 8.5f + 2.0f * unit(hashU(seed ^ 0x14U));
            const float setback = 5.5f + 2.0f * unit(hashU(seed ^ 0x15U));
            // Not all in a row: a little off the plot's middle, this way or that.
            const float off = (unit(hashU(seed ^ 0x16U)) - 0.5f) * std::max(plotW - w - 4.0f, 0.0f);
            l.zone  = cityplan::Zone::Houses;
            l.width = w;
            l.depth = d;
            l.pos   = frontEdge + in * (setback + 0.5f * d) + along * off;
            l.kind  = cityplan::realHouseKind(static_cast<int>(pr), storeys, w, d);
            break;
        }
        case Zone::High: {
            l.zone   = cityplan::Zone::Blocks;
            l.width  = plotW - 6.0f;
            l.depth  = 12.5f;
            l.floors = 4 + static_cast<int>(hashU(seed ^ 0x21U) % 3U);
            l.pos    = frontEdge + in * (5.0f + 0.5f * l.depth);
            break;
        }
        case Zone::Commercial: {
            l.zone   = cityplan::Zone::Blocks;
            l.kind   = cityplan::kShopBlock;
            l.width  = plotW - 5.0f;
            l.depth  = 15.0f;
            l.floors = 2 + static_cast<int>(hashU(seed ^ 0x31U) % 2U);
            l.pos    = frontEdge + in * (3.0f + 0.5f * l.depth);
            break;
        }
        case Zone::Industrial: {
            l.zone  = cityplan::Zone::Houses;
            l.civic = static_cast<int>(civic::Kind::Industry);
            l.width = plotW - 2.0f;
            l.depth = plotD - 2.0f;
            l.pos   = frontEdge + in * (0.5f * plotD);
            break;
        }
        default: break;
    }
    return l;
}

const char* const kStreetNames[] = {
    "Am M\xc3\xbchlbach", "Kandelweg", "Elzstra\xc3\x9f" "e", "Sonnenhalde", "Lindenweg", "Am Kastelberg",
    "Schwarzwaldstra\xc3\x9f" "e", "Talweg", "Bergstra\xc3\x9f" "e", "Am Wiesengrund", "Kirchweg",
    "Rosenstra\xc3\x9f" "e", "Hohe Stra\xc3\x9f" "e", "Am Bruckwald", "Schlossbergweg", "Tannenweg",
    "Gartenstra\xc3\x9f" "e", "Im Winkel", "Uhrmacherweg", "Orgelbauerstra\xc3\x9f" "e",
    "Am Bachrain", "Eichenweg", "Waldblick", "Hinter den G\xc3\xa4rten",
};

} // namespace

const char* zoneName(Zone z) {
    switch (z) {
        case Zone::Low:        return "Wohnen";
        case Zone::High:       return "Wohnen dicht";
        case Zone::Commercial: return "Gewerbe";
        case Zone::Industrial: return "Industrie";
        case Zone::Service:    return "\xc3\x96" "ffentlich";
        default:               return "-";
    }
}
const char* zoneShort(Zone z) {
    switch (z) {
        case Zone::Low:        return "W";
        case Zone::High:       return "W+";
        case Zone::Commercial: return "G";
        case Zone::Industrial: return "I";
        case Zone::Service:    return "D";
        default:               return "-";
    }
}
bool housing(Zone z) { return z == Zone::Low || z == Zone::High; }

Plot* City::plot(int id) {
    const auto it = m_index.find(id);
    return it == m_index.end() ? nullptr : &plots[static_cast<std::size_t>(it->second)];
}
const Plot* City::plot(int id) const {
    const auto it = m_index.find(id);
    return it == m_index.end() ? nullptr : &plots[static_cast<std::size_t>(it->second)];
}
int City::indexOf(int id) const {
    const auto it = m_index.find(id);
    return it == m_index.end() ? -1 : it->second;
}
void reindex(City& c) {
    c.m_index.clear();
    for (std::size_t i = 0; i < c.plots.size(); ++i) c.m_index[c.plots[i].id] = static_cast<int>(i);
}

void addNews(City& c, const std::string& text, int tone) {
    c.news.push_back({c.day, text, tone});
    if (c.news.size() > 60) c.news.erase(c.news.begin(), c.news.begin() + static_cast<std::ptrdiff_t>(c.news.size() - 60));
}

// --- Taking over ------------------------------------------------------------------------------

void takeOver(City& c, const std::vector<cityplan::Rule>& towns,
              const std::vector<std::vector<cityplan::Placed>>& placed, const Tuning& t) {
    c = City{};
    c.money = t.startMoney;
    c.startYear = t.startYear;
    std::vector<int> perTown(towns.size(), 0);
    for (std::size_t ti = 0; ti < towns.size(); ++ti) {
        const cityplan::Rule& r = towns[ti];
        if (!r.enabled || r.built().pattern != 2 || !r.real || ti >= placed.size()) continue;
        std::unordered_map<std::int64_t, const cityplan::Placed*> at;
        for (const cityplan::Placed& pl : placed[ti]) at[posKey(pl.pos)] = &pl;
        const std::vector<cityplan::Lot>& lots = r.real->lots;
        for (std::size_t k = 0; k < lots.size(); ++k) {
            const auto it = at.find(posKey(lots[k].pos));
            if (it == at.end()) continue;   // the town did not build it (road, water, slope)
            Plot p;
            p.id   = c.nextPlot++;
            p.lot  = lots[k];
            p.town = static_cast<int>(ti);
            p.real = static_cast<int>(k);
            p.zone = zoneOfLot(p.lot);
            p.state = State::Built;
            capacityOf(p, t);
            p.occupancy = housing(p.zone) ? 0.95f : 0.9f;
            const Box fp = footprint(p.lot);
            p.c  = fp.c;
            p.u  = fp.u;
            p.hu = fp.hu + 1.5f;
            p.hv = fp.hv + 1.5f;
            const cityplan::Placed& pl = *it->second;
            // Re-derived in a piece of its own later on (a chunk taken over),
            // it keeps the number the whole town gave it.
            p.lot.number = pl.number;
            if (!pl.street.empty())
                p.address = pl.number > 0 ? pl.street + " " + std::to_string(pl.number) : pl.street;
            c.plots.push_back(std::move(p));
            ++perTown[ti];
        }
    }
    int best = -1;
    for (std::size_t ti = 0; ti < towns.size(); ++ti)
        if (perTown[ti] > 0 && (best < 0 || perTown[ti] > perTown[static_cast<std::size_t>(best)]))
            best = static_cast<int>(ti);
    c.name = best >= 0 ? towns[static_cast<std::size_t>(best)].name : std::string("Neustadt");
    reindex(c);
    recount(c, t);
    ++c.revision;
}

// --- The day ------------------------------------------------------------------------------------

void date(int day, int year, int& d, int& m, int& y) {
    y = year;
    m = 1;
    d = std::max(day, 0) + 1;
    for (;;) {
        const int yd = leap(y) ? 366 : 365;
        if (d > yd) { d -= yd; ++y; continue; }
        break;
    }
    while (d > monthDays(m, y)) { d -= monthDays(m, y); ++m; }
}

std::string dateText(int day, int year) {
    int d, m, y;
    date(day, year, d, m, y);
    return std::to_string(d) + ". " + kMonths[m - 1] + " " + std::to_string(y);
}

void recount(City& c, const Tuning& t) {
    Stats s;
    double services = 0.0;
    for (const Plot& p : c.plots) {
        if (p.state == State::Zoned) { ++s.zoned; continue; }
        if (p.state == State::Site)  { ++s.sites; continue; }
        if (p.state != State::Built) continue;
        ++s.built;
        const int filled = static_cast<int>(std::lround(p.capacity * p.occupancy));
        switch (p.zone) {
            case Zone::Low:
            case Zone::High:       s.homes += p.capacity; s.residents += filled;
                                   s.capC += p.jobs;
                                   s.jobsC += static_cast<int>(std::lround(p.jobs * p.occupancy)); break;
            case Zone::Commercial: s.capC  += p.capacity; s.jobsC     += filled; break;
            case Zone::Industrial: s.capI  += p.capacity; s.jobsI     += filled; break;
            case Zone::Service:    s.capS  += p.capacity; s.jobsS     += filled;
                                   services += serviceUpkeep(p.lot.civic); break;
            default: break;
        }
    }
    s.workers   = static_cast<int>(std::lround(s.residents * t.workerShare));
    const int local = s.jobsC + s.jobsI + s.jobsS;
    s.employed  = std::min(s.workers, local);
    const int rest = s.workers - s.employed;
    s.commuters  = std::min(rest, static_cast<int>(std::lround(s.workers * t.regionShare)));
    s.unemployed = rest - s.commuters;
    c.stats = s;

    // --- Demand ---
    // Housing: people move here when there is work -- open jobs here, room in
    // the region's -- and stop when too many are without; a few in every hundred
    // are always between jobs, and a few homes always empty. A pretty valley
    // wants some people whatever the jobs (the base).
    const float workers  = static_cast<float>(std::max(s.workers, 1));
    const float open     = static_cast<float>((s.capC + s.capI + s.capS) - local);
    const float region   = std::max(0.0f, workers * t.regionShare - s.commuters);
    const float jobless  = std::max(0.0f, s.unemployed - 0.04f * workers);
    const float emptyHomes = std::max(0.0f, (s.homes - s.residents) - 0.03f * s.homes);
    auto tax = [](float rate) { return (rate - 9.0f) * 0.05f; };
    float r = 0.3f + glm::clamp((open + 0.25f * region - 1.5f * jobless) / std::max(150.0f, 0.1f * workers), -1.3f, 0.7f)
            - 0.35f * emptyHomes / std::max(80.0f, 0.05f * s.homes) - tax(c.taxR);
    // Shops follow the people: so many shop jobs per resident.
    const float needC = s.residents * t.retailPerResident;
    float cd = 0.05f + (needC - s.capC) / std::max(60.0f, 0.25f * needC) - tax(c.taxC);
    // Works: the region's trade, and the people here looking for work.
    const float needI = workers * t.industryPerWorker + 0.6f * s.unemployed;
    float id = 0.05f + (needI - s.capI) / std::max(60.0f, 0.3f * needI) - tax(c.taxI);
    c.demand.r = glm::clamp(r, -1.0f, 1.0f);
    c.demand.c = glm::clamp(cd, -1.0f, 1.0f);
    c.demand.i = glm::clamp(id, -1.0f, 1.0f);
    (void)services;
}

namespace {

double serviceUpkeepTotal(const City& c) {
    double sum = 0.0;
    for (const Plot& p : c.plots)
        if (p.state == State::Built && p.zone == Zone::Service) sum += serviceUpkeep(p.lot.civic);
    return sum;
}

float demandFor(const City& c, Zone z) {
    switch (z) {
        case Zone::Low:
        case Zone::High:       return c.demand.r;
        case Zone::Commercial: return c.demand.c;
        case Zone::Industrial: return c.demand.i;
        default:               return 0.0f;
    }
}

const char* buildingName(const Plot& p) {
    switch (p.zone) {
        case Zone::Low:        return p.level <= 1 ? "Bungalow" : "Wohnhaus";
        case Zone::High:       return "Wohnblock";
        case Zone::Commercial: return "Gesch\xc3\xa4" "ftshaus";
        case Zone::Industrial: return "Gewerbehalle";
        default:               return "Geb\xc3\xa4ude";
    }
}

} // namespace

void stepDay(City& c, const World& w, const Tuning& t) {
    (void)w;
    recount(c, t);
    const Stats& s = c.stats;

    // --- People moving in and out, jobs filling ---
    // Homes fill towards what the demand says (new ones over a few weeks), jobs
    // towards what the people can fill -- the town's own, and some from out of
    // town when it has none to spare.
    const bool labour = s.unemployed > 0 || s.commuters > 0;
    for (Plot& p : c.plots) {
        if (p.state != State::Built) continue;
        float target = 1.0f;
        if (housing(p.zone))
            target = glm::clamp(0.94f + 0.25f * c.demand.r, 0.55f, 1.0f);
        else if (p.zone != Zone::Service)
            target = labour ? 1.0f : 0.72f;
        const float rate = p.occupancy < target ? 0.1f : 0.03f;
        p.occupancy += (target - p.occupancy) * rate;
        p.occupancy = glm::clamp(p.occupancy, 0.0f, 1.0f);
    }

    // --- Sites ---
    int finishedHouses = 0;
    for (Plot& p : c.plots) {
        if (p.state != State::Site) continue;
        const float days = std::max(t.buildDays[static_cast<int>(p.zone)], 1.0f);
        p.progress += 1.0f / days;
        if (p.progress < 1.0f) continue;
        p.progress  = 1.0f;
        p.state     = State::Built;
        p.occupancy = 0.0f;
        p.since     = c.day;
        c.changed.push_back(p.id);
        ++c.revision;
        if (p.zone == Zone::Low) ++finishedHouses;
        else addNews(c, std::string("Fertig: ") + buildingName(p) +
                         (p.address.empty() ? std::string() : " " + p.address), 1);
    }
    // Houses are too many to tell one by one: the month's are told at its end.
    c.housesThisMonth += finishedHouses;

    // --- New sites where the demand is ---
    int sites = 0;
    for (const Plot& p : c.plots) sites += p.state == State::Site;
    for (int zi = static_cast<int>(Zone::Low); zi <= static_cast<int>(Zone::Industrial); ++zi) {
        const Zone z = static_cast<Zone>(zi);
        const float d = demandFor(c, z);
        c.startAcc[zi] += std::max(d, 0.0f) * t.startsPerDay[zi];
        while (c.startAcc[zi] >= 1.0f && sites < t.maxSites) {
            // The plots zoned longest ago first, give or take: of the oldest
            // few, any one.
            std::vector<int> pool;
            for (std::size_t i = 0; i < c.plots.size(); ++i)
                if (c.plots[i].state == State::Zoned && c.plots[i].zone == z) pool.push_back(static_cast<int>(i));
            if (pool.empty()) { c.startAcc[zi] = std::min(c.startAcc[zi], 1.0f); break; }
            std::sort(pool.begin(), pool.end(), [&](int a, int b) {
                const Plot& A = c.plots[static_cast<std::size_t>(a)];
                const Plot& B = c.plots[static_cast<std::size_t>(b)];
                return A.since != B.since ? A.since < B.since : A.id < B.id;
            });
            const int pick = pool[next(c) % static_cast<std::uint32_t>(std::min<std::size_t>(pool.size(), 6))];
            Plot& p = c.plots[static_cast<std::size_t>(pick)];
            p.state    = State::Site;
            p.progress = 0.0f;
            p.since    = c.day;
            c.changed.push_back(p.id);
            ++c.revision;
            ++sites;
            c.startAcc[zi] -= 1.0f;
        }
        if (d <= 0.0f) c.startAcc[zi] = 0.0f;
    }

    // --- Money: a day's share of the month ---
    recount(c, t);
    constexpr double kDaysPerMonth = 30.44;
    const double taxR = c.stats.residents * t.taxPerResident * (c.taxR / 9.0) / kDaysPerMonth;
    const double taxC = c.stats.jobsC * t.taxPerJobC * (c.taxC / 9.0) / kDaysPerMonth;
    const double taxI = c.stats.jobsI * t.taxPerJobI * (c.taxI / 9.0) / kDaysPerMonth;
    const double roads    = c.roadMetres * t.roadUpkeepPerMetre / kDaysPerMonth;
    const double services = serviceUpkeepTotal(c) / kDaysPerMonth;
    c.month.taxR += taxR;
    c.month.taxC += taxC;
    c.month.taxI += taxI;
    c.month.roads    += roads;
    c.month.services += services;
    c.money += taxR + taxC + taxI - roads - services;

    // --- The calendar ---
    int d0, m0, y0, d1, m1, y1;
    date(c.day, c.startYear, d0, m0, y0);
    ++c.day;
    date(c.day, c.startYear, d1, m1, y1);
    if (m1 != m0) {
        c.lastMonth = c.month;
        c.month = Books{};
        if (c.housesThisMonth > 0)
            addNews(c, std::string("Im ") + kMonths[m0 - 1] + " bezogen: " +
                       (c.housesThisMonth == 1 ? std::string("ein neues Wohnhaus")
                                               : std::to_string(c.housesThisMonth) + " neue Wohnh\xc3\xa4user"), 1);
        c.housesThisMonth = 0;
        addNews(c, std::string("Haushalt ") + kMonths[m0 - 1] + ": " + euros(c.lastMonth.net()),
                c.lastMonth.net() >= 0.0 ? 1 : -1);
        if (c.money < 0.0) addNews(c, "Die Stadtkasse ist leer!", -1);
        // What the town is short of, once a month.
        if (c.demand.c > 0.6f) addNews(c, c.name + " braucht L\xc3\xa4" "den und B\xc3\xbc" "ros");
        if (c.demand.i > 0.6f) addNews(c, "Arbeitspl\xc3\xa4tze fehlen: Industrie gesucht");
        if (c.demand.r > 0.6f) addNews(c, "Viele wollen nach " + c.name + " ziehen");
    }
}

int advance(City& c, const World& w, const Tuning& t, double seconds) {
    const int sp = glm::clamp(c.speed, 0, 3);
    if (sp == 0 || seconds <= 0.0) return 0;
    c.dayClock += seconds / std::max(t.secondsPerDay[sp], 0.01f);
    int n = 0;
    // A long frame (a load, a breakpoint) must not become a year.
    while (c.dayClock >= 1.0 && n < 8) {
        c.dayClock -= 1.0;
        stepDay(c, w, t);
        ++n;
    }
    if (c.dayClock > 1.0) c.dayClock = 0.0;
    return n;
}

// --- Index --------------------------------------------------------------------------------------

void Index::sync(const City& c, const World& w) {
    if (m_world != &w || m_roadsRev != w.roadsRevision) {
        m_world    = &w;
        m_roadsRev = w.roadsRevision;
        m_segs.clear();
        for (std::size_t r = 0; r < w.roads.size(); ++r) {
            const cityplan::RoadLine& L = w.roads[r];
            for (std::size_t k = 1; k < L.pts.size(); ++k) {
                const glm::vec2 a = L.pts[k - 1], b = L.pts[k];
                const glm::vec2 lo = glm::min(a, b) - glm::vec2(L.half);
                const glm::vec2 hi = glm::max(a, b) + glm::vec2(L.half);
                for (int x = static_cast<int>(std::floor(lo.x / kCell)); x <= static_cast<int>(std::floor(hi.x / kCell)); ++x)
                    for (int z = static_cast<int>(std::floor(lo.y / kCell)); z <= static_cast<int>(std::floor(hi.y / kCell)); ++z)
                        m_segs[key(x, z)].push_back({static_cast<int>(r), static_cast<int>(k)});
            }
        }
    }
    if (m_plotsRev != c.revision) {
        m_plotsRev = c.revision;
        m_plots.clear();
        for (const Plot& p : c.plots) {
            if (p.state == State::Gone) continue;
            const float rad = std::sqrt(p.hu * p.hu + p.hv * p.hv);
            const glm::vec2 lo = p.c - glm::vec2(rad), hi = p.c + glm::vec2(rad);
            for (int x = static_cast<int>(std::floor(lo.x / kCell)); x <= static_cast<int>(std::floor(hi.x / kCell)); ++x)
                for (int z = static_cast<int>(std::floor(lo.y / kCell)); z <= static_cast<int>(std::floor(hi.y / kCell)); ++z)
                    m_plots[key(x, z)].push_back(p.id);
        }
    }
}

void Index::roadsNear(glm::vec2 p, float reach, const std::function<void(int, int)>& fn) const {
    const int x0 = static_cast<int>(std::floor((p.x - reach) / kCell)), x1 = static_cast<int>(std::floor((p.x + reach) / kCell));
    const int z0 = static_cast<int>(std::floor((p.y - reach) / kCell)), z1 = static_cast<int>(std::floor((p.y + reach) / kCell));
    std::vector<std::pair<int, int>> seen;
    for (int x = x0; x <= x1; ++x)
        for (int z = z0; z <= z1; ++z) {
            const auto it = m_segs.find(key(x, z));
            if (it == m_segs.end()) continue;
            for (const auto& rs : it->second) {
                if (std::find(seen.begin(), seen.end(), rs) != seen.end()) continue;
                seen.push_back(rs);
                fn(rs.first, rs.second);
            }
        }
}

void Index::plotsNear(glm::vec2 p, float reach, const std::function<void(int)>& fn) const {
    const int x0 = static_cast<int>(std::floor((p.x - reach) / kCell)), x1 = static_cast<int>(std::floor((p.x + reach) / kCell));
    const int z0 = static_cast<int>(std::floor((p.y - reach) / kCell)), z1 = static_cast<int>(std::floor((p.y + reach) / kCell));
    std::vector<int> seen;
    for (int x = x0; x <= x1; ++x)
        for (int z = z0; z <= z1; ++z) {
            const auto it = m_plots.find(key(x, z));
            if (it == m_plots.end()) continue;
            for (int id : it->second) {
                if (std::find(seen.begin(), seen.end(), id) != seen.end()) continue;
                seen.push_back(id);
                fn(id);
            }
        }
}

float Index::roadClearance(const World& w, glm::vec2 p, float reach, int* road) const {
    float best = reach;
    roadsNear(p, reach + 16.0f, [&](int r, int k) {
        const cityplan::RoadLine& L = w.roads[static_cast<std::size_t>(r)];
        const float d = segDist(p, L.pts[static_cast<std::size_t>(k - 1)], L.pts[static_cast<std::size_t>(k)]) - L.half;
        if (d < best) {
            best = d;
            if (road) *road = r;
        }
    });
    return best;
}

// --- Zoning -------------------------------------------------------------------------------------

std::vector<Candidate> candidates(const City& c, const World& w, const Index& ix, glm::vec2 at,
                                  float radius, Zone z, CandidateStats* why) {
    std::vector<Candidate> out;
    CandidateStats none;
    CandidateStats& st = why ? *why : none;
    if (!housing(z) && z != Zone::Commercial && z != Zone::Industrial) return out;
    if (!w.groundAt) return out;
    const Shape sh = shapeOf(z);
    // The roads that pass near the brush.
    std::vector<int> near;
    ix.roadsNear(at, radius + sh.d + 12.0f, [&](int r, int) {
        if (std::find(near.begin(), near.end(), r) == near.end()) near.push_back(r);
    });
    std::sort(near.begin(), near.end());
    auto railNear = [&](glm::vec2 p, float clear) {
        for (const std::vector<glm::vec2>& line : w.rails)
            for (std::size_t k = 1; k < line.size(); ++k)
                if (segDist(p, line[k - 1], line[k]) < clear) return true;
        return false;
    };
    // What a plot must stay off: the plots there are (a map building's footprint
    // with a margin -- its garden -- the game's whole plot).
    auto blocked = [&](const Box& b) {
        bool hit = false;
        ix.plotsNear(b.c, b.radius() + 4.0f, [&](int id) {
            if (hit) return;
            const Plot* p = c.plot(id);
            if (!p || p->state == State::Gone) return;
            Box o = plotBox(*p);
            if (p->real >= 0) {
                o = footprint(p->lot);
                o.hu += 3.0f;
                o.hv += 3.0f;
            }
            if (overlaps(b, o)) hit = true;
        });
        if (hit) return true;
        for (const Candidate& k : out)
            if (overlaps(b, Box{k.c, k.u, k.hu, k.hv})) return true;
        return false;
    };

    for (int ri : near) {
        const cityplan::RoadLine& L = w.roads[static_cast<std::size_t>(ri)];
        // No drives onto a through road this wide, nor on anything that is not
        // a road one could front.
        if (L.half > 6.5f || L.half < 1.5f || L.pts.size() < 2) continue;
        std::vector<float> s(L.pts.size(), 0.0f);
        for (std::size_t k = 1; k < L.pts.size(); ++k) s[k] = s[k - 1] + glm::length(L.pts[k] - L.pts[k - 1]);
        const float total = s.back();
        if (total < sh.w) continue;
        auto pointAt = [&](float d, glm::vec2& p, glm::vec2& tan, float& y) {
            d = glm::clamp(d, 0.0f, total);
            std::size_t k = 1;
            while (k + 1 < s.size() && s[k] < d) ++k;
            const float seg = std::max(s[k] - s[k - 1], 1e-4f);
            const float f = glm::clamp((d - s[k - 1]) / seg, 0.0f, 1.0f);
            p   = glm::mix(L.pts[k - 1], L.pts[k], f);
            tan = glm::normalize(L.pts[k] - L.pts[k - 1]);
            y = L.y.size() == L.pts.size() ? glm::mix(L.y[k - 1], L.y[k], f) : w.groundAt(p.x, p.y);
        };
        // The stretch of this road within reach of the brush.
        float sLo = 1e30f, sHi = -1e30f;
        for (std::size_t k = 1; k < L.pts.size(); ++k) {
            if (segDist(at, L.pts[k - 1], L.pts[k]) > radius + sh.d) continue;
            sLo = std::min(sLo, s[k - 1]);
            sHi = std::max(sHi, s[k]);
        }
        if (sLo > sHi) continue;
        const int k0 = std::max(0, static_cast<int>(std::floor(sLo / sh.w)) - 1);
        const int k1 = static_cast<int>(std::ceil(sHi / sh.w)) + 1;
        for (int side = 0; side < 2; ++side)
            for (int k = k0; k <= k1; ++k) {
                const float d = (static_cast<float>(k) + 0.5f) * sh.w;
                if (d - 0.5f * sh.w < 0.0f || d + 0.5f * sh.w > total) continue;
                glm::vec2 p, t;
                float roadY;
                pointAt(d, p, t, roadY);
                // Bends: the plot's front would not lie along the road.
                glm::vec2 pa, ta, pb, tb;
                float ya, yb;
                pointAt(d - 0.5f * sh.w, pa, ta, ya);
                pointAt(d + 0.5f * sh.w, pb, tb, yb);
                if (glm::length(p - at) > radius + sh.d + 12.0f) continue;
                ++st.tried;
                if (glm::dot(ta, t) < 0.85f || glm::dot(tb, t) < 0.85f) { ++st.bend; continue; }
                const glm::vec2 left(-t.y, t.x);
                const glm::vec2 n = side == 0 ? left : -left;   // from the road into the plot
                const glm::vec2 frontEdge = p + n * (L.half + kVerge);
                Box b;
                b.c  = frontEdge + n * (0.5f * sh.d);
                b.u  = t;
                b.hu = 0.5f * sh.w - 0.4f;
                b.hv = 0.5f * sh.d;
                if (glm::length(b.c - at) > radius + 0.5f * sh.w) { --st.tried; continue; }
                // Off every road: every corner and the middle of the back.
                glm::vec2 cs[4];
                b.corners(cs);
                bool bad = false;
                for (const glm::vec2& q : cs)
                    if (ix.roadClearance(w, q, 4.0f) < 1.0f) { bad = true; break; }
                if (bad || ix.roadClearance(w, b.c, 4.0f) < 1.0f ||
                    ix.roadClearance(w, b.c + n * (0.5f * sh.d), 4.0f) < 1.0f) { ++st.road; continue; }
                // Off the water and the rails.
                if (w.isWater) {
                    for (const glm::vec2& q : cs)
                        if (w.isWater(q.x, q.y)) { bad = true; break; }
                    if (bad || w.isWater(b.c.x, b.c.y)) { ++st.water; continue; }
                }
                if (railNear(b.c, b.radius() + 6.0f)) {
                    // The box itself (not just its middle) kept 6 m off a track.
                    bool close = false;
                    for (const glm::vec2& q : cs) close |= railNear(q, 6.0f);
                    if (close || railNear(b.c, 6.0f)) { ++st.rail; continue; }
                }
                // Not on a hillside, nor where the road runs high on a bridge
                // or deep in a cutting.
                float gLo = 1e30f, gHi = -1e30f;
                for (const glm::vec2& q : cs) {
                    const float g = w.groundAt(q.x, q.y);
                    gLo = std::min(gLo, g);
                    gHi = std::max(gHi, g);
                }
                const float gMid = w.groundAt(b.c.x, b.c.y);
                gLo = std::min(gLo, gMid);
                gHi = std::max(gHi, gMid);
                if ((gHi - gLo) / (2.0f * b.radius()) > sh.grade || gHi - gLo > sh.drop) { ++st.slope; continue; }
                if (std::fabs(roadY - w.groundAt(frontEdge.x, frontEdge.y)) > 2.5f) { ++st.height; continue; }
                if (blocked(b)) { ++st.taken; continue; }

                Candidate cand;
                const std::uint32_t seed = hashU(static_cast<std::uint32_t>(std::lround(b.c.x * 2.0f)) * 73856093U ^
                                                 static_cast<std::uint32_t>(std::lround(b.c.y * 2.0f)) * 19349663U ^
                                                 static_cast<std::uint32_t>(z) * 83492791U);
                cand.lot    = lotFor(z, frontEdge, -n, t, sh.w, sh.d, seed);
                cand.c      = b.c;
                cand.u      = b.u;
                cand.hu     = b.hu;
                cand.hv     = b.hv;
                cand.ground = gMid;
                cand.road   = ri;
                out.push_back(cand);
            }
    }
    return out;
}

int zone(City& c, const World& w, const std::vector<Candidate>& cands, Zone z, const Tuning& t) {
    if (cands.empty()) return 0;
    int added = 0;
    for (const Candidate& k : cands) {
        Plot p;
        p.id    = c.nextPlot++;
        p.lot   = k.lot;
        p.c     = k.c;
        p.u     = k.u;
        p.hu    = k.hu;
        p.hv    = k.hv;
        p.zone  = z;
        p.state = State::Zoned;
        p.ground = k.ground;
        p.since = c.day;
        // The look of the nearest town's buildings.
        float best = 1e30f;
        for (const Plot& o : c.plots) {
            if (o.real < 0) continue;
            const glm::vec2 d = o.c - p.c;
            const float d2 = glm::dot(d, d);
            if (d2 < best) { best = d2; p.town = o.town; }
        }
        capacityOf(p, t);
        // Its address: the road it fronts, numbered up the road the German
        // way -- odd on the left, even on the right -- by how far along it is.
        if (k.road >= 0 && k.road < static_cast<int>(w.roads.size())) {
            const cityplan::RoadLine& L = w.roads[static_cast<std::size_t>(k.road)];
            if (!L.name.empty()) {
                float s = 0.0f, bestD = 1e30f, at = 0.0f;
                bool left = true;
                for (std::size_t i = 1; i < L.pts.size(); ++i) {
                    const glm::vec2 a = L.pts[i - 1], dir = L.pts[i] - a;
                    const float len = glm::length(dir);
                    const float d = segDist(p.c, a, L.pts[i]);
                    if (len > 1e-4f && d < bestD) {
                        bestD = d;
                        at    = s + glm::dot(p.c - a, dir / len);
                        left  = dir.x * (p.c.y - a.y) - dir.y * (p.c.x - a.x) > 0.0f;
                    }
                    s += len;
                }
                const int n = 2 * static_cast<int>(std::max(at, 0.0f) / 16.0f) + (left ? 1 : 2);
                p.address = L.name + " " + std::to_string(n);
            }
        }
        c.plots.push_back(std::move(p));
        ++added;
    }
    reindex(c);
    ++c.revision;
    recount(c, t);
    return added;
}

int unzone(City& c, glm::vec2 at, float radius) {
    const std::size_t before = c.plots.size();
    c.plots.erase(std::remove_if(c.plots.begin(), c.plots.end(), [&](const Plot& p) {
        return p.state == State::Zoned && p.real < 0 && glm::length(p.c - at) <= radius;
    }), c.plots.end());
    const int n = static_cast<int>(before - c.plots.size());
    if (n > 0) {
        reindex(c);
        ++c.revision;
    }
    return n;
}

int plotAt(const City& c, const Index& ix, glm::vec2 p) {
    int hit = -1;
    float bestArea = 1e30f;
    ix.plotsNear(p, 2.0f, [&](int id) {
        const Plot* pl = c.plot(id);
        if (!pl || pl->state == State::Gone) return;
        // A building by its walls; an empty plot (or a site) by its ground.
        const Box b = pl->state == State::Built ? footprint(pl->lot) : plotBox(*pl);
        if (!b.contains(p, 0.5f)) return;
        const float area = b.hu * b.hv;
        if (area < bestArea) { bestArea = area; hit = id; }
    });
    return hit;
}

double demolishCost(const Plot& p, const Tuning& t) {
    if (p.state == State::Zoned) return 0.0;
    switch (p.zone) {
        case Zone::Low:        return t.demolishHouse;
        case Zone::High:
        case Zone::Commercial: return t.demolishBlock;
        default:               return t.demolishHall;
    }
}

bool demolish(City& c, int plotId, const Tuning& t) {
    Plot* p = c.plot(plotId);
    if (!p || p->state == State::Gone) return false;
    if (p->state == State::Zoned) {
        c.plots.erase(c.plots.begin() + c.indexOf(plotId));
        reindex(c);
        ++c.revision;
        return true;
    }
    const double cost = demolishCost(*p, t);
    if (c.money < cost) return false;
    c.money -= cost;
    c.month.works += cost;
    c.changed.push_back(p->id);
    if (p->real >= 0) {
        // The map's building: gone for good, its ground free to zone.
        p->state = State::Gone;
        p->occupancy = 0.0f;
    } else {
        // One of ours: the plot stays zoned and may be built on again.
        p->state     = State::Zoned;
        p->progress  = 0.0f;
        p->occupancy = 0.0f;
        p->since     = c.day;
    }
    ++c.revision;
    recount(c, t);
    return true;
}

// --- Streets -------------------------------------------------------------------------------------

double streetCost(const std::vector<glm::vec2>& pts, const Tuning& t) {
    double len = 0.0;
    for (std::size_t k = 1; k < pts.size(); ++k) len += glm::length(pts[k] - pts[k - 1]);
    return len * t.streetCostPerMetre;
}

int addStreet(City& c, const std::vector<glm::vec2>& pts, float width, const std::string& name,
              const Tuning& t) {
    if (pts.size() < 2) return -1;
    const double cost = streetCost(pts, t);
    if (c.money < cost) return -1;
    c.money -= cost;
    c.month.works += cost;
    Street s;
    s.id    = c.nextStreet++;
    s.pts   = pts;
    s.width = width;
    s.name  = name;
    if (s.name.empty()) {
        constexpr int n = static_cast<int>(sizeof(kStreetNames) / sizeof(kStreetNames[0]));
        // A name no street of the player's has yet.
        for (int tries = 0; tries < 2 * n && s.name.empty(); ++tries) {
            const char* cand = kStreetNames[next(c) % static_cast<std::uint32_t>(n)];
            bool used = false;
            for (const Street& o : c.streets) used |= o.name == cand;
            if (!used) s.name = cand;
        }
        if (s.name.empty()) s.name = "Neue Stra\xc3\x9f" "e " + std::to_string(s.id);
    }
    c.streets.push_back(s);
    addNews(c, "Neue Stra\xc3\x9f" "e: " + s.name);
    return s.id;
}

// --- Saving ---------------------------------------------------------------------------------------

namespace {

nlohmann::json books(const Books& b) {
    return {b.taxR, b.taxC, b.taxI, b.roads, b.services, b.works};
}
Books books(const nlohmann::json& j) {
    Books b;
    if (j.is_array() && j.size() == 6) {
        b.taxR = j[0]; b.taxC = j[1]; b.taxI = j[2];
        b.roads = j[3]; b.services = j[4]; b.works = j[5];
    }
    return b;
}
nlohmann::json v2(glm::vec2 v) { return {v.x, v.y}; }
glm::vec2 v2(const nlohmann::json& j) {
    return j.is_array() && j.size() == 2 ? glm::vec2(j[0].get<float>(), j[1].get<float>()) : glm::vec2(0.0f);
}

} // namespace

void save(const City& c, nlohmann::json& j) {
    j = nlohmann::json::object();
    j["version"]   = 1;
    j["name"]      = c.name;
    j["day"]       = c.day;
    j["startYear"] = c.startYear;
    j["dayClock"]  = c.dayClock;
    j["speed"]     = c.speed;
    j["money"]     = c.money;
    j["tax"]       = {c.taxR, c.taxC, c.taxI};
    j["rng"]       = c.rng;
    j["nextPlot"]  = c.nextPlot;
    j["nextStreet"] = c.nextStreet;
    j["housesThisMonth"] = c.housesThisMonth;
    j["month"]     = books(c.month);
    j["lastMonth"] = books(c.lastMonth);
    nlohmann::json acc = nlohmann::json::array();
    for (float a : c.startAcc) acc.push_back(a);
    j["startAcc"] = acc;
    nlohmann::json news = nlohmann::json::array();
    for (const News& n : c.news) news.push_back({n.day, n.text, n.tone});
    j["news"] = news;
    nlohmann::json streets = nlohmann::json::array();
    for (const Street& s : c.streets) {
        nlohmann::json pts = nlohmann::json::array();
        for (const glm::vec2& p : s.pts) pts.push_back(v2(p));
        streets.push_back({{"id", s.id}, {"pts", pts}, {"width", s.width}, {"name", s.name}});
    }
    j["streets"] = streets;
    nlohmann::json real = nlohmann::json::array(), mine = nlohmann::json::array();
    for (const Plot& p : c.plots) {
        if (p.real >= 0) {
            // A map building as it stands now: only what the take-over does
            // not know.
            real.push_back({p.town, p.real, static_cast<int>(p.state), p.occupancy});
            continue;
        }
        const cityplan::Lot& l = p.lot;
        mine.push_back({{"id", p.id},
                        {"lot", {v2(l.pos), v2(l.front), l.width, l.depth, static_cast<int>(l.zone), l.kind,
                                 l.civic, l.floors, l.hash}},
                        {"box", {v2(p.c), v2(p.u), p.hu, p.hv}},
                        {"zone", static_cast<int>(p.zone)}, {"state", static_cast<int>(p.state)},
                        {"progress", p.progress}, {"occupancy", p.occupancy}, {"town", p.town},
                        {"address", p.address}, {"ground", p.ground}, {"since", p.since}});
    }
    j["real"]  = real;
    j["plots"] = mine;
}

bool load(City& c, const nlohmann::json& j, const Tuning& t) {
    if (!j.is_object() || j.value("version", 0) != 1) return false;
    try {
        c.day       = j.value("day", 0);
        c.startYear = j.value("startYear", c.startYear);
        c.dayClock  = j.value("dayClock", 0.0);
        c.speed     = glm::clamp(j.value("speed", 1), 0, 3);
        c.money     = j.value("money", c.money);
        if (j.contains("tax") && j["tax"].size() == 3) {
            c.taxR = j["tax"][0]; c.taxC = j["tax"][1]; c.taxI = j["tax"][2];
        }
        c.rng        = j.value("rng", c.rng);
        c.nextStreet = j.value("nextStreet", 1);
        c.housesThisMonth = j.value("housesThisMonth", 0);
        c.month      = books(j.value("month", nlohmann::json()));
        c.lastMonth  = books(j.value("lastMonth", nlohmann::json()));
        if (j.contains("startAcc"))
            for (std::size_t k = 0; k < j["startAcc"].size() && k < std::size(c.startAcc); ++k)
                c.startAcc[k] = j["startAcc"][k];
        c.news.clear();
        for (const auto& n : j.value("news", nlohmann::json::array()))
            if (n.is_array() && n.size() == 3) c.news.push_back({n[0], n[1], n[2]});
        c.streets.clear();
        for (const auto& s : j.value("streets", nlohmann::json::array())) {
            Street st;
            st.id    = s.value("id", 0);
            st.width = s.value("width", 7.0f);
            st.name  = s.value("name", std::string());
            for (const auto& p : s.value("pts", nlohmann::json::array())) st.pts.push_back(v2(p));
            if (st.pts.size() >= 2) c.streets.push_back(std::move(st));
        }
        // The map's buildings, found again by town and lot.
        std::map<std::pair<int, int>, std::size_t> byLot;
        for (std::size_t i = 0; i < c.plots.size(); ++i)
            if (c.plots[i].real >= 0) byLot[{c.plots[i].town, c.plots[i].real}] = i;
        for (const auto& r : j.value("real", nlohmann::json::array())) {
            if (!r.is_array() || r.size() != 4) continue;
            const auto it = byLot.find({r[0].get<int>(), r[1].get<int>()});
            if (it == byLot.end()) continue;
            Plot& p = c.plots[it->second];
            p.state     = static_cast<State>(glm::clamp(r[2].get<int>(), 0, 3));
            p.occupancy = r[3];
        }
        int maxId = c.nextPlot;
        for (const auto& m : j.value("plots", nlohmann::json::array())) {
            Plot p;
            p.id = m.value("id", 0);
            const auto& l = m["lot"];
            p.lot.pos    = v2(l[0]);
            p.lot.front  = v2(l[1]);
            p.lot.width  = l[2];
            p.lot.depth  = l[3];
            p.lot.zone   = static_cast<cityplan::Zone>(l[4].get<int>());
            p.lot.kind   = l[5];
            p.lot.civic  = l[6];
            p.lot.floors = l[7];
            p.lot.hash   = l[8];
            p.lot.block  = -1;
            const auto& b = m["box"];
            p.c  = v2(b[0]);
            p.u  = v2(b[1]);
            p.hu = b[2];
            p.hv = b[3];
            p.zone      = static_cast<Zone>(glm::clamp(m.value("zone", 1), 0, static_cast<int>(Zone::Count) - 1));
            p.state     = static_cast<State>(glm::clamp(m.value("state", 0), 0, 3));
            p.progress  = m.value("progress", 0.0f);
            p.occupancy = m.value("occupancy", 0.0f);
            p.town      = m.value("town", -1);
            p.address   = m.value("address", std::string());
            p.ground    = m.value("ground", 0.0f);
            p.since     = m.value("since", 0);
            capacityOf(p, t);
            // An id the take-over handed out since: the plot gets a new one.
            for (const Plot& o : c.plots)
                if (o.id == p.id) { p.id = 0; break; }
            if (p.id <= 0) p.id = std::max(maxId, c.nextPlot) + 1;
            maxId = std::max(maxId, p.id + 1);
            c.plots.push_back(std::move(p));
        }
        c.nextPlot = std::max(maxId, j.value("nextPlot", 1));
        reindex(c);
        // Everything the scene shows changed: every plot not as the take-over left it.
        for (const Plot& p : c.plots)
            if (p.real < 0 || p.state != State::Built) c.changed.push_back(p.id);
        ++c.revision;
        recount(c, t);
        return true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[Fitzel] city game: the save would not load (%s)\n", e.what());
        return false;
    }
}

} // namespace citygame
