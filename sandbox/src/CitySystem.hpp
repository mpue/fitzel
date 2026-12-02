#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>

#include <fitzel/graphics/Mesh.hpp>

#include "CityPlan.hpp"

class RoadSet;
namespace fitzel { struct TerrainEditField; }

// Every town in the scene (see CityPlan.hpp for what a town is), the way
// RiverSystem holds every watercourse: the rules are the scene data, the built
// towns are derived from them and never saved.
//
// Two things happen to a town, and they are deliberately separate calls:
//   * layStreets() puts its street grid into the RoadSet as ordinary roads,
//     tagged with the town's id, replacing whatever that town laid before. The
//     caller then Builds the roads (the terrain corridor is a build-sized job).
//   * update() re-derives the buildings of every town marked dirty -- on a rule
//     edit, and whenever the ground or the roads under a town moved.
class CitySystem {
public:
    CitySystem() = default;
    ~CitySystem();
    CitySystem(const CitySystem&) = delete;
    CitySystem& operator=(const CitySystem&) = delete;

    std::vector<cityplan::Rule> towns;

    // --- Scene hooks, set once by main ---------------------------------------
    std::function<float(float, float)>                groundAt;
    std::function<bool(float, float)>                 isWater;
    // Every road in the scene as the derive step measures against.
    std::function<std::vector<cityplan::RoadLine>()>  roadLines;
    // An imported model's bounds, for standing it on a block (see CivicSlot).
    std::function<bool(const std::string&, glm::vec3&, glm::vec3&)> modelBounds;
    // A texture by GUID: a palette that names one (the pavement's slabs) gets
    // its pixels loaded here.
    std::function<std::shared_ptr<fitzel::Texture>(const fitzel::AssetId&)> loadTexture;

    // Metres from the eye at which a chunk of town stops being drawn.
    float range = 1600.0f;

    // --- The list ------------------------------------------------------------
    // Append `r` with a fresh id; returns its index.
    int  add(cityplan::Rule r);
    // Drop town `i` (its streets are the caller's: see removeStreets).
    void erase(int i);
    int  count() const { return static_cast<int>(towns.size()); }

    // --- Deriving --------------------------------------------------------------
    void markDirty();          // every town: the ground or the roads moved
    void markDirty(int i);
    // Re-derive whatever is dirty and upload it. Once a frame, before the
    // material list goes to the GPU: the palettes are find-or-created in it.
    void update(std::vector<MaterialDef>& materials);

    struct Built {
        cityplan::Town            town;
        std::vector<fitzel::Mesh> meshes;   // parallel to town.district.batches
        bool                      dirty = true;
        double                    ms = 0.0; // last derive, for the panel
        // Async only: the job out for it (0 = none), and whether a derive has
        // ever been put in place -- until then it draws nothing.
        std::uint64_t             inflight = 0;
        bool                      shown = false;
    };
    const std::vector<Built>& built() const { return m_built; }
    // Changes whenever any town was derived anew (for what follows the towns,
    // like the traffic on their streets).
    int revision() const { return m_revision; }

    // Every imported model standing on a block within `range` of `eye`.
    void forEachModel(const glm::vec3& eye,
                      const std::function<void(const std::string&, const glm::mat4&)>& fn) const;
    // Draw every chunk within `range` of `eye`: the mesh (world space, identity
    // model matrix), the material it wears, and whether it casts shadows.
    void forEachDraw(const glm::vec3& eye,
                     const std::function<void(const fitzel::Mesh&, const fitzel::AssetId&,
                                              bool castsShadow)>& draw) const;
    // The solid parts, for Play's static colliders.
    void forEachCollider(const std::function<void(const city::Piece&)>& fn) const;
    // Where the forest must leave room: (x, z, radius) per building.
    std::vector<glm::vec3> clearings() const;
    // ...for one town only.
    std::vector<glm::vec3> clearings(int i) const;
    // How far from a street's centreline a town's pavement reaches (0 = no town
    // paves): the grass has to stay out of that, or it grows through the slabs.
    float kerbReach() const;
    // The towns' paved plots -- forecourts, car parks, yards, the apron round a
    // tower: no grass there either (see cityplan::Bare).
    std::vector<cityplan::Bare> bareGround() const;
    // The traffic-signal lamp materials and how bright each is at clock `t`
    // (seconds): kSignalGlow when lit, 0 when dark. The caller sets that on
    // the frame's GPU material -- the library's own stays dark, so a saved
    // project does not change with the moment it was saved in.
    void forEachSignalLamp(double t,
                           const std::function<void(const fitzel::AssetId&, float)>& fn) const;
    // What lights up after dark: the houses' lit-window materials
    // (cityplan::Palettes::houseGlassLit), the shops' and the cinema's
    // lettering. They glow at their library strength after dark; the caller
    // scales the frame's copy by how dark it is, as for the street lamps.
    const std::vector<fitzel::AssetId>& litWindows() const { return m_litWindows; }

    // --- Streets -----------------------------------------------------------------
    struct Laid {
        std::vector<int> removed, added;   // RoadSet ids, for the undo step
        int streets = 0, bridges = 0, breaks = 0;
    };
    // Replace town `i`'s streets in `roads` with a fresh set from its rule.
    // Requests a road Build (see buildRequested).
    Laid layStreets(int i, RoadSet& roads);
    // Take every road carrying `townId` out of the scene; returns their ids. If
    // that would leave the set without a living road, an empty one is added
    // first (appended to `added`, when given).
    std::vector<int> removeStreets(int townId, RoadSet& roads,
                                   std::vector<int>* added = nullptr);
    // How many living roads carry `townId`.
    int  streetCount(int townId, const RoadSet& roads) const;

    // Roads that just left the scene (a re-lay, a deleted town, an undo) and
    // whose graded corridor has to be given back before the next Build -- or
    // the old street stays behind as a trench beside the new one. Queued here
    // because CitySystem does not own the terrain; main drains the queue with
    // releaseRetired() right before it Builds.
    void retire(const std::vector<int>& roadIds);
    // Give back the ground of every queued road that is still out of the scene
    // (one brought back by an undo in the meantime is skipped -- the Build
    // re-cuts it). `keep` is what another system owns in a cell (the rivers'
    // bed). False when no cell changed; [outMin,outMax] covers every change.
    bool releaseRetired(RoadSet& roads, fitzel::TerrainEditField& edit,
                        const std::function<float(std::int64_t)>& keep,
                        glm::vec2& outMin, glm::vec2& outMax);

    // The roads want a Build (streets laid, or an undo put streets back or took
    // them away). main polls this once a frame and runs its Build.
    void requestBuild() { m_buildRequest = true; }
    bool consumeBuildRequest() { const bool b = m_buildRequest; m_buildRequest = false; return b; }

    // --- Buildings taken away a chunk at a time (the city game) ------------------
    // A town's chunk hidden here is not drawn, its models and colliders left out
    // too: its buildings -- only they, see cityplan::buildingChunk -- are gone
    // from the picture and its streets stay. Nothing is re-derived for it, and
    // the hidden set is not saved: whoever hides a chunk shows what stands
    // there now some other way (the game's own cells).
    void hideChunk(int townId, int chunk)       { m_hidden.insert({townId, chunk}); }
    void showChunk(int townId, int chunk)       { m_hidden.erase({townId, chunk}); }
    void showAllChunks()                        { m_hidden.clear(); }
    bool chunkHidden(int townId, int chunk) const { return m_hidden.count({townId, chunk}) != 0; }

    // --- Deriving off this thread ---------------------------------------------------
    // With `async` on, update() hands the dirty towns to worker threads instead
    // of deriving them in place, and puts each one in when it comes back (the
    // old one drawing until then), so a change never stalls the frame. The hooks
    // are then called from those threads: groundAt and isWater must be safe for
    // that (terrainHeight on a copy of the settings is, and so are the rivers'
    // reads while nobody edits them); roadLines and modelBounds are asked here
    // and their answers handed over -- the roads cut to what is near the town.
    // For the city game's cells; the editor's towns stay synchronous.
    bool async   = false;
    int  workers = 4;
    // Houses shared by every derive this system runs (see cityplan::ProtoCache).
    // Only for towns that all build the same houses.
    std::shared_ptr<cityplan::ProtoCache> protos;
    // Held: derives that come back wait (uploaded, not drawn) until released,
    // so towns that must change together change in the same frame.
    bool hold = false;
    // Anything queued, out or waiting to be put in place.
    bool busy() const;
    // Everything asked for is back -- uploaded, and put in place unless held.
    bool settled() const;
    // Town `i` has been derived and put in place at least once.
    bool shown(int i) const;

    // --- Undo --------------------------------------------------------------------
    struct Snapshot {
        std::vector<cityplan::Rule> towns;
        int nextId = 1;
        bool operator==(const Snapshot& o) const { return nextId == o.nextId && towns == o.towns; }
    };
    Snapshot snapshot() const { return {towns, m_nextId}; }
    void     restore(const Snapshot& s);

    // --- Scene persistence -------------------------------------------------------
    void save(nlohmann::json& j) const;
    void load(const nlohmann::json& j);
    void clear();

private:
    void sync();   // m_built parallel to towns
    void updateAsync(std::vector<MaterialDef>& materials);
    void startWorkers();
    void stopWorkers();

    struct Job {
        int                 townId = 0;
        std::uint64_t       token  = 0;
        cityplan::Rule      rule;
        cityplan::Palettes  pal;
        cityplan::Context   ctx;
    };
    struct Result {
        int                 townId = 0;
        std::uint64_t       token  = 0;
        cityplan::Town      town;
        std::vector<fitzel::Mesh> meshes;   // uploaded here, once it is back
        double              ms = 0.0;
        bool                uploaded = false;
    };
    std::vector<std::thread> m_threads;
    mutable std::mutex       m_jobMutex;
    std::condition_variable  m_jobCv;
    std::deque<Job>          m_jobs;
    std::vector<Result>      m_results;     // back from the workers (under m_jobMutex)
    std::vector<Result>      m_waiting;     // uploaded, held (this thread only)
    int                      m_running = 0; // jobs a worker is on
    bool                     m_quit = false;
    std::uint64_t            m_nextToken = 1;
    std::set<std::pair<int, int>> m_hidden;

    std::vector<Built> m_built;
    int                m_nextId = 1;
    bool               m_buildRequest = false;
    std::vector<int>   m_retired;   // road ids whose corridor is to be given back
    civic::Palette     m_civic;     // the last civic palette a derive used (signal lamps)
    std::vector<fitzel::AssetId> m_litWindows;   // ...and its houses' lit glass
    int                m_revision = 0;  // bumped whenever a town re-derives
    bool               m_hasCivic = false;
};
