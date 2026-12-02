#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>

#include "CityPlan.hpp"

// The city game: the towns of a scene -- a real place like Waldkirch, as the
// world generator brought it in -- taken over as a town to run. Its people and
// their jobs, the money, the plots the player zones along the streets and what
// gets built on them next, day by day.
//
// --- What a plot is ---------------------------------------------------------------
// Every building is a Plot: the houses, blocks and halls the map brought in
// (`real`, one per lot of a town's RealData) and the ones that grow on the plots
// the player zoned. A plot carries a cityplan::Lot -- the very thing a town is
// derived from -- so a plot that gets built is put up by the town generator,
// in the town's own look, like its neighbours (CityGameScene does that).
//
// --- What this module is not -----------------------------------------------------
// Pure simulation and geometry: no GPU, no ImGui, no scene, no roads of its own.
// What it needs of the world it asks through World (the ground, the water, the
// roads as lines), so citygamecheck runs it on a made-up valley. CityGameScene
// puts it into the world (the buildings, the construction sites, new streets as
// roads), CityGameUi is the HUD and the tools.
namespace citygame {

// What a plot is for. Low/High are both housing: detached and terraced houses,
// and apartment blocks.
enum class Zone : std::uint8_t { None, Low, High, Commercial, Industrial, Service, Count };
const char* zoneName(Zone z);       // "Wohnen", ...
const char* zoneShort(Zone z);      // "W", "W+", "G", "I", "D"
bool housing(Zone z);

enum class State : std::uint8_t {
    Zoned,   // zoned and empty, waiting for demand
    Site,    // being built (progress)
    Built,
    Gone,    // a map building the player pulled down (kept for the save)
};

struct Plot {
    int           id = 0;
    cityplan::Lot lot;              // the building: footprint, front, what stands there
    // The whole plot, garden and yard: centre, unit axis along the street,
    // half-extents along it and across. A map building's is its footprint and
    // a margin.
    glm::vec2     c{0.0f}, u{1.0f, 0.0f};
    float         hu = 0.0f, hv = 0.0f;
    Zone          zone  = Zone::None;
    State         state = State::Zoned;
    float         progress  = 0.0f;  // 0..1 while a site
    float         occupancy = 0.0f;  // 0..1 of its capacity in use
    int           capacity  = 0;     // residents (housing) or jobs (the rest)
    // Jobs in a house or block besides its homes: the shop, the practice, the
    // office on the ground floor. Counted with the shops'.
    int           jobs      = 0;
    int           level     = 1;     // what was built: storeys of a house, floors of a block
    int           town = -1;         // index of the town rule whose look it takes
    int           real = -1;         // index into that town's RealData lots; -1 = the game's
    std::string   address;           // "Lange Strasse 12" (empty = none known)
    float         ground = 0.0f;     // the ground under its middle
    int           since = 0;         // the day it was zoned, started or finished
};

// A street the player laid. The scene makes it a road; `roadId` is that road
// (RoadSet id) for as long as it is in the scene.
struct Street {
    int                    id = 0;
    std::vector<glm::vec2> pts;
    float                  width = 7.0f;
    std::string            name;
    int                    roadId = -1;
};

// -1 .. 1 each: how much the town wants more of it.
struct Demand { float r = 0.0f, c = 0.0f, i = 0.0f; };

// One month's books, in euros (positive both ways; net = income - spending).
struct Books {
    double taxR = 0.0, taxC = 0.0, taxI = 0.0;   // income
    double roads = 0.0, services = 0.0, works = 0.0;   // upkeep, and what was built or torn down
    double income()   const { return taxR + taxC + taxI; }
    double spending() const { return roads + services + works; }
    double net()      const { return income() - spending(); }
};

struct Stats {
    int residents = 0, homes = 0;           // people, and room for them
    int jobsC = 0, jobsI = 0, jobsS = 0;    // jobs filled, by kind
    int capC = 0, capI = 0, capS = 0;       // jobs there are room for
    int workers = 0, employed = 0, commuters = 0, unemployed = 0;
    int built = 0, sites = 0, zoned = 0;
};

struct News {
    int         day = 0;
    std::string text;
    int         tone = 0;   // 0 news, 1 good, -1 bad
};

// What the world is, as the game needs to know it.
struct World {
    std::function<float(float, float)> groundAt;   // terrain height (required)
    std::function<bool(float, float)>  isWater;    // river, lake or sea
    // Every road in the scene: its centreline, half-width (carriageway) and the
    // surface's height along it (empty = the ground's).
    std::vector<cityplan::RoadLine>    roads;
    std::vector<std::vector<glm::vec2>> rails;     // tracks, kept clear of
    // Bumped by whoever changes `roads`, so the game re-indexes them.
    int roadsRevision = 0;
};

// All the numbers the game runs on, in one place.
struct Tuning {
    float  secondsPerDay[4] = {0.0f, 2.0f, 0.7f, 0.25f};   // per speed (0 = paused)
    double startMoney       = 1500000.0;
    int    startYear        = 2027;
    float  floorAreaPerResident = 70.0f;    // m2 of gross floor per person (the map's barns and sheds count)
    float  floorAreaPerJobC     = 32.0f;    // shops and offices
    float  floorAreaPerJobI     = 60.0f;    // halls (one storey)
    float  workerShare      = 0.52f;        // of the residents, people in work or looking
    float  regionShare      = 0.70f;        // of the workers, at most this many commute out (Freiburg is near)
    float  mixedJobsHouse   = 0.04f;        // jobs per home in a house (the trade, the practice)
    float  mixedJobsBlock   = 0.30f;        // ...in an apartment block (its shops and offices)
    float  retailPerResident = 0.13f;       // shop and office jobs a resident keeps going
    float  industryPerWorker = 0.07f;       // works jobs the region's trade asks per worker
    // Euros a month: per resident, per filled shop / works job; upkeep per
    // metre of road; building and pulling down.
    double taxPerResident = 22.0, taxPerJobC = 40.0, taxPerJobI = 42.0;
    double roadUpkeepPerMetre = 4.4;
    double streetCostPerMetre = 220.0;
    double demolishHouse = 4000.0, demolishBlock = 18000.0, demolishHall = 25000.0;
    float  buildDays[static_cast<int>(Zone::Count)] = {0.0f, 16.0f, 45.0f, 30.0f, 38.0f, 60.0f};
    float  startsPerDay[static_cast<int>(Zone::Count)] = {0.0f, 1.6f, 0.45f, 0.7f, 0.45f, 0.0f};
    int    maxSites = 14;
};

struct City {
    std::string name;            // the biggest town's
    int    day       = 0;        // days since the take-over: 0 = 1 January of `startYear`
    int    startYear = 2027;
    double dayClock  = 0.0;      // how much of the current day has passed (0..1)
    int    speed     = 1;        // 0 paused, 1..3
    double money     = 0.0;
    float  taxR = 9.0f, taxC = 9.0f, taxI = 9.0f;   // percent
    std::vector<Plot>   plots;
    std::vector<Street> streets;
    Demand demand;
    Stats  stats;
    Books  month, lastMonth;
    std::vector<News>   news;    // newest last
    int    nextPlot = 1, nextStreet = 1;
    std::uint32_t rng = 0x5eed1u;
    float  startAcc[static_cast<int>(Zone::Count)] = {};
    double roadMetres = 0.0;     // every road the town keeps up
    int    housesThisMonth = 0;  // houses moved into, told in the month's news
    // Bumped on every change a picture of the town has to follow: a plot
    // added, gone, started, finished. The scene re-builds what changed.
    int    revision = 0;
    // Plots whose look changed since the scene last asked (see takeChanged).
    std::vector<int> changed;

    Plot*       plot(int id);
    const Plot* plot(int id) const;
    int         indexOf(int id) const;
private:
    friend void reindex(City&);
    std::unordered_map<int, int> m_index;   // plot id -> index into plots
};
void reindex(City& c);   // after plots were added or erased wholesale

// --- Taking a scene over ------------------------------------------------------------
// One plot per lot of every real town (Grid::pattern 2) that the town generator
// actually built -- `placed[t]` is town t's Town::placed, which also gives each
// its address. Housing, shops, works and public buildings by what the lot is;
// their capacity by floor area. Clears the city first; names it after the town
// with the most plots.
void takeOver(City& c, const std::vector<cityplan::Rule>& towns,
              const std::vector<std::vector<cityplan::Placed>>& placed, const Tuning& t);

// --- Time -------------------------------------------------------------------------------
// Run the clock `seconds` of real time at the city's speed; every day that
// passes is stepped (stepDay). Returns the number of days stepped.
int  advance(City& c, const World& w, const Tuning& t, double seconds);
void stepDay(City& c, const World& w, const Tuning& t);
void recount(City& c, const Tuning& t);    // stats and demand from the plots
// "14. März 2027"; `day` counted from 1 January of `year`.
std::string dateText(int day, int year);
// Day of the month (1..), month (1..12) and year of a day.
void date(int day, int year, int& d, int& m, int& y);

// --- Zoning --------------------------------------------------------------------------
// A plot that could be zoned: the frontage of a road, one plot deep.
struct Candidate {
    cityplan::Lot lot;
    glm::vec2 c{0.0f}, u{1.0f, 0.0f};
    float     hu = 0.0f, hv = 0.0f;
    float     ground = 0.0f;
    int       road = -1;   // index into World::roads
};

// Indexes the roads and the plots for the queries below. Cheap to keep; it
// rebuilds itself when the roads' revision or the city's plots change.
class Index {
public:
    void sync(const City& c, const World& w);
    // Road segments within `reach` of p: (road, segment) pairs.
    void roadsNear(glm::vec2 p, float reach, const std::function<void(int, int)>& fn) const;
    // Plots whose box comes within `reach` of p (by id).
    void plotsNear(glm::vec2 p, float reach, const std::function<void(int)>& fn) const;
    // Clearance from p to the nearest road's edge (its centreline minus its
    // half-width): negative on a carriageway, `reach` if none is nearer.
    float roadClearance(const World& w, glm::vec2 p, float reach, int* road = nullptr) const;
private:
    static constexpr float kCell = 32.0f;
    static std::int64_t key(int x, int z) { return (static_cast<std::int64_t>(x) << 32) ^ static_cast<std::uint32_t>(z); }
    std::unordered_map<std::int64_t, std::vector<std::pair<int, int>>> m_segs;
    std::unordered_map<std::int64_t, std::vector<int>> m_plots;
    int m_roadsRev = -1, m_plotsRev = -1;
    const World* m_world = nullptr;
};

// Every plot of zone `z` that fits along the roads within `radius` of `at`:
// on either side of each road, one plot deep, kept off every other road, the
// rails, the water, steep ground and the plots there are. Stable: the same
// stretch of road offers the same plots wherever the brush is.
// Why the stretches along the roads were not offered, for tuning and tests.
struct CandidateStats {
    int tried = 0, bend = 0, road = 0, water = 0, rail = 0, slope = 0, height = 0, taken = 0;
};
std::vector<Candidate> candidates(const City& c, const World& w, const Index& ix,
                                  glm::vec2 at, float radius, Zone z, CandidateStats* why = nullptr);
// Zone them (each becomes a Zoned plot). Returns how many were added.
int  zone(City& c, const World& w, const std::vector<Candidate>& cands, Zone z, const Tuning& t);
// Take zoned, still empty plots within `radius` of `at` off the map.
int  unzone(City& c, glm::vec2 at, float radius);
// The plot whose ground is at `p` (its footprint for a building, the whole plot
// for an empty one); -1 = none.
int  plotAt(const City& c, const Index& ix, glm::vec2 p);
// Pull a plot down (a building or a site; an empty plot is unzoned). False when
// the money is not there.
bool demolish(City& c, int plotId, const Tuning& t);
double demolishCost(const Plot& p, const Tuning& t);

// --- Streets ------------------------------------------------------------------------------
double streetCost(const std::vector<glm::vec2>& pts, const Tuning& t);
// Add a street the player drew; pays for it. -1 when the money is not there.
int  addStreet(City& c, const std::vector<glm::vec2>& pts, float width, const std::string& name,
               const Tuning& t);

// --- Saving -------------------------------------------------------------------------------
// Everything the take-over does not bring back by itself: the clock, the
// money, the taxes, the player's plots and streets, and what became of the
// map's buildings. Loaded on top of a fresh takeOver of the same scene.
void save(const City& c, nlohmann::json& j);
bool load(City& c, const nlohmann::json& j, const Tuning& t);

void addNews(City& c, const std::string& text, int tone = 0);

} // namespace citygame
