#include "ExportUsd.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <stb_image_write.h>

#include <fitzel/graphics/Mesh.hpp>
#include <fitzel/graphics/Texture.hpp>

#include "Component.hpp"   // MeshComponent, ModelComponent, MaterialComponent
#include "Document.hpp"
#include "EditMesh.hpp"
#include "Export3mf.hpp"   // export3mf::objectsOf: which objects have a surface
#include "ModelLibrary.hpp"
#include "Modifiers.hpp"   // modifiers::shown
#include "SceneGraph.hpp"  // scenegraph::compose, worldOf, subtree

namespace exportusd {
namespace {

using fitzel::usd::ExportImage;
using fitzel::usd::ExportMaterial;
using fitzel::usd::ExportMesh;
using fitzel::usd::ExportPrim;

// An imported model's transform as SceneSubmit draws it.
glm::mat4 modelToWorld(const Entity& e, const LoadedModel& lm) {
    const glm::vec3 sz = glm::max(lm.size(), glm::vec3(1e-4f));
    return scenegraph::compose(e.center, e.rotation, (e.half * 2.0f) / sz) *
           glm::translate(glm::mat4(1.0f), -lm.center());
}

// A solid never made editable, as its shape: about as fine as it is drawn.
EditMesh primitiveOf(const Entity& e) {
    switch (e.type) {
        case EntityType::Ramp:     return EditMesh::ramp(e.half);
        case EntityType::Cylinder: return EditMesh::cylinder(e.half, 48);
        case EntityType::Sphere:   return EditMesh::sphere(e.half, 24, 48);
        case EntityType::Plane:    return EditMesh::plane(e.half);
        default:                   return EditMesh::box(e.half);
    }
}

float linear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

// The maps the materials use, each read back once and encoded as a file.
class Images {
public:
    enum class Kind { Color, Data, Normal };

    explicit Images(fitzel::usd::ExportScene& s) : s_(s) {}

    int add(const std::shared_ptr<fitzel::Texture>& t, const std::string& wanted, Kind kind) {
        if (!t || !t->isValid()) return -1;
        const auto key = std::make_pair(t.get(), static_cast<int>(kind));
        if (const auto it = byTex_.find(key); it != byTex_.end()) return it->second;
        fitzel::ImagePixels px = t->readback();
        int ix = -1;
        if (px.valid() && px.channels == 4) {
            // A normal map loaded bottom-up is drawn with its green turned round
            // (uNormalTopDown); as a file it is read top-down like any other.
            if (kind == Kind::Normal && t->bottomUp())
                for (std::size_t i = 1; i < px.pixels.size(); i += 4) px.pixels[i] = static_cast<unsigned char>(255 - px.pixels[i]);
            bool opaque = true;
            for (std::size_t i = 3; i < px.pixels.size() && opaque; i += 4) opaque = px.pixels[i] == 255;
            std::vector<unsigned char> rgb;
            const unsigned char* data = px.pixels.data();
            int channels = 4;
            if (opaque) {
                rgb.reserve(px.pixels.size() / 4 * 3);
                for (std::size_t i = 0; i < px.pixels.size(); i += 4) rgb.insert(rgb.end(), &px.pixels[i], &px.pixels[i] + 3);
                data = rgb.data();
                channels = 3;
            }
            ExportImage img;
            // A photo of a colour map as JPEG (a 4k PNG is tens of megabytes);
            // data maps and anything with an alpha stay lossless.
            const bool jpeg = kind == Kind::Color && opaque;
            const auto sink = [](void* ctx, void* d, int n) {
                auto* out = static_cast<std::vector<std::uint8_t>*>(ctx);
                out->insert(out->end(), static_cast<std::uint8_t*>(d), static_cast<std::uint8_t*>(d) + n);
            };
            const int ok = jpeg ? stbi_write_jpg_to_func(sink, &img.bytes, px.width, px.height, channels, data, 92)
                                : stbi_write_png_to_func(sink, &img.bytes, px.width, px.height, channels, data,
                                                         px.width * channels);
            if (ok && !img.bytes.empty()) {
                std::string base = fitzel::usd::primName(wanted);
                std::string name = base;
                for (int i = 2; !names_.insert(name).second; ++i) name = base + "_" + std::to_string(i);
                img.name = name + (jpeg ? ".jpg" : ".png");
                ix = static_cast<int>(s_.images.size());
                s_.images.push_back(std::move(img));
            }
        }
        byTex_[key] = ix;
        return ix;
    }

private:
    fitzel::usd::ExportScene&                                   s_;
    std::map<std::pair<const fitzel::Texture*, int>, int>        byTex_;
    std::unordered_set<std::string>                             names_;
};

ExportMaterial materialOf(const MaterialDef& md, Images& images) {
    ExportMaterial m;
    m.name = md.name.empty() ? "Material" : md.name;
    // A video's or a camera's picture is a frame of the moment, not a map.
    const bool live = md.videoId.valid() || !md.cameraName.empty();
    if (md.tex && !live) m.diffuseMap = images.add(md.tex, m.name + "_color", Images::Kind::Color);
    m.diffuse = m.diffuseMap >= 0 ? md.tint : md.albedo;
    m.opacity = md.opacity;
    if (m.diffuseMap >= 0 && md.alphaMode != AlphaMode::Opaque) {
        m.opacityFromMap = true;
        if (md.alphaMode == AlphaMode::Cutout) m.cutoff = std::max(md.alphaCutoff, 0.01f);
    }
    m.metallic  = md.reflectivity;
    m.roughness = md.roughness;
    if (md.ormTex) {
        m.ormMap = images.add(md.ormTex, m.name + "_orm", Images::Kind::Data);
        if (m.ormMap >= 0) {
            // The sliders hold the map's average; the shader spreads them by
            // texel / mean. As a factor on the map: slider / mean.
            m.roughness = md.roughness / std::max(md.ormMean.x, 1e-3f);
            m.metallic  = md.reflectivity / std::max(md.ormMean.y, 1e-3f);
        }
    }
    const glm::vec3 glow = glm::vec3(linear(md.emission.r), linear(md.emission.g), linear(md.emission.b)) *
                           md.emissionStrength;
    if (md.emissionTex && !live) m.emissiveMap = images.add(md.emissionTex, m.name + "_emission", Images::Kind::Color);
    m.emissive = glow;
    if (md.normalTex) m.normalMap = images.add(md.normalTex, m.name + "_normal", Images::Kind::Normal);
    // Glass lets through what its index lets through, whatever its opacity
    // says; to USD that is a fully transparent surface that still reflects
    // (opacity 0, opacityMode "transparent") with its index.
    if (md.glass) {
        m.opacity = 0.0f;
        m.ior     = md.ior;
    }
    return m;
}

} // namespace

std::vector<int> everything(const Document& doc) {
    std::vector<int> out;
    for (const Entity& e : doc.entities())
        if (e.parent < 0) out.push_back(e.id);
    return out;
}

Result gather(const Document& doc, ModelLibrary& models, const std::vector<int>& selected) {
    Result r;
    fitzel::usd::ExportScene& s = r.scene;
    Images images(s);
    const std::vector<MaterialDef>& mats = doc.materials();
    std::map<int, int> matOf;   // library index -> ExportScene::materials index
    std::vector<bool> doubleSided;
    const auto material = [&](const fitzel::AssetId& id) {
        if (mats.empty()) return -1;
        const int mi = std::clamp(doc.materialIndex(id), 0, static_cast<int>(mats.size()) - 1);
        const auto [it, fresh] = matOf.try_emplace(mi, static_cast<int>(s.materials.size()));
        if (fresh) {
            s.materials.push_back(materialOf(mats[static_cast<std::size_t>(mi)], images));
            doubleSided.push_back(mats[static_cast<std::size_t>(mi)].doubleSided);
        }
        return it->second;
    };
    const auto ownMaterial = [](const Entity& e) {
        const auto* mc = e.components.get<MaterialComponent>();
        return mc ? mc->material : fitzel::AssetId{};
    };

    // What goes: every object with a surface below a selected one, and the
    // objects between it and the selection, so the hierarchy keeps its shape.
    const std::vector<int> surfaced = export3mf::objectsOf(doc, selected);
    const std::unordered_set<int> hasSurface(surfaced.begin(), surfaced.end());
    std::unordered_set<int> within;
    for (int id : selected)
        for (int d : scenegraph::subtree(doc.entities(), id)) within.insert(d);
    std::unordered_set<int> keep;
    for (int id : surfaced)   // up to the first ancestor already kept: the rest of the way is too
        for (const Entity* e = doc.find(id); e && within.count(e->id) && keep.insert(e->id).second;
             e = e->parent >= 0 ? doc.find(e->parent) : nullptr)
            continue;

    std::unordered_map<int, int> primOf;   // entity id -> ExportScene::prims index
    std::unordered_set<int> seen;
    bool first = true;
    for (int root : selected)
        for (int id : scenegraph::subtree(doc.entities(), root)) {
            if (!keep.count(id) || !seen.insert(id).second) continue;
            const Entity& e = *doc.find(id);
            const glm::dmat4 world(scenegraph::worldOf(e));
            ExportPrim p;
            p.name = e.name.empty() ? entityTypeName(e.type) : e.name;
            // Relative to the nearest ancestor that goes too.
            int parentPrim = -1;
            glm::dmat4 parentWorld(1.0);
            for (const Entity* a = e.parent >= 0 ? doc.find(e.parent) : nullptr; a;
                 a = a->parent >= 0 ? doc.find(a->parent) : nullptr)
                if (const auto it = primOf.find(a->id); it != primOf.end()) {
                    parentPrim = it->second;
                    parentWorld = glm::dmat4(scenegraph::worldOf(*a));
                    break;
                }
            p.local = glm::inverse(parentWorld) * world;

            if (hasSurface.count(id)) {
                const glm::dmat4 toLocal = glm::inverse(world);
                std::size_t tris = 0;
                const auto add = [&](const fitzel::MeshData& md, const glm::dmat4& meshWorld, int mat) {
                    ExportMesh m;
                    m.material = mat;
                    const glm::dmat4 toObj = toLocal * meshWorld;
                    const glm::dmat3 nrm = glm::inverseTranspose(glm::dmat3(toObj));
                    const bool mirrored = glm::determinant(glm::dmat3(toObj)) < 0.0;
                    m.points.reserve(md.vertices.size());
                    for (const fitzel::Vertex& v : md.vertices) {
                        m.points.push_back(glm::vec3(toObj * glm::dvec4(glm::dvec3(v.position), 1.0)));
                        const glm::dvec3 n = nrm * glm::dvec3(v.normal);
                        const double len = glm::length(n);
                        m.normals.push_back(glm::vec3(len > 1e-20 ? n / len : glm::dvec3(0, 1, 0)));
                        m.uvs.push_back(v.uv);
                        const glm::dvec3 w = glm::dvec3(meshWorld * glm::dvec4(glm::dvec3(v.position), 1.0));
                        r.lo = first ? w : glm::min(r.lo, w);
                        r.hi = first ? w : glm::max(r.hi, w);
                        first = false;
                    }
                    const std::size_t nv = md.vertices.size();
                    if (md.indices.empty()) {   // a plain triangle list
                        for (std::size_t i = 0; i < nv; ++i) m.indices.push_back(static_cast<std::uint32_t>(i));
                    } else {
                        for (std::size_t i = 0; i + 2 < md.indices.size(); i += 3)
                            if (md.indices[i] < nv && md.indices[i + 1] < nv && md.indices[i + 2] < nv)
                                m.indices.insert(m.indices.end(), {md.indices[i], md.indices[i + 1], md.indices[i + 2]});
                    }
                    if (mirrored)
                        for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) std::swap(m.indices[i + 1], m.indices[i + 2]);
                    m.indices.resize(m.indices.size() / 3 * 3);
                    if (m.indices.empty()) return;
                    tris += m.indices.size() / 3;
                    if (mat >= 0 && doubleSided[static_cast<std::size_t>(mat)]) p.doubleSided = true;
                    p.meshes.push_back(std::move(m));
                };
                if (e.type == EntityType::Model) {
                    const auto* mdl = e.components.get<ModelComponent>();
                    if (const LoadedModel* lm = models.byId(mdl->modelId)) {
                        const glm::dmat4 mw(modelToWorld(e, *lm));
                        for (std::size_t i = 0; i < lm->meshes.size(); ++i)
                            add(lm->meshes[i].readback(), mw,
                                material(i < lm->primMaterialId.size() ? lm->primMaterialId[i] : fitzel::AssetId{}));
                    }
                } else if (const auto* mc = e.components.get<MeshComponent>()) {
                    const modifiers::Shown shown = modifiers::shown(e, *mc);
                    if (shown.mesh) {
                        const glm::dmat4 mw(scenegraph::compose(e.center, e.rotation, editmesh::fitScale(*shown.mesh, e.half)));
                        for (const editmesh::Group& g : editmesh::buildGroups(*shown.mesh))
                            add(g.data, mw, material(g.material.valid() ? g.material : ownMaterial(e)));
                    }
                } else {
                    const glm::dmat4 mw(scenegraph::compose(e.center, e.rotation, glm::vec3(1.0f)));
                    for (const editmesh::Group& g : editmesh::buildGroups(primitiveOf(e)))
                        add(g.data, mw, material(g.material.valid() ? g.material : ownMaterial(e)));
                }
                if (tris) {
                    ++r.objects;
                    r.triangles += tris;
                } else {
                    ++r.skipped;
                }
            }
            const int ix = static_cast<int>(s.prims.size());
            primOf[id] = ix;
            s.prims.push_back(std::move(p));
            if (parentPrim >= 0) s.prims[static_cast<std::size_t>(parentPrim)].children.push_back(ix);
            else s.roots.push_back(ix);
        }
    return r;
}

void toOrigin(Result& r) {
    if (r.empty()) return;
    const glm::dvec3 shift(-0.5 * (r.lo.x + r.hi.x), -r.lo.y, -0.5 * (r.lo.z + r.hi.z));
    for (int root : r.scene.roots) {
        ExportPrim& p = r.scene.prims[static_cast<std::size_t>(root)];
        p.local = glm::translate(glm::dmat4(1.0), shift) * p.local;
    }
    r.lo += shift;
    r.hi += shift;
}

} // namespace exportusd
