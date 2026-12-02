// A rigged model as binary glTF (RigGlb.hpp).
#include "RigGlb.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <nlohmann/json.hpp>

// A copy of its own, private to this file: the editor, the checks and the
// panel checks that link this each have theirs (or none) elsewhere.
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <fitzel/world/Usd.hpp>

namespace fs = std::filesystem;
using nlohmann::json;

namespace rigglb {

namespace {

constexpr int kFloat = 5126, kUShort = 5123, kUInt = 5125;
constexpr int kArray = 34962, kElements = 34963;

// The file as it is built: its JSON and its one binary buffer.
struct Out {
    json                      g;
    std::vector<std::uint8_t> bin;

    Out() {
        g["asset"]       = {{"version", "2.0"}, {"generator", "Fitzel"}};
        g["bufferViews"] = json::array();
        g["accessors"]   = json::array();
    }

    int view(const void* data, std::size_t bytes, int target = 0) {
        while (bin.size() % 4) bin.push_back(0);
        const std::size_t at = bin.size();
        bin.resize(at + bytes);
        if (bytes) std::memcpy(bin.data() + at, data, bytes);
        json v = {{"buffer", 0}, {"byteOffset", at}, {"byteLength", bytes}};
        if (target) v["target"] = target;
        g["bufferViews"].push_back(v);
        return static_cast<int>(g["bufferViews"].size()) - 1;
    }

    int accessor(json a) {
        g["accessors"].push_back(std::move(a));
        return static_cast<int>(g["accessors"].size()) - 1;
    }

    // `comps` floats an element; min and max when the spec asks for them
    // (positions, animation inputs).
    int floats(const std::vector<float>& v, int comps, const char* type, bool bounds, int target = 0) {
        json a = {{"bufferView", view(v.data(), v.size() * sizeof(float), target)},
                  {"componentType", kFloat}, {"count", v.size() / static_cast<std::size_t>(comps)}, {"type", type}};
        if (bounds && !v.empty()) {
            std::vector<float> lo(v.begin(), v.begin() + comps), hi = lo;
            for (std::size_t i = 0; i < v.size(); ++i) {
                const std::size_t c = i % static_cast<std::size_t>(comps);
                lo[c] = std::min(lo[c], v[i]);
                hi[c] = std::max(hi[c], v[i]);
            }
            a["min"] = lo;
            a["max"] = hi;
        }
        return accessor(std::move(a));
    }

    bool write(const std::string& path, std::string& err) {
        g["buffers"] = json::array({{{"byteLength", bin.size()}}});
        std::string text = g.dump();
        while (text.size() % 4) text.push_back(' ');
        while (bin.size() % 4) bin.push_back(0);
        const std::uint32_t total = static_cast<std::uint32_t>(12 + 8 + text.size() + 8 + bin.size());
        const fs::path tmp = fs::path(path).concat(".part");
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) { err = "Could not write " + fs::path(path).filename().string() + "."; return false; }
            const auto put = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
            put(0x46546C67u); put(2u); put(total);
            put(static_cast<std::uint32_t>(text.size())); put(0x4E4F534Au);
            f.write(text.data(), static_cast<std::streamsize>(text.size()));
            put(static_cast<std::uint32_t>(bin.size())); put(0x004E4942u);
            f.write(reinterpret_cast<const char*>(bin.data()), static_cast<std::streamsize>(bin.size()));
            if (!f) { err = "Could not write " + fs::path(path).filename().string() + "."; return false; }
        }
        std::error_code ec;
        fs::rename(tmp, path, ec);
        if (ec) { err = "Could not write " + fs::path(path).filename().string() + ": " + ec.message(); return false; }
        return true;
    }
};

// --- Joints ---------------------------------------------------------------------------

// What a root hangs from, when it is a turn, a move and one scale for all three
// axes -- the root can take that into its own transform.
struct Base {
    bool      similar = false;
    glm::vec3 t{0.0f};
    glm::quat r{1.0f, 0.0f, 0.0f, 0.0f};
    float     k = 1.0f;
};

Base baseOf(const glm::mat4& m) {
    Base b;
    const glm::vec3 c[3] = {glm::vec3(m[0]), glm::vec3(m[1]), glm::vec3(m[2])};
    const float k = glm::length(c[0]);
    if (k < 1e-8f || std::abs(m[0][3]) + std::abs(m[1][3]) + std::abs(m[2][3]) > 1e-6f) return b;
    for (const glm::vec3& v : c)
        if (std::abs(glm::length(v) - k) > 1e-4f * k) return b;
    const glm::mat3 r(c[0] / k, c[1] / k, c[2] / k);
    if (glm::determinant(r) < 0.0f || std::abs(glm::dot(r[0], r[1])) > 1e-4f || std::abs(glm::dot(r[0], r[2])) > 1e-4f ||
        std::abs(glm::dot(r[1], r[2])) > 1e-4f)
        return b;
    b.similar = true;
    b.t = glm::vec3(m[3]);
    b.r = glm::normalize(glm::quat_cast(r));
    b.k = k;
    return b;
}

// Each joint's way into the file: its root's base, and whether it is that root.
struct Place {
    const Base* base = nullptr;
    bool        root = false;
    glm::vec3 T(const glm::vec3& t) const {
        if (!base->similar) return t;
        return root ? base->t + base->k * (base->r * t) : base->k * t;
    }
    glm::vec3 tangent(const glm::vec3& t) const {   // a translation's rate: no offset
        if (!base->similar) return t;
        return root ? base->k * (base->r * t) : base->k * t;
    }
    glm::quat R(const glm::quat& r) const { return base->similar && root ? base->r * r : r; }
};

// --- Images ---------------------------------------------------------------------------

enum class Kind { Color, Normal, Orm, Emission };

struct Pending {
    const fitzel::ModelPrimitive* prim = nullptr;
    Kind                  kind = Kind::Color;
    std::vector<std::uint8_t> bytes;
    std::string           mime;
};

void encode(Pending& p) {
    const fitzel::ModelPrimitive& m = *p.prim;
    const fitzel::SharedPixels* px = nullptr;
    int w = 0, h = 0;
    switch (p.kind) {
        case Kind::Color:    px = &m.texPixels;      w = m.texWidth;      h = m.texHeight;      break;
        case Kind::Normal:   px = &m.normalPixels;   w = m.normalWidth;   h = m.normalHeight;   break;
        case Kind::Orm:      px = &m.ormPixels;      w = m.ormWidth;      h = m.ormHeight;      break;
        case Kind::Emission: px = &m.emissionPixels; w = m.emissionWidth; h = m.emissionHeight; break;
    }
    const std::uint8_t* d = px->data();
    bool alpha = false;
    if (p.kind == Kind::Color)
        for (std::size_t i = 3; i < px->size() && !alpha; i += 4) alpha = d[i] != 255;
    const auto sink = [](void* ctx, void* data, int size) {
        auto* out = static_cast<std::vector<std::uint8_t>*>(ctx);
        out->insert(out->end(), static_cast<std::uint8_t*>(data), static_cast<std::uint8_t*>(data) + size);
    };
    // A photo as JPEG (a 2k PNG of skin is tens of megabytes); data -- normals,
    // occlusion-roughness-metalness -- and anything with alpha stays exact.
    if ((p.kind == Kind::Color && !alpha) || p.kind == Kind::Emission) {
        p.mime = "image/jpeg";
        stbi_write_jpg_to_func(sink, &p.bytes, w, h, 4, d, 92);
        return;
    }
    p.mime = "image/png";
    if (p.kind == Kind::Color) {
        stbi_write_png_to_func(sink, &p.bytes, w, h, 4, d, w * 4);
        return;
    }
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(w) * h * 3);
    for (std::size_t i = 0, o = 0; o < rgb.size(); i += 4, o += 3) {
        rgb[o] = d[i]; rgb[o + 1] = d[i + 1]; rgb[o + 2] = d[i + 2];
    }
    stbi_write_png_to_func(sink, &p.bytes, w, h, 3, rgb.data(), w * 3);
}

// --- Clips ----------------------------------------------------------------------------

float weightAt(const fitzel::MorphTrack& t, float time) {
    if (t.times.empty() || t.values.size() != t.times.size()) return 0.0f;
    if (time <= t.times.front()) return t.values.front();
    if (time >= t.times.back()) return t.values.back();
    const auto it = std::upper_bound(t.times.begin(), t.times.end(), time);
    const std::size_t i = static_cast<std::size_t>(it - t.times.begin()) - 1;
    const float span = t.times[i + 1] - t.times[i];
    const float f = span > 1e-8f ? (time - t.times[i]) / span : 0.0f;
    return t.values[i] + (t.values[i + 1] - t.values[i]) * f;
}

const char* interpName(fitzel::JointTrack::Interp m) {
    return m == fitzel::JointTrack::Interp::Step ? "STEP" : m == fitzel::JointTrack::Interp::Cubic ? "CUBICSPLINE" : "LINEAR";
}

bool skinned(const fitzel::VertexSkin& s) { return s.weights[0] + s.weights[1] + s.weights[2] + s.weights[3] > 0.0f; }

} // namespace

std::string characterGlbFor(const std::string& usd) {
    const fs::path beside = fs::path(usd).replace_extension(".glb");
    std::error_code ec;
    if (fs::exists(beside, ec)) return beside.generic_string();
    // A folder that may not be written -- Omniverse collects an asset into a
    // read-only one -- hands it up to the nearest folder that may.
    for (fs::path dir = beside.parent_path(); !dir.empty(); dir = dir.parent_path()) {
        const fs::perms p = fs::status(dir, ec).permissions();
        if (!ec && (p & fs::perms::owner_write) != fs::perms::none) return (dir / beside.filename()).generic_string();
        if (dir == dir.parent_path()) break;
    }
    return beside.generic_string();
}

bool write(const fitzel::ModelData& md, const std::string& path, std::string& err) {
    using namespace fitzel;
    const std::size_t J = md.skeleton.size();
    if (J == 0) { err = "It has no skeleton."; return false; }
    if (J > 65535) { err = "It has more joints than glTF's skin takes."; return false; }
    Out o;
    json nodes = json::array();

    // Joints: the first J nodes, in the skeleton's order.
    std::vector<Base>  bases(J);
    std::vector<Place> places(J);
    std::vector<int>   rootOf(J);
    for (std::size_t j = 0; j < J; ++j) {
        int r = static_cast<int>(j), guard = 0;
        while (md.skeleton[static_cast<std::size_t>(r)].parent >= 0 && guard++ < 1024)
            r = md.skeleton[static_cast<std::size_t>(r)].parent;
        rootOf[j] = r;
    }
    for (std::size_t j = 0; j < J; ++j)
        if (rootOf[j] == static_cast<int>(j)) bases[j] = baseOf(md.skeleton[j].baseParent);
    for (std::size_t j = 0; j < J; ++j) {
        places[j].base = &bases[static_cast<std::size_t>(rootOf[j])];
        places[j].root = rootOf[j] == static_cast<int>(j);
    }
    std::vector<float> ibm;
    std::vector<int> sceneRoots;
    for (std::size_t j = 0; j < J; ++j) {
        const SkeletonJoint& sj = md.skeleton[j];
        const Place& pl = places[j];
        const glm::vec3 t = pl.T(sj.restT);
        const glm::quat r = glm::normalize(pl.R(sj.restR));
        json n = {{"name", sj.name.empty() ? "joint" + std::to_string(j) : sj.name},
                  {"translation", {t.x, t.y, t.z}},
                  {"rotation", {r.x, r.y, r.z, r.w}},
                  {"scale", {sj.restS.x, sj.restS.y, sj.restS.z}}};
        nodes.push_back(std::move(n));
        const glm::mat4 m = pl.base->similar ? glm::scale(glm::mat4(1.0f), glm::vec3(pl.base->k)) * sj.inverseBind
                                             : sj.inverseBind;
        ibm.insert(ibm.end(), glm::value_ptr(m), glm::value_ptr(m) + 16);
    }
    for (std::size_t j = 0; j < J; ++j) {
        const int p = md.skeleton[j].parent;
        if (p >= 0 && p < static_cast<int>(J)) nodes[static_cast<std::size_t>(p)]["children"].push_back(j);
    }
    for (std::size_t j = 0; j < J; ++j) {
        if (rootOf[j] != static_cast<int>(j)) continue;
        if (bases[j].similar) {
            sceneRoots.push_back(static_cast<int>(j));
        } else {   // an armature node carries what the root cannot take
            const glm::mat4& m = md.skeleton[j].baseParent;
            nodes.push_back({{"name", "Armature"}, {"matrix", std::vector<float>(glm::value_ptr(m), glm::value_ptr(m) + 16)},
                             {"children", {j}}});
            sceneRoots.push_back(static_cast<int>(nodes.size()) - 1);
        }
    }
    const int ibmAcc = o.accessor({{"bufferView", o.view(ibm.data(), ibm.size() * sizeof(float))},
                                   {"componentType", kFloat}, {"count", J}, {"type", "MAT4"}});
    std::vector<int> jointList(J);
    for (std::size_t j = 0; j < J; ++j) jointList[j] = static_cast<int>(j);
    o.g["skins"] = json::array({{{"joints", jointList}, {"inverseBindMatrices", ibmAcc}}});

    // Images: each map once, encoded in parallel (a character has dozens of 2k maps).
    std::vector<Pending> pending;
    std::map<std::pair<const void*, int>, int> imageOf;   // (pixels, kind) -> pending index
    const auto wantImage = [&](const ModelPrimitive& p, Kind k, const SharedPixels& px, int w, int h) {
        if (px.empty() || w <= 0 || h <= 0) return -1;
        const auto key = std::make_pair(static_cast<const void*>(px.data()), static_cast<int>(k));
        const auto it = imageOf.find(key);
        if (it != imageOf.end()) return it->second;
        pending.push_back({&p, k, {}, {}});
        return imageOf[key] = static_cast<int>(pending.size()) - 1;
    };

    // Meshes: one a primitive, each on a node of its own with the skin.
    json meshes = json::array(), materials = json::array();
    std::vector<int> meshNode(md.primitives.size(), -1);
    std::vector<std::vector<int>> meshChannels(md.primitives.size());
    struct MatRefs { int color = -1, normal = -1, orm = -1, emission = -1; float normalScale = 1.0f; };
    std::vector<MatRefs> matRefs;
    bool transmission = false, emissiveStrength = false;

    for (std::size_t pi = 0; pi < md.primitives.size(); ++pi) {
        const ModelPrimitive& p = md.primitives[pi];
        const int vc = p.vertexCount();
        if (vc == 0 || p.skin.size() != static_cast<std::size_t>(vc)) continue;
        // What no joint moves stays behind: the triangles all three of whose
        // corners have no weight.
        std::vector<std::int32_t> remap(static_cast<std::size_t>(vc), -1);
        std::unordered_map<std::string, std::uint32_t> unique;
        std::vector<float> pos, nrm, uv, wgt;
        std::vector<std::uint16_t> jnt;
        std::vector<std::uint32_t> idx;
        std::string key(8 * sizeof(float) + sizeof(VertexSkin), '\0');
        for (int t = 0; t + 2 < vc; t += 3) {
            if (!skinned(p.skin[static_cast<std::size_t>(t)]) && !skinned(p.skin[static_cast<std::size_t>(t + 1)]) &&
                !skinned(p.skin[static_cast<std::size_t>(t + 2)]))
                continue;
            for (int c = t; c < t + 3; ++c) {
                const float* v = &p.vertices[static_cast<std::size_t>(c) * 8];
                const VertexSkin& s = p.skin[static_cast<std::size_t>(c)];
                std::memcpy(key.data(), v, 8 * sizeof(float));
                std::memcpy(key.data() + 8 * sizeof(float), &s, sizeof(VertexSkin));
                auto [it, fresh] = unique.try_emplace(key, static_cast<std::uint32_t>(pos.size() / 3));
                if (fresh) {
                    pos.insert(pos.end(), {v[0], v[1], v[2]});
                    glm::vec3 n(v[3], v[4], v[5]);
                    const float l = glm::length(n);
                    n = l > 1e-12f ? n / l : glm::vec3(0.0f, 1.0f, 0.0f);
                    nrm.insert(nrm.end(), {n.x, n.y, n.z});
                    uv.insert(uv.end(), {v[6], v[7]});
                    float sum = 0.0f;
                    for (int k = 0; k < 4; ++k) sum += std::max(0.0f, s.weights[k]);
                    for (int k = 0; k < 4; ++k) {
                        const bool none = sum <= 0.0f;   // a corner of a moved triangle with no weight: on the root
                        jnt.push_back(static_cast<std::uint16_t>(none ? 0 : std::clamp(s.joints[k], 0, static_cast<int>(J) - 1)));
                        wgt.push_back(none ? (k == 0 ? 1.0f : 0.0f) : std::max(0.0f, s.weights[k]) / sum);
                    }
                }
                remap[static_cast<std::size_t>(c)] = static_cast<std::int32_t>(it->second);
                idx.push_back(it->second);
            }
        }
        if (idx.empty()) continue;
        const std::size_t nv = pos.size() / 3;
        json attrs = {{"POSITION", o.floats(pos, 3, "VEC3", true, kArray)},
                      {"NORMAL", o.floats(nrm, 3, "VEC3", false, kArray)},
                      {"TEXCOORD_0", o.floats(uv, 2, "VEC2", false, kArray)},
                      {"JOINTS_0", o.accessor({{"bufferView", o.view(jnt.data(), jnt.size() * 2, kArray)},
                                               {"componentType", kUShort}, {"count", nv}, {"type", "VEC4"}})},
                      {"WEIGHTS_0", o.floats(wgt, 4, "VEC4", false, kArray)}};
        int indices;
        if (nv < 65536) {
            std::vector<std::uint16_t> i16(idx.begin(), idx.end());
            indices = o.accessor({{"bufferView", o.view(i16.data(), i16.size() * 2, kElements)},
                                  {"componentType", kUShort}, {"count", i16.size()}, {"type", "SCALAR"}});
        } else {
            indices = o.accessor({{"bufferView", o.view(idx.data(), idx.size() * 4, kElements)},
                                  {"componentType", kUInt}, {"count", idx.size()}, {"type", "SCALAR"}});
        }

        // Blend shapes: sparse targets, only the vertices they move.
        json targets = json::array(), names = json::array();
        for (const MorphTarget& mt : p.morphs) {
            std::map<std::uint32_t, std::pair<glm::vec3, glm::vec3>> moved;
            for (std::size_t k = 0; k < mt.vertex.size() && k < mt.offset.size(); ++k) {
                const std::uint32_t c = mt.vertex[k];
                if (c >= remap.size() || remap[c] < 0) continue;
                moved.try_emplace(static_cast<std::uint32_t>(remap[c]), mt.offset[k],
                                  k < mt.normal.size() ? mt.normal[k] : glm::vec3(0.0f));
            }
            if (moved.empty()) continue;
            std::vector<std::uint32_t> at;
            std::vector<float> dp, dn;
            glm::vec3 lo(0.0f), hi(0.0f);
            for (const auto& [v, d] : moved) {
                at.push_back(v);
                dp.insert(dp.end(), {d.first.x, d.first.y, d.first.z});
                dn.insert(dn.end(), {d.second.x, d.second.y, d.second.z});
                lo = glm::min(lo, d.first);
                hi = glm::max(hi, d.first);
            }
            const auto sparse = [&](const std::vector<float>& vals, bool bounds) {
                json a = {{"componentType", kFloat}, {"count", nv}, {"type", "VEC3"},
                          {"sparse", {{"count", at.size()},
                                      {"indices", {{"bufferView", o.view(at.data(), at.size() * 4)}, {"componentType", kUInt}}},
                                      {"values", {{"bufferView", o.view(vals.data(), vals.size() * sizeof(float))}}}}}};
                if (bounds) { a["min"] = {lo.x, lo.y, lo.z}; a["max"] = {hi.x, hi.y, hi.z}; }
                return o.accessor(std::move(a));
            };
            json tg = {{"POSITION", sparse(dp, true)}};
            if (!mt.normal.empty()) tg["NORMAL"] = sparse(dn, false);
            targets.push_back(std::move(tg));
            const std::size_t ch = static_cast<std::size_t>(mt.channel);
            names.push_back(ch < md.morphs.size() ? md.morphs[ch] : "shape" + std::to_string(mt.channel));
            meshChannels[pi].push_back(mt.channel);
        }

        // Its material.
        MatRefs refs;
        refs.color    = wantImage(p, Kind::Color, p.texPixels, p.texWidth, p.texHeight);
        refs.normal   = wantImage(p, Kind::Normal, p.normalPixels, p.normalWidth, p.normalHeight);
        refs.orm      = wantImage(p, Kind::Orm, p.ormPixels, p.ormWidth, p.ormHeight);
        refs.emission = wantImage(p, Kind::Emission, p.emissionPixels, p.emissionWidth, p.emissionHeight);
        refs.normalScale = p.normalScale;
        json mat = json::object();
        if (!p.materialName.empty()) mat["name"] = p.materialName;
        json pbr = {{"baseColorFactor", {p.baseColor[0], p.baseColor[1], p.baseColor[2], p.baseColor[3]}},
                    {"metallicFactor", p.hasPbr ? p.metallic : 0.0f},
                    {"roughnessFactor", p.hasPbr ? p.roughness : 0.5f}};
        mat["pbrMetallicRoughness"] = pbr;
        if (p.alphaCutout) { mat["alphaMode"] = "MASK"; mat["alphaCutoff"] = 0.5; }
        if (p.doubleSided) mat["doubleSided"] = true;
        const float peak = std::max({p.emissive[0], p.emissive[1], p.emissive[2]});
        if (peak > 0.0f) {
            const float s = std::max(1.0f, peak);
            mat["emissiveFactor"] = {p.emissive[0] / s, p.emissive[1] / s, p.emissive[2] / s};
            if (s > 1.0f) {
                mat["extensions"]["KHR_materials_emissive_strength"] = {{"emissiveStrength", s}};
                emissiveStrength = true;
            }
        } else if (refs.emission >= 0) {
            mat["emissiveFactor"] = {1.0, 1.0, 1.0};
        }
        if (p.glass) {
            mat["extensions"]["KHR_materials_transmission"] = {{"transmissionFactor", 1.0}};
            mat["extensions"]["KHR_materials_ior"] = {{"ior", p.ior}};
            transmission = true;
        }
        matRefs.push_back(refs);
        materials.push_back(std::move(mat));

        json prim = {{"attributes", attrs}, {"indices", indices}, {"material", materials.size() - 1}, {"mode", 4}};
        json mesh = {{"name", p.materialName.empty() ? "mesh" + std::to_string(pi) : p.materialName}};
        if (!targets.empty()) {
            prim["targets"] = targets;
            mesh["weights"] = std::vector<float>(targets.size(), 0.0f);
            mesh["extras"]  = {{"targetNames", names}};
        }
        mesh["primitives"] = json::array({prim});
        meshes.push_back(std::move(mesh));
        nodes.push_back({{"name", meshes.back()["name"]}, {"mesh", meshes.size() - 1}, {"skin", 0}});
        meshNode[pi] = static_cast<int>(nodes.size()) - 1;
        sceneRoots.push_back(meshNode[pi]);
    }
    if (meshes.empty()) { err = "No joint moves any of its meshes."; return false; }

    // The maps: encoded side by side, then put in the buffer in order.
    {
        std::vector<std::thread> pool;
        const unsigned n = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
        std::size_t next = 0;
        std::mutex m;
        for (unsigned t = 0; t < n; ++t)
            pool.emplace_back([&] {
                for (;;) {
                    std::size_t i;
                    {
                        std::lock_guard<std::mutex> lock(m);
                        if (next >= pending.size()) return;
                        i = next++;
                    }
                    encode(pending[i]);
                }
            });
        for (std::thread& t : pool) t.join();
    }
    json images = json::array(), textures = json::array();
    for (const Pending& p : pending) {
        images.push_back({{"bufferView", o.view(p.bytes.data(), p.bytes.size())}, {"mimeType", p.mime}});
        textures.push_back({{"source", images.size() - 1}, {"sampler", 0}});
    }
    for (std::size_t m = 0; m < materials.size(); ++m) {
        const MatRefs& r = matRefs[m];
        json& mat = materials[m];
        if (r.color >= 0) mat["pbrMetallicRoughness"]["baseColorTexture"] = {{"index", r.color}};
        if (r.orm >= 0) {
            mat["pbrMetallicRoughness"]["metallicRoughnessTexture"] = {{"index", r.orm}};
            mat["occlusionTexture"] = {{"index", r.orm}};
        }
        if (r.normal >= 0) mat["normalTexture"] = {{"index", r.normal}, {"scale", r.normalScale}};
        if (r.emission >= 0) mat["emissiveTexture"] = {{"index", r.emission}};
    }

    // Clips: joint keys placed as the joints were, blend-shape weights on the
    // mesh nodes -- cut at the clip's end, where the joints set it.
    json animations = json::array();
    for (const AnimationClip& clip : md.animations) {
        json channels = json::array(), samplers = json::array();
        const auto add = [&](int node, const char* path, const std::vector<float>& times, const std::vector<float>& out,
                             int comps, const char* type, const char* interp) {
            if (times.empty()) return;
            const int in = o.floats(times, 1, "SCALAR", true);
            const int vals = o.floats(out, comps, type, false);
            samplers.push_back({{"input", in}, {"output", vals}, {"interpolation", interp}});
            channels.push_back({{"sampler", samplers.size() - 1}, {"target", {{"node", node}, {"path", path}}}});
        };
        for (std::size_t j = 0; j < J && j < clip.tracks.size(); ++j) {
            const JointTrack& tr = clip.tracks[j];
            const Place& pl = places[j];
            const bool tc = tr.tInterp == JointTrack::Interp::Cubic && tr.tIn.size() == tr.tVals.size();
            const bool rc = tr.rInterp == JointTrack::Interp::Cubic && tr.rIn.size() == tr.rVals.size();
            const bool sc = tr.sInterp == JointTrack::Interp::Cubic && tr.sIn.size() == tr.sVals.size();
            std::vector<float> v;
            for (std::size_t k = 0; k < tr.tVals.size(); ++k) {
                if (tc) { const glm::vec3 a = pl.tangent(tr.tIn[k]); v.insert(v.end(), {a.x, a.y, a.z}); }
                const glm::vec3 t = pl.T(tr.tVals[k]);
                v.insert(v.end(), {t.x, t.y, t.z});
                if (tc) { const glm::vec3 b = pl.tangent(tr.tOut[k]); v.insert(v.end(), {b.x, b.y, b.z}); }
            }
            add(static_cast<int>(j), "translation", tr.tTimes, v, 3, "VEC3",
                tc ? "CUBICSPLINE" : interpName(tr.tInterp == JointTrack::Interp::Cubic ? JointTrack::Interp::Linear : tr.tInterp));
            v.clear();
            for (std::size_t k = 0; k < tr.rVals.size(); ++k) {
                if (rc) { const glm::quat a = pl.R(tr.rIn[k]); v.insert(v.end(), {a.x, a.y, a.z, a.w}); }
                const glm::quat r = glm::normalize(pl.R(tr.rVals[k]));
                v.insert(v.end(), {r.x, r.y, r.z, r.w});
                if (rc) { const glm::quat b = pl.R(tr.rOut[k]); v.insert(v.end(), {b.x, b.y, b.z, b.w}); }
            }
            add(static_cast<int>(j), "rotation", tr.rTimes, v, 4, "VEC4",
                rc ? "CUBICSPLINE" : interpName(tr.rInterp == JointTrack::Interp::Cubic ? JointTrack::Interp::Linear : tr.rInterp));
            v.clear();
            for (std::size_t k = 0; k < tr.sVals.size(); ++k) {
                if (sc) v.insert(v.end(), {tr.sIn[k].x, tr.sIn[k].y, tr.sIn[k].z});
                v.insert(v.end(), {tr.sVals[k].x, tr.sVals[k].y, tr.sVals[k].z});
                if (sc) v.insert(v.end(), {tr.sOut[k].x, tr.sOut[k].y, tr.sOut[k].z});
            }
            add(static_cast<int>(j), "scale", tr.sTimes, v, 3, "VEC3",
                sc ? "CUBICSPLINE" : interpName(tr.sInterp == JointTrack::Interp::Cubic ? JointTrack::Interp::Linear : tr.sInterp));
        }
        for (std::size_t pi = 0; pi < md.primitives.size(); ++pi) {
            const std::vector<int>& chans = meshChannels[pi];
            if (meshNode[pi] < 0 || chans.empty()) continue;
            std::vector<float> times;
            bool past = false;
            for (const MorphTrack& t : clip.morphs)
                if (std::find(chans.begin(), chans.end(), t.channel) != chans.end())
                    for (float k : t.times) {
                        if (k <= clip.duration + 1e-5f) times.push_back(k);
                        else past = true;
                    }
            if (past && clip.duration > 0.0f) times.push_back(clip.duration);
            std::sort(times.begin(), times.end());
            times.erase(std::unique(times.begin(), times.end(), [](float a, float b) { return std::abs(a - b) < 1e-6f; }),
                        times.end());
            if (times.empty()) continue;
            std::vector<float> w;
            for (float k : times)
                for (int ch : chans) {
                    float sum = 0.0f;
                    for (const MorphTrack& t : clip.morphs)
                        if (t.channel == ch) sum += weightAt(t, k);
                    w.push_back(sum);
                }
            const int in = o.floats(times, 1, "SCALAR", true);
            const int out = o.accessor({{"bufferView", o.view(w.data(), w.size() * sizeof(float))},
                                        {"componentType", kFloat}, {"count", w.size()}, {"type", "SCALAR"}});
            samplers.push_back({{"input", in}, {"output", out}, {"interpolation", "LINEAR"}});
            channels.push_back({{"sampler", samplers.size() - 1}, {"target", {{"node", meshNode[pi]}, {"path", "weights"}}}});
        }
        if (channels.empty()) continue;
        animations.push_back({{"name", clip.name}, {"channels", channels}, {"samplers", samplers}});
    }

    o.g["nodes"]     = nodes;
    o.g["meshes"]    = meshes;
    o.g["materials"] = materials;
    if (!images.empty()) {
        o.g["images"]   = images;
        o.g["textures"] = textures;
        o.g["samplers"] = json::array({{{"magFilter", 9729}, {"minFilter", 9987}, {"wrapS", 10497}, {"wrapT", 10497}}});
    }
    if (!animations.empty()) o.g["animations"] = animations;
    o.g["scenes"] = json::array({{{"nodes", sceneRoots}}});
    o.g["scene"]  = 0;
    json used = json::array();
    if (transmission) used.insert(used.end(), {"KHR_materials_transmission", "KHR_materials_ior"});
    if (emissiveStrength) used.push_back("KHR_materials_emissive_strength");
    if (!used.empty()) o.g["extensionsUsed"] = used;
    return o.write(path, err);
}

bool fromUsd(const std::string& usd, std::string& err) {
    const fitzel::ModelData md = fitzel::loadUsd(usd, true);
    if (md.empty()) { err = "Could not read " + fs::path(usd).filename().string() + "."; return false; }
    if (md.skeleton.empty()) { err = fs::path(usd).filename().string() + " has no skeleton."; return false; }
    return write(md, characterGlbFor(usd), err);
}

} // namespace rigglb
