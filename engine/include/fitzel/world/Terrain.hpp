#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

#include "fitzel/graphics/Mesh.hpp"

namespace fitzel {

// --- A measured ground ---------------------------------------------------------
// The ground of a real place (the world generator's "Real place": an elevation
// model fetched for a piece of map), in place of the noise. Two grids: `fine`
// over the planned area, `coarse` -- much bigger, much cheaper -- around it, so
// the mountains seen from the valley are the valley's own. Past the coarse grid
// the noise comes back in, on top of the coarse grid's edge height, over `fade`
// metres: the land runs on as land of the same kind rather than ending.
//
// Immutable once built and shared by pointer: every TerrainSettings copy (the
// streamer's jobs, the far terrain's, the planner's snapshot) carries the same
// grid for the price of a pointer. `id` is what a scene file saves; the grid
// itself is written once beside it (see registerHeightfield).
struct TerrainHeightfield {
    struct Level {
        int   nx = 0, nz = 0;
        float x0 = 0.0f, z0 = 0.0f;   // world XZ of sample (0, 0)
        float cell = 1.0f;            // metres between samples
        std::vector<float> h;         // row-major, x fastest

        bool  empty() const { return nx < 2 || nz < 2 || h.size() < static_cast<std::size_t>(nx) * nz; }
        // Bilinear, clamped to the grid's edge.
        float sample(float x, float z) const;
        // Metres from the nearest edge: > 0 inside, < 0 outside.
        float inside(float x, float z) const;
    };
    std::string id;
    Level fine, coarse;
    float blend = 250.0f;    // metres inside `fine` over which it eases into `coarse`
    float fade  = 3000.0f;   // metres past the outer grid over which the noise returns
    // What the grid's 0 is above sea level (m): the ground is stored relative to
    // the area's lowest point unless it has a sea. For display only.
    float elevationOffset = 0.0f;
};

// The heightfields a scene file refers to by id, so a component loaded from
// JSON (a scene, an undo step, a prefab) finds the grid it was saved with.
// Weak: a grid nobody uses any more goes. Thread-safe.
void registerHeightfield(const std::shared_ptr<const TerrainHeightfield>& hf);
std::shared_ptr<const TerrainHeightfield> findHeightfield(const std::string& id);

// Global terrain definition. Heights come from world-space noise (domain-warped
// fBm + ridged multifractal), so the field is continuous everywhere -- adjacent
// chunks tile seamlessly because they sample the same function.
struct TerrainSettings {
    float chunkSize   = 64.0f;  // world units per chunk side
    int   resolution  = 96;     // quads per side (vertices = resolution + 1)
    float heightScale = 14.0f;
    float frequency   = 0.012f;
    int   octaves     = 6;
    float lacunarity  = 2.0f;
    float gain        = 0.5f;
    float seed        = 0.0f;

    float ridgeScale    = 24.0f;
    float warpStrength  = 14.0f;
    float warpFrequency = 0.01f;

    // Large-scale variety: continents (lowland basins vs highlands), regional
    // roughness (plains vs rugged mountains) and plateaus.
    float continentAmp = 1.5f;    // strength of the big elevation swings
    float biomeFreq    = 0.0017f; // size of regions (lower = larger)
    float terrace      = 0.35f;   // 0..1 plateau/terracing amount

    // Epic-scale shaping. All default to a no-op, so scenes saved before these
    // existed (and the plain generator) look exactly as they did.
    float valleyDepth   = 0.0f;   // carve meandering valleys/canyons (world units)
    float peakSharpness = 1.0f;   // >1 pinches sharp alpine crests, <1 rounds peaks
    float reliefGain    = 1.0f;   // master vertical exaggeration of the whole relief

    // Island mask: turns the infinite field into a bounded landmass. islandRadius
    // 0 (the default) disables it entirely, so existing worlds are unchanged. When
    // > 0, a radial mask around (islandCenterX, islandCenterZ) sinks the terrain
    // below the sea beyond the island. islandShape: 0 = solid island, 1 = atoll
    // (a broken reef ring around a shallow lagoon).
    float islandRadius  = 0.0f;   // world units to the coast (0 = infinite field)
    float islandCenterX = 0.0f;
    float islandCenterZ = 0.0f;
    float islandShape   = 0.0f;   // 0 island, 1 atoll (float for uniform serialization)

    // Mountain backdrop: ranges that rise AROUND a valley and leave the valley
    // itself exactly as the generator above made it. The point is scale -- a
    // landscape a few hundred metres across reads as a garden until something
    // two kilometres high stands behind it -- without touching a single height
    // inside the part of the world that was sculpted, painted and planted.
    // backdropHeight 0 (the default) switches it off entirely.
    //
    // The valley is an ellipse around (backdropCenterX, backdropCenterZ):
    // backdropRadius along backdropAngle (degrees, 0 = +X), that times
    // backdropStretch across it. Its rim wanders by up to a third of the radius,
    // so the ranges come in as spurs and bays rather than a crater wall. Over
    // backdropWidth the ground rises through foothills to the full massif, whose
    // features are about backdropScale across.
    float backdropHeight  = 0.0f;
    float backdropRadius  = 1500.0f;
    float backdropWidth   = 2500.0f;
    float backdropCenterX = 0.0f;
    float backdropCenterZ = 0.0f;
    float backdropScale   = 3000.0f;
    float backdropStretch = 1.0f;
    float backdropAngle   = 0.0f;
    // The valley need not be a bowl: backdropOutlet (metres, 0 = closed) runs
    // it on along backdropAngle as a long, bending valley between the ranges,
    // narrowing as it goes and closed at the far end by the mountains -- the
    // view down a valley to ridge behind ridge. backdropLake (metres, 0 = none)
    // sinks its floor a third of the way down into a lake basin that deep.
    float backdropOutlet  = 0.0f;
    float backdropLake    = 0.0f;

    // A measured ground (see TerrainHeightfield): null = the noise alone.
    std::shared_ptr<const TerrainHeightfield> heightfield;
};

// Value equality, so a host can tell "these settings changed" without keeping a
// hash or trusting memcmp over a struct's padding.
inline bool operator==(const TerrainSettings& a, const TerrainSettings& b) {
    return a.chunkSize == b.chunkSize && a.resolution == b.resolution &&
           a.heightScale == b.heightScale && a.frequency == b.frequency &&
           a.octaves == b.octaves && a.lacunarity == b.lacunarity &&
           a.gain == b.gain && a.seed == b.seed &&
           a.ridgeScale == b.ridgeScale && a.warpStrength == b.warpStrength &&
           a.warpFrequency == b.warpFrequency &&
           a.continentAmp == b.continentAmp && a.biomeFreq == b.biomeFreq &&
           a.terrace == b.terrace && a.valleyDepth == b.valleyDepth &&
           a.peakSharpness == b.peakSharpness && a.reliefGain == b.reliefGain &&
           a.islandRadius == b.islandRadius && a.islandCenterX == b.islandCenterX &&
           a.islandCenterZ == b.islandCenterZ && a.islandShape == b.islandShape &&
           a.backdropHeight == b.backdropHeight && a.backdropRadius == b.backdropRadius &&
           a.backdropWidth == b.backdropWidth && a.backdropCenterX == b.backdropCenterX &&
           a.backdropCenterZ == b.backdropCenterZ && a.backdropScale == b.backdropScale &&
           a.backdropStretch == b.backdropStretch && a.backdropAngle == b.backdropAngle &&
           a.backdropOutlet == b.backdropOutlet && a.backdropLake == b.backdropLake &&
           a.heightfield == b.heightfield;
}

// The backdrop's contribution alone (0 inside the valley, and everywhere while
// backdropHeight is 0). terrainBaseHeight already includes it; this is for the
// ones who need to know how much of a height is mountain -- the far-field
// shading, which puts rock and snow on the ranges and not on the valley.
float terrainBackdrop(const TerrainSettings& settings, float worldX, float worldZ);
inline bool operator!=(const TerrainSettings& a, const TerrainSettings& b) {
    return !(a == b);
}

// The same settings with every value made usable: not-a-number and infinity
// replaced by the default, everything else held to a range the generator can
// work with (a chunk at least a metre and a grid of 2..512 quads, octaves
// 1..12, a peak sharpness above zero...). They arrive from scene files, and an
// unchecked one meant NaN meshes, an int overflow in the chunk grid or a
// length_error on the streaming worker -- std::terminate. The streamer applies
// it before every use; anyone else building from settings of unknown origin
// should too.
TerrainSettings sanitized(const TerrainSettings& s);

// --- Editable deformation layer -------------------------------------------
// A sparse grid of manual height offsets, sampled bilinearly and layered on top
// of the procedural terrain by terrainHeight(). A sculpt brush edits it. Cells
// are keyed by integer grid coordinate at `cell` spacing (world units), so only
// touched ground costs memory -- the terrain stays effectively infinite.
struct TerrainEditField {
    float cell = 1.0f;                              // grid spacing (world units)
    std::unordered_map<std::int64_t, float> deltas; // cell -> height offset

    bool  empty() const { return deltas.empty(); }
    float sample(float worldX, float worldZ) const; // bilinear; 0 where unedited

    static std::int64_t cellKey(int ix, int iz);

    // Sculpt operations over a circular world-space brush. `amount` is the step
    // applied this call; raise() uses it as a height delta (negative = lower),
    // flatten()/smooth() use it as a 0..1 blend rate toward the target/average.
    void raise  (glm::vec2 center, float radius, float amount);
    void flatten(const TerrainSettings& s, glm::vec2 center, float radius,
                 float amount, float target);
    void smooth (const TerrainSettings& s, glm::vec2 center, float radius,
                 float amount);

    // Carve a valley (or, with negative depth, raise a ridge) by pulling the
    // surface toward `depth` below the brush-centre ground with a smooth
    // cross-section. Digging never fills and raising never digs, so holding and
    // dragging cuts a continuous channel (or piles a continuous crest) that follows
    // the land. `rate` (0..1) is the blend applied this call.
    void carve  (const TerrainSettings& s, glm::vec2 center, float radius,
                 float rate, float depth);

    // Thermal erosion: over the brush disc, material on slopes steeper than the
    // talus angle slides to lower neighbours, weathering ridges into scree and
    // filling hollows. `rate` (0..1) scales how much moves per call; `iterations`
    // is the relaxation sweeps per call (holding the brush accumulates more).
    void erode  (const TerrainSettings& s, glm::vec2 center, float radius,
                 float rate, int iterations = 8);

    // Hydraulic erosion: `droplets` raindrops fall on the brush disc and each one
    // runs downhill, picking up sediment where it speeds up and dropping it where
    // it slows or climbs. Repeated showers cut branching gullies into slopes and
    // leave silt fans in the hollows below. Drops may run past the rim, so the
    // edit reaches a little beyond `radius` and fades out towards that edge; the
    // reach is returned for the caller's rebuild rectangle. `seed` places the
    // drops: the same seed on the same ground gives the same result.
    float rain  (const TerrainSettings& s, glm::vec2 center, float radius,
                 int droplets, std::uint32_t seed);

    // Stamp a procedural landform additively under the brush. `height` is the
    // peak offset in world units (negative digs the shape in instead); `shape`
    // selects the profile: 0 dome, 1 cone, 2 plateau/mesa, 3 crater, 4 ridge,
    // 5 mountain range (a rugged multi-peak crest). `rotation` (radians) orients
    // the ridge/range. Apply once per click, not held.
    void stamp  (glm::vec2 center, float radius, float height, int shape,
                 float rotation = 0.0f);

    // Pull the ground out under the brush, the way a proportional edit does: the
    // point at the centre moves by `amount` and the ground around it comes along,
    // less and less, out to the rim.
    //
    // It is not raise() with a different curve, even though the arithmetic looks
    // the same, because of how the CALLER uses it. raise() is a dab: it is meant
    // to be applied over and over while a button is held, and how high the ground
    // ends up depends on how long that was. This one is meant to be applied
    // ABSOLUTELY -- the caller keeps the total it has already put in and hands
    // over the difference -- so the ground follows the gesture instead of
    // accumulating from it, and a hand that wobbles up and down leaves nothing
    // behind but the height it stopped at.
    //
    // `falloff` shapes the skirt: 1 is the smooth bell every other brush here
    // uses, above that pulls a spike out of a small area, below that lifts a
    // broad shoulder that turns down sharply near the rim. Clamped at 0.5,
    // because below it the rim's own slope goes to infinity and the edit leaves a
    // visible ring where it stops.
    void pull   (glm::vec2 center, float radius, float amount, float falloff);

    // Roughen: add signed fBm noise under the brush to break up smooth ground.
    // `amount` scales the bump height this call; `frequency` sets the feature
    // size; `seed` decorrelates successive dabs so holding layers detail rather
    // than amplifying one fixed pattern.
    void roughen(glm::vec2 center, float radius, float amount, float frequency,
                 float seed);
};

// --- Editable texture-paint layer -----------------------------------------
// A sparse world grid of per-layer paint weights for the first four terrain
// texture layers, sampled bilinearly and baked into terrain vertices by
// buildMeshData. Zero everywhere unpainted, so the shader falls back to the
// automatic height/slope blend -- painting is a purely additive override.
struct TerrainPaintField {
    float cell = 1.0f;                                   // grid spacing (world units)
    std::unordered_map<std::int64_t, glm::vec4> weights; // cell -> paint (layers 0..3)

    bool      empty() const { return weights.empty(); }
    glm::vec4 sample(float worldX, float worldZ) const;  // bilinear; 0 where unpainted

    // Paint `layer` (0..3) up over a circular brush, pushing the other three down so
    // the painted layer comes to dominate. `amount` (0..1) is the step this call.
    void paint(glm::vec2 center, float radius, int layer, float amount);
    // Erase: fade all weights toward 0 over the brush (revert to the auto blend).
    void erase(glm::vec2 center, float radius, float amount);
};

// The global texture-paint snapshot buildMeshData bakes into terrain vertices.
// Same publish/read discipline as the edit snapshot. Treat null as "unpainted".
std::shared_ptr<const TerrainPaintField> terrainPaintSnapshot();
void setTerrainPaintSnapshot(std::shared_ptr<const TerrainPaintField> field);

// --- Is there a terrain at all? ---------------------------------------------
// The ground is an OBJECT the author places (the sandbox's Terrain component),
// so "this scene has no terrain" is a legitimate state -- and it has to mean
// something to everyone who asks the world how high the ground is, not just to
// the renderer. With no terrain present every height query answers 0 and the
// streamer holds no chunks, so an empty scene is genuinely empty instead of an
// invisible landscape that objects still snap to and cars still drive over.
// Defaults to true, so a host that never calls this behaves exactly as before.
// Thread-safe (worker threads query heights).
bool terrainPresent();
void setTerrainPresent(bool present);

// Pure procedural height, with no manual edits applied. Thread-safe.
float terrainBaseHeight(const TerrainSettings& settings, float worldX, float worldZ);
// ...the same whether or not the scene has terrain: the land these settings
// WOULD make. For a planner that has to see a landscape before it is put into
// the scene (the world generator's map); everything that asks where the ground
// IS asks terrainBaseHeight. Thread-safe.
float terrainShapeHeight(const TerrainSettings& settings, float worldX, float worldZ);

// The global deformation snapshot terrainHeight() layers on top. Mutex-guarded
// shared_ptr swap: the render thread publishes a new immutable field, worker
// threads (and everyone querying heights) read the current one. Never null after
// the first publish; treat null as "no edits".
std::shared_ptr<const TerrainEditField> terrainEditSnapshot();
void setTerrainEditSnapshot(std::shared_ptr<const TerrainEditField> field);

// World-space terrain height at (x, z) = procedural base + manual edits.
// Continuous and cheap enough to query (e.g. for placing objects on the ground,
// draping roads, scattering grass). Thread-safe.
float terrainHeight(const TerrainSettings& settings, float worldX, float worldZ);

// A 0..1 "moisture / lushness" field (independent low-frequency noise) for
// biome-dependent placement: lush valleys vs dry highlands. Thread-safe.
float terrainMoisture(const TerrainSettings& settings, float worldX, float worldZ);

// A single square tile of terrain, generated in world space (model = identity).
class TerrainChunk {
public:
    TerrainChunk() = default;

    // Build the CPU mesh data for a chunk. Pure/thread-safe -- no GL calls, so
    // it can run on a worker thread.
    static MeshData buildMeshData(const TerrainSettings& settings, glm::ivec2 coord);

    // Upload prebuilt data to the GPU (must run on the render thread).
    static TerrainChunk fromData(glm::ivec2 coord, const MeshData& data);

    // Convenience: build + upload in one go (render thread).
    static TerrainChunk generate(const TerrainSettings& settings, glm::ivec2 coord);

    const Mesh& mesh()  const { return m_mesh; }
    // The same ground drawn coarser: 0 is every vertex, 1 every second, 2
    // every fourth (the grid's own vertices -- a view, see chunkLodIndices).
    // For distance: a chunk three hundred metres off at full resolution is
    // triangles smaller than a pixel, in every pass that draws it.
    const Mesh& mesh(int lod) const;
    glm::ivec2  coord() const { return m_coord; }

    static constexpr int kCoarseLods = 2;

private:
    Mesh       m_mesh;                   // declared first: the views borrow its vertices
    Mesh       m_lod[kCoarseLods];
    glm::ivec2 m_coord{0};
};

// A chunk's triangles over its (n+1)^2 grid taking every `stride`-th vertex,
// plus the skirts hanging from its edges (buildMeshData appends their
// vertices after the grid: z=0, z=n, x=0, x=n edges, n+1 each).
std::vector<std::uint32_t> chunkLodIndices(int n, int stride);

// Streams an NxN grid of TerrainChunks around the viewer. Chunk geometry is
// built on a pool of worker threads and uploaded to the GPU on the render
// thread, so crossing chunk borders doesn't stall the frame.
class TerrainStreamer {
public:
    explicit TerrainStreamer(const TerrainSettings& settings, int radius = 4);
    ~TerrainStreamer();

    TerrainStreamer(const TerrainStreamer&)            = delete;
    TerrainStreamer& operator=(const TerrainStreamer&) = delete;

    // Queue generation for the ring around `cameraPos`, drop chunks that fell
    // out of range, and upload up to `maxUploads` finished chunks this frame.
    // Returns the number uploaded.
    int update(const glm::vec3& cameraPos, int maxUploads = 4);

    // The same for SEVERAL viewers at once: a ring around each, and a chunk is
    // kept while it is in range of any of them. Split screen needs this -- the
    // resident set is one ring around one point, so calling the single-viewer
    // form twice a frame would have each call throw away what the other just
    // loaded, and both players would drive through a hole.
    int update(const std::vector<glm::vec3>& viewers, int maxUploads = 4);

    // Discard everything and regenerate (e.g. after settings changed).
    void rebuild();

    // Terrain edits changed: rebuild the already-loaded chunks overlapping the
    // world-space rectangle [worldMin, worldMax] against the latest edit
    // snapshot. The old mesh keeps rendering until its replacement is ready, so
    // sculpting never punches a hole in the ground. Call after publishing the
    // new snapshot with setTerrainEditSnapshot().
    void editsChanged(const glm::vec2& worldMin, const glm::vec2& worldMax);

    // Is there ground to stream? A scene without a terrain object switches this
    // off: every chunk is dropped (so nothing draws) and update() does nothing
    // until it comes back. Kept separate from setTerrainPresent() above, which is
    // the same answer given to height queries -- a host sets both from one state.
    bool enabled() const { return m_enabled; }
    void setEnabled(bool on) {
        if (on == m_enabled) return;
        m_enabled = on;
        rebuild(); // off: drop every chunk; on: stream the ring back in
    }

    // View distance in chunks. Changing it streams the new ring in/out.
    int  radius() const { return m_radius; }
    void setRadius(int r) {
        r = (r < 1) ? 1 : r;
        if (r != m_radius) { m_radius = r; m_dirty = true; }
    }

    const std::vector<const TerrainChunk*>& visibleChunks() const { return m_visible; }

    const TerrainSettings& settings() const { return m_settings; }
    TerrainSettings&       settings()       { return m_settings; }

    float heightAt(float worldX, float worldZ) const {
        return terrainHeight(m_settings, worldX, worldZ);
    }

    int loadedChunkCount()  const { return static_cast<int>(m_chunks.size()); }
    // Is the chunk at chunk coordinate `c` built and drawn (not merely queued)?
    bool isLoaded(glm::ivec2 c) const { return m_chunks.count(key(c)) != 0; }
    int pendingChunkCount() const { return static_cast<int>(m_pending.size()); }

private:
    struct Job    { glm::ivec2 coord; TerrainSettings settings; std::uint64_t generation; std::uint64_t editVersion; };
    struct Result { glm::ivec2 coord; std::uint64_t generation; std::uint64_t editVersion; MeshData data; };

    static std::int64_t key(glm::ivec2 c);
    static glm::ivec2   coordOf(std::int64_t k);
    glm::ivec2 chunkCoordOf(const glm::vec3& pos) const;
    bool       inRange(glm::ivec2 c, glm::ivec2 center) const;
    // In range of ANY current viewer -- what decides whether a chunk is kept.
    bool       inRangeOfAny(glm::ivec2 c) const;
    void       refreshVisible();
    void       workerLoop();

    TerrainSettings m_settings;
    int             m_radius;
    bool            m_enabled = true;
    // One ring centre per viewer. Normally one; two while a split screen is up.
    std::vector<glm::ivec2> m_centers;
    bool            m_dirty = true;
    std::uint64_t   m_generation = 0;
    // The same number, for the workers: a job queued before the last rebuild()
    // is skipped rather than built. Without it every rebuild left its whole ring
    // in the queue, and dragging a terrain slider (a rebuild per frame) stacked
    // up tens of thousands of chunks nobody would ever draw -- all built, in
    // order, before the ground that was actually wanted.
    std::atomic<std::uint64_t> m_liveGeneration{0};

    std::unordered_map<std::int64_t, TerrainChunk> m_chunks;
    std::unordered_set<std::int64_t>               m_pending; // queued/in-flight
    std::vector<const TerrainChunk*>               m_visible;

    // Sculpt bookkeeping: which edit-field version a loaded chunk was built at,
    // and which loaded chunks still need a rebuild to catch up to it.
    std::uint64_t                                  m_editVersion = 0;
    std::unordered_set<std::int64_t>               m_editDirty;
    std::unordered_map<std::int64_t, std::uint64_t> m_chunkEdit;

    // Worker pool + job/result queues.
    std::vector<std::thread> m_workers;
    std::queue<Job>          m_jobs;
    std::queue<Result>       m_results;
    std::mutex               m_jobMutex;
    std::mutex               m_resultMutex;
    std::condition_variable  m_jobCv;
    std::atomic<bool>        m_stop{false};
};

} // namespace fitzel
