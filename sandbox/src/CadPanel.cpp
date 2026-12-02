#include "CadPanel.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <unordered_map>

#include <imgui.h>

#include "CadIcons.hpp"
#include "Command.hpp"
#include "Document.hpp"
#include "Export3mf.hpp"
#include "Modifiers.hpp"
#include "Pictogram.hpp"
#include "SceneGraph.hpp"
#include "Selection.hpp"
#include "UiStyle.hpp"

namespace cadui {

using namespace cad;
using cadicon::Icon;

namespace {

const ImVec4 kErrCol(1.0f, 0.45f, 0.40f, 1.0f);
const ImVec4 kWarnCol(1.0f, 0.78f, 0.35f, 1.0f);

std::uint64_t freshRevision() {
    static std::mt19937_64 rng(static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    return rng() | 1u;
}

// A number, with its unit or without ("12.5", "-3", "10 mm", "45 deg"): its
// value as written, the unit as written (empty for none) and that unit's size
// in the base unit (mm, deg).
bool plainNumber(const std::string& s, double& v, std::string& unit, double& scale) {
    const char* b = s.c_str();
    while (*b == ' ') ++b;
    if (!*b) return false;
    char* e = nullptr;
    v = std::strtod(b, &e);
    if (e == b) return false;
    while (*e == ' ') ++e;
    unit.clear();
    scale = 1.0;
    const char* u = e;
    while (std::isalpha(static_cast<unsigned char>(*e))) ++e;
    if (e != u) {
        unit.assign(u, static_cast<std::size_t>(e - u));
        Unit kind;
        if (!unitOf(unit, kind, scale)) return false;
    }
    while (*e == ' ') ++e;
    return *e == '\0';
}

std::string stepped(double v, const std::string& unit) {
    return formatNumber(std::abs(v) < 1e-9 ? 0.0 : v) + (unit.empty() ? std::string() : " " + unit);
}

ImU32 col(const glm::vec3& c, float a = 1.0f, float k = 1.0f) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(std::min(1.0f, c.r * k), std::min(1.0f, c.g * k), std::min(1.0f, c.b * k), a));
}

// Text into a std::string through ImGui's char buffer.
bool inputString(const char* id, std::string& s, float width, ImGuiInputTextFlags flags = 0, const char* hint = nullptr) {
    char buf[256];
    std::snprintf(buf, sizeof buf, "%s", s.c_str());
    ImGui::SetNextItemWidth(width);
    const bool ch = hint ? ImGui::InputTextWithHint(id, hint, buf, sizeof buf, flags) : ImGui::InputText(id, buf, sizeof buf, flags);
    if (!ch) return false;
    s = buf;
    return true;
}

// A label up to its "##".
const char* labelEnd(const char* label) {
    const char* e = std::strstr(label, "##");
    return e ? e : label + std::strlen(label);
}

Icon kindIcon(FeatureKind k) {
    switch (k) {
    case FeatureKind::Sketch:   return Icon::Sketch;
    case FeatureKind::Extrude:  return Icon::Extrude;
    case FeatureKind::Revolve:  return Icon::Revolve;
    case FeatureKind::Box:      return Icon::Box;
    case FeatureKind::Cylinder: return Icon::Cylinder;
    case FeatureKind::Sphere:   return Icon::Sphere;
    case FeatureKind::Torus:    return Icon::Torus;
    case FeatureKind::Hole:     return Icon::Hole;
    case FeatureKind::Shell:    return Icon::Shell;
    case FeatureKind::Pattern:  return Icon::Pattern;
    case FeatureKind::Mirror:   return Icon::Mirror;
    }
    return Icon::Box;
}

glm::vec3 kindColor(FeatureKind k) {
    switch (k) {
    case FeatureKind::Sketch:   return {0.55f, 0.75f, 0.95f};
    case FeatureKind::Extrude:
    case FeatureKind::Revolve:  return {0.95f, 0.70f, 0.35f};
    case FeatureKind::Hole:
    case FeatureKind::Shell:    return {0.85f, 0.55f, 0.55f};
    case FeatureKind::Pattern:
    case FeatureKind::Mirror:   return {0.65f, 0.85f, 0.55f};
    default:                    return {0.80f, 0.70f, 0.95f};
    }
}

bool makesSolid(FeatureKind k) {
    return k == FeatureKind::Extrude || k == FeatureKind::Revolve || k == FeatureKind::Box ||
           k == FeatureKind::Cylinder || k == FeatureKind::Sphere || k == FeatureKind::Torus || k == FeatureKind::Hole;
}

// The sizes: the tools a little larger than a field, the small ones a field.
float toolSize() { return std::round(ImGui::GetFrameHeight() * 1.25f); }
float smallSize() { return ImGui::GetFrameHeight(); }
// Room between two groups of buttons.
void groupGap() { ImGui::SameLine(0.0f, std::round(ImGui::GetFontSize() * 0.7f)); }

// The row every number in the window is: [-] text [+] label, no drags. A
// number (with its unit or without) gets the steps -- `step` in the base unit
// (mm, deg), or in the unit it is written in when `writtenUnit` -- an
// expression only the field. `trailing`: room left on the right of the row.
bool numberRow(const char* label, std::string& text, double step, bool writtenUnit, const char* tip, float trailing,
               float labelW = 0.0f) {
    bool ch = false;
    double v = 0.0, scale = 1.0;
    std::string unit;
    const bool plain = plainNumber(text, v, unit, scale);
    const double st = writtenUnit ? step : step / scale;
    const float em = ImGui::GetFontSize();
    const float bw = ImGui::GetFrameHeight();
    const char* end = labelEnd(label);
    // The labels a column: every field in a pane as wide as the next, unless
    // its label is longer than the column.
    const float own = ImGui::CalcTextSize(label, end).x + em * 0.6f;
    const float column = std::min(std::max(own, labelW > 0.0f ? labelW : 7.5f * em), 11.0f * em);
    const float field = std::max(ImGui::GetContentRegionAvail().x - column - 2.0f * (bw + 2.0f) - trailing, 4.0f * em);
    ImGui::BeginDisabled(!plain);
    if (ImGui::Button("-", ImVec2(bw, 0.0f))) {
        text = stepped(v - st, unit);
        ch = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 2.0f);
    if (inputString("##e", text, field)) ch = true;
    if (tip) ImGui::SetItemTooltip("%s", tip);
    ImGui::SameLine(0.0f, 2.0f);
    ImGui::BeginDisabled(!plain);
    if (ImGui::Button("+", ImVec2(bw, 0.0f))) {
        text = stepped(v + st, unit);
        ch = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextUnformatted(label, end);
    if (tip) ImGui::SetItemTooltip("%s", tip);
    return ch;
}

// X, Y or Z: the letters are the axes' own names, in the viewport's colours.
bool axisChoice(const char* id, int& v, const char* what) {
    static const ImVec4 kAxis[3] = {{0.95f, 0.42f, 0.40f, 1.0f}, {0.55f, 0.85f, 0.40f, 1.0f}, {0.45f, 0.62f, 1.0f, 1.0f}};
    static const char* kName[3] = {"X", "Y", "Z"};
    ImGui::PushID(id);
    bool ch = false;
    const float s = smallSize();
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine(0.0f, 2.0f);
        const bool on = v == i;
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.92f, 0.67f, 0.25f, 0.28f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.92f, 0.67f, 0.25f, 0.40f));
        }
        ImGui::PushStyleColor(ImGuiCol_Text, kAxis[i]);
        if (ImGui::Button(kName[i], ImVec2(s, s)) && !on) {
            v = i;
            ch = true;
        }
        ImGui::PopStyleColor(on ? 3 : 1);
        ImGui::SetItemTooltip("%s %s", what, kName[i]);
    }
    ImGui::PopID();
    return ch;
}

// The material a body got from its colour ("Part #5C9EDB"), as against one
// picked for it in the scene -- which a rebuild must leave alone.
bool autoMaterial(const std::vector<MaterialDef>& mats, const fitzel::AssetId& id) {
    for (const MaterialDef& m : mats)
        if (m.assetId == id) return m.name.rfind("Part #", 0) == 0;
    return true;
}

// `from`'s component of type T into `to`, in place of `to`'s own.
template <class T>
void take(Entity& to, const Entity& from) {
    const T* src = from.components.get<T>();
    if (!src) return;
    for (auto& c : to.components.items)
        if (dynamic_cast<T*>(c.get())) {
            c = src->clone();
            return;
        }
    to.components.items.push_back(src->clone());
}

// A rebuilt part written into the objects that show it, as one undo step: the
// root and the bodies that stay are the same objects (ids, place in the
// hierarchy, children, selection); a body the design lost goes, a new one
// comes.
class UpdatePartCmd : public Command {
public:
    UpdatePartCmd(const Document& d, std::vector<Entity> before, std::vector<Entity> after,
                  const std::vector<int>& gone, std::vector<Entity> added)
        : m_mod(std::move(before), std::move(after), "Parametric design"), m_del(d, gone),
          m_add(std::move(added), "Parametric design") {}
    void redo(Document& d) override {
        m_mod.redo(d);
        m_del.redo(d);
        m_add.redo(d);
    }
    void undo(Document& d) override {
        m_add.undo(d);
        m_del.undo(d);
        m_mod.undo(d);
    }
    const char* name() const override { return "Parametric design"; }

private:
    ModifyEntitiesCmd m_mod;
    DeleteEntitiesCmd m_del;
    AddEntitiesCmd    m_add;
};

} // namespace

// --- Jobs -------------------------------------------------------------------------------

struct CadTool::Job {
    Design design;
    Build  build;
    int    quality = 1;
    std::uint64_t gen = 0;
    std::atomic<bool> done{false};
    bool   ok = false;
    std::string err;
    std::vector<SolidMesh> meshes;
    double ms = 0.0;
};

CadTool::CadTool(Deps d) : m_d(std::move(d)) {
    m_design = starter();
    m_build = rebuild(m_design);
}

CadTool::~CadTool() {
    m_cancel = true;
    if (m_worker.joinable()) m_worker.join();
}

bool CadTool::idle() const {
    std::lock_guard<std::mutex> lk(m_jobMutex);
    return !m_job && !m_wantPush;
}

void CadTool::startJob(int quality) {
    if (m_worker.joinable()) {
        m_cancel = true;
        m_worker.join();
    }
    m_cancel = false;
    auto job = std::make_unique<Job>();
    job->design = m_design;
    job->build = m_build;
    job->quality = quality;
    job->gen = m_generation;
    Job* j = job.get();
    {
        std::lock_guard<std::mutex> lk(m_jobMutex);
        m_job = std::move(job);
    }
    m_worker = std::thread([this, j] {
        const auto t0 = std::chrono::steady_clock::now();
        j->ok = meshBodies(j->design, j->build, j->quality, j->meshes, j->err, &m_cancel);
        j->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        j->done = true;
    });
}

void CadTool::pollJob() {
    std::unique_ptr<Job> job;
    {
        std::lock_guard<std::mutex> lk(m_jobMutex);
        if (!m_job || !m_job->done.load()) return;
        job = std::move(m_job);
    }
    if (m_worker.joinable()) m_worker.join();
    if (job->gen != m_generation || job->err == "cancelled") return;
    m_meshes = std::move(job->meshes);
    m_meshQuality = job->quality;
    m_meshGen = job->gen;
    m_creaseGen = ~0ull;   // the draft and the fine mesh of one change share its generation
    if (!job->ok && !job->err.empty()) m_message = job->err;
    // The draft is in: now the design's own quality.
    if (job->quality < m_design.quality) startJob(m_design.quality);
}

void CadTool::changed() {
    ++m_generation;
    m_build = rebuild(m_design);
    m_wantPush = m_liveId >= 0;
    startJob(0);
}

void CadTool::update() {
    pollJob();
    followUndo();
    // A name given in the Hierarchy is the part's name.
    if (!m_wantPush)
        if (const Entity* e = m_liveId >= 0 ? m_d.document.find(m_liveId) : nullptr; e && !e->name.empty())
            m_design.name = e->name;
    // Into the scene once the edit settles and the design's quality is in
    // (a typed number is one undo step, not one per key).
    if (m_wantPush && m_meshGen == m_generation && m_meshQuality >= m_design.quality && !ImGui::IsAnyItemActive() &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Left) && m_dragPoint < 0)
        pushToScene();
}

void CadTool::flush() {
    if (!m_wantPush) return;
    if (m_meshGen != m_generation || m_meshQuality < m_design.quality) {
        if (m_worker.joinable()) {
            m_cancel = true;
            m_worker.join();
        }
        {
            std::lock_guard<std::mutex> lk(m_jobMutex);
            m_job.reset();
        }
        std::vector<SolidMesh> meshes;
        std::string err;
        meshBodies(m_design, m_build, m_design.quality, meshes, err);
        m_meshes = std::move(meshes);
        m_meshQuality = m_design.quality;
        m_meshGen = m_generation;
        m_creaseGen = ~0ull;
    }
    pushToScene();
}

void CadTool::pushToScene() {
    m_wantPush = false;
    Document& doc = m_d.document;
    const Entity* liveE = m_liveId >= 0 ? doc.find(m_liveId) : nullptr;
    if (!liveE) {
        m_liveId = -1;
        return;
    }
    const Entity old = *liveE;
    int scratch = 1;
    std::vector<Entity> fresh = entities(m_design, m_meshes, doc.materials(), scratch, glm::vec3(0.0f));
    if (fresh.empty()) return;

    // The root: what the scene gave it stays, its design and its size are
    // new, and it moves by as much as the middle of the part moved in the
    // design -- the design's origin stays where it stands.
    auto* freshCc = fresh.front().components.get<CadComponent>();
    const auto* oldCc = old.components.get<CadComponent>();
    m_revision = freshRevision();
    freshCc->revision = m_revision;
    const glm::vec3 c0 = oldCc ? oldCc->centre : glm::vec3(0.0f);
    const glm::vec3 worldPos = glm::vec3(scenegraph::worldOf(old) * glm::vec4(freshCc->centre - c0, 1.0f));
    Entity root = old;
    root.name = m_design.name;
    root.half = fresh.front().half;
    take<CadComponent>(root, fresh.front());
    const glm::mat4 pw = scenegraph::parentWorld(doc.entities(), old);
    scenegraph::setWorld(root, worldPos, old.rotation, old.parent >= 0 ? &pw : nullptr);
    const glm::mat4 rootWorld = scenegraph::worldOf(root);

    // The bodies it had, by the index they carry -- or, for a part placed
    // before they carried one, by name.
    std::vector<const Entity*> had;
    std::vector<const Entity*> unmarked;
    for (const Entity& e : doc.entities()) {
        if (e.parent != old.id) continue;
        if (const auto* bc = e.components.get<CadBodyComponent>()) {
            if (bc->index < 0) continue;
            if (had.size() <= static_cast<std::size_t>(bc->index)) had.resize(static_cast<std::size_t>(bc->index) + 1, nullptr);
            if (!had[static_cast<std::size_t>(bc->index)]) had[static_cast<std::size_t>(bc->index)] = &e;
        } else if (e.components.get<MeshComponent>() && e.components.get<ModifierStackComponent>() &&
                   e.components.get<PhysicsComponent>()) {
            unmarked.push_back(&e);
        }
    }
    if (std::any_of(had.begin(), had.end(), [](const Entity* e) { return e != nullptr; })) unmarked.clear();

    std::vector<Entity> before{old}, after{std::move(root)}, added;
    std::vector<int> kept, gone;
    for (std::size_t k = 1; k < fresh.size(); ++k) {
        Entity& fb = fresh[k];
        const int index = fb.components.get<CadBodyComponent>()->index;
        const Entity* was = static_cast<std::size_t>(index) < had.size() ? had[static_cast<std::size_t>(index)] : nullptr;
        if (!was)
            for (const Entity* u : unmarked)
                if (u->name == fb.name && std::find(kept.begin(), kept.end(), u->id) == kept.end()) {
                    was = u;
                    break;
                }
        if (!was) {
            fb.id = m_d.entityCounter++;
            fb.parent = old.id;
            fb.center = glm::vec3(rootWorld * glm::vec4(fb.localCenter, 1.0f));
            added.push_back(std::move(fb));
            continue;
        }
        kept.push_back(was->id);
        // The new shape; what the scene gave the body stays -- a material
        // picked from the library, a collider made dynamic, a script.
        Entity e = *was;
        e.name = fb.name;
        e.half = fb.half;
        e.localCenter = fb.localCenter;
        e.localRotation = glm::vec3(0.0f);
        e.center = glm::vec3(rootWorld * glm::vec4(e.localCenter, 1.0f));
        take<CadBodyComponent>(e, fb);
        take<MeshComponent>(e, fb);
        const auto* mat = e.components.get<MaterialComponent>();
        if (!mat || autoMaterial(doc.materials(), mat->material)) take<MaterialComponent>(e, fb);
        if (!e.components.get<PhysicsComponent>()) take<PhysicsComponent>(e, fb);
        if (!e.components.get<ModifierStackComponent>()) take<ModifierStackComponent>(e, fb);
        before.push_back(*was);
        after.push_back(std::move(e));
    }
    for (const Entity* e : had)
        if (e && std::find(kept.begin(), kept.end(), e->id) == kept.end()) gone.push_back(e->id);
    for (const Entity* e : unmarked)
        if (std::find(kept.begin(), kept.end(), e->id) == kept.end()) gone.push_back(e->id);

    const int selId = m_d.sel.activeId();
    m_d.history.push(std::make_unique<UpdatePartCmd>(doc, std::move(before), std::move(after), gone, std::move(added)), doc);
    // A body that went before the selected object moved it down the list.
    if (selId >= 0 && m_d.sel.activeId() != selId && doc.find(selId)) m_d.sel.select(selId);
    if (std::find(m_ownRoots.begin(), m_ownRoots.end(), m_liveId) == m_ownRoots.end()) m_ownRoots.push_back(m_liveId);
    m_pushedGen = m_meshGen;
}

void CadTool::followUndo() {
    const Entity* live = m_liveId >= 0 ? m_d.document.find(m_liveId) : nullptr;
    if (!live) {
        // Undone or redone: the part this window made last that is in the scene.
        m_liveId = -1;
        m_wantPush = false;
        for (auto it = m_ownRoots.rbegin(); it != m_ownRoots.rend(); ++it)
            if (const Entity* e = m_d.document.find(*it); e && e->components.get<CadComponent>()) {
                loadFrom(*it);
                return;
            }
        return;
    }
    const auto* cc = live->components.get<CadComponent>();
    if (cc && cc->revision != m_revision) loadFrom(m_liveId);
}

int CadTool::rootOf(int id) const {
    const Entity* e = m_d.document.find(id);
    if (!e) return -1;
    if (e->components.get<CadComponent>()) return e->id;
    const Entity* p = e->parent >= 0 ? m_d.document.find(e->parent) : nullptr;
    if (!p || !p->components.get<CadComponent>()) return -1;
    // A body of it (or one from before bodies were marked) -- not just
    // anything hung on the part.
    if (e->components.get<CadBodyComponent>() || (e->components.get<MeshComponent>() && e->components.get<ModifierStackComponent>()))
        return p->id;
    return -1;
}

int CadTool::selectedEntity() const {
    return m_d.sel.valid() ? rootOf(m_d.sel.activeId()) : -1;
}

void CadTool::followSelection() {
    const int root = selectedEntity();
    if (root >= 0 && root != m_liveId) loadFrom(root);
}

void CadTool::loadFrom(int rootId) {
    const bool other = rootId != m_liveId;
    // An edit of the part being left goes into the scene first.
    if (other) flush();
    const Entity* e = m_d.document.find(rootId);
    const auto* cc = e ? e->components.get<CadComponent>() : nullptr;
    if (!cc) return;
    Design d;
    load(cc->design, d);
    if (!e->name.empty()) d.name = e->name;
    m_design = std::move(d);
    m_liveId = rootId;
    m_revision = cc->revision;
    if (std::find(m_ownRoots.begin(), m_ownRoots.end(), rootId) == m_ownRoots.end()) m_ownRoots.push_back(rootId);
    if (other) {
        // Another part: nothing of the last one's state carries over (its
        // feature ids would name this one's features).
        m_selFeature = m_design.features.empty() ? -1 : m_design.features.back().id;
        m_editSketch = -1;
        m_pickedFace = m_hoverFace = kNoTag;
        m_skSel.clear();
        m_chain.clear();
        m_chainAt.clear();
        m_editDim = -1;
        m_meshes.clear();
        m_meshQuality = -1;
        m_creaseGen = ~0ull;
        m_pan = glm::vec2(0.0f);
        m_zoom = 1.0f;
    } else {
        if (!m_design.feature(m_selFeature)) m_selFeature = m_design.features.empty() ? -1 : m_design.features.back().id;
        if (!m_design.feature(m_editSketch)) m_editSketch = -1;
    }
    changed();
    m_wantPush = false;   // the scene already shows it
    m_pushedGen = m_generation;
}

void CadTool::placeAt(const glm::vec3& at, int parentId, bool example) {
    flush();
    m_design = m_haveNext ? m_next : example ? demo() : starter();
    m_haveNext = false;
    m_build = rebuild(m_design);
    std::vector<SolidMesh> meshes;
    std::string err;
    meshBodies(m_design, m_build, m_design.quality, meshes, err);
    std::vector<Entity> es = entities(m_design, meshes, m_d.document.materials(), m_d.entityCounter, at);
    if (parentId >= 0)
        if (const Entity* parent = m_d.document.find(parentId)) {
            Entity& root = es.front();
            root.parent = parent->id;
            const glm::mat4 pw = scenegraph::worldOf(*parent);
            scenegraph::setWorld(root, root.center, root.rotation, &pw);
        }
    m_revision = freshRevision();
    es.front().components.get<CadComponent>()->revision = m_revision;
    const std::string name = es.front().name;
    m_liveId = es.front().id;
    m_ownRoots.push_back(m_liveId);
    m_raise = true;
    m_d.history.push(std::make_unique<AddEntitiesCmd>(std::move(es), "Parametric design"), m_d.document);
    m_d.sel.select(m_liveId);
    m_d.status = "Placed " + name + ".";
    ++m_generation;
    m_meshes = std::move(meshes);
    m_meshQuality = m_design.quality;
    m_meshGen = m_pushedGen = m_generation;
    m_wantPush = false;
    m_selFeature = m_design.features.empty() ? -1 : m_design.features.back().id;
    m_editSketch = -1;
    m_pickedFace = m_hoverFace = kNoTag;
    m_creaseGen = ~0ull;
    // Millimetres in a scene of metres: shown, or it is a speck somewhere.
    frameLive();
}

void CadTool::frameLive() {
    const Entity* e = m_liveId >= 0 ? m_d.document.find(m_liveId) : nullptr;
    if (!e || !m_frame) return;
    m_frame(e->center, std::max(glm::length(e->half), 0.01f));
}

ImVec2 CadTool::previewToScreen(const glm::dvec3& p) const {
    const glm::vec3 q = glm::vec3(p) - m_pvCentre;
    return ImVec2(m_pvMid.x + glm::dot(q, m_pvRight) * m_pvScale, m_pvMid.y - glm::dot(q, m_pvUp) * m_pvScale);
}

ImVec2 CadTool::sketchToScreen(DV2 p) const {
    return ImVec2(static_cast<float>(m_skO.x + 0.5 * m_skSize.x + (p.x - m_skCenter.x) * m_skScale),
                  static_cast<float>(m_skO.y + 0.5 * m_skSize.y - (p.y - m_skCenter.y) * m_skScale));
}

void CadTool::finishSketch() {
    m_editSketch = -1;
    m_skSel.clear();
    m_chain.clear();
    m_chainAt.clear();
    m_editDim = -1;
}

// --- Helpers --------------------------------------------------------------------------------

Feature* CadTool::selected() { return m_design.feature(m_selFeature); }
Feature* CadTool::editing() {
    Feature* f = m_design.feature(m_editSketch);
    return f && f->kind == FeatureKind::Sketch ? f : nullptr;
}

void CadTool::selectFeature(int id) {
    m_selFeature = id;
    if (m_editSketch >= 0 && m_editSketch != id) m_editSketch = -1;
}

void CadTool::openSketch(int id) {
    const Feature* f = m_design.feature(id);
    if (!f || f->kind != FeatureKind::Sketch) return;
    m_selFeature = id;
    m_editSketch = id;
    m_skSel.clear();
    m_chain.clear();
    m_chainAt.clear();
    m_tool = Tool::Select;
    m_skFit = true;
    m_underGen = ~0ull;
}

std::vector<int> CadTool::sketchesBefore(int id) const {
    std::vector<int> out;
    const int at = m_design.indexOf(id);
    for (int i = 0; i < static_cast<int>(m_design.features.size()); ++i) {
        if (at >= 0 && i >= at) break;
        if (m_design.features[static_cast<std::size_t>(i)].kind == FeatureKind::Sketch)
            out.push_back(m_design.features[static_cast<std::size_t>(i)].id);
    }
    return out;
}

void CadTool::addFeature(FeatureKind k) {
    // What it is made from, picked the way one would: the selected or last
    // sketch, the face picked in the view, the selected feature to copy.
    const Feature* sel = selected();
    int lastSketch = -1, lastSolid = -1;
    const int upto = m_design.rollback >= 0 ? m_design.rollback : static_cast<int>(m_design.features.size()) - 1;
    for (int i = 0; i <= upto && i < static_cast<int>(m_design.features.size()); ++i) {
        const Feature& f = m_design.features[static_cast<std::size_t>(i)];
        if (f.kind == FeatureKind::Sketch) lastSketch = f.id;
        if (makesSolid(f.kind)) lastSolid = f.id;
    }
    const int sketchId = sel && sel->kind == FeatureKind::Sketch ? sel->id : lastSketch;
    const bool haveBody = !m_build.bodies.empty();
    const Tag face = m_pickedFace;
    const bool faceOk = face != kNoTag && m_build.faces.count(face);
    Feature& f = m_design.add(k);
    const int id = f.id;
    switch (k) {
    case FeatureKind::Sketch:
        if (faceOk) {
            f.plane.base = 3;
            f.plane.face = face;
        }
        break;
    case FeatureKind::Extrude:
    case FeatureKind::Revolve:
        f.sketchId = sketchId;
        f.op = haveBody ? Op::Join : Op::NewBody;
        if (k == FeatureKind::Extrude) f.distance = "10 mm";
        break;
    case FeatureKind::Hole:
        f.sketchId = sketchId;
        break;
    case FeatureKind::Box:
    case FeatureKind::Cylinder:
    case FeatureKind::Sphere:
    case FeatureKind::Torus:
        if (faceOk) {
            f.plane.base = 3;
            f.plane.face = face;
        }
        f.op = haveBody ? Op::Join : Op::NewBody;
        break;
    case FeatureKind::Shell:
        if (faceOk) f.openFaces.push_back(face);
        break;
    case FeatureKind::Pattern:
    case FeatureKind::Mirror:
        if (sel && makesSolid(sel->kind)) f.sources.push_back(sel->id);
        else if (lastSolid >= 0) f.sources.push_back(lastSolid);
        else f.ofBody = true;
        if (k == FeatureKind::Mirror) f.mirrorPlane.base = 2;
        break;
    }
    m_selFeature = id;
    changed();
    if (k == FeatureKind::Sketch) openSketch(id);
}

void CadTool::removeFeature(int id) {
    const int at = m_design.indexOf(id);
    if (at < 0) return;
    // What leans on it goes with its reference cleared (and says so in red).
    m_design.features.erase(m_design.features.begin() + at);
    if (m_design.rollback >= static_cast<int>(m_design.features.size())) m_design.rollback = -1;
    else if (m_design.rollback >= at) m_design.rollback = std::max(-1, m_design.rollback - 1);
    if (m_editSketch == id) m_editSketch = -1;
    m_selFeature = m_design.features.empty() ? -1 : m_design.features[static_cast<std::size_t>(std::min<int>(at, static_cast<int>(m_design.features.size()) - 1))].id;
    changed();
}

void CadTool::moveFeature(int id, int by) {
    const int at = m_design.indexOf(id);
    const int to = at + by;
    if (at < 0 || to < 0 || to >= static_cast<int>(m_design.features.size())) return;
    std::swap(m_design.features[static_cast<std::size_t>(at)], m_design.features[static_cast<std::size_t>(to)]);
    changed();
}

void CadTool::rollTo(int index) {
    const int n = static_cast<int>(m_design.features.size());
    const int r = index >= n - 1 ? -1 : std::max(0, index);
    if (r == m_design.rollback) return;
    m_design.rollback = r;
    changed();
}

bool CadTool::exprField(const char* label, std::string& text, Unit unit, float step, const char* tip,
                        const std::function<void()>& after, float afterW) {
    ImGui::PushID(label);
    const bool ch = numberRow(label, text, step, false, tip, after ? afterW + ImGui::GetStyle().ItemSpacing.x : 0.0f);
    if (after) {
        ImGui::SameLine();
        after();
    }
    double plainV = 0.0, scale = 1.0;
    std::string u;
    const bool plain = plainNumber(text, plainV, u, scale);
    double val = 0.0;
    std::string err;
    if (!m_build.scope.evalAs(text, unit, val, err)) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrCol);
        ImGui::TextWrapped("  %s", err.c_str());
        ImGui::PopStyleColor();
    } else if (!plain && !text.empty()) {
        Quantity q{val, unit, false};
        ui::hint("  = %s", format(q).c_str());
    }
    ImGui::PopID();
    return ch;
}

bool CadTool::paramField(Param& p, float labelW) {
    ImGui::PushID(p.name.c_str());
    double v = 0.0, scale = 1.0;
    std::string u;
    plainNumber(p.expr, v, u, scale);
    Unit kind;
    double s = 1.0;
    const bool angle = !u.empty() && unitOf(u, kind, s) && kind == kAngle;
    const double step = angle ? 5.0 : std::abs(v) < 5.0 ? 0.1 : 1.0;
    const bool ch = numberRow(p.name.c_str(), p.expr, step, true, p.comment.empty() ? nullptr : p.comment.c_str(), 0.0f, labelW);
    double pv = 0.0;
    if (!p.error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrCol);
        ImGui::TextWrapped("  %s", p.error.c_str());
        ImGui::PopStyleColor();
    } else if (!plainNumber(p.expr, pv, u, scale) && !p.expr.empty()) {
        ui::hint("  = %s", format(p.value).c_str());
    }
    ImGui::PopID();
    return ch;
}

// --- The window ---------------------------------------------------------------------------

void CadTool::panel(bool& show) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 66.0f, em * 44.0f), ImGuiCond_FirstUseEver);
    if (m_raise) {
        ImGui::SetNextWindowFocus();
        m_raise = false;
    }
    if (!ImGui::Begin("Parametric design", &show)) {
        ImGui::End();
        return;
    }
    followSelection();
    if (m_liveId < 0) {
        emptyState();
        ImGui::End();
        return;
    }
    toolbar();
    timeline();
    // The view and the properties side by side -- or, docked narrow, the view
    // over them: a properties column squeezed beside a view leaves both too
    // thin to use.
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float statusH = ImGui::GetFrameHeightWithSpacing() + 2.0f;
    const float sp = ImGui::GetStyle().ItemSpacing.x;
    m_narrow = avail.x < em * 46.0f;
    ImVec2 viewSize, propsSize;
    if (!m_narrow) {
        const float propsW = std::clamp(avail.x * 0.34f, em * 21.0f, em * 30.0f);
        viewSize = ImVec2(avail.x - propsW - sp, std::max(avail.y - statusH, em * 10.0f));
        propsSize = ImVec2(propsW, viewSize.y);
    } else {
        const float viewH = std::clamp(avail.y * 0.45f, em * 10.0f, em * 28.0f);
        viewSize = ImVec2(avail.x, viewH);
        propsSize = ImVec2(avail.x, std::max(avail.y - viewH - statusH - ImGui::GetStyle().ItemSpacing.y, em * 6.0f));
    }
    ImGui::BeginChild("##view", viewSize, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (editing()) sketchView(ImGui::GetContentRegionAvail());
    else preview(ImGui::GetContentRegionAvail());
    ImGui::EndChild();
    if (!m_narrow) ImGui::SameLine();
    ImGui::BeginChild("##props", propsSize, ImGuiChildFlags_Borders);
    if (editing()) sketchProps();
    else properties();
    ImGui::EndChild();
    statusLine();
    ImGui::End();
}

void CadTool::emptyState() {
    const float big = std::round(ImGui::GetFrameHeight() * 2.2f);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + std::max(0.0f, 0.5f * (avail.x - 2.0f * big - 8.0f)),
                               ImGui::GetCursorPosY() + std::max(0.0f, avail.y * 0.3f - big)));
    if (cadicon::button("##new", Icon::NewPart,
                        "New part -- a sketched block to start from (Width, Depth, Height), placed at the 3D cursor or "
                        "in front of the camera",
                        true, false, big))
        placeAt(m_d.spawnPoint(0.3f));
    ImGui::SameLine(0.0f, 8.0f);
    if (cadicon::button("##example", Icon::Example,
                        "The example -- a bracket: a plate with rounded edges, four counterbored holes, a boss with a "
                        "cup in it; nine parameters, two variants",
                        true, false, big))
        placeAt(m_d.spawnPoint(0.3f), -1, true);
    ImGui::Spacing();
    const char* text = "Place a new part -- or select one in the scene: this window edits the part that is selected.";
    const float w = std::min(avail.x - 16.0f, ImGui::GetFontSize() * 24.0f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, 0.5f * (avail.x - w)));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w);
    ImGui::TextDisabled("%s", text);
    ImGui::PopTextWrapPos();
}

void CadTool::toolbar() {
    struct T {
        FeatureKind k;
        Icon icon;
        const char* tip;
    };
    static const T sketch[] = {
        {FeatureKind::Sketch, Icon::Sketch, "Sketch -- on XY, or on the flat face picked in the view"}};
    static const T create[] = {
        {FeatureKind::Extrude, Icon::Extrude, "Extrude -- the regions of the selected (or last) sketch pulled out of its plane"},
        {FeatureKind::Revolve, Icon::Revolve, "Revolve -- the regions of a sketch turned about one of its lines or axes"}};
    static const T prims[] = {{FeatureKind::Box, Icon::Box, "Box -- on XY or on the picked face"},
                              {FeatureKind::Cylinder, Icon::Cylinder, "Cylinder -- standing on XY or on the picked face"},
                              {FeatureKind::Sphere, Icon::Sphere, "Sphere"},
                              {FeatureKind::Torus, Icon::Torus, "Torus -- a ring"}};
    static const T modify[] = {
        {FeatureKind::Hole, Icon::Hole, "Hole -- drilled at every lone point of a sketch: plain, counterbored or countersunk"},
        {FeatureKind::Shell, Icon::Shell, "Shell -- the body hollowed to a wall, the picked face left open"}};
    static const T copy[] = {
        {FeatureKind::Pattern, Icon::Pattern, "Pattern -- copies of features (or the body) in a row, a grid or round an axis"},
        {FeatureKind::Mirror, Icon::Mirror, "Mirror -- features (or the body) mirrored across a plane"}};
    struct G {
        const T* items;
        int n;
    };
    const G groups[] = {{sketch, 1}, {create, 2}, {prims, 4}, {modify, 2}, {copy, 2}};

    const float s = toolSize();
    const float gap = std::round(ImGui::GetFontSize() * 0.7f);
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, ImGui::GetStyle().ItemSpacing.y));
    if (cadicon::button("##newpart", Icon::NewPart,
                        "New part -- another design (a sketched block to start from), placed at the 3D cursor or in "
                        "front of the camera",
                        true, false, s))
        placeAt(m_d.spawnPoint(0.3f));
    for (const G& g : groups) {
        // A group stays together: it goes on the next row when it does not fit.
        const float w = static_cast<float>(g.n) * s + static_cast<float>(g.n - 1) * 2.0f;
        if (ImGui::GetItemRectMax().x + gap + w < right) ImGui::SameLine(0.0f, gap);
        for (int i = 0; i < g.n; ++i) {
            if (i) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(g.items[i].k));
            if (cadicon::button("##tool", g.items[i].icon, g.items[i].tip, true, false, s)) addFeature(g.items[i].k);
            ImGui::PopID();
        }
    }
    ImGui::PopStyleVar();
}

void CadTool::timeline() {
    const float s = smallSize();
    const float em = ImGui::GetFontSize();
    const int n = static_cast<int>(m_design.features.size());
    const int last = m_design.rollback < 0 ? n - 1 : m_design.rollback;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, ImGui::GetStyle().ItemSpacing.y));
    if (cadicon::button("##start", Icon::ToStart, "Roll back to the start: only the first feature is built", last > 0, false, s))
        rollTo(0);
    ImGui::SameLine();
    if (cadicon::button("##back", Icon::StepBack, "One feature back: the rollback marker before the last one built", last > 0,
                        false, s))
        rollTo(last - 1);
    ImGui::SameLine();
    if (cadicon::button("##fwd", Icon::StepForward, "One feature on", last < n - 1, false, s)) rollTo(last + 1);
    ImGui::SameLine();
    if (cadicon::button("##end", Icon::ToEnd, "Roll forward to the end: every feature built", last < n - 1, false, s))
        rollTo(n - 1);
    ImGui::PopStyleVar();
    ImGui::SameLine(0.0f, em * 0.7f);

    const float chip = s;
    ImGui::BeginChild("##timeline", ImVec2(0.0f, chip + ImGui::GetStyle().ScrollbarSize + 2.0f), ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);
    if (n == 0) ui::hint("Nothing yet: start with a sketch, or a box.");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 accent = ImGui::GetColorU32(ImGuiCol_CheckMark);
    std::vector<float> mids(static_cast<std::size_t>(n), 0.0f);
    bool markerActive = false;
    // What a click asked for, done after the row: it changes the list being drawn.
    enum class Act { None, Roll, Suppress, Earlier, Later, Delete, Edit };
    Act act = Act::None;
    int actId = -1, actAt = -1;
    for (int i = 0; i < n; ++i) {
        Feature& f = m_design.features[static_cast<std::size_t>(i)];
        if (i) ImGui::SameLine(0.0f, 3.0f);
        ImGui::PushID(f.id);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##chip", ImVec2(chip, chip), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const bool hov = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) selectFeature(f.id);
        if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && f.kind == FeatureKind::Sketch) {
            act = Act::Edit;
            actId = f.id;
        }
        const ImVec2 b(a.x + chip, a.y + chip);
        mids[static_cast<std::size_t>(i)] = 0.5f * (a.x + b.x);
        const bool sel = f.id == m_selFeature, off = i > last || f.suppressed;
        const glm::vec3 c = f.error.empty() ? kindColor(f.kind) : glm::vec3(0.95f, 0.40f, 0.38f);
        dl->AddRectFilled(a, b, col(c, (sel ? 0.40f : hov ? 0.30f : 0.18f) * (off ? 0.55f : 1.0f)), 4.0f);
        cadicon::draw(dl, kindIcon(f.kind), ImVec2(0.5f * (a.x + b.x), 0.5f * (a.y + b.y)), chip * 0.32f,
                      col(c, off ? 0.4f : 1.0f, 1.1f));
        if (f.suppressed) dl->AddLine(ImVec2(a.x + 3.0f, b.y - 3.0f), ImVec2(b.x - 3.0f, a.y + 3.0f), col(c, 0.8f), 1.5f);
        if (sel) dl->AddRect(a, b, accent, 4.0f, 0, 2.0f);
        if (hov && !ImGui::IsPopupOpen("##ctx")) {
            ImGui::BeginTooltip();
            ImGui::Text("%s", f.name.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("%s%s%s", kindName(f.kind), f.suppressed ? ", suppressed" : "", i > last ? ", rolled back" : "");
            if (!f.error.empty()) ImGui::TextColored(kErrCol, "%s", f.error.c_str());
            else if (!f.info.empty()) ImGui::TextDisabled("%s", f.info.c_str());
            if (f.kind == FeatureKind::Sketch) ImGui::TextDisabled("Double-click: edit the sketch.");
            ImGui::TextDisabled("Right-click: roll back, suppress, move, delete.");
            ImGui::EndTooltip();
        }
        if (ImGui::BeginPopupContextItem("##ctx")) {
            if (f.kind == FeatureKind::Sketch && ImGui::MenuItem("Edit sketch")) { act = Act::Edit; actId = f.id; }
            if (ImGui::MenuItem(i == last ? "Roll forward to the end" : "Roll back here")) {
                act = Act::Roll;
                actAt = i == last ? n - 1 : i;
            }
            if (ImGui::MenuItem("Suppress", nullptr, f.suppressed)) { act = Act::Suppress; actId = f.id; }
            if (ImGui::MenuItem("Earlier", nullptr, false, i > 0)) { act = Act::Earlier; actId = f.id; }
            if (ImGui::MenuItem("Later", nullptr, false, i < n - 1)) { act = Act::Later; actId = f.id; }
            ImGui::Separator();
            if (ImGui::MenuItem("Delete")) { act = Act::Delete; actId = f.id; }
            ImGui::EndPopup();
        }
        ImGui::PopID();
        if (i == last) {
            // The rollback marker: what comes after it stays, unbuilt. Dragged
            // along the row it rolls back (or forward) to where it is let go.
            ImGui::SameLine(0.0f, 3.0f);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##marker", ImVec2(8.0f, chip));
            markerActive = ImGui::IsItemActive();
            const bool mh = ImGui::IsItemHovered() || markerActive;
            dl->AddRectFilled(ImVec2(p.x + 2.0f, p.y), ImVec2(p.x + 6.0f, p.y + chip),
                              mh ? IM_COL32(255, 220, 120, 255) : IM_COL32(255, 200, 60, 255), 2.0f);
            if (mh) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            ImGui::SetItemTooltip("The rollback marker: the features after it are not built. Drag it.");
        }
    }
    if (markerActive && n > 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        const float mx = ImGui::GetIO().MousePos.x;
        int to = 0;
        for (int i = 0; i < n; ++i)
            if (mids[static_cast<std::size_t>(i)] < mx) to = i;
        if (to != last) rollTo(to);
    }
    ImGui::EndChild();
    switch (act) {
    case Act::Edit:     openSketch(actId); break;
    case Act::Roll:     rollTo(actAt); break;
    case Act::Suppress:
        if (Feature* f = m_design.feature(actId)) {
            f->suppressed = !f->suppressed;
            changed();
        }
        break;
    case Act::Earlier:  moveFeature(actId, -1); break;
    case Act::Later:    moveFeature(actId, 1); break;
    case Act::Delete:   removeFeature(actId); break;
    case Act::None:     break;
    }
}

void CadTool::statusLine() {
    const bool busy = !idle();
    double vol = 0.0;
    std::size_t tris = 0;
    DV3 lo(1e300), hi(-1e300);
    for (const SolidMesh& m : m_meshes) {
        vol += m.volume();
        tris += m.tris.size();
        if (!m.verts.empty()) {
            lo = glm::min(lo, m.lo);
            hi = glm::max(hi, m.hi);
        }
    }
    const DV3 size = tris ? hi - lo : DV3(0.0);
    const double grams = vol / 1000.0 * density(m_design.material);
    // A dot for the state: amber while it builds, green when the scene has it.
    {
        const float h = ImGui::GetFrameHeight();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(h * 0.6f, h));
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + h * 0.3f, p.y + h * 0.5f), h * 0.18f,
                                                    busy ? IM_COL32(240, 180, 60, 255) : IM_COL32(110, 200, 120, 255));
        ImGui::SetItemTooltip("%s", busy ? "Building..." : "Built, and in the scene.");
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%.1f x %.1f x %.1f mm", size.x, size.y, size.z);
    ImGui::SameLine();
    {
        // As much as fits beside the quality buttons; all of it in the tooltip.
        char full[160], brief[96];
        std::snprintf(full, sizeof full, "%.2f cm3, %.1f g %s, %zu triangles", vol / 1000.0, grams, m_design.material.c_str(), tris);
        std::snprintf(brief, sizeof brief, "%.1f g", grams);
        const float room = ImGui::GetContentRegionAvail().x - 3.0f * smallSize() - 12.0f;
        ui::hint("%s", ImGui::CalcTextSize(full).x < room ? full : brief);
        ImGui::SetItemTooltip("%s", full);
    }
    if (m_build.errors) {
        ImGui::SameLine();
        ImGui::TextColored(kErrCol, "%d feature%s with errors", m_build.errors, m_build.errors == 1 ? "" : "s");
    }
    if (!m_message.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(kWarnCol, "%s", m_message.c_str());
        m_messageTime += ImGui::GetIO().DeltaTime;
        if (m_messageTime > 6.0f) {
            m_message.clear();
            m_messageTime = 0.0f;
        }
    }
    if (std::max({size.x, size.y, size.z}) > 256.0) {
        ImGui::SameLine();
        ImGui::TextColored(kWarnCol, "larger than a 256 mm bed");
    }
    // How finely it is meshed, at the right end.
    const float s = smallSize();
    const float need = 3.0f * s + 4.0f;
    const float right = ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetStyle().ItemSpacing.x + need < right)
        ImGui::SameLine(right - need);
    int q = m_design.quality;
    if (cadicon::choice("quality", q,
                        {{Icon::Draft, "Draft -- meshed 100 cells across: quick, coarse"},
                         {Icon::Normal, "Normal -- 200 cells across"},
                         {Icon::Fine, "Fine -- 400 cells across: the smoothest, for the scene and the 3MF"}},
                        s)) {
        m_design.quality = q;
        changed();
    }
}

// --- Properties ---------------------------------------------------------------------------------

void CadTool::properties() {
    {
        std::string name = m_design.name;
        if (inputString("##part", name, -FLT_MIN, ImGuiInputTextFlags_EnterReturnsTrue, "Part name") && !name.empty()) {
            m_design.name = name;
            changed();
        }
        ImGui::SetItemTooltip("The part's name: the object's in the scene, the 3MF file's.");
    }
    if (Feature* f = selected()) {
        ImGui::Spacing();
        featureProps(*f);
    } else {
        ui::hint("Select a feature in the timeline.");
    }
    ImGui::Spacing();
    if (ui::header("Parameters", ImGuiTreeNodeFlags_DefaultOpen)) parameters();
    if (ui::header("Variants")) variants();
    if (ui::header("Bodies", ImGuiTreeNodeFlags_DefaultOpen)) bodies();
    if (ui::header("Export")) exportPane();
}

void CadTool::planeField(const char* label, PlaneRef& p, bool allowFaces) {
    ImGui::PushID(label);
    ui::sectionText(label);
    const float s = toolSize();
    int base = p.base;
    if (cadicon::choice("base", base,
                        {{Icon::PlaneXY, "XY -- the ground plane (top)"},
                         {Icon::PlaneXZ, "XZ -- the front plane"},
                         {Icon::PlaneYZ, "YZ -- the right plane"},
                         {Icon::PlaneFace, "A face -- the flat face picked in the view"}},
                        s)) {
        if (base == 3) {
            if (m_pickedFace != kNoTag && m_build.faces.count(m_pickedFace)) p.face = m_pickedFace;
            else if (!allowFaces || p.face == kNoTag) {
                m_message = "Pick a flat face in the view first.";
                m_messageTime = 0.0f;
                base = p.base;
            }
        }
        if (base != p.base) {
            p.base = base;
            changed();
        }
    }
    groupGap();
    if (cadicon::toggle("##flip", Icon::Flip, "Turned over: the plane's normal the other way", p.flip, s)) changed();
    if (p.base == 3) {
        const bool canUse = m_pickedFace != kNoTag && m_pickedFace != p.face && m_build.faces.count(m_pickedFace);
        if (cadicon::button("##use", Icon::Pick, "Use the face picked in the view instead", canUse, false, smallSize())) {
            p.face = m_pickedFace;
            changed();
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", faceName(m_design, p.face).c_str());
    }
    if (exprField("offset", p.offset, kLength, 1.0f, "Along the plane's normal.")) changed();
    ImGui::PopID();
}

void CadTool::bodyField(Feature& f) {
    if (m_build.bodies.size() < 2) return;
    std::string cur = f.body < 0 ? "the last body" : m_design.bodyStyle(f.body).name;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 4.0f);
    if (ImGui::BeginCombo("Body", cur.c_str())) {
        if (ImGui::Selectable("the last body", f.body < 0)) {
            f.body = -1;
            changed();
        }
        for (int i = 0; i < static_cast<int>(m_build.bodies.size()); ++i)
            if (ImGui::Selectable((m_design.bodyStyle(i).name + "##b" + std::to_string(i)).c_str(), f.body == i)) {
                f.body = i;
                changed();
            }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Which body it goes into.");
}

void CadTool::opFields(Feature& f, bool canBeNew) {
    ui::sectionText("Into the part");
    const float s = toolSize();
    const Op was = f.op;
    int op = static_cast<int>(f.op);
    bool ch = false;
    if (canBeNew) {
        ch = cadicon::choice("op", op,
                             {{Icon::NewBody, "New body -- a body of its own"},
                              {Icon::Join, "Join -- added to the body"},
                              {Icon::Cut, "Cut -- taken out of the body"},
                              {Icon::Intersect, "Intersect -- only what both share"}},
                             s);
    } else {
        int o = std::max(0, op - 1);
        ch = cadicon::choice("op", o,
                             {{Icon::Join, "Join -- added to the body"},
                              {Icon::Cut, "Cut -- taken out of the body"},
                              {Icon::Intersect, "Intersect -- only what both share"}},
                             s);
        op = o + 1;
    }
    if (ch) {
        f.op = static_cast<Op>(op);
        // A cut from a sketch on a face goes into the face; a join out of it.
        if (f.kind == FeatureKind::Extrude) {
            const Feature* sk = m_design.feature(f.sketchId);
            if (sk && sk->plane.base == 3) {
                if (f.op == Op::Cut && was != Op::Cut) f.flip = true;
                if (f.op != Op::Cut && was == Op::Cut) f.flip = false;
            }
        }
        changed();
    }
    if (f.op != Op::NewBody) bodyField(f);
    if (f.op != Op::NewBody) {
        int blend = f.chamfer ? 1 : 0;
        if (cadicon::choice("blend", blend,
                            {{Icon::Fillet, "Fillet -- the seam where it meets the body rounded"},
                             {Icon::Chamfer, "Chamfer -- the seam cut at 45 degrees"}},
                            smallSize())) {
            f.chamfer = blend == 1;
            changed();
        }
        ImGui::SameLine();
        if (exprField(f.chamfer ? "chamfer" : "fillet", f.blend, kLength, 0.5f,
                      "Where it meets the body: a fillet (or chamfer) of this size round the whole seam. 0: sharp."))
            changed();
    }
}

void CadTool::profileFields(Feature& f) {
    const std::vector<int> sks = sketchesBefore(f.id);
    const Feature* sk = m_design.feature(f.sketchId);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 4.0f);
    if (ImGui::BeginCombo("Sketch", sk ? sk->name.c_str() : "(none)")) {
        for (int id : sks) {
            const Feature* s = m_design.feature(id);
            if (ImGui::Selectable((s->name + "##s" + std::to_string(id)).c_str(), id == f.sketchId)) {
                f.sketchId = id;
                f.profiles.clear();
                changed();
            }
        }
        ImGui::EndCombo();
    }
    if (f.kind == FeatureKind::Hole) return;
    const auto it = m_build.sketchRegions.find(f.sketchId);
    if (it == m_build.sketchRegions.end() || it->second.empty()) return;
    const std::vector<Region>& rs = it->second;
    bool all = f.profiles.empty();
    if (cadicon::toggle("##all", Icon::AllRegions, "All regions -- every closed region of the sketch (holes stay open)", all,
                        smallSize())) {
        if (all) f.profiles.clear();
        else
            for (int i : defaultRegions(rs)) f.profiles.push_back({rs[static_cast<std::size_t>(i)].curves});
        changed();
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (all) {
        ui::hint("all %zu region%s", rs.size(), rs.size() == 1 ? "" : "s");
        return;
    }
    ui::hint("these:");
    for (std::size_t i = 0; i < rs.size(); ++i) {
        int at = -1;
        for (std::size_t k = 0; k < f.profiles.size(); ++k)
            if (matchRegion({rs[i]}, f.profiles[k].curves) == 0) at = static_cast<int>(k);
        bool on = at >= 0;
        char b[96];
        std::snprintf(b, sizeof b, "Region %zu: %.1f mm2%s##r%zu", i + 1, rs[i].area, rs[i].depth ? " (inside another)" : "", i);
        if (ImGui::Checkbox(b, &on)) {
            if (on) f.profiles.push_back({rs[i].curves});
            else f.profiles.erase(f.profiles.begin() + at);
            changed();
        }
    }
}

void CadTool::sourcesField(Feature& f) {
    if (cadicon::toggle("##whole", Icon::WholeBody, "The whole body -- everything built before it, not single features",
                        f.ofBody, smallSize()))
        changed();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (f.ofBody) {
        ui::hint("the whole body");
        return;
    }
    ui::hint("these features:");
    const int at = m_design.indexOf(f.id);
    for (int i = 0; i < at; ++i) {
        const Feature& s = m_design.features[static_cast<std::size_t>(i)];
        if (!makesSolid(s.kind)) continue;
        bool on = std::find(f.sources.begin(), f.sources.end(), s.id) != f.sources.end();
        if (ImGui::Checkbox((s.name + "##src" + std::to_string(s.id)).c_str(), &on)) {
            if (on) f.sources.push_back(s.id);
            else f.sources.erase(std::remove(f.sources.begin(), f.sources.end(), s.id), f.sources.end());
            changed();
        }
    }
}

void CadTool::featureProps(Feature& f) {
    const float s = smallSize();
    const float em = ImGui::GetFontSize();
    ImGui::PushID(f.id);
    // Its picture, its name, and what is done to it.
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(s, s));
        const glm::vec3 c = f.error.empty() ? kindColor(f.kind) : glm::vec3(0.95f, 0.40f, 0.38f);
        ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + s, p.y + s), col(c, 0.22f), 4.0f);
        cadicon::draw(ImGui::GetWindowDrawList(), kindIcon(f.kind), ImVec2(p.x + 0.5f * s, p.y + 0.5f * s), s * 0.32f, col(c, 1.0f, 1.1f));
        ImGui::SetItemTooltip("%s", kindName(f.kind));
        ImGui::SameLine(0.0f, 4.0f);
        std::string name = f.name;
        if (inputString("##fname", name, std::max(ImGui::GetContentRegionAvail().x - 5.0f * (s + 2.0f) - 4.0f, em * 5.0f),
                        ImGuiInputTextFlags_EnterReturnsTrue) &&
            !name.empty()) {
            f.name = name;
            changed();
        }
        ImGui::SetItemTooltip("The feature's name.");
        const int at = m_design.indexOf(f.id);
        const int n = static_cast<int>(m_design.features.size());
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, ImGui::GetStyle().ItemSpacing.y));
        ImGui::SameLine(0.0f, 4.0f);
        if (picto::button("##earlier", picto::Icon::ArrowLeft, "Earlier in the timeline", at > 0, false, s)) moveFeature(f.id, -1);
        ImGui::SameLine();
        if (picto::button("##later", picto::Icon::ArrowRight, "Later in the timeline", at < n - 1, false, s)) moveFeature(f.id, 1);
        ImGui::SameLine();
        const bool here = m_design.rollback == at;
        if (cadicon::button("##roll", Icon::RollHere,
                            here ? "Rolled back here: click to build everything again"
                                 : "Roll back here: build only up to this feature (what comes after stays, unbuilt)",
                            at < n - 1 || here, here, s))
            rollTo(here ? n - 1 : at);
        ImGui::SameLine();
        if (cadicon::button("##supp", f.suppressed ? Icon::Suppress : Icon::Unsuppress,
                            f.suppressed ? "Suppressed: left out of the part. Click to build it again"
                                         : "Suppress: leave it out of the part, keep it in the timeline",
                            true, f.suppressed, s)) {
            f.suppressed = !f.suppressed;
            changed();
        }
        ImGui::SameLine();
        const bool del = cadicon::button("##del", Icon::Remove, "Delete the feature (what reads it then says so)", true, false, s);
        ImGui::PopStyleVar();
        if (del) {
            const int id = f.id;
            ImGui::PopID();
            removeFeature(id);
            return;
        }
    }
    if (!f.error.empty()) ImGui::TextColored(kErrCol, "%s", f.error.c_str());
    else if (!f.info.empty()) ui::hint("%s", f.info.c_str());
    ImGui::Spacing();
    switch (f.kind) {
    case FeatureKind::Sketch: {
        if (cadicon::button("##edit", Icon::EditSketch, "Edit the sketch (or double-click it in the timeline)", true, false,
                            toolSize()))
            openSketch(f.id);
        ImGui::SameLine();
        int curves = 0, dims = 0;
        for (const SkCurve& c : f.sketch.curves) curves += !c.fixed;
        for (const SkConstraint& c : f.sketch.cons) dims += isDimension(c.type);
        ImGui::BeginGroup();
        ImGui::Text("%d curves", curves);
        ui::hint("%d constraints, %d of them dimensions", static_cast<int>(f.sketch.cons.size()), dims);
        ImGui::EndGroup();
        planeField("Plane", f.plane, true);
        break;
    }
    case FeatureKind::Extrude: {
        profileFields(f);
        ui::sectionText("How far");
        int ext = static_cast<int>(f.extent);
        if (cadicon::choice("extent", ext,
                            {{Icon::OneWay, "One way -- out of the sketch's plane"},
                             {Icon::Symmetric, "Centred -- the distance split evenly both ways"},
                             {Icon::TwoWays, "Two ways -- a distance each way"}},
                            toolSize())) {
            f.extent = static_cast<Extent>(ext);
            changed();
        }
        groupGap();
        if (cadicon::toggle("##flip", Icon::Flip, "The other way: into the plane's back", f.flip, toolSize())) changed();
        if (exprField(f.extent == Extent::Symmetric ? "distance (total)" : "distance", f.distance, kLength, 1.0f)) changed();
        if (f.extent == Extent::TwoSides && exprField("other way", f.distance2, kLength, 1.0f)) changed();
        if (exprField("taper (deg)", f.taper, kAngle, 1.0f, "Draft: positive narrows it as it goes.")) changed();
        if (exprField("round start", f.roundStart, kLength, 0.5f, "The edges round the start cap rounded.")) changed();
        if (exprField("round end", f.roundEnd, kLength, 0.5f, "The edges round the end cap rounded.")) changed();
        opFields(f, true);
        break;
    }
    case FeatureKind::Revolve: {
        profileFields(f);
        ui::sectionText("About");
        const Feature* sk = m_design.feature(f.sketchId);
        std::string cur = f.axis == kXAxis ? "the sketch's X axis" : f.axis == kYAxis ? "the sketch's Y axis"
                                                                                       : "line " + std::to_string(f.axis);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - smallSize() - em * 3.5f);
        if (ImGui::BeginCombo("Axis", cur.c_str())) {
            if (ImGui::Selectable("the sketch's X axis", f.axis == kXAxis)) { f.axis = kXAxis; changed(); }
            if (ImGui::Selectable("the sketch's Y axis", f.axis == kYAxis)) { f.axis = kYAxis; changed(); }
            if (sk)
                for (const SkCurve& c : sk->sketch.curves)
                    if (!c.fixed && c.type == CurveType::Line &&
                        ImGui::Selectable(("line " + std::to_string(c.id) + (c.construction ? " (construction)" : "")).c_str(),
                                          f.axis == c.id)) {
                        f.axis = c.id;
                        changed();
                    }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("What it turns about: one of the sketch's axes, or a line of it.");
        ImGui::SameLine();
        if (cadicon::toggle("##flip", Icon::Flip, "The other way round", f.flip, smallSize())) changed();
        if (exprField("angle (deg)", f.angle, kAngle, 15.0f)) changed();
        opFields(f, true);
        break;
    }
    case FeatureKind::Box:
    case FeatureKind::Cylinder:
    case FeatureKind::Sphere:
    case FeatureKind::Torus: {
        planeField("Stands on", f.plane, true);
        ui::sectionText("Where and how big");
        if (exprField("x", f.px, kLength, 1.0f)) changed();
        if (exprField("y", f.py, kLength, 1.0f)) changed();
        if (exprField("up", f.pz, kLength, 1.0f, "Along the plane's normal.")) changed();
        if (f.kind == FeatureKind::Box) {
            if (exprField("width", f.sizeX, kLength, 1.0f)) changed();
            if (exprField("depth", f.sizeY, kLength, 1.0f)) changed();
            if (exprField("height", f.sizeZ, kLength, 1.0f)) changed();
            if (exprField("round edges", f.corner, kLength, 0.5f)) changed();
        } else if (f.kind == FeatureKind::Cylinder) {
            if (exprField("diameter", f.sizeX, kLength, 1.0f)) changed();
            if (exprField("height", f.sizeZ, kLength, 1.0f)) changed();
        } else if (f.kind == FeatureKind::Sphere) {
            if (exprField("diameter", f.sizeX, kLength, 1.0f)) changed();
        } else {
            if (exprField("ring diameter", f.sizeX, kLength, 1.0f)) changed();
            if (exprField("tube diameter", f.sizeY, kLength, 0.5f)) changed();
        }
        opFields(f, true);
        break;
    }
    case FeatureKind::Hole: {
        profileFields(f);
        ui::hint("A hole at every point of the sketch that is no curve's end or centre.");
        ui::sectionText("The hole");
        int t = static_cast<int>(f.holeType);
        if (cadicon::choice("type", t,
                            {{Icon::HoleSimple, "Simple -- straight down"},
                             {Icon::HoleCounterbore, "Counterbore -- a wider step for a screw head"},
                             {Icon::HoleCountersink, "Countersink -- a 90 degree cone for a flat head"}},
                            toolSize())) {
            f.holeType = static_cast<HoleType>(t);
            changed();
        }
        groupGap();
        if (cadicon::toggle("##through", Icon::Through, "Through everything", f.through, toolSize())) changed();
        if (!f.through) {
            ImGui::SameLine();
            if (cadicon::toggle("##drill", Icon::DrillPoint, "A drill point (118 degrees) at the bottom", f.drillPoint,
                                toolSize()))
                changed();
        }
        if (exprField("diameter", f.holeDia, kLength, 0.1f)) changed();
        if (!f.through && exprField("depth", f.holeDepth, kLength, 1.0f)) changed();
        if (f.holeType == HoleType::Counterbore) {
            if (exprField("bore diameter", f.cbDia, kLength, 0.1f)) changed();
            if (exprField("bore depth", f.cbDepth, kLength, 0.1f)) changed();
        } else if (f.holeType == HoleType::Countersink) {
            if (exprField("sink diameter", f.csDia, kLength, 0.1f, "90 degrees, as for flat-head screws.")) changed();
        }
        if (m_build.bodies.size() > 1) opFields(f, false);
        break;
    }
    case FeatureKind::Shell: {
        if (exprField("wall", f.thickness, kLength, 0.2f, "Inside the body's surface.")) changed();
        ui::sectionText("Open faces");
        for (std::size_t i = 0; i < f.openFaces.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const bool drop = cadicon::button("##x", Icon::ClearPick, "Close it again", true, false, smallSize());
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(faceName(m_design, f.openFaces[i]).c_str());
            ImGui::PopID();
            if (drop) {
                f.openFaces.erase(f.openFaces.begin() + static_cast<long>(i));
                changed();
                break;
            }
        }
        const bool canAdd = m_pickedFace != kNoTag && m_build.faces.count(m_pickedFace) &&
                            std::find(f.openFaces.begin(), f.openFaces.end(), m_pickedFace) == f.openFaces.end();
        if (cadicon::button("##open", Icon::Pick, "Leave the face picked in the view open", canAdd, false, smallSize())) {
            f.openFaces.push_back(m_pickedFace);
            changed();
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (f.openFaces.empty()) ui::hint("None: hollow inside, closed all round.");
        else ui::hint("pick a face in the view to open another");
        bodyField(f);
        break;
    }
    case FeatureKind::Pattern: {
        sourcesField(f);
        ui::sectionText("How");
        int k = static_cast<int>(f.pattern);
        if (cadicon::choice("kind", k,
                            {{Icon::PatternLinear, "In a row or a grid"}, {Icon::PatternCircular, "Round an axis"}},
                            toolSize())) {
            f.pattern = static_cast<PatternKind>(k);
            changed();
        }
        if (f.pattern == PatternKind::Linear) {
            int d1 = f.dir1, d2 = f.dir2;
            if (axisChoice("d1", d1, "First along")) { f.dir1 = d1; changed(); }
            ImGui::SameLine();
            if (exprField("count", f.count1, kBareUnit, 1.0f)) changed();
            if (exprField("spacing", f.spacing1, kLength, 1.0f)) changed();
            if (axisChoice("d2", d2, "Then along")) { f.dir2 = d2; changed(); }
            ImGui::SameLine();
            if (exprField("count##2", f.count2, kBareUnit, 1.0f)) changed();
            if (exprField("spacing##2", f.spacing2, kLength, 1.0f)) changed();
        } else {
            int a = f.axisDir;
            if (axisChoice("ax", a, "About")) { f.axisDir = a; changed(); }
            ImGui::SameLine();
            if (exprField("count", f.count, kBareUnit, 1.0f)) changed();
            if (exprField("angle (deg)", f.totalAngle, kAngle, 15.0f, "360: all the way round, evenly.")) changed();
            if (exprField("through x", f.px, kLength, 1.0f)) changed();
            if (exprField("through y", f.py, kLength, 1.0f)) changed();
            if (exprField("through z", f.pz, kLength, 1.0f)) changed();
        }
        break;
    }
    case FeatureKind::Mirror: {
        sourcesField(f);
        planeField("Across", f.mirrorPlane, true);
        break;
    }
    }
    ImGui::PopID();
}

void CadTool::parameters() {
    const float s = smallSize();
    int remove = -1;
    if (ImGui::BeginTable("##params", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Expression", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, s);
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < m_design.params.size(); ++i) {
            Param& p = m_design.params[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            std::string name = p.name;
            if (inputString("##n", name, -FLT_MIN, ImGuiInputTextFlags_EnterReturnsTrue) && name != p.name) {
                // Renamed: what reads the old name reads the new one.
                const std::string old = p.name;
                p.name = name;
                const auto rename = [&](std::string& e) {
                    std::string out;
                    for (std::size_t k = 0; k < e.size();) {
                        if (std::isalpha(static_cast<unsigned char>(e[k])) || e[k] == '_') {
                            std::size_t j = k;
                            while (j < e.size() && (std::isalnum(static_cast<unsigned char>(e[j])) || e[j] == '_')) ++j;
                            const std::string w = e.substr(k, j - k);
                            out += w == old ? name : w;
                            k = j;
                        } else {
                            out += e[k++];
                        }
                    }
                    e = out;
                };
                for (Param& q : m_design.params) rename(q.expr);
                for (Variant& v : m_design.variants)
                    for (auto& [n, e] : v.values) {
                        if (n == old) n = name;
                        rename(e);
                    }
                for (Feature& f : m_design.features) {
                    for (std::string* str : {&f.distance, &f.distance2, &f.taper, &f.angle, &f.blend, &f.roundStart, &f.roundEnd,
                                             &f.px, &f.py, &f.pz, &f.sizeX, &f.sizeY, &f.sizeZ, &f.corner, &f.holeDia,
                                             &f.holeDepth, &f.cbDia, &f.cbDepth, &f.csDia, &f.thickness, &f.count1,
                                             &f.spacing1, &f.count2, &f.spacing2, &f.count, &f.totalAngle,
                                             &f.plane.offset, &f.mirrorPlane.offset})
                        rename(*str);
                    for (SkConstraint& c : f.sketch.cons) rename(c.expr);
                }
                changed();
            }
            if (!p.comment.empty()) ImGui::SetItemTooltip("%s", p.comment.c_str());
            ImGui::TableNextColumn();
            if (inputString("##e", p.expr, -FLT_MIN)) changed();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (!p.error.empty()) {
                ImGui::TextColored(kErrCol, "error");
                ImGui::SetItemTooltip("%s", p.error.c_str());
            } else {
                ImGui::TextUnformatted(format(p.value).c_str());
            }
            ImGui::TableNextColumn();
            if (cadicon::button("##x", Icon::Remove, "Remove the parameter (what reads it then says so)", true, false, s))
                remove = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (remove >= 0) {
        m_design.params.erase(m_design.params.begin() + remove);
        changed();
    }
    if (cadicon::button("##addp", Icon::Add, "A new parameter", true, false, s)) {
        m_design.params.push_back({freshName(m_design.params, "p"), "10 mm", {}, {}, {}});
        changed();
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ui::hint("Use the names in any field: \"Width / 2 + 3 mm\".");
}

void CadTool::variantPicker() {
    if (m_design.variants.empty()) return;
    const std::string cur =
        m_design.activeVariant < 0 ? "Table values" : m_design.variants[static_cast<std::size_t>(m_design.activeVariant)].name;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 4.5f);
    if (ImGui::BeginCombo("Variant", cur.c_str())) {
        if (ImGui::Selectable("Table values", m_design.activeVariant < 0)) {
            m_design.activeVariant = -1;
            changed();
        }
        for (int i = 0; i < static_cast<int>(m_design.variants.size()); ++i)
            if (ImGui::Selectable((m_design.variants[static_cast<std::size_t>(i)].name + "##v" + std::to_string(i)).c_str(),
                                  m_design.activeVariant == i)) {
                m_design.activeVariant = i;
                changed();
            }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Which variant the part is built as.");
}

void CadTool::variants() {
    const float em = ImGui::GetFontSize();
    const float s = smallSize();
    ui::hint("A variant overrides some parameters: the same design as an M3 and an M4 version.");
    variantPicker();
    int remove = -1;
    for (std::size_t i = 0; i < m_design.variants.size(); ++i) {
        Variant& v = m_design.variants[i];
        ImGui::PushID(static_cast<int>(i));
        const bool active = m_design.activeVariant == static_cast<int>(i);
        if (cadicon::button("##act", Icon::Variant,
                            active ? "Built as this variant: click for the table's own values"
                                   : "Build the part as this variant",
                            true, active, s)) {
            m_design.activeVariant = active ? -1 : static_cast<int>(i);
            changed();
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (inputString("##vn", v.name, ImGui::GetContentRegionAvail().x - s - 6.0f)) changed();
        ImGui::SameLine(0.0f, 4.0f);
        if (cadicon::button("##x", Icon::Remove, "Remove the variant", true, false, s)) remove = static_cast<int>(i);
        ImGui::Indent(s + 4.0f);
        int drop = -1;
        for (std::size_t k = 0; k < v.values.size(); ++k) {
            ImGui::PushID(static_cast<int>(k));
            ImGui::SetNextItemWidth(em * 7.0f);
            if (ImGui::BeginCombo("##p", v.values[k].first.c_str())) {
                for (const Param& p : m_design.params)
                    if (ImGui::Selectable(p.name.c_str(), p.name == v.values[k].first)) {
                        v.values[k].first = p.name;
                        changed();
                    }
                ImGui::EndCombo();
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (inputString("##e", v.values[k].second, ImGui::GetContentRegionAvail().x - s - 6.0f)) changed();
            ImGui::SameLine(0.0f, 4.0f);
            if (cadicon::button("##x", Icon::Remove, "This parameter back to the table's value", true, false, s))
                drop = static_cast<int>(k);
            ImGui::PopID();
        }
        if (drop >= 0) {
            v.values.erase(v.values.begin() + drop);
            changed();
        }
        if (cadicon::button("##addv", Icon::Add, "Another parameter this variant sets", !m_design.params.empty(), false, s)) {
            const Param* pick = &m_design.params.front();
            for (const Param& p : m_design.params)
                if (!v.find(p.name)) {
                    pick = &p;
                    break;
                }
            v.values.push_back({pick->name, pick->expr});
            changed();
        }
        ImGui::Unindent(s + 4.0f);
        ImGui::PopID();
    }
    if (remove >= 0) {
        if (m_design.activeVariant == remove) m_design.activeVariant = -1;
        else if (m_design.activeVariant > remove) --m_design.activeVariant;
        m_design.variants.erase(m_design.variants.begin() + remove);
        changed();
    }
    if (cadicon::button("##addvar", Icon::Add, "A new variant", true, false, s)) {
        Variant v;
        v.name = "Variant " + std::to_string(m_design.variants.size() + 1);
        m_design.variants.push_back(std::move(v));
        changed();
    }
}

void CadTool::bodies() {
    if (m_build.bodies.empty()) {
        ui::hint("No body yet: extrude a sketch, or add a box.");
        return;
    }
    const float s = smallSize();
    {
        int mat = 0;
        const std::vector<std::string>& ms = materials();
        for (std::size_t i = 0; i < ms.size(); ++i)
            if (ms[i] == m_design.material) mat = static_cast<int>(i);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
        if (ImGui::BeginCombo("Printed in", ms[static_cast<std::size_t>(mat)].c_str())) {
            for (const std::string& m : ms)
                if (ImGui::Selectable(m.c_str(), m == m_design.material)) {
                    m_design.material = m;
                    changed();
                }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The filament, for the weight. The look in the scene is the body's colour -- or the "
                              "material given to the body in the Inspector, which a rebuild keeps.");
    }
    for (int i = 0; i < static_cast<int>(m_build.bodies.size()); ++i) {
        BodyStyle& b = m_design.bodyStyle(i);
        ImGui::PushID(i);
        if (cadicon::button("##vis", b.visible ? Icon::Visible : Icon::Hidden,
                            b.visible ? "Shown -- in the scene and the 3MF. Click to hide it"
                                      : "Hidden -- not in the scene or the 3MF. Click to show it",
                            true, false, s)) {
            b.visible = !b.visible;
            changed();
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::ColorEdit3("##col", &b.color.x, ImGuiColorEditFlags_NoInputs)) changed();
        ImGui::SetItemTooltip("Its colour: in the scene (unless it was given a material there) and in the 3MF.");
        ImGui::SameLine(0.0f, 4.0f);
        if (inputString("##bn", b.name, ImGui::GetFontSize() * 8.0f, ImGuiInputTextFlags_EnterReturnsTrue)) changed();
        ImGui::SameLine();
        if (i < static_cast<int>(m_meshes.size()) && !m_meshes[static_cast<std::size_t>(i)].tris.empty()) {
            const double v = m_meshes[static_cast<std::size_t>(i)].volume() / 1000.0;
            ImGui::AlignTextToFramePadding();
            ui::hint("%.2f cm3, %.1f g", v, v * density(m_design.material));
        } else {
            ImGui::NewLine();
        }
        ImGui::PopID();
    }
}

void CadTool::exportPane() {
    static char path[512] = {};
    if (!path[0]) {
        const char* home = std::getenv("HOME");
        std::snprintf(path, sizeof path, "%s/Documents/Fitzel/exports", home ? home : ".");
    }
    const float s = toolSize();
    const auto writeOne = [&](const Design& d, const std::string& file) -> std::string {
        Design copy = d;
        Build b = rebuild(copy);
        std::vector<SolidMesh> meshes;
        std::string err;
        if (!meshBodies(copy, b, std::max(copy.quality, 1), meshes, err) && !err.empty()) return err;
        export3mf::Shape sh;
        for (std::size_t i = 0; i < meshes.size(); ++i) {
            if (meshes[i].tris.empty()) continue;
            export3mf::Part p;
            p.name = copy.bodyStyle(static_cast<int>(i)).name;
            const EditMesh e = toEditMesh(meshes[i]);
            for (const glm::vec3& v : e.verts) p.verts.push_back(glm::dvec3(v));
            p.tris = meshes[i].tris;
            p.triColor.assign(p.tris.size(), static_cast<int>(sh.colors.size()));
            sh.colors.push_back({p.name, copy.bodyStyle(static_cast<int>(i)).color});
            sh.parts.push_back(std::move(p));
        }
        if (sh.parts.empty()) return "nothing to write";
        sh.lo = glm::dvec3(1e300);
        sh.hi = glm::dvec3(-1e300);
        for (const auto& p : sh.parts)
            for (const auto& v : p.verts) {
                sh.lo = glm::min(sh.lo, v);
                sh.hi = glm::max(sh.hi, v);
            }
        std::error_code ec;
        std::filesystem::create_directories(path, ec);
        const std::string out = std::string(path) + "/" + file + ".3mf";
        if (!export3mf::write(out, sh, export3mf::Options{}, err)) return err;
        return {};
    };
    const auto safe = [](std::string str) {
        for (char& c : str)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) c = '_';
        return str;
    };
    const std::string file = safe(m_design.name) + ".3mf";
    const std::string tip = "Write " + file + " into the folder (File > Export Selection as 3MF prints the placed part too)";
    if (cadicon::button("##3mf", Icon::Export, tip.c_str(), true, false, s)) {
        const std::string err = writeOne(m_design, safe(m_design.name));
        m_message = err.empty() ? "Wrote " + file : err;
        m_messageTime = 0.0f;
    }
    if (!m_design.variants.empty()) {
        ImGui::SameLine(0.0f, 2.0f);
        if (cadicon::button("##3mfall", Icon::ExportAll, "Write a 3MF for the table values and for every variant", true,
                            false, s)) {
            int n = 0;
            std::string err;
            for (int i = -1; i < static_cast<int>(m_design.variants.size()); ++i) {
                Design d = m_design;
                d.activeVariant = i;
                const std::string name = safe(d.name) + (i < 0 ? std::string() : "-" + safe(d.variants[static_cast<std::size_t>(i)].name));
                const std::string e = writeOne(d, name);
                if (e.empty()) ++n;
                else err = e;
            }
            m_message = err.empty() ? "Wrote " + std::to_string(n) + " files" : err;
            m_messageTime = 0.0f;
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 0.5f * (s - ImGui::GetFrameHeight()));
    ImGui::InputText("##dir", path, sizeof path);
    ImGui::SetItemTooltip("The folder the 3MF files go into.");
}

// --- The Inspector's card ------------------------------------------------------------------------

void CadTool::card(int entityId, bool& showWindow) {
    const int root = rootOf(entityId);
    if (root < 0) return;
    if (root != m_liveId) loadFrom(root);
    const Entity* re = m_d.document.find(root);
    if (!re) return;
    ImGui::PushID("cadcard");
    const float s = toolSize();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, ImGui::GetStyle().ItemSpacing.y));
    if (cadicon::button("##edit", Icon::Design, "Edit the design: its sketches, features and parameters, in the Parametric "
                        "design window", true, showWindow, s)) {
        showWindow = true;
        m_raise = true;
    }
    ImGui::SameLine();
    if (cadicon::button("##frame", Icon::Frame, "Frame the part in the viewport", m_frame != nullptr, false, s)) frameLive();
    if (entityId != root) {
        ImGui::SameLine();
        if (cadicon::button("##up", Icon::Up, "Select the whole part: moving it moves all its bodies", true, false, s))
            m_d.sel.select(root);
    }
    ImGui::PopStyleVar();
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::BeginGroup();
    ui::title("%s", re->name.c_str());
    {
        DV3 lo(1e300), hi(-1e300);
        for (const SolidMesh& m : m_meshes)
            if (!m.verts.empty()) {
                lo = glm::min(lo, m.lo);
                hi = glm::max(hi, m.hi);
            }
        if (lo.x <= hi.x) ui::hint("%.1f x %.1f x %.1f mm", hi.x - lo.x, hi.y - lo.y, hi.z - lo.z);
        else ui::hint("building...");
    }
    ImGui::EndGroup();
    variantPicker();
    if (m_design.params.empty()) {
        ui::hint("No parameters: give the design some in its window, and\nthey can be set here.");
    } else {
        float labelW = 0.0f;
        for (const Param& p : m_design.params)
            labelW = std::max(labelW, ImGui::CalcTextSize(p.name.c_str()).x + ImGui::GetFontSize() * 0.6f);
        for (Param& p : m_design.params)
            if (paramField(p, labelW)) changed();
    }
    if (m_build.errors)
        ImGui::TextColored(kErrCol, "%d feature%s with errors", m_build.errors, m_build.errors == 1 ? "" : "s");
    ImGui::PopID();
}

// --- The part in the window --------------------------------------------------------------------

void CadTool::preview(ImVec2 size) {
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##canvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                                 ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(o, ImVec2(o.x + size.x, o.y + size.y), true);
    // The editor's own dark, a little lighter at the top: the part stands in
    // the window the way the scene stands in the viewport.
    {
        const ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
        const auto shade = [&](float k) {
            return ImGui::ColorConvertFloat4ToU32(ImVec4(std::min(1.0f, bg.x * k + 0.02f), std::min(1.0f, bg.y * k + 0.025f),
                                                         std::min(1.0f, bg.z * k + 0.035f), 1.0f));
        };
        dl->AddRectFilledMultiColor(o, ImVec2(o.x + size.x, o.y + size.y), shade(1.55f), shade(1.55f), shade(0.8f), shade(0.8f));
    }
    ImGuiIO& io = ImGui::GetIO();
    if (hovered) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
            m_yaw -= io.MouseDelta.x * 0.4f;
            m_pitch = std::clamp(m_pitch + io.MouseDelta.y * 0.4f, -89.0f, 89.0f);
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) m_pan += glm::vec2(io.MouseDelta.x, io.MouseDelta.y);
        if (io.MouseWheel != 0.0f) m_zoom = std::clamp(m_zoom * std::pow(1.15f, io.MouseWheel), 0.1f, 40.0f);
    }

    DV3 lo(1e300), hi(-1e300);
    for (const SolidMesh& m : m_meshes)
        if (!m.verts.empty()) {
            lo = glm::min(lo, m.lo);
            hi = glm::max(hi, m.hi);
        }
    if (lo.x > hi.x) { lo = DV3(-20.0, -20.0, 0.0); hi = DV3(20.0, 20.0, 20.0); }
    const glm::vec3 centre((lo + hi) * 0.5);
    const float radius = std::max(0.5f * static_cast<float>(glm::length(hi - lo)), 1.0f);
    const float yaw = glm::radians(m_yaw), pitch = glm::radians(m_pitch);
    // The view: Z up, looking at the centre from yaw/pitch.
    const glm::vec3 eye(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch));
    const glm::vec3 fwd = -eye;
    const glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0, 0, 1)));
    const glm::vec3 up = glm::cross(right, fwd);
    const float scale = 0.45f * std::min(size.x, size.y) / radius * m_zoom;
    const ImVec2 mid(o.x + 0.5f * size.x + m_pan.x, o.y + 0.5f * size.y + m_pan.y);
    m_pvCentre = centre;
    m_pvRight = right;
    m_pvUp = up;
    m_pvScale = scale;
    m_pvMid = mid;
    const auto project = [&](const glm::vec3& p, float& depth) {
        const glm::vec3 q = p - centre;
        depth = glm::dot(q, fwd);
        return ImVec2(mid.x + glm::dot(q, right) * scale, mid.y - glm::dot(q, up) * scale);
    };

    // The ground under it, as the viewport has one: a grid on the design's XY
    // plane at the part's foot, the X axis red and the Y axis green.
    {
        const double raw = radius * 0.5;
        const double mag = std::pow(10.0, std::floor(std::log10(raw)));
        const double step = raw / mag < 2.0 ? mag : raw / mag < 5.0 ? 2.0 * mag : 5.0 * mag;
        const int k = 8;
        const double gx = std::round(centre.x / step) * step, gy = std::round(centre.y / step) * step;
        const float z = static_cast<float>(lo.z);
        float d = 0.0f;
        for (int i = -k; i <= k; ++i) {
            const float x = static_cast<float>(gx + i * step), y = static_cast<float>(gy + i * step);
            const float x0 = static_cast<float>(gx - k * step), x1 = static_cast<float>(gx + k * step);
            const float y0 = static_cast<float>(gy - k * step), y1 = static_cast<float>(gy + k * step);
            const bool yAxis = std::abs(x) < step * 1e-3, xAxis = std::abs(y) < step * 1e-3;
            dl->AddLine(project({x, y0, z}, d), project({x, y1, z}, d),
                        yAxis ? IM_COL32(110, 190, 90, 150) : IM_COL32(255, 255, 255, 20), yAxis ? 1.5f : 1.0f);
            dl->AddLine(project({x0, y, z}, d), project({x1, y, z}, d),
                        xAxis ? IM_COL32(220, 90, 85, 150) : IM_COL32(255, 255, 255, 20), xAxis ? 1.5f : 1.0f);
        }
    }

    struct Tri {
        float depth;
        int body, index;
        ImVec2 p[3];
        ImU32 c;
    };
    std::vector<Tri> tris;
    std::vector<std::vector<ImVec2>> screen(m_meshes.size());
    std::vector<std::vector<float>> depth(m_meshes.size());
    const glm::vec3 light = glm::normalize(-fwd * 0.6f + up * 0.6f + right * 0.3f);
    for (std::size_t b = 0; b < m_meshes.size(); ++b) {
        const SolidMesh& m = m_meshes[b];
        if (b < m_design.bodies.size() && !m_design.bodies[b].visible) continue;
        screen[b].resize(m.verts.size());
        depth[b].resize(m.verts.size());
        for (std::size_t i = 0; i < m.verts.size(); ++i) screen[b][i] = project(glm::vec3(m.verts[i]), depth[b][i]);
        const glm::vec3 base = b < m_design.bodies.size() ? m_design.bodies[b].color : glm::vec3(0.6f);
        for (std::size_t t = 0; t < m.tris.size(); ++t) {
            const glm::ivec3& tr = m.tris[t];
            const glm::vec3 A(m.verts[static_cast<std::size_t>(tr.x)]), B(m.verts[static_cast<std::size_t>(tr.y)]),
                C(m.verts[static_cast<std::size_t>(tr.z)]);
            glm::vec3 n = glm::cross(B - A, C - A);
            const float l = glm::length(n);
            if (!(l > 0.0f)) continue;
            n /= l;
            if (glm::dot(n, fwd) >= 0.0f) continue;   // facing away
            const float lit = 0.35f + 0.65f * std::max(0.0f, glm::dot(n, light));
            glm::vec3 c = base * lit;
            const Tag tg = t < m.tags.size() ? m.tags[t] : kNoTag;
            if (tg != kNoTag && tg == m_pickedFace) c = glm::mix(c, glm::vec3(1.0f, 0.62f, 0.15f), 0.6f);
            else if (tg != kNoTag && tg == m_hoverFace) c = glm::mix(c, glm::vec3(1.0f), 0.25f);
            Tri q;
            q.depth = (depth[b][static_cast<std::size_t>(tr.x)] + depth[b][static_cast<std::size_t>(tr.y)] +
                       depth[b][static_cast<std::size_t>(tr.z)]) / 3.0f;
            q.body = static_cast<int>(b);
            q.index = static_cast<int>(t);
            q.p[0] = screen[b][static_cast<std::size_t>(tr.x)];
            q.p[1] = screen[b][static_cast<std::size_t>(tr.y)];
            q.p[2] = screen[b][static_cast<std::size_t>(tr.z)];
            q.c = col(c);
            tris.push_back(q);
        }
    }
    // Far first.
    std::sort(tris.begin(), tris.end(), [](const Tri& a, const Tri& b) { return a.depth > b.depth; });

    // Creases: edges between two faces (not the soft seam of a fillet), found
    // once per mesh, drawn with whichever of their two triangles faces the eye.
    if (m_creaseGen != m_meshGen || m_creases.size() != m_meshes.size()) {
        m_creaseGen = m_meshGen;
        m_creases.assign(m_meshes.size(), {});
        for (std::size_t b = 0; b < m_meshes.size(); ++b) {
            const SolidMesh& m = m_meshes[b];
            std::vector<std::vector<Crease>>& out = m_creases[b];
            out.assign(m.tris.size(), {});
            std::unordered_map<std::uint64_t, int> edgeTri;
            edgeTri.reserve(m.tris.size() * 3);
            const auto key = [](int a, int c) {
                return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) << 32) | static_cast<std::uint32_t>(c);
            };
            for (std::size_t t = 0; t < m.tris.size(); ++t)
                for (int k = 0; k < 3; ++k) edgeTri[key(m.tris[t][k], m.tris[t][(k + 1) % 3])] = static_cast<int>(t);
            const auto normal = [&](std::size_t t) {
                const glm::dvec3 n = glm::cross(m.verts[static_cast<std::size_t>(m.tris[t].y)] - m.verts[static_cast<std::size_t>(m.tris[t].x)],
                                                m.verts[static_cast<std::size_t>(m.tris[t].z)] - m.verts[static_cast<std::size_t>(m.tris[t].x)]);
                const double l = glm::length(n);
                return l > 0.0 ? n / l : glm::dvec3(0.0);
            };
            for (std::size_t t = 0; t < m.tris.size(); ++t)
                for (int k = 0; k < 3; ++k) {
                    const int a = m.tris[t][k], c = m.tris[t][(k + 1) % 3];
                    const auto it = edgeTri.find(key(c, a));
                    if (it == edgeTri.end()) continue;
                    const std::size_t u = static_cast<std::size_t>(it->second);
                    if (t < m.tags.size() && u < m.tags.size() && m.tags[t] == m.tags[u]) continue;
                    if (glm::dot(normal(t), normal(u)) > 0.985) continue;   // a soft seam (a fillet's edge)
                    out[t].push_back({a, c, static_cast<int>(u)});
                }
        }
    }
    std::vector<std::vector<char>> front(m_meshes.size());
    for (const Tri& q : tris) {
        std::vector<char>& f = front[static_cast<std::size_t>(q.body)];
        if (f.empty()) f.assign(m_meshes[static_cast<std::size_t>(q.body)].tris.size(), 0);
        f[static_cast<std::size_t>(q.index)] = 1;
    }
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    const ImU32 edgeCol = IM_COL32(14, 17, 24, 170);
    for (std::size_t i = 0; i < tris.size(); ++i) {
        const Tri& q = tris[i];
        dl->PrimReserve(3, 3);
        dl->PrimVtx(q.p[0], uv, q.c);
        dl->PrimVtx(q.p[1], uv, q.c);
        dl->PrimVtx(q.p[2], uv, q.c);
        if (m_edges) {
            // Each crease once: by this triangle when it faces the eye and the
            // one across does not -- or, both facing it, by the lower index.
            const std::vector<char>& f = front[static_cast<std::size_t>(q.body)];
            for (const Crease& c : m_creases[static_cast<std::size_t>(q.body)][static_cast<std::size_t>(q.index)])
                if (!f[static_cast<std::size_t>(c.other)] || q.index < c.other)
                    dl->AddLine(screen[static_cast<std::size_t>(q.body)][static_cast<std::size_t>(c.a)],
                                screen[static_cast<std::size_t>(q.body)][static_cast<std::size_t>(c.b)], edgeCol, 1.0f);
        }
    }

    // The selected sketch, where it lies.
    if (const Feature* f = selected(); f && f->kind == FeatureKind::Sketch) {
        const Frame fr = sketchFrame(m_build, f->id);
        float dz = 0.0f;
        for (const SkCurve& c : f->sketch.curves) {
            if (c.fixed) continue;
            Seg2 s;
            if (c.type == CurveType::Line) {
                const SkPoint* a = f->sketch.point(c.p0);
                const SkPoint* b = f->sketch.point(c.p1);
                if (!a || !b) continue;
                s.a = a->p;
                s.b = b->p;
            } else {
                const SkPoint* ctr = f->sketch.point(c.c);
                if (!ctr) continue;
                s.arc = true;
                s.c = ctr->p;
                s.r = f->sketch.radius(c);
                f->sketch.arcAngles(c, s.a0, s.sweep);
            }
            const std::vector<DV2> pts = tessellate(s, std::max(0.05, radius * 0.003));
            for (std::size_t i = 0; i + 1 < pts.size(); ++i)
                dl->AddLine(project(glm::vec3(fr.world(pts[i])), dz), project(glm::vec3(fr.world(pts[i + 1])), dz),
                            c.construction ? IM_COL32(230, 160, 60, 200) : IM_COL32(120, 200, 255, 255), 1.6f);
        }
        const float s = radius * 0.6f;
        ImVec2 q[4];
        for (int k = 0; k < 4; ++k)
            q[k] = project(glm::vec3(fr.world(DV2((k == 1 || k == 2) ? s : -s, k >= 2 ? s : -s))), dz);
        dl->AddPolyline(q, 4, IM_COL32(120, 200, 255, 90), ImDrawFlags_Closed, 1.0f);
    }

    // Hover and pick: the nearest triangle under the mouse.
    m_hoverFace = kNoTag;
    if (hovered) {
        const ImVec2 mp = io.MousePos;
        for (auto it = tris.rbegin(); it != tris.rend(); ++it) {
            const ImVec2 a = it->p[0], b = it->p[1], c = it->p[2];
            const float d = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
            if (std::abs(d) < 1e-6f) continue;
            const float w0 = ((b.y - c.y) * (mp.x - c.x) + (c.x - b.x) * (mp.y - c.y)) / d;
            const float w1 = ((c.y - a.y) * (mp.x - c.x) + (a.x - c.x) * (mp.y - c.y)) / d;
            if (w0 < 0.0f || w1 < 0.0f || w0 + w1 > 1.0f) continue;
            const SolidMesh& m = m_meshes[static_cast<std::size_t>(it->body)];
            if (static_cast<std::size_t>(it->index) < m.tags.size()) m_hoverFace = m.tags[static_cast<std::size_t>(it->index)];
            break;
        }
        if (m_hoverFace != kNoTag) {
            const bool flat = m_build.faces.count(m_hoverFace) > 0;
            ImGui::SetTooltip("%s%s", faceName(m_design, m_hoverFace).c_str(), flat ? "\nclick: pick it (to sketch on, ...)" : "");
        }
        if (clicked) {
            m_pickedFace = m_hoverFace;
            if (m_pickedFace != kNoTag) {
                // The feature that made it, selected (a sketch's own stays selected).
                const int fid = tagFeature(m_pickedFace);
                const Feature* sel = selected();
                if (!(sel && (sel->kind == FeatureKind::Shell || sel->kind == FeatureKind::Mirror ||
                              sel->kind == FeatureKind::Sketch)) && m_design.feature(fid))
                    m_selFeature = fid;
            }
        }
    }

    // The view's buttons over its top left corner, framing it in the scene
    // over its top right.
    const float s = smallSize();
    ImGui::SetCursorScreenPos(ImVec2(o.x + 6.0f, o.y + 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
    struct V {
        const char* id;
        Icon icon;
        const char* tip;
        float yaw, pitch;
    };
    static const V views[] = {{"##iso", Icon::ViewIso, "Isometric", 35.0f, 28.0f},
                              {"##top", Icon::ViewTop, "From the top", -90.0f, 89.0f},
                              {"##front", Icon::ViewFront, "From the front", -90.0f, 0.0f},
                              {"##right", Icon::ViewRight, "From the right", 0.0f, 0.0f},
                              {"##back", Icon::ViewBack, "From the back", 90.0f, 0.0f}};
    for (const V& v : views) {
        const bool on = m_yaw == v.yaw && m_pitch == v.pitch && m_pan == glm::vec2(0.0f);
        if (cadicon::button(v.id, v.icon, v.tip, true, on, s)) {
            m_yaw = v.yaw;
            m_pitch = v.pitch;
            m_pan = glm::vec2(0.0f);
            m_zoom = 1.0f;
        }
        ImGui::SameLine();
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (cadicon::button("##zout", Icon::ZoomOut, "Zoom out (or the wheel)", true, false, s)) m_zoom = std::max(0.1f, m_zoom / 1.25f);
    ImGui::SameLine();
    if (cadicon::button("##zin", Icon::ZoomIn, "Zoom in (or the wheel)", true, false, s)) m_zoom = std::min(40.0f, m_zoom * 1.25f);
    ImGui::SameLine();
    if (cadicon::button("##tl", Icon::TurnLeft, "Turn it left (or drag with the right button)", true, false, s)) m_yaw += 15.0f;
    ImGui::SameLine();
    if (cadicon::button("##tr", Icon::TurnRight, "Turn it right", true, false, s)) m_yaw -= 15.0f;
    ImGui::SameLine(0.0f, 8.0f);
    cadicon::toggle("##edges", Icon::Edges, "Edges: the creases drawn", m_edges, s);
    ImGui::SetCursorScreenPos(ImVec2(o.x + size.x - s - 6.0f, o.y + 6.0f));
    if (cadicon::button("##scene", Icon::Frame, "Show the part in the 3D viewport (frame it there)", m_frame != nullptr, false, s))
        frameLive();
    ImGui::PopStyleVar();
    if (m_pickedFace != kNoTag) {
        ImGui::SetCursorScreenPos(ImVec2(o.x + 6.0f, o.y + size.y - s - 6.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
        if (cadicon::button("##skon", Icon::Sketch, "Sketch on the picked face", m_build.faces.count(m_pickedFace) > 0, false, s))
            addFeature(FeatureKind::Sketch);
        ImGui::SameLine();
        if (cadicon::button("##unpick", Icon::ClearPick, "Let go of the picked face", true, false, s)) m_pickedFace = kNoTag;
        ImGui::PopStyleVar();
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "%s", faceName(m_design, m_pickedFace).c_str());
    } else {
        const char* how = "right-drag turn, middle-drag move, wheel zoom, click a face to pick it";
        if (ImGui::CalcTextSize(how).x < size.x - 16.0f) {
            ImGui::SetCursorScreenPos(ImVec2(o.x + 8.0f, o.y + size.y - ImGui::GetTextLineHeight() - 6.0f));
            ui::hint("%s", how);
        }
    }
    dl->PopClipRect();
}

} // namespace cadui
