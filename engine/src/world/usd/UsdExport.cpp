// An ExportScene as a USD layer, and the layer as a file (Usd.hpp).
//
// The layout is the one AR viewers and the DCCs expect: everything under one
// root Xform (the defaultPrim, kind component), an Xform per object carrying
// its transform, a Mesh below it (a GeomSubset per material when it has
// several), and the materials in a Looks scope -- UsdPreviewSurface, the maps
// read through UsdUVTexture from the "st" primvar.
#include <fitzel/world/Usd.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace fitzel::usd {

Format formatOf(const std::string& path) {
    std::string e = std::filesystem::path(path).extension().string();
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (e == ".usda") return Format::Usda;
    if (e == ".usdz") return Format::Usdz;
    return Format::Usdc;
}

std::string primName(const std::string& wanted) {
    std::string n;
    for (char c : wanted) {
        const unsigned char u = static_cast<unsigned char>(c);
        n.push_back(std::isalnum(u) || c == '_' ? c : '_');
    }
    // Runs of '_' from spaces and punctuation, folded.
    std::string out;
    for (char c : n)
        if (!(c == '_' && !out.empty() && out.back() == '_')) out.push_back(c);
    while (out.size() > 1 && out.back() == '_') out.pop_back();
    if (out.empty() || out == "_") out = "Object";
    if (std::isdigit(static_cast<unsigned char>(out[0]))) out = "_" + out;
    return out;
}

namespace {

// Names unique among one prim's children.
struct Names {
    std::unordered_set<std::string> taken;
    std::string take(const std::string& wanted) {
        const std::string base = primName(wanted);
        std::string n = base;
        for (int i = 2; !taken.insert(n).second; ++i) n = base + "_" + std::to_string(i);
        return n;
    }
};

Value color3(glm::vec3 c) { return Value::numbers({c.r, c.g, c.b}, 3, "color3f", false); }

void addChild(Layer& L, const std::string& parent, const std::string& name) {
    Value& v = L.specs[parent].set("primChildren");
    if (v.empty()) v = Value::tokenVector({});
    v.str.push_back(name);
}

Spec& prim(Layer& L, const std::string& parent, const std::string& name, const std::string& type) {
    addChild(L, parent, name);
    Spec& s = L.make(childPath(parent, name), SpecType::Prim);
    s.set("specifier") = Value::enumerant("def", "specifier");
    s.set("typeName")  = Value::string(type, "token");
    return s;
}

void attr(Layer& L, const std::string& primPath, const std::string& name, const std::string& type, Value v,
          bool uniform = false) {
    Value& props = L.specs[primPath].set("properties");
    if (props.empty()) props = Value::tokenVector({});
    props.str.push_back(name);
    Spec& s = L.make(propertyPath(primPath, name), SpecType::Attribute);
    s.set("typeName") = Value::string(type, "token");
    if (uniform) s.set("variability") = Value::enumerant("uniform", "variability");
    if (!v.empty()) {
        v.type = type;
        s.set("default") = std::move(v);
    }
}

void connect(Layer& L, const std::string& primPath, const std::string& name, const std::string& type,
             const std::string& target) {
    attr(L, primPath, name, type, Value{});
    ListOp<std::string> op;
    op.isExplicit = true;
    op.explicitItems = {target};
    L.specs[propertyPath(primPath, name)].set("connectionPaths") = Value::pathOp(op);
}

void rel(Layer& L, const std::string& primPath, const std::string& name, const std::string& target) {
    Value& props = L.specs[primPath].set("properties");
    if (props.empty()) props = Value::tokenVector({});
    props.str.push_back(name);
    Spec& s = L.make(propertyPath(primPath, name), SpecType::Relationship);
    ListOp<std::string> op;
    op.isExplicit = true;
    op.explicitItems = {target};
    s.set("targetPaths") = Value::pathOp(op);
}

void apiSchema(Layer& L, const std::string& primPath, const std::string& schema) {
    Value& v = L.specs[primPath].set("apiSchemas");
    if (v.empty()) v = Value::tokenOp({});
    v.more->op.prepended.push_back(schema);
}

// One material: Material, its surface, a reader for st, a texture per map.
std::string material(Layer& L, const std::string& looks, const ExportMaterial& m, Names& names,
                     const ExportScene& s, const std::string& texDir) {
    const std::string name = names.take(m.name.empty() ? "Material" : m.name);
    prim(L, looks, name, "Material");
    const std::string mp = childPath(looks, name);
    const std::string surf = childPath(mp, "PreviewSurface");
    connect(L, mp, "outputs:surface", "token", propertyPath(surf, "outputs:surface"));
    prim(L, mp, "PreviewSurface", "Shader");
    attr(L, surf, "info:id", "token", Value::string("UsdPreviewSurface", "token"), true);

    bool reader = false;
    const std::string stReader = childPath(mp, "stReader");
    const auto texture = [&](const std::string& texName, int image, bool color, bool normal) {
        const std::string tp = childPath(mp, texName);
        if (!reader) {
            prim(L, mp, "stReader", "Shader");
            attr(L, stReader, "info:id", "token", Value::string("UsdPrimvarReader_float2", "token"), true);
            attr(L, stReader, "inputs:varname", "string", Value::string("st"));
            attr(L, stReader, "outputs:result", "float2", Value{});
            reader = true;
        }
        if (L.spec(tp)) return tp;
        prim(L, mp, texName, "Shader");
        attr(L, tp, "info:id", "token", Value::string("UsdUVTexture", "token"), true);
        attr(L, tp, "inputs:file", "asset", Value::string(texDir + s.images[static_cast<std::size_t>(image)].name, "asset"));
        connect(L, tp, "inputs:st", "float2", propertyPath(stReader, "outputs:result"));
        attr(L, tp, "inputs:sourceColorSpace", "token", Value::string(color ? "sRGB" : "raw", "token"));
        attr(L, tp, "inputs:wrapS", "token", Value::string("repeat", "token"));
        attr(L, tp, "inputs:wrapT", "token", Value::string("repeat", "token"));
        if (normal) {
            attr(L, tp, "inputs:scale", "float4", Value::numbers({2, 2, 2, 1}, 4, "float4", false));
            attr(L, tp, "inputs:bias", "float4", Value::numbers({-1, -1, -1, 0}, 4, "float4", false));
        }
        attr(L, tp, "outputs:rgb", "float3", Value{});
        attr(L, tp, "outputs:r", "float", Value{});
        attr(L, tp, "outputs:g", "float", Value{});
        attr(L, tp, "outputs:b", "float", Value{});
        attr(L, tp, "outputs:a", "float", Value{});
        return tp;
    };
    const auto valid = [&](int i) { return i >= 0 && static_cast<std::size_t>(i) < s.images.size(); };

    if (valid(m.diffuseMap)) {
        const std::string t = texture("DiffuseTexture", m.diffuseMap, true, false);
        connect(L, surf, "inputs:diffuseColor", "color3f", propertyPath(t, "outputs:rgb"));
        if (m.diffuse != glm::vec3(1.0f))
            attr(L, t, "inputs:scale", "float4", Value::numbers({m.diffuse.r, m.diffuse.g, m.diffuse.b, 1.0}, 4, "float4", false));
        if (m.opacityFromMap) connect(L, surf, "inputs:opacity", "float", propertyPath(t, "outputs:a"));
    } else {
        attr(L, surf, "inputs:diffuseColor", "color3f", color3(m.diffuse));
    }
    if (!(valid(m.diffuseMap) && m.opacityFromMap) && m.opacity < 1.0f)
        attr(L, surf, "inputs:opacity", "float", Value::real(m.opacity, "float"));
    if (m.cutoff > 0.0f) attr(L, surf, "inputs:opacityThreshold", "float", Value::real(m.cutoff, "float"));
    if (valid(m.ormMap)) {
        const std::string t = texture("OrmTexture", m.ormMap, false, false);
        connect(L, surf, "inputs:occlusion", "float", propertyPath(t, "outputs:r"));
        connect(L, surf, "inputs:roughness", "float", propertyPath(t, "outputs:g"));
        connect(L, surf, "inputs:metallic", "float", propertyPath(t, "outputs:b"));
        if (m.roughness != 1.0f || m.metallic != 1.0f)
            attr(L, t, "inputs:scale", "float4", Value::numbers({1.0, m.roughness, m.metallic, 1.0}, 4, "float4", false));
    } else {
        attr(L, surf, "inputs:roughness", "float", Value::real(m.roughness, "float"));
        attr(L, surf, "inputs:metallic", "float", Value::real(m.metallic, "float"));
    }
    if (valid(m.emissiveMap)) {
        const std::string t = texture("EmissiveTexture", m.emissiveMap, true, false);
        connect(L, surf, "inputs:emissiveColor", "color3f", propertyPath(t, "outputs:rgb"));
        if (m.emissive != glm::vec3(1.0f))
            attr(L, t, "inputs:scale", "float4", Value::numbers({m.emissive.r, m.emissive.g, m.emissive.b, 1.0}, 4, "float4", false));
    } else if (m.emissive != glm::vec3(0.0f)) {
        attr(L, surf, "inputs:emissiveColor", "color3f", color3(m.emissive));
    }
    if (valid(m.normalMap)) {
        const std::string t = texture("NormalTexture", m.normalMap, false, true);
        connect(L, surf, "inputs:normal", "normal3f", propertyPath(t, "outputs:rgb"));
    }
    if (m.ior != 1.5f) attr(L, surf, "inputs:ior", "float", Value::real(m.ior, "float"));
    attr(L, surf, "outputs:surface", "token", Value{});
    return mp;
}

void mesh(Layer& L, const std::string& xform, const ExportPrim& p, const std::vector<std::string>& matPaths) {
    std::vector<double> pts, nrm, st, extent;
    std::vector<double> counts, indices;
    bool anyUv = false, allNormals = true;
    for (const ExportMesh& m : p.meshes) {
        anyUv = anyUv || !m.uvs.empty();
        allNormals = allNormals && m.normals.size() == m.points.size();
    }
    glm::vec3 lo(1e30f), hi(-1e30f);
    std::vector<std::vector<double>> faceOf(p.meshes.size());
    long face = 0;
    std::size_t base = 0;
    for (std::size_t mi = 0; mi < p.meshes.size(); ++mi) {
        const ExportMesh& m = p.meshes[mi];
        for (std::size_t i = 0; i < m.points.size(); ++i) {
            const glm::vec3 v = m.points[i];
            pts.insert(pts.end(), {v.x, v.y, v.z});
            lo = glm::min(lo, v);
            hi = glm::max(hi, v);
            if (allNormals) nrm.insert(nrm.end(), {m.normals[i].x, m.normals[i].y, m.normals[i].z});
            if (anyUv) {
                const glm::vec2 uv = i < m.uvs.size() ? m.uvs[i] : glm::vec2(0.0f);
                st.insert(st.end(), {uv.x, 1.0 - uv.y});
            }
        }
        for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
            counts.push_back(3);
            for (int k = 0; k < 3; ++k) indices.push_back(static_cast<double>(base + m.indices[i + static_cast<std::size_t>(k)]));
            faceOf[mi].push_back(static_cast<double>(face++));
        }
        base += m.points.size();
    }
    if (counts.empty()) return;
    prim(L, xform, "Mesh", "Mesh");
    const std::string mp = childPath(xform, "Mesh");
    attr(L, mp, "extent", "float3[]", Value::numbers({lo.x, lo.y, lo.z, hi.x, hi.y, hi.z}, 3, "float3[]", true));
    attr(L, mp, "faceVertexCounts", "int[]", Value::numbers(std::move(counts), 1, "int[]", true));
    attr(L, mp, "faceVertexIndices", "int[]", Value::numbers(std::move(indices), 1, "int[]", true));
    attr(L, mp, "points", "point3f[]", Value::numbers(std::move(pts), 3, "point3f[]", true));
    if (allNormals && !nrm.empty()) {
        attr(L, mp, "normals", "normal3f[]", Value::numbers(std::move(nrm), 3, "normal3f[]", true));
        L.specs[propertyPath(mp, "normals")].set("interpolation") = Value::string("vertex", "token");
    }
    if (anyUv) {
        attr(L, mp, "primvars:st", "texCoord2f[]", Value::numbers(std::move(st), 2, "texCoord2f[]", true));
        L.specs[propertyPath(mp, "primvars:st")].set("interpolation") = Value::string("vertex", "token");
    }
    attr(L, mp, "subdivisionScheme", "token", Value::string("none", "token"), true);
    if (p.doubleSided) attr(L, mp, "doubleSided", "bool", Value::boolean(true), true);

    // One material: bound to the mesh. Several: a subset each.
    std::vector<int> used;
    for (const ExportMesh& m : p.meshes)
        if (std::find(used.begin(), used.end(), m.material) == used.end()) used.push_back(m.material);
    const auto pathOf = [&](int mat) -> std::string {
        return mat >= 0 && static_cast<std::size_t>(mat) < matPaths.size() ? matPaths[static_cast<std::size_t>(mat)] : std::string();
    };
    if (used.size() == 1) {
        if (!pathOf(used[0]).empty()) {
            apiSchema(L, mp, "MaterialBindingAPI");
            rel(L, mp, "material:binding", pathOf(used[0]));
        }
        return;
    }
    attr(L, mp, "subsetFamily:materialBind:familyType", "token", Value::string("partition", "token"), true);
    Names names;
    for (int mat : used) {
        std::vector<double> faces;
        for (std::size_t mi = 0; mi < p.meshes.size(); ++mi)
            if (p.meshes[mi].material == mat) faces.insert(faces.end(), faceOf[mi].begin(), faceOf[mi].end());
        const std::string sub = names.take(pathOf(mat).empty() ? "Unbound" : pathName(pathOf(mat)));
        prim(L, mp, sub, "GeomSubset");
        const std::string sp = childPath(mp, sub);
        attr(L, sp, "elementType", "token", Value::string("face", "token"), true);
        attr(L, sp, "familyName", "token", Value::string("materialBind", "token"), true);
        attr(L, sp, "indices", "int[]", Value::numbers(std::move(faces), 1, "int[]", true));
        if (!pathOf(mat).empty()) {
            apiSchema(L, sp, "MaterialBindingAPI");
            rel(L, sp, "material:binding", pathOf(mat));
        }
    }
}

void object(Layer& L, const std::string& parent, int ix, const ExportScene& s, Names& names,
            const std::vector<std::string>& matPaths, int depth) {
    if (depth > 512) return;
    const ExportPrim& p = s.prims[static_cast<std::size_t>(ix)];
    const std::string name = names.take(p.name.empty() ? "Object" : p.name);
    prim(L, parent, name, "Xform");
    const std::string xp = childPath(parent, name);
    std::vector<double> m(16);
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) m[static_cast<std::size_t>(c * 4 + r)] = p.local[c][r];
    if (p.local != glm::dmat4(1.0)) {
        attr(L, xp, "xformOp:transform", "matrix4d", Value::numbers(std::move(m), 16, "matrix4d", false));
        attr(L, xp, "xformOpOrder", "token[]", Value::strings({"xformOp:transform"}, "token[]"), true);
    }
    Names kids;
    kids.taken.insert("Mesh");
    if (!p.meshes.empty()) mesh(L, xp, p, matPaths);
    for (int c : p.children) object(L, xp, c, s, kids, matPaths, depth + 1);
}

bool writeFile(const std::filesystem::path& p, const std::vector<std::uint8_t>& bytes, std::string& err) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) {
        err = "Cannot write " + p.string() + ".";
        return false;
    }
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!f) {
        err = "Writing " + p.string() + " failed.";
        return false;
    }
    return true;
}

} // namespace

Layer exportLayer(const ExportScene& s, const std::string& texDir) {
    Layer L;
    L.id = "export.usda";
    const std::string rootName = primName(s.rootName.empty() ? "Root" : s.rootName);
    Spec& root = L.make("/", SpecType::PseudoRoot);
    if (!s.comment.empty()) root.set("documentation") = Value::string(s.comment);
    root.set("defaultPrim")   = Value::string(rootName, "token");
    root.set("metersPerUnit") = Value::real(1.0);
    root.set("upAxis")        = Value::string("Y", "token");

    prim(L, "/", rootName, "Xform").set("kind") = Value::string("component", "token");
    const std::string rp = childPath("/", rootName);
    Names top;
    top.taken.insert("Looks");

    std::vector<std::string> matPaths(s.materials.size());
    if (!s.materials.empty()) {
        const std::string looks = childPath(rp, "Looks");
        Names matNames;
        // The scope is made first, the objects after it, so a viewer listing the
        // stage finds the materials before what wears them.
        prim(L, rp, "Looks", "Scope");
        for (std::size_t i = 0; i < s.materials.size(); ++i)
            matPaths[i] = material(L, looks, s.materials[i], matNames, s, texDir);
    }
    for (int r : s.roots) object(L, rp, r, s, top, matPaths, 0);
    return L;
}

bool writeUsd(const std::string& path, const ExportScene& s, std::string& err) {
    namespace fs = std::filesystem;
    const fs::path out(path);
    const Format fmt = formatOf(path);
    const std::string stem = out.stem().string();
    if (fmt == Format::Usdz) {
        const Layer L = exportLayer(s, "textures/");
        std::vector<PackageFile> files;
        files.push_back({primName(stem) + ".usdc", writeUsdc(L)});
        for (const ExportImage& img : s.images) files.push_back({"textures/" + img.name, img.bytes});
        return writeFile(out, writeUsdz(files), err);
    }
    const std::string texDir = stem + "_textures/";
    const Layer L = exportLayer(s, s.images.empty() ? std::string() : texDir);
    if (!s.images.empty()) {
        std::error_code ec;
        fs::create_directories(out.parent_path() / texDir, ec);
        for (const ExportImage& img : s.images)
            if (!writeFile(out.parent_path() / texDir / img.name, img.bytes, err)) return false;
    }
    if (fmt == Format::Usda) {
        const std::string text = writeUsda(L);
        return writeFile(out, std::vector<std::uint8_t>(text.begin(), text.end()), err);
    }
    return writeFile(out, writeUsdc(L), err);
}

} // namespace fitzel::usd
