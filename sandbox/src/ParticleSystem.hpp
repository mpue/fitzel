#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include <fitzel/graphics/InstancedMesh.hpp>
#include <fitzel/graphics/Shader.hpp>
#include <fitzel/graphics/Texture.hpp>
#include <fitzel/rhi/Types.hpp>

#include "FrameRender.hpp"

namespace fitzel { class AssetDatabase; class RenderTarget; }
class ParticleComponent;
struct Entity;

// General-purpose particle emitters, attached to scene objects.
//
// The sandbox already had a handful of hard-wired effect layers -- rain, boat
// spray, skid marks, contrails -- each with its own pool, shader and rules. Those
// stay: they know things about their effect that no general system should have to
// (spray knows about the waterline, skid marks about tyre slip). This is the
// other half: an emitter the AUTHOR configures, on any object, for the effects a
// track needs and the engine cannot guess -- engine exhaust, sparks off a barrier,
// steam from a vent, dust, embers, snow.
//
// The definition lives on the entity as a ParticleComponent, so it is edited in
// the Inspector, saved with the scene and copied with a prefab like anything
// else. What lives here is the simulation and the draw.
//
// Drawing is one instanced quad per particle, corners from gl_VertexID, oriented
// to the camera in the vertex shader (see particle.vert). Unlit on purpose:
// particles are their own light in every engine that does this well, and running
// them through the lit pass would cost shadow lookups per fragment for something
// that is mostly transparent.
class ParticleSystem : public RendererBase {
public:
    ParticleSystem() = default;
    ~ParticleSystem();
    ParticleSystem(const ParticleSystem&) = delete;
    ParticleSystem& operator=(const ParticleSystem&) = delete;

    // Load the shader and build the instance buffer. Needs a live device;
    // returns false if the shader failed to compile (the system then draws
    // nothing rather than taking the frame down).
    bool init();
    bool ready() const { return m_ready; }

    // Advance every emitter in `entities` by `dt` and retire what has expired.
    // Emitters whose entity is deactivated stop emitting but keep integrating,
    // so switching one off lets its last puff finish rather than deleting it
    // mid-air. `assetDb` resolves sprite names (cached, so this is cheap).
    void update(std::vector<Entity>& entities, float dt,
                fitzel::AssetDatabase& assetDb);

    // Draw every live particle. Depth-tested against the scene but never writing
    // depth -- transparent sprites that wrote depth would erase each other.
    void draw(const FrameContext& ctx) override { draw(ctx, nullptr); }
    // ...with the target being drawn into, whose depth soft emitters fade
    // against (copied first: a target cannot be read while it is drawn to). It
    // is bound again afterwards. Null draws every emitter hard.
    void draw(const FrameContext& ctx, const fitzel::RenderTarget* scene);

    // Drop every particle without touching the emitters' settings. For Play
    // starting or stopping, where the world is rebuilt and last session's smoke
    // should not still be hanging in the air.
    void clear() { m_pools.clear(); m_wet.clear(); }

    // How wet the water of emitters that wet has made object `entityId` (0..1;
    // see WetComponent). Soaked and dried in update(); Play starts dry.
    float wetness(int entityId) const;

    int  liveCount() const;
    int  emitterCount() const { return static_cast<int>(m_pools.size()); }

    // Restart one emitter's cycle: replays its burst and reopens a finished
    // one-shot. The Inspector's Play button, and what a script would call to fire
    // an effect on cue.
    void restart(int entityId);

    // The craft an emitter takes its speed from: the Glider or Opponent on this
    // entity or on the nearest ancestor that has one. Fills `topSpeed` with that
    // craft's own maximum and `name` with what it found; returns false when the
    // emitter is not mounted on a craft at all (speed glow then does nothing).
    //
    // Public because the Inspector shows what it found: an emitter whose glow
    // silently never moves because it is parented to the wrong thing is a bad
    // half-hour, and one line of text prevents it.
    static bool speedSource(const std::vector<Entity>& entities, const Entity& e,
                            float& topSpeed, std::string& name);

    // What one draw needs, gathered per emitter during update so draw() does no
    // scene walking of its own.
    struct Batch {
        std::shared_ptr<fitzel::Texture> tex;
        bool  additive = false;
        float stretch  = 0.0f;
        int   cols = 1, rows = 1;  // the sprite sheet (frames read along the rows)
        float aspect = 1.0f;       // quad width over height
        float soft   = 0.0f;       // metres of fade into the scene behind
        std::vector<float> data;   // packed instances
        float depth = 0.0f;        // distance to the camera, for back-to-front order
    };
    // This frame's draws, for the path tracer (WorldTrace.cpp): kStride floats a
    // particle -- pos3, size (the height), rot, rgba (linear, unlit), vel3,
    // frame (fractional: blended with the next), mirrored (0/1).
    static constexpr int kStride = 14;
    const std::vector<Batch>& batches() const { return m_batches; }

private:
    struct Particle {
        glm::vec3 pos{0.0f}, vel{0.0f};
        float life = 0.0f, life0 = 1.0f;
        float size0 = 1.0f;      // per-particle size roll, applied to the curve
        float rot = 0.0f, spin = 0.0f;
        float frame0 = 0.0f;     // where in the sprite sheet it starts
        float phase  = 0.0f;     // its own turbulence
        bool  flip   = false;    // mirrored left to right
    };
    // One emitter's live state. Keyed by entity id rather than held on the
    // component, so a component that is copied (prefab, undo, Play's snapshot)
    // does not carry a cloud of particles with it.
    struct Pool {
        std::vector<Particle> parts;
        float emitAccum = 0.0f;  // fractional particles owed at the current rate
        float cycleT    = 0.0f;  // seconds into the current emission cycle
        bool  burstDone = false;
        bool  seen      = false; // still has an entity this frame
        glm::vec3 lastPos{0.0f};
        bool  havePos = false;
        // Which frame `parts` are stored in. Tracked rather than assumed, so
        // flipping World space in the Inspector converts the live cloud instead
        // of reinterpreting local coordinates as world ones and flinging it to
        // the origin.
        bool  storedLocal = false;
    };


    std::unordered_map<int, Pool> m_pools;
    std::unordered_map<int, float> m_wet;   // soaked objects by entity id (absent = dry)
    std::vector<Batch>            m_batches;
    // Sprite cache: a name resolved once, not once per frame per emitter.
    std::unordered_map<std::string, std::shared_ptr<fitzel::Texture>> m_sprites;

    fitzel::Shader        m_shader;
    fitzel::InstancedMesh m_mesh;
    bool                  m_ready = false;
    // The scene's depth, copied for soft emitters (see draw).
    fitzel::rhi::FramebufferHandle m_depthFbo;
    fitzel::rhi::TextureHandle     m_depthTex;
    int  m_depthW = 0, m_depthH = 0;
    bool m_depthStencil = false;
};
