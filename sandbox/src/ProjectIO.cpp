#include "ProjectIO.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

#include <glm/glm.hpp>

#include <fitzel/Version.hpp>
#include <fitzel/asset/AssetDatabase.hpp>
#include <fitzel/asset/Pak.hpp>
#include <fitzel/asset/Vfs.hpp>
#include <fitzel/world/UsdLayer.hpp>

#include "CameraTexture.hpp"   // camtex::save / load
#include "CustomShader.hpp"    // a material's shader values
#include "GameSettings.hpp"
#include "PropertyMeta.hpp"

// Branding the shipped exe and wrapping it in a setup is the editor's job, and
// only the editor's: the player never exports anything, and dragging an image
// resizer and a PE resource writer into the shipped binary to support a menu
// item it does not have would be paying for the tool in every copy of the game.
#ifndef FITZEL_PLAYER
#  include "IconEmbed.hpp"
#  include "InstallerBuild.hpp"
#  include "WebBudget.hpp"       // the web export's size budget
#endif

using fitzel::AssetId;

namespace projectio {

namespace {

nlohmann::json vec3Json(const glm::vec3& v) {
    return nlohmann::json::array({v.x, v.y, v.z});
}
glm::vec3 readVec3Json(const nlohmann::json& a, glm::vec3 def) {
    if (a.is_array() && a.size() == 3)
        return glm::vec3(a[0].get<float>(), a[1].get<float>(), a[2].get<float>());
    return def;
}

nlohmann::json vec2Json(const glm::vec2& v) {
    return nlohmann::json::array({v.x, v.y});
}
glm::vec2 readVec2Json(const nlohmann::json& a, glm::vec2 def) {
    if (a.is_array() && a.size() == 2)
        return glm::vec2(a[0].get<float>(), a[1].get<float>());
    return def;
}

// Write a `.meta` sidecar so the database adopts our chosen GUID for a freshly
// written asset file (keeps in-memory ids and on-disk ids in sync).
void writeMeta(const std::string& path, AssetId id, const char* type) {
    nlohmann::json m; m["guid"] = id.toString(); m["type"] = type;
    std::ofstream f(path + ".meta"); if (f) f << m.dump(2) << '\n';
}

// One material as JSON. The single spelling of a material on disk, shared by the
// per-material .fmat files and by the inline copy a self-contained scene carries
// (saveSceneWithMaterials, below). Written out twice the two would drift, and the
// copy that drifts is the one nobody reads until a crash makes them need it.
nlohmann::json materialJson(const MaterialDef& md) {
    nlohmann::json m;
    m["id"]           = md.assetId.toString();
    m["name"]         = md.name;
    m["albedo"]       = vec3Json(md.albedo);
    m["tint"]         = vec3Json(md.tint);
    m["reflectivity"] = md.reflectivity;
    m["roughness"]    = md.roughness;
    m["opacity"]      = md.opacity;
    m["glass"]        = md.glass;
    m["ior"]          = md.ior;
    m["thickness"]    = md.thickness;
    m["alphaMode"]    = static_cast<int>(md.alphaMode);
    m["alphaCutoff"]  = md.alphaCutoff;
    if (md.doubleSided) m["doubleSided"] = true;   // absent reads back as off
    if (!md.castsShadow) m["castsShadow"] = false; // absent reads back as on
    m["emission"]         = vec3Json(md.emission);
    m["emissionStrength"] = md.emissionStrength;
    // Written only when set: absent reads back as "always" and "no rim".
    if (md.emissionLight != 0) m["emissionLight"] = md.emissionLight;
    if (md.rimPower > 0.0f) {
        m["rim"]     = md.rimPower;
        m["rimEdge"] = md.rimEdge;
    }
    // The procedural window grid, written only when it is on: absent reads back
    // as off, which is what every material that predates it should load as.
    if (md.windowGrid) {
        m["windowGrid"]  = true;
        m["windowCell"]  = vec2Json(md.windowCell);
        m["windowLit"]   = md.windowLit;
        m["windowSeed"]  = md.windowSeed;
        m["windowColor"] = vec3Json(md.windowColor);
        m["windowGlow"]  = md.windowGlow;
        if (md.windowLocal) m["windowLocal"] = true;
    }
    if (md.texId.valid())         m["texture"]     = md.texId.toString();
    if (md.videoId.valid())       m["video"]       = md.videoId.toString();
    camtex::save(md, m);
    if (md.normalTexId.valid())   m["normalMap"]   = md.normalTexId.toString();
    if (md.emissionTexId.valid()) m["emissionMap"] = md.emissionTexId.toString();
    if (md.opacityTexId.valid())  m["opacityMap"]  = md.opacityTexId.toString();
    if (md.ormTexId.valid()) {
        m["ormMap"]  = md.ormTexId.toString();
        m["ormMean"] = vec2Json(md.ormMean);
    }
    // A custom shader, and this material's values for it. Absent reads back as
    // the standard material.
    if (md.shaderId.valid()) {
        m["shader"] = md.shaderId.toString();
        if (!md.shaderValues.empty()) m["shaderValues"] = customshader::valuesJson(md.shaderValues);
    }
    return m;
}

// A material's custom shader and its values (see materialJson), shared by the
// two readers.
void readShader(const nlohmann::json& m, MaterialDef& md) {
    md.shaderId = (m.contains("shader") && m["shader"].is_string())
                ? AssetId::fromString(m["shader"].get<std::string>()) : AssetId{};
    md.shaderValues = m.contains("shaderValues") ? customshader::valuesFromJson(m["shaderValues"])
                                                 : customshader::Values{};
}

// Serialise one material to <dir>/<name>-<guid8>.fmat (+ its .meta).
void writeMaterialFile(const MaterialDef& md, const std::string& dir) {
    const std::string file = dir + "/" + safeName(md.name) + "-" +
                             md.assetId.toString().substr(0, 8) + ".fmat";
    std::ofstream f(file);
    if (f) f << materialJson(md).dump(2) << '\n';
    writeMeta(file, md.assetId, "Material");
}

} // namespace

// Filesystem-safe token from a display name.
std::string safeName(const std::string& s) {
    std::string o; o.reserve(s.size());
    for (char c : s)
        o.push_back(std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
    return o.empty() ? std::string("material") : o;
}

void savePrefs(const Context& ctx) {
    nlohmann::json j;
    j["lastLocation"] = ctx.prefLocation;
    j["recent"]       = ctx.recentProjects;
    j["uiFontSize"]   = ctx.uiFontSize;
    j["uiFontFamily"] = ctx.uiFontFamily;
    if (ctx.uiIconScale) j["uiIconScale"] = *ctx.uiIconScale;
    std::ofstream f(ctx.prefsPath);
    if (f) f << j.dump(2) << '\n';
}

// One canonical spelling for a project folder, so the same path written with
// mixed separators / a trailing slash / a "." segment compares equal.
static std::string normProjectPath(const std::string& folder) {
    return std::filesystem::path(folder).lexically_normal().generic_string();
}

// A model a scene names by file alone ("modelFile", no GUID). The engine's
// models folder first, as always; a file that is not there is looked for in
// the open project's own models folders -- a project that brought its models
// along must not depend on the engine content of the machine it was made on.
static std::string resolveModelFile(const Context& ctx, const std::string& file) {
    namespace fs = std::filesystem;
    const std::string engine = ctx.modelDir + "/" + file;
    std::error_code ec;
    if (fs::exists(engine, ec)) return engine;
    for (const auto& src : ctx.assetDb.sources()) {
        if (src.kind != fitzel::AssetSourceKind::Project) continue;
        for (const char* sub : {"content/models", "models"}) {
            const fs::path p = src.root / sub / file;
            if (fs::exists(p, ec)) return p.generic_string();
        }
    }
    return engine; // not found anywhere: keep the old path, for its error message
}

// Collapse a recent-projects list to one entry per folder, newest kept, order
// preserved -- normalising as it goes. Cleans up duplicates written by older
// builds (whose dedup only dropped the folder being re-added, leaving stale
// pairs) so the Open Recent menu can't render two items with the same ImGui id.
static void dedupRecent(std::vector<std::string>& recent) {
    std::vector<std::string> out;
    out.reserve(recent.size());
    for (const std::string& e : recent) {
        std::string n = normProjectPath(e);
        if (std::find(out.begin(), out.end(), n) == out.end())
            out.push_back(std::move(n));
    }
    recent.swap(out);
}

void loadPrefs(Context& ctx) {
    std::ifstream f(ctx.prefsPath);
    if (!f) return;
    nlohmann::json j;
    try { f >> j; } catch (const nlohmann::json::exception&) { return; }
    ctx.prefLocation   = j.value("lastLocation", ctx.prefLocation);
    ctx.recentProjects = j.value("recent", std::vector<std::string>{});
    dedupRecent(ctx.recentProjects); // drop duplicates left by older builds
    ctx.uiFontSize     = j.value("uiFontSize", ctx.uiFontSize);
    ctx.uiFontFamily   = j.value("uiFontFamily", std::string{});
    if (const auto it = j.find("uiIconScale");
        ctx.uiIconScale && it != j.end() && it->is_number())
        *ctx.uiIconScale = std::clamp(it->get<float>(), 0.5f, 2.5f);
}

void rememberProject(Context& ctx, const std::string& folder) {
    const std::string norm = normProjectPath(folder);
    ctx.prefLocation =
        std::filesystem::path(norm).parent_path().generic_string();
    // Front-load this project, then fully dedup: keeps the freshly-opened entry
    // (now first) and strips every other copy, current or stale.
    ctx.recentProjects.insert(ctx.recentProjects.begin(), norm);
    dedupRecent(ctx.recentProjects);
    if (ctx.recentProjects.size() > 8) ctx.recentProjects.resize(8);
    savePrefs(ctx);
}

std::string matsDirIn(const std::string& folder) { return folder + "/materials"; }

std::string sceneFileIn(const std::string& folder) {
    const std::string stem = std::filesystem::path(folder).filename().string();
    const std::string preferred = folder + "/" + stem + ".fitzel";
    // Through the VFS: in an exported game the project folder is a set of
    // archive entries, not a directory anyone can iterate.
    if (fitzel::vfs::exists(preferred)) return preferred;
    for (const std::string& f : fitzel::vfs::listFiles(folder, false))
        if (std::filesystem::path(f).extension() == ".fitzel") return f;
    return preferred;
}

std::vector<std::pair<std::string, std::string>>
listProjectsIn(const std::string& root) {
    std::vector<std::pair<std::string, std::string>> out;
    std::error_code ec;
    for (const auto& de : std::filesystem::directory_iterator(root, ec)) {
        if (!de.is_directory()) continue;
        const std::string folder = de.path().generic_string();
        bool hasScene = false;
        std::error_code e2;
        for (const auto& f : std::filesystem::directory_iterator(folder, e2))
            if (f.path().extension() == ".fitzel") { hasScene = true; break; }
        if (hasScene) out.push_back({de.path().filename().string(), folder});
    }
    std::sort(out.begin(), out.end());
    return out;
}

nlohmann::json writeEntityJson(const Entity& b,
                               const std::function<std::string(int)>& modelGuidOf) {
    nlohmann::json e;
    e["type"] = static_cast<int>(b.type);
    // Simple fields (transform, colour, physics, light params, name) come straight
    // from the property table -- one declaration drives save + UI.
    writeEntityProps(e, b);
    // Bespoke references the table can't own (id/parent, material/model in comps).
    e["id"]     = b.id;
    e["parent"] = b.parent;
    // Attached components: type id + their own serialization. A model component
    // also needs its source asset GUID, which only the loaded-model table resolves.
    if (!b.components.items.empty()) {
        nlohmann::json comps = nlohmann::json::array();
        for (const auto& c : b.components.items) {
            nlohmann::json cj;
            cj["type"] = c->typeId();
            c->save(cj);
            if (const auto* mc = dynamic_cast<const ModelComponent*>(c.get())) {
                const std::string guid = modelGuidOf ? modelGuidOf(mc->modelId)
                                                     : std::string();
                if (!guid.empty()) cj["model"] = guid;
            }
            comps.push_back(std::move(cj));
        }
        e["components"] = std::move(comps);
    }
    return e;
}

Entity readEntityJson(Context& ctx, const nlohmann::json& e) {
    Entity b;
    b.type = static_cast<EntityType>(e.value("type", 0));
    // Table-covered fields (transform, colour, physics, light, name).
    readEntityProps(e, b);
    // Bespoke references.
    b.id     = e.value("id", 0);
    b.parent = e.value("parent", -1);
    // Attached components (type registry -> instance, then its fields). A model
    // component resolves its source file + imports (needs the asset database),
    // which comp->load can't do on its own.
    if (e.contains("components") && e["components"].is_array()) {
        for (const auto& cj : e["components"]) {
            // The component id lives in "type" (a string). Older files have a
            // corrupted light component whose "type" is an INTEGER: the light's
            // point/spot enum was written over the id by a key clash (now fixed by
            // renaming that property to "lightType"). Recover such a component as a
            // light and restore its enum below.
            std::string ct;
            bool legacyLight = false;
            if (cj.contains("type")) {
                const auto& tj = cj.at("type");
                if (tj.is_string()) ct = tj.get<std::string>();
                else if (tj.is_number_integer()) { ct = "light"; legacyLight = true; }
            }
            auto comp = components::create(ct);
            if (!comp) continue;
            comp->load(cj);
            if (legacyLight)
                if (auto* lcp = dynamic_cast<LightComponent*>(comp.get()))
                    lcp->type = cj.at("type").get<int>(); // restore point/spot
            if (auto* mc = dynamic_cast<ModelComponent*>(comp.get())) {
                std::string mp;
                if (cj.contains("model"))
                    mp = ctx.assetDb.pathForId(
                             AssetId::fromString(cj["model"].get<std::string>()))
                             .string();
                if (mp.empty() && cj.contains("modelFile"))
                    mp = resolveModelFile(ctx, cj["modelFile"].get<std::string>());
                if (!mp.empty()) {
                    mc->modelPath = mp;
                    // Structure-preserving import: a group root (node < 0 with no
                    // "model" ref) has no mesh; a child resolves its own node.
                    if (mc->nodeIndex >= 0)
                        mc->modelId = ctx.importModelNode(mp, mc->nodeIndex);
                    else if (cj.contains("model"))
                        mc->modelId = ctx.importModel(mp);
                }
            }
            b.components.items.push_back(std::move(comp));
        }
    }
    return b;
}

// The scene document as JSON: entities + the host's scene settings. Split out of
// saveScene so a snapshot can add to it (saveSceneWithMaterials) without a second
// copy of the entity-writing loop.
static nlohmann::json buildSceneJson(const Context& ctx) {
    nlohmann::json j;
    j["version"] = 3;         // scene *format* version, bumped on layout changes
    j["app"]     = fitzel::kVersionFull; // the build that wrote it (diagnostics)
    nlohmann::json ents = nlohmann::json::array();
    const auto modelGuidOf = [&ctx](int modelId) -> std::string {
        LoadedModel* lm = ctx.loadedModelById(modelId);
        return (lm && lm->assetId.valid()) ? lm->assetId.toString() : std::string();
    };
    for (const Entity& b : ctx.entities)
        ents.push_back(writeEntityJson(b, modelGuidOf));
    j["entities"] = std::move(ents);
    if (ctx.writeSettings) {
        nlohmann::json s = nlohmann::json::object();
        ctx.writeSettings(s);
        j["settings"] = std::move(s);
    }
    return j;
}

// --- Outside changes -------------------------------------------------------------

namespace {

struct SceneMark {
    std::filesystem::file_time_type time{};
    std::uintmax_t                  size = 0;
    std::string                     doc;   // comparableDoc() when noted ("" = never clean)
};
bool g_watchScenes = false;
std::map<std::string, SceneMark> g_sceneMarks;

std::string markKey(const std::string& path) {
    std::error_code ec;
    const std::filesystem::path c = std::filesystem::weakly_canonical(path, ec);
    return (ec ? std::filesystem::path(path) : c).generic_string();
}

// The document minus what changes without anyone working on it: the build that
// wrote it and where the editor's camera happens to be.
std::string comparableDoc(nlohmann::json j) {
    j.erase("app");
    if (auto s = j.find("settings"); s != j.end() && s->is_object()) s->erase("editorCamera");
    return j.dump();
}

void noteScene(const std::string& path, const std::string& doc) {
    if (!g_watchScenes || path.empty()) return;
    std::error_code ec;
    SceneMark m;
    m.time = std::filesystem::last_write_time(path, ec);
    if (ec) return;
    m.size = std::filesystem::file_size(path, ec);
    m.doc  = doc;
    g_sceneMarks[markKey(path)] = std::move(m);
}

} // namespace

void watchSceneFiles(bool on) {
    g_watchScenes = on;
    if (!on) g_sceneMarks.clear();
}

OutsideChange checkOutsideChange(const Context& ctx, const std::string& scenePath) {
    if (!g_watchScenes || scenePath.empty()) return OutsideChange::None;
    const auto it = g_sceneMarks.find(markKey(scenePath));
    if (it == g_sceneMarks.end()) return OutsideChange::None;
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(scenePath, ec);
    if (ec) return OutsideChange::None;   // gone, or half way through a rename
    const auto size = std::filesystem::file_size(scenePath, ec);
    if (ec || (time == it->second.time && size == it->second.size)) return OutsideChange::None;
    return !it->second.doc.empty() && comparableDoc(buildSceneJson(ctx)) == it->second.doc
               ? OutsideChange::Clean : OutsideChange::Edited;
}

void acceptOutsideChange(const std::string& scenePath) {
    const auto it = g_sceneMarks.find(markKey(scenePath));
    if (it == g_sceneMarks.end()) return;
    std::error_code ec;
    it->second.time = std::filesystem::last_write_time(scenePath, ec);
    it->second.size = std::filesystem::file_size(scenePath, ec);
}

void saveScene(const Context& ctx, const std::string& path) {
    const nlohmann::json j = buildSceneJson(ctx);
    {
        std::ofstream f(path);
        if (f) f << j.dump(2) << '\n';
    }
    if (g_watchScenes) noteScene(path, comparableDoc(j));
}

bool saveSceneWithMaterials(const Context& ctx, const std::string& path) {
    nlohmann::json j = buildSceneJson(ctx);
    // The material library, inline. A project's materials normally live beside
    // the scene as .fmat files; a snapshot has to stand on its own, because the
    // whole point is that it describes work the project folder has NOT been told
    // about yet. Model-owned materials are left out for the same reason the .fmat
    // writer leaves them out: importing the model recreates them.
    nlohmann::json mats = nlohmann::json::array();
    for (const MaterialDef& md : ctx.materials)
        if (!md.fromModel) mats.push_back(materialJson(md));
    j["materials"] = std::move(mats);
    std::ofstream f(path);
    if (!f) return false;
    f << j.dump(2) << '\n';
    return static_cast<bool>(f);
}

void writeProjectMaterials(const Context& ctx, const std::string& matsDir) {
    std::error_code ec;
    std::filesystem::create_directories(matsDir, ec);
    for (const auto& de : std::filesystem::directory_iterator(matsDir, ec)) {
        const std::string ext = de.path().extension().string();
        if (ext == ".fmat" || ext == ".meta")
            std::filesystem::remove(de.path(), ec);
    }
    for (const MaterialDef& md : ctx.materials)
        if (!md.fromModel) writeMaterialFile(md, matsDir);
}

bool loadMaterialFile(Context& ctx, const std::string& file, MaterialDef& md) {
    const std::filesystem::path de(file);
    {
        const std::string body = fitzel::vfs::readText(file);
        if (body.empty()) return false;
        nlohmann::json m;
        try { m = nlohmann::json::parse(body); }
        catch (const nlohmann::json::exception&) { return false; }
        md.assetId = ctx.assetDb.idForPath(file);
        if (!md.assetId.valid()) md.assetId = AssetId::generate();
        md.name         = m.value("name", de.stem().string());
        md.albedo       = readVec3Json(m.value("albedo", nlohmann::json{}), md.albedo);
        md.tint         = readVec3Json(m.value("tint", nlohmann::json{}), md.tint);
        md.reflectivity = m.value("reflectivity", md.reflectivity);
        md.roughness    = m.value("roughness", md.roughness);
        md.opacity      = m.value("opacity", md.opacity);
        md.glass        = m.value("glass", md.glass);
        md.ior          = m.value("ior", md.ior);
        md.thickness    = m.value("thickness", md.thickness);
        md.alphaMode    = static_cast<AlphaMode>(
                              m.value("alphaMode", static_cast<int>(md.alphaMode)));
        md.alphaCutoff  = m.value("alphaCutoff", md.alphaCutoff);
        md.doubleSided  = m.value("doubleSided", md.doubleSided);
        md.castsShadow  = m.value("castsShadow", md.castsShadow);
        md.emission     = readVec3Json(m.value("emission", nlohmann::json{}), md.emission);
        md.emissionStrength = m.value("emissionStrength", md.emissionStrength);
        md.emissionLight = m.value("emissionLight", md.emissionLight);
        md.rimPower     = m.value("rim", md.rimPower);
        md.rimEdge      = m.value("rimEdge", md.rimEdge);
        md.windowGrid   = m.value("windowGrid", md.windowGrid);
        md.windowCell   = readVec2Json(m.value("windowCell", nlohmann::json{}), md.windowCell);
        md.windowLit    = m.value("windowLit", md.windowLit);
        md.windowSeed   = m.value("windowSeed", md.windowSeed);
        md.windowColor  = readVec3Json(m.value("windowColor", nlohmann::json{}), md.windowColor);
        md.windowGlow   = m.value("windowGlow", md.windowGlow);
        md.windowLocal  = m.value("windowLocal", md.windowLocal);
        if (m.contains("texture")) {
            md.texId = AssetId::fromString(m["texture"].get<std::string>());
            if (md.texId.valid()) md.tex = ctx.assetDb.loadTexture(md.texId);
        }
        // Only the reference: opening the video needs the VideoLibrary, which
        // main owns. Its per-frame bind pass picks this up on the next frame.
        if (m.contains("video"))
            md.videoId = AssetId::fromString(m["video"].get<std::string>());
        camtex::load(m, md);   // likewise only the name: the frame loop draws it
        if (m.contains("normalMap")) {
            md.normalTexId = AssetId::fromString(m["normalMap"].get<std::string>());
            if (md.normalTexId.valid()) md.normalTex = ctx.assetDb.loadTexture(md.normalTexId);
        }
        if (m.contains("ormMap")) {
            md.ormTexId = AssetId::fromString(m["ormMap"].get<std::string>());
            if (md.ormTexId.valid()) md.ormTex = ctx.assetDb.loadTexture(md.ormTexId);
            md.ormMean = readVec2Json(m.value("ormMean", nlohmann::json{}), md.ormMean);
        }
        if (m.contains("opacityMap")) {
            md.opacityTexId = AssetId::fromString(m["opacityMap"].get<std::string>());
            if (md.opacityTexId.valid()) md.opacityTex = ctx.assetDb.loadTexture(md.opacityTexId);
        }
        if (m.contains("emissionMap")) {
            md.emissionTexId = AssetId::fromString(m["emissionMap"].get<std::string>());
            if (md.emissionTexId.valid()) md.emissionTex = ctx.assetDb.loadTexture(md.emissionTexId);
        }
        readShader(m, md);
    }
    return true;
}

bool adoptNewFiles(Context& ctx) {
    bool otherChanged = false;
    for (const fitzel::AssetChange& ch : ctx.assetDb.pollChanges()) {
        if (ch.type != fitzel::AssetType::Material) continue;
        if (ch.kind != fitzel::AssetChange::Kind::Added) { otherChanged = true; continue; }
        MaterialDef md;
        if (!loadMaterialFile(ctx, ctx.assetDb.pathForId(ch.id).generic_string(), md)) continue;
        const bool known = std::any_of(ctx.materials.begin(), ctx.materials.end(),
                                       [&](const MaterialDef& m) { return m.assetId == md.assetId; });
        if (!known) ctx.materials.push_back(std::move(md));
    }
    return !otherChanged;
}

void loadProjectMaterials(Context& ctx, const std::string& matsDir) {
    ctx.materials.clear();
    for (const std::string& file : fitzel::vfs::listFiles(matsDir, false)) {
        if (std::filesystem::path(file).extension().string() != ".fmat") continue;
        MaterialDef md;
        if (loadMaterialFile(ctx, file, md)) ctx.materials.push_back(std::move(md));
    }
    if (ctx.materials.empty()) ctx.seedDefaultMaterials();
    ctx.matSel = 0;
}

// Inline "materials" array (legacy v2 scenes embedded their materials rather than
// shipping .fmat files). Rebuilds ctx.materials; no-op when the block is absent.
static void loadInlineMaterials(Context& ctx, const nlohmann::json& j) {
    if (!j.contains("materials") || !j["materials"].is_array() ||
        j["materials"].empty())
        return;
    ctx.materials.clear();
    for (const auto& m : j["materials"]) {
        MaterialDef md;
        // A GUID if the file carries one (a snapshot does), a fresh one otherwise
        // (legacy v2 scenes predate material GUIDs). This matters: entities
        // reference their material BY that GUID, so minting a new one where the
        // file already had it would land every object on the default material.
        md.assetId      = m.contains("id")
                            ? AssetId::fromString(m["id"].get<std::string>())
                            : AssetId{};
        if (!md.assetId.valid()) md.assetId = AssetId::generate();
        md.name         = m.value("name", std::string{});
        md.albedo       = readVec3Json(m.value("albedo", nlohmann::json{}), md.albedo);
        md.reflectivity = m.value("reflectivity", md.reflectivity);
        md.roughness    = m.value("roughness", md.roughness);
        md.opacity      = m.value("opacity", md.opacity);
        md.glass        = m.value("glass", md.glass);
        md.ior          = m.value("ior", md.ior);
        md.thickness    = m.value("thickness", md.thickness);
        md.alphaMode    = static_cast<AlphaMode>(
                              m.value("alphaMode", static_cast<int>(md.alphaMode)));
        md.alphaCutoff  = m.value("alphaCutoff", md.alphaCutoff);
        md.doubleSided  = m.value("doubleSided", md.doubleSided);
        md.castsShadow  = m.value("castsShadow", md.castsShadow);
        md.emission     = readVec3Json(m.value("emission", nlohmann::json{}), md.emission);
        md.emissionStrength = m.value("emissionStrength", md.emissionStrength);
        md.emissionLight = m.value("emissionLight", md.emissionLight);
        md.rimPower     = m.value("rim", md.rimPower);
        md.rimEdge      = m.value("rimEdge", md.rimEdge);
        md.windowGrid   = m.value("windowGrid", md.windowGrid);
        md.windowCell   = readVec2Json(m.value("windowCell", nlohmann::json{}), md.windowCell);
        md.windowLit    = m.value("windowLit", md.windowLit);
        md.windowSeed   = m.value("windowSeed", md.windowSeed);
        md.windowColor  = readVec3Json(m.value("windowColor", nlohmann::json{}), md.windowColor);
        md.windowGlow   = m.value("windowGlow", md.windowGlow);
        md.windowLocal  = m.value("windowLocal", md.windowLocal);
        if (m.contains("emissionMap")) {
            md.emissionTexId = AssetId::fromString(m["emissionMap"].get<std::string>());
            if (md.emissionTexId.valid())
                md.emissionTex = ctx.assetDb.loadTexture(md.emissionTexId);
        }
        if (m.contains("texture")) {
            md.texId = AssetId::fromString(m["texture"].get<std::string>());
            if (md.texId.valid()) md.tex = ctx.assetDb.loadTexture(md.texId);
        }
        if (m.contains("video"))
            md.videoId = AssetId::fromString(m["video"].get<std::string>());
        camtex::load(m, md);
        if (m.contains("normalMap")) {
            md.normalTexId = AssetId::fromString(m["normalMap"].get<std::string>());
            if (md.normalTexId.valid()) md.normalTex = ctx.assetDb.loadTexture(md.normalTexId);
        }
        if (m.contains("ormMap")) {
            md.ormTexId = AssetId::fromString(m["ormMap"].get<std::string>());
            if (md.ormTexId.valid()) md.ormTex = ctx.assetDb.loadTexture(md.ormTexId);
            md.ormMean = readVec2Json(m.value("ormMean", nlohmann::json{}), md.ormMean);
        }
        if (m.contains("opacityMap")) {
            md.opacityTexId = AssetId::fromString(m["opacityMap"].get<std::string>());
            if (md.opacityTexId.valid()) md.opacityTex = ctx.assetDb.loadTexture(md.opacityTexId);
        }
        readShader(m, md);
        ctx.materials.push_back(std::move(md));
    }
    if (ctx.materials.empty()) ctx.seedDefaultMaterials();
    ctx.matSel = 0;
}

// The old space-separated text format: inline "M" materials + int ids. Small and
// legacy-only, so it's parsed in one shot rather than streamed.
static void loadLegacyTextScene(Context& ctx, const std::string& content, int& maxId) {
    ctx.materials.clear();
    std::istringstream in(content);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream ss(line);
        std::string tok;
        ss >> tok;
        if (tok == "M") {
            MaterialDef md;
            int oldId = 0;
            ss >> oldId >> md.albedo.x >> md.albedo.y >> md.albedo.z
               >> md.reflectivity >> md.roughness;
            std::getline(ss, md.name);
            if (!md.name.empty() && md.name[0] == ' ') md.name.erase(0, 1);
            md.assetId = AssetId::generate();
            ctx.materials.push_back(std::move(md));
            continue;
        }
        Entity b;
        int cast = 0, oldMat = 0;
        std::string modelTok, scriptTok;
        float dump = 0.0f; // fields dropped in the component migration
        b.type = static_cast<EntityType>(std::stoi(tok));
        ss >> b.localCenter.x >> b.localCenter.y >> b.localCenter.z
           >> b.half.x >> b.half.y >> b.half.z
           >> dump >> dump >> dump      // color (now LightComponent/material)
           >> dump >> dump >> dump      // intensity / range / shadowBias
           >> cast >> oldMat >> dump    // castShadows / material / scale
           >> b.localRotation.x >> b.localRotation.y >> b.localRotation.z >> modelTok
           >> scriptTok
           >> b.id >> b.parent;
        (void)cast; (void)scriptTok; (void)oldMat; // no longer stored here
        std::getline(ss, b.name);
        if (!b.name.empty() && b.name[0] == ' ') b.name.erase(0, 1);
        if (b.type == EntityType::Model && modelTok != "-") {
            auto mc = std::make_unique<ModelComponent>();
            mc->modelPath = resolveModelFile(ctx, modelTok);
            mc->modelId   = ctx.importModel(mc->modelPath);
            b.components.items.push_back(std::move(mc));
        }
        maxId = std::max(maxId, b.id);
        ctx.entities.push_back(std::move(b));
    }
    if (ctx.materials.empty()) ctx.seedDefaultMaterials();
    ctx.matSel = 0;
}

// Post-pass shared by every load: entity id counter + the "exactly one Sun with a
// SunComponent" invariant (the Sun is engine-managed and can't be re-added via UI).
static void finalizeSceneLoad(Context& ctx, int maxId) {
    ctx.entityCounter = maxId + 1;
    Entity* sunE = nullptr;
    for (Entity& e : ctx.entities)
        if (e.type == EntityType::Sun) { sunE = &e; break; }
    if (!sunE) {
        Entity sun;
        sun.type = EntityType::Sun; sun.name = "Sun"; sun.id = ctx.entityCounter++;
        sun.components.items.push_back(std::make_unique<SunComponent>());
        ctx.entities.push_back(std::move(sun));
    } else if (!sunE->components.get<SunComponent>()) {
        sunE->components.items.push_back(std::make_unique<SunComponent>());
    }
    ctx.sel.clear();
    // Last: give the host its migration pass. The id counter is correct by now, so
    // it may add entities (the terrain migration does exactly that).
    if (ctx.afterSceneLoad) ctx.afterSceneLoad();
}

// Shared entry point for both the synchronous loadScene and the incremental
// loader: reads + parses the file, resets the scene, and (for JSON) leaves the
// entity array in `load.j` ready to be streamed by stepLoad. Legacy text is small
// enough that it's fully parsed here. Returns false on a read/parse failure (with
// load.done=true, ok=false).
static bool startSceneLoad(Context& ctx, SceneLoad& load, const std::string& path) {
    load = SceneLoad{};
    load.scenePath = path;
    const std::string content = fitzel::vfs::readText(path);
    if (content.empty()) { load.done = true; return false; }
    const std::size_t firstCh = content.find_first_not_of(" \t\r\n");
    const bool isJson = firstCh != std::string::npos && content[firstCh] == '{';

    ctx.entities.clear();
    ctx.clearModels(); // models re-import fresh below

    if (!isJson) { // legacy text: parse it all now, then just finalize in stepLoad
        loadLegacyTextScene(ctx, content, load.maxId);
        load.entTotal = load.entIdx = ctx.entities.size();
        load.active = true;
        return true;
    }
    try { load.j = nlohmann::json::parse(content); }
    catch (const nlohmann::json::exception& ex) {
        std::fprintf(stderr, "Scene parse error: %s\n", ex.what());
        load.done = true;
        return false;
    }
    loadInlineMaterials(ctx, load.j);
    if (load.j.contains("entities") && load.j["entities"].is_array())
        load.entTotal = load.j["entities"].size();
    load.active   = true;
    load.progress = load.entTotal ? 0.02f : 1.0f;
    load.label    = "Loading objects...";
    return true;
}

void stepLoad(Context& ctx, SceneLoad& load, double budgetMs) {
    if (!load.active || load.done) return;
    if (load.j.contains("entities") && load.j["entities"].is_array()) {
        const auto& ents = load.j["entities"];
        const auto t0 = std::chrono::steady_clock::now();
        while (load.entIdx < load.entTotal) {
            Entity b = readEntityJson(ctx, ents[load.entIdx]);
            load.maxId = std::max(load.maxId, b.id);
            ctx.entities.push_back(std::move(b));
            ++load.entIdx;
            load.progress = 0.02f + 0.93f *
                static_cast<float>(load.entIdx) / static_cast<float>(load.entTotal);
            load.label = "Loading objects " + std::to_string(load.entIdx) + " / " +
                         std::to_string(load.entTotal);
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - t0).count();
            if (ms >= budgetMs) return; // out of time -- resume next frame
        }
        // The scene's path is the open project from here on -- already while its
        // settings are read: a setting that lives in the project folder (the
        // mixer's global desk, mixer.json) has to find the folder of THIS scene,
        // not of the one before it.
        ctx.currentProject = load.scenePath;
        if (ctx.readSettings && load.j.contains("settings"))
            ctx.readSettings(load.j["settings"]);
    }
    // All entities in: finalize + project bookkeeping.
    finalizeSceneLoad(ctx, load.maxId);
    ctx.currentProject = load.scenePath;
    // What was loaded, for checkOutsideChange. A crash snapshot is work the
    // file does not have: never clean, so a rewrite of the file is asked about.
    if (g_watchScenes)
        noteScene(load.scenePath, load.recovered ? std::string()
                                                 : comparableDoc(buildSceneJson(ctx)));
    if (load.fullOpen) {
        std::snprintf(ctx.projNameBuf, ctx.projNameBufSize, "%s",
                      std::filesystem::path(load.projectFolder).filename().string().c_str());
        rememberProject(ctx, load.projectFolder);
    }
    load.j       = nlohmann::json{}; // release the parsed scene
    load.progress = 1.0f;
    load.ok      = true;
    load.done    = true;
    load.active  = false;
}

bool beginOpenProject(Context& ctx, SceneLoad& load, const std::string& folder,
                      const std::string& scenePath) {
    // Straight into the scene asked for: opening with the folder's own first and
    // switching after loads a whole level for nothing (a game without a scene named
    // after its folder gets whichever .fitzel the folder lists first).
    const std::string scene = !scenePath.empty() && fitzel::vfs::exists(scenePath)
                                  ? scenePath : sceneFileIn(folder);
    // vfs, not the filesystem: in a packed game the scene is an archive entry and
    // fs::exists says no to every one of them.
    if (!fitzel::vfs::exists(scene)) { load = SceneLoad{}; load.done = true; return false; }
    ctx.assetDb.mountProject(folder);
    ctx.assetDb.refresh();
    loadProjectMaterials(ctx, matsDirIn(folder));
    if (!startSceneLoad(ctx, load, scene)) return false;
    load.fullOpen      = true;
    load.projectFolder = folder;
    return true;
}

bool beginRecoveredProject(Context& ctx, SceneLoad& load, const std::string& folder,
                           const std::string& snapshotPath,
                           const std::string& scenePath) {
    if (!fitzel::vfs::exists(snapshotPath)) { load = SceneLoad{}; load.done = true; return false; }
    // The project is opened for real -- its assets are mounted and its .fmat
    // files read -- and only then is the snapshot streamed over the top. Its
    // inline materials replace the ones just read, so unsaved material edits come
    // back too; everything the snapshot does not carry (textures, models, the
    // prefab folder) still resolves through the project it belongs to.
    ctx.assetDb.mountProject(folder);
    ctx.assetDb.refresh();
    loadProjectMaterials(ctx, matsDirIn(folder));
    if (!startSceneLoad(ctx, load, snapshotPath)) return false;
    // Point the finished load at the scene the snapshot STANDS IN FOR, not at the
    // snapshot file: the next Ctrl+S has to write the user's scene, not overwrite
    // a recovery file in a temp folder.
    load.scenePath     = scenePath;
    load.recovered     = true;
    load.fullOpen      = true;
    load.projectFolder = folder;
    return true;
}

bool beginLoadScene(Context& ctx, SceneLoad& load, const std::string& scenePath) {
    if (scenePath.empty() || !fitzel::vfs::exists(scenePath)) {
        load = SceneLoad{}; load.done = true; return false;
    }
    return startSceneLoad(ctx, load, scenePath);
}

bool loadScene(Context& ctx, const std::string& path) {
    // Synchronous path (player boot, scene triggers): drain the incremental loader
    // in one call with an unlimited per-step budget.
    SceneLoad load;
    if (!startSceneLoad(ctx, load, path)) return false;
    while (!load.done) stepLoad(ctx, load, 1e30);
    return load.ok;
}

void saveProjectTo(Context& ctx, const std::string& folder) {
    if (folder.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    writeProjectMaterials(ctx, matsDirIn(folder));
    // Save into the currently-open scene when it lives in this folder, so a
    // multi-scene project keeps each scene in its own file. Writing to the
    // folder's *default* scene here (as this once did) meant "Save Project" while
    // a second scene was open clobbered the main scene with it -- data loss.
    // Only a fresh save into a different folder (Save As / new project) falls
    // back to the default scene file.
    std::string scene = sceneFileIn(folder);
    if (!ctx.currentProject.empty() &&
        std::filesystem::path(ctx.currentProject).parent_path().lexically_normal() ==
            std::filesystem::path(folder).lexically_normal())
        scene = ctx.currentProject;
    saveScene(ctx, scene);
    ctx.assetDb.mountProject(folder);
    ctx.assetDb.refresh();
    ctx.currentProject = scene;
    std::snprintf(ctx.projNameBuf, ctx.projNameBufSize, "%s",
                  std::filesystem::path(folder).filename().string().c_str());
    rememberProject(ctx, folder);
}

void saveCurrent(Context& ctx) {
    if (!ctx.currentProject.empty())
        saveProjectTo(ctx, std::filesystem::path(ctx.currentProject)
                               .parent_path().generic_string());
}

namespace {
// A 32-hex-char string is an AssetId GUID (how scenes/materials reference models
// and textures). Sound/road/tree refs are bare filenames instead.
bool looksLikeGuid(const std::string& s) {
    if (s.size() != 32) return false;
    for (unsigned char c : s) if (!std::isxdigit(c)) return false;
    return true;
}
// A string that names an asset file we might have to ship (by extension).
bool hasAssetExt(const std::string& name) {
    const auto dot = name.rfind('.');
    if (dot == std::string::npos || dot + 1 >= name.size()) return false;
    std::string e = name.substr(dot + 1);
    for (auto& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const char* const exts[] = {
        "png", "jpg", "jpeg", "tga", "bmp", "exr", "hdr", // textures
        "gltf", "glb", "dae", "fbx", "obj",               // models
        "usd", "usda", "usdc", "usdz",
        "bin", "mtl"                                       // model companions
    };
    for (const char* x : exts) if (e == x) return true;
    return false;
}
std::string lowerCopy(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
// Every string value in a JSON tree (scene / material / prefab), recursively.
void collectJsonStrings(const nlohmann::json& j, std::vector<std::string>& out) {
    if (j.is_string())      out.push_back(j.get<std::string>());
    else if (j.is_array())  { for (const auto& e : j) collectJsonStrings(e, out); }
    else if (j.is_object()) { for (const auto& it : j.items()) collectJsonStrings(it.value(), out); }
}
// Quoted string literals out of Lua source (both "..." and '...'), so a script
// that names an asset keeps it from being trimmed away. Best-effort.
void collectLuaStrings(const std::string& src, std::vector<std::string>& out) {
    for (std::size_t i = 0; i < src.size(); ++i) {
        const char q = src[i];
        if (q != '"' && q != '\'') continue;
        std::string s;
        for (++i; i < src.size() && src[i] != q; ++i) {
            if (src[i] == '\\' && i + 1 < src.size()) { s.push_back(src[++i]); }
            else s.push_back(src[i]);
        }
        out.push_back(s);
    }
}

// "Export only used assets": copy just the content the project references into
// out/content, instead of the whole library. Sounds are copied wholesale (small,
// and script-driven), and every scene/prefab/material/.lua/.cs is walked for asset
// references (GUIDs -> pathForId, filenames -> basename lookup). Model companion
// files that share a stem (e.g. a .gltf's .bin) ride along.
//
// `web` (the browser export) trims sounds like everything else: every
// byte of the archive is downloaded before the game starts, and the whole
// library is a quarter of a gigabyte. A sound only a script names by a computed
// string is then missing -- put such sounds into the project instead.
void copyUsedContent(Context& ctx, const std::filesystem::path& out,
                     const std::filesystem::path& projDir, const game::Settings& gs,
                     const std::string& bootScene, std::error_code& ec,
                     bool web = false) {
    namespace fs = std::filesystem;
    const fs::path contentRoot = fs::weakly_canonical(fs::path(ctx.contentRoot), ec);

    auto sceneKept = [&](const std::string& stem) {
        if (gs.exportScenes.empty()) return true;
        return stem == bootScene ||
               std::find(gs.exportScenes.begin(), gs.exportScenes.end(), stem) !=
                   gs.exportScenes.end() ||
               // a level game.loadNextScene can reach must be there to load
               std::find(gs.sceneOrder.begin(), gs.sceneOrder.end(), stem) !=
                   gs.sceneOrder.end();
    };

    // 1) Gather every asset-reference token from the kept project files.
    std::vector<std::string> tokens;
    std::error_code de;
    for (fs::recursive_directory_iterator it(projDir, de), end; it != end; it.increment(de)) {
        if (de || !it->is_regular_file()) continue;
        const std::string ext = lowerCopy(it->path().extension().string());
        if (ext == ".fitzel") {
            if (!sceneKept(it->path().stem().string())) continue;
        } else if (ext != ".fprefab" && ext != ".fmat" && ext != ".lua" && ext != ".cs") {
            continue;
        }
        std::ifstream f(it->path(), std::ios::binary);
        if (!f) continue;
        std::string body((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (ext == ".lua" || ext == ".cs") {
            // A C# string literal reads like a Lua one, near enough to find
            // the asset names in it.
            collectLuaStrings(body, tokens);
        } else {
            try { collectJsonStrings(nlohmann::json::parse(body), tokens); }
            catch (const nlohmann::json::exception&) {}
        }
    }

    // 2) Resolve tokens to content files. GUIDs via the database; filenames via a
    //    basename lookup over every scanned asset.
    std::unordered_map<std::string, fs::path> byName;
    for (const fitzel::AssetId id : ctx.assetDb.allAssets())
        if (const auto* e = ctx.assetDb.entry(id))
            byName[lowerCopy(e->absPath.filename().string())] = e->absPath;

    std::set<fs::path> keep;
    for (const std::string& tok : tokens) {
        if (looksLikeGuid(tok)) {
            const fitzel::AssetId id = fitzel::AssetId::fromString(tok);
            if (!id.valid()) continue;
            const fs::path p = ctx.assetDb.pathForId(id);
            if (!p.empty()) keep.insert(fs::weakly_canonical(p, ec));
        } else if (hasAssetExt(tok)) {
            const auto hit = byName.find(lowerCopy(fs::path(tok).filename().string()));
            if (hit != byName.end()) keep.insert(fs::weakly_canonical(hit->second, ec));
        }
    }
    // The sounds the ENGINE plays by name, whatever the project says: weather
    // and water (WorldAudio), the birds and the meadow (Soundscape), the car
    // and the jet (CarAudio, GliderAudio), the missiles (WeaponSystem). With
    // sounds trimmed (the web) nothing else would bring them along. A new
    // built-in sound has to be named here too, or the browser plays silence.
    if (web) {
        static const char* kEngineSounds[] = {
            "rain", "wind", "breeze", "thunder", "splash", "water", "storm", "swoosh",
            "jet_thrust", "jet_whine", "leaves_rustle", "insects_meadow",
            "insects_crickets", "lr_idle", "lr_low", "lr_med", "lr_med_high",
            "lr_high", "lr_full", "bird_chaffinch_a", "bird_chaffinch_b",
            "bird_blackbird_a", "bird_blackbird_b", "bird_robin_a", "bird_robin_b",
            "bird_tit", "bird_chiffchaff", "bird_cuckoo", "bird_woodpecker",
            "missile_deny", "missile_hit", "missile_launch", "missile_lock",
            "missile_seek", "energy_low", "impact"};
        for (const char* n : kEngineSounds) {
            const fs::path p = contentRoot / "sounds" / (std::string(n) + ".wav");
            if (fs::exists(p, ec)) keep.insert(fs::weakly_canonical(p, ec));
        }
    }

    // 3) Copy: sounds wholesale, then each kept file (+ stem-siblings). Anything
    //    that isn't under the content root is a project asset already shipped in
    //    out/project, so it's skipped here.
    const auto rec = fs::copy_options::recursive | fs::copy_options::overwrite_existing;
    if (!web && fs::exists(contentRoot / "sounds", ec)) {
        // copy() makes the target folder but not its parents, and nothing has
        // made out/content yet at this point (the kept files below make it for
        // themselves). Without this the copy failed on "path not found" and every
        // trimmed export shipped without a single sound -- quietly, because the
        // error code was never read.
        std::error_code se;
        fs::create_directories(out / "content", se);
        fs::copy(contentRoot / "sounds", out / "content" / "sounds", rec, se);
        if (se)
            std::fprintf(stderr, "[Fitzel] export: copying content/sounds failed: %s\n",
                         se.message().c_str());
    }

    auto shipUnderContent = [&](const fs::path& src) {
        std::error_code re;
        const fs::path rel = fs::relative(src, contentRoot, re);
        const std::string relS = rel.generic_string();
        if (re || relS.empty() || relS.rfind("..", 0) == 0) return; // outside content
        if (!web && relS.rfind("sounds/", 0) == 0) return;          // already whole
        const fs::path dst = out / "content" / rel;
        fs::create_directories(dst.parent_path(), re);
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, re);
        // ...with its .meta: the asset's GUID lives there, and a scene refers
        // to the asset BY that GUID. Without it the packed game logged "no
        // .meta ... references to it will not resolve" for every trimmed file.
        fs::path meta = src;
        meta += ".meta";
        if (fs::exists(meta, re)) {
            fs::path metaDst = dst;
            metaDst += ".meta";
            fs::copy_file(meta, metaDst, fs::copy_options::overwrite_existing, re);
        }
    };
    auto isImage = [](const fs::path& p) {
        const std::string e = lowerCopy(p.extension().string());
        return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".exr" ||
               e == ".hdr" || e == ".tga" || e == ".bmp";
    };
    for (const fs::path& src : keep) {
        shipUnderContent(src);
        // A USD layer names what it is made of by path: its sublayers,
        // references and maps go along (a .usdz holds its own).
        const std::string ue = lowerCopy(src.extension().string());
        if (ue == ".usd" || ue == ".usda" || ue == ".usdc")
            for (const std::string& dep : fitzel::usd::dependencies(src.generic_string()))
                shipUnderContent(fs::path(dep));
        // Same-stem companions are for models (a .gltf's .bin). An image has
        // none -- its siblings are other formats of the same picture (a
        // normal map as .png AND .exr), which in a web download is the
        // difference between 90 MB and 180 MB for one map.
        if (web && isImage(src)) continue;
        std::error_code se;
        for (const auto& sib : fs::directory_iterator(src.parent_path(), se))
            if (!se && sib.is_regular_file() && sib.path() != src &&
                sib.path().stem() == src.stem())
                shipUnderContent(sib.path());
    }
}
#if !defined(_WIN32) && !defined(FITZEL_PLAYER)
// --- The Linux desktop entry ---------------------------------------------------
// An ELF binary has no icon inside it. The desktop finds a program's icon (in
// the menu, the dock, Alt+Tab) through a .desktop file whose name matches the
// window's app_id -- which the player sets to its own program name (main.cpp).
// So the export puts three things beside the game: the icon as a PNG, the
// .desktop file with the folder left open, and a script that fills the folder
// in and installs both for the user. A script and not the export itself,
// because the folder is only where the game is BUILT; where it ends up living
// is the player's business, and the entry has to name that place.

// `s` inside single quotes in a shell script.
std::string shellQuote(const std::string& s) {
    std::string q = "'";
    for (const char c : s) q += (c == '\'') ? std::string("'\\''") : std::string(1, c);
    return q + "'";
}

bool writeDesktopEntry(const std::filesystem::path& out, const std::string& game,
                       const std::string& name, const std::filesystem::path& iconSrc,
                       std::string& err) {
    namespace fs = std::filesystem;
    const std::vector<unsigned char> png = icoutil::pngIcon(iconSrc.generic_string(), 256, err);
    if (png.empty()) return false;
    {
        std::ofstream f(out / (game + ".png"), std::ios::binary);
        f.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        if (!f) { err = "could not write " + game + ".png"; return false; }
    }
    std::string oneLine = name;
    for (char& c : oneLine) if (c == '\n' || c == '\r') c = ' ';
    {
        std::ofstream f(out / (game + ".desktop"), std::ios::binary);
        f << "[Desktop Entry]\n"
             "Type=Application\n"
             "Name=" << oneLine << "\n"
             "Exec=@EXEC@\n"
             "Path=@DIR@\n"
             "Icon=" << game << "\n"
             "StartupWMClass=" << game << "\n"
             "Terminal=false\n"
             "Categories=Game;\n";
        if (!f) { err = "could not write " + game + ".desktop"; return false; }
    }
    const fs::path script = out / "install-desktop-entry.sh";
    {
        std::ofstream f(script, std::ios::binary);
        f << "#!/bin/sh\n"
             "# Puts this game into the desktop's application menu with its icon -- and\n"
             "# with it, its window gets that icon in the dock and in Alt+Tab. Run it once\n"
             "# from where the game lives; again after moving the folder.\n"
             "#   ./install-desktop-entry.sh            install (for this user)\n"
             "#   ./install-desktop-entry.sh --remove   take it out again\n"
             "set -e\n"
             "GAME=" << shellQuote(game) << "\n"
             "NAME=" << shellQuote(oneLine) << "\n"
             "DIR=$(cd \"$(dirname \"$0\")\" && pwd)\n"
             "DATA=${XDG_DATA_HOME:-$HOME/.local/share}\n"
             "APPS=$DATA/applications\n"
             "ICONS=$DATA/icons/hicolor/256x256/apps\n"
             "if [ \"$1\" = \"--remove\" ]; then\n"
             "    rm -f \"$APPS/$GAME.desktop\" \"$ICONS/$GAME.png\"\n"
             "    echo \"$NAME is out of the application menu.\"\n"
             "    exit 0\n"
             "fi\n"
             "mkdir -p \"$APPS\" \"$ICONS\"\n"
             "cp \"$DIR/$GAME.png\" \"$ICONS/$GAME.png\"\n"
             "# Exec takes the path quoted, with \\ \" ` $ escaped -- and every backslash\n"
             "# once more for the key file itself.\n"
             "EXEC=$(printf '%s/%s' \"$DIR\" \"$GAME\" | sed -e 's/[\\\\\"`$]/\\\\&/g' -e 's/\\\\/\\\\\\\\/g')\n"
             "while IFS= read -r line; do\n"
             "    case $line in\n"
             "        Exec=*) printf 'Exec=\"%s\"\\n' \"$EXEC\" ;;\n"
             "        Path=*) printf 'Path=%s\\n' \"$DIR\" ;;\n"
             "        *)      printf '%s\\n' \"$line\" ;;\n"
             "    esac\n"
             "done < \"$DIR/$GAME.desktop\" > \"$APPS/$GAME.desktop\"\n"
             "if command -v update-desktop-database >/dev/null 2>&1; then\n"
             "    update-desktop-database -q \"$APPS\" || true\n"
             "fi\n"
             "if command -v gtk-update-icon-cache >/dev/null 2>&1; then\n"
             "    gtk-update-icon-cache -q -t \"$DATA/icons/hicolor\" 2>/dev/null || true\n"
             "fi\n"
             "echo \"$NAME is in the application menu now.\"\n";
        if (!f) { err = "could not write install-desktop-entry.sh"; return false; }
    }
    std::error_code ec;
    fs::permissions(script, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec |
                                fs::perms::others_read | fs::perms::others_exec, ec);
    return true;
}
#endif

// --- A renamed game's old player ---------------------------------------------
// Exporting under a new exe name (Game Settings) into the same folder used to
// leave the old program beside the new one -- an older player that still
// starts, now on this export's archive and shaders, and draws them wrong: FIGHT
// CLUB, renamed stickmen, kept being started as fightclub, whose point lights
// no longer reached lit.frag (uPointPos had become a vec4) and its pub went
// black. So whatever an earlier export put there under another name goes, with
// its .desktop file and icon. The boot game.json names the program it was
// written for (`exe`); exports from before that key are known on Linux by the
// .desktop file they left beside their program. Returns the names removed.
std::vector<std::string> removeRenamedPlayers(const std::filesystem::path& out,
                                              const std::string& exe) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::set<std::string> old;
    {
        std::ifstream in(out / "game.json", std::ios::binary);
        try {
            const std::string named = nlohmann::json::parse(in).value("exe", std::string{});
            // A plain file name, never one of the export's own files.
            if (!named.empty() && fs::path(named).filename().string() == named &&
                named != "game.json" && named != "game.fpak")
                old.insert(named);
        } catch (const nlohmann::json::exception&) {}
    }
#ifndef _WIN32
    // The .desktop files this export writes (writeDesktopEntry): the folder is
    // left as @DIR@ and the window class is the program's own name.
    auto ours = [&](const std::string& stem) {
        std::ifstream in(out / (stem + ".desktop"), std::ios::binary);
        const std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return body.rfind("[Desktop Entry]\n", 0) == 0 &&
               body.find("\nExec=@EXEC@\n") != std::string::npos &&
               body.find("\nStartupWMClass=" + stem + "\n") != std::string::npos;
    };
    for (const auto& de : fs::directory_iterator(out, ec))
        if (de.path().extension() == ".desktop" && ours(de.path().stem().string()))
            old.insert(de.path().stem().string());
#endif
    std::vector<std::string> removed;
    for (const std::string& name : old) {
        if (name == exe || !fs::is_regular_file(out / name, ec)) continue;
        if (!fs::remove(out / name, ec)) continue;
        removed.push_back(name);
#ifndef _WIN32
        if (ours(name)) {
            fs::remove(out / (name + ".desktop"), ec);
            fs::remove(out / (name + ".png"), ec);
        }
#endif
    }
    return removed;
}
} // namespace

void exportGame(Context& ctx, const std::string& outDir, ExportTarget target) {
    namespace fs = std::filesystem;
    const bool web = target == ExportTarget::Web;
    if (ctx.currentProject.empty()) {
        ctx.exportStatus = "Save the project first.";
        return;
    }
    std::error_code ec;
    const fs::path exeDir  = fs::current_path();
    const fs::path out     = fs::path(outDir);
    const fs::path projDir = fs::path(ctx.currentProject).parent_path();
    fs::create_directories(out, ec);
    // Per-project game settings drive the export: exe name, splash, start scene
    // and which scenes to bundle. Empty fields fall back to today's behaviour.
    const game::Settings gs = game::load(projDir.generic_string());
    const std::string game =
        !gs.exeName.empty()  ? gs.exeName
        : ctx.projNameBuf[0] ? std::string(ctx.projNameBuf)
                             : std::string("game");
    const auto rec = fs::copy_options::recursive |
                     fs::copy_options::overwrite_existing;
    const bool csGame = fs::exists(projDir / "Assembly-CSharp.csproj", ec);
    // The browser's .NET for a C# game: the runtime and Fitzel.dll compiled
    // for it (sandbox/dotnet/Fitzel.Web), which web/build-web.bat publishes
    // into web/_framework/ beside the player. Loose next to the page, like the
    // player: the browser fetches it file by file.
    const fs::path webFramework = exeDir / "web" / "_framework";
    const bool     webDotnet    = web && csGame && fs::exists(webFramework / "dotnet.js", ec);
    // The browser's player: compiled once by web/build-web.bat, which puts it
    // and the page around it into web/ next to the editor. The same two files
    // serve every game, as player.exe does; only index.html learns the title.
    if (web) {
        const fs::path webDir = exeDir / "web";
#ifdef _WIN32
        const char* webHint = "web\\build-web.bat";
#else
        const char* webHint = "web/build-web.sh";
#endif
        const char* files[] = {"player.js", "player.wasm", "fitzel-coi.js", "serve.py"};
        for (const char* f : files) {
            if (!fs::exists(webDir / f, ec) || !fs::exists(webDir / "index.html", ec)) {
                ctx.exportStatus =
                    "The web player is missing (" + (webDir / f).generic_string() +
                    ") - run " + webHint + " once and export again.";
                std::fprintf(stderr, "[Fitzel] %s\n", ctx.exportStatus.c_str());
                return;
            }
            fs::copy_file(webDir / f, out / f, fs::copy_options::overwrite_existing, ec);
        }
        std::ifstream in(webDir / "index.html", std::ios::binary);
        std::string page((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string title = !gs.productName.empty() ? gs.productName : game;
        std::string esc;
        for (const char ch : title) {
            if (ch == '<') esc += "&lt;";
            else if (ch == '>') esc += "&gt;";
            else if (ch == '&') esc += "&amp;";
            else esc += ch;
        }
        for (std::size_t at = page.find("%TITLE%"); at != std::string::npos;
             at = page.find("%TITLE%", at + esc.size()))
            page.replace(at, 7, esc);
        // The game's loading screen (Game Settings > Loading screen) dresses the
        // page as well: its colours, and the panel where its bar is. A game that
        // never set one keeps the page's own look -- the struct's defaults are
        // the desktop screen's, not the page's.
        std::string style;
        {
            bool styled = false;
            std::ifstream gjIn(projDir / "game.json", std::ios::binary);
            try {
                const nlohmann::json gj = nlohmann::json::parse(gjIn);
                styled = gj.contains("loading") && gj["loading"].is_object();
            } catch (const nlohmann::json::exception&) {}
            if (styled) {
                auto css = [](const glm::vec3& c) {
                    const glm::ivec3 b = glm::ivec3(glm::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f);
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "#%02x%02x%02x", b.r, b.g, b.b);
                    return std::string(buf);
                };
                const auto& L = gs.loading;
                style = ":root { --bg: " + css(L.back) + "; --fg: " + css(L.textColor) +
                        "; --accent: " + css(L.barColor) + "; --track: " + css(L.barBack) + "; }";
                if (L.barAt != loadingscreen::BarAt::Center)
                    style += std::string(" #shade { align-items: ") +
                             (L.barAt == loadingscreen::BarAt::Top ? "flex-start" : "flex-end") +
                             "; padding: 7vh 0; box-sizing: border-box; }";
            }
        }
        if (const std::size_t at = page.find("/*%STYLE%*/"); at != std::string::npos)
            page.replace(at, 11, style);
        // A C# game: the page starts .NET beside the engine.
        if (const std::size_t at = page.find("/*%DOTNET%*/false"); at != std::string::npos && webDotnet)
            page.replace(at, 17, "true");
        std::ofstream(out / "index.html", std::ios::binary) << page;
        // Replaced whole, never merged: its file names carry their hashes, and
        // a previous export's would stay beside them.
        fs::remove_all(out / "_framework", ec);
        if (webDotnet) fs::copy(webFramework, out / "_framework", rec, ec);
    }

    // Ship the editor-free player, not the editor itself. It lives next to the
    // editor in the same bin/ dir; if it's missing (player target not built),
    // stop with a clear message rather than shipping a broken export. The
    // player is this platform's own: a Linux editor exports a Linux game.
#ifdef _WIN32
    const std::string exeSuffix = ".exe";
    const char*       buildHint = "build-release.bat";
#else
    const std::string exeSuffix;
    const char*       buildHint = "build-linux.sh";
#endif
    const fs::path player = exeDir / ("player" + exeSuffix);
    std::string renamedNote;
    if (!web)
        for (const std::string& old : removeRenamedPlayers(out, game + exeSuffix))
            renamedNote += " - removed the old player " + old + " (the game is " + game +
                           exeSuffix + " now)";
    if (web) {
        // (the browser's player went in above)
    } else if (!fs::exists(player, ec)) {
        ctx.exportStatus = player.filename().string() +
                           " not found next to the editor - build the 'player' target (" +
                           buildHint + " builds both) and export again.";
        std::fprintf(stderr, "[Fitzel] %s\n", ctx.exportStatus.c_str());
        return;
    } else {
        fs::copy_file(player, out / (game + exeSuffix),
                      fs::copy_options::overwrite_existing, ec);
#ifndef _WIN32
        // A game that has lost its x bit on the way does not start by a double click.
        std::error_code pec;
        fs::permissions(out / game,
                        fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                        fs::perm_options::add, pec);
#endif
    }
    fs::copy(exeDir / "assets", out / "assets", rec, ec);
    // The third-party licence notices, as a loose file beside the exe. Every
    // library in the engine is permissive, and permissive still means their
    // copyright notice travels with the binary -- so this ships whether or not
    // anyone remembers it. Not inside the archive: a notice that needs the game
    // to open it is not a notice.
    {
        std::error_code lec;
        const fs::path notices = exeDir / "third-party-licenses.md";
        if (fs::exists(notices, lec))
            fs::copy_file(notices, out / "third-party-licenses.md",
                          fs::copy_options::overwrite_existing, lec);
        else
            std::fprintf(stderr, "[Fitzel] third-party-licenses.md is missing "
                                 "next to the editor -- the export ships "
                                 "without its licence notices\n");
    }

    // The boot scene: the configured start scene, else the project's default
    // (<project>.fitzel). Always bundled, whatever the export-scene selection is.
    const std::string bootScene =
        !gs.startScene.empty() ? gs.startScene : projDir.filename().string();

    // Content: the whole library, or -- with "export only used assets" -- just
    // the models/textures the project actually references.
    if (gs.trimAssets || web)   // the web always trims: it is all downloaded
        copyUsedContent(ctx, out, projDir, gs, bootScene, ec, web);
    else
        fs::copy(ctx.contentRoot, out / "content", rec, ec);
    // The project, minus what only its author needs: anything hidden (a .git
    // with its LFS store is as big as the game itself, .vscode, .gitattributes)
    // and the recorder's takes and videos, which the player cannot play.
    {
        std::error_code e2;
        const fs::path dst = out / "project";
        fs::create_directories(dst, e2);
        for (fs::recursive_directory_iterator it(projDir, e2), end; it != end; it.increment(e2)) {
            if (e2) break;
            const std::string name = it->path().filename().string();
            if ((!name.empty() && name[0] == '.') ||
                (it.depth() == 0 && name == "recordings")) {
                it.disable_recursion_pending();
                continue;
            }
            const fs::path to = dst / fs::relative(it->path(), projDir, e2);
            if (it->is_directory(e2)) fs::create_directories(to, e2);
            else fs::copy_file(it->path(), to, fs::copy_options::overwrite_existing, e2);
        }
    }

    // The retargeting tool's sidecars (Retarget.hpp) -- a character's untouched
    // original and the recipe of its clips -- are editor material: the game
    // plays the .glb they were baked into, and an original is as big as it.
    {
        std::error_code e2;
        std::vector<fs::path> editorOnly;
        for (fs::recursive_directory_iterator it(out / "project", e2), end; it != end; it.increment(e2)) {
            if (e2) break;
            const std::string ext = lowerCopy(it->path().extension().string());
            if ((ext == ".orig" || ext == ".retarget") && it->is_regular_file(e2)) editorOnly.push_back(it->path());
        }
        for (const fs::path& p : editorOnly) fs::remove(p, e2);
    }

    // C# scripts ship compiled: the game's assembly, not the sources, the
    // solution around them or the build's leftovers -- and the engine's half
    // (dotnet/Fitzel.dll) loose beside the exe, where .NET is started from, not
    // in the archive. The player's machine needs the .NET 10 runtime; a
    // browser gets its own beside the page (_framework/, above).
    std::string csNote;
    if (csGame) {
        std::error_code e2;
        const fs::path proj = out / "project";
        std::vector<fs::path> gone;
        for (fs::recursive_directory_iterator it(proj, e2), end; it != end; it.increment(e2)) {
            if (e2) break;
            const std::string ext = lowerCopy(it->path().extension().string());
            if ((ext == ".cs" || ext == ".sln" || ext == ".csproj") && it->is_regular_file(e2))
                gone.push_back(it->path());
        }
        for (const fs::path& g : gone) fs::remove(g, e2);
        for (const char* f : {"Directory.Build.props", ".gitignore", "Library/Fitzel.dll", "Library/Fitzel.xml",
                              "Library/ScriptAssemblies/Assembly-CSharp.pdb"})
            fs::remove(proj / f, e2);
        fs::remove_all(proj / ".vs", e2);
        fs::remove_all(proj / "Library" / "obj", e2);
        if (!fs::exists(proj / "Library" / "ScriptAssemblies" / "Assembly-CSharp.dll", e2))
            csNote += " - C# scripts are not built, they will not run";
        if (web) {
#ifdef _WIN32
            const char* frameworkHint = "web\\build-web.bat";
#else
            const char* frameworkHint = "web/build-web.sh";
#endif
            if (webDotnet)
                csNote += " - C# scripts run on .NET's WebAssembly runtime (_framework/)";
            else
                csNote += std::string(" - the web player has no .NET runtime (") +
                          webFramework.generic_string() + ") - run " + frameworkHint +
                          " with the .NET SDK installed: C# scripts will not run";
        } else if (fs::exists(exeDir / "dotnet" / "Fitzel.dll", e2)) {
            fs::copy(exeDir / "dotnet", out / "dotnet", rec, e2);
            // The C# editor's language service is the editor's, not the game's.
            for (const char* f : {"Fitzel.LanguageServer.dll", "Fitzel.LanguageServer.pdb",
                                  "Fitzel.LanguageServer.deps.json", "Fitzel.LanguageServer.runtimeconfig.json"})
                fs::remove(out / "dotnet" / f, e2);
            csNote += " - C# scripts need the .NET 10 runtime on the player's machine";
        } else {
            csNote += " - dotnet/Fitzel.dll is missing next to the editor: C# scripts will not run";
        }
    }

    // Optional scene filter: with an explicit export list, drop every other
    // .fitzel from the copied project (materials/models/scripts stay shared). An
    // empty list means "all scenes", so nothing is removed.
    if (!gs.exportScenes.empty()) {
        std::error_code e2;
        for (const auto& de : fs::directory_iterator(out / "project", e2)) {
            if (de.path().extension() != ".fitzel") continue;
            const std::string stem = de.path().stem().string();
            const bool keep = stem == bootScene ||
                std::find(gs.exportScenes.begin(), gs.exportScenes.end(), stem) !=
                    gs.exportScenes.end() ||
                std::find(gs.sceneOrder.begin(), gs.sceneOrder.end(), stem) !=
                    gs.sceneOrder.end();
            if (!keep) {
                fs::remove(de.path(), e2);
                fs::remove(de.path().string() + ".meta", e2); // ignore if absent
            }
        }
    }

    // A custom splash overrides the engine default the player loads from
    // assets/splash.png.
    if (!gs.splash.empty()) {
        const fs::path src = projDir / gs.splash;
        if (fs::exists(src, ec))
            fs::copy_file(src, out / "assets" / "splash.png",
                          fs::copy_options::overwrite_existing, ec);
    }

    // Everything the game reads goes into one encrypted archive, and the folders
    // it came from are removed. That is the whole content protection: what ships
    // is an exe, a boot game.json and a blob -- not a browsable art library.
    // The player mounts the archive at startup and reads through it; with the
    // switch off the same export ships as loose folders.
    //
    // The web always packs: the page hands the player one file, and a browser
    // has no folder of loose files to fall back to. Before that its pictures
    // go down to the game's web texture budget, and the engine's sound library
    // to a minute per loop (the project's own sounds and music stay as they
    // are -- a cut song is a broken song).
    std::string shrunk;
#ifndef FITZEL_PLAYER
    if (web) {
        auto mb = [](std::uintmax_t b) { return std::to_string(b / (1024 * 1024)); };
        if (gs.webTextureSize > 0) {
            webbudget::Report tr;
            for (const char* dir : {"content", "project", "assets"})
                tr += webbudget::shrinkImages(out / dir, gs.webTextureSize);
            if (tr.shrunk > 0)
                shrunk += " - " + std::to_string(tr.shrunk) + " textures shrunk to " +
                          std::to_string(gs.webTextureSize) + " (" + mb(tr.before) +
                          " -> " + mb(tr.after) + " MB)";
        }
        const webbudget::Report sr =
            webbudget::shrinkSounds(out / "content" / "sounds", 60.0f);
        if (sr.shrunk > 0)
            shrunk += " - " + std::to_string(sr.shrunk) + " sounds shrunk (" +
                      mb(sr.before) + " -> " + mb(sr.after) + " MB)";
    }
#endif
    std::string packed;
    if (gs.packContent || web) {
        const fs::path archive = out / "game.fpak";
        fs::remove(archive, ec); // never fold a previous export's archive in
        const fitzel::pak::WriteResult r = fitzel::pak::write(
            out, archive, [](const std::string& rel) {
                // Only the three content roots. The exe, the boot game.json and
                // the archive itself have to stay readable on disk.
                return !(rel.rfind("content/", 0) == 0 ||
                         rel.rfind("project/", 0) == 0 ||
                         rel.rfind("assets/", 0) == 0);
            });
        if (!r.ok) {
            ctx.exportStatus = "Packing failed: " + r.error;
            std::fprintf(stderr, "[Fitzel] %s\n", ctx.exportStatus.c_str());
            return;
        }
        std::error_code rec;
        for (const char* dir : {"content", "project", "assets"})
            fs::remove_all(out / dir, rec);
        packed = " (" + std::to_string(r.files) + " files packed)";
        // Said every time: the default key is in the public source, so an
        // archive sealed with it keeps nothing from anyone who has the source.
        if (fitzel::pak::usesDefaultKey())
            packed += " -- sealed with the PUBLIC default key; set FITZEL_PAK_KEY_HEX "
                      "for a private build";
    }

    nlohmann::json gj;
    gj["project"]    = "project";
    // In the browser the canvas already fills the page; taking over the screen
    // as well is the player's call (F11), not the game's on the first click.
    gj["fullscreen"] = !web;
    gj["startScene"] = gs.startScene; // "" => player uses the default scene
    // The graphics API (Game Settings > Graphics); a browser only has WebGL.
    gj["renderer"]   = web ? std::string("opengl") : gs.renderer;
    // The program this export is for, so a later one under another name can
    // take it away (removeRenamedPlayers).
    if (!web) gj["exe"] = game + exeSuffix;
    std::ofstream(out / "game.json") << gj.dump(2);

    if (web) {
        // The loading page shows the game's splash while game.fpak arrives --
        // loose, because the archive is what it is waiting for.
        const fs::path splash =
            !gs.splash.empty()             ? projDir / gs.splash
            : !gs.loading.background.empty() ? projDir / gs.loading.background
                                           : exeDir / "assets" / "splash.png";
        std::error_code se;
        if (fs::exists(splash, se))
            fs::copy_file(splash, out / "splash.png",
                          fs::copy_options::overwrite_existing, se);
        std::ofstream(out / "HOSTING.txt")
            << "This folder is the game, ready for a web server.\n\n"
               "Upload all of it. The page must be opened over https:// (or from\n"
               "localhost), never as a file. Try it locally with\n\n"
               "    python serve.py\n\n"
               "and open http://localhost:8000 .\n\n"
               "The engine runs on several threads, which browsers allow only on a\n"
               "page that is 'cross-origin isolated'. Best: have the server send\n"
               "    Cross-Origin-Opener-Policy: same-origin\n"
               "    Cross-Origin-Embedder-Policy: require-corp\n"
               "for these files. Where that is not possible (GitHub Pages, plain web\n"
               "space), fitzel-coi.js does it from inside the browser; the page\n"
               "reloads once the first time. On itch.io tick 'SharedArrayBuffer\n"
               "support' in the embed options.\n\n"
               "game.fpak is large. A server that compresses it (gzip/brotli)\n"
               "makes the download noticeably smaller.\n";
    }

    // Branding, last -- and in this order. The icon goes into the exe before the
    // setup is built, because the setup packs that exe; doing it the other way
    // round produces an installer that carefully delivers an unbranded game.
    //
    // Neither step can fail the export. An icon that could not be scaled or a
    // missing setup compiler leaves a folder that runs perfectly well, and
    // throwing away a ten-minute export over the picture on the exe would be a
    // worse outcome than shipping it with the default one and saying so.
    std::string extra;
#ifndef FITZEL_PLAYER
    std::vector<unsigned char> ico;
    // Reported in EVERY case, including the boring one. Saying nothing when no
    // icon is set makes "I forgot to press Save" and "the icon does not work"
    // produce byte-identical output -- a finished export and an exe wearing the
    // Windows default -- with nothing to tell them apart afterwards short of
    // opening game.json by hand.
    const fs::path exportedExe = out / (game + exeSuffix);
    if (web) {
        // No exe to brand and nothing to install: the folder is the release.
#ifndef _WIN32
    } else {
        // An ELF binary has no icon resource: Linux finds a program's icon
        // through a .desktop file (writeDesktopEntry). Without an icon of the
        // game's own it wears Fitzel's, rather than no icon at all.
        std::string derr;
        const fs::path iconSrc = gs.icon.empty() ? exeDir / "assets" / "fitzel.png"
                                                 : projDir / gs.icon;
        const std::string name = !gs.productName.empty() ? gs.productName : game;
        if (writeDesktopEntry(out, game, name, iconSrc, derr)) {
            extra += std::string(" - desktop entry: run install-desktop-entry.sh") +
                     (gs.icon.empty() ? " (no icon set: Fitzel's)" : "");
        } else {
            extra += " - no desktop entry: " + derr;
            std::fprintf(stderr, "[Fitzel] desktop entry: %s\n", derr.c_str());
        }
    }
    (void)exportedExe;
#else
    } else if (gs.icon.empty()) {
        extra += " - no icon set (Game Settings > Icon, then Save)";
        std::fprintf(stderr, "[Fitzel] icon: none set in %s -- the exe keeps the "
                             "Windows default\n",
                     (projDir / "game.json").generic_string().c_str());
    } else {
        std::string    ierr;
        const fs::path iconSrc = projDir / gs.icon;
        ico = icoutil::fromImage(iconSrc.generic_string(), ierr);
        if (ico.empty() || !icoutil::embed(exportedExe.generic_string(), ico, ierr)) {
            extra += " - icon skipped: " + ierr;
            std::fprintf(stderr, "[Fitzel] icon: %s\n", ierr.c_str());
        } else {
            extra += " - icon: " + gs.icon;
            std::fprintf(stderr, "[Fitzel] icon: %s -> %s\n",
                         iconSrc.generic_string().c_str(),
                         exportedExe.generic_string().c_str());
        }
    }
#endif
#ifndef _WIN32
    if (gs.makeInstaller && !web) extra += " - no setup (Windows exports only)";
#else
    if (gs.makeInstaller && !web) {
        installer::Info info;
        info.name      = !gs.productName.empty() ? gs.productName : game;
        info.exeName   = game + exeSuffix;
        info.version   = gs.version;
        info.publisher = gs.publisher;
        std::string setup, serr;
        if (installer::build(out.generic_string(), info, ico, setup, serr)) {
            extra += " - setup: " + setup;
        } else {
            extra += " - no setup: " + serr;
            std::fprintf(stderr, "[Fitzel] installer: %s\n", serr.c_str());
        }
    }
#endif
#endif

    ctx.exportStatus = ec ? ("Export finished with warnings: " + ec.message())
                          : ("Exported to " + out.generic_string() + packed);
    ctx.exportStatus += shrunk + csNote + renamedNote + extra;
    std::fprintf(stderr, "[Fitzel] %s\n", ctx.exportStatus.c_str());
}

bool openProjectFolder(Context& ctx, const std::string& folder) {
    const std::string scene = sceneFileIn(folder);
    if (!fitzel::vfs::exists(scene)) return false;
    ctx.assetDb.mountProject(folder);
    ctx.assetDb.refresh();
    loadProjectMaterials(ctx, matsDirIn(folder));
    if (!loadScene(ctx, scene)) return false;
    ctx.currentProject = scene;
    std::snprintf(ctx.projNameBuf, ctx.projNameBufSize, "%s",
                  std::filesystem::path(folder).filename().string().c_str());
    rememberProject(ctx, folder);
    return true;
}

void newProject(Context& ctx) {
    ctx.entities.clear();
    ctx.clearModels();
    ctx.materials.clear();
    ctx.seedDefaultMaterials();
    ctx.matSel = 0;
    ctx.currentProject.clear();
    ctx.projNameBuf[0] = '\0';
    ctx.assetDb.unmountProjects();
    ctx.assetDb.refresh();
    // The world, not only the objects: loaded the way a scene file is, from the
    // settings an untouched editor has, and finished the way every load is
    // (the Sun, the id counter, the host's after-load pass).
    if (ctx.readSettings && ctx.blankSettings) ctx.readSettings(*ctx.blankSettings);
    finalizeSceneLoad(ctx, -1);
}

std::vector<std::pair<std::string, std::string>>
listScenesIn(const std::string& folder) {
    std::vector<std::pair<std::string, std::string>> out;
    if (folder.empty()) return out;
    for (const std::string& f : fitzel::vfs::listFiles(folder, false)) {
        const std::filesystem::path p(f);
        if (p.extension() == ".fitzel") out.push_back({p.stem().string(), f});
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool loadSceneFile(Context& ctx, const std::string& scenePath) {
    if (scenePath.empty() || !fitzel::vfs::exists(scenePath)) return false;
    if (!loadScene(ctx, scenePath)) return false;
    ctx.currentProject = scenePath;
    return true;
}

std::string newSceneInProject(Context& ctx, const std::string& folder,
                              const std::string& name) {
    if (folder.empty() || name.empty()) return {};
    const std::string path = folder + "/" + safeName(name) + ".fitzel";
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) return {}; // never clobber an existing scene
    // Fresh scene: clear entities + runtime models, keep the project's materials
    // and mounted assets (scenes share them). One Sun, like a brand-new project.
    // The current world settings (terrain, environment, road) are captured into the
    // new file by saveScene, so a new scene starts from the world you're looking at.
    ctx.entities.clear();
    ctx.clearModels();
    ctx.entityCounter = 0;
    Entity sun;
    sun.type = EntityType::Sun; sun.name = "Sun"; sun.id = ctx.entityCounter++;
    sun.components.items.push_back(std::make_unique<SunComponent>());
    ctx.entities.push_back(std::move(sun));
    ctx.sel.clear();
    saveScene(ctx, path);
    ctx.currentProject = path;
    return path;
}

std::string renameScene(Context& ctx, const std::string& scenePath,
                        const std::string& newName) {
    if (scenePath.empty() || newName.empty()) return {};
    namespace fs = std::filesystem;
    const fs::path src(scenePath);
    const fs::path dst = src.parent_path() / (safeName(newName) + ".fitzel");
    std::error_code ec;
    if (dst == src) return src.generic_string();      // no-op rename
    if (fs::exists(dst, ec)) return {};               // target name already taken
    fs::rename(src, dst, ec);
    if (ec) return {};
    // Carry a .meta sidecar along if one exists (scenes have none today; be safe).
    if (fs::exists(src.string() + ".meta", ec))
        fs::rename(src.string() + ".meta", dst.string() + ".meta", ec);
    const std::string dstStr = dst.generic_string();
    if (ctx.currentProject == scenePath) ctx.currentProject = dstStr;
    return dstStr;
}

bool deleteSceneFile(const std::string& scenePath) {
    if (scenePath.empty()) return false;
    std::error_code ec;
    std::filesystem::remove(scenePath + ".meta", ec); // ignore if absent
    return std::filesystem::remove(scenePath, ec);
}

bool mergeSceneSettings(const std::string& scenePath, const nlohmann::json& keys) {
    if (scenePath.empty() || !keys.is_object()) return false;
    nlohmann::json j;
    {
        std::ifstream f(scenePath);
        if (!f) return false;
        try { f >> j; } catch (const nlohmann::json::exception&) { return false; }
    }
    if (!j.is_object()) return false; // not a v3 scene (old text format)
    if (!j.contains("settings") || !j["settings"].is_object())
        j["settings"] = nlohmann::json::object();
    for (const auto& [k, v] : keys.items()) j["settings"][k] = v;
    std::ofstream out(scenePath);
    if (!out) return false;
    out << j.dump(2) << '\n';
    return static_cast<bool>(out);
}

} // namespace projectio
