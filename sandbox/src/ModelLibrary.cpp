#include "ModelLibrary.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <set>

#include <glm/glm.hpp>

#include <fitzel/Fitzel.hpp>
#include <fitzel/asset/AssetDatabase.hpp>

using namespace fitzel;

LoadedModel* ModelLibrary::byId(int id) {
    for (auto& lm : models_) if (lm->id == id) return lm.get();
    return nullptr;
}

int ModelLibrary::import(const std::string& path, AssetDatabase& assetDb,
                         std::vector<MaterialDef>& materials) {
    for (auto& lm : models_) if (lm->path == path) return lm->id;
    // Resolve through the asset database: assigns the file a GUID and caches the
    // decoded CPU mesh so re-imports (e.g. across scene loads) reuse the parse
    // instead of re-reading the glTF from disk.
    std::shared_ptr<ModelData> mdPtr = assetDb.loadModelData(path);
    if (!mdPtr || mdPtr->empty()) {
        std::fprintf(stderr, "Model import failed: %s\n", path.c_str());
        return -1;
    }
    return buildFromData(std::filesystem::path(path).stem().string(), path,
                         assetDb.idForPath(path), *mdPtr,
                         mdPtr->animated() ? mdPtr : nullptr, assetDb, materials);
}

ModelLibrary::NodeEntry& ModelLibrary::nodeEntry(const std::string& path, bool flipV) {
    const std::string key = path + (flipV ? "#f" : "#n");
    auto it = nodeCache_.find(key);
    if (it == nodeCache_.end())
        it = nodeCache_.emplace(key, NodeEntry{loadModelNodes(path, flipV), true}).first;
    return it->second;
}

const std::vector<ModelNode>& ModelLibrary::nodes(const std::string& path, bool flipV) {
    return nodeEntry(path, flipV).nodes;
}

int ModelLibrary::importNode(const std::string& path, int nodeIndex, bool flipV,
                             AssetDatabase& assetDb, std::vector<MaterialDef>& materials) {
    const std::string key = path + "#" + std::to_string(nodeIndex) + (flipV ? "f" : "n");
    for (auto& lm : models_) if (lm->path == key) return lm->id;
    NodeEntry& e = nodeEntry(path, flipV);
    // Not uploaded yet, but its maps were released: read the file again. The
    // vector is reassigned, not replaced, so a caller's nodes() reference holds.
    if (!e.pixels) { e.nodes = loadModelNodes(path, flipV); e.pixels = true; }
    if (nodeIndex < 0 || nodeIndex >= static_cast<int>(e.nodes.size())) return -1;
    return buildFromData(e.nodes[nodeIndex].name, key, assetDb.idForPath(path),
                         e.nodes[nodeIndex].data, nullptr, assetDb, materials);
}

void ModelLibrary::restoreMaterials(std::vector<MaterialDef>& materials) const {
    std::set<AssetId> used, have;
    for (const auto& lm : models_)
        for (const AssetId& id : lm->primMaterialId) used.insert(id);
    for (const MaterialDef& m : materials) have.insert(m.assetId);
    for (const MaterialDef& m : made_)
        if (used.count(m.assetId) && have.insert(m.assetId).second)
            materials.push_back(m);
}

void ModelLibrary::releasePixels() {
    for (auto& [key, e] : nodeCache_) {
        if (!e.pixels) continue;
        for (ModelNode& n : e.nodes)
            for (ModelPrimitive& p : n.data.primitives) {
                p.texPixels.reset();
                p.normalPixels.reset();
                p.emissionPixels.reset();
                p.ormPixels.reset();
            }
        e.pixels = false;
    }
}

int ModelLibrary::buildFromData(const std::string& name, const std::string& path,
                                AssetId assetId, const ModelData& md,
                                std::shared_ptr<ModelData> keepAnim,
                                AssetDatabase& assetDb,
                                std::vector<MaterialDef>& materials) {
    (void)assetDb;
    auto lm = std::make_unique<LoadedModel>();
    lm->id      = counter_++;
    lm->assetId = assetId;
    lm->path    = path;
    lm->name    = name;
    lm->meshes.reserve(md.primitives.size());
    lm->primMaterialId.reserve(md.primitives.size());
    glm::vec3 lo(1e30f), hi(-1e30f);
    int primIdx = 0;
    const bool skinned = keepAnim && keepAnim->animated();
    for (const ModelPrimitive& p : md.primitives) {
        std::vector<Vertex> verts;
        verts.reserve(p.vertexCount());
        // The primitives are triangle lists (three vertices per triangle), so
        // the positions in order ARE the triangles. Same test as the material's
        // alpha mode below: what is drawn cut out does not collide.
        const bool collides = !skinned && !(p.alphaCutout && !p.texPixels.empty());
        for (std::size_t i = 0; i + 7 < p.vertices.size(); i += 8) {
            const glm::vec3 pos(p.vertices[i], p.vertices[i + 1], p.vertices[i + 2]);
            lo = glm::min(lo, pos); hi = glm::max(hi, pos);
            lm->hullPoints.push_back(pos); // for the physics convex hull
            if (collides) lm->meshTris.push_back(pos);
            verts.push_back({pos,
                {p.vertices[i + 3], p.vertices[i + 4], p.vertices[i + 5]},
                {p.vertices[i + 6], p.vertices[i + 7]}});
        }
        lm->meshes.push_back(Mesh::create(verts));
        // Register this material as a library material so it shows up (and is
        // editable) in the Materials panel -- but first look for an identical
        // model-material already imported: a model whose parts all share one
        // material (very common) otherwise spawns a duplicate for every part.
        const glm::vec3 albedo(p.baseColor[0], p.baseColor[1], p.baseColor[2]);
        const float     opacity  = p.baseColor[3]; // glTF/Collada base-colour alpha
        const AlphaMode alpha    = (p.alphaCutout && !p.texPixels.empty())
                                       ? AlphaMode::Cutout : AlphaMode::Opaque;
        const bool      hasTex   = !p.texPixels.empty();
        const bool      hasNorm  = !p.normalPixels.empty();
        const bool      hasEmis  = !p.emissionPixels.empty();
        const bool      hasOrm   = !p.ormPixels.empty();
        // What the metallic-roughness map averages to, so the material's two
        // sliders can hold the average and the map only distribute it (see
        // MaterialDef::ormTex). glTF: roughness in G, metalness in B.
        glm::vec2 ormMean(1.0f);
        if (hasOrm) {
            double g = 0.0, b = 0.0;
            const std::size_t n = p.ormPixels.size() / 4;
            for (std::size_t i = 0; i < n; ++i) {
                g += p.ormPixels[i * 4 + 1];
                b += p.ormPixels[i * 4 + 2];
            }
            ormMean = glm::vec2(static_cast<float>(g / (255.0 * n)),
                                static_cast<float>(b / (255.0 * n)));
        }
        // A match needs the same source name, colour, alpha and the same set of
        // maps at the same resolutions -- close enough to be the same material,
        // strict enough that two different maps under a shared name (e.g. the
        // generic "Material") don't get merged. The colour map is compared by a
        // sampled fingerprint too: a retextured copy of a model keeps the name
        // and the sizes, and must still keep its own pixels.
        auto sameTex = [](const std::shared_ptr<Texture>& t, bool has, int w, int h) {
            if ((t != nullptr) != has) return false;
            return !has || (t->width() == w && t->height() == h);
        };
        std::uint64_t texSig = 0;
        if (hasTex) {
            texSig = 1469598103934665603ull;               // FNV-1a over ~16k texels
            const std::size_t n    = p.texPixels.size() / 4;
            const std::size_t step = std::max<std::size_t>(1, n / 16384) | 1;
            for (std::size_t i = 0; i < n; i += step)
                for (int c = 0; c < 4; ++c) {
                    texSig ^= p.texPixels[i * 4 + c];
                    texSig *= 1099511628211ull;
                }
        }
        AssetId matId;
        bool    reused = false;
        if (!p.materialName.empty())
            for (const MaterialDef& m : materials) {
                if (!m.fromModel || m.name != p.materialName) continue;
                if (glm::any(glm::greaterThan(glm::abs(m.albedo - albedo), glm::vec3(1e-3f))))
                    continue;
                if (std::abs(m.opacity - opacity) > 1e-3f || m.alphaMode != alpha) continue;
                if (m.glass != p.glass) continue;
                // Compare against the maps the model shipped, not the live ones:
                // a material whose texture the user overrode in the Materials
                // panel still stands for the same source material.
                if (!sameTex(m.modelTex, hasTex, p.texWidth, p.texHeight)) continue;
                if (m.modelTexSig != texSig) continue;
                if (!sameTex(m.modelNormalTex, hasNorm, p.normalWidth, p.normalHeight)) continue;
                if (!sameTex(m.modelEmissionTex, hasEmis, p.emissionWidth, p.emissionHeight)) continue;
                if (!sameTex(m.ormTex, hasOrm, p.ormWidth, p.ormHeight)) continue;
                matId = m.assetId; reused = true; break;
            }
        if (!reused) {
            MaterialDef def;
            def.assetId   = AssetId::generate(); // ephemeral (recreated on import)
            def.fromModel = true;
            // Name by the source material (shared across parts) so re-runs and
            // sibling parts dedupe against it; unnamed mats stay per-part unique.
            def.name      = p.materialName.empty()
                                ? lm->name + ":" + std::to_string(primIdx)
                                : p.materialName;
            def.albedo    = albedo;
            def.opacity   = opacity;
            // A pane: refracting by its index, tinted by its albedo (Beer's law).
            def.glass     = p.glass;
            if (p.glass) def.ior = std::clamp(p.ior, 1.0f, 3.0f);
            if (hasTex)
                def.tex = std::make_shared<Texture>(Texture::fromPixels(
                    p.texPixels.data(), p.texWidth, p.texHeight, 4));
            // Import a MASK/BLEND material whose colour map carries an alpha channel
            // as Cutout so its "transparency map" reads through by default (switch to
            // Blend in the Materials panel for soft/glassy translucency).
            def.alphaMode = alpha;
            // glTF's doubleSided, but only where it shows: on a surface with
            // holes in it (leaves, gratings, fences). Blender writes it for
            // every material whose backface culling is off -- its default --
            // and a closed mesh drawn from both sides only costs overdraw and
            // shadow acne. An opaque single plane is switched on by hand.
            def.doubleSided = p.doubleSided && alpha != AlphaMode::Opaque;
            if (hasNorm)
                def.normalTex = std::make_shared<Texture>(Texture::fromPixels(
                    p.normalPixels.data(), p.normalWidth, p.normalHeight, 4));
            // Emission (_Illum) map: glow white through the map's lit texels. Strength
            // > 1 pushes the lit texels past the bloom threshold so the glow blooms
            // (spills into the surroundings) instead of only self-illuminating.
            if (hasEmis) {
                def.emissionTex = std::make_shared<Texture>(Texture::fromPixels(
                    p.emissionPixels.data(), p.emissionWidth, p.emissionHeight, 4));
                def.emission = glm::vec3(1.0f);
                def.emissionStrength = 3.0f;
            }
            // glTF's emissive factor. It is linear; `emission` is sRGB (the shader
            // raises it to 2.2), hence the conversion. With a map the factor is the
            // tint over it; without one it is the whole glow.
            const glm::vec3 emisLin(p.emissive[0], p.emissive[1], p.emissive[2]);
            if (glm::any(glm::greaterThan(emisLin, glm::vec3(1e-4f)))) {
                // HDR factors (KHR_materials_emissive_strength) go into strength.
                const float peak = std::max({emisLin.x, emisLin.y, emisLin.z, 1.0f});
                def.emission = glm::pow(emisLin / peak, glm::vec3(1.0f / 2.2f));
                def.emissionStrength = (hasEmis ? 3.0f : 1.5f) * peak;
            }
            // Metallic-roughness: the factors times the map's average, so the
            // sliders show what the surface is on the whole (see ormTex).
            if (p.hasPbr) {
                def.roughness = glm::clamp(p.roughness * ormMean.x, 0.0f, 1.0f);
                // A metal map's painted, stony and concrete texels are seldom
                // exactly 0 -- a few levels of noise average out at 0.2 to 1 %.
                // Any reflectivity above 0 puts a surface on the environment
                // probe, which follows the camera: a whole station of paint and
                // rock took on the sheen of the lamps around the eye, grey-white
                // on mesas half a kilometre out, and it jumped each time the
                // probe was captured somewhere new. Below 5 % it is no metal.
                const float metal = p.metallic * ormMean.y;
                def.reflectivity = metal < 0.05f ? 0.0f : glm::clamp(metal, 0.0f, 1.0f);
            }
            if (hasOrm) {
                // Linear data, not colour: fromPixels uploads RGBA8 without an
                // sRGB decode, which is what a roughness map needs.
                def.ormTex = std::make_shared<Texture>(Texture::fromPixels(
                    p.ormPixels.data(), p.ormWidth, p.ormHeight, 4));
                def.ormMean = ormMean;
            }
            // Remember what the model shipped so the Materials panel can revert
            // a user override back to it (see MaterialDef::modelTex).
            def.modelTex         = def.tex;
            def.modelNormalTex   = def.normalTex;
            def.modelEmissionTex = def.emissionTex;
            def.modelTexSig      = texSig;
            matId = def.assetId;
            made_.push_back(def);
            materials.push_back(std::move(def));
        }
        lm->primMaterialId.push_back(matId);
        ++primIdx;
    }
    if (md.primitives.empty()) { lo = hi = glm::vec3(0.0f); }
    lm->boundsMin = lo; lm->boundsMax = hi;
    // Cap the physics hull cloud so convex-hull build stays cheap on big models;
    // keep the AABB corners so it still spans the full extent.
    if (lm->hullPoints.size() > 2048) {
        const std::size_t stride = lm->hullPoints.size() / 2048 + 1;
        std::vector<glm::vec3> reduced;
        reduced.reserve(2048 + 2);
        for (std::size_t i = 0; i < lm->hullPoints.size(); i += stride)
            reduced.push_back(lm->hullPoints[i]);
        reduced.push_back(lo); reduced.push_back(hi);
        lm->hullPoints = std::move(reduced);
    }
    // Keep the CPU model data for skinned characters so the editor can animate
    // them (CPU skinning re-uploads the meshes each frame).
    if (keepAnim && keepAnim->animated()) { lm->animated = true; lm->animData = keepAnim; }
    const int id = lm->id;
    models_.push_back(std::move(lm));
    return id;
}
