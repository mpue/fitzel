#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include <fitzel/world/Model.hpp>   // SkeletonJoint, ModelData

// --- Pushed limbs: a shove the figure gives way to and comes back from ----------
// A finger poking a hand, a ball striking a shin: the limb should swing away from
// it and come back to where the animation has it, not stand there like a statue.
// This gives a figure's joints a turn of their own on top of the pose, after the
// animation and the IK and before the spring bones (so what hangs on a pushed
// limb swings after it) and the skinning:
//
//   - A push names the bone that was struck, the point on the skin, and how fast
//     to shove (world units per second -- a light tap is slow, a hard shove
//     fast): struck at the far end of the limb, that is how fast the point
//     starts off; struck nearer the joint the same shove turns the limb less, as
//     a door pushed near its hinge.
//   - The joints that give way are the ones the push names that hold the struck
//     bone: the shoulder and the elbow for a forearm, all three for a hand. Each
//     takes a share of the shove by its lever -- the joint furthest from the
//     point turns the most, as a whole arm swings at the shoulder -- times a
//     weight the name can carry ("lShin:0.4" for a knee that should bend little).
//   - The named joints BELOW the struck bone are carried along and lag behind:
//     they turn back by `lag` of the shove, so a struck upper arm swings with a
//     loose forearm and hand.
//   - Each joint is a turn on a damped spring back to the pose, `frequency` Hz,
//     `damping` the ratio (0 swings on, 1 comes back without overshooting), never
//     more than `maxAngle` off it. Pushes add up; a figure at rest again costs
//     nothing.
//
// The turns live in the model's space, so a figure that walks or turns while it
// swings back carries them along.
namespace bonepush {

struct Settings {
    float frequency = 1.5f;   // Hz: how fast a pushed joint swings back
    float damping   = 0.35f;  // damping ratio: 0 swings on, 1 comes back at once
    float maxAngle  = 45.0f;  // degrees a joint may give way off its pose
    float lag       = 0.35f;  // share of the shove the joints below the struck bone hold back
};

class System {
public:
    // Push figure `id` (drawn from `model`): bone `bone` struck at world point
    // `at`, shoved at `vel` (world units / s; the speed the point starts off at
    // when it is the far end of the limb). `joints`: the joints
    // that give way, comma-separated, each "name" or "name:weight"; empty = the
    // struck bone and the two above it. Taken the next time the figure is posed.
    // False for an unknown bone, or when no named joint holds the struck bone.
    bool push(int id, const fitzel::ModelData& model, const std::string& bone, const glm::vec3& at,
              const glm::vec3& vel, const std::string& joints, const Settings& s);
    // Turn the pushed joints of figure `id`. `palette` is the pose as
    // sampleSkeleton gave it (and the IK bent it), changed in place; `toWorld`
    // takes the model's space to the world's. dt <= 0 holds the turns.
    void apply(int id, const fitzel::ModelData& model, const glm::mat4& toWorld,
               std::vector<glm::mat4>& palette, float dt);
    // Anything to apply for figure `id` (swinging, or a push waiting)?
    bool active(int id) const { return m_figures.count(id) > 0; }
    // Forget one figure, or all (Play started or stopped).
    void forget(int id) { m_figures.erase(id); }
    void clear() { m_figures.clear(); }

    // How far joint `joint` of figure `id` is turned off its pose now, degrees;
    // joint -1: the most any of its joints is. 0 at rest.
    float angleOf(int id, int joint = -1) const;

private:
    struct Joint {
        int       joint = -1;
        int       depth = 0;
        glm::vec3 turn{0.0f};   // rotation vector off the pose (model space, radians)
        glm::vec3 spin{0.0f};   // its rate, radians / s
        float     frequency = 1.5f, damping = 0.35f, maxRad = 0.785f;
    };
    struct Push {
        int                                hit = -1;   // the struck joint
        glm::vec3                          at{0.0f}, vel{0.0f};
        std::vector<std::pair<int, float>> joints;     // joint, weight
        Settings                           s;
    };
    struct Figure {
        const fitzel::ModelData* model = nullptr;
        std::vector<Joint>       list;      // parents first
        std::vector<Push>        pending;
    };
    Joint& jointOf(Figure& f, int joint, const Settings& s);

    std::unordered_map<int, Figure> m_figures;
};

} // namespace bonepush
