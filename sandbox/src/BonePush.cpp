#include "BonePush.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

#include <glm/gtc/quaternion.hpp>

#include "LimbIK.hpp"   // joints() / palette() / rotateSubtree()

namespace bonepush {

namespace {

std::string trimmed(const std::string& s) {
    const auto a = s.find_first_not_of(" \t");
    const auto b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

int indexOf(const std::vector<fitzel::SkeletonJoint>& skel, const std::string& name) {
    for (std::size_t k = 0; k < skel.size(); ++k)
        if (skel[k].name == name) return static_cast<int>(k);
    return -1;
}

int depthOf(const std::vector<fitzel::SkeletonJoint>& skel, int j) {
    int d = 0;
    for (int k = skel[static_cast<std::size_t>(j)].parent; k >= 0 && d < 512;
         k = skel[static_cast<std::size_t>(k)].parent)
        ++d;
    return d;
}

// Is `j` joint `holder` itself or somewhere below it?
bool holds(const std::vector<fitzel::SkeletonJoint>& skel, int j, int holder) {
    for (int k = j, n = 0; k >= 0 && n < 512; k = skel[static_cast<std::size_t>(k)].parent, ++n)
        if (k == holder) return true;
    return false;
}

} // namespace

System::Joint& System::jointOf(Figure& f, int joint, const Settings& s) {
    auto it = std::find_if(f.list.begin(), f.list.end(), [&](const Joint& j) { return j.joint == joint; });
    if (it == f.list.end()) {
        Joint j;
        j.joint = joint;
        j.depth = depthOf(f.model->skeleton, joint);
        f.list.push_back(j);
        // Parents first: a joint turns from where its parent turned it.
        std::stable_sort(f.list.begin(), f.list.end(), [](const Joint& a, const Joint& b) { return a.depth < b.depth; });
        it = std::find_if(f.list.begin(), f.list.end(), [&](const Joint& j) { return j.joint == joint; });
    }
    // The latest push says how it swings back.
    it->frequency = std::max(s.frequency, 0.05f);
    it->damping   = std::clamp(s.damping, 0.0f, 2.0f);
    it->maxRad    = glm::radians(std::clamp(s.maxAngle, 0.0f, 120.0f));
    return *it;
}

bool System::push(int id, const fitzel::ModelData& model, const std::string& bone, const glm::vec3& at,
                  const glm::vec3& vel, const std::string& joints, const Settings& s) {
    const auto& skel = model.skeleton;
    const int hit = indexOf(skel, bone);
    if (hit < 0) return false;

    Push p;
    p.hit = hit;
    p.at  = at;
    p.vel = vel;
    p.s   = s;
    std::stringstream ss(joints);
    std::string part;
    while (std::getline(ss, part, ',')) {
        part = trimmed(part);
        if (part.empty()) continue;
        float w = 1.0f;
        if (const auto colon = part.find(':'); colon != std::string::npos) {
            w    = std::max(0.0f, static_cast<float>(std::atof(part.c_str() + colon + 1)));
            part = trimmed(part.substr(0, colon));
        }
        const int j = indexOf(skel, part);
        if (j >= 0 && w > 0.0f) p.joints.push_back({j, w});
    }
    if (p.joints.empty())   // the struck bone and the two above it
        for (int k = hit, n = 0; k >= 0 && n < 3; k = skel[static_cast<std::size_t>(k)].parent, ++n)
            p.joints.push_back({k, 1.0f});
    const bool held = std::any_of(p.joints.begin(), p.joints.end(),
                                  [&](const std::pair<int, float>& j) { return holds(skel, hit, j.first); });
    if (!held) return false;

    Figure& f = m_figures[id];
    if (f.model != &model) f = Figure{};   // pushes meant for another model are void
    f.model = &model;
    f.pending.push_back(std::move(p));
    return true;
}

void System::apply(int id, const fitzel::ModelData& model, const glm::mat4& toWorld,
                   std::vector<glm::mat4>& palette, float dt) {
    const auto it = m_figures.find(id);
    if (it == m_figures.end()) return;
    Figure& f = it->second;
    if (f.model != &model) { m_figures.erase(it); return; }   // its model was swapped
    const auto& skel = model.skeleton;
    if (palette.size() < skel.size()) return;

    // Each joint swings back towards its pose. A frame that took long (a hitch,
    // the editor waking up) is not simulated in full: one giant step would fling it.
    const float h     = std::min(dt, 0.1f);
    const int   steps = h > 0.0f ? std::max(1, static_cast<int>(std::ceil(h * 240.0f))) : 0;
    const float sub   = steps > 0 ? h / static_cast<float>(steps) : 0.0f;
    for (Joint& j : f.list) {
        const float w = 6.2831853f * j.frequency;
        for (int i = 0; i < steps; ++i) {
            j.spin += (-w * w * j.turn - 2.0f * j.damping * w * j.spin) * sub;
            j.turn += j.spin * sub;
        }
        // Held within the angle it may give way: past it the joint rests on the
        // edge, and what carried it outwards is spent.
        if (const float a = glm::length(j.turn); a > j.maxRad && a > 1e-9f) {
            const glm::vec3 n = j.turn / a;
            j.turn = n * j.maxRad;
            if (const float out = glm::dot(j.spin, n); out > 0.0f) j.spin -= out * n;
        }
    }

    // The pose with the turns on it, parents first.
    std::vector<glm::mat4> G = ik::joints(palette, skel);
    for (const Joint& j : f.list) {
        const float a = glm::length(j.turn);
        if (a < 1e-6f) continue;
        ik::rotateSubtree(G, skel, j.joint, glm::vec3(G[static_cast<std::size_t>(j.joint)][3]),
                          glm::angleAxis(a, j.turn / a));
    }

    // Pushes waiting, met on the pose as it is drawn now. The joints that hold the
    // struck bone share the shove by their levers: joint j turns at
    // w_j (r_j x v) / sum_k w_k L_k^2, r the lever to the struck point and L the
    // limb's length below the joint (or the lever, if that is longer). Struck at
    // the far end of one joint's limb the point moves at exactly v; struck near
    // the joint it turns less, by r / L, as a door pushed near its hinge -- the
    // shove is an impulse, the limb's inertia grows with its length. With
    // several joints the far one turns the most.
    if (!f.pending.empty()) {
        const glm::mat4 toModel = glm::inverse(toWorld);
        const std::vector<Push> pending = std::move(f.pending);
        f.pending.clear();
        const auto posOf = [&](int j) { return glm::vec3(G[static_cast<std::size_t>(j)][3]); };
        for (const Push& p : pending) {
            const glm::vec3 at  = glm::vec3(toModel * glm::vec4(p.at, 1.0f));
            const glm::vec3 vel = glm::mat3(toModel) * p.vel;
            float den = 0.0f;
            for (const auto& [j, w] : p.joints) {
                if (!holds(skel, p.hit, j)) continue;
                float L = glm::length(at - posOf(j));
                for (int k = 0; k < static_cast<int>(skel.size()); ++k)
                    if (k != j && holds(skel, k, j)) L = std::max(L, glm::length(posOf(k) - posOf(j)));
                den += w * L * L;
            }
            if (den < 1e-12f) continue;
            glm::vec3 total(0.0f);
            for (const auto& [j, w] : p.joints) {
                if (!holds(skel, p.hit, j)) continue;
                const glm::vec3 r = at - posOf(j);
                glm::vec3 kick = w * glm::cross(r, vel) / den;
                if (const float k = glm::length(kick); k > 40.0f) kick *= 40.0f / k;
                jointOf(f, j, p.s).spin += kick;
                total += kick;
            }
            // What the struck bone carries lags behind the turn.
            if (p.s.lag > 0.0f)
                for (const auto& [j, w] : p.joints)
                    if (j != p.hit && holds(skel, j, p.hit))
                        jointOf(f, j, p.s).spin -= std::min(p.s.lag * w, 1.0f) * total;
        }
    }
    palette = ik::palette(G, skel);

    // Back at rest: nothing more to do for this figure until the next push.
    const bool moving = std::any_of(f.list.begin(), f.list.end(), [](const Joint& j) {
        return glm::length(j.turn) > 1e-4f || glm::length(j.spin) > 1e-3f;
    });
    if (!moving && f.pending.empty()) m_figures.erase(it);
}

float System::angleOf(int id, int joint) const {
    const auto it = m_figures.find(id);
    if (it == m_figures.end()) return 0.0f;
    float most = 0.0f;
    for (const Joint& j : it->second.list)
        if (joint < 0 || j.joint == joint) most = std::max(most, glm::degrees(glm::length(j.turn)));
    return most;
}

} // namespace bonepush
