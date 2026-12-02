#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>

#include "BuildingGen.hpp"
#include "CityGen.hpp"
#include "CivicGen.hpp"
#include "StreetProps.hpp"
#include "StreetSign.hpp"
#include "HouseGen.hpp"
#include "SceneTypes.hpp"

// The town generator: a whole settlement from a handful of numbers -- a street
// grid with its crossings, blocks zoned from a high-rise core out to detached
// houses at the edge, parks left for the trees -- standing on the terrain,
// staying out of the rivers and bridging them where a street has to cross.
//
// --- What it reuses, and why it invents so little ----------------------------
// Everything a town is made of already exists in this editor, one generator per
// thing, and this module only decides WHERE each of them goes:
//   * streets are ordinary roads in the RoadSet (CitySystem lays them), so they
//     are graded into the terrain, meet in junction aprons, carry bridges and
//     collide exactly like a hand-drawn road -- and stay editable afterwards;
//   * towers and apartment blocks are BuildingGen's, lifted and merged the way
//     the roadside city does it (city::flatten / city::merge);
//   * terraced and detached houses are HouseGen's, walls, windows and roofs.
//
// --- Two layers: laid and derived --------------------------------------------
// The STREETS are laid once, on request ("Lay streets" in the panel), because
// laying them grades a corridor into the ground -- a build-sized job, and one
// the author should see happen, not one a slider nudge triggers. The BUILDINGS
// are derived: only the rule is saved, and every lot, tower and house is
// re-planned from it whenever the rule, the roads or the ground change (the
// roadside city's bargain -- a thousand houses cost a few hundred bytes in the
// scene file, no hierarchy rows and no undo snapshot).
//
// The derived layer measures instead of trusting the plan: a lot is dropped if
// its footprint reaches into ANY road (a hand-drawn main road through the town
// included), stands in water, or sits on ground too steep for it. That is what
// lets a town be dropped onto a landscape that already has things in it.
//
// Pure data -> data, like BuildingGen and CityGen: no ImGui, no GPU, no scene.
// CitySystem owns towns and meshes, CityPlanPanel is the editor.
namespace cityplan {

// What a block is built with, from the centre outwards.
enum class Zone {
    Towers,   // high-rise core (BuildingGen)
    Blocks,   // apartment blocks around the block's edge (BuildingGen slabs)
    Rows,     // terraced houses, party wall to party wall (HouseGen)
    Houses,   // detached family houses in gardens (HouseGen)
    Industry, // halls, silos, tanks and chimneys on one side of the edge (CivicGen)
    Park,     // nothing built: the vegetation keeps it
    Count
};
const char* zoneName(Zone z);

// A town's starting character. Like every preset in this editor it only seeds
// the fields below -- all of them stay editable.
enum class Preset {
    Village,     // few crooked streets, houses and a green
    SmallTown,   // apartment core, terraces, family houses
    City,        // a high-rise centre with the lot around it
    Metropolis,  // big grid, towers far out
    Suburb,      // family houses and nothing else
    Count
};
const char* presetName(Preset p);

// Where a town stands and how its streets run -- everything the street grid is
// a function of. Kept apart from the rest of the rule because it exists twice:
// as the draft the panel edits, and as what the streets were actually laid with.
struct Grid {
    glm::vec2 center{0.0f};         // world XZ
    float     sizeX    = 520.0f;    // metres, along the town's own X
    float     sizeZ    = 440.0f;    // metres, along the town's own Z
    float     rotation = 0.0f;      // degrees about +Y
    float blockX      = 95.0f;      // street spacing along X (metres, centre to centre)
    float blockZ      = 75.0f;      // ...and along Z
    float organic     = 0.15f;      // 0 = chessboard .. 1 = crooked old town
    unsigned seed     = 11;         // the crooks (only with organic > 0)
    float streetWidth = 7.0f;
    float avenueWidth = 12.0f;
    int   avenueEvery = 3;          // every Nth line through the centre is an avenue (0 = none)
    float stub        = 30.0f;      // metres each street runs on past the town edge
    bool  bridges     = true;       // carry a street over water (else break it there)
    float maxBridge   = 180.0f;     // longer crossings are broken instead
    // Where the street names come from: 0 = invented from a pool of German
    // name parts, 1 = the real streets of Frankfurt am Main (see
    // streetsign::nameList). Names go onto the roads when they are laid.
    int   names       = 0;
    // How the streets run. 0: the grid above, its lines bent by `organic`. 1: a
    // village -- no grid at all (see villageLayout): a main street winding
    // through, lanes leaving it at odd angles and forking, dead ends, a few
    // reaching the fields as tracks, the houses standing along them as each one
    // was built. A bent grid is still a grid, and a village street has never run
    // like one.
    int   pattern     = 0;
    // The village's form (pattern 1): 0 = by the seed, 1 = Haufendorf (lanes
    // crowding round the core), 2 = Straßendorf (one street, the farms lined up
    // along it), 3 = Angerdorf (the street splitting round a long green, the
    // church on it).
    //
    // Pattern 2 is a REAL place (the world generator's "Real place", see
    // GeoPlan.hpp): no grid and no lanes of its own -- the streets and the plots
    // are the map's, carried in Rule::real, and every plot already knows what
    // stands on it.
    int   form        = 0;
    bool operator==(const Grid& o) const;
    bool operator!=(const Grid& o) const { return !(*this == o); }
};

// A vehicle prefab the town's traffic drives (see TownTraffic): which prefab,
// what it counts as (0 car, 1 bus, 2 lorry -- a bus calls at the stops), how
// often it turns up against the others of its kind, and which way its nose
// points in the prefab (0 +Z, 1 -Z, 2 +X, 3 -X).
struct VehiclePrefab {
    std::string prefab;
    int         kind    = 0;
    float       weight  = 1.0f;
    int         forward = 0;
    bool operator==(const VehiclePrefab& o) const {
        return prefab == o.prefab && kind == o.kind && weight == o.weight && forward == o.forward;
    }
};

// A person prefab the town's pavements walk (see TownTraffic): which prefab, how
// often it turns up against the others, and which way it faces in the prefab
// (0 +Z, 1 -Z, 2 +X, 3 -X). An animated model walks with its prefab's
// Animation clip, in step with the pavement.
struct PersonPrefab {
    std::string prefab;
    float       weight  = 1.0f;
    int         forward = 0;
    bool operator==(const PersonPrefab& o) const {
        return prefab == o.prefab && weight == o.weight && forward == o.forward;
    }
};

// A street-lamp prefab the town stands along its pavements: which prefab, how
// often it turns up against the others, and which way its head (the arm, the
// lantern's front) points in the prefab (0 +Z, 1 -Z, 2 +X, 3 -X) -- the town
// turns that side to the street. The prefab stands with its root's pivot on the
// pavement; a Light component in it (point or spot) is the lamp's light, and it
// comes on at dusk, like its glowing materials.
struct LampPrefab {
    std::string prefab;
    float       weight  = 1.0f;
    int         forward = 0;
    bool operator==(const LampPrefab& o) const {
        return prefab == o.prefab && weight == o.weight && forward == o.forward;
    }
};

// How a town fills the blocks of one public building kind.
struct CivicSlot {
    int         count    = 0;
    bool        useModel = false;   // an imported model instead of the generated building
    std::string model;              // its asset reference (as the Models list names it)
    bool        fitPlot  = true;    // scaled to fill the block (else as imported)
    int         turn     = 0;       // quarter turns about +Y, to face it to the street
    bool operator==(const CivicSlot& o) const {
        return count == o.count && useModel == o.useModel && model == o.model &&
               fitPlot == o.fitPlot && turn == o.turn;
    }
};
// The counts a new town starts with.
std::array<CivicSlot, civic::kKinds> defaultCivic();
// The key a kind is saved under ("church", "townHall", ...).
const char* civicKey(civic::Kind k);

struct RealData;   // a real place's streets and plots (below)

// One town: where it stands, how its streets run and what it builds.
struct Rule {
    // Stable identity. The streets carry it (RoadSystem::cityId), which is how
    // re-laying them finds exactly the roads to replace. Handed out by
    // CitySystem, never reused within a scene.
    int         id      = 0;
    std::string name    = "Town";
    bool        enabled = true;
    unsigned    seed    = 11;       // lots, zones and buildings

    // --- Streets ---------------------------------------------------------------
    // `grid` is the draft the panel edits; `laid` is what the town's roads were
    // laid from ("Lay streets" copies one to the other). The BUILDINGS follow
    // `laid` once there is one -- otherwise moving the town without re-laying
    // would plan houses on streets that are not there, beside streets that are.
    // Before the first lay they follow the draft, as a preview.
    Grid grid;
    Grid laid;
    bool hasLaid = false;
    const Grid& built() const { return hasLaid ? laid : grid; }
    // The draft differs from what is on the ground: the panel's re-lay nag.
    bool streetsStale() const { return !hasLaid || laid != grid; }

    // --- Zoning --------------------------------------------------------------
    // Rings as fractions of the town's half-size (0 = the centre, 1 = the edge,
    // measured on the ellipse the town's extent spans). A block is zoned by its
    // centre, nudged by `zoneNoise` so the rings are not drawn with a compass.
    float towerRing  = 0.20f;       // Towers inside this
    float blockRing  = 0.50f;       // then apartment Blocks
    float rowRing    = 0.70f;       // then terraced Rows; Houses beyond
    float zoneNoise  = 0.12f;
    float parkChance = 0.08f;       // chance any block is left as a park
    bool  centrePark = true;        // the block at the centre is a square

    // --- Industry and public buildings -------------------------------------------
    // Industry takes a share of the OUTER blocks on one side of the town -- the
    // side `industryAngle` points to (degrees in the town's own frame, 0 = +X)
    // -- so the estate is a quarter at the edge, not a speckle.
    float industryShare  = 0.10f;   // fraction of all blocks
    float industryAngle  = 0.0f;
    // The public and cultural buildings (CivicGen) take a whole block each, in
    // the ring each kind belongs in (town hall and church at the heart, schools
    // and the pool further out), kept apart from each other. Per kind: how many,
    // and whether the town GENERATES the building or stands an imported MODEL
    // on the block instead (Industry's entry only lends its model settings).
    std::array<CivicSlot, civic::kKinds> civic = defaultCivic();
    // A high-voltage line from every power station out of town, pylon by pylon,
    // for this many metres (see derive()).
    bool  powerLines      = true;
    float powerLineLength = 1500.0f;

    // --- Buildings -----------------------------------------------------------
    float sidewalk        = 3.0f;   // kerb to the building line (metres)
    int   towerFloorsMin  = 12;
    int   towerFloorsMax  = 45;
    int   blockFloorsMin  = 3;
    int   blockFloorsMax  = 6;
    float houseLot        = 20.0f;  // frontage of a detached house's plot (metres)
    float houseSetback    = 5.0f;   // front garden (metres)
    float maxSlope        = 0.22f;  // drop per metre over a footprint's diagonal
    // How far a footprint's edge must keep from a road's (metres). A real place's
    // buildings stand where they stand: 0 there, and only a plot whose middle is
    // in the road is dropped.
    float clearance       = 0.8f;
    float fill            = 0.94f;  // chance a lot is built at all (holes = plots)
    int   budget          = 1500;   // hard cap on buildings (a typo costs a street, not the session)
    bool  signs           = true;   // a street-name sign on a corner of every crossing
    int   signStyle       = 0;      // how they are lettered: a streetsign::presets() index
    // Street furniture. Pavements are the `sidewalk` band as paving on a 12 cm
    // kerb; traffic lights stand at crossings with an avenue or in the city
    // zones; bus stops come in pairs, one per direction, about every
    // `busStopEvery` metres of street (0 = none).
    bool  pavements       = true;
    bool  trafficLights   = true;
    float busStopEvery    = 350.0f;
    // Life on the streets (see TrafficSim): vehicles per kilometre of street,
    // the share of them that are buses and lorries, and people per 100 m of
    // pavement. 0 = none of that kind.
    float traffic         = 8.0f;
    float busShare        = 0.10f;
    float truckShare      = 0.15f;
    float people          = 2.0f;
    // Prefabs to drive instead of the built-in placeholders, and how much the
    // placeholders still weigh against them (0 = prefabs only, where a kind
    // has one).
    std::vector<VehiclePrefab> vehiclePrefabs;
    float placeholderWeight = 1.0f;
    // The same for the people: prefabs to walk instead of the built-in figures,
    // and how much the figures still weigh against them (0 = prefabs only).
    std::vector<PersonPrefab> personPrefabs;
    float personPlaceholderWeight = 1.0f;
    // Street lamps: prefabs stood on the pavement beside the kerb, one every
    // `lampEvery` metres of each block side, facing the street. A residential
    // street is lit from one side, an avenue from both; `lampBothSides` lights
    // every street from both (staggered). `lampInset` is how far in from the
    // kerb the prefab's pivot stands. No prefab, no lamps.
    std::vector<LampPrefab> lampPrefabs;
    float lampEvery     = 32.0f;
    bool  lampBothSides = false;
    float lampInset     = 0.6f;
    // The small things of a street (StreetProps.hpp): a number beside every
    // front door, counted up each street odd on one side and even on the other;
    // traffic signs -- right of way at the crossings without lights, the town's
    // name where a street leaves it, a zebra crossing outside every school and
    // kindergarten; the shops' names over the lit ground floors of the centre;
    // advertising (a column on some corners, a billboard on some empty plots;
    // 0 = none .. 1 = every chance); a litter bin about every `binEvery` metres
    // of lamp-lined pavement (0 = none); manhole covers down the streets and
    // gullies at the kerbs.
    bool  houseNumbers = true;
    bool  trafficSigns = true;
    bool  shopSigns    = true;
    float adverts      = 0.5f;
    float binEvery     = 70.0f;
    bool  manholes     = true;

    // --- Look ----------------------------------------------------------------
    // Towers and apartment blocks each take a BuildingGen palette slot ("Building
    // A".."H"); give them slots the roadside city is not using and the two stay
    // independent. Houses take the "City House ..." material set.
    int       towerPalette = 5;
    int       blockPalette = 6;
    glm::vec3 glassTint{0.10f, 0.13f, 0.17f};
    glm::vec3 towerBase{0.20f, 0.20f, 0.21f};
    glm::vec3 blockColor{0.62f, 0.57f, 0.49f};    // plaster
    glm::vec3 blockBase{0.30f, 0.29f, 0.28f};
    glm::vec3 facadeColor{0.93f, 0.91f, 0.86f};   // houses
    glm::vec3 roofColor{0.56f, 0.23f, 0.15f};
    float     windowLit = 0.45f;
    // How many buildings wear another colour than the ones above: 0 = every
    // house the same, 1 = every house its own from a list of plaster, roof and
    // block colours a German street actually has.
    float     colourVariety = 0.7f;
    float     weathering = 0.45f;
    bool      collider  = true;

    // A real place's streets and plots (Grid::pattern 2); null otherwise.
    std::shared_ptr<const RealData> real;

    bool operator==(const Rule& o) const;
    bool operator!=(const Rule& o) const { return !(*this == o); }
};

// The defaults a Preset seeds (identity, place and size are left to the caller).
void applyPreset(Rule& r, Preset p);

void save(nlohmann::json& j, const Rule& r);
void load(const nlohmann::json& j, Rule& r);

// --- The plan ------------------------------------------------------------------

// One street, as the town lays it: a polyline through its grid nodes, run on
// past the edge by `stub`. Straight between nodes -- the road it becomes is a
// spline THROUGH the same nodes, so the two meet at every crossing exactly.
struct Street {
    std::vector<glm::vec2> pts;
    float width  = 7.0f;
    bool  avenue = false;
    bool  alongZ = false;  // runs along the town's Z (a line of constant X)
    std::string name;      // what the town calls it (see streetNames)
    int   line   = 0;      // index among the lines of its direction
    // Which ends leave the town (bit 0 the first point, bit 1 the last): where
    // the place-name sign stands. A grid street runs out at both; a village lane
    // ends in a farmyard, or on another lane.
    std::uint8_t leaves = 3;
    // A real street's class (geoplan::RoadClass: motorway .. track), which sets
    // its paint and kerbs when it is laid; -1 = one of the town's own. `rural`:
    // it runs between the places, not in one.
    int   cls   = -1;
    bool  rural = false;
    // A real street's bridges as the map has them (where it crosses a railway):
    // control-point index pairs, carried on a deck whatever is under them.
    std::vector<std::pair<int, int>> decks;
};

// One block: the four grid nodes around it (CCW seen from above) and the width
// of the street on each side, side k running from corner k to k+1.
struct Block {
    glm::vec2 corner[4];
    float     streetHalf[4] = {3.5f, 3.5f, 3.5f, 3.5f};
    Zone      zone = Zone::Houses;
    float     ring = 0.0f;     // 0 = centre .. 1 = edge (before the noise)
    int       ix = 0, iz = 0;
    glm::vec2 local{0.0f};     // cell centre in the town's own frame (unwarped)
    int       civic = -1;      // civic::Kind standing on the whole block, -1 = none
};

// One plot and what goes on it: the footprint is `width` along the street by
// `depth` away from it, centred at `pos`; `front` points from the building to
// the street it addresses.
struct Lot {
    glm::vec2 pos{0.0f};
    glm::vec2 front{0.0f, -1.0f};
    float     width = 10.0f, depth = 10.0f;
    Zone      zone  = Zone::Houses;
    int       block = 0;           // -1: a village's plot, along a lane rather than on a block
    int       side  = 0;           // which side of its block it fronts (Block's side k)
    int       kind  = 0;           // Rows/Houses: which house type
    std::uint32_t hash = 0;
    int       street = -1;         // the street it fronts, where no block says (a village)
    int       civic  = -1;         // civic::Kind standing on it instead of a house (a village's church)
    int       floors = 0;          // a real block's storeys (0 = the zone's own choice)
    // Its house number, when something outside the town decides it (the city
    // game re-deriving a piece of a town keeps the numbers the whole town gave
    // its houses); 0 = numbered with the rest of its street. Not saved.
    int       number = 0;
};

// An apartment block (Zone::Blocks) whose ground floor is all shops: lit
// shopfronts and a sign over them -- what the city game puts up on a
// commercial plot. Lot::kind of a block is otherwise 0.
inline constexpr int kShopBlock = 1;

// A real place's house (Grid::pattern 2): its HouseGen type, storeys and the
// map's footprint packed into Lot::kind, so that every house of a distinct size
// is a prototype of its own -- and two the same size share one.
inline constexpr int kRealHouse = 1 << 24;
inline int realHouseKind(int preset, int storeys, float width, float depth) {
    const int w = std::clamp(static_cast<int>(width + 0.5f) - 4, 0, 63);
    const int d = std::clamp(static_cast<int>(depth + 0.5f) - 4, 0, 63);
    return kRealHouse | (std::clamp(preset, 0, 15)) | (std::clamp(storeys, 1, 3) << 4) | (w << 6) | (d << 12);
}
struct RealHouse { int preset = 0, storeys = 2; float width = 10.0f, depth = 9.0f; };
inline bool decodeRealHouse(int kind, RealHouse& h) {
    if (!(kind & kRealHouse)) return false;
    h.preset  = kind & 15;
    h.storeys = (kind >> 4) & 3;
    h.width   = static_cast<float>(((kind >> 6) & 63) + 4);
    h.depth   = static_cast<float>(((kind >> 12) & 63) + 4);
    return true;
}

// The streets and plots of a real place (Grid::pattern 2). Shared and never
// changed once made: a town of three thousand houses is copied by pointer, and
// compared by `hash`.
struct RealData {
    std::vector<Street> streets;
    std::vector<Lot>    lots;
    std::uint64_t       hash = 0;
    void rehash();
};

struct Layout {
    int nx = 0, nz = 0;                   // blocks along X and Z
    std::vector<glm::vec2> nodes;         // (nx+1) x (nz+1), row-major in z
    std::vector<Street>    streets;
    std::vector<Block>     blocks;
    glm::vec2 axisX{1.0f, 0.0f}, axisZ{0.0f, 1.0f};   // the town's own axes, world

    // --- A village (Grid::pattern 1) -----------------------------------------
    // No grid, no blocks: the plots are planned along the lanes with the lanes
    // and come with the layout (lots() hands them on).
    bool             organic = false;
    int              main    = -1;        // the street through it, -1 = the grid's
    std::vector<Lot> lots;
    glm::vec2        core{0.0f};          // where the lanes meet, the church
    std::vector<glm::vec2> green;         // the Anger, kept open (empty = none)
    // Where a country road may meet the village: on the main street a few metres
    // in from where it leaves, and the way out from there -- not along the street
    // (end to end is neither a T nor an X), but off it at an angle: the fork at a
    // village's entrance.
    std::vector<glm::vec2> gates, gateDirs;
};

const char* villageFormName(int form);   // "By the seed", "Haufendorf", ...

// The grid, its streets and its zoned blocks, for grid `g` (by default the one
// the buildings follow, Rule::built()). Deterministic. A village (pattern 1)
// comes out of villageLayout instead: streets and plots, no grid.
Layout layout(const Rule& r, const Grid& g);
inline Layout layout(const Rule& r) { return layout(r, r.built()); }

// A village's one pavement, down its main street (see derive): where it runs,
// in metres along the main street, on the street's left [0] and right [1] as
// it is drawn -- on the side most of its plots front, from the first to the
// last of them, and on the other side through the core. from > to = none
// (no main street, no pavements, or not a village).
void villageWalks(const Rule& r, const Layout& L, float from[2], float to[2]);


// A street as it is actually laid: water decides. A crossing short enough is
// bridged -- a control point on each bank and the pair in `bridges`, which is
// exactly RoadSystem::BridgeSpec -- and a longer one (or any, with bridges off)
// breaks the street into two runs that end at the banks. A street that starts or
// ends in the water is cut back to the shore.
struct StreetRun {
    std::vector<glm::vec2>           pts;
    std::vector<std::pair<int, int>> bridges;   // control-point index pairs
    float width  = 7.0f;
    bool  avenue = false;
};
std::vector<StreetRun> streetRuns(const Grid& g, const Street& s,
                                  const std::function<bool(float, float)>& isWater);

// A name for every street (parallel to `streets`): German, unique within the
// town, the avenue through the middle the Hauptstrasse. Seeded by the grid, so
// rerolling the buildings keeps the names. UTF-8.
std::vector<std::string> streetNames(const Grid& g, const std::vector<Street>& streets);

// Lots around every block's edge, per its zone -- before the ground, the water
// and the roads have had their say (derive() asks them).
std::vector<Lot> lots(const Rule& r, const Layout& lay);

// The house types the town builds, as HouseGen parameters. `terraced` picks the
// row type (index 0 of the rows), else the detached mix. Colours from the rule.
housegen::Params housePrototype(const Rule& r, Zone z, int kind);
int              houseKinds(Zone z);

// --- Deriving the town ----------------------------------------------------------

// A road as the derive step sees it: its sampled centreline and half-width.
struct RoadLine {
    std::vector<glm::vec2> pts;
    float half = 3.5f;
    std::string name;   // what the street sign on it says
    // The road surface's height at each point (parallel to pts) where the road
    // is built -- what the pavement is laid level with. Empty: use the ground.
    std::vector<float> y;
};

// House types made once and shared by every derive handed the same cache. A
// town derived in pieces (the city game's cells) would otherwise build each type
// again for every piece -- most of what a small piece costs. Only for rules
// with the same houses (look, colours, palette): the key is the zone and the
// kind. Safe to share between derives on several threads.
struct ProtoCache;
std::shared_ptr<ProtoCache> makeProtoCache();

struct Context {
    std::function<float(float, float)> groundAt;   // terrain height
    std::function<bool(float, float)>   isWater;   // river, lake or sea at (x,z)
    std::vector<RoadLine>               roads;     // EVERY road in the scene
    // The bounds of an imported model (its own frame), for standing it on a
    // block; false when it cannot be had (then it is placed as imported, with
    // no collider).
    std::function<bool(const std::string&, glm::vec3&, glm::vec3&)> modelBounds;
    std::shared_ptr<ProtoCache>         protos;    // null = this derive's own
};

// The chunk a lot's building is merged into (city::Batch::chunk): the 500 m
// square its position lies in. Everything that belongs to the building -- its
// plinth, gravel strip, number plate and shop sign -- is merged under the same
// key and nothing else is, so hiding a chunk's batches (CitySystem::hideChunk)
// takes exactly those buildings away and leaves the streets.
int buildingChunk(glm::vec2 p);

// What derive() produced, for the panel's "why is my block empty" line.
struct Stats {
    int lots = 0, built = 0;
    int skippedRoad = 0, skippedWater = 0, skippedSlope = 0, skippedEmpty = 0;
    int towers = 0, blocks = 0, rows = 0, houses = 0, parks = 0;
    std::array<int, civic::kKinds> civic{};   // blocks built per kind (Industry = estates)
    int signs = 0, lights = 0, busStops = 0, pylons = 0, lamps = 0;
    // The small things (see Rule::houseNumbers ...): number plates, shop
    // signs, traffic and town signs, advertising columns and billboards, bins,
    // manhole covers and gullies.
    int numbers = 0, shops = 0, trafficSigns = 0, adverts = 0, bins = 0, manholes = 0;
    bool budgetHit = false;
};

// One built thing, for the vegetation's clearings and for picking.
struct Placed {
    glm::vec2 pos{0.0f};
    float     radius = 5.0f;
    Zone      zone = Zone::Houses;
    // Its address, as the plate beside its door says (Rule::houseNumbers):
    // the street's name and the number, 0 = no plate.
    std::string street;
    int         number = 0;
};

// Ground nothing is to grow on -- a forecourt, a car park, a schoolyard, the
// apron round a tower -- as a rectangle: centre, the unit axis of its first side
// and the half-sizes along it and across. The grass keeps out of these.
struct Bare {
    glm::vec2 c{0.0f}, u{1.0f, 0.0f};
    float     hu = 0.0f, hv = 0.0f;
};

// An imported model standing on a block in place of a generated building.
struct ModelPlacement {
    std::string model;
    glm::mat4   transform{1.0f};
};

// A street lamp: where its pivot stands (on the pavement's top), the way to
// the street it lights, and which of the rule's lampPrefabs it is.
struct Lamp {
    glm::vec3 pos{0.0f};
    glm::vec2 facing{1.0f, 0.0f};
    int       prefab = 0;
};

// A bus stop as the traffic sees it: where the sign stands and which way the
// buses that call there are heading.
struct Stop {
    glm::vec2 pos{0.0f};
    glm::vec2 heading{1.0f, 0.0f};
};

struct Town {
    city::District      district;   // merged batches + colliders
    std::vector<Placed> placed;
    std::vector<Placed> furniture;  // shelters and traffic lights (clearings too)
    // For the traffic: the stops, the crossings that have lights (their grid
    // node), and a walk round every block along the middle of its pavement,
    // closed, with the pavement's height (y) at each point.
    std::vector<Stop>                   stops;
    std::vector<glm::vec2>              signals;
    std::vector<std::vector<glm::vec3>> walks;
    std::vector<ModelPlacement>         models;   // see CivicSlot::useModel
    std::vector<Lamp>                   lamps;    // see Rule::lampPrefabs
    std::vector<Bare>                   bare;     // paved plots: no grass
    Stats               stats;
    void clear() {
        district.clear(); placed.clear(); furniture.clear();
        stops.clear(); signals.clear(); walks.clear(); models.clear(); lamps.clear();
        bare.clear();
        stats = Stats{};
    }
};

// The palettes a town draws with, find-or-created in the project library and
// re-tinted from the rule (see buildings::ensurePalette, housegen::ensurePalette).
struct Palettes {
    buildings::Palette towers, blocks;
    housegen::Palette  houses;
    civic::Palette     civic;
    streetsign::Palette signs;
    props::Palette     props;
    // Colour variants: [0] is the rule's own colour, the rest copies of it.
    std::vector<fitzel::AssetId> houseWalls, houseRoofs, blockWalls;
    // The houses' lit panes: [0] warm, [1] dim -- the dark glass with a light
    // behind it. Which panes of a house are lit is decided per house (derive);
    // they glow after dark only (CitySystem::litWindows).
    std::vector<fitzel::AssetId> houseGlassLit;
    // The gravel strip round a house's walls (textured, see derive).
    fitzel::AssetId houseGravel;
};
Palettes ensurePalettes(std::vector<MaterialDef>& materials, const Rule& r);

// Plan and build the town. Deterministic: the same rule, ground and roads give
// the same town.
Town derive(const Rule& r, const Palettes& pal, const Context& ctx);

} // namespace cityplan
