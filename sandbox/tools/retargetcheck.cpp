// retargetcheck -- the retargeting pipeline end to end, without a window.
//
//   1. finds Blender and converts a motion file with it (cached),
//   2. reads the motion and a character, maps both onto the humanoid template
//      and prints the maps (plus synthetic Mixamo / Unreal / BVH skeletons,
//      whose expected maps are known),
//   3. retargets the motion and compares it, frame by frame and bone by bone,
//      with a reference clip already in a file (the Python prototype's walk_f
//      on Vicky) -- angles in degrees, hip position in centimetres,
//   4. bakes it into a copy of the character, repairs included, and loads that
//      back through the engine's own loader.
//
//   retargetcheck [--src motion.fbx] [--target char.glb] [--ref model.glb clip]
//                 [--noref] [--out dir]
//   retargetcheck --bake char.glb    -- write a character's recipe into it, as
//                                       the window's Write button does
//   retargetcheck --usd char.usd [out.glb] -- a USD character written as the
//                                       .glb the window would make of it (into
//                                       the temp folder unless out is given),
//                                       posed beside the USD and compared
// The USD character part (RigGlb.hpp) always runs, on a little file of its own.
// Exit code 0 when every check passed.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <fitzel/world/Model.hpp>
#include <fitzel/world/Usd.hpp>

#include "../src/Blender.hpp"
#include "../src/Retarget.hpp"
#include "../src/RigGlb.hpp"

namespace fs = std::filesystem;
using namespace retarget;

namespace {

int g_fail = 0;
void check(bool ok, const char* what) {
    std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what);
    if (!ok) ++g_fail;
}

glm::mat3 rotOf(const glm::mat4& m) {
    glm::mat3 r(m);
    for (int c = 0; c < 3; ++c) r[c] = glm::normalize(r[c]);
    return r;
}
float angleDeg(const glm::mat3& a, const glm::mat3& b) {
    const glm::mat3 d = glm::transpose(a) * b;
    const float c = std::clamp((d[0][0] + d[1][1] + d[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f);
    return std::acos(c) * 57.29578f;
}

void printMap(const Rig& r, const BoneMap& m) {
    int g = -1;
    for (int s = 0; s < SlotCount; ++s) {
        if (slotInfo(s).group != g) { g = slotInfo(s).group; std::printf("    %s:", groupName(g)); }
        const int n = m[static_cast<std::size_t>(s)];
        std::printf(" %s=%s", slotInfo(s).label, n >= 0 ? r.nodes[static_cast<std::size_t>(n)].name.c_str() : "-");
        if (s + 1 == SlotCount || slotInfo(s + 1).group != g) std::printf("\n");
    }
}

// A skeleton from (name, parent name) pairs, for the naming tests.
Rig synthetic(const std::vector<std::pair<std::string, std::string>>& bones) {
    Rig r;
    for (const auto& [name, parent] : bones) {
        Node n;
        n.name = name;
        n.parent = parent.empty() ? -1 : r.find(parent);
        n.joint = true;
        r.order.push_back(static_cast<int>(r.nodes.size()));
        r.nodes.push_back(n);
    }
    return r;
}

std::string slotBone(const Rig& r, const BoneMap& m, int s) {
    const int n = m[static_cast<std::size_t>(s)];
    return n >= 0 ? r.nodes[static_cast<std::size_t>(n)].name : std::string("-");
}

void namingTests() {
    std::printf("\n== naming conventions\n");
    {
        const std::string p = "mixamorig:";
        std::vector<std::pair<std::string, std::string>> b = {
            {p + "Hips", ""}, {p + "Spine", p + "Hips"}, {p + "Spine1", p + "Spine"}, {p + "Spine2", p + "Spine1"},
            {p + "Neck", p + "Spine2"}, {p + "Head", p + "Neck"}, {p + "HeadTop_End", p + "Head"}};
        for (const char* S : {"Left", "Right"}) {
            const std::string s = S;
            b.push_back({p + s + "Shoulder", p + "Spine2"});
            b.push_back({p + s + "Arm", p + s + "Shoulder"});
            b.push_back({p + s + "ForeArm", p + s + "Arm"});
            b.push_back({p + s + "Hand", p + s + "ForeArm"});
            for (const char* F : {"Thumb", "Index", "Middle", "Ring", "Pinky"})
                for (int k = 1; k <= 4; ++k)
                    b.push_back({p + s + "Hand" + F + std::to_string(k),
                                 k == 1 ? p + s + "Hand" : p + s + "Hand" + F + std::to_string(k - 1)});
            b.push_back({p + s + "UpLeg", p + "Hips"});
            b.push_back({p + s + "Leg", p + s + "UpLeg"});
            b.push_back({p + s + "Foot", p + s + "Leg"});
            b.push_back({p + s + "ToeBase", p + s + "Foot"});
            b.push_back({p + s + "Toe_End", p + s + "ToeBase"});
        }
        const Rig r = synthetic(b);
        const BoneMap m = autoMap(r);
        std::printf("  Mixamo: %d of %d slots\n", mappedCount(m), SlotCount);
        check(slotBone(r, m, Hips) == p + "Hips" && slotBone(r, m, Spine) == p + "Spine" &&
              slotBone(r, m, Chest) == p + "Spine1" && slotBone(r, m, UpperChest) == p + "Spine2", "Mixamo spine");
        check(slotBone(r, m, LUpperArm) == p + "LeftArm" && slotBone(r, m, LLowerArm) == p + "LeftForeArm" &&
              slotBone(r, m, LShoulder) == p + "LeftShoulder", "Mixamo left arm");
        check(slotBone(r, m, RUpperLeg) == p + "RightUpLeg" && slotBone(r, m, RLowerLeg) == p + "RightLeg" &&
              slotBone(r, m, RToes) == p + "RightToeBase", "Mixamo right leg");
        check(slotBone(r, m, LLittle3) == p + "LeftHandPinky3" && slotBone(r, m, RThumb1) == p + "RightHandThumb1",
              "Mixamo fingers");
        check(mappedCount(m) == SlotCount - 2, "Mixamo: everything but pelvis and upper neck");
    }
    {
        std::vector<std::pair<std::string, std::string>> b = {
            {"root", ""}, {"pelvis", "root"}, {"spine_01", "pelvis"}, {"spine_02", "spine_01"},
            {"spine_03", "spine_02"}, {"spine_04", "spine_03"}, {"spine_05", "spine_04"}, {"neck_01", "spine_05"},
            {"neck_02", "neck_01"}, {"head", "neck_02"}};
        for (const char* s : {"l", "r"}) {
            const std::string x = std::string("_") + s;
            b.push_back({"clavicle" + x, "spine_05"});
            b.push_back({"upperarm" + x, "clavicle" + x});
            b.push_back({"upperarm_twist_01" + x, "upperarm" + x});
            b.push_back({"lowerarm" + x, "upperarm" + x});
            b.push_back({"hand" + x, "lowerarm" + x});
            b.push_back({"index_metacarpal" + x, "hand" + x});
            b.push_back({"index_01" + x, "index_metacarpal" + x});
            b.push_back({"index_02" + x, "index_01" + x});
            b.push_back({"index_03" + x, "index_02" + x});
            b.push_back({"thigh" + x, "pelvis"});
            b.push_back({"thigh_twist_01" + x, "thigh" + x});
            b.push_back({"calf" + x, "thigh" + x});
            b.push_back({"foot" + x, "calf" + x});
            b.push_back({"ball" + x, "foot" + x});
        }
        const Rig r = synthetic(b);
        const BoneMap m = autoMap(r);
        std::printf("  Unreal 5: %d of %d slots\n", mappedCount(m), SlotCount);
        check(slotBone(r, m, Hips) == "pelvis" && slotBone(r, m, Pelvis) == "-", "UE hips are the pelvis");
        check(slotBone(r, m, Spine) == "spine_01" && slotBone(r, m, Chest) == "spine_03" &&
              slotBone(r, m, UpperChest) == "spine_05", "UE spine");
        check(slotBone(r, m, Neck) == "neck_01" && slotBone(r, m, UpperNeck) == "neck_02", "UE neck");
        check(slotBone(r, m, LLowerArm) == "lowerarm_l" && slotBone(r, m, RLowerLeg) == "calf_r" &&
              slotBone(r, m, LToes) == "ball_l" && slotBone(r, m, LIndex1) == "index_01_l", "UE limbs");
    }
    {
        std::vector<std::pair<std::string, std::string>> b = {
            {"Hips", ""}, {"LowerBack", "Hips"}, {"Spine", "LowerBack"}, {"Spine1", "Spine"},
            {"Neck", "Spine1"}, {"Neck1", "Neck"}, {"Head", "Neck1"}};
        for (const char* S : {"Left", "Right"}) {
            const std::string s = S, c = s.substr(0, 1);
            b.push_back({c + "HipJoint", "Hips"});
            b.push_back({s + "UpLeg", c + "HipJoint"});
            b.push_back({s + "Leg", s + "UpLeg"});
            b.push_back({s + "Foot", s + "Leg"});
            b.push_back({s + "ToeBase", s + "Foot"});
            b.push_back({s + "Shoulder", "Spine1"});
            b.push_back({s + "Arm", s + "Shoulder"});
            b.push_back({s + "ForeArm", s + "Arm"});
            b.push_back({s + "Hand", s + "ForeArm"});
            b.push_back({c + "Thumb", s + "Hand"});
        }
        const Rig r = synthetic(b);
        const BoneMap m = autoMap(r);
        std::printf("  CMU BVH: %d of %d slots\n", mappedCount(m), SlotCount);
        check(slotBone(r, m, Hips) == "Hips" && slotBone(r, m, Spine) == "LowerBack" &&
              slotBone(r, m, UpperChest) == "Spine1" && slotBone(r, m, UpperNeck) == "Neck1", "BVH spine");
        check(slotBone(r, m, LUpperLeg) == "LeftUpLeg" && slotBone(r, m, RLowerArm) == "RightForeArm" &&
              slotBone(r, m, LThumb1) == "LThumb", "BVH limbs");
    }
}

} // namespace
// Write `model`'s recipe into it -- the window's Write button without the window.
// --- A USD character as a .glb ----------------------------------------------------------

// Per material: the mean and the bounds of every corner a joint moves, the model
// posed at `sec` (joints and blend shapes). Corners no joint moves -- a stage --
// are left out: the .glb leaves them out too.
struct Posed { glm::dvec3 sum{0.0}; std::size_t n = 0; glm::dvec3 lo{1e30}, hi{-1e30}; };
std::map<std::string, Posed> posedGroups(const fitzel::ModelData& md, float sec) {
    std::map<std::string, Posed> out;
    const std::vector<glm::mat4> palette = fitzel::sampleSkeleton(md, 0, sec);
    std::vector<float> weights;
    fitzel::sampleMorphWeights(md, 0, sec, weights);
    std::vector<fitzel::Vertex> posed;
    for (const fitzel::ModelPrimitive& p : md.primitives) {
        if (p.skin.size() != static_cast<std::size_t>(p.vertexCount())) continue;
        fitzel::skinPrimitive(p, palette, posed, &weights);
        Posed& g = out[p.materialName];
        for (std::size_t t = 0; t + 2 < posed.size(); t += 3) {
            bool moved = false;
            for (std::size_t c = t; c < t + 3; ++c) {
                const fitzel::VertexSkin& s = p.skin[c];
                moved = moved || s.weights[0] + s.weights[1] + s.weights[2] + s.weights[3] > 0.0f;
            }
            if (!moved) continue;
            for (std::size_t c = t; c < t + 3; ++c) {
                const glm::dvec3 v(posed[c].position);
                g.sum += v;
                ++g.n;
                g.lo = glm::min(g.lo, v);
                g.hi = glm::max(g.hi, v);
            }
        }
    }
    return out;
}

// The worst difference (metres) between the USD and its .glb at `secs`, every
// material's mean and bounds; `groups` counts what was compared.
double poseDifference(const fitzel::ModelData& usd, const fitzel::ModelData& glb, const std::vector<float>& secs,
                      int& groups, std::string& worstAt) {
    double worst = 0.0;
    groups = 0;
    for (float sec : secs) {
        const auto a = posedGroups(usd, sec), b = posedGroups(glb, sec);
        for (const auto& [name, ga] : a) {
            if (ga.n == 0) continue;
            const auto it = b.find(name);
            if (it == b.end() || it->second.n != ga.n) {
                worst = 1e9;
                worstAt = name + " missing or of another size in the .glb";
                continue;
            }
            const Posed& gb = it->second;
            const glm::dvec3 d[3] = {ga.sum / double(ga.n) - gb.sum / double(gb.n), ga.lo - gb.lo, ga.hi - gb.hi};
            for (const glm::dvec3& v : d) {
                const double m = std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)});
                if (m > worst) {
                    worst = m;
                    worstAt = name + " at " + std::to_string(sec) + " s";
                }
            }
            ++groups;
        }
    }
    return worst;
}

// Two joints, A and A/B, in a SkelRoot that stands 10 m along X -- Z up and in
// centimetres, so the .glb must turn and scale its root; a triangle on B whose
// third corner a blend shape lifts; the clip turns B 90 degrees about Z and
// weights the shape up and back. A cube beside it moves with no joint: a stage.
const char* kUsdCharacter = R"(#usda 1.0
(
    upAxis = "Z"
    metersPerUnit = 0.01
    timeCodesPerSecond = 10
)

def SkelRoot "Figure" (
    prepend apiSchemas = ["SkelBindingAPI"]
)
{
    double3 xformOp:translate = (1000, 0, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]

    def Skeleton "Skel" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        uniform token[] joints = ["A", "A/B"]
        uniform matrix4d[] bindTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)), ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 100, 1))]
        uniform matrix4d[] restTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)), ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 100, 1))]
        rel skel:animationSource = </Figure/Skel/Anim>

        def SkelAnimation "Anim"
        {
            uniform token[] joints = ["A/B"]
            float3[] translations = [(0, 0, 100)]
            quatf[] rotations.timeSamples = {
                0: [(1, 0, 0, 0)],
                10: [(0.70710678, 0, 0, 0.70710678)],
            }
            half3[] scales = [(1, 1, 1)]
            uniform token[] blendShapes = ["lift"]
            float[] blendShapeWeights.timeSamples = {
                0: [0],
                5: [1],
                10: [0],
            }
        }
    }

    def Mesh "Body" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        point3f[] points = [(0, 0, 100), (100, 0, 100), (0, 0, 200)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        rel skel:skeleton = </Figure/Skel>
        int[] primvars:skel:jointIndices = [1, 1, 1] (
            interpolation = "vertex"
            elementSize = 1
        )
        float[] primvars:skel:jointWeights = [1, 1, 1] (
            interpolation = "vertex"
            elementSize = 1
        )
        uniform token[] skel:blendShapes = ["lift"]
        rel skel:blendShapeTargets = [</Figure/Body/Lift>]

        def BlendShape "Lift"
        {
            uniform vector3f[] offsets = [(0, 0, 50)]
            uniform int[] pointIndices = [2]
        }
    }

    def Cube "Stage"
    {
        double size = 100
    }
}
)";

void usdCharacterTests() {
    std::printf("\n== a USD character as .glb\n");
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "retargetcheck_usd";
    fs::create_directories(dir, ec);
    const std::string usd = (dir / "figure.usda").generic_string();
    { std::ofstream(usd, std::ios::binary) << kUsdCharacter; }
    fs::remove(rigglb::characterGlbFor(usd), ec);
    std::string err;
    const bool made = rigglb::fromUsd(usd, err);
    check(made, ("written beside it as figure.glb" + (made ? std::string() : " -- " + err)).c_str());
    if (!made) return;
    const std::string glb = rigglb::characterGlbFor(usd);
    const ModelInfo info = inspect(glb);
    check(info.ok && info.binary && info.skinned && !info.needsRepair(),
          "the window takes it as a character: one skin, every mesh on it, nothing to repair");
    check(info.clips.size() == 1, "its clip came along");
    check(loadRig(glb, false).ok(), "the retargeter reads its skeleton");
    const fitzel::ModelData a = fitzel::loadUsd(usd, true), b = fitzel::loadGltf(glb);
    check(b.animated() && b.skeleton.size() == 2 && b.morphs.size() == 1, "two joints and the blend shape, back through glTF");
    check(b.animated() && b.skeleton[0].baseParent == glm::mat4(1.0f) && std::abs(b.skeleton[0].restT.x - 10.0f) < 1e-4f,
          "the root took the stage's turn and centimetres: no armature, the figure 10 m along X");
    std::size_t tris = 0;
    for (const fitzel::ModelPrimitive& p : b.primitives) tris += p.vertices.size() / 24;
    check(tris == 1, "the stage no joint moves stays behind");
    int groups = 0;
    std::string where;
    const double d = poseDifference(a, b, {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}, groups, where);
    std::printf("  %d poses compared, worst %.4f mm%s%s\n", groups, d * 1000.0, where.empty() ? "" : " -- ", where.c_str());
    check(groups == 5 && d < 1e-5, "posed as the USD poses it, blend shape and all");
}

int usdOnly(const std::string& usd, std::string out) {
    std::error_code ec;
    if (out.empty()) out = (fs::temp_directory_path(ec) / (fs::path(usd).stem().string() + ".glb")).generic_string();
    const auto t0 = std::chrono::steady_clock::now();
    const fitzel::ModelData a = fitzel::loadUsd(usd, true);
    const auto t1 = std::chrono::steady_clock::now();
    std::string err;
    const bool ok = rigglb::write(a, out, err);
    const auto t2 = std::chrono::steady_clock::now();
    std::printf("%s -> %s: %s (read %.1f s, write %.1f s, %.1f MB)\n", usd.c_str(), out.c_str(), ok ? "written" : err.c_str(),
                std::chrono::duration<double>(t1 - t0).count(), std::chrono::duration<double>(t2 - t1).count(),
                ok ? static_cast<double>(fs::file_size(out, ec)) / 1e6 : 0.0);
    if (!ok) return 1;
    const ModelInfo info = inspect(out);
    std::printf("  skinned %d, needs repair %d, clips:", info.skinned, info.needsRepair());
    for (const std::string& c : info.clips) std::printf(" \"%s\"", c.c_str());
    std::printf("\n");
    const fitzel::ModelData b = fitzel::loadGltf(out);
    const Rig rig = loadRig(out, false);
    std::printf("  back through glTF: %zu joints, %zu clips, %zu blend-shape channels; retargeter: %d joints, %d of %d mapped\n",
                b.skeleton.size(), b.animations.size(), b.morphs.size(), rig.jointCount(), mappedCount(autoMap(rig)),
                SlotCount);
    if (!a.animated() || !b.animated()) return info.skinned ? 0 : 1;
    std::vector<float> secs;
    const float dur = a.animations[0].duration;
    for (int k = 0; k <= 8; ++k) secs.push_back(dur * static_cast<float>(k) / 8.0f);
    int groups = 0;
    std::string where;
    const double d = poseDifference(a, b, secs, groups, where);
    std::printf("  %d material poses compared at 9 times, worst %.4f mm%s%s\n", groups, d * 1000.0,
                where.empty() ? "" : " -- ", where.c_str());
    return d < 1e-4 ? 0 : 1;
}

int bakeOnly(const std::string& model) {
    Recipe r;
    if (!loadRecipe(model, r)) { std::printf("no recipe beside %s\n", model.c_str()); return 1; }
    std::map<std::string, Rig> rigs;
    const auto source = [&](const ClipEntry& e) -> const Rig* {
        const std::string file = sourceFile(model, e.source);
        auto it = rigs.find(file);
        if (it == rigs.end()) {
            std::string glb = file;
            if (blender::needsBlender(file)) {
                const blender::Result res = blender::toGlb(file);
                if (!res.ok) { std::printf("  %s\n", res.message.c_str()); return nullptr; }
                glb = res.glb;
            }
            it = rigs.emplace(file, loadRig(glb)).first;
        }
        return &it->second;
    };
    std::string msg;
    const bool ok = bakeAll(model, r, source, msg);
    std::printf("%s\n", msg.c_str());
    for (const std::string& c : inspect(model).clips) std::printf("  clip: %s\n", c.c_str());
    return ok ? 0 : 1;
}

int main(int argc, char** argv) {
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--bake") return bakeOnly(argv[i + 1]);
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--usd") return usdOnly(argv[i + 1], i + 2 < argc ? argv[i + 2] : "");
    std::string src = "D:/models/Motion/walk_normal_f.fbx";
    std::string target = "D:/fitzel_projects/treetest/models/vicky.glb.vor-claude-backup";
    std::string ref = "D:/fitzel_projects/treetest/models/vicky.glb", refClip = "walk_f";
    std::string outDir = (fs::temp_directory_path() / "retargetcheck").generic_string();
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--src" && i + 1 < argc) src = argv[++i];
        else if (a == "--target" && i + 1 < argc) target = argv[++i];
        else if (a == "--ref" && i + 2 < argc) { ref = argv[++i]; refClip = argv[++i]; }
        else if (a == "--noref") ref.clear();
        else if (a == "--out" && i + 1 < argc) outDir = argv[++i];
    }
    namingTests();
    usdCharacterTests();

    std::printf("\n== Blender\n");
    const blender::Install& bl = blender::find();
    std::printf("  %s  (version %s%s)\n", bl.exe.empty() ? "(none)" : bl.exe.c_str(), bl.version.c_str(),
                bl.chosen ? ", chosen" : ", found");
    // The rest needs real files (and Blender for an FBX). A machine without
    // them skips it rather than failing: the naming tests above still ran.
    std::error_code fe;
    if (!fs::exists(src, fe) || !fs::exists(target, fe) || (blender::needsBlender(src) && bl.exe.empty())) {
        std::printf("\n  files part skipped: %s / %s / Blender not all here\n", src.c_str(), target.c_str());
        std::printf("\n%s (%d failed)\n", g_fail ? "FAILED" : "all passed", g_fail);
        return g_fail ? 1 : 0;
    }
    if (!ref.empty() && !fs::exists(ref, fe)) ref.clear();
    std::string srcGlb = src;
    if (blender::needsBlender(src)) {
        const auto t0 = std::chrono::steady_clock::now();
        const blender::Result res = blender::toGlb(src);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("  %s -> %s: %s (%.1f s)\n", fs::path(src).filename().string().c_str(), res.glb.c_str(),
                    res.message.c_str(), secs);
        check(res.ok, "conversion");
        if (!res.ok) { std::printf("%s\n", res.log.c_str()); return 1; }
        srcGlb = res.glb;
    }

    std::printf("\n== source\n");
    const Rig srcRig = loadRig(srcGlb);
    std::printf("  %zu nodes, %d joints, %zu motions\n", srcRig.nodes.size(), srcRig.jointCount(), srcRig.motions.size());
    for (const Motion& m : srcRig.motions)
        std::printf("    \"%s\": %.0f fps, %.3f s, %d frames, %zu channels\n", m.name.c_str(), m.fps, m.duration,
                    m.frames(), m.channels.size());
    check(srcRig.ok() && !srcRig.motions.empty(), "source has a skeleton and a motion");
    const BoneMap sm = autoMap(srcRig);
    const int srcMotion = std::max(0, motionIndex(srcRig, ""));
    if (!srcRig.motions.empty())
        std::printf("  takes \"%s\"\n", srcRig.motions[static_cast<std::size_t>(srcMotion)].name.c_str());
    printMap(srcRig, sm);

    std::printf("\n== target\n");
    const Rig tgtRig = loadRig(target, false);
    std::printf("  %zu nodes, %d joints\n", tgtRig.nodes.size(), tgtRig.jointCount());
    check(tgtRig.ok(), "target has a skeleton");
    const BoneMap tm = autoMap(tgtRig);
    printMap(tgtRig, tm);
    std::printf("  mapped: source %d, target %d of %d\n", mappedCount(sm), mappedCount(tm), SlotCount);

    const Transfer tx(srcRig, sm, tgtRig, tm);
    check(tx.valid(), tx.valid() ? "transfer" : tx.problem().c_str());
    if (!tx.valid()) return 1;
    std::printf("  %d bones, hip scale %.3f, facing turn %.1f deg, %d more bones copied by name\n", tx.bones(),
                tx.hipScale(), std::atan2(tx.facing()[2][0], tx.facing()[0][0]) * 57.29578f, tx.copiedBones());

    // Bones copied by name: each turns away from its bind pose as its
    // namesake in the motion does (same rig family, so the same axes).
    if (tx.copiedBones() > 0) {
        std::vector<glm::mat4> sw, W;
        float worst = 0.0f;
        std::string worstName;
        const Motion& m0 = srcRig.motions[static_cast<std::size_t>(std::max(0, motionIndex(srcRig, "")))];
        const int mi = std::max(0, motionIndex(srcRig, ""));
        for (int k = 0; k < m0.frames(); k += 4) {
            srcRig.sample(mi, static_cast<float>(k) / m0.fps, sw);
            tx.pose(sw, glm::vec3(0.0f), W);
            for (int node : tx.animatedNodes()) {
                const std::string& name = tgtRig.nodes[static_cast<std::size_t>(node)].name;
                bool slot = false;
                for (int s = 0; s < SlotCount; ++s) slot = slot || tm[static_cast<std::size_t>(s)] == node;
                if (slot) continue;
                const int sn = srcRig.find(name);
                if (sn < 0) continue;
                // Local turn away from rest, target vs source.
                const int tp = tgtRig.nodes[static_cast<std::size_t>(node)].parent;
                const int sp = srcRig.nodes[static_cast<std::size_t>(sn)].parent;
                const glm::mat3 tl = glm::transpose(rotOf(W[static_cast<std::size_t>(tp)])) * rotOf(W[static_cast<std::size_t>(node)]);
                const glm::mat3 sl = glm::transpose(rotOf(sw[static_cast<std::size_t>(sp)])) * rotOf(sw[static_cast<std::size_t>(sn)]);
                const glm::mat3 td = glm::transpose(glm::mat3_cast(tgtRig.nodes[static_cast<std::size_t>(node)].r)) * tl;
                const glm::mat3 sd = glm::transpose(glm::mat3_cast(srcRig.nodes[static_cast<std::size_t>(sn)].r)) * sl;
                const float a = angleDeg(td, sd);
                if (a > worst) { worst = a; worstName = name; }
            }
        }
        std::printf("  copied bones: worst %.3f deg off their namesakes' turn (%s)\n", worst, worstName.c_str());
        check(worst < 0.5f, "bones copied by name turn like their namesakes");
    }

    // Whatever the proportions, every mapped bone must point where the source
    // bone points (both turned to face the same way).
    {
        std::printf("\n== bone directions, character vs motion\n");
        std::vector<glm::mat4> sw, W;
        float worst = 0.0f;
        int worstSlot = -1;
        std::vector<float> per(SlotCount, 0.0f);
        const Motion& m0 = srcRig.motions[static_cast<std::size_t>(srcMotion)];
        for (int k = 0; k < m0.frames(); k += 3) {
            const float t = static_cast<float>(k) / m0.fps;
            srcRig.sample(srcMotion, t, sw);
            tx.pose(sw, glm::vec3(0.0f), W);
            for (int s = 0; s < SlotCount; ++s) {
                // A bone runs from its slot to the next one down the chain; the
                // links from the trunk to a limb (pelvis -> thigh, chest ->
                // shoulder) are the trunk's shape, not a bone that turns.
                const int c = slotInfo(s).parent;
                if (c < 0 || c == Hips || c == Pelvis || c == UpperChest || c == LHand || c == RHand) continue;
                const int sa = sm[static_cast<std::size_t>(c)], sb = sm[static_cast<std::size_t>(s)];
                const int ta = tm[static_cast<std::size_t>(c)], tb = tm[static_cast<std::size_t>(s)];
                if (sa < 0 || sb < 0 || ta < 0 || tb < 0) continue;
                const glm::vec3 ds = glm::mat3(tx.facing()) * (glm::vec3(sw[static_cast<std::size_t>(sb)][3]) - glm::vec3(sw[static_cast<std::size_t>(sa)][3]));
                const glm::vec3 dt = glm::vec3(W[static_cast<std::size_t>(tb)][3]) - glm::vec3(W[static_cast<std::size_t>(ta)][3]);
                if (glm::length(ds) < 1e-4f || glm::length(dt) < 1e-4f) continue;
                const float a = std::acos(std::clamp(glm::dot(glm::normalize(ds), glm::normalize(dt)), -1.0f, 1.0f)) * 57.29578f;
                per[static_cast<std::size_t>(c)] = std::max(per[static_cast<std::size_t>(c)], a);
                if (a > worst) { worst = a; worstSlot = c; }
            }
        }
        for (int s = 0; s < SlotCount; ++s)
            if (per[static_cast<std::size_t>(s)] > 2.0f)
                std::printf("    %-10s %-12s worst %5.2f deg\n", groupName(slotInfo(s).group), slotInfo(s).label,
                            per[static_cast<std::size_t>(s)]);
        std::printf("  worst %.2f deg (%s %s)\n", worst, worstSlot >= 0 ? groupName(slotInfo(worstSlot).group) : "-",
                    worstSlot >= 0 ? slotInfo(worstSlot).label : "-");
        check(worst < 8.0f, "limbs point the way the motion's limbs point");
    }

    if (!ref.empty()) {
        std::printf("\n== against %s \"%s\"\n", fs::path(ref).filename().string().c_str(), refClip.c_str());
        const Rig refRig = loadRig(ref);
        int refMotion = -1;
        for (std::size_t i = 0; i < refRig.motions.size(); ++i)
            if (refRig.motions[i].name == refClip) refMotion = static_cast<int>(i);
        const bool same = refMotion >= 0 && refRig.nodes.size() == tgtRig.nodes.size();
        check(same, "reference clip found, same skeleton");
        if (same) {
            const Motion& refM = refRig.motions[static_cast<std::size_t>(refMotion)];
            float worstLimb = 0.0f, worstHip = 0.0f;
            std::vector<double> sum(SlotCount, 0.0);
            std::vector<float> worst(SlotCount, 0.0f);
            int n = 0;
            std::vector<glm::mat4> sw, W, R;
            const int frames = std::min(refM.frames(), srcRig.motions[static_cast<std::size_t>(srcMotion)].frames());
            for (int k = 0; k < frames; k += 2) {
                const float t = static_cast<float>(k) / refM.fps;
                srcRig.sample(srcMotion, t, sw);
                tx.pose(sw, glm::vec3(0.0f), W);
                refRig.sample(refMotion, t, R);
                for (int s = 0; s < SlotCount; ++s) {
                    const int node = tm[static_cast<std::size_t>(s)];
                    if (node < 0 || sm[static_cast<std::size_t>(s)] < 0) continue;
                    const float a = angleDeg(rotOf(W[static_cast<std::size_t>(node)]), rotOf(R[static_cast<std::size_t>(node)]));
                    sum[static_cast<std::size_t>(s)] += a;
                    worst[static_cast<std::size_t>(s)] = std::max(worst[static_cast<std::size_t>(s)], a);
                }
                const int hip = tm[Hips];
                worstHip = std::max(worstHip, glm::length(glm::vec3(W[static_cast<std::size_t>(hip)][3]) -
                                                          glm::vec3(R[static_cast<std::size_t>(hip)][3])));
                ++n;
            }
            for (int s = 0; s < SlotCount; ++s) {
                if (worst[static_cast<std::size_t>(s)] <= 0.0f) continue;
                const bool limb = s >= LShoulder && s <= RToes;
                if (limb) worstLimb = std::max(worstLimb, worst[static_cast<std::size_t>(s)]);
                if (worst[static_cast<std::size_t>(s)] > 0.5f)
                    std::printf("    %-10s %-12s mean %5.2f  worst %5.2f deg\n", groupName(slotInfo(s).group),
                                slotInfo(s).label, sum[static_cast<std::size_t>(s)] / n, worst[static_cast<std::size_t>(s)]);
            }
            std::printf("  %d frames compared; arms and legs worst %.2f deg; hips worst %.1f cm\n", n, worstLimb,
                        worstHip * 100.0f);
            check(worstLimb < 3.0f, "arms and legs within 3 degrees of the reference");
            check(worstHip < 0.03f, "hips within 3 cm of the reference");
        }
    }

    std::printf("\n== bake\n");
    std::error_code ec;
    fs::create_directories(outDir, ec);
    const ModelInfo before = inspect(target);
    std::printf("  before: %d extra skins, %zu loose meshes\n", before.extraSkins, before.looseMeshes.size());
    for (const std::string& name : before.looseMeshes) std::printf("    loose: %s\n", name.c_str());
    Options o;
    const Clip clip = bake(srcRig, srcMotion, tx, tgtRig, o, "retargetcheck_walk");
    std::printf("  clip: %d frames, %.3f s, %zu rotation tracks\n", clip.frames(), clip.duration(), clip.nodes.size());
    const std::string out = outDir + "/retargetcheck.glb";
    std::string err;
    std::vector<std::string> notes;
    const bool wrote = writeModel(target, out, {clip}, Repair{}, tm, err, &notes);
    for (const std::string& note : notes) std::printf("    %s\n", note.c_str());
    check(wrote, wrote ? "written" : err.c_str());
    const ModelInfo after = inspect(out);
    check(after.extraSkins == 0 && after.looseMeshes.empty(), "repairs: no extra skin, nothing loose");
    const fitzel::ModelData md = fitzel::loadGltf(out);
    int found = -1;
    for (std::size_t i = 0; i < md.animations.size(); ++i)
        if (md.animations[i].name == "retargetcheck_walk") found = static_cast<int>(i);
    std::printf("  engine loads %zu primitives, %zu joints, %zu clips\n", md.primitives.size(), md.skeleton.size(),
                md.animations.size());
    check(found >= 0 && std::abs(md.animations[static_cast<std::size_t>(found)].duration - clip.duration()) < 1e-3f,
          "the engine plays the new clip at its length");
    int skinnedPrims = 0;
    for (const fitzel::ModelPrimitive& p : md.primitives) skinnedPrims += p.skin.empty() ? 0 : 1;
    std::printf("  %d of %zu primitives skinned\n", skinnedPrims, md.primitives.size());
    check(skinnedPrims == static_cast<int>(md.primitives.size()), "every primitive follows the skeleton");
    // The studio poses the figure through the rig's joint slots; when they
    // do not line up with the engine's skeleton it stands still.
    for (const std::string& file : {target, out}) {
        const Rig r = loadRig(file, false);
        const fitzel::ModelData m = fitzel::loadGltf(file);
        bool same = r.slotNodes.size() == m.skeleton.size();
        for (std::size_t k = 0; same && k < m.skeleton.size(); ++k)
            same = r.nodes[static_cast<std::size_t>(r.slotNodes[k])].name == m.skeleton[k].name;
        std::printf("  %s: rig %zu joint slots, engine %zu\n", fs::path(file).filename().string().c_str(),
                    r.slotNodes.size(), m.skeleton.size());
        check(same, "the studio's joint slots are the engine's");
    }

    // The recipe round: original kept once, every bake from it, an outside
    // change taken as the new original.
    std::printf("\n== recipe and bakes\n");
    {
        const std::string model = outDir + "/baked.glb";
        fs::copy_file(target, model, fs::copy_options::overwrite_existing, ec);
        fs::remove(fs::path(originalPath(model)), ec);
        fs::remove(fs::path(recipePath(model)), ec);
        Recipe r;
        ClipEntry e;
        e.name = "walk_a";
        e.source = src;
        e.inPlace = true;
        r.clips.push_back(e);
        const auto source = [&](const ClipEntry&) -> const Rig* { return &srcRig; };
        std::string msg;
        const bool ok1 = bakeAll(model, r, source, msg);
        std::printf("  1st: %s\n", msg.c_str());
        check(ok1 && fs::exists(originalPath(model)) && !r.bakedHash.empty(), "first bake keeps the original");
        const auto size1 = fs::file_size(model, ec);
        Recipe again;
        check(loadRecipe(model, again) && again.clips.size() == 1 && again.clips[0].inPlace &&
                  again.bakedHash == r.bakedHash, "the recipe is saved and reads back");
        const bool ok2 = bakeAll(model, again, source, msg);
        std::printf("  2nd: %s\n", msg.c_str());
        check(ok2 && fs::file_size(model, ec) == size1, "a second bake starts from the original (same size)");
        again.clips.push_back(e);
        again.clips.back().name = "walk_b";
        again.clips.back().inPlace = false;
        const bool ok3 = bakeAll(model, again, source, msg);
        const ModelInfo info3 = inspect(model);
        std::printf("  3rd: %s -> %zu clips\n", msg.c_str(), info3.clips.size());
        check(ok3 && info3.clips.size() == before.clips.size() + 2, "two clips plus the original ones");
        // In place: the hips end where they started (horizontally).
        const Rig baked = loadRig(model);
        for (const char* name : {"walk_a", "walk_b"}) {
            const int mi = motionIndex(baked, name);
            if (mi < 0 || baked.motions[static_cast<std::size_t>(mi)].name != name) continue;
            std::vector<glm::mat4> w0, w1;
            baked.sample(mi, 0.0f, w0);
            baked.sample(mi, baked.motions[static_cast<std::size_t>(mi)].duration, w1);
            const glm::vec3 d = glm::vec3(w1[static_cast<std::size_t>(tm[Hips])][3]) - glm::vec3(w0[static_cast<std::size_t>(tm[Hips])][3]);
            std::printf("  %s: hips travel %.2f m\n", name, std::sqrt(d.x * d.x + d.z * d.z));
        }
        // Somebody else saves the model: that becomes the new original.
        fs::copy_file(target, model, fs::copy_options::overwrite_existing, ec);
        const bool ok4 = bakeAll(model, again, source, msg);
        std::printf("  4th: %s\n", msg.c_str());
        check(ok4 && msg.find(".orig") != std::string::npos, "an outside change becomes the new original");
    }

    std::printf("\n%s (%d failed)\n", g_fail ? "FAILED" : "all passed", g_fail);
    return g_fail ? 1 : 0;
}