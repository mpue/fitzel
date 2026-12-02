#pragma once

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <glm/glm.hpp>

#include <fitzel/graphics/Mesh.hpp>

#include "CityGame.hpp"
#include "CitySystem.hpp"
#include "Component.hpp"

class RoadSet;
class RoadSystem;
namespace fitzel { class Texture; }

// The city game in the world: CityGame's plots standing as buildings, its sites
// as building sites, its streets as roads. main runs it in Play when the scene
// has a City game component (CityGameComponent below).
//
// --- How a plot gets its building ----------------------------------------------
// The town generator puts it up, in its town's look, like its neighbours: the
// game's buildings live in towns of their own -- "cells", one per town and 250 m
// square, in a CitySystem of their own that derives off the render thread -- so
// a house going up re-derives a handful of buildings, not a town of thousands.
//   * The player's plots are "grown" cells: only their lots.
//   * The map's buildings stay in their towns until one of them is pulled down.
//     Then the 500 m chunk it stands in is taken over: its buildings move into
//     cells of their own (the same lots, numbers and all, so they come out the
//     same), and once those are derived the town's chunk is hidden
//     (CitySystem::hideChunk) in the same frame -- see cityplan::buildingChunk.
//
// Nothing here is saved with the scene: the game keeps a save of its own
// (savedata, per project and scene), and Stop gives the scene back as it was.
namespace citygame {

class Scene {
public:
    Scene();
    ~Scene();

    // --- Set once by main ----------------------------------------------------------
    // The ground, the water (both called from worker threads too: they must
    // only read), the railway lines, and loading a palette's texture.
    std::function<float(float, float)> groundAt;
    std::function<bool(float, float)>  isWater;
    std::function<std::vector<std::vector<glm::vec2>>()> rails;
    std::function<std::shared_ptr<fitzel::Texture>(const fitzel::AssetId&)> loadTexture;
    // Grade and loft these roads (RoadSet ids) into the scene -- a street the
    // player laid, or the saved streets at the start.
    std::function<void(const std::vector<int>&)> buildRoads;

    Tuning tuning;
    City   city;
    World  world;
    Index  index;

    bool active() const { return m_active; }
    // Take the scene's towns over and load the save `slot` of `game`, if there
    // is one. False while the towns are still being derived (call again next
    // frame) or when there is nothing to take over (`why` says).
    bool begin(CitySystem& towns, RoadSet& roads, std::vector<MaterialDef>& materials,
               const std::string& game, const std::string& slot, std::string* why = nullptr);
    // Run the clock and follow what changed: cells, sites, streets.
    void update(double dt, std::vector<MaterialDef>& materials);
    // Save, and hand the scene its towns and roads back as they were (the
    // player's streets taken out). The ground the streets graded, and the
    // roads they were joined to, are main's to put back (laidStreets).
    void end();
    bool save();
    // Throw the save away and take the town over afresh.
    void restart(std::vector<MaterialDef>& materials);
    bool laidStreets() const { return m_laidStreets; }

    // --- What the player does (CityGameUi) ------------------------------------------
    // Lay a street along `pts` (world XZ): pays for it, pulls down what stands
    // in its way, builds it. The new street's id, or -1 (`why` says).
    int  layStreet(const std::vector<glm::vec2>& pts, std::string* why = nullptr);
    // The plots a street along `pts` would pull down.
    std::vector<int> inTheWay(const std::vector<glm::vec2>& pts) const;
    bool demolish(int plotId);
    // Zone the plots along the roads within `radius` of `at`.
    int  zoneAt(glm::vec2 at, float radius, Zone z);

    // --- Drawing ---------------------------------------------------------------------
    void forEachDraw(const glm::vec3& eye,
                     const std::function<void(const fitzel::Mesh&, const fitzel::AssetId&, bool)>& draw) const;
    // Where the vegetation must leave room (x, z, radius) and keep bare: the
    // game's buildings and sites. `vegRevision` changes when they do.
    int vegRevision() const { return m_vegRevision; }
    std::vector<glm::vec3>      clearings() const;
    std::vector<cityplan::Bare> bare() const;
    // Ground height under a plot (cached on the plot when first asked).
    float groundOf(const Plot& p) const;

private:
    struct CellKey {
        int town = 0, grown = 0, cx = 0, cz = 0;
        bool operator<(const CellKey& o) const {
            return std::tie(town, grown, cx, cz) < std::tie(o.town, o.grown, o.cx, o.cz);
        }
    };
    CellKey keyOf(const Plot& p) const;
    void    refreshCell(const CellKey& k);
    void    takeChunk(int town, int chunk);
    void    refreshRoads();
    void    rebuildSites(std::vector<MaterialDef>& materials);
    std::vector<int> layRoadFor(Street& s);   // its roads' RoadSet ids
    void    teardown();   // end() without the save

    bool         m_active = false;
    CitySystem*  m_towns  = nullptr;
    RoadSet*     m_roads  = nullptr;
    std::string  m_game, m_slot;
    CitySystem   m_cells;
    std::map<CellKey, int> m_cellIds;          // -> rule id in m_cells
    std::set<CellKey>      m_dirtyCells;
    // Chunks of the towns taken over: (town index, chunk); `pending` until
    // their cells are all derived and the town's chunk can be hidden.
    std::set<std::pair<int, int>> m_taken, m_pending;
    // The building sites: one merged mesh per material, re-made when a site
    // moves on a stage.
    city::District            m_sitesDistrict;
    std::vector<fitzel::Mesh> m_siteMeshes;
    std::uint64_t             m_sitesKey = 0;
    civic::Palette            m_civic;
    bool                      m_hasPalette = false;
    int  m_vegRevision = 0;
    int  m_lastRevision = -1;
    int  m_lastMonth = -1;
    bool m_laidStreets = false;
    std::vector<int> m_rebuiltRoads;   // RoadSet ids the streets' builds re-lofted
    // The textures a fresh road starts with (4K asphalt and its grain ...),
    // held while the game runs: a new road decodes them in its constructor and
    // drops them at once for the town's look, and the asset cache only
    // remembers what someone holds -- 0.8 s a street otherwise.
    std::vector<std::shared_ptr<fitzel::Texture>> m_roadTextures;
};

} // namespace citygame

// Makes a scene a city game: in Play, with an RTS camera as the view, its real
// place's towns are taken over (citygame::Scene) and the HUD and tools come up
// (CityGameUi). One per scene; the entity it sits on is only its holder.
class CityGameComponent : public ComponentBase {
public:
    std::string slot;                 // the save's name ("" = the scene's)
    float       startMoney = 1500000.0f;
    int         startYear  = 2027;

    std::unique_ptr<ComponentBase> clone() const override {
        return std::make_unique<CityGameComponent>(*this);
    }
    const char* typeId() const override { return "cityGame"; }
    const char* displayName() const override { return "City game"; }
    const std::vector<Property>& props() const override { return properties(); }
    static const std::vector<Property>& properties();
};
