#include "Decals.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <glm/gtc/matrix_transform.hpp>

#include <fitzel/graphics/Material.hpp>
#include <fitzel/graphics/Texture.hpp>
#include <fitzel/render/Renderer.hpp>

#include <unordered_set>

#include "Component.hpp"   // DecalComponent, MeshComponent, ModelComponent, PhysicsComponent, SwingComponent
#include "Document.hpp"
#include "EditMesh.hpp"
#include "ModelLibrary.hpp"
#include "Modifiers.hpp"   // modifiers::shown
#include "SandboxMath.hpp" // rayTriangle
#include "SceneGraph.hpp"  // scenegraph::compose

namespace decals {
namespace {

// Keep the part of polygon `in` with s * p[axis] <= 0.5 (one face of the box).
void clipTo(const std::vector<glm::vec3>& in, int axis, float s, std::vector<glm::vec3>& out) {
    out.clear();
    const std::size_t n = in.size();
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec3& a = in[i];
        const glm::vec3& b = in[(i + 1) % n];
        const float da = s * a[axis] - 0.5f, db = s * b[axis] - 0.5f;
        if (da <= 0.0f) out.push_back(a);
        if ((da <= 0.0f) != (db <= 0.0f)) out.push_back(a + (b - a) * (da / (da - db)));
    }
}

// The world box the unit cube is mapped to.
void worldBox(const glm::mat4& m, glm::vec3& lo, glm::vec3& hi) {
    lo = glm::vec3(1e30f);
    hi = glm::vec3(-1e30f);
    for (int k = 0; k < 8; ++k) {
        const glm::vec3 c((k & 1) ? 0.5f : -0.5f, (k & 2) ? 0.5f : -0.5f, (k & 4) ? 0.5f : -0.5f);
        const glm::vec3 w(m * glm::vec4(c, 1.0f));
        lo = glm::min(lo, w);
        hi = glm::max(hi, w);
    }
}

bool overlaps(const glm::vec3& lo, const glm::vec3& hi, const glm::vec3& c, float r) {
    return c.x + r >= lo.x && c.x - r <= hi.x && c.y + r >= lo.y && c.y - r <= hi.y &&
           c.z + r >= lo.z && c.z - r <= hi.z;
}

// Everything that moves on its own -- a swing (Swing.hpp), a door -- and all that
// hangs below it. A placed decal leaves it out; a thrown one gives it a piece of
// its own that rides along (System::spawn), or the piece would stay in the air.
std::unordered_set<int> swinging(const std::vector<Entity>& entities) {
    std::unordered_set<int> out;
    for (const Entity& e : entities)
        if (e.components.get<SwingComponent>() || e.components.get<DoorComponent>())
            for (int id : scenegraph::subtree(entities, e.id)) out.insert(id);
    return out;
}

// What an object is that lets it take a decal, wherever it stands.
bool canReceive(const Entity& e) {
    if (!e.activeInHierarchy) return false;
    if (e.type == EntityType::Sun || e.type == EntityType::Light || e.type == EntityType::Empty) return false;
    if (e.components.get<DecalComponent>()) return false;
    if (const auto* ph = e.components.get<PhysicsComponent>(); ph && ph->dynamic) return false;
    return e.components.get<MeshComponent>() || e.components.get<ModelComponent>() ||
           isSolidPrimitive(e.type);
}

// May this object receive a decal at all?
bool receives(const Entity& e, const Receivers& who, const std::unordered_set<int>& moving) {
    if (!who.objects || e.id == who.skip) return false;
    if (who.only >= 0 ? e.id != who.only : moving.count(e.id) > 0) return false;
    return canReceive(e);
}

// The objects `who` lets receive, out of all of them.
std::vector<const Entity*> receiversOf(const std::vector<Entity>& entities, const Receivers& who) {
    std::vector<const Entity*> out;
    if (!who.objects) return out;
    const std::unordered_set<int> moving = swinging(entities);
    for (const Entity& e : entities)
        if (receives(e, who, moving)) out.push_back(&e);
    return out;
}

// A solid never made editable draws as its primitive: the same shape the editor
// gives it when it is made editable (ModelMode's convertToMesh), at its size.
EditMesh primitiveOf(const Entity& e) {
    switch (e.type) {
        case EntityType::Ramp:     return EditMesh::ramp(e.half);
        case EntityType::Cylinder: return EditMesh::cylinder(e.half);
        case EntityType::Sphere:   return EditMesh::sphere(e.half);
        case EntityType::Plane:    return EditMesh::plane(e.half);
        default:                   return EditMesh::box(e.half);
    }
}

std::uint64_t mixIn(std::uint64_t h, const void* p, std::size_t n) {
    const auto* b = static_cast<const unsigned char*>(p);
    for (std::size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
template <class T> std::uint64_t mixIn(std::uint64_t h, const T& v) { return mixIn(h, &v, sizeof v); }

// Where an object stands, without its size: what a piece riding on it follows.
glm::mat4 poseOf(const Entity& e) { return scenegraph::compose(e.center, e.rotation, glm::vec3(1.0f)); }

// An imported model's transform as SceneSubmit draws it.
glm::mat4 modelToWorld(const Entity& e, const LoadedModel& lm) {
    const glm::vec3 sz = glm::max(lm.size(), glm::vec3(1e-4f));
    return scenegraph::compose(e.center, e.rotation, (e.half * 2.0f) / sz) *
           glm::translate(glm::mat4(1.0f), -lm.center());
}

} // namespace

fitzel::MeshData project(const glm::mat4& boxToWorld, const std::vector<Tri>& tris, float lift,
                         float maxAngleDeg) {
    fitzel::MeshData out;
    const glm::mat4 toBox = glm::inverse(boxToWorld);
    const glm::vec3 down  = glm::normalize(glm::vec3(boxToWorld * glm::vec4(0.0f, -1.0f, 0.0f, 0.0f)));
    const float cosMax = std::cos(glm::radians(std::clamp(maxAngleDeg, 0.0f, 89.9f)));
    std::vector<glm::vec3> poly, next;
    for (const Tri& t : tris) {
        glm::vec3 n = glm::cross(t.b - t.a, t.c - t.a);
        const float len = glm::length(n);
        if (len < 1e-12f) continue;
        n /= len;
        // Facing the projection, and not too steeply: a wall beside a floor decal
        // would otherwise take the image as a long smear down its face.
        if (glm::dot(n, -down) < cosMax) continue;
        poly = {glm::vec3(toBox * glm::vec4(t.a, 1.0f)), glm::vec3(toBox * glm::vec4(t.b, 1.0f)),
                glm::vec3(toBox * glm::vec4(t.c, 1.0f))};
        for (int axis = 0; axis < 3 && poly.size() >= 3; ++axis)
            for (float s : {-1.0f, 1.0f}) {
                clipTo(poly, axis, s, next);
                poly.swap(next);
                if (poly.size() < 3) break;
            }
        if (poly.size() < 3) continue;
        const auto base = static_cast<std::uint32_t>(out.vertices.size());
        for (const glm::vec3& p : poly) {
            fitzel::Vertex v{};
            v.position = glm::vec3(boxToWorld * glm::vec4(p, 1.0f)) + n * lift;
            v.normal   = n;
            v.uv       = glm::vec2(p.x + 0.5f, 0.5f - p.z);
            out.vertices.push_back(v);
        }
        for (std::uint32_t k = 1; k + 1 < poly.size(); ++k) {
            out.indices.push_back(base);
            out.indices.push_back(base + k);
            out.indices.push_back(base + k + 1);
        }
    }
    return out;
}

namespace {

// What an object offers a decal, in world space, each triangle to `fn(a, b, c)`:
// a modelled mesh -- one the Procedural window cooked too -- as its modifier
// stack shows it, an imported static model's collision triangles, a plain
// primitive. A figure playing its animation offers nothing. `scratch` holds a
// mesh's corners while its faces are fanned.
template <class Fn>
void trianglesOf(const Entity& e, ModelLibrary& models, std::vector<glm::vec3>& scratch, Fn&& fn) {
    // A modelled mesh's faces, fanned into triangles, through `mm`.
    auto mesh = [&](const EditMesh& m, const glm::mat4& mm) {
        scratch.resize(m.verts.size());
        for (std::size_t i = 0; i < m.verts.size(); ++i) scratch[i] = glm::vec3(mm * glm::vec4(m.verts[i], 1.0f));
        for (const auto& f : m.faces)
            for (std::size_t k = 1; k + 1 < f.size(); ++k)
                fn(scratch[static_cast<std::size_t>(f[0])], scratch[static_cast<std::size_t>(f[k])],
                   scratch[static_cast<std::size_t>(f[k + 1])]);
    };
    if (const auto* mc = e.components.get<MeshComponent>()) {
        const modifiers::Shown shown = modifiers::shown(e, *mc);
        if (shown.mesh)
            mesh(*shown.mesh, scenegraph::compose(e.center, e.rotation, editmesh::fitScale(*shown.mesh, e.half)));
    } else if (const auto* mdl = e.components.get<ModelComponent>()) {
        const LoadedModel* lm = models.byId(mdl->modelId);
        if (!lm || lm->animated) return;
        const glm::mat4 mm = modelToWorld(e, *lm);
        for (std::size_t i = 0; i + 2 < lm->meshTris.size(); i += 3)
            fn(glm::vec3(mm * glm::vec4(lm->meshTris[i], 1.0f)), glm::vec3(mm * glm::vec4(lm->meshTris[i + 1], 1.0f)),
               glm::vec3(mm * glm::vec4(lm->meshTris[i + 2], 1.0f)));
    } else {
        mesh(primitiveOf(e), scenegraph::compose(e.center, e.rotation, glm::vec3(1.0f)));
    }
}

// gather() and signature() over a list already sifted by receives(): the placed
// decals share one list a frame instead of each sifting the whole scene again.
void gatherFrom(const std::vector<const Entity*>& list, ModelLibrary& models, const HeightFn& terrain,
                const glm::mat4& boxToWorld, const Receivers& who, std::vector<Tri>& out) {
    glm::vec3 lo, hi;
    worldBox(boxToWorld, lo, hi);
    auto inBox = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
        const glm::vec3 tlo = glm::min(a, glm::min(b, c)), thi = glm::max(a, glm::max(b, c));
        return thi.x >= lo.x && tlo.x <= hi.x && thi.y >= lo.y && tlo.y <= hi.y && thi.z >= lo.z && tlo.z <= hi.z;
    };
    std::vector<glm::vec3> scratch;
    for (const Entity* ep : list) {
        const Entity& e = *ep;
        if (!overlaps(lo, hi, e.center, glm::length(e.half) * 1.01f)) continue;
        // Gone as a whole (a glass sheet shot out): nothing left to receive.
        const bool model = !e.components.get<MeshComponent>() && e.components.get<ModelComponent>();
        if (who.hole && !e.components.get<ModelComponent>() && who.hole(e.id, e.center)) continue;
        trianglesOf(e, models, scratch, [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
            if (!inBox(a, b, c)) return;
            if (model && who.hole && who.hole(e.id, (a + b + c) / 3.0f)) return;   // a broken pane
            out.push_back({a, b, c});
        });
    }
    if (who.terrain && terrain) {
        // The drawn ground under the box, as a grid of quads fine enough for the
        // image to follow it: two dozen cells across the shorter side, no finer
        // than 5 cm, no coarser than a metre, at most 128 a side.
        const float spanX = hi.x - lo.x, spanZ = hi.z - lo.z;
        const float step = std::clamp(std::min(spanX, spanZ) / 24.0f, 0.05f, 1.0f);
        const int nx = std::clamp(static_cast<int>(std::ceil(spanX / step)), 1, 128);
        const int nz = std::clamp(static_cast<int>(std::ceil(spanZ / step)), 1, 128);
        const float sx = spanX / static_cast<float>(nx), sz = spanZ / static_cast<float>(nz);
        std::vector<glm::vec3> g(static_cast<std::size_t>((nx + 1) * (nz + 1)));
        for (int j = 0; j <= nz; ++j)
            for (int i = 0; i <= nx; ++i) {
                const float x = lo.x + sx * static_cast<float>(i), z = lo.z + sz * static_cast<float>(j);
                g[static_cast<std::size_t>(j * (nx + 1) + i)] = glm::vec3(x, terrain(x, z), z);
            }
        auto at = [&](int i, int j) { return g[static_cast<std::size_t>(j * (nx + 1) + i)]; };
        for (int j = 0; j < nz; ++j)
            for (int i = 0; i < nx; ++i) {
                const glm::vec3 a = at(i, j), b = at(i, j + 1), c = at(i + 1, j + 1), d = at(i + 1, j);
                if (inBox(a, b, c)) out.push_back({a, b, c});
                if (inBox(a, c, d)) out.push_back({a, c, d});
            }
    }
}

// One receiver's share of a signature: where it stands, how big, which mesh.
std::uint64_t receiverSig(std::uint64_t h, const Entity& e, const ModelComponent* mdl, const LoadedModel* lm) {
    h = mixIn(h, e.id);
    h = mixIn(h, e.center);
    h = mixIn(h, e.rotation);
    h = mixIn(h, e.half);
    h = mixIn(h, e.type);
    if (const auto* mc = e.components.get<MeshComponent>()) h = mixIn(h, modifiers::shown(e, *mc).revision);
    else if (mdl) {
        h = mixIn(h, mdl->modelId);
        h = mixIn(h, lm ? lm->meshTris.size() : std::size_t(0));
    }
    return h;
}

std::uint64_t signatureOf(const std::vector<const Entity*>& list, ModelLibrary& models,
                          const glm::mat4& boxToWorld, const Receivers& who) {
    glm::vec3 lo, hi;
    worldBox(boxToWorld, lo, hi);
    std::uint64_t h = 1469598103934665603ull;
    h = mixIn(h, boxToWorld);
    h = mixIn(h, who.objects);
    h = mixIn(h, who.terrain);
    for (const Entity* ep : list) {
        const Entity& e = *ep;
        if (!overlaps(lo, hi, e.center, glm::length(e.half) * 1.01f)) continue;
        // A figure playing its animation receives nothing (gather): its walking
        // through the box is no reason to cut again.
        const auto* mdl = e.components.get<ModelComponent>();
        const LoadedModel* lm = mdl ? models.byId(mdl->modelId) : nullptr;
        if (lm && lm->animated) continue;
        h = receiverSig(h, e, mdl, lm);
    }
    return h;
}

} // namespace

void gather(const std::vector<Entity>& entities, ModelLibrary& models, const HeightFn& terrain,
            const glm::mat4& boxToWorld, const Receivers& who, std::vector<Tri>& out) {
    gatherFrom(receiversOf(entities, who), models, terrain, boxToWorld, who, out);
}

std::uint64_t signature(const std::vector<Entity>& entities, ModelLibrary& models, const glm::mat4& boxToWorld,
                        const Receivers& who) {
    return signatureOf(receiversOf(entities, who), models, boxToWorld, who);
}

bool surfaceHit(const std::vector<Entity>& entities, ModelLibrary& models, const glm::vec3& from,
                const glm::vec3& dir, glm::vec3& pos, glm::vec3& normal) {
    if (glm::dot(dir, dir) < 1e-12f) return false;
    const glm::vec3 rd = glm::normalize(dir);
    float best = 1e30f;
    bool  hit  = false;
    std::vector<glm::vec3> scratch;
    for (const Entity* ep : receiversOf(entities, Receivers{})) {
        const Entity& e = *ep;
        // A sphere round it (its half-extents' diagonal, whatever the turn)
        // skips what the ray passes by, or meets only behind a nearer hit.
        const glm::vec3 oc = e.center - from;
        const float along = glm::dot(oc, rd), r = glm::length(e.half) * 1.01f;
        if (along < -r || along - r > best || glm::dot(oc, oc) - along * along > r * r) continue;
        trianglesOf(e, models, scratch, [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
            const glm::vec3 n = glm::cross(b - a, c - a);
            if (glm::dot(n, rd) >= 0.0f) return;   // turned away: not drawn, and takes no image
            const float t = rayTriangle(from, rd, a, b, c);
            if (t < 0.0f || t >= best) return;
            best   = t;
            pos    = from + rd * t;
            normal = glm::normalize(n);
            hit    = true;
        });
    }
    return hit;
}

glm::mat4 boxAt(const glm::vec3& pos, const glm::vec3& normal, float size, float spinDeg, float aspect) {
    const glm::vec3 up = glm::length(normal) > 1e-6f ? glm::normalize(normal) : glm::vec3(0.0f, 1.0f, 0.0f);
    // Any direction across the surface, then turned by the spin.
    glm::vec3 x = glm::cross(up, std::abs(up.y) < 0.95f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f));
    x = glm::normalize(x);
    const float a = glm::radians(spinDeg);
    x = glm::normalize(x * std::cos(a) + glm::cross(up, x) * std::sin(a));
    const glm::vec3 z = glm::cross(x, up);
    glm::mat4 m(1.0f);
    m[0] = glm::vec4(x * size, 0.0f);
    m[1] = glm::vec4(up * size * 0.5f, 0.0f);
    m[2] = glm::vec4(z * (size / std::max(aspect, 0.05f)), 0.0f);
    m[3] = glm::vec4(pos, 1.0f);
    return m;
}

std::vector<unsigned char> bulletHolePixels(int size) {
    size = std::max(size, 8);
    std::vector<unsigned char> px(static_cast<std::size_t>(size) * size * 4);
    auto hash = [](int x, int y) {
        std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<float>((h ^ (h >> 16)) & 0xffff) / 65535.0f;
    };
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
            const float r = std::sqrt(u * u + v * v);
            const float ang = std::atan2(v, u);
            // A ragged rim: the radius wobbles round the hole, the soot is spotty.
            const float rim  = 0.16f + 0.03f * std::sin(ang * 7.0f) + 0.02f * std::sin(ang * 13.0f + 1.3f);
            const float soot = 0.55f + 0.12f * std::sin(ang * 5.0f + 0.7f);
            float a, shade;
            if (r < rim) {           // the hole itself
                a = 1.0f;
                shade = 0.06f;
            } else if (r < rim + 0.05f) {   // its torn edge, a little lighter
                a = 1.0f;
                shade = 0.22f;
            } else if (r < soot) {          // the ring of soot, fading out
                const float k = 1.0f - (r - rim - 0.05f) / (soot - rim - 0.05f);
                a = std::clamp(k * k * (0.55f + 0.45f * hash(x, y)), 0.0f, 1.0f);
                shade = 0.12f;
            } else {
                a = 0.0f;
                shade = 0.0f;
            }
            unsigned char* d = &px[(static_cast<std::size_t>(y) * size + x) * 4];
            const auto c = static_cast<unsigned char>(std::clamp(shade * 255.0f, 0.0f, 255.0f));
            d[0] = c;
            d[1] = c;
            d[2] = static_cast<unsigned char>(std::clamp(shade * 240.0f, 0.0f, 255.0f));
            d[3] = static_cast<unsigned char>(std::clamp(a * 255.0f, 0.0f, 255.0f));
        }
    return px;
}

std::shared_ptr<fitzel::Texture> bulletHoleTexture() {
    const std::vector<unsigned char> px = bulletHolePixels(128);
    return std::make_shared<fitzel::Texture>(fitzel::Texture::fromPixels(px.data(), 128, 128, 4));
}

System::System()  = default;
System::~System() = default;

void System::update(const std::vector<Entity>& entities, ModelLibrary& models, const HeightFn& terrain) {
    for (auto& [id, p] : m_placed) p.seen = false;
    // What may receive, sifted once for all of them: a decal is never among it,
    // so no decal has to be left out of it on its own (Receivers::skip).
    std::vector<const Entity*> still;
    bool any = false;
    for (const Entity& e : entities)
        if (e.components.get<DecalComponent>() && e.activeInHierarchy) { any = true; break; }
    if (any) {
        Receivers all;
        still = receiversOf(entities, all);
    }
    const std::vector<const Entity*> none;
    for (const Entity& e : entities) {
        const auto* dc = e.components.get<DecalComponent>();
        if (!dc || !e.activeInHierarchy) continue;
        const glm::mat4 box = scenegraph::compose(e.center, e.rotation, glm::max(e.half * 2.0f, glm::vec3(1e-3f)));
        Receivers who;
        who.objects = dc->onObjects;
        who.terrain = dc->onTerrain && static_cast<bool>(terrain);
        who.skip    = e.id;
        const std::vector<const Entity*>& list = who.objects ? still : none;
        std::uint64_t sig = signatureOf(list, models, box, who);
        sig = mixIn(sig, dc->lift);
        sig = mixIn(sig, dc->maxAngle);
        Placed& p = m_placed[e.id];
        p.seen = true;
        if (p.sig == sig) continue;
        p.sig = sig;
        // Cut again only what changed: each receiver's piece is kept with the
        // signature it was cut at, so a chair rocking on a floor's dust cuts the
        // chair again, not the whole house round it.
        std::uint64_t boxSig = mixIn(1469598103934665603ull, box);
        boxSig = mixIn(boxSig, dc->lift);
        boxSig = mixIn(boxSig, dc->maxAngle);
        glm::vec3 lo, hi;
        worldBox(box, lo, hi);
        std::unordered_map<int, Piece> pieces;
        auto cut = [&](int key, std::uint64_t pieceSig, const std::vector<const Entity*>& from, const Receivers& by,
                       const HeightFn& ground) {
            const auto old = p.pieces.find(key);
            if (old != p.pieces.end() && old->second.sig == pieceSig) {
                pieces.emplace(key, std::move(old->second));
                return;
            }
            std::vector<Tri> tris;
            gatherFrom(from, models, ground, box, by, tris);
            pieces.emplace(key, Piece{pieceSig, project(box, tris, dc->lift, dc->maxAngle)});
        };
        Receivers solo = who;
        solo.terrain = false;
        std::vector<const Entity*> one(1);
        for (const Entity* q : list) {
            if (!overlaps(lo, hi, q->center, glm::length(q->half) * 1.01f)) continue;
            const auto* mdl = q->components.get<ModelComponent>();
            const LoadedModel* lm = mdl ? models.byId(mdl->modelId) : nullptr;
            if (lm && lm->animated) continue;
            one[0] = q;
            cut(q->id, receiverSig(boxSig, *q, mdl, lm), one, solo, HeightFn{});
        }
        // The ground: cut again when the box moves (it is not in the signature).
        if (who.terrain) {
            Receivers ground = who;
            ground.objects = false;
            cut(-1, boxSig, {}, ground, terrain);
        }
        p.pieces = std::move(pieces);
        fitzel::MeshData md;
        for (const auto& [id, piece] : p.pieces) {
            const auto base = static_cast<std::uint32_t>(md.vertices.size());
            md.vertices.insert(md.vertices.end(), piece.md.vertices.begin(), piece.md.vertices.end());
            for (std::uint32_t i : piece.md.indices) md.indices.push_back(base + i);
        }
        p.has = !md.indices.empty();
        if (p.has) p.mesh = fitzel::Mesh::create(md);
    }
    for (auto it = m_placed.begin(); it != m_placed.end();)
        it = it->second.seen ? std::next(it) : m_placed.erase(it);
}

const fitzel::Mesh* System::meshFor(int id) const {
    const auto it = m_placed.find(id);
    return it != m_placed.end() && it->second.has ? &it->second.mesh : nullptr;
}

bool System::spawn(const fitzel::AssetId& material, const glm::vec3& pos, const glm::vec3& normal, float size,
                   float spinDeg, const std::vector<Entity>& entities, ModelLibrary& models, const HeightFn& terrain,
                   float aspect) {
    const glm::mat4 box = boxAt(pos, normal, std::max(size, 0.01f), spinDeg, aspect);
    // A hole lies flat on its surface: anything steeper than this is a corner.
    constexpr float kLift = 0.004f, kMaxAngle = 60.0f;
    bool any = false;
    // What stands still: one piece in world space.
    {
        Receivers who;
        who.terrain = static_cast<bool>(terrain);
        who.hole = m_hole;
        std::vector<Tri> tris;
        gather(entities, models, terrain, box, who, tris);
        const fitzel::MeshData md = project(box, tris, kLift, kMaxAngle);
        if (!md.indices.empty()) {
            keep(Thrown{material, fitzel::Mesh::create(md)});
            any = true;
        }
    }
    // Each door or swing in the box: a piece of its own, carried along from here on.
    glm::vec3 lo, hi;
    worldBox(box, lo, hi);
    const std::unordered_set<int> moving = swinging(entities);
    for (const Entity& e : entities) {
        if (!moving.count(e.id) || !e.activeInHierarchy ||
            !overlaps(lo, hi, e.center, glm::length(e.half) * 1.01f))
            continue;
        Receivers one;
        one.terrain = false;
        one.only = e.id;
        one.hole = m_hole;
        std::vector<Tri> tris;
        gather(entities, models, HeightFn{}, box, one, tris);
        const fitzel::MeshData md = project(box, tris, kLift, kMaxAngle);
        if (md.indices.empty()) continue;
        keep(Thrown{material, fitzel::Mesh::create(md), e.id, glm::inverse(poseOf(e))});
        any = true;
    }
    return any;
}

void System::keep(Thrown&& t) {
    if (m_thrown.size() < kMaxThrown) {
        m_thrown.push_back(std::move(t));
    } else {
        m_thrown[m_next] = std::move(t);
        m_next = (m_next + 1) % kMaxThrown;
    }
}

void System::submitThrown(fitzel::Renderer& renderer, const std::vector<fitzel::Material>& gpuMats,
                          const std::vector<MaterialDef>& materials, const Document& document,
                          const std::vector<Entity>& entities, float dissolve) const {
    m_dissolveMats.clear();
    if (dissolve >= 0.999f) return;
    // The owners of the pieces that ride along, looked up once per frame.
    std::unordered_map<int, const Entity*> owners;
    for (const Thrown& t : m_thrown)
        if (t.owner >= 0) owners.emplace(t.owner, nullptr);
    if (!owners.empty())
        for (const Entity& e : entities)
            if (auto it = owners.find(e.id); it != owners.end()) it->second = &e;
    for (const Thrown& t : m_thrown) {
        glm::mat4 model(1.0f);
        if (t.owner >= 0) {
            // Where its door or swing went since: gone or hidden takes the piece too.
            const auto it = owners.find(t.owner);
            const Entity* e = it != owners.end() ? it->second : nullptr;
            if (!e || !e->activeInHierarchy) continue;
            model = poseOf(*e) * t.fromWorld;
        }
        const int mi = document.materialIndex(t.material);
        if (mi < 0 || mi >= static_cast<int>(gpuMats.size()) || mi >= static_cast<int>(materials.size())) continue;
        const MaterialDef& md = materials[static_cast<std::size_t>(mi)];
        const fitzel::Material* mat = &gpuMats[static_cast<std::size_t>(mi)];
        if (dissolve > 0.0f) {
            fitzel::Material dm = *mat;
            dm.set("uDissolve", dissolve).set("uDissolveGlow", glm::vec3(0.0f));
            m_dissolveMats.push_back(std::move(dm));
            mat = &m_dissolveMats.back();
        }
        renderer.submit(t.mesh, *mat, model,
                        /*castsPointShadow=*/false, /*reflective=*/false, md.opacity,
                        /*forceTransparent=*/md.alphaMode == AlphaMode::Blend || md.glass);
    }
}

void System::clearThrown() {
    m_thrown.clear();
    m_next = 0;
}

} // namespace decals
