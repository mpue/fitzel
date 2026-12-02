// camcheck -- does a camera bolted into a craft actually SIT there?
//
// The fault this exists to catch is invisible in the editor and unreadable in
// the place people look for it. A camera parented to a craft used to be placed
// from the craft's CACHED world transform, which the scene-graph resolve writes
// late in the frame -- so the eye rode where the craft was LAST frame while the
// craft was drawn where it is now. The gap is speed x the previous frame's
// length, so it breathes with frame-time jitter: the world is steady, the eye
// is steady, and the CRAFT appears to judder inside its own cockpit. Every
// instinct then sends you into the flight model, where there is nothing wrong.
//
// So it is measured here, on the one number that says it: the distance between
// where the camera was placed and where the seat actually ends up this frame.
// Zero is the only passing answer -- the seat is bolted on.
//
//   build/release/bin/camcheck.exe

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "../src/CameraSystem.hpp"
#include "../src/Component.hpp"
#include "../src/SandboxMath.hpp"
#include "../src/SceneGraph.hpp"
#include "../src/SceneTypes.hpp"

namespace {

int failures = 0;

void check(bool ok, const std::string& what, const std::string& detail = {}) {
    std::printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what.c_str(),
                detail.empty() ? "" : "  -- ", detail.c_str());
    if (!ok) ++failures;
}

Entity& add(std::vector<Entity>& es, int id, int parent, const glm::vec3& lpos,
            const glm::vec3& lrot) {
    Entity e;
    e.id = id; e.parent = parent;
    e.localCenter = lpos; e.localRotation = lrot;
    e.center = lpos; e.rotation = lrot;
    es.push_back(std::move(e));
    return es.back();
}

void addCam(Entity& e, int mode) {
    auto cc = std::make_unique<CameraComponent>();
    cc->mode = mode;
    e.components.items.push_back(std::move(cc));
}

// One frame of the real thing, in the real ORDER, which is the whole point: the
// flight model writes the craft's transform, the cameras are placed, and only
// THEN does the scene-graph resolve run (main.cpp does it just before the scene
// is drawn). A harness that resolved first would place the camera from a
// freshly-derived world transform and pass while the game juddered.
void frame(std::vector<Entity>& es, camerasys::CameraSystem& cams, float dt) {
    cams.update(es, dt);
    scenegraph::resolve(es);
}

float dist(const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b); }

} // namespace

int main() {
    // --- 1. The cockpit stays put through jittering frames --------------------
    // A craft doing 80 m/s down +Z with a seat 1.2 m up and 0.8 m forward, run
    // over frame times that wander the way a vsync'd frame really does.
    {
        std::vector<Entity> es;
        add(es, 1, -1, glm::vec3(0.0f), glm::vec3(0.0f));           // craft
        addCam(add(es, 2, 1, glm::vec3(0.0f, 1.2f, 0.8f), glm::vec3(0.0f)),
               CameraComponent::Cockpit);

        camerasys::CameraSystem cams;
        const float frames[] = {0.0083f, 0.0331f, 0.0092f, 0.0167f, 0.0350f,
                                0.0081f, 0.0210f, 0.0166f, 0.0089f, 0.0300f};
        float t = 0.0f, worst = 0.0f, worstStale = 0.0f;
        for (float dt : frames) {
            t += dt;
            // What the sim does: write the craft's transform for this frame.
            es[0].localCenter = glm::vec3(0.0f, 0.0f, 80.0f * t);
            es[0].center      = es[0].localCenter;
            // What the eye WOULD have been handed by the cached world transform
            // (still last frame's, because the resolve has not run yet). Kept
            // only to report the size of the error live composition removes.
            const glm::vec3 stale = es[1].center;

            frame(es, cams, dt);

            camerasys::Pose p;
            if (!cams.pose(2, p)) { check(false, "cockpit camera has a pose"); break; }
            worst      = glm::max(worst,      dist(p.position, es[1].center));
            worstStale = glm::max(worstStale, dist(stale,      es[1].center));
        }
        char d[160];
        std::snprintf(d, sizeof d,
                      "worst %.4f m; the cached-transform answer was off by %.2f m",
                      worst, worstStale);
        check(worst < 1.0e-3f, "cockpit eye sits exactly on its seat", d);
        // The comparison is only worth anything if the stale answer really was
        // wrong here -- otherwise the case is too gentle to catch a regression.
        check(worstStale > 0.5f, "the frame-time jitter is severe enough to matter");
    }

    // --- 2. A static camera hung on a craft rides it live too -----------------
    // Same fault, and the mode people reach for first (see CameraComponent).
    {
        std::vector<Entity> es;
        add(es, 1, -1, glm::vec3(0.0f), glm::vec3(0.0f));
        addCam(add(es, 2, 1, glm::vec3(0.0f, 2.0f, -6.0f), glm::vec3(0.0f)),
               CameraComponent::Static);

        camerasys::CameraSystem cams;
        const float frames[] = {0.0083f, 0.0331f, 0.0092f, 0.0350f, 0.0081f};
        float t = 0.0f, worst = 0.0f;
        for (float dt : frames) {
            t += dt;
            es[0].localCenter = glm::vec3(0.0f, 0.0f, 80.0f * t);
            es[0].center      = es[0].localCenter;
            frame(es, cams, dt);
            camerasys::Pose p;
            if (cams.pose(2, p)) worst = glm::max(worst, dist(p.position, es[1].center));
        }
        char d[80];
        std::snprintf(d, sizeof d, "worst %.4f m", worst);
        check(worst < 1.0e-3f, "parented static camera rides its parent live", d);
    }

    // --- 3. A camera standing on its own is untouched -------------------------
    {
        std::vector<Entity> es;
        addCam(add(es, 1, -1, glm::vec3(3.0f, 5.0f, -2.0f),
                   glm::vec3(-10.0f, 45.0f, 0.0f)),
               CameraComponent::Static);
        camerasys::CameraSystem cams;
        frame(es, cams, 0.016f);
        camerasys::Pose p;
        const bool got = cams.pose(1, p);
        check(got && dist(p.position, glm::vec3(3.0f, 5.0f, -2.0f)) < 1.0e-4f,
              "a root static camera stands where it is put");
        // -Z forward through yaw 45 / pitch -10.
        const float cp = std::cos(glm::radians(10.0f));
        const glm::vec3 want = glm::normalize(
            glm::vec3(-std::sin(glm::radians(45.0f)) * cp,
                      -std::sin(glm::radians(10.0f)),
                      -std::cos(glm::radians(45.0f)) * cp));
        check(got && glm::dot(glm::normalize(p.front), want) > 0.9995f,
              "a root static camera aims where its frustum is drawn");
    }

    // --- 4. The cockpit rolls with the craft ----------------------------------
    // And rolls about the CRAFT'S NOSE, not the world Z axis, which is the trap
    // a scene Euler triple sets for anything that banks (see attitudeEuler).
    // Craft heading due east, banked 30 degrees: the eye's up must lean 30
    // degrees out of vertical, and lean about the nose rather than about world Z.
    {
        std::vector<Entity> es;
        add(es, 1, -1, glm::vec3(0.0f), attitudeEuler(90.0f, 0.0f, 30.0f));
        addCam(add(es, 2, 1, glm::vec3(0.0f, 1.2f, 0.8f), glm::vec3(0.0f)),
               CameraComponent::Cockpit);
        camerasys::CameraSystem cams;
        frame(es, cams, 0.016f);

        camerasys::Pose p;
        const bool got = cams.pose(2, p);
        const float lean = glm::degrees(std::acos(glm::clamp(
            glm::dot(glm::normalize(p.up), glm::vec3(0.0f, 1.0f, 0.0f)), -1.0f, 1.0f)));
        char d[80];
        std::snprintf(d, sizeof d, "%.1f deg out of vertical", lean);
        check(got && std::abs(lean - 30.0f) < 0.5f, "cockpit banks with the craft", d);
        // Which WAY it looks is the camera's own convention, and it is worth
        // pinning down because it surprises people: a camera looks along its own
        // -Z, a craft's nose is its +Z, so a cockpit camera left at zero rotation
        // looks out of the BACK of the craft. Nose east means the shot points
        // west -- dead level, and exactly opposite the nose. A bank misread as a
        // heading (the rotation.y trap) would swing it off that axis instead.
        check(got && glm::dot(glm::normalize(p.front), glm::vec3(-1.0f, 0.0f, 0.0f)) > 0.999f,
              "an unturned cockpit camera looks straight back down the craft");
    }

    // --- 4b. Turned to face the nose ------------------------------------------
    // Which is what a cockpit view is, and it is the camera's own local rotation
    // that says so -- 180 degrees of yaw in the craft's frame. Deliberately NOT
    // done for the author behind the scenes: the frustum the gizmo draws is then
    // the shot you get, and a hidden half turn would make the editor lie. It also
    // could not be right in general -- a glider model whose nose is the other way
    // carries `forward` for exactly that reason.
    {
        std::vector<Entity> es;
        add(es, 1, -1, glm::vec3(0.0f), attitudeEuler(90.0f, 0.0f, 30.0f));
        addCam(add(es, 2, 1, glm::vec3(0.0f, 1.2f, 0.8f), glm::vec3(0.0f, 180.0f, 0.0f)),
               CameraComponent::Cockpit);
        camerasys::CameraSystem cams;
        frame(es, cams, 0.016f);
        camerasys::Pose p;
        const bool got = cams.pose(2, p);
        check(got && glm::dot(glm::normalize(p.front), glm::vec3(1.0f, 0.0f, 0.0f)) > 0.999f,
              "turned about, it looks where the banked craft's nose points");
        // ...and the bank comes with it, still about the nose rather than about
        // world Z: the eye's up leans the same 30 degrees after the half turn.
        const float lean = glm::degrees(std::acos(glm::clamp(
            glm::dot(glm::normalize(p.up), glm::vec3(0.0f, 1.0f, 0.0f)), -1.0f, 1.0f)));
        char d[80];
        std::snprintf(d, sizeof d, "%.1f deg out of vertical", lean);
        check(got && std::abs(lean - 30.0f) < 0.5f,
              "and keeps the craft's bank once turned", d);
    }

    // --- 5. A follow camera is NOT dragged into the craft's frame -------------
    // The same craft, the same bank, a follow camera at rollWith 0: its horizon
    // stays level. Proof that the cockpit mode is a mode, and not a change to
    // every camera in the scene.
    {
        std::vector<Entity> es;
        add(es, 1, -1, glm::vec3(0.0f), attitudeEuler(90.0f, 0.0f, 30.0f));
        addCam(add(es, 2, 1, glm::vec3(0.0f, 2.0f, -6.0f), glm::vec3(0.0f)),
               CameraComponent::Follow);
        camerasys::CameraSystem cams;
        frame(es, cams, 0.016f);
        camerasys::Pose p;
        const bool got = cams.pose(2, p);
        check(got && glm::dot(glm::normalize(p.up), glm::vec3(0.0f, 1.0f, 0.0f)) > 0.999f,
              "a follow camera keeps its horizon level through the same bank");
    }

    // --- 7. Orbit with mouse: a third-person camera ---------------------------
    // A figure at the origin facing +Z, its camera 6 m behind and 2 m up, aimed
    // 1.4 m above the figure's centre.
    {
        auto orbitScene = [](std::vector<Entity>& es) {
            add(es, 1, -1, glm::vec3(0.0f), glm::vec3(0.0f));
            Entity& cam = add(es, 2, 1, glm::vec3(0.0f, 2.0f, -6.0f), glm::vec3(0.0f));
            addCam(cam, CameraComponent::Follow);
            auto* cc = cam.components.get<CameraComponent>();
            cc->orbitMouse = true;
            cc->orbitSpeed = 0.15f;
        };
        const glm::vec3 pivot(0.0f, 1.4f, 0.0f);
        const float dist0 = glm::length(glm::vec3(0.0f, 2.0f, -6.0f) - pivot);

        std::vector<Entity> es;
        orbitScene(es);
        camerasys::CameraSystem cams;
        frame(es, cams, 0.016f);
        camerasys::Pose p;
        bool got = cams.pose(2, p);
        check(got && dist(p.position, glm::vec3(0.0f, 2.0f, -6.0f)) < 1.0e-4f,
              "orbit: it opens on the authored shot");

        // 600 px right at 0.15 deg/px is a quarter turn. The view was looking
        // down +Z, whose right is -X: that is where it must look now.
        cams.steer(2, glm::vec2(600.0f, 0.0f));
        frame(es, cams, 0.016f);
        got = cams.pose(2, p);
        const glm::vec3 flat = glm::normalize(glm::vec3(p.front.x, 0.0f, p.front.z));
        char d[96];
        std::snprintf(d, sizeof d, "front %.2f %.2f %.2f", p.front.x, p.front.y, p.front.z);
        check(got && glm::dot(flat, glm::vec3(-1.0f, 0.0f, 0.0f)) > 0.999f,
              "orbit: mouse right turns the view right", d);
        check(got && std::abs(dist(p.position, pivot) - dist0) < 1.0e-3f,
              "orbit: and keeps its distance to the pivot");
        const glm::vec3 eyeAfterSteer = p.position;

        // The figure turning round must NOT drag the camera with it -- that is
        // what separates this from the follow camera.
        es[0].localRotation = es[0].rotation = glm::vec3(0.0f, 120.0f, 0.0f);
        frame(es, cams, 0.016f);
        got = cams.pose(2, p);
        check(got && dist(p.position, eyeAfterSteer) < 1.0e-4f,
              "orbit: the figure turning does not turn the camera");

        // ...but the figure walking takes it along, rigidly: no lag to breathe.
        es[0].localCenter = es[0].center = glm::vec3(3.0f, 0.0f, 4.0f);
        frame(es, cams, 0.033f);
        got = cams.pose(2, p);
        check(got && dist(p.position, eyeAfterSteer + glm::vec3(3.0f, 0.0f, 4.0f)) < 1.0e-4f,
              "orbit: the figure walking carries the camera with it");

        // Up and down stop short of flipping over the top and of looking up
        // from under the ground.
        cams.steer(2, glm::vec2(0.0f, -100000.0f));      // mouse far down: eye up
        frame(es, cams, 0.016f);
        got = cams.pose(2, p);
        const float downDeg = glm::degrees(std::asin(-p.front.y));
        cams.steer(2, glm::vec2(0.0f, 100000.0f));       // mouse far up: eye down
        frame(es, cams, 0.016f);
        camerasys::Pose q;
        const bool got2 = cams.pose(2, q);
        const float upDeg = glm::degrees(std::asin(q.front.y));
        std::snprintf(d, sizeof d, "looks down at most %.1f deg, up at most %.1f deg",
                      downDeg, upDeg);
        check(got && got2 && std::abs(downDeg - 75.0f) < 0.1f && std::abs(upDeg - 30.0f) < 0.1f,
              "orbit: the tilt is held between the limits", d);

        // Switched off, it is a follow camera again and trails the heading.
        es[1].components.get<CameraComponent>()->orbitMouse = false;
        frame(es, cams, 0.016f);
        got = cams.pose(2, p);
        check(got && std::abs(p.up.y - 1.0f) < 1.0e-4f,
              "orbit off: back to an ordinary follow camera");

        // Mouse for another camera does not swing this one.
        std::vector<Entity> other;
        orbitScene(other);
        camerasys::CameraSystem cams2;
        frame(other, cams2, 0.016f);
        cams2.steer(99, glm::vec2(600.0f, 0.0f));
        frame(other, cams2, 0.016f);
        got = cams2.pose(2, p);
        check(got && dist(p.position, glm::vec3(0.0f, 2.0f, -6.0f)) < 1.0e-4f,
              "orbit: only the steered camera moves");
    }

    // --- 6. No parent, no cockpit ---------------------------------------------
    // Same rule as a parentless follow camera: stop being a view rather than
    // stare from the world origin, because the second is a mistake nobody sees.
    {
        std::vector<Entity> es;
        addCam(add(es, 1, -1, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f)),
               CameraComponent::Cockpit);
        camerasys::CameraSystem cams;
        frame(es, cams, 0.016f);
        camerasys::Pose p;
        check(!cams.pose(1, p), "a cockpit camera with no parent is not a view");
    }

    // --- 7. The RTS camera ----------------------------------------------------
    // A point on the ground, steered; the eye hangs off it. Each check runs the
    // camera the way Play does: input handed in, then update() with the frame's
    // dt, and enough quiet frames afterwards for the easing to settle.
    {
        // Flat ground at 0, the camera 60 up and 80 back, aimed at the origin:
        // 100 m from its focus, which is inside the default 20..500 m zoom.
        const auto rtsScene = [](std::vector<Entity>& es) {
            const glm::vec3 eye(0.0f, 60.0f, 80.0f);
            const glm::vec3 dir = glm::normalize(-eye);
            // A camera looks down its -Z: pitch it down by the angle to the focus.
            const float pitchDeg = glm::degrees(std::asin(-dir.y));
            addCam(add(es, 1, -1, eye, glm::vec3(-pitchDeg, 0.0f, 0.0f)),
                   CameraComponent::Rts);
        };
        const auto settle = [](std::vector<Entity>& es, camerasys::CameraSystem& c) {
            for (int i = 0; i < 300; ++i) frame(es, c, 0.016f);
        };
        char d[200];

        std::vector<Entity> es;
        rtsScene(es);
        camerasys::CameraSystem cams;
        cams.setGround([](float, float) { return 0.0f; });
        frame(es, cams, 0.016f);
        camerasys::Pose p;
        bool got = cams.pose(1, p);
        std::snprintf(d, sizeof d, "eye (%.3f %.3f %.3f) front (%.3f %.3f %.3f)",
                      p.position.x, p.position.y, p.position.z, p.front.x, p.front.y, p.front.z);
        check(got && dist(p.position, glm::vec3(0.0f, 60.0f, 80.0f)) < 0.01f &&
                  dist(p.front, glm::normalize(glm::vec3(0.0f, -60.0f, -80.0f))) < 1.0e-3f,
              "rts: Play opens on exactly the authored view", d);

        // One second of W, in uneven frames: 100 m forward (pan speed 1 x the
        // 100 m being seen), which at heading 0 is along -Z.
        const float frames[] = {0.0083f, 0.0331f, 0.0092f, 0.0167f, 0.0350f, 0.0081f,
                                0.0210f, 0.0166f, 0.0089f, 0.0300f};
        float t = 0.0f;
        while (t < 1.0f - 1e-5f) {
            for (float dt : frames) {
                dt = glm::min(dt, 1.0f - t);
                if (dt <= 0.0f) break;
                camerasys::CameraSystem::RtsInput in;
                in.pan.y = dt;
                cams.rtsInput(1, in);
                frame(es, cams, dt);
                t += dt;
            }
        }
        settle(es, cams);
        camerasys::CameraSystem::RtsView v;
        got = cams.rtsView(1, v);
        cams.pose(1, p);
        std::snprintf(d, sizeof d, "focus (%.2f %.2f %.2f), eye (%.2f %.2f %.2f)",
                      v.focus.x, v.focus.y, v.focus.z, p.position.x, p.position.y, p.position.z);
        check(got && std::abs(v.focus.x) < 0.05f && std::abs(v.focus.z + 100.0f) < 0.5f &&
                  dist(p.position, glm::vec3(0.0f, 60.0f, -20.0f)) < 0.5f,
              "rts: a second of forward pans one view-distance along the heading", d);

        // ...and D goes to the picture's right, +X at this heading.
        {
            camerasys::CameraSystem::RtsInput in;
            in.pan.x = 0.5f;
            cams.rtsInput(1, in);
            frame(es, cams, 0.016f);
            settle(es, cams);
            cams.rtsView(1, v);
            std::snprintf(d, sizeof d, "focus (%.2f, %.2f)", v.focus.x, v.focus.z);
            check(std::abs(v.focus.x - 50.0f) < 0.5f && std::abs(v.focus.z + 100.0f) < 0.5f,
                  "rts: right is the picture's right", d);
        }

        // E for a second at 90 deg/s: the view turns a quarter to the right, so
        // it looks along +X -- and the focus stays where it was.
        {
            for (int i = 0; i < 60; ++i) {
                camerasys::CameraSystem::RtsInput in;
                in.turn = glm::radians(90.0f) / 60.0f;
                cams.rtsInput(1, in);
                frame(es, cams, 1.0f / 60.0f);
            }
            settle(es, cams);
            cams.pose(1, p);
            cams.rtsView(1, v);
            std::snprintf(d, sizeof d, "front (%.3f %.3f %.3f), focus (%.2f, %.2f)",
                          p.front.x, p.front.y, p.front.z, v.focus.x, v.focus.z);
            check(p.front.x > 0.5f && std::abs(p.front.z) < 0.01f &&
                      std::abs(v.focus.x - 50.0f) < 0.5f && std::abs(v.focus.z + 100.0f) < 0.5f,
                  "rts: turning right swings the eye round the focus", d);
        }

        // The wheel: held to the stops either way, and the tilt follows -- close
        // in it leans toward the horizon, far out it looks down.
        {
            camerasys::CameraSystem::RtsInput in;
            in.zoom = 100.0f;
            cams.rtsInput(1, in);
            frame(es, cams, 0.016f);
            settle(es, cams);
            cams.rtsView(1, v);
            const float nearDist = v.dist, nearPitch = glm::degrees(v.pitch);
            in.zoom = -100.0f;
            cams.rtsInput(1, in);
            frame(es, cams, 0.016f);
            settle(es, cams);
            cams.rtsView(1, v);
            std::snprintf(d, sizeof d, "%.1f m at %.1f deg .. %.1f m at %.1f deg",
                          nearDist, nearPitch, v.dist, glm::degrees(v.pitch));
            // The authored opening shot leaned a little off the zoom's curve
            // (a tilt), and that lean rides along through the zoom.
            check(std::abs(nearDist - 20.0f) < 1e-3f && std::abs(v.dist - 500.0f) < 1e-3f &&
                      glm::degrees(v.pitch) - nearPitch > 25.0f,
                  "rts: the zoom stops at its limits and tilts with the distance", d);
        }

        // Home: everything back to the opening shot.
        {
            camerasys::CameraSystem::RtsInput in;
            in.home = true;
            cams.rtsInput(1, in);
            frame(es, cams, 0.016f);
            settle(es, cams);
            cams.pose(1, p);
            std::snprintf(d, sizeof d, "eye (%.2f %.2f %.2f)", p.position.x, p.position.y,
                          p.position.z);
            check(dist(p.position, glm::vec3(0.0f, 60.0f, 80.0f)) < 0.05f,
                  "rts: Home goes back to the opening shot", d);
        }

        // The map's edge holds the focus: ten seconds of W on a 200 m map.
        {
            std::vector<Entity> em;
            rtsScene(em);
            em[0].components.get<CameraComponent>()->rtsMapSize = 200.0f;
            camerasys::CameraSystem cm;
            cm.setGround([](float, float) { return 0.0f; });
            for (int i = 0; i < 600; ++i) {
                camerasys::CameraSystem::RtsInput in;
                in.pan.y = 1.0f / 60.0f;
                cm.rtsInput(1, in);
                frame(em, cm, 1.0f / 60.0f);
            }
            settle(em, cm);
            cm.rtsView(1, v);
            std::snprintf(d, sizeof d, "focus (%.2f, %.2f)", v.focus.x, v.focus.z);
            check(std::abs(v.focus.z + 100.0f) < 0.01f, "rts: the focus stops at the map's edge", d);
        }

        // A ridge behind the eye: the eye rises over it instead of sitting in it,
        // still looking at the focus.
        {
            std::vector<Entity> eh;
            rtsScene(eh);
            camerasys::CameraSystem ch;
            // Opened over flat ground (an eye standing inside a hill would see
            // the hill as its focus), then the ridge rises behind it.
            ch.setGround([](float, float) { return 0.0f; });
            frame(eh, ch, 0.016f);
            const auto ground = [](float, float z) { return z > 50.0f ? 120.0f : 0.0f; };
            ch.setGround(ground);
            frame(eh, ch, 0.016f);
            ch.pose(1, p);
            const glm::vec3 toFocus = glm::normalize(glm::vec3(0.0f) - p.position);
            std::snprintf(d, sizeof d, "eye y %.2f over ground %.2f", p.position.y,
                          ground(p.position.x, p.position.z));
            check(p.position.y >= ground(p.position.x, p.position.z) + 2.0f - 1e-3f &&
                      dist(p.front, toFocus) < 1e-3f,
                  "rts: the eye clears a hill behind it and still looks at the focus", d);
        }

        // The ground under the focus carries the eye: the same shot over a
        // plateau 40 m up sits 40 m higher.
        {
            std::vector<Entity> eg;
            rtsScene(eg);
            camerasys::CameraSystem cg;
            cg.setGround([](float, float) { return 0.0f; });
            frame(eg, cg, 0.016f);
            camerasys::CameraSystem::RtsInput in;
            cg.setGround([](float, float) { return 40.0f; });
            settle(eg, cg);
            cg.pose(1, p);
            std::snprintf(d, sizeof d, "eye y %.2f", p.position.y);
            check(std::abs(p.position.y - 100.0f) < 0.05f,
                  "rts: the eye follows the ground under the focus", d);
        }

        // The same held key at 20 and at 144 frames a second ends up at the
        // same place: the speed is per second, not per frame.
        {
            glm::vec3 at[2];
            const float rates[2] = {20.0f, 144.0f};
            for (int k = 0; k < 2; ++k) {
                std::vector<Entity> ef;
                rtsScene(ef);
                camerasys::CameraSystem cf;
                cf.setGround([](float, float) { return 0.0f; });
                const float dt = 1.0f / rates[k];
                for (int i = 0; i < static_cast<int>(rates[k] * 2.0f + 0.5f); ++i) {
                    camerasys::CameraSystem::RtsInput in;
                    in.pan  = glm::vec2(0.3f, 1.0f) * dt;
                    in.turn = glm::radians(20.0f) * dt;
                    cf.rtsInput(1, in);
                    frame(ef, cf, dt);
                }
                for (int i = 0; i < static_cast<int>(rates[k] * 5.0f); ++i) frame(ef, cf, dt);
                cf.pose(1, p);
                at[k] = p.position;
            }
            std::snprintf(d, sizeof d, "%.2f m apart", dist(at[0], at[1]));
            // Not to the centimetre: the pan follows the heading as it is on
            // screen, and how far the eased heading lags differs by frame rate.
            check(dist(at[0], at[1]) < 2.0f, "rts: the pan is the same at any frame rate", d);
        }

        // A script's jump asked for before the camera ever updated (its
        // start()) lands on top of the opening shot, not under it.
        {
            std::vector<Entity> ej;
            rtsScene(ej);
            camerasys::CameraSystem cj;
            cj.setGround([](float, float) { return 0.0f; });
            cj.rtsFocus(1, 300.0f, -200.0f, 60.0f, std::nanf(""));
            frame(ej, cj, 0.016f);
            settle(ej, cj);
            cj.rtsView(1, v);
            std::snprintf(d, sizeof d, "focus (%.2f, %.2f) at %.1f m", v.focus.x, v.focus.z, v.dist);
            check(std::abs(v.focus.x - 300.0f) < 0.01f && std::abs(v.focus.z + 200.0f) < 0.01f &&
                      std::abs(v.dist - 60.0f) < 1e-3f,
                  "rts: rtsFocus from start() is kept until the camera stands up", d);
        }

        // A scene still loading in: the cached world transform is not resolved
        // yet (zero), the local one is. The opening shot comes from the local one
        // -- the run that found this opened every game over the world origin.
        {
            std::vector<Entity> es2;
            rtsScene(es2);
            es2[0].center = glm::vec3(0.0f);
            es2[0].rotation = glm::vec3(0.0f);
            camerasys::CameraSystem c2;
            c2.setGround([](float, float) { return 0.0f; });
            c2.update(es2, 0.016f);   // no resolve: the cache stays stale
            c2.pose(1, p);
            std::snprintf(d, sizeof d, "eye (%.2f %.2f %.2f)", p.position.x, p.position.y,
                          p.position.z);
            check(dist(p.position, glm::vec3(0.0f, 60.0f, 80.0f)) < 0.01f,
                  "rts: the opening shot is read from the local transform", d);

            // Dragged in the editor before anyone steered it: it opens anew there.
            es2[0].localCenter += glm::vec3(30.0f, 0.0f, 0.0f);
            c2.update(es2, 0.016f);
            c2.pose(1, p);
            std::snprintf(d, sizeof d, "eye (%.2f %.2f %.2f)", p.position.x, p.position.y,
                          p.position.z);
            check(dist(p.position, glm::vec3(30.0f, 60.0f, 80.0f)) < 0.01f,
                  "rts: moved before it is steered, it follows the gizmo", d);

            // Steered, the view is the player's: the transform no longer counts.
            camerasys::CameraSystem::RtsInput in;
            in.zoom = 1.0f;
            c2.rtsInput(1, in);
            c2.update(es2, 0.016f);
            es2[0].localCenter += glm::vec3(500.0f, 0.0f, 0.0f);
            for (int i = 0; i < 300; ++i) c2.update(es2, 0.016f);
            c2.rtsView(1, v);
            std::snprintf(d, sizeof d, "focus (%.2f, %.2f) at %.1f m", v.focus.x, v.focus.z, v.dist);
            check(std::abs(v.focus.x - 30.0f) < 0.01f && std::abs(v.dist - 85.0f) < 0.01f,
                  "rts: once steered, moving the entity does not snap the view back", d);
        }

        // A camera from the Add menu looks at the horizon: no ground in its view.
        // It opens on the ground under itself, half-way through the zoom.
        {
            std::vector<Entity> ea;
            addCam(add(ea, 1, -1, glm::vec3(10.0f, 1.2f, -5.0f), glm::vec3(0.0f)),
                   CameraComponent::Rts);
            camerasys::CameraSystem ca;
            ca.setGround([](float, float) { return 0.0f; });
            frame(ea, ca, 0.016f);
            got = ca.rtsView(1, v) && ca.pose(1, p);
            std::snprintf(d, sizeof d, "focus (%.2f, %.2f) at %.1f m, eye y %.1f",
                          v.focus.x, v.focus.z, v.dist, p.position.y);
            check(got && std::abs(v.focus.x - 10.0f) < 1e-3f && std::abs(v.focus.z + 5.0f) < 1e-3f &&
                      std::abs(v.dist - 100.0f) < 0.01f && p.position.y > 40.0f,
                  "rts: a camera aimed at the horizon opens over its own spot", d);
        }
    }

    std::printf("\n%s\n", failures == 0 ? "camcheck: all good"
                                        : "camcheck: FAILURES above");
    return failures == 0 ? 0 : 1;
}
