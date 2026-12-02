// A composed USD stage as ModelData (Usd.hpp).
//
// Four steps. The traversal finds what is drawn -- every defined, active,
// visible gprim that is not a guide, with its world transform, instancers
// spread into one piece per instance. Each gprim is then built once in its own
// space, split by the material its faces are bound to, the UVs read through the
// primvar that material samples. The materials' maps are decoded (in parallel,
// each file once) and packed the way ModelPrimitive wants them. Last the pieces
// are placed: one model, or one node per piece.
#include <fitzel/world/Usd.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <stb_image.h>
#include <tinyexr.h>

namespace fitzel {

bool isUsdPath(const std::string& path) {
    std::string e = std::filesystem::path(path).extension().string();
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ".usd" || e == ".usda" || e == ".usdc" || e == ".usdz";
}

namespace usd {
namespace {

constexpr double kPi = 3.14159265358979323846;

// --- Reading values ----------------------------------------------------------------

const Value* valueOf(const Prim& p, const std::string& name, double t) {
    const Property* a = p.prop(name);
    if (!a || !a->authored()) return nullptr;
    const Value& v = a->at(t);
    return v.kind == Value::Kind::Block || v.empty() ? nullptr : &v;
}

double number(const Prim& p, const std::string& name, double t, double fallback) {
    const Value* v = valueOf(p, name, t);
    return v && v->kind == Value::Kind::Number && !v->num.empty() ? v->num[0] : fallback;
}

std::string token(const Prim& p, const std::string& name, double t, const std::string& fallback = {}) {
    const Value* v = valueOf(p, name, t);
    return v && !v->str.empty() ? v->str[0] : fallback;
}

glm::dvec3 vec3(const Value& v, std::size_t i = 0) {
    return glm::dvec3(v.number(i * 3), v.number(i * 3 + 1), v.number(i * 3 + 2));
}

// --- Transforms --------------------------------------------------------------------

glm::dmat4 rotateAxis(int axis, double deg) {
    glm::dvec3 a(0.0);
    a[axis] = 1.0;
    return glm::rotate(glm::dmat4(1.0), glm::radians(deg), a);
}

// USD stores a matrix row by row for row vectors; read straight into glm's
// columns that is the same matrix for column vectors.
glm::dmat4 matrixOf(const Value& v, std::size_t at = 0) {
    glm::dmat4 m(1.0);
    if (v.num.size() < at + 16) return m;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) m[c][r] = v.num[at + static_cast<std::size_t>(c * 4 + r)];
    return m;
}

glm::dquat quatOf(const Value& v, std::size_t i = 0) {
    // Value keeps (w, x, y, z).
    return glm::normalize(glm::dquat(v.number(i * 4, 1.0), v.number(i * 4 + 1), v.number(i * 4 + 2),
                                     v.number(i * 4 + 3)));
}

// The prim's own transform from its xformOpOrder. `reset` when it starts with
// !resetXformStack!: the parents' transforms do not apply.
glm::dmat4 localTransform(const Prim& p, double t, bool& reset) {
    reset = false;
    glm::dmat4 m(1.0);
    const Value* order = valueOf(p, "xformOpOrder", t);
    if (!order) return m;
    for (const std::string& opIn : order->str) {
        if (opIn == "!resetXformStack!") {
            reset = true;
            m = glm::dmat4(1.0);
            continue;
        }
        std::string op = opIn;
        const bool invert = op.compare(0, 8, "!invert!") == 0;
        if (invert) op = op.substr(8);
        const Value* v = valueOf(p, op, t);
        // "xformOp:rotateXYZ:pivot" -> "rotateXYZ"
        std::string kind = op.compare(0, 8, "xformOp:") == 0 ? op.substr(8) : op;
        kind = kind.substr(0, kind.find(':'));
        glm::dmat4 x(1.0);
        if (!v) {
            // An inverted pivot names the op it undoes; an op without a value is none.
            continue;
        }
        if (kind == "translate") {
            x = glm::translate(glm::dmat4(1.0), vec3(*v));
        } else if (kind == "scale") {
            x = glm::scale(glm::dmat4(1.0), v->count() && v->width == 1 ? glm::dvec3(v->number(0)) : vec3(*v));
        } else if (kind == "rotateX" || kind == "rotateY" || kind == "rotateZ") {
            x = rotateAxis(kind[6] - 'X', v->number(0));
        } else if (kind.size() == 9 && kind.compare(0, 6, "rotate") == 0) {
            // rotateXYZ: about X first, then Y, then Z -- Rz * Ry * Rx on a column vector.
            for (int k = 0; k < 3; ++k) {
                const int axis = kind[6 + k] - 'X';
                if (axis < 0 || axis > 2) continue;
                x = rotateAxis(axis, v->number(static_cast<std::size_t>(axis))) * x;
            }
        } else if (kind == "orient") {
            x = glm::mat4_cast(quatOf(*v));
        } else if (kind == "transform") {
            x = matrixOf(*v);
        } else {
            continue;
        }
        m = m * (invert ? glm::inverse(x) : x);
    }
    return m;
}

// --- Images ------------------------------------------------------------------------

struct Image {
    SharedPixels px;
    int          w = 0, h = 0;
    bool         ok() const { return !px.empty(); }
};

Image decodeImage(const std::vector<std::uint8_t>& bytes, const std::string& id) {
    Image img;
    if (bytes.empty() || bytes.size() > static_cast<std::size_t>(INT_MAX)) return img;
    std::string ext = std::filesystem::path(id.back() == ']' ? id.substr(0, id.size() - 1) : id).extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".exr") {
        float* rgba = nullptr;
        int w = 0, h = 0;
        const char* err = nullptr;
        if (LoadEXRFromMemory(&rgba, &w, &h, bytes.data(), bytes.size(), &err) != TINYEXR_SUCCESS) {
            if (err) FreeEXRErrorMessage(err);
            return img;
        }
        std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
        for (std::size_t i = 0; i < px.size(); ++i)
            px[i] = static_cast<std::uint8_t>(std::clamp(rgba[i], 0.0f, 1.0f) * 255.0f + 0.5f);
        std::free(rgba);
        img.px = SharedPixels(std::move(px));
        img.w = w;
        img.h = h;
        return img;
    }
    constexpr int kMaxSide = 16384;
    int w = 0, h = 0, ch = 0;
    const int n = static_cast<int>(bytes.size());
    if (!stbi_info_from_memory(bytes.data(), n, &w, &h, &ch) || w <= 0 || h <= 0 || w > kMaxSide || h > kMaxSide)
        return img;
    unsigned char* p = stbi_load_from_memory(bytes.data(), n, &w, &h, &ch, 4);
    if (!p) return img;
    img.px = SharedPixels(std::vector<std::uint8_t>(p, p + static_cast<std::size_t>(w) * h * 4));
    img.w = w;
    img.h = h;
    stbi_image_free(p);
    return img;
}

// --- Materials -----------------------------------------------------------------------

// A shader input that comes from a texture: the file, which of its outputs
// (-1 the colour, 0..3 r g b a), scale and bias, and the UVs it reads.
struct TexRef {
    std::string file;
    int         channel = -1;
    glm::vec4   scale{1.0f};
    glm::vec4   bias{0.0f};
    std::string uv;
    bool        xform = false;
    glm::vec2   uvScale{1.0f}, uvTranslate{0.0f};
    float       uvRotate = 0.0f;
    bool        valid() const { return !file.empty(); }
};

struct Input {
    bool                authored = false;
    std::vector<double> value;
    TexRef              tex;
};

struct Material {
    std::string name;
    bool        found = false;
    glm::vec3   base{0.18f};
    TexRef      baseTex;
    float       opacity = 1.0f;
    TexRef      opacityTex;
    float       threshold = 0.0f;
    float       metallic = 0.0f;
    TexRef      metalTex;
    float       roughness = 0.5f;
    TexRef      roughTex;
    TexRef      occTex;
    glm::vec3   emissive{0.0f};
    TexRef      emisTex;
    TexRef      normalTex;
    float       ior = 1.5f;
    std::string opacityMode = "transparent";
    bool        transmissive = false;   // a shader that says glass outright
    std::string uv;   // the primvar the maps read; empty: any texture coordinates
    bool        uvXform = false;
    glm::vec2   uvScale{1.0f}, uvTranslate{0.0f};
    float       uvRotate = 0.0f;
};

int channelOf(const std::string& output) {
    // "outputs:rgb" / "outputs:r" / MaterialX "outputs:out"
    const std::string o = output.compare(0, 8, "outputs:") == 0 ? output.substr(8) : output;
    if (o == "r" || o == "x") return 0;
    if (o == "g" || o == "y") return 1;
    if (o == "b" || o == "z") return 2;
    if (o == "a" || o == "w") return 3;
    return -1;
}

class Shading {
public:
    Shading(const Stage& st, double t) : st_(st), t_(t) {}

    // The material a prim's faces wear: the nearest binding on it or above it.
    std::string boundTo(int prim) const {
        for (int p = prim; p > 0; p = st_.prims[static_cast<std::size_t>(p)].parent) {
            const Prim& pr = st_.prims[static_cast<std::size_t>(p)];
            for (const char* rel : {"material:binding:full", "material:binding", "material:binding:preview"}) {
                const Property* b = pr.prop(rel);
                if (b && b->relationship && !b->targets.empty()) return b->targets[0];
            }
        }
        return {};
    }

    const Material& material(const std::string& path) {
        auto it = cache_.find(path);
        if (it != cache_.end()) return it->second;
        Material m = read(path);
        return cache_.emplace(path, std::move(m)).first->second;
    }

private:
    // Where a connection leads: the prim and the property's name.
    const Prim* source(const std::string& target, std::string& prop) const {
        prop = pathName(target);
        return st_.find(parentPath(target));
    }

    // A connected output followed through node graphs to the node that makes it.
    const Prim* producer(const Property* p, std::string& output) const {
        for (int hop = 0; p && !p->targets.empty() && hop < 16; ++hop) {
            std::string prop;
            const Prim* src = source(p->targets[0], prop);
            if (!src) return nullptr;
            const Property* next = src->prop(prop);
            const bool passThrough = next && !next->targets.empty() &&
                                     (src->typeName == "NodeGraph" || src->typeName == "Material" ||
                                      prop.compare(0, 7, "inputs:") == 0);
            if (passThrough) {
                p = next;
                continue;
            }
            output = prop;
            return src;
        }
        return nullptr;
    }

    std::string idOf(const Prim& shader) const {
        std::string id = token(shader, "info:id", t_);
        if (id.empty()) id = token(shader, "info:mdl:sourceAsset:subIdentifier", t_);
        if (id.empty()) {
            const Value* a = valueOf(shader, "info:mdl:sourceAsset", t_);
            if (a && !a->str.empty()) id = std::filesystem::path(a->str[0]).stem().string();
        }
        return id;
    }

    // The primvar a texture's coordinates come from: a primvar reader's
    // varname, through an optional UsdTransform2d.
    void readUv(const Prim& tex, const char* input, TexRef& r) const {
        std::string out;
        const Prim* src = producer(tex.prop(input), out);
        for (int hop = 0; src && hop < 8; ++hop) {
            const std::string id = idOf(*src);
            if (id == "UsdTransform2d" || id == "ND_place2d_vector2") {
                r.xform = true;
                if (const Value* s = valueOf(*src, "inputs:scale", t_)) r.uvScale = glm::vec2(s->number(0, 1), s->number(1, 1));
                if (const Value* s = valueOf(*src, "inputs:translation", t_)) r.uvTranslate = glm::vec2(s->number(0), s->number(1));
                if (const Value* s = valueOf(*src, "inputs:offset", t_)) r.uvTranslate = glm::vec2(s->number(0), s->number(1));
                r.uvRotate = static_cast<float>(number(*src, "inputs:rotation", t_, number(*src, "inputs:rotate", t_, 0.0)));
                src = producer(src->prop(id == "UsdTransform2d" ? "inputs:in" : "inputs:texcoord"), out);
                continue;
            }
            if (id.compare(0, 16, "UsdPrimvarReader") == 0 || id.compare(0, 16, "ND_geompropvalue") == 0 ||
                id == "ND_texcoord_vector2") {
                const Property* vn = src->prop(id == "ND_texcoord_vector2" ? "inputs:index" : "inputs:varname");
                if (!vn) vn = src->prop("inputs:geomprop");
                // The name may itself be a material input ("frame:stPrimvarName").
                while (vn && !vn->targets.empty()) {
                    std::string prop;
                    const Prim* owner = source(vn->targets[0], prop);
                    vn = owner ? owner->prop(prop) : nullptr;
                }
                if (vn && !vn->value.str.empty()) r.uv = vn->value.str[0];
                if (id == "ND_texcoord_vector2") r.uv.clear();
            }
            break;
        }
    }

    TexRef texture(const Prim& tex, const std::string& output) const {
        TexRef r;
        const Value* f = valueOf(tex, "inputs:file", t_);
        if (!f || f->str.empty() || f->str[0].empty()) return r;
        r.file    = f->str[0];
        r.channel = channelOf(output);
        if (const Value* s = valueOf(tex, "inputs:scale", t_))
            r.scale = glm::vec4(s->number(0, 1), s->number(1, 1), s->number(2, 1), s->number(3, 1));
        if (const Value* b = valueOf(tex, "inputs:bias", t_))
            r.bias = glm::vec4(b->number(0), b->number(1), b->number(2), b->number(3));
        readUv(tex, "inputs:st", r);
        if (r.uv.empty()) readUv(tex, "inputs:texcoord", r);
        return r;
    }

    // One input of a surface shader: its value, or the texture it is fed from.
    Input input(const Prim& shader, const char* name) const {
        Input in;
        const Property* p = shader.prop(std::string("inputs:") + name);
        if (!p) return in;
        // Through material / node-graph interface inputs to a value or a node.
        for (int hop = 0; p && hop < 16; ++hop) {
            if (p->targets.empty()) {
                const Value& v = p->at(t_);
                if (v.kind == Value::Kind::Number) {
                    in.authored = true;
                    in.value = v.num;
                }
                return in;
            }
            std::string prop;
            const Prim* src = source(p->targets[0], prop);
            if (!src) return in;
            const Property* next = src->prop(prop);
            if (prop.compare(0, 7, "inputs:") == 0 ||
                ((src->typeName == "NodeGraph" || src->typeName == "Material") && next && !next->targets.empty())) {
                p = next;
                continue;
            }
            const std::string id = idOf(*src);
            if (id == "UsdUVTexture" || id.compare(0, 9, "ND_image_") == 0 || id.compare(0, 14, "ND_tiledimage_") == 0) {
                in.tex = texture(*src, prop);
                in.authored = in.tex.valid();
                if (id.compare(0, 3, "ND_") == 0 && in.tex.channel < 0 && id.find("_float") != std::string::npos)
                    in.tex.channel = 0;
            }
            return in;
        }
        return in;
    }

    static glm::vec3 color(const Input& in, glm::vec3 fallback) {
        if (in.value.size() >= 3) return glm::vec3(in.value[0], in.value[1], in.value[2]);
        if (in.value.size() == 1) return glm::vec3(static_cast<float>(in.value[0]));
        return fallback;
    }
    static float scalar(const Input& in, float fallback) {
        return in.value.empty() ? fallback : static_cast<float>(in.value[0]);
    }

    Material read(const std::string& path) const {
        Material m;
        const Prim* mat = st_.find(path);
        if (!mat) return m;
        m.name = mat->name;
        // The surface: the universal output, else a render context's.
        const Property* out = mat->prop("outputs:surface");
        if (!out || out->targets.empty()) out = mat->prop("outputs:mtlx:surface");
        if (!out || out->targets.empty())
            for (const Property& p : mat->properties)
                if (p.name.compare(0, 8, "outputs:") == 0 && p.name.size() > 8 &&
                    p.name.compare(p.name.size() - 8, 8, ":surface") == 0 && !p.targets.empty()) {
                    out = &p;
                    break;
                }
        std::string output;
        const Prim* shader = out ? producer(out, output) : nullptr;
        if (!shader) return m;
        const std::string id = idOf(*shader);
        m.found = true;
        const auto take = [&](const Input& in, TexRef& tex) {
            if (in.tex.valid()) tex = in.tex;
        };
        if (id == "UsdPreviewSurface" || id == "ND_UsdPreviewSurface_surfaceshader") {
            const Input base = input(*shader, "diffuseColor");
            m.base = color(base, m.base);
            take(base, m.baseTex);
            const Input op = input(*shader, "opacity");
            m.opacity = scalar(op, 1.0f);
            take(op, m.opacityTex);
            m.threshold = scalar(input(*shader, "opacityThreshold"), 0.0f);
            const Input metal = input(*shader, "metallic");
            m.metallic = scalar(metal, 0.0f);
            take(metal, m.metalTex);
            const Input rough = input(*shader, "roughness");
            m.roughness = scalar(rough, 0.5f);
            take(rough, m.roughTex);
            take(input(*shader, "occlusion"), m.occTex);
            const Input em = input(*shader, "emissiveColor");
            m.emissive = color(em, glm::vec3(0.0f));
            take(em, m.emisTex);
            take(input(*shader, "normal"), m.normalTex);
            m.ior = scalar(input(*shader, "ior"), 1.5f);
            if (const Property* om = shader->prop("inputs:opacityMode"); om && !om->value.str.empty())
                m.opacityMode = om->value.str[0];
        } else if (id == "ND_standard_surface_surfaceshader" || id == "ND_open_pbr_surface_surfaceshader") {
            const bool open = id == "ND_open_pbr_surface_surfaceshader";
            const Input base = input(*shader, "base_color");
            const float weight = scalar(input(*shader, open ? "base_weight" : "base"), open ? 1.0f : 0.8f);
            m.base = color(base, glm::vec3(0.8f)) * (base.tex.valid() ? 1.0f : weight);
            take(base, m.baseTex);
            const Input metal = input(*shader, open ? "base_metalness" : "metalness");
            m.metallic = scalar(metal, 0.0f);
            take(metal, m.metalTex);
            const Input rough = input(*shader, "specular_roughness");
            m.roughness = scalar(rough, open ? 0.3f : 0.2f);
            take(rough, m.roughTex);
            const Input em = input(*shader, "emission_color");
            const float emw = scalar(input(*shader, open ? "emission_luminance" : "emission"), 0.0f);
            m.emissive = color(em, glm::vec3(1.0f)) * (open ? emw / 1000.0f : emw);
            if (emw > 0.0f) take(em, m.emisTex);
            const Input op = input(*shader, open ? "geometry_opacity" : "opacity");
            m.opacity = scalar(op, 1.0f);
            take(op, m.opacityTex);
            take(input(*shader, open ? "geometry_normal" : "normal"), m.normalTex);
            m.transmissive = scalar(input(*shader, open ? "transmission_weight" : "transmission"), 0.0f) >= 0.5f;
            m.ior = scalar(input(*shader, open ? "specular_ior" : "specular_IOR"), 1.5f);
            // A MaterialX normal map goes through a normalmap node to the image.
            if (!m.normalTex.valid()) {
                const Property* np = shader->prop(open ? "inputs:geometry_normal" : "inputs:normal");
                std::string o;
                if (const Prim* nm = producer(np, o); nm && idOf(*nm).compare(0, 12, "ND_normalmap") == 0)
                    take(input(*nm, "in"), m.normalTex);
            }
        } else if (id == "OmniPBR" || id == "OmniPBR_Opacity" || id == "OmniSurface" || id == "OmniGlass") {
            const Input base = input(*shader, "diffuse_color_constant");
            m.base = color(base, glm::vec3(0.2f));
            take(input(*shader, "diffuse_texture"), m.baseTex);
            m.metallic = scalar(input(*shader, "metallic_constant"), 0.0f);
            take(input(*shader, "metallic_texture"), m.metalTex);
            m.roughness = scalar(input(*shader, "reflection_roughness_constant"), 0.5f);
            take(input(*shader, "reflectionroughness_texture"), m.roughTex);
            take(input(*shader, "normalmap_texture"), m.normalTex);
            take(input(*shader, "ao_texture"), m.occTex);
            if (scalar(input(*shader, "enable_emission"), 0.0f) != 0.0f) {
                m.emissive = color(input(*shader, "emissive_color"), glm::vec3(1.0f)) *
                             scalar(input(*shader, "emissive_intensity"), 40.0f) / 1000.0f;
                take(input(*shader, "emissive_color_texture"), m.emisTex);
            }
            if (scalar(input(*shader, "enable_opacity"), 0.0f) != 0.0f) {
                m.opacity = scalar(input(*shader, "opacity_constant"), 1.0f);
                take(input(*shader, "opacity_texture"), m.opacityTex);
                m.threshold = scalar(input(*shader, "opacity_threshold"), 0.0f);
            }
            // MDL texture inputs are bare assets on the shader.
            const auto asset = [&](const char* in, TexRef& tex) {
                if (tex.valid()) return;
                if (const Value* v = valueOf(*shader, std::string("inputs:") + in, t_); v && !v->str.empty() &&
                    v->type.compare(0, 5, "asset") == 0 && !v->str[0].empty())
                    tex.file = v->str[0];
            };
            asset("diffuse_texture", m.baseTex);
            asset("normalmap_texture", m.normalTex);
            asset("reflectionroughness_texture", m.roughTex);
            asset("metallic_texture", m.metalTex);
            asset("ao_texture", m.occTex);
            if (m.metalTex.valid()) m.metalTex.channel = 0;
            if (m.roughTex.valid()) m.roughTex.channel = 0;
            if (m.occTex.valid()) m.occTex.channel = 0;
            if (m.baseTex.valid()) m.base = glm::vec3(1.0f);
            if (id == "OmniGlass") {
                m.transmissive = true;
                m.ior  = scalar(input(*shader, "glass_ior"), 1.491f);
                m.base = color(input(*shader, "glass_color"), glm::vec3(1.0f));
            }
        } else {
            m.found = false;
        }
        // The UVs every map reads: the colour map's if it has one.
        for (const TexRef* t : {&m.baseTex, &m.normalTex, &m.emisTex, &m.roughTex, &m.metalTex, &m.occTex, &m.opacityTex})
            if (t->valid()) {
                m.uv          = t->uv;
                m.uvXform     = t->xform;
                m.uvScale     = t->uvScale;
                m.uvTranslate = t->uvTranslate;
                m.uvRotate    = t->uvRotate;
                break;
            }
        return m;
    }

    const Stage&                               st_;
    double                                     t_;
    std::unordered_map<std::string, Material> cache_;
};

// --- Geometry ------------------------------------------------------------------------

// One material's triangles of one gprim, in the gprim's own space: 8 floats
// per corner like ModelPrimitive.
struct Part {
    std::string        material;      // prim path, or "" for none
    glm::vec4          color{0.8f, 0.8f, 0.8f, 1.0f};   // displayColor, when no material
    bool               hasColor = false;
    bool               doubleSided = false;
    std::vector<float> v;
};

struct Primvar {
    const Value* values  = nullptr;
    const Value* indices = nullptr;
    std::string  interp;
    bool ok() const { return values != nullptr; }
    // Which element a corner reads.
    long element(long face, long corner, long point) const {
        long i = interp == "constant" ? 0
               : interp == "uniform"  ? face
               : (interp == "vertex" || interp == "varying") ? point
               : corner;
        if (indices) i = static_cast<long>(indices->number(static_cast<std::size_t>(i), -1));
        return i;
    }
};

Primvar primvar(const Prim& p, const std::string& name, double t, const char* defaultInterp = "constant") {
    Primvar pv;
    const Property* a = p.prop(name);
    if (!a || !a->authored()) return pv;
    const Value& v = a->at(t);
    if (v.kind != Value::Kind::Number) return pv;
    pv.values = &v;
    pv.interp = a->interpolation.empty() ? defaultInterp : a->interpolation;
    if (const Property* ix = p.prop(name + ":indices"); ix && ix->authored()) {
        const Value& iv = ix->at(t);
        if (iv.kind == Value::Kind::Number) pv.indices = &iv;
    }
    return pv;
}

// The texture coordinates a material reads: the primvar it names, else st,
// else the first two-component primvar of a texture-coordinate type.
Primvar uvPrimvar(const Prim& p, const std::string& wanted, double t) {
    if (!wanted.empty()) {
        Primvar pv = primvar(p, "primvars:" + wanted, t);
        if (pv.ok()) return pv;
    }
    for (const char* n : {"primvars:st", "primvars:UVMap", "primvars:st0", "primvars:uv", "primvars:map1"}) {
        Primvar pv = primvar(p, n, t);
        if (pv.ok() && pv.values->width == 2) return pv;
    }
    for (const Property& a : p.properties)
        if (a.name.compare(0, 9, "primvars:") == 0 && a.name.find(":indices") == std::string::npos &&
            (a.typeName.compare(0, 9, "texCoord2") == 0 || a.typeName == "float2[]")) {
            Primvar pv = primvar(p, a.name, t);
            if (pv.ok() && pv.values->width == 2) return pv;
        }
    return {};
}

glm::vec2 uvTransform(const Material& m, glm::vec2 st) {
    if (m.uvXform) {
        st *= m.uvScale;
        const float r = glm::radians(m.uvRotate), c = std::cos(r), s = std::sin(r);
        st = glm::vec2(c * st.x - s * st.y, s * st.x + c * st.y) + m.uvTranslate;
    }
    return glm::vec2(st.x, 1.0f - st.y);   // USD's st starts bottom-left, our UVs top-left
}

// Ear clipping for an n-gon in its own plane; falls back to a fan.
std::vector<int> triangulate(const std::vector<glm::dvec3>& pts) {
    const int n = static_cast<int>(pts.size());
    std::vector<int> tris;
    if (n < 3) return tris;
    if (n <= 4) {
        for (int i = 1; i + 1 < n; ++i) tris.insert(tris.end(), {0, i, i + 1});
        return tris;
    }
    glm::dvec3 nrm(0.0);
    for (int i = 0; i < n; ++i) {
        const glm::dvec3& a = pts[static_cast<std::size_t>(i)];
        const glm::dvec3& b = pts[static_cast<std::size_t>((i + 1) % n)];
        nrm += glm::dvec3((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y));
    }
    const glm::dvec3 an = glm::abs(nrm);
    const int drop = an.x > an.y ? (an.x > an.z ? 0 : 2) : (an.y > an.z ? 1 : 2);
    const int ax = drop == 0 ? 1 : 0, ay = drop == 2 ? 1 : 2;
    const double sign = nrm[drop] >= 0.0 ? 1.0 : -1.0;
    std::vector<glm::dvec2> q(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        q[static_cast<std::size_t>(i)] = glm::dvec2(pts[static_cast<std::size_t>(i)][ax], pts[static_cast<std::size_t>(i)][ay]);
        if (drop == 1) q[static_cast<std::size_t>(i)].x = -q[static_cast<std::size_t>(i)].x;   // keep the projection's handedness
    }
    const auto cross = [](glm::dvec2 a, glm::dvec2 b, glm::dvec2 c) {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };
    std::vector<int> idx(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) idx[static_cast<std::size_t>(i)] = i;
    int guard = n * n;
    while (idx.size() > 3 && guard-- > 0) {
        bool clipped = false;
        const std::size_t m = idx.size();
        for (std::size_t i = 0; i < m; ++i) {
            const int a = idx[(i + m - 1) % m], b = idx[i], c = idx[(i + 1) % m];
            const glm::dvec2 A = q[static_cast<std::size_t>(a)], B = q[static_cast<std::size_t>(b)], C = q[static_cast<std::size_t>(c)];
            if (cross(A, B, C) * sign <= 0.0) continue;   // reflex
            bool inside = false;
            for (std::size_t k = 0; k < m && !inside; ++k) {
                const int o = idx[k];
                if (o == a || o == b || o == c) continue;
                const glm::dvec2 P = q[static_cast<std::size_t>(o)];
                const double d1 = cross(A, B, P) * sign, d2 = cross(B, C, P) * sign, d3 = cross(C, A, P) * sign;
                inside = d1 >= 0.0 && d2 >= 0.0 && d3 >= 0.0;
            }
            if (inside) continue;
            tris.insert(tris.end(), {a, b, c});
            idx.erase(idx.begin() + static_cast<std::ptrdiff_t>(i));
            clipped = true;
            break;
        }
        if (!clipped) break;
    }
    if (idx.size() == 3) {
        tris.insert(tris.end(), {idx[0], idx[1], idx[2]});
    } else if (idx.size() > 3) {   // degenerate or self-intersecting: fan the rest
        for (std::size_t i = 1; i + 1 < idx.size(); ++i) tris.insert(tris.end(), {idx[0], idx[i], idx[i + 1]});
    }
    return tris;
}

class Builder {
public:
    Builder(const Stage& st, double t, Shading& sh) : st_(st), t_(t), sh_(sh) {}

    std::vector<Part> gprim(int ix) {
        const Prim& p = st_.prims[static_cast<std::size_t>(ix)];
        if (p.typeName == "Mesh") return mesh(ix);
        return shape(ix);
    }

private:
    glm::vec4 displayColor(const Prim& p, bool& has) const {
        has = false;
        const Primvar c = primvar(p, "primvars:displayColor", t_);
        if (!c.ok() || c.values->num.empty()) return glm::vec4(0.8f, 0.8f, 0.8f, 1.0f);
        has = true;
        // One colour per prim: the first, or what the per-element ones average to.
        glm::dvec3 sum(0.0);
        const std::size_t n = c.values->count();
        for (std::size_t i = 0; i < n; ++i) sum += glm::dvec3(c.values->number(i * 3), c.values->number(i * 3 + 1), c.values->number(i * 3 + 2));
        const glm::dvec3 avg = sum / static_cast<double>(std::max<std::size_t>(n, 1));
        const Primvar o = primvar(p, "primvars:displayOpacity", t_);
        const float a = o.ok() ? static_cast<float>(o.values->number(0, 1.0)) : 1.0f;
        return glm::vec4(glm::vec3(avg), a);
    }

    std::vector<Part> mesh(int ix) {
        const Prim& p = st_.prims[static_cast<std::size_t>(ix)];
        std::vector<Part> parts;
        const Value* pts = valueOf(p, "points", t_);
        const Value* cnt = valueOf(p, "faceVertexCounts", t_);
        const Value* fvi = valueOf(p, "faceVertexIndices", t_);
        if (!pts || !cnt || !fvi || pts->num.size() < 9) return parts;
        const long nPts = static_cast<long>(pts->num.size() / 3);
        const long nFaces = static_cast<long>(cnt->num.size());
        const bool left = token(p, "orientation", t_) == "leftHanded";
        const bool flat = token(p, "subdivisionScheme", t_, "catmullClark") == "none";
        const bool doubleSided = number(p, "doubleSided", t_, 0.0) != 0.0;
        std::unordered_set<long> holes;
        if (const Value* h = valueOf(p, "holeIndices", t_))
            for (double d : h->num) holes.insert(static_cast<long>(d));

        // Which material each face wears: a GeomSubset's binding, else the mesh's.
        const std::string own = sh_.boundTo(ix);
        std::vector<int> faceSlot(static_cast<std::size_t>(nFaces), 0);
        std::vector<std::string> slots{own};
        std::vector<int> slotPrim{ix};
        for (int c : p.children) {
            const Prim& s = st_.prims[static_cast<std::size_t>(c)];
            if (s.typeName != "GeomSubset" || !s.active) continue;
            if (token(s, "elementType", t_, "face") != "face") continue;
            const std::string fam = token(s, "familyName", t_);
            if (!fam.empty() && fam != "materialBind") continue;
            const std::string mat = sh_.boundTo(c);
            if (mat == own) continue;
            const Value* ids = valueOf(s, "indices", t_);
            if (!ids) continue;
            const int slot = static_cast<int>(slots.size());
            slots.push_back(mat);
            slotPrim.push_back(c);
            for (double d : ids->num) {
                const long f = static_cast<long>(d);
                if (f >= 0 && f < nFaces) faceSlot[static_cast<std::size_t>(f)] = slot;
            }
        }

        const Primvar nrm = [&] {
            Primvar pv = primvar(p, "primvars:normals", t_, "vertex");
            if (!pv.ok()) pv = primvar(p, "normals", t_, "vertex");
            return pv;
        }();
        bool hasColor = false;
        const glm::vec4 dc = displayColor(p, hasColor);

        // Triangles as corners (face-vertex positions), wound counter-clockwise.
        std::vector<long> tri;      // corner indices, three per triangle
        std::vector<long> triFace;
        tri.reserve(static_cast<std::size_t>(fvi->num.size()) * 2);
        {
            long corner = 0;
            std::vector<glm::dvec3> poly;
            for (long f = 0; f < nFaces; ++f) {
                const long n = static_cast<long>(cnt->num[static_cast<std::size_t>(f)]);
                if (n < 0 || corner + n > static_cast<long>(fvi->num.size())) break;
                if (n >= 3 && !holes.count(f)) {
                    poly.clear();
                    bool okFace = true;
                    for (long k = 0; k < n; ++k) {
                        const long pi = static_cast<long>(fvi->num[static_cast<std::size_t>(corner + k)]);
                        if (pi < 0 || pi >= nPts) { okFace = false; break; }
                        poly.push_back(vec3(*pts, static_cast<std::size_t>(pi)));
                    }
                    if (okFace)
                        for (int k : triangulate(poly)) {
                            tri.push_back(corner + k);
                            if (tri.size() % 3 == 0) triFace.push_back(f);
                        }
                }
                corner += n;
            }
        }
        if (left)
            for (std::size_t i = 0; i + 2 < tri.size(); i += 3) std::swap(tri[i + 1], tri[i + 2]);
        const auto pointOf = [&](long corner) { return static_cast<long>(fvi->num[static_cast<std::size_t>(corner)]); };

        // Normals the file does not give: smooth by point, or flat by face for
        // meshes that say they are not subdivision surfaces.
        std::vector<glm::dvec3> smooth;
        std::vector<glm::dvec3> faceN;
        if (!nrm.ok()) {
            if (flat) faceN.assign(static_cast<std::size_t>(nFaces), glm::dvec3(0.0));
            else smooth.assign(static_cast<std::size_t>(nPts), glm::dvec3(0.0));
            for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
                const glm::dvec3 a = vec3(*pts, static_cast<std::size_t>(pointOf(tri[i])));
                const glm::dvec3 b = vec3(*pts, static_cast<std::size_t>(pointOf(tri[i + 1])));
                const glm::dvec3 c = vec3(*pts, static_cast<std::size_t>(pointOf(tri[i + 2])));
                const glm::dvec3 n = glm::cross(b - a, c - a);
                if (flat) faceN[static_cast<std::size_t>(triFace[i / 3])] += n;
                else
                    for (int k = 0; k < 3; ++k) smooth[static_cast<std::size_t>(pointOf(tri[i + static_cast<std::size_t>(k)]))] += n;
            }
        }

        parts.resize(slots.size());
        for (std::size_t s = 0; s < slots.size(); ++s) {
            parts[s].material    = slots[s];
            parts[s].doubleSided = doubleSided;
            parts[s].color       = dc;
            parts[s].hasColor    = hasColor;
        }
        std::vector<Primvar> uvOf(slots.size());
        std::vector<const Material*> matOf(slots.size(), nullptr);
        for (std::size_t s = 0; s < slots.size(); ++s) {
            if (!slots[s].empty()) matOf[s] = &sh_.material(slots[s]);
            uvOf[s] = uvPrimvar(p, matOf[s] ? matOf[s]->uv : std::string(), t_);
        }
        static const Material kNone;
        for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
            const long f = triFace[i / 3];
            const std::size_t s = static_cast<std::size_t>(faceSlot[static_cast<std::size_t>(f)]);
            Part& part = parts[s];
            const Primvar& uv = uvOf[s];
            const Material& mat = matOf[s] ? *matOf[s] : kNone;
            for (int k = 0; k < 3; ++k) {
                const long corner = tri[i + static_cast<std::size_t>(k)];
                const long pt = pointOf(corner);
                const glm::dvec3 pos = vec3(*pts, static_cast<std::size_t>(pt));
                glm::dvec3 n(0.0, 1.0, 0.0);
                if (nrm.ok()) {
                    const long e = nrm.element(f, corner, pt);
                    if (e >= 0 && static_cast<std::size_t>(e) * 3 + 2 < nrm.values->num.size()) n = vec3(*nrm.values, static_cast<std::size_t>(e));
                } else if (flat) {
                    n = faceN[static_cast<std::size_t>(f)];
                } else {
                    n = smooth[static_cast<std::size_t>(pt)];
                }
                const double len = glm::length(n);
                n = len > 1e-20 ? n / len : glm::dvec3(0.0, 1.0, 0.0);
                glm::vec2 st(0.0f);
                if (uv.ok()) {
                    const long e = uv.element(f, corner, pt);
                    if (e >= 0 && static_cast<std::size_t>(e) * 2 + 1 < uv.values->num.size())
                        st = glm::vec2(uv.values->num[static_cast<std::size_t>(e) * 2], uv.values->num[static_cast<std::size_t>(e) * 2 + 1]);
                }
                st = uvTransform(mat, st);
                part.v.insert(part.v.end(), {static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(pos.z),
                                             static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z), st.x, st.y});
            }
        }
        parts.erase(std::remove_if(parts.begin(), parts.end(), [](const Part& x) { return x.v.empty(); }), parts.end());
        return parts;
    }

    // --- the primitive shapes ----------------------------------------------------------
    struct Shape {
        std::vector<glm::dvec3> pos, nrm;
        std::vector<glm::dvec2> uv;
        void tri(int a, int b, int c) { idx.insert(idx.end(), {a, b, c}); }
        int add(glm::dvec3 p, glm::dvec3 n, glm::dvec2 t) {
            pos.push_back(p);
            nrm.push_back(n);
            uv.push_back(t);
            return static_cast<int>(pos.size()) - 1;
        }
        std::vector<int> idx;
    };

    // A surface of revolution about Y: rings of (radius, height, normal slope).
    static void lathe(Shape& s, const std::vector<glm::dvec3>& profile, int seg) {
        // profile: (r, y, ny) with the normal's radial part sqrt(1 - ny^2) outward
        const int base = static_cast<int>(s.pos.size());
        const int rings = static_cast<int>(profile.size());
        for (int r = 0; r < rings; ++r)
            for (int i = 0; i <= seg; ++i) {
                const double a = 2.0 * kPi * i / seg;
                const double c = std::cos(a), sn = std::sin(a);
                const glm::dvec3 pr = profile[static_cast<std::size_t>(r)];
                const double nr = std::sqrt(std::max(0.0, 1.0 - pr.z * pr.z));
                s.add({pr.x * c, pr.y, -pr.x * sn}, {nr * c, pr.z, -nr * sn},
                      {static_cast<double>(i) / seg, static_cast<double>(r) / std::max(1, rings - 1)});
            }
        for (int r = 0; r + 1 < rings; ++r)
            for (int i = 0; i < seg; ++i) {
                const int a = base + r * (seg + 1) + i, b = a + 1, c = a + seg + 1, d = c + 1;
                s.tri(a, b, d);
                s.tri(a, d, c);
            }
    }
    static void disc(Shape& s, double y, double r, bool up, int seg) {
        const glm::dvec3 n(0.0, up ? 1.0 : -1.0, 0.0);
        const int c = s.add({0.0, y, 0.0}, n, {0.5, 0.5});
        for (int i = 0; i < seg; ++i) {
            const double a0 = 2.0 * kPi * i / seg, a1 = 2.0 * kPi * (i + 1) / seg;
            const int p0 = s.add({r * std::cos(a0), y, -r * std::sin(a0)}, n, {0.5 + 0.5 * std::cos(a0), 0.5 + 0.5 * std::sin(a0)});
            const int p1 = s.add({r * std::cos(a1), y, -r * std::sin(a1)}, n, {0.5 + 0.5 * std::cos(a1), 0.5 + 0.5 * std::sin(a1)});
            if (up) s.tri(c, p0, p1);
            else s.tri(c, p1, p0);
        }
    }

    std::vector<Part> shape(int ix) {
        const Prim& p = st_.prims[static_cast<std::size_t>(ix)];
        const std::string& type = p.typeName;
        Shape s;
        constexpr int kSeg = 48;
        bool doubleSided = number(p, "doubleSided", t_, 0.0) != 0.0;
        const std::string axis = token(p, "axis", t_, "Z");
        if (type == "Cube") {
            const double h = number(p, "size", t_, 2.0) * 0.5;
            for (int f = 0; f < 6; ++f) {
                const int ax = f / 2;
                const double sg = (f % 2) ? -1.0 : 1.0;
                glm::dvec3 n(0.0), u(0.0), v(0.0);
                n[ax] = sg;
                u[(ax + 1) % 3] = 1.0;
                v[(ax + 2) % 3] = 1.0;
                if (sg < 0) std::swap(u, v);
                const int a = s.add(h * (n - u - v), n, {0, 0}), b = s.add(h * (n + u - v), n, {1, 0});
                const int c = s.add(h * (n + u + v), n, {1, 1}), d = s.add(h * (n - u + v), n, {0, 1});
                s.tri(a, b, c);
                s.tri(a, c, d);
            }
        } else if (type == "Sphere") {
            const double r = number(p, "radius", t_, 1.0);
            std::vector<glm::dvec3> prof;
            for (int i = 0; i <= kSeg / 2; ++i) {
                const double th = kPi * i / (kSeg / 2) - kPi / 2;
                prof.push_back({r * std::cos(th), r * std::sin(th), std::sin(th)});
            }
            lathe(s, prof, kSeg);
        } else if (type == "Cylinder" || type == "Cylinder_1" || type == "Cone") {
            const double h = number(p, "height", t_, 2.0) * 0.5;
            double rb = number(p, "radius", t_, 1.0), rt = type == "Cone" ? 0.0 : rb;
            if (type == "Cylinder_1") {
                rb = number(p, "radiusBottom", t_, rb);
                rt = number(p, "radiusTop", t_, rt);
            }
            const double slope = std::atan2(rb - rt, 2.0 * h);
            lathe(s, {{rb, -h, std::sin(slope)}, {rt, h, std::sin(slope)}}, kSeg);
            disc(s, -h, rb, false, kSeg);
            if (rt > 0.0) disc(s, h, rt, true, kSeg);
        } else if (type == "Capsule" || type == "Capsule_1") {
            const double h = number(p, "height", t_, 1.0) * 0.5;
            const double r = number(p, "radius", t_, 0.5);
            std::vector<glm::dvec3> prof;
            for (int i = 0; i <= kSeg / 4; ++i) {
                const double th = kPi / 2 * i / (kSeg / 4) - kPi / 2;
                prof.push_back({r * std::cos(th), -h + r * std::sin(th), std::sin(th)});
            }
            for (int i = 0; i <= kSeg / 4; ++i) {
                const double th = kPi / 2 * i / (kSeg / 4);
                prof.push_back({r * std::cos(th), h + r * std::sin(th), std::sin(th)});
            }
            lathe(s, prof, kSeg);
        } else if (type == "Plane") {
            const double w = number(p, "width", t_, 2.0) * 0.5, l = number(p, "length", t_, 2.0) * 0.5;
            doubleSided = number(p, "doubleSided", t_, 1.0) != 0.0;
            // Built with its normal along Y; for axis Z the width runs along X and the
            // length along Y.
            const glm::dvec3 n(0.0, 1.0, 0.0);
            const int a = s.add({-w, 0, l}, n, {0, 0}), b = s.add({w, 0, l}, n, {1, 0});
            const int c = s.add({w, 0, -l}, n, {1, 1}), d = s.add({-w, 0, -l}, n, {0, 1});
            s.tri(a, b, c);
            s.tri(a, c, d);
        } else {
            return {};
        }
        // The shapes are built about Y; USD's axis says which way they point.
        glm::dmat4 toAxis(1.0);
        if (type != "Cube" && type != "Sphere") {
            if (axis == "Z") toAxis = glm::rotate(glm::dmat4(1.0), kPi / 2, glm::dvec3(1, 0, 0));
            else if (axis == "X") toAxis = glm::rotate(glm::dmat4(1.0), -kPi / 2, glm::dvec3(0, 0, 1));
        }
        Part part;
        part.material = sh_.boundTo(ix);
        part.doubleSided = doubleSided;
        part.color = displayColor(p, part.hasColor);
        static const Material kNone;
        const Material& mat = part.material.empty() ? kNone : sh_.material(part.material);
        for (int i : s.idx) {
            const glm::dvec3 q = glm::dvec3(toAxis * glm::dvec4(s.pos[static_cast<std::size_t>(i)], 1.0));
            const glm::dvec3 n = glm::dvec3(toAxis * glm::dvec4(s.nrm[static_cast<std::size_t>(i)], 0.0));
            const glm::vec2 st = uvTransform(mat, glm::vec2(s.uv[static_cast<std::size_t>(i)]));
            part.v.insert(part.v.end(), {static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z),
                                         static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z), st.x, st.y});
        }
        return {std::move(part)};
    }

    const Stage& st_;
    double       t_;
    Shading&     sh_;
};

// --- Traversal -------------------------------------------------------------------------

struct Piece {
    int         prim = 0;
    glm::dmat4  world{1.0};
    std::string name;
    bool        instanced = false;   // spread by a point instancer
};

bool isGprim(const std::string& t) {
    return t == "Mesh" || t == "Cube" || t == "Sphere" || t == "Cylinder" || t == "Cylinder_1" ||
           t == "Cone" || t == "Capsule" || t == "Capsule_1" || t == "Plane";
}

class Walker {
public:
    Walker(const Stage& st, double t) : st_(st), t_(t) {
        // A proxy stands in for a render-purpose prim; drawn only where nothing is.
        for (const Prim& p : st.prims)
            if (token(p, "purpose", t_) == "render") { hasRender_ = true; break; }
    }

    void walk(int ix, const glm::dmat4& parent, const std::string& parentPurpose, int depth,
              std::vector<Piece>& out, StageReport* rep) {
        if (depth > 256 || out.size() > 2'000'000) return;
        const Prim& p = st_.prims[static_cast<std::size_t>(ix)];
        if (ix != 0) {
            if (!p.active || !p.defined()) return;
            if (token(p, "visibility", t_) == "invisible") return;
        }
        std::string purpose = token(p, "purpose", t_, "default");
        if (purpose == "default") purpose = parentPurpose;
        if (purpose == "guide") return;
        if (purpose == "proxy" && hasRender_) return;
        bool reset = false;
        const glm::dmat4 local = localTransform(p, t_, reset);
        const glm::dmat4 world = (reset ? glm::dmat4(1.0) : parent) * local;
        if (rep) ++rep->prims;
        if (isGprim(p.typeName)) {
            // A mesh called "Mesh" under its object's Xform (how exporters write
            // it, this one too) is known by the object's name.
            std::string name = p.name;
            if ((name == "Mesh" || name.compare(0, 5, "Mesh_") == 0) && p.parent > 0)
                name = st_.prims[static_cast<std::size_t>(p.parent)].name;
            out.push_back({ix, world, name});
            if (rep) (p.typeName == "Mesh" ? rep->meshes : rep->shapes)++;
        }
        if (p.typeName == "PointInstancer") {
            instances(p, world, purpose, depth, out, rep);
            return;     // the prototypes are drawn through the instances only
        }
        for (int c : p.children) walk(c, world, purpose, depth + 1, out, rep);
    }

private:
    void instances(const Prim& p, const glm::dmat4& world, const std::string& purpose, int depth,
                   std::vector<Piece>& out, StageReport* rep) {
        const Property* protos = p.prop("prototypes");
        const Value* idx = valueOf(p, "protoIndices", t_);
        if (!protos || protos->targets.empty() || !idx) return;
        const Value* pos = valueOf(p, "positions", t_);
        const Value* ori = valueOf(p, "orientations", t_);
        if (!ori) ori = valueOf(p, "orientationsf", t_);
        const Value* scl = valueOf(p, "scales", t_);
        std::unordered_set<long> hidden;
        if (const Value* inv = valueOf(p, "invisibleIds", t_)) {
            const Value* ids = valueOf(p, "ids", t_);
            for (double d : inv->num) {
                long k = static_cast<long>(d);
                if (ids)   // ids name the instances; find which one
                    for (std::size_t i = 0; i < ids->num.size(); ++i)
                        if (static_cast<long>(ids->num[i]) == k) { k = static_cast<long>(i); break; }
                hidden.insert(k);
            }
        }
        std::vector<int> protoIx;
        for (const std::string& t : protos->targets) {
            const auto it = st_.byPath.find(t);
            protoIx.push_back(it == st_.byPath.end() ? -1 : it->second);
        }
        const std::size_t n = idx->num.size();
        for (std::size_t i = 0; i < n; ++i) {
            if (hidden.count(static_cast<long>(i))) continue;
            const long pi = static_cast<long>(idx->num[i]);
            if (pi < 0 || static_cast<std::size_t>(pi) >= protoIx.size() || protoIx[static_cast<std::size_t>(pi)] < 0) continue;
            glm::dmat4 m(1.0);
            if (pos && pos->num.size() >= (i + 1) * 3) m = glm::translate(m, vec3(*pos, i));
            if (ori && ori->num.size() >= (i + 1) * 4) m = m * glm::mat4_cast(quatOf(*ori, i));
            if (scl && scl->num.size() >= (i + 1) * 3) m = glm::scale(m, vec3(*scl, i));
            const std::size_t before = out.size();
            walk(protoIx[static_cast<std::size_t>(pi)], world * m, purpose, depth + 1, out, nullptr);
            for (std::size_t k = before; k < out.size(); ++k) {
                out[k].name = p.name + "_" + std::to_string(i) + "_" + out[k].name;
                out[k].instanced = true;
            }
            if (rep) ++rep->instances;
        }
    }

    const Stage& st_;
    double       t_;
    bool         hasRender_ = false;
};

// The stage's axes and units turned into Fitzel's: Y up, metres.
glm::dmat4 stageToFitzel(const Stage& st) {
    glm::dmat4 m = glm::scale(glm::dmat4(1.0), glm::dvec3(st.metersPerUnit > 0.0 ? st.metersPerUnit : 0.01));
    if (st.upAxis == "Z") m = glm::rotate(glm::dmat4(1.0), -kPi / 2, glm::dvec3(1, 0, 0)) * m;
    return m;
}

// --- Materials into ModelPrimitive -----------------------------------------------------

struct Images {
    std::unordered_map<std::string, Image> byId;

    void decodeAll(Stage& st, const std::vector<std::string>& ids) {
        std::vector<std::string> todo;
        for (const std::string& id : ids)
            if (!id.empty() && !byId.count(id)) {
                byId[id] = Image{};
                todo.push_back(id);
            }
        std::vector<std::vector<std::uint8_t>> bytes(todo.size());
        for (std::size_t i = 0; i < todo.size(); ++i) bytes[i] = st.resolver.read(todo[i]);   // the resolver is not thread-safe
        std::vector<Image> out(todo.size());
        std::atomic<std::size_t> next{0};
        const unsigned workers = std::max(1u, std::min<unsigned>(8u, std::thread::hardware_concurrency()));
        const auto job = [&] {
            for (std::size_t i; (i = next++) < todo.size();) out[i] = decodeImage(bytes[i], todo[i]);
        };
        if (todo.size() > 1 && workers > 1) {
            std::vector<std::thread> pool;
            for (unsigned w = 0; w < std::min<std::size_t>(workers, todo.size()); ++w) pool.emplace_back(job);
            for (std::thread& t : pool) t.join();
        } else {
            job();
        }
        for (std::size_t i = 0; i < todo.size(); ++i) {
            if (!out[i].ok()) std::fprintf(stderr, "[Fitzel] USD texture not read: %s\n", todo[i].c_str());
            byId[todo[i]] = std::move(out[i]);
        }
    }
    const Image* get(const TexRef& t) const {
        if (!t.valid()) return nullptr;
        const auto it = byId.find(t.file);
        return it == byId.end() || !it->second.ok() ? nullptr : &it->second;
    }
};

std::uint8_t sampleChannel(const Image& img, int x, int y, int w, int h, int ch) {
    const int sx = static_cast<int>(static_cast<long long>(x) * img.w / w);
    const int sy = static_cast<int>(static_cast<long long>(y) * img.h / h);
    return img.px[(static_cast<std::size_t>(sy) * img.w + sx) * 4 + static_cast<std::size_t>(ch < 0 ? 0 : ch)];
}

std::uint8_t toSrgb8(float lin) {
    const float c = std::clamp(lin, 0.0f, 1.0f);
    const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(s * 255.0f + 0.5f);
}

// The material part of a ModelPrimitive (everything but the vertices).
ModelPrimitive materialTemplate(const Material& m, const Images& images) {
    ModelPrimitive mp;
    mp.materialName = m.name;
    mp.hasPbr       = true;
    const Image* base = images.get(m.baseTex);
    const Image* opac = images.get(m.opacityTex);
    for (int c = 0; c < 3; ++c) mp.baseColor[c] = base ? m.baseTex.scale[c] : m.base[c];
    mp.baseColor[3] = opac ? 1.0f : m.opacity;
    const bool sameAlpha = base && opac && m.opacityTex.file == m.baseTex.file && m.opacityTex.channel == 3;
    if (base && (!opac || sameAlpha)) {
        if (m.baseTex.channel >= 0 && m.baseTex.channel < 3) {     // a grey map in one channel
            std::vector<std::uint8_t> px(base->px.size());
            for (std::size_t i = 0; i < px.size(); i += 4) {
                px[i] = px[i + 1] = px[i + 2] = base->px[i + static_cast<std::size_t>(m.baseTex.channel)];
                px[i + 3] = base->px[i + 3];
            }
            mp.texPixels = SharedPixels(std::move(px));
        } else {
            mp.texPixels = base->px;
        }
        mp.texWidth  = base->w;
        mp.texHeight = base->h;
    } else if (opac) {
        // The opacity is a map of its own: folded into the colour map's alpha,
        // a colour map made from the flat colour where there is none.
        const int w = base ? base->w : opac->w, h = base ? base->h : opac->h;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
        const std::uint8_t r = toSrgb8(m.base.r), g = toSrgb8(m.base.g), b = toSrgb8(m.base.b);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                std::uint8_t* o = &px[(static_cast<std::size_t>(y) * w + x) * 4];
                if (base) {
                    const std::uint8_t* s = base->px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
                    o[0] = s[0]; o[1] = s[1]; o[2] = s[2];
                } else {
                    o[0] = r; o[1] = g; o[2] = b;
                }
                o[3] = sampleChannel(*opac, x, y, w, h, m.opacityTex.channel < 0 ? 0 : m.opacityTex.channel);
            }
        mp.texPixels = SharedPixels(std::move(px));
        mp.texWidth  = w;
        mp.texHeight = h;
        if (!base) mp.baseColor[0] = mp.baseColor[1] = mp.baseColor[2] = 1.0f;
    }
    mp.alphaCutout = !mp.texPixels.empty() && (opac || m.threshold > 0.0f);
    // UsdPreviewSurface's "transparent" opacity keeps the surface reflecting at
    // any opacity: mostly see-through is glass, which is also how Blender
    // writes a Principled BSDF's transmission (opacity = 1 - transmission).
    // "presence" is coverage, a cut-out with a soft edge; a map is coverage too.
    const bool clear = !opac && m.threshold <= 0.0f && m.opacity <= 0.5f && m.opacityMode != "presence";
    if (m.transmissive || clear) {
        mp.glass = true;
        mp.ior   = m.ior > 1.0f ? m.ior : 1.5f;
    }
    // An exporter that saw no transparency in the shader graph writes a leaf
    // atlas as opaque (Blender does): the pixels get a vote, as for glTF.
    if (!mp.alphaCutout && base && textureAlphaCutsHoles(mp.texPixels)) mp.alphaCutout = true;

    if (const Image* n = images.get(m.normalTex)) {
        mp.normalPixels = n->px;
        mp.normalWidth  = n->w;
        mp.normalHeight = n->h;
    }
    if (const Image* e = images.get(m.emisTex)) {
        mp.emissionPixels = e->px;
        mp.emissionWidth  = e->w;
        mp.emissionHeight = e->h;
        for (int c = 0; c < 3; ++c) mp.emissive[c] = m.emisTex.scale[c];
    } else {
        for (int c = 0; c < 3; ++c) mp.emissive[c] = m.emissive[c];
    }

    const Image* occ   = images.get(m.occTex);
    const Image* rough = images.get(m.roughTex);
    const Image* metal = images.get(m.metalTex);
    mp.roughness = rough ? m.roughTex.scale[std::max(0, m.roughTex.channel)] : m.roughness;
    mp.metallic  = metal ? m.metalTex.scale[std::max(0, m.metalTex.channel)] : m.metallic;
    if (occ || rough || metal) {
        int w = 0, h = 0;
        for (const Image* i : {occ, rough, metal})
            if (i && i->w * i->h > w * h) { w = i->w; h = i->h; }
        std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4, 255);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                std::uint8_t* o = &px[(static_cast<std::size_t>(y) * w + x) * 4];
                if (occ)   o[0] = sampleChannel(*occ, x, y, w, h, m.occTex.channel < 0 ? 0 : m.occTex.channel);
                if (rough) o[1] = sampleChannel(*rough, x, y, w, h, m.roughTex.channel < 0 ? 1 : m.roughTex.channel);
                if (metal) o[2] = sampleChannel(*metal, x, y, w, h, m.metalTex.channel < 0 ? 2 : m.metalTex.channel);
            }
        mp.ormPixels = SharedPixels(std::move(px));
        mp.ormWidth  = w;
        mp.ormHeight = h;
    }
    return mp;
}

// --- Putting it together -----------------------------------------------------------------

struct Loaded {
    std::vector<Piece>                               pieces;
    std::unordered_map<int, std::vector<Part>>       geom;       // by gprim
    std::unordered_map<std::string, ModelPrimitive>  templates;  // by material path
    glm::dmat4                                       toFitzel{1.0};
};

bool load(const std::string& path, Loaded& out, StageReport* rep) {
    Stage st;
    std::string err;
    if (!openStage(path, st, err)) {
        std::fprintf(stderr, "[Fitzel] failed to open USD '%s': %s\n", path.c_str(), err.c_str());
        if (rep) rep->error = err;
        return false;
    }
    const double t = st.startTime;
    out.toFitzel = stageToFitzel(st);
    Walker walker(st, t);
    walker.walk(0, glm::dmat4(1.0), "default", 0, out.pieces, rep);

    Shading shading(st, t);
    Builder build(st, t, shading);
    std::unordered_set<std::string> mats;
    for (const Piece& p : out.pieces) {
        if (out.geom.count(p.prim)) continue;
        std::vector<Part>& parts = out.geom[p.prim] = build.gprim(p.prim);
        for (const Part& part : parts)
            if (!part.material.empty()) mats.insert(part.material);
    }
    std::vector<std::string> files;
    // A material whose shader this reader does not know is no material: its
    // parts fall back to their display colour.
    for (auto it = mats.begin(); it != mats.end();)
        it = shading.material(*it).found ? std::next(it) : mats.erase(it);
    for (const std::string& m : mats) {
        const Material& mat = shading.material(m);
        for (const TexRef* t : {&mat.baseTex, &mat.opacityTex, &mat.normalTex, &mat.emisTex, &mat.roughTex,
                                &mat.metalTex, &mat.occTex})
            if (t->valid()) files.push_back(t->file);
    }
    Images images;
    images.decodeAll(st, files);
    for (const std::string& m : mats) out.templates.emplace(m, materialTemplate(shading.material(m), images));

    if (rep) {
        rep->ok = true;
        rep->upAxis = st.upAxis;
        rep->metersPerUnit = st.metersPerUnit;
        rep->materials = static_cast<int>(mats.size());
        for (const auto& [id, img] : images.byId) rep->textures += img.ok() ? 1 : 0;
        for (const Piece& p : out.pieces)
            for (const Part& part : out.geom[p.prim]) {
                rep->triangles += part.v.size() / 24;
                if (p.instanced || st.prims[static_cast<std::size_t>(p.prim)].typeName != "Mesh") continue;
                rep->meshTriangles += part.v.size() / 24;
                const glm::dmat4 m = out.toFitzel * p.world;
                for (std::size_t i = 0; i + 7 < part.v.size(); i += 8) {
                    const glm::dvec3 w = glm::dvec3(m * glm::dvec4(part.v[i], part.v[i + 1], part.v[i + 2], 1.0));
                    rep->meshLo = glm::min(rep->meshLo, w);
                    rep->meshHi = glm::max(rep->meshHi, w);
                }
            }
        rep->warnings = st.warnings;
        if (!st.metersAuthored)
            rep->warnings.push_back("no metersPerUnit: centimetres, as USD says");
    }
    for (const std::string& w : st.warnings) std::fprintf(stderr, "[Fitzel] USD %s: %s\n", path.c_str(), w.c_str());
    return true;
}

// One piece's parts placed in Fitzel's space, appended to `prims` (merged into
// the primitive of the same material when `merge`).
void place(const Loaded& L, const Piece& piece, std::vector<ModelPrimitive>& prims,
           std::unordered_map<std::string, std::size_t>* merge) {
    const auto git = L.geom.find(piece.prim);
    if (git == L.geom.end()) return;
    const glm::dmat4 m = L.toFitzel * piece.world;
    const glm::dmat3 nm = glm::inverseTranspose(glm::dmat3(m));
    const bool mirrored = glm::determinant(glm::dmat3(m)) < 0.0;
    for (const Part& part : git->second) {
        std::string key = part.material.empty()
                              ? "#" + std::to_string(part.color.r) + "," + std::to_string(part.color.g) + "," +
                                    std::to_string(part.color.b) + "," + std::to_string(part.color.a)
                              : part.material;
        key += part.doubleSided ? "|2" : "|1";
        ModelPrimitive* mp = nullptr;
        if (merge) {
            const auto it = merge->find(key);
            if (it != merge->end()) mp = &prims[it->second];
        }
        if (!mp) {
            const auto t = L.templates.find(part.material);
            prims.push_back(t != L.templates.end() ? t->second : ModelPrimitive{});
            mp = &prims.back();
            if (t == L.templates.end()) {
                for (int c = 0; c < 4; ++c) mp->baseColor[c] = part.color[c];
                mp->hasPbr = true;
            }
            mp->doubleSided = part.doubleSided;
            if (merge) (*merge)[key] = prims.size() - 1;
        }
        const std::size_t first = mp->vertices.size();
        mp->vertices.resize(first + part.v.size());
        for (std::size_t i = 0; i + 7 < part.v.size(); i += 8) {
            const glm::dvec3 p = glm::dvec3(m * glm::dvec4(part.v[i], part.v[i + 1], part.v[i + 2], 1.0));
            glm::dvec3 n = nm * glm::dvec3(part.v[i + 3], part.v[i + 4], part.v[i + 5]);
            const double len = glm::length(n);
            n = len > 1e-20 ? n / len : glm::dvec3(0.0, 1.0, 0.0);
            float* o = &mp->vertices[first + i];
            o[0] = static_cast<float>(p.x); o[1] = static_cast<float>(p.y); o[2] = static_cast<float>(p.z);
            o[3] = static_cast<float>(n.x); o[4] = static_cast<float>(n.y); o[5] = static_cast<float>(n.z);
            o[6] = part.v[i + 6];           o[7] = part.v[i + 7];
        }
        if (mirrored)   // a mirroring transform turns the winding round
            for (std::size_t i = first; i + 23 < mp->vertices.size(); i += 24)
                std::swap_ranges(mp->vertices.begin() + static_cast<std::ptrdiff_t>(i + 8),
                                 mp->vertices.begin() + static_cast<std::ptrdiff_t>(i + 16),
                                 mp->vertices.begin() + static_cast<std::ptrdiff_t>(i + 16));
    }
}

void bounds(ModelData& md) {
    float lo = 1e30f, hi = -1e30f;
    for (const ModelPrimitive& p : md.primitives)
        for (std::size_t i = 1; i < p.vertices.size(); i += 8) {
            lo = std::min(lo, p.vertices[i]);
            hi = std::max(hi, p.vertices[i]);
        }
    if (lo <= hi) {
        md.minY = lo;
        md.maxY = hi;
    }
}

} // namespace

StageReport inspect(const std::string& path) {
    StageReport rep;
    Loaded L;
    load(path, L, &rep);
    return rep;
}

} // namespace usd

ModelData loadUsd(const std::string& path) {
    ModelData md;
    usd::Loaded L;
    if (!usd::load(path, L, nullptr)) return md;
    std::unordered_map<std::string, std::size_t> merge;
    for (const usd::Piece& p : L.pieces) usd::place(L, p, md.primitives, &merge);
    md.primitives.erase(std::remove_if(md.primitives.begin(), md.primitives.end(),
                                       [](const ModelPrimitive& p) { return p.vertices.empty(); }),
                        md.primitives.end());
    usd::bounds(md);
    return md;
}

std::vector<ModelNode> loadUsdNodes(const std::string& path) {
    std::vector<ModelNode> out;
    usd::Loaded L;
    if (!usd::load(path, L, nullptr)) return out;
    for (const usd::Piece& p : L.pieces) {
        ModelNode mn;
        mn.name = p.name;
        std::unordered_map<std::string, std::size_t> merge;
        usd::place(L, p, mn.data.primitives, &merge);
        glm::vec3 lo(1e30f), hi(-1e30f);
        for (const ModelPrimitive& mp : mn.data.primitives)
            for (std::size_t i = 0; i + 7 < mp.vertices.size(); i += 8) {
                const glm::vec3 v(mp.vertices[i], mp.vertices[i + 1], mp.vertices[i + 2]);
                lo = glm::min(lo, v);
                hi = glm::max(hi, v);
            }
        if (lo.x > hi.x) continue;
        const glm::vec3 c = 0.5f * (lo + hi);
        for (ModelPrimitive& mp : mn.data.primitives)
            for (std::size_t i = 0; i + 7 < mp.vertices.size(); i += 8) {
                mp.vertices[i] -= c.x;
                mp.vertices[i + 1] -= c.y;
                mp.vertices[i + 2] -= c.z;
            }
        mn.data.minY = lo.y - c.y;
        mn.data.maxY = hi.y - c.y;
        mn.center = c;
        out.push_back(std::move(mn));
    }
    return out;
}

} // namespace fitzel
