// pushcheck -- pushed limbs (BonePush.hpp), measured on a made-up figure.
//
// A hip, an arm hanging from a shoulder (shoulder, elbow, hand, a finger) and a
// leg (thigh, shin, foot). Struck at the hand, the arm swings forward from the
// shoulder and bends a little at the elbow; struck at its far end the point
// starts off at the speed asked for, struck near the shoulder the same shove
// turns it less; it swings back past its pose and settles (or not, fully
// damped); never further than the largest angle; struck at the upper arm the
// shoulder alone gives way and the forearm lags; a weight keeps a knee nearly
// straight; a bone no named joint holds, or an unknown one, is refused; with no
// joints named the bone and the two above it give way; a figure turned in the
// world is pushed the way the world says; at rest the figure is forgotten;
// dt 0 holds. No GL.
//
//   build/linux/bin/pushcheck

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "../src/BonePush.hpp"

namespace {

int failures = 0;
void check(bool ok, const std::string& what, const std::string& detail = {}) {
    std::printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what.c_str(), detail.empty() ? "" : "  -- ",
                detail.c_str());
    if (!ok) ++failures;
}
std::string num(float v) {
    char b[48];
    std::snprintf(b, sizeof b, "%.3f", v);
    return b;
}

enum { Hip, Shoulder, Elbow, Hand, Finger, Thigh, Shin, Foot, Count };

fitzel::SkeletonJoint joint(const char* name, int parent, glm::vec3 at) {
    fitzel::SkeletonJoint j;
    j.name        = name;
    j.parent      = parent;
    j.inverseBind = glm::translate(glm::mat4(1.0f), -at);
    return j;
}

const glm::vec3 kShoulder{0.2f, 1.5f, 0.0f}, kElbow{0.2f, 1.2f, 0.0f}, kHand{0.2f, 0.95f, 0.0f},
                kFinger{0.2f, 0.85f, 0.0f}, kThigh{0.1f, 1.0f, 0.0f}, kShin{0.1f, 0.55f, 0.0f},
                kFoot{0.1f, 0.1f, 0.0f};
const glm::vec3 kHandPoint{0.2f, 0.9f, 0.04f};   // on the skin of the hand, in front

fitzel::ModelData figure() {
    fitzel::ModelData m;
    m.skeleton = {joint("hip", -1, {0, 1.0f, 0}), joint("shoulder", Hip, kShoulder), joint("elbow", Shoulder, kElbow),
                  joint("hand", Elbow, kHand),    joint("finger", Hand, kFinger),    joint("thigh", Hip, kThigh),
                  joint("shin", Thigh, kShin),    joint("foot", Shin, kFoot)};
    return m;
}

std::vector<glm::mat4> rest() { return std::vector<glm::mat4>(Count, glm::mat4(1.0f)); }

// Where the palette puts a bind-space point, in the world.
glm::vec3 moved(const glm::mat4& toWorld, const std::vector<glm::mat4>& pal, int j, glm::vec3 p) {
    return glm::vec3(toWorld * pal[static_cast<std::size_t>(j)] * glm::vec4(p, 1.0f));
}

// Angle between a bone's direction at rest and as posed (degrees).
float bent(const std::vector<glm::mat4>& pal, int j, glm::vec3 from, glm::vec3 to) {
    const glm::vec3 a = glm::normalize(to - from);
    const glm::vec3 b = glm::normalize(glm::vec3(pal[static_cast<std::size_t>(j)] * glm::vec4(to, 1.0f)) -
                                       glm::vec3(pal[static_cast<std::size_t>(j)] * glm::vec4(from, 1.0f)));
    return glm::degrees(std::acos(glm::clamp(glm::dot(a, b), -1.0f, 1.0f)));
}

constexpr float kDt = 1.0f / 60.0f;
const char* kArm = "shoulder, elbow, hand";

} // namespace

int main() {
    const fitzel::ModelData m = figure();
    const glm::mat4 I(1.0f);

    // --- Struck at the hand ---------------------------------------------------
    {
        bonepush::System sys;
        bonepush::Settings s;
        const bool ok = sys.push(1, m, "hand", kHandPoint, {0, 0, 1.0f}, kArm, s);
        check(ok, "a push at the hand is taken");
        auto pal = rest();
        sys.apply(1, m, I, pal, kDt);   // the push is met
        check(glm::length(moved(I, pal, Hand, kHandPoint) - kHandPoint) < 1e-5f,
              "the frame the push is met nothing has moved yet");

        float most = 0.0f, mostShoulder = 0.0f, mostElbow = 0.0f, mostHand = 0.0f, least = 0.0f;
        int   crossings = 0;
        float prevZ = 0.0f;
        for (int f = 0; f < 600; ++f) {
            auto p = rest();
            sys.apply(1, m, I, p, kDt);
            const float z = moved(I, p, Hand, kHandPoint).z - kHandPoint.z;
            if (f < 60) {
                most = std::max(most, z);
                mostShoulder = std::max(mostShoulder, sys.angleOf(1, Shoulder));
                mostElbow    = std::max(mostElbow, sys.angleOf(1, Elbow));
                mostHand     = std::max(mostHand, sys.angleOf(1, Hand));
            }
            least = std::min(least, z);
            if (f > 0 && (z > 0.0f) != (prevZ > 0.0f)) ++crossings;
            prevZ = z;
        }
        check(most > 0.05f, "the hand swings forward", "most " + num(most) + " m");
        check(mostShoulder > mostElbow && mostElbow > mostHand,
              "the shoulder gives way most, then the elbow, the hand least",
              num(mostShoulder) + " / " + num(mostElbow) + " / " + num(mostHand) + " deg");
        check(least < -0.005f && crossings >= 2, "it swings back past its pose",
              "least " + num(least) + " m, crossings " + std::to_string(crossings));
        auto pend = rest();
        sys.apply(1, m, I, pend, kDt);
        check(glm::length(moved(I, pend, Hand, kHandPoint) - kHandPoint) < 1e-3f,
              "after ten seconds it is back on its pose");
        check(!sys.active(1), "at rest the figure is forgotten");
    }

    // --- The far end starts off at the speed asked for; near the joint less ------
    {
        bonepush::System sys;
        bonepush::Settings s;
        sys.push(1, m, "finger", kFinger, {0, 0, 1.0f}, "shoulder", s);
        auto p = rest();
        sys.apply(1, m, I, p, kDt);
        auto p1 = rest();
        sys.apply(1, m, I, p1, kDt);
        const glm::vec3 v = (moved(I, p1, Finger, kFinger) - kFinger) / kDt;
        check(std::abs(v.z - 1.0f) < 0.12f && std::abs(v.x) < 0.05f,
              "struck at its far end the point starts off at the speed asked for",
              "v = " + num(v.x) + ", " + num(v.y) + ", " + num(v.z));
        float turn[2];
        const glm::vec3 at[2] = {{0.2f, 0.9f, 0.04f}, {0.2f, 1.4f, 0.04f}};
        for (int k = 0; k < 2; ++k) {
            bonepush::System s2;
            s2.push(1, m, k == 0 ? "hand" : "shoulder", at[k], {0, 0, 1.0f}, "shoulder", s);
            turn[k] = 0.0f;
            for (int f = 0; f < 30; ++f) {
                auto q = rest();
                s2.apply(1, m, I, q, kDt);
                turn[k] = std::max(turn[k], s2.angleOf(1, Shoulder));
            }
        }
        check(turn[1] < 0.25f * turn[0], "struck near the shoulder the same shove turns the arm less",
              "at the hand " + num(turn[0]) + ", near the shoulder " + num(turn[1]) + " deg");
    }

    // --- Fully damped: back without swinging past ------------------------------
    {
        bonepush::System sys;
        bonepush::Settings s;
        s.damping = 1.0f;
        sys.push(1, m, "hand", kHandPoint, {0, 0, 1.0f}, kArm, s);
        float least = 0.0f;
        for (int f = 0; f < 600; ++f) {
            auto p = rest();
            sys.apply(1, m, I, p, kDt);
            least = std::min(least, moved(I, p, Hand, kHandPoint).z - kHandPoint.z);
        }
        check(least > -0.003f, "fully damped it comes back without swinging past", "least " + num(least) + " m");
    }

    // --- The largest angle ------------------------------------------------------
    {
        bonepush::System sys;
        bonepush::Settings s;
        s.maxAngle = 30.0f;
        sys.push(1, m, "hand", kHandPoint, {0, 0, 40.0f}, kArm, s);
        float most = 0.0f;
        for (int f = 0; f < 120; ++f) {
            auto p = rest();
            sys.apply(1, m, I, p, kDt);
            most = std::max(most, sys.angleOf(1));
        }
        check(most > 25.0f && most <= 30.0f + 1e-3f, "a hard shove stops at the largest angle", num(most) + " deg");
    }

    // --- Struck at the upper arm: the forearm lags ------------------------------
    {
        bonepush::System sys;
        bonepush::Settings s;
        const glm::vec3 at{0.2f, 1.33f, 0.04f};
        sys.push(1, m, "shoulder", at, {0, 0, 6.0f}, kArm, s);
        float upper = 0.0f, fore = 0.0f;
        for (int f = 0; f < 8; ++f) {   // about the top of the swing
            auto p = rest();
            sys.apply(1, m, I, p, kDt);
            upper = bent(p, Shoulder, kShoulder, kElbow);
            fore  = bent(p, Elbow, kElbow, kHand);
        }
        check(upper > 2.0f, "struck at the upper arm the shoulder gives way", num(upper) + " deg");
        check(fore < upper * 0.8f && fore > upper * 0.3f, "the forearm swings along, lagging behind",
              "upper arm " + num(upper) + ", forearm " + num(fore) + " deg");
        auto p0 = rest();
        sys.apply(1, m, I, p0, 0.0f);
        auto p1 = rest();
        sys.apply(1, m, I, p1, 0.0f);
        check(glm::length(moved(I, p0, Hand, kHand) - moved(I, p1, Hand, kHand)) < 1e-6f, "dt 0 holds the turns");
    }

    // --- A weight keeps a knee nearly straight ---------------------------------
    {
        const glm::vec3 at{0.1f, 0.3f, 0.05f};   // on the shin
        float knee[2];
        for (int k = 0; k < 2; ++k) {
            bonepush::System sys;
            bonepush::Settings s;
            sys.push(1, m, "shin", at, {0, 0, -3.0f}, k == 0 ? "thigh, shin, foot" : "thigh, shin:0.05, foot", s);
            knee[k] = 0.0f;
            for (int f = 0; f < 30; ++f) {
                auto p = rest();
                sys.apply(1, m, I, p, kDt);
                knee[k] = std::max(knee[k], sys.angleOf(1, Shin));
            }
        }
        check(knee[0] > 1.5f && knee[1] < knee[0] * 0.15f, "a knee weighted 0.05 bends little",
              num(knee[0]) + " -> " + num(knee[1]) + " deg");
    }

    // --- Refused pushes, the default joints ------------------------------------
    {
        bonepush::System sys;
        bonepush::Settings s;
        check(!sys.push(1, m, "hip", {0, 1, 0.1f}, {0, 0, 1}, kArm, s), "a bone no named joint holds is refused");
        check(!sys.push(1, m, "tail", {0, 1, 0.1f}, {0, 0, 1}, kArm, s), "an unknown bone is refused");
        check(!sys.active(1), "a refused push leaves the figure alone");
        check(sys.push(1, m, "finger", {0.2f, 0.85f, 0.03f}, {0, 0, 1}, "", s), "no joints named: taken");
        for (int f = 0; f < 10; ++f) {
            auto p = rest();
            sys.apply(1, m, I, p, kDt);
        }
        check(sys.angleOf(1, Elbow) > 0.0f && sys.angleOf(1, Hand) > 0.0f && sys.angleOf(1, Shoulder) == 0.0f,
              "...the finger's bone and the two above it give way, nothing higher",
              "shoulder " + num(sys.angleOf(1, Shoulder)) + ", elbow " + num(sys.angleOf(1, Elbow)));
    }

    // --- A figure turned in the world -------------------------------------------
    {
        bonepush::System sys;
        bonepush::Settings s;
        // Turned a quarter round Y and stood 5 m off: model +Z is world +X.
        const glm::mat4 W = glm::translate(I, {5, 0, 0}) * glm::rotate(I, glm::radians(90.0f), {0, 1, 0});
        const glm::vec3 atW = glm::vec3(W * glm::vec4(kFinger, 1.0f));
        sys.push(1, m, "finger", atW, {1.0f, 0, 0}, "shoulder", s);
        auto p = rest();
        sys.apply(1, m, W, p, kDt);
        auto p1 = rest();
        sys.apply(1, m, W, p1, kDt);
        const glm::vec3 v = (moved(W, p1, Finger, kFinger) - atW) / kDt;
        check(std::abs(v.x - 1.0f) < 0.12f && std::abs(v.z) < 0.05f, "a turned figure is pushed the way the world says",
              "v = " + num(v.x) + ", " + num(v.y) + ", " + num(v.z));
    }

    std::printf("%s\n", failures ? "FAILED" : "all good");
    return failures ? 1 : 0;
}
