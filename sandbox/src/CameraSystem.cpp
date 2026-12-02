#include "CameraSystem.hpp"

#include <cmath>
#include <iterator>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Component.hpp"
#include "MultiShot.hpp"     // the multishot camera's director
#include "SandboxMath.hpp"   // sceneHeading()
#include "SceneGraph.hpp"    // compose() -- the scene's own Euler convention
#include "SceneTypes.hpp"

namespace camerasys {

namespace {

const Entity* findById(const std::vector<Entity>& entities, int id) {
    if (id < 0) return nullptr;
    for (const Entity& e : entities)
        if (e.id == id) return &e;
    return nullptr;
}

// An entity's world transform, composed from the LOCAL chain HERE AND NOW --
// not read out of the cached `center`/`rotation` the way everything else does.
//
// THIS IS WHY A CAMERA BOLTED TO A CRAFT JUDDERED. The cached world values are
// written by the scene-graph resolve, and that runs late in the frame, long
// after the cameras have been placed. The craft itself is fine either way: the
// flight model writes its own world transform directly, so it is already this
// frame's when a follow camera asks for it. Its CHILDREN are not -- their world
// is still the one the resolve derived LAST frame, from where the craft was
// then. So a camera parented into the cockpit sits one frame behind the craft
// it is screwed to.
//
// One frame behind is not a constant offset you could tune away. The gap is
// speed x the LAST frame's length, so it breathes with every long and short
// frame the compositor hands out: at 80 m/s with frames wandering between 8 and
// 35 ms, the craft swims back and forth by about two metres in front of an eye
// that is supposed to be rigidly attached to it -- and the eye is the steady
// thing, so what you see is the CRAFT juddering. That is why it gets looked for
// in the flight model, where it is not.
//
// Composing the chain gives exactly the numbers the resolve will write later
// this frame (local is the source of truth -- see SceneGraph.hpp), so the seat
// is where the craft is, to the bit.
glm::mat4 liveWorld(const std::vector<Entity>& entities, const Entity& e) {
    glm::mat4 m = scenegraph::compose(e.localCenter, e.localRotation, glm::vec3(1.0f));
    const Entity* p = findById(entities, e.parent);
    // Depth-capped: a cycle in the hierarchy is a bug somewhere else, but a hang
    // in here would be blamed on the camera.
    for (int depth = 0; p && depth < 64; ++depth) {
        m = scenegraph::compose(p->localCenter, p->localRotation, glm::vec3(1.0f)) * m;
        p = findById(entities, p->parent);
    }
    return m;
}

// The pose a transform looks from: -Z forward, +Y up, which is the convention
// the camera gizmo already draws its frustum along. Taken off the matrix rather
// than rebuilt from the Euler triple on purpose -- glm's quat(vec3) composes in
// a DIFFERENT order from the scene (see attitudeEuler), and the two disagree
// exactly when the camera is rolled, which in a cockpit is all the time.
void poseFrom(const glm::mat4& w, Pose& p) {
    p.position = glm::vec3(w[3]);
    const glm::vec3 f = -glm::vec3(w[2]);
    const glm::vec3 u =  glm::vec3(w[1]);
    if (glm::length(f) > 1e-6f) p.front = glm::normalize(f);
    if (glm::length(u) > 1e-6f) p.up    = glm::normalize(u);
}

} // namespace

// Out of line purely so the header can forward-declare multishot::Director: a
// unique_ptr member needs the full type where the destructor is written, and
// nowhere else.
CameraSystem::CameraSystem() = default;
CameraSystem::~CameraSystem() = default;

void CameraSystem::setGround(std::function<float(float, float)> ground) {
    m_ground = std::move(ground);
}

void CameraSystem::update(const std::vector<Entity>& entities, float dt) {
    m_pose.clear();

    for (const Entity& e : entities) {
        const auto* cc = e.components.get<CameraComponent>();
        if (!cc || !e.activeInHierarchy) continue;

        Pose p;
        p.fov = cc->fov;

        if (cc->mode == CameraComponent::Multishot) {
            // A multishot camera SHOOTS an object rather than riding one, so it
            // is the one camera that names its subject instead of reading it off
            // the hierarchy (see CameraComponent::shotTarget). The parent is the
            // fallback, so parenting one to a car still does the obvious thing.
            const Entity* subj = findById(entities, cc->shotTarget >= 0
                                                        ? cc->shotTarget : e.parent);
            // No subject means no shot. Left out of the frame's set exactly like
            // a follow camera with no parent: a camera that quietly starts
            // orbiting the world origin is worse than one that stops being a
            // view, because the second is visibly a mistake.
            if (!subj || !subj->activeInHierarchy) { m_shots.erase(e.id); continue; }

            multishot::Subject sub;
            sub.center = subj->center;
            sub.half   = subj->half;
            // The heading from the rotation, not from rotation.y -- the same trap
            // the chase camera fell into, and the same fix (see sceneHeading).
            sub.yaw    = sceneHeading(subj->rotation);

            multishot::Settings st = cc->shots;
            st.fov = cc->fov;   // the camera's own lens is the base every shot scales

            auto& dir = m_shots[e.id];
            if (!dir) dir = std::make_unique<multishot::Director>();
            m_pose[e.id] = dir->update(sub, st, dt, m_ground);
            m_chase.erase(e.id);   // not a follow camera: no eased eye to keep
            continue;
        }
        m_shots.erase(e.id);       // ...and the other way round

        if (cc->mode == CameraComponent::Rts) {
            // RTS: the eye hangs off a point on the ground that the keyboard
            // moves (see rts()). It stands on its own -- a parent would be one
            // more thing moving the shot that nobody is steering.
            m_pose[e.id] = rts(e.id, entities, e, *cc, dt);
            m_chase.erase(e.id);
            continue;
        }
        m_rts.erase(e.id);   // switched to another mode: the next RTS opens fresh

        if (cc->mode == CameraComponent::Cockpit) {
            // Cockpit: BOLTED to the parent. Where the entity sits and how it is
            // turned in the parent's frame is the whole shot -- no easing, no
            // aiming at anything, no level horizon. The craft rolls, you roll.
            //
            // It is the one shot the follow camera deliberately refuses to give,
            // and refuses for good reasons: smoothing, an aim point and a horizon
            // that stays put are what make a view of a craft readable. From
            // inside the craft there is nothing to keep in frame and nothing to
            // catch up with -- the seat is not a shot of the craft, it is the
            // craft -- so every one of those becomes a lie between the window and
            // the world. `rollWith` on a follow camera goes most of the way to
            // this and stops short at exactly that point (see CameraComponent).
            //
            // No parent, no cockpit: leave it out of the frame's set the way a
            // parentless follow camera is left out, rather than have it stare
            // from the world origin (see below).
            if (!findById(entities, e.parent)) continue;
            poseFrom(liveWorld(entities, e), p);
            m_pose[e.id] = p;
            m_chase.erase(e.id);   // rigid: nothing eased to keep
            continue;
        }

        if (cc->mode != CameraComponent::Follow) {
            // Static: the entity's own transform IS the pose. -Z is forward, the
            // convention the camera gizmo already draws its frustum along.
            //
            // Standing still, the cached world transform says that. Hung on
            // something that MOVES, it says where that thing was last frame --
            // which is how a static camera parented to a craft came to judder
            // (see liveWorld). Parented, it is composed live; a root camera keeps
            // reading the cached value, which for a root is its local transform
            // anyway.
            if (e.parent >= 0) {
                poseFrom(liveWorld(entities, e), p);
            } else {
                const glm::quat q(glm::radians(e.rotation));
                p.position = e.center;
                p.front    = glm::normalize(q * glm::vec3(0.0f, 0.0f, -1.0f));
                p.up       = glm::normalize(q * glm::vec3(0.0f, 1.0f, 0.0f));
            }
            m_pose[e.id] = p;
            m_chase.erase(e.id);   // no eased state to keep while it stands still
            continue;
        }

        // Follow: trail the parent. No parent means nothing to follow -- leave
        // the camera out of the frame's set rather than invent a target, so a
        // camera dragged out of its craft in the hierarchy stops being a view
        // instead of silently watching the world origin.
        const Entity* target = findById(entities, e.parent);
        if (!target) continue;

        FollowShot shot;
        shot.offset     = e.localCenter;
        shot.lookHeight = cc->lookHeight;
        shot.stiffness  = cc->stiffness;
        shot.rollWith   = cc->rollWith;
        shot.fov        = cc->fov;
        if (cc->orbitMouse) {
            m_pose[e.id] = orbit(e.id, *target, shot, cc->orbitSpeed);
            m_chase.erase(e.id);   // the mouse places it: nothing eased to keep
            continue;
        }
        m_orbit.erase(e.id);       // switched off: the next time opens fresh
        m_pose[e.id] = follow(e.id, *target, shot, dt);
    }

    // Cameras that went away (deleted, deactivated, unparented) must not keep
    // their eased eye: coming back should stand the shot up fresh, not resume a
    // catch-up from wherever the scene was when they left. Negative keys are
    // spectator shots -- they have no camera entity that could have gone away,
    // so they are not swept here (see follow()).
    for (auto it = m_chase.begin(); it != m_chase.end();)
        it = (it->first >= 0 && m_pose.count(it->first) == 0)
                 ? m_chase.erase(it) : std::next(it);
    // Same for the running edits: a camera that was deleted or switched off has
    // no shot in flight, and coming back should open on shot one rather than
    // resume something the viewer never saw the start of.
    for (auto it = m_shots.begin(); it != m_shots.end();)
        it = (m_pose.count(it->first) == 0) ? m_shots.erase(it) : std::next(it);
    // ...and an orbit camera that went away comes back on its authored angle.
    for (auto it = m_orbit.begin(); it != m_orbit.end();)
        it = (m_pose.count(it->first) == 0) ? m_orbit.erase(it) : std::next(it);
    // ...and an RTS camera on its opening shot.
    for (auto it = m_rts.begin(); it != m_rts.end();)
        it = (m_pose.count(it->first) == 0) ? m_rts.erase(it) : std::next(it);
    // A script's framing lasts one frame: asked for again, or gone.
    m_frame = OrbitFrame{};
}

void CameraSystem::steer(int id, glm::vec2 mouseDelta) {
    if (id >= 0) m_orbit[id].pending += mouseDelta;
}

Pose CameraSystem::orbit(int key, const Entity& target, const FollowShot& shot,
                         float degPerPixel) {
    Pose p;
    // A script's framing for this frame (frameOrbit), blended in by its weight.
    const float w = glm::clamp(m_frame.weight, 0.0f, 1.0f);
    p.fov = (w > 0.0f && m_frame.fov > 0.0f) ? glm::mix(shot.fov, m_frame.fov, w) : shot.fov;
    // It swings round the point it looks at, not round the object's feet: the
    // head or shoulders stay in the middle of the picture wherever it goes.
    const glm::vec3 wUp{0.0f, 1.0f, 0.0f};
    glm::vec3 pivot = target.center + wUp * shot.lookHeight;

    Orbit& o = m_orbit[key];
    if (!o.seeded) {
        // First sight: the authored shot, read the way the follow camera reads
        // it -- the offset in the object's HEADING frame -- so switching the
        // orbit on changes nothing until the mouse moves.
        const float yaw = sceneHeading(target.rotation);
        const glm::vec3 off = shot.offset;
        const glm::vec3 offFlat(off.x * std::cos(yaw) + off.z * std::sin(yaw),
                                off.y,
                                -off.x * std::sin(yaw) + off.z * std::cos(yaw));
        glm::vec3 rel = target.center + offFlat - pivot;
        // An offset on top of the pivot has no direction: stand behind instead.
        if (glm::length(rel) < 1e-3f) rel = glm::vec3(0.0f, 0.0f, -1.0f);
        o.dist   = glm::max(glm::length(rel), 0.5f);
        o.yaw    = std::atan2(rel.x, rel.z);
        o.pitch  = std::asin(glm::clamp(rel.y / glm::length(rel), -1.0f, 1.0f));
        o.seeded = true;
    }
    // Mouse right turns the VIEW right, so the eye goes the other way round the
    // pivot; mouse up looks up, so the eye sinks below the pivot's horizon.
    // A narrowed view turns slower by as much as it narrowed: the same mouse
    // travel moves the picture by the same share of the screen.
    const float k = glm::radians(glm::max(degPerPixel, 0.0f)) *
                    (p.fov / glm::max(shot.fov, 1.0f));
    o.yaw   -= o.pending.x * k;
    o.pitch -= o.pending.y * k;
    o.pending = glm::vec2(0.0f);
    o.yaw = std::remainder(o.yaw, glm::two_pi<float>());   // no drift to huge angles
    // Not over the top (the view would flip) and not far underneath (it would
    // look up through the ground).
    o.pitch = glm::clamp(o.pitch, glm::radians(-30.0f), glm::radians(75.0f));

    // The script's shoulder: the pivot steps to the camera's right, (cos, -sin)
    // of the yaw on the ground, and up; the eye comes closer.
    float dist = o.dist;
    if (w > 0.0f) {
        pivot += (glm::vec3(std::cos(o.yaw), 0.0f, -std::sin(o.yaw)) * m_frame.side +
                  wUp * m_frame.up) * w;
        if (m_frame.dist > 0.0f) dist = glm::mix(o.dist, m_frame.dist, w);
    }
    const float cp = std::cos(o.pitch);
    glm::vec3 eye = pivot + dist * glm::vec3(cp * std::sin(o.yaw), std::sin(o.pitch),
                                             cp * std::cos(o.yaw));
    // Looking up from low down must not put the eye inside the hill behind.
    if (m_ground) eye.y = glm::max(eye.y, m_ground(eye.x, eye.z) + 0.3f);

    p.position = eye;
    const glm::vec3 d = pivot - eye;
    p.front = glm::length(d) > 1e-4f ? glm::normalize(d) : glm::vec3(0.0f, 0.0f, 1.0f);
    p.up    = wUp;
    return p;
}

namespace {

// The RTS view's limits, whatever the tilt and the zoom ask for: not flat along
// the ground (the far half of the picture would be sky and fog), not past
// straight down (the view would flip over).
constexpr float kRtsPitchLo = 0.14f;   // ~8 degrees
constexpr float kRtsPitchHi = 1.54f;   // ~88 degrees
// One wheel notch brings the eye this much closer (and the other way, further).
constexpr float kRtsZoomStep = 0.85f;

// The pitch the zoom gives by itself: close in the view leans toward the
// horizon and shows the houses' fronts, far out it looks down on the map. Over
// the LOG of the distance, because a zoom is felt as a ratio -- 20 to 40 m is as
// big a step as 200 to 400 m -- and a straight line in metres would do all its
// tilting in the first few notches out.
float rtsZoomPitch(const CameraComponent& cc, float dist) {
    const float lo = std::log(glm::max(cc.rtsMinDist, 0.5f));
    const float hi = std::log(glm::max(cc.rtsMaxDist, cc.rtsMinDist + 0.5f));
    const float t  = glm::smoothstep(lo, hi, std::log(glm::max(dist, 0.5f)));
    return glm::radians(glm::mix(cc.rtsPitchNear, cc.rtsPitchFar, t));
}

// The focus kept on the map (see CameraComponent::rtsMapSize).
glm::vec2 rtsOnMap(const CameraComponent& cc, glm::vec2 f) {
    if (cc.rtsMapSize <= 0.0f) return f;
    const glm::vec2 c(cc.rtsMapX, cc.rtsMapZ);
    const glm::vec2 h(cc.rtsMapSize * 0.5f);
    return glm::clamp(f, c - h, c + h);
}

} // namespace

void CameraSystem::rtsInput(int id, const RtsInput& in) {
    if (id < 0) return;
    RtsInput& p = m_rts[id].pending;
    p.pan  += in.pan;
    p.zoom += in.zoom;
    p.turn += in.turn;
    p.tilt += in.tilt;
    p.home  = p.home || in.home;
}

bool CameraSystem::rtsView(int id, RtsView& out) const {
    const auto it = m_rts.find(id);
    if (it == m_rts.end() || !it->second.seeded || m_pose.count(id) == 0) return false;
    const Rts& r = it->second;
    out.focus = glm::vec3(r.want.focus.x, groundAt(r.want.focus.x, r.want.focus.y),
                          r.want.focus.y);
    out.dist  = r.want.dist;
    out.yaw   = r.want.yaw;
    out.pitch = r.wantPitch;
    return true;
}

bool CameraSystem::rtsFocus(int id, float x, float z, float dist, float yaw) {
    if (id < 0) return false;
    Rts& r = m_rts[id];
    r.go      = true;
    r.goFocus = glm::vec2(x, z);
    r.goDist  = dist;
    r.goTurn  = !std::isnan(yaw);
    r.goYaw   = r.goTurn ? yaw : 0.0f;
    return true;
}

Pose CameraSystem::rts(int key, const std::vector<Entity>& entities, const Entity& e,
                       const CameraComponent& cc, float dt) {
    Rts& r = m_rts[key];
    // Where the camera stands and looks, composed from its LOCAL transform here
    // and now rather than read off the cached world values -- those are written
    // by the scene-graph resolve, which has not run yet for a scene that is still
    // loading in, and an opening shot taken from them sat on the world origin.
    Pose authored;
    poseFrom(liveWorld(entities, e), authored);
    if (r.seeded && !r.steered &&
        (glm::length(authored.position - r.seedPos) > 1e-3f ||
         glm::length(authored.front - r.seedFront) > 1e-4f))
        r.seeded = false;
    const float minD = glm::max(cc.rtsMinDist, 0.5f);
    const float maxD = glm::max(cc.rtsMaxDist, minD);
    // The ground under the focus, over a footprint the size of a few percent of
    // the view rather than at one point: a kerb, a ditch or a single grid cell
    // must not bob the whole picture as the focus slides over it.
    const auto footprint = [&](glm::vec2 f, float dist) {
        const float rr = glm::max(dist * 0.08f, 1.0f);
        return (2.0f * groundAt(f.x, f.y) + groundAt(f.x + rr, f.y) +
                groundAt(f.x - rr, f.y) + groundAt(f.x, f.y + rr) +
                groundAt(f.x, f.y - rr)) / 6.0f;
    };

    if (!r.seeded) {
        // The opening shot, read off where the camera is put and how it is
        // aimed (the static camera's reading of the transform): the focus is
        // where its view meets the ground, the zoom the distance to there, and
        // whatever the authored pitch has over the zoom's own becomes the tilt
        // -- so the first frame of Play is the frame "Align to view" took.
        const glm::vec3 eye   = authored.position;
        const glm::vec3 front = authored.front;
        r.seedPos   = eye;
        r.seedFront = front;
        r.steered   = false;
        RtsShot s;
        s.yaw = (front.x * front.x + front.z * front.z > 1e-8f)
                    ? std::atan2(-front.x, -front.z) : 0.0f;
        // March the view ray down to the ground, then halve the last step until
        // the hit is centimetres exact. Far enough to find the ground from the
        // furthest zoom at a shallow angle; a ray that misses (aimed at the
        // horizon, as a camera dropped from the Add menu is) is no shot at all.
        bool hit = false;
        glm::vec3 at = eye;
        if (front.y < -0.02f) {
            const float reach = maxD * 3.0f;
            constexpr int kSteps = 256;
            float prev = 0.0f;
            for (int i = 1; i <= kSteps && !hit; ++i) {
                const float t = reach * static_cast<float>(i) / kSteps;
                const glm::vec3 p = eye + front * t;
                if (p.y > groundAt(p.x, p.z)) { prev = t; continue; }
                float a = prev, b = t;
                for (int k = 0; k < 24; ++k) {
                    const float m = 0.5f * (a + b);
                    const glm::vec3 pm = eye + front * m;
                    (pm.y <= groundAt(pm.x, pm.z) ? b : a) = m;
                }
                at  = eye + front * b;
                hit = true;
            }
        }
        if (hit) {
            s.focus = glm::vec2(at.x, at.z);
            s.dist  = glm::clamp(glm::length(at - eye), minD, maxD);
            s.tilt  = std::asin(glm::clamp(-front.y, -1.0f, 1.0f)) - rtsZoomPitch(cc, s.dist);
        } else {
            // ...so it opens on the ground under itself, half-way through its
            // zoom (half-way by ratio, as the zoom is felt), at the zoom's tilt.
            s.focus = glm::vec2(eye.x, eye.z);
            s.dist  = std::sqrt(minD * maxD);
            s.tilt  = 0.0f;
        }
        s.focus  = rtsOnMap(cc, s.focus);
        r.want   = r.now = r.home = s;
        r.ground = footprint(s.focus, s.dist);
        r.seeded = true;
    }

    // A script's jump (rtsFocus) first, then the keyboard on top of it.
    if (r.go) {
        r.steered    = true;
        r.want.focus = r.goFocus;
        if (r.goDist > 0.0f) r.want.dist = r.goDist;
        if (r.goTurn) r.want.yaw = r.goYaw;
        r.go = false;
    }
    const RtsInput in = r.pending;
    r.pending = RtsInput{};
    if (in.pan != glm::vec2(0.0f) || in.zoom != 0.0f || in.turn != 0.0f ||
        in.tilt != 0.0f || in.home)
        r.steered = true;
    if (in.home) r.want = r.home;
    r.want.dist = glm::clamp(r.want.dist * std::pow(kRtsZoomStep, in.zoom), minD, maxD);
    r.want.yaw  = std::remainder(r.want.yaw - in.turn, glm::two_pi<float>());
    // The tilt is kept inside what the limits leave over the zoom's own pitch at
    // the zoom it is going to, so leaning past the limit does not wind up a
    // reserve the next zoom would suddenly spend.
    const float zoomPitch = rtsZoomPitch(cc, r.want.dist);
    r.want.tilt = glm::clamp(r.want.tilt + in.tilt, kRtsPitchLo - zoomPitch,
                             kRtsPitchHi - zoomPitch);
    r.wantPitch = zoomPitch + r.want.tilt;
    // The pan, in the heading that is ON SCREEN (the eased one): forward is away
    // from the eye along the ground, right is the picture's right. Its speed
    // grows with the distance being SEEN, so one second of a held key crosses
    // about the same share of the picture at any zoom.
    {
        const float y = r.now.yaw;
        const glm::vec2 right(std::cos(y), -std::sin(y));
        const glm::vec2 fwd(-std::sin(y), -std::cos(y));
        r.want.focus += (right * in.pan.x + fwd * in.pan.y) *
                        (glm::max(cc.rtsPanSpeed, 0.0f) * r.now.dist);
    }
    r.want.focus = rtsOnMap(cc, r.want.focus);

    // Ease what is on screen toward where it is going -- by the same fraction
    // per second at any frame rate (see the note on update()). The zoom eases
    // over its log for the reason the pitch curve does; the heading the short
    // way round.
    const float a = 1.0f - std::exp(-glm::max(cc.rtsSmooth, 0.0f) * glm::max(dt, 0.0f));
    r.now.focus += (r.want.focus - r.now.focus) * a;
    r.now.dist = std::exp(glm::mix(std::log(r.now.dist), std::log(r.want.dist), a));
    r.now.yaw  = std::remainder(
        r.now.yaw + std::remainder(r.want.yaw - r.now.yaw, glm::two_pi<float>()) * a,
        glm::two_pi<float>());
    r.now.tilt += (r.want.tilt - r.now.tilt) * a;
    r.ground   += (footprint(r.now.focus, r.now.dist) - r.ground) * a;

    Pose p;
    p.fov = cc.fov;
    const float pitch = glm::clamp(rtsZoomPitch(cc, r.now.dist) + r.now.tilt,
                                   kRtsPitchLo, kRtsPitchHi);
    const glm::vec3 pivot(r.now.focus.x, r.ground, r.now.focus.y);
    const float cp = std::cos(pitch);
    glm::vec3 eye = pivot + r.now.dist * glm::vec3(cp * std::sin(r.now.yaw), std::sin(pitch),
                                                   cp * std::cos(r.now.yaw));
    // A ridge behind a low, close view must not have the eye inside it: it rises
    // over the hill and looks down at the focus from there.
    eye.y = glm::max(eye.y, groundAt(eye.x, eye.z) + glm::max(2.0f, 0.05f * r.now.dist));
    p.position = eye;
    const glm::vec3 d = pivot - eye;
    p.front = glm::length(d) > 1e-4f ? glm::normalize(d) : glm::vec3(0.0f, -1.0f, 0.0f);
    p.up    = glm::vec3(0.0f, 1.0f, 0.0f);
    return p;
}

Pose CameraSystem::follow(int key, const Entity& target, const FollowShot& shot,
                          float dt) {
    Pose p;
    p.fov = shot.fov;
    // WHICH FRAME THE OFFSET IS APPLIED IN depends on how far the followed
    // object is from level, and it has to, because the two ends of that
    // range want opposite things.
    //
    // Level flying: the HEADING frame, yaw only. Rolling the camera with a
    // banking craft is a ride, not a view, and pitching it with every dip of
    // the nose makes the horizon seasick.
    //
    // Round a vertical loop: the craft's OWN frame. "Behind, in yaw" stops
    // meaning anything once the craft points straight up, and at the top it
    // is inverted -- a camera left level watches its craft go over from
    // outside, which reads as the track moving rather than the craft. This
    // is what the flight model used to do with the loop's surface normal;
    // the craft's transform carries the same information, so the loop does
    // not have to be a special case out here.
    //
    // Between the two: one blend factor for the offset frame, the up vector
    // and the look-at point, so they can never disagree. Geometry alone puts
    // it at 0 until the craft is past ~53 degrees off level -- normal banking
    // is well inside that, so nothing changes for ordinary racing.
    //
    // `rollWith` then raises a FLOOR under that, for authors who want the
    // ride rather than the view: at 1 the shot is in the craft's frame the
    // whole time and banks with it. A floor rather than a replacement,
    // because the loop case above is not a preference -- it is the only thing
    // that works when the nose points at the sky.
    const glm::vec3 wUp{0.0f, 1.0f, 0.0f};
    const glm::quat q(glm::radians(target.rotation));
    const glm::vec3 craftUp = glm::normalize(q * wUp);
    const float level = glm::dot(craftUp, wUp);   // 1 level, 0 vertical, -1 inverted
    const float roll  = glm::max(1.0f - glm::smoothstep(0.0f, 0.6f, level),
                                 glm::clamp(shot.rollWith, 0.0f, 1.0f));

    // The heading frame, from the rotation itself rather than from
    // rotation.y. Those are the same number only while the craft is level:
    // a banking craft's Euler triple spreads the turn across all three
    // components (see sceneHeading), and reading .y off one swung the chase
    // shot out sideways every time the craft leaned.
    const float yaw = sceneHeading(target.rotation);
    const glm::vec3 off = shot.offset;
    const glm::vec3 offFlat(off.x * std::cos(yaw) + off.z * std::sin(yaw),
                            off.y,
                            -off.x * std::sin(yaw) + off.z * std::cos(yaw));
    const glm::vec3 offFull = q * off;
    // Where the eye wants to sit RELATIVE TO THE CRAFT. Kept as an offset
    // rather than a world point on purpose -- see the easing below.
    const glm::vec3 desired = glm::mix(offFlat, offFull, roll);

    // Up, and the point aimed at, in the same blended frame -- on a loop the
    // craft's "above" is out along the track's surface, not toward the sky.
    glm::vec3 up = glm::mix(wUp, craftUp, roll);
    up = (glm::length(up) > 1e-4f) ? glm::normalize(up) : wUp;
    const glm::vec3 aim = target.center + up * shot.lookHeight;

    Chase& ch = m_chase[key];
    if (!ch.seeded) {
        // First sight: stand where the shot wants to be. Easing up from a
        // default-constructed eye would open every run with a swoop in from
        // the world origin.
        ch.eye = target.center + desired;
        ch.seeded = true;
    } else {
        // Exponential catch-up, run on the eye's OFFSET FROM THE CRAFT rather
        // than on its world position. Both settle to the same shot; the
        // difference is what happens when frame times are uneven, and they
        // always are.
        //
        // Chasing a world point, the eye trails a moving craft by roughly
        // speed/stiffness -- and that trail is a function of dt, so it
        // breathes in and out with every long or short frame. Measured on a
        // real 80 m/s run whose frames ranged 8..35 ms, that came to 30 cm of
        // back-and-forth in a single frame: the craft twitching against a
        // world that was itself perfectly steady.
        //
        // Expressed as an offset, the craft's own motion drops out of the
        // arithmetic entirely. What decays is only the DIFFERENCE between
        // where the eye sits on the craft and where it wants to sit, so a
        // craft at constant speed gives a dead-still shot at any frame rate,
        // while acceleration, braking and turning still swing the camera out
        // exactly as before. A respawn now carries the camera with the craft
        // instead of leaving it to swoop across the map, for the same reason.
        const float decay = std::exp(-glm::max(shot.stiffness, 0.0f) *
                                     glm::max(dt, 0.0f));
        const glm::vec3 was = ch.eye - ch.anchor;   // offset it had last frame
        ch.eye = target.center + desired + (was - desired) * decay;
    }
    ch.anchor = target.center;

    // Aim at the target. A camera sitting exactly on its aim point has no
    // direction to look in -- keep the last one rather than normalizing a
    // zero vector, which is how a view matrix ends up full of NaN.
    const glm::vec3 d = aim - ch.eye;
    if (glm::length(d) > 1e-4f) ch.front = glm::normalize(d);

    p.position = ch.eye;
    p.front    = ch.front;
    p.up       = up;
    return p;
}

bool CameraSystem::pose(int id, Pose& out) const {
    const auto it = m_pose.find(id);
    if (it == m_pose.end()) return false;
    out = it->second;
    return true;
}

void CameraSystem::reset() {
    m_chase.clear();
    m_orbit.clear();
    m_rts.clear();
    m_pose.clear();
    m_shots.clear();
}

multishot::Director* CameraSystem::director(int id) {
    const auto it = m_shots.find(id);
    return (it == m_shots.end()) ? nullptr : it->second.get();
}

const multishot::Director* CameraSystem::director(int id) const {
    const auto it = m_shots.find(id);
    return (it == m_shots.end()) ? nullptr : it->second.get();
}

} // namespace camerasys
