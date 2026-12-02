#pragma once

#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

struct Entity;
class CameraComponent;
// The multishot camera's running edit, kept per camera below. Forward-declared
// rather than included: MultiShot.hpp includes THIS header for the pose type, so
// including it back would be a cycle -- and nothing here needs its innards.
namespace multishot { class Director; }

// The scene's cameras: every entity carrying a CameraComponent, resolved once a
// frame into the pose it looks from.
//
// WHY THIS EXISTS. The sandbox grew up around a single fitzel::Camera that
// everyone wrote into -- the editor's fly camera, the FPS walk, the showroom, the
// path recorder, an active Camera entity, and the racing sim's chase cam, which
// set the camera's position and angles from inside the flight model. That works
// exactly as long as there is one eye. The moment a second view is wanted, every
// one of those writers has to be told which camera it is writing to, and the
// flight model -- which has no business knowing what a viewport is -- has to be
// handed one. Split screen died on that.
//
// So the ownership is turned around: a camera is an ENTITY, the sim moves only
// the craft, and this computes where each camera ends up. A view is then a
// camera entity, two views are two camera entities, and nothing in the sim
// changes to get from one to the other.
//
// WHOSE CAMERA IT IS, IS THE HIERARCHY'S ANSWER. A follow camera trails its
// parent -- hang one on a craft and it is that craft's camera. There is no target
// field to point somewhere else, and no seat number: the object that owns the
// camera is the object it hangs on. Two craft with a camera child each are two
// players, without anything anywhere having to decide which is which.
namespace camerasys {

// Where a camera looks from this frame. A basis rather than yaw/pitch, because
// yaw/pitch cannot express a camera rolled with a craft going round a loop.
struct Pose {
    glm::vec3 position{0.0f};
    glm::vec3 front{0.0f, 0.0f, -1.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    float     fov = 60.0f;
};

// A follow camera's settings, lifted off the component so a shot can also be
// asked for around an object that carries NO camera of its own -- watching a
// rival, whose craft the author never hung an eye on. Same numbers, same names.
struct FollowShot {
    glm::vec3 offset{0.0f, 3.0f, -9.0f}; // where the eye sits, in the target's frame
    float lookHeight = 1.4f;
    float stiffness  = 5.0f;
    float rollWith   = 0.0f;
    float fov        = 60.0f;
};

class CameraSystem {
public:
    CameraSystem();
    ~CameraSystem();
    CameraSystem(const CameraSystem&) = delete;
    CameraSystem& operator=(const CameraSystem&) = delete;

    // Terrain height under (x, z), for the multishot camera's ground clearance.
    // Handed in rather than looked up, because this knows about entities and
    // poses and has no business knowing what a terrain streamer is. Optional: a
    // scene with no ground simply gets the subject-relative floor.
    void setGround(std::function<float(float, float)> ground);

    // Resolve every camera entity in the scene, easing follow cameras toward
    // where they want to be over `dt` seconds of render time.
    //
    // THE RENDER CLOCK, NOT THE SIM CLOCK, and that is not the usual mistake.
    // What this smooths is a pose that has ALREADY been interpolated for this
    // frame: the craft moves a little every frame, whatever the fixed step is
    // doing underneath. Easing in whole sim steps instead means the camera
    // catches up in one, two or (on a fast frame) no portions while the craft
    // slides on smoothly -- and that unevenness reads as the craft hopping in
    // frame, which is exactly what it looked like.
    //
    // The reason a render-clock rate is usually wrong -- that it makes the
    // result depend on the frame rate -- is dealt with by the smoothing itself:
    // 1 - exp(-rate * dt) is the exact solution of the same exponential decay
    // over dt, so a camera catches up by the same fraction per SECOND on any
    // machine. (The naive rate * dt is what would drift.)
    //
    // Call AFTER whatever moves the scene (sim, physics, scripts, animation) and
    // before the frame is drawn, or every camera trails by one frame.
    void update(const std::vector<Entity>& entities, float dt);

    // The pose of camera entity `id`, or false if it has no camera component,
    // was not resolved this frame, or is not active.
    bool pose(int id, Pose& out) const;

    // Mouse travel (pixels, +y = up, as Input reports it) for orbit camera `id`,
    // taken by the next update(). Only the camera that is the VIEW is steered --
    // two orbit cameras in a scene must not both swing with one mouse -- so the
    // caller says which one that is. Ignored by any camera not orbiting.
    void steer(int id, glm::vec2 mouseDelta);

    // A script framing the orbit cameras differently for one frame
    // (game.orbitFrame) -- aiming over the shoulder. `weight` 0..1 blends from
    // the authored shot to this one: `dist` metres from the pivot, the pivot
    // moved `side` metres to the camera's right and `up` metres up, the view
    // narrowed to `fov` degrees (0 = keep each). The mouse turns slower by the
    // factor the view narrowed, so aiming is no twitchier than walking. Taken by
    // the next update() and then forgotten: a script asks every frame, and one
    // that stops -- or fails -- hands the view straight back.
    struct OrbitFrame {
        float weight = 0.0f, dist = 0.0f, side = 0.0f, up = 0.0f, fov = 0.0f;
    };
    void frameOrbit(const OrbitFrame& f) { m_frame = f; }

    // What the person at the keyboard did to RTS camera `id` this frame, taken
    // by the next update() -- the strategy camera's steer(). Only the camera
    // that is the view gets any, for the same reason as steer(). Every number
    // is already this frame's share (the caller multiplies by dt), so a frame
    // that is twice as long pans twice as far and the speed is per second.
    struct RtsInput {
        glm::vec2 pan{0.0f};  // x = to the view's right, y = forward; 1 = one second's pan
        float     zoom = 0.0f; // wheel notches; + = closer
        float     turn = 0.0f; // radians the view turns to the right
        float     tilt = 0.0f; // radians it leans further down
        bool      home = false; // back to the opening shot
    };
    void rtsInput(int id, const RtsInput& in);

    // Where an RTS camera looks: the point on the ground, its distance from the
    // eye, the eye's angle round the focus (radians, counted as the orbit camera
    // counts it: 0 = the eye on the +Z side looking along -Z, growing as the
    // view turns left) and how far below the horizon it looks. What it is easing toward, not
    // what is on screen this frame -- a script asking "where is the view going"
    // wants the answer the next frames will give. False if `id` is not an RTS
    // camera that was resolved this frame.
    struct RtsView {
        glm::vec3 focus{0.0f};
        float     dist  = 0.0f;
        float     yaw   = 0.0f;
        float     pitch = 0.0f;
    };
    bool rtsView(int id, RtsView& out) const;
    // Send RTS camera `id` to look at (x, z) from `dist` metres, heading `yaw`
    // (game.rtsFocus: the minimap click, "jump to the selected unit"). A
    // negative dist keeps the zoom, a NaN yaw the heading. It eases there like
    // any other move, and it is kept until the camera next updates, so one asked
    // for before the opening shot stood up still lands. Whether `id` IS an RTS
    // camera is the caller's to know (the entity says); false only for id < 0.
    bool rtsFocus(int id, float x, float z, float dist, float yaw);

    // The shot a follow camera with these settings would give around `target`
    // this frame -- for an object with no camera of its own, which is what
    // watching a rival is. Every camera entity goes through this same routine, so
    // spectating cannot drift into looking like a different game.
    //
    // `key` names the smoothing state (the eye eases, so it has to remember where
    // it was). Pass a NEGATIVE key: camera entity ids are non-negative and the two
    // must not collide. State under a negative key is the caller's to keep --
    // update() will not tidy it away as it does a camera entity's, because there
    // is no entity that could have gone missing. reset() drops it.
    Pose follow(int key, const Entity& target, const FollowShot& shot, float dt);

    // Forget every camera's smoothed position. For Play start/stop and scene
    // loads: a camera that kept its eased eye across a restart would swoop in
    // from wherever the last run left it. Multishot cameras go back to shot one,
    // for the same reason: a take starts at the top.
    void reset();

    // The running shot of multishot camera `id`, or nullptr if it has none this
    // frame. The inspector reads it to say what is on screen and to cut; nothing
    // in the frame needs it.
    ::multishot::Director*       director(int id);
    const ::multishot::Director* director(int id) const;

private:
    // A follow camera's smoothed eye. Kept here rather than on the component
    // because it is live state, not authored state -- the same reason particle
    // pools live in ParticleSystem: a prefab, an undo step or Play's snapshot
    // copies the component around, and none of them should drag a camera's
    // easing history along.
    struct Chase {
        glm::vec3 eye{0.0f};
        glm::vec3 front{0.0f, 0.0f, -1.0f};
        // Where the craft was when `eye` was last written. The easing runs on the
        // eye's OFFSET FROM THE CRAFT, so it needs the anchor that offset was
        // measured against -- see the note on the smoothing in CameraSystem.cpp.
        glm::vec3 anchor{0.0f};
        bool      seeded = false;   // false = snap on the first frame, don't ease
    };

    // An orbit camera's angles round its pivot (see CameraComponent::orbitMouse).
    // Live state for the same reasons as Chase.
    struct Orbit {
        float     yaw   = 0.0f;     // radians; 0 = the eye on the pivot's +Z side
        float     pitch = 0.0f;     // radians above the pivot's horizon
        float     dist  = 0.0f;     // metres from the pivot
        glm::vec2 pending{0.0f};    // mouse travel since the last update
        bool      seeded = false;   // false = take the authored angle first
    };
    Pose orbit(int key, const Entity& target, const FollowShot& shot, float degPerPixel);

    // An RTS camera's live state (see CameraComponent's RTS section): where it
    // is going (`want`) and where it is this frame (`now`), eased apart so a
    // jump of the focus glides instead of cutting. Live state for the same
    // reasons as Chase.
    struct RtsShot {
        glm::vec2 focus{0.0f};   // the point on the ground (x, z)
        float     dist = 0.0f;   // metres from the eye
        float     yaw  = 0.0f;   // radians; 0 = the eye on the focus's +Z side
        float     tilt = 0.0f;   // radians on top of the zoom's own pitch
    };
    struct Rts {
        RtsShot  want, now, home;  // home = the opening shot (the Home key)
        float    ground = 0.0f;    // eased ground height under the focus
        float    wantPitch = 0.0f; // the pitch `want` comes to (for rtsView)
        RtsInput pending;          // input since the last update
        // A script's rtsFocus, kept until the next update: asked for before the
        // camera has stood up its opening shot (a script's start()), it must
        // land on top of that shot rather than be wiped by it.
        bool      go = false;
        glm::vec2 goFocus{0.0f};
        float     goDist = -1.0f, goYaw = 0.0f;
        bool      goTurn = false;
        bool      seeded = false;  // false = stand up the opening shot first
        // The transform the opening shot was read from. Moved (dragged in the
        // editor, Align to view) before anyone steered it, the camera opens anew
        // from where it now stands -- so Look through follows the gizmo. Once
        // steered, the view is the player's and the transform no longer counts.
        glm::vec3 seedPos{0.0f}, seedFront{0.0f};
        bool      steered = false;
    };
    Pose rts(int key, const std::vector<Entity>& entities, const Entity& e,
             const CameraComponent& cc, float dt);
    float groundAt(float x, float z) const { return m_ground ? m_ground(x, z) : 0.0f; }

    std::unordered_map<int, Chase> m_chase;  // camera entity id -> eased state
    std::unordered_map<int, Orbit> m_orbit;  // orbit camera id -> its angles
    std::unordered_map<int, Rts>   m_rts;    // RTS camera id -> its shot
    std::unordered_map<int, Pose>  m_pose;   // camera entity id -> this frame
    // Multishot cameras' running edits, kept for the same reason as m_chase and
    // swept the same way. Behind a pointer so this header does not have to drag
    // the whole director into everything that includes a camera.
    std::unordered_map<int, std::unique_ptr<::multishot::Director>> m_shots;
    std::function<float(float, float)> m_ground;
    OrbitFrame m_frame;   // this frame's script framing (frameOrbit)
};

} // namespace camerasys
