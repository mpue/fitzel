#include "ProcGraphPanel.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include "Command.hpp"
#include "Component.hpp"
#include "EditorContext.hpp"
#include "FolderDialog.hpp"   // the SVG node's Browse...
#include "Modifiers.hpp"      // ModifierStackComponent: smooth shading
#include "ProcNodeKit.hpp"    // appendMesh, flipFaces: a prefab's parts as one mesh (Realize)
#include "ProcPresets.hpp"
#include "SceneGraph.hpp"     // resolve, compose: where a prefab's parts sit
#include "UiStyle.hpp"
#include "ViewportFrame.hpp"

namespace procui {

namespace {

// --- A number without a drag --------------------------------------------------
// ui::stepper, plus one thing a graph needs that a modelling panel does not: a
// ring's radius goes from 20 to 200, and nobody should click a stepper ninety
// times. So the value in the middle is a button that turns into a text field --
// one click, type, Enter. Typing is the one way to a far-away value that needs
// no steady hand at all.
ImGuiID g_typing    = 0;
char    g_typeBuf[64] = {};
bool    g_typeFocus = false;

// The harness's probe (Panel::probe) for this frame, and the call that feeds
// it the item just drawn.
const std::function<void(const std::string&, ImVec2, ImVec2)>* g_probe = nullptr;
void tell(const std::string& key) {
    if (g_probe && *g_probe) (*g_probe)(key, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
}

bool numberField(const char* id, float& v, float step, float lo, float hi,
                 const char* fmt, float width, const std::string& key) {
    const float em = ImGui::GetFontSize();
    const bool  bounded = hi > lo;
    auto clampV = [&](float x) { return bounded ? std::clamp(x, lo, hi) : x; };
    bool changed = false;
    ImGui::PushID(id);
    const ImGuiID me = ImGui::GetID("##value");
    const ImVec2 bs(std::max(em * 1.6f, 26.0f), ImGui::GetFrameHeight() + em * 0.35f);
    const float  mid = std::max(width - 2.0f * bs.x - 6.0f, em * 2.5f);
    if (ImGui::Button("-", bs)) { v = clampV(v - step); changed = true; }
    tell(key + "-");
    ImGui::SetItemTooltip("%g less", step);
    ImGui::SameLine(0.0f, 3.0f);
    if (g_typing == me) {
        ImGui::SetNextItemWidth(mid);
        if (g_typeFocus) { ImGui::SetKeyboardFocusHere(); g_typeFocus = false; }
        const ImGuiStyle& st = ImGui::GetStyle();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                            ImVec2(st.FramePadding.x, std::max(0.0f, (bs.y - em) * 0.5f)));
        const bool enter = ImGui::InputText("##value", g_typeBuf, sizeof g_typeBuf,
                                            ImGuiInputTextFlags_EnterReturnsTrue |
                                            ImGuiInputTextFlags_CharsScientific |
                                            ImGuiInputTextFlags_AutoSelectAll);
        tell(key + "=");
        ImGui::PopStyleVar();
        if (enter || ImGui::IsItemDeactivated()) {
            char* end = nullptr;
            const float t = std::strtof(g_typeBuf, &end);
            if (end != g_typeBuf && std::isfinite(t)) { v = clampV(t); changed = true; }
            g_typing = 0;
        }
    } else {
        char buf[64];
        std::snprintf(buf, sizeof buf, fmt, v);
        const ImVec4 frame = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
        ImGui::PushStyleColor(ImGuiCol_Button, frame);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, frame);
        if (ImGui::Button(buf, ImVec2(mid, bs.y))) {
            g_typing = me;
            std::snprintf(g_typeBuf, sizeof g_typeBuf, "%g", v);
            g_typeFocus = true;
        }
        tell(key + "=");
        ImGui::PopStyleColor(3);
        ImGui::SetItemTooltip("Click to type a value");
    }
    ImGui::SameLine(0.0f, 3.0f);
    if (ImGui::Button("+", bs)) { v = clampV(v + step); changed = true; }
    tell(key + "+");
    ImGui::SetItemTooltip("%g more", step);
    ImGui::PopID();
    return changed;
}

// The node's colour, by what kind of step it is: shapes, combining, copies,
// detail, look. Muted, so the selection and the output flag stay the loudest
// things on the canvas.
ImVec4 categoryTint(const std::string& cat) {
    if (cat == "Shapes")  return ImVec4(0.20f, 0.45f, 0.45f, 1.0f);
    if (cat == "Curves")  return ImVec4(0.22f, 0.40f, 0.58f, 1.0f);
    if (cat == "Points")  return ImVec4(0.50f, 0.48f, 0.20f, 1.0f);
    if (cat == "Combine") return ImVec4(0.32f, 0.36f, 0.45f, 1.0f);
    if (cat == "Copies")  return ImVec4(0.42f, 0.30f, 0.52f, 1.0f);
    if (cat == "Detail")  return ImVec4(0.55f, 0.38f, 0.20f, 1.0f);
    if (cat == "Deform")  return ImVec4(0.40f, 0.44f, 0.24f, 1.0f);
    if (cat == "Buildings")  return ImVec4(0.48f, 0.34f, 0.28f, 1.0f);
    if (cat == "Structures") return ImVec4(0.30f, 0.42f, 0.30f, 1.0f);
    if (cat == "Look")    return ImVec4(0.55f, 0.26f, 0.38f, 1.0f);
    return ImVec4(0.35f, 0.35f, 0.35f, 1.0f);
}
ImU32 col(const ImVec4& c, float a = 1.0f) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * a)); }

// --- Layout -------------------------------------------------------------------
// The canvas places every node itself; nobody drags one. Rows by distance from
// the end of the graph -- the output at the bottom, everything a step needs
// above it, as far up as its longest way down -- so each branch ends just above
// what it feeds. Within a row a node sits over the input it feeds (the
// barycentre of its consumers' input dots), pushed aside only as far as the
// row's neighbours need.
struct Layout {
    std::unordered_map<int, ImVec2> pos;   // top-left, in canvas units
    std::unordered_map<int, float>  width; // a node with many inputs is wider
    ImVec2 size{0.0f, 0.0f};
    float w(int id) const {
        auto it = width.find(id);
        return it == width.end() ? 0.0f : it->second;
    }
};

// Where on node `n` (top-left `p`, width `w`) input `slot` of `slots` sits.
float portX(const ImVec2& p, float w, int slot, int slots) {
    return p.x + w * static_cast<float>(slot + 1) / static_cast<float>(slots + 1);
}
int shownSlots(const proc::Node& n) {
    // A merge shows one dot more than it has wires: the free one to add to.
    return n.variadic() ? static_cast<int>(n.inputs.size()) + 1 : n.inputSlots();
}

// `w` is a node's least width; `dotGap` the room each input dot needs, so a
// merge of ten strands is wide enough that no two of its dots share a pixel of
// their click squares.
Layout layoutGraph(const proc::Graph& g, float w, float h, float gapX, float gapY, float pad,
                   float dotGap) {
    Layout L;
    for (const auto& n : g.nodes)
        L.width[n->id] = std::max(w, static_cast<float>(shownSlots(*n) + 1) * dotGap);
    // Who reads each node, and at which slot.
    std::unordered_map<int, std::vector<std::pair<int, int>>> readers;
    for (const auto& n : g.nodes)
        for (std::size_t s = 0; s < n->inputs.size(); ++s)
            if (n->inputs[s] >= 0 && g.find(n->inputs[s]))
                readers[n->inputs[s]].push_back({n->id, static_cast<int>(s)});

    // Rank = longest way down to a node nobody reads (0). Memoised; a loop
    // (only possible from a hand-edited file) is cut where it is met.
    std::unordered_map<int, int> rank;
    std::unordered_map<int, int> state;   // 1 visiting, 2 done
    std::function<int(int)> rankOf = [&](int id) -> int {
        if (state[id] == 2) return rank[id];
        if (state[id] == 1) return 0;
        state[id] = 1;
        int r = 0;
        for (const auto& [reader, slot] : readers[id]) r = std::max(r, rankOf(reader) + 1);
        rank[id] = r;
        state[id] = 2;
        return r;
    };
    int maxRank = 0;
    for (const auto& n : g.nodes) maxRank = std::max(maxRank, rankOf(n->id));

    std::vector<std::vector<int>> rows(static_cast<std::size_t>(maxRank + 1));
    for (const auto& n : g.nodes) rows[static_cast<std::size_t>(rank[n->id])].push_back(n->id);

    // Bottom row first: everything above is placed over what it feeds.
    float maxX = 0.0f;
    for (int r = 0; r <= maxRank; ++r) {
        std::vector<int>& row = rows[static_cast<std::size_t>(r)];
        const float y = pad + static_cast<float>(maxRank - r) * (h + gapY);
        std::vector<std::pair<float, int>> want;
        for (std::size_t i = 0; i < row.size(); ++i) {
            float sum = 0.0f;
            int   cnt = 0;
            for (const auto& [reader, slot] : readers[row[i]]) {
                auto it = L.pos.find(reader);
                const proc::Node* rn = g.find(reader);
                if (it == L.pos.end() || !rn) continue;
                sum += portX(it->second, L.w(reader), slot, shownSlots(*rn));
                ++cnt;
            }
            const float x = cnt > 0 ? sum / static_cast<float>(cnt) - 0.5f * L.w(row[i])
                                    : pad + static_cast<float>(i) * (w + gapX);
            want.push_back({x, row[i]});
        }
        std::stable_sort(want.begin(), want.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        float next = -1e9f;
        for (auto& [x, id] : want) {
            x = std::max(x, next);
            next = x + L.w(id) + gapX;
            L.pos[id] = ImVec2(x, y);
        }
        rows[static_cast<std::size_t>(r)].clear();
        for (const auto& [x, id] : want) rows[static_cast<std::size_t>(r)].push_back(id);
    }
    // Then back down: a node that takes inputs sits under the middle of them
    // (a merge under its ten strands, not at their left end), the row's order
    // kept and its neighbours pushed aside only as far as they must.
    for (int r = maxRank - 1; r >= 0; --r) {
        std::vector<int>& row = rows[static_cast<std::size_t>(r)];
        float next = -1e9f;
        for (int id : row) {
            const proc::Node* n = g.find(id);
            float x = L.pos[id].x;
            float sum = 0.0f;
            int   cnt = 0;
            for (int in : n->inputs) {
                auto it = L.pos.find(in);
                if (in < 0 || it == L.pos.end()) continue;
                sum += it->second.x + 0.5f * L.w(in);
                ++cnt;
            }
            if (cnt > 0) x = sum / static_cast<float>(cnt) - 0.5f * L.w(id);
            x = std::max(x, next);
            next = x + L.w(id) + gapX;
            L.pos[id].x = x;
        }
    }
    // Shift everything right if a row was pushed past the left edge.
    float minX = 1e9f;
    for (const auto& [id, p] : L.pos) minX = std::min(minX, p.x);
    const float dx = L.pos.empty() ? 0.0f : pad - minX;
    for (auto& [id, p] : L.pos) {
        p.x += dx;
        maxX = std::max(maxX, p.x + L.w(id));
    }
    L.size = ImVec2(maxX + pad, pad * 2.0f + static_cast<float>(maxRank + 1) * (h + gapY));
    return L;
}

// The canvas's measures, in text heights: everything scales with the zoom.
constexpr float kNodeW  = 10.0f;
constexpr float kNodeH  = 3.1f;
constexpr float kGapX   = 1.4f;
constexpr float kGapY   = 2.6f;
constexpr float kPad    = 1.5f;
constexpr float kDotGap = 2.2f;   // room each input dot needs on a node's top
constexpr float kGrid   = 1.0f;   // what a node let go of snaps to

float nodeWidth(const proc::Node& n) {
    return std::max(kNodeW, static_cast<float>(shownSlots(n) + 1) * kDotGap);
}

// The first spot from `want` on -- along the row, then the rows below -- where
// a node `w` wide stands clear of every node placed by hand. Where a new node
// goes once the graph is laid out by hand: below the picked one, beside it if
// that is taken, never on top of anything.
glm::vec2 freeSpot(const proc::Graph& g, glm::vec2 want, float w, int self) {
    for (int row = 0; row < 60; ++row)
        for (int k = 0; k < 60; ++k) {
            const glm::vec2 p = want + glm::vec2(static_cast<float>(k) * (kNodeW + kGapX),
                                                 static_cast<float>(row) * (kNodeH + kGapY));
            bool clear = true;
            for (const auto& n : g.nodes) {
                if (!n->placed || n->id == self) continue;
                const float nw = nodeWidth(*n);
                if (p.x < n->pos.x + nw + kGapX * 0.5f && n->pos.x < p.x + w + kGapX * 0.5f &&
                    p.y < n->pos.y + kNodeH + kGapY * 0.5f && n->pos.y < p.y + kNodeH + kGapY * 0.5f) {
                    clear = false;
                    break;
                }
            }
            if (clear) return p;
        }
    return want;
}

// Every node keeps the place the canvas gave it, from now on by hand: what the
// first move of any node does, so that moving one does not make the others
// jump to wherever a fresh layout would put them.
void pinAll(proc::Graph& g, const Layout& L, float em) {

    for (auto& n : g.nodes) {
        auto it = L.pos.find(n->id);
        if (it == L.pos.end() || n->placed) continue;
        n->pos    = glm::vec2(it->second.x / em, it->second.y / em);
        n->placed = true;
    }
}

float snapTo(float v, float step) { return std::round(v / step) * step; }

// Has the left button, held now or let go this frame, travelled past the drag
// threshold since it went down? GetMouseDragDelta says nothing until it has.
bool draggedLeft() {
    const ImVec2 d = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
    return d.x != 0.0f || d.y != 0.0f;
}

// --- A curve's points as handles ----------------------------------------------
// Any node whose settings hold a point list (a "points" text, as the Curve's
// does) gets handles in the viewport; the handles know no kind.
const std::string* pointsOf(const proc::Node& n) {
    for (const Property& pr : n.props())
        if (pr.kind == PropKind::Text && pr.key == "points")
            return static_cast<const std::string*>(pr.field(const_cast<proc::Node*>(&n)));
    return nullptr;
}
std::string* pointsOf(proc::Node& n) {
    return const_cast<std::string*>(pointsOf(static_cast<const proc::Node&>(n)));
}
bool closedOf(const proc::Node& n) {
    for (const Property& pr : n.props())
        if (pr.kind == PropKind::Bool && pr.key == "closed")
            return *static_cast<const bool*>(pr.field(const_cast<proc::Node*>(&n)));
    return false;
}

// A setting of node `n` by its file key and kind, or null: what the overlay
// reads off a node it knows only by kind (the Select points' box).
template <class T>
const T* settingOf(const proc::Node& n, const char* key, PropKind kind) {
    for (const Property& pr : n.props())
        if (pr.kind == kind && pr.key == key)
            return static_cast<const T*>(pr.field(const_cast<proc::Node*>(&n)));
    return nullptr;
}

// A Select points node's box or sphere, as the cook sees the node (after its
// expressions), with its handles: 0 the centre, 1 + 2*axis + (0 the + side,
// 1 the - side) a face of the box or the sphere's radius there. A handle
// whose setting follows an expression is the expression's and is not
// usable -- a drag would write a number the cook ignores.
struct SelShape {
    bool      box = false, ball = false;
    glm::vec3 center{0.0f}, size{0.0f}, half{0.0f};
    float     radius = 0.0f;
    bool      usable[7] = {};
    static int   axisOf(int i) { return (i - 1) / 2; }
    static float signOf(int i) { return (i - 1) % 2 ? -1.0f : 1.0f; }
    glm::vec3 at(int i) const {
        glm::vec3 p = center;
        if (i > 0) p[axisOf(i)] += signOf(i) * half[axisOf(i)];
        return p;
    }
};
bool selectShape(const proc::Graph& g, const proc::Node& n, SelShape& out) {
    out = SelShape{};
    if (std::string(n.typeId()) != "selectpoints") return false;
    std::unique_ptr<proc::Node> res = proc::resolved(g, n);
    const proc::Node& sn = res ? *res : n;
    const int*       by  = settingOf<int>(sn, "by", PropKind::EnumInt);
    const glm::vec3* ctr = settingOf<glm::vec3>(sn, "center", PropKind::Vec3);
    const glm::vec3* sz  = settingOf<glm::vec3>(sn, "size", PropKind::Vec3);
    const float*     rad = settingOf<float>(sn, "radius", PropKind::Float);
    out.box  = by && *by == 0 && ctr && sz;
    out.ball = by && *by == 1 && ctr && rad;
    if (!out.box && !out.ball) return false;
    out.center = *ctr;
    out.size   = out.box ? *sz : glm::vec3(0.0f);
    out.radius = out.ball ? *rad : 0.0f;
    out.half   = out.box ? 0.5f * glm::abs(*sz) : glm::vec3(std::max(*rad, 0.0f));
    auto driven = [&](const std::string& key, int c) {
        static const char* const xyz[] = {".x", ".y", ".z"};
        return n.exprs.count(key) > 0 || (c >= 0 && n.exprs.count(key + xyz[c]) > 0);
    };
    out.usable[0] = !driven("center", 0) && !driven("center", 1) && !driven("center", 2);
    for (int i = 1; i < 7; ++i) {
        const int k = SelShape::axisOf(i);
        // A box face moves its side, so the centre too.
        out.usable[i] = out.box ? !driven("size", k) && !driven("center", k) : !driven("radius", -1);
    }
    return true;
}

// Graph space -> world: back past the pivot the mesh was centred by, then the
// object's own transform.
glm::mat4 graphToWorld(const Entity& e, const MeshComponent& mc, const ProcGraphComponent& pg) {
    return meshModelOf(e, mc) * glm::translate(glm::mat4(1.0f), -pg.pivot);
}

// The axis a curve's handles do not drag along. A curve lying flat in one of
// the graph's planes stays in it -- a path on the ground, a profile standing
// up to be revolved -- and one that bends in all three is dragged across the
// ground. Ctrl at the grab, and Page Up/Down, move along this axis instead.
int squareAxis(const std::vector<glm::vec3>& pts) {
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (const glm::vec3& p : pts) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    const glm::vec3 ext = hi - lo;
    if (ext.y <= 1e-3f) return 1;
    if (ext.z <= 1e-3f) return 2;
    if (ext.x <= 1e-3f) return 0;
    return 1;
}

// Is a key that nudges a picked point held? The burst it starts is one undo
// step, closed once every one of them is up.
bool nudgeHeld() {
    return ImGui::IsKeyDown(ImGuiKey_UpArrow) || ImGui::IsKeyDown(ImGuiKey_DownArrow) ||
           ImGui::IsKeyDown(ImGuiKey_LeftArrow) || ImGui::IsKeyDown(ImGuiKey_RightArrow) ||
           ImGui::IsKeyDown(ImGuiKey_PageUp) || ImGui::IsKeyDown(ImGuiKey_PageDown);
}

// How far from a handle (pixels) the pointer still grabs it: well past the dot,
// for a hand that cannot land on five pixels -- the spline tool's reach. A "+"
// reaches a little less, so a point beside one wins.
constexpr float kPointReach = 14.0f;
constexpr float kPlusReach  = 11.0f;
// A dragged point lands on a tenth of a metre: what the list shows, and raster
// enough to swallow a tremor. A nudge moves by whole steps and needs none.
constexpr float kPointSnap  = 0.1f;

// A curve whose points are handles in the Scene window: the node that holds
// the point list, the points, and the matrix from them to the world -- the
// object's, after whatever moved the curve on its way to the node the window
// shows (proc::carried). `name` is the node's for a curve upstream, "" for
// the shown node's own points; the harness calls their handles "pt:path:3"
// and "pt:3".
struct HandleCurve {
    int                    node = -1;
    std::string            name;
    glm::mat4              toWorld{1.0f};
    std::vector<glm::vec3> pts;
    bool                   closed = false;

    std::string probe(const char* kind, int i) const {
        return std::string(kind) + (name.empty() ? "" : name + ":") + std::to_string(i);
    }
    int count() const { return static_cast<int>(pts.size()); }
    glm::vec3& at(int i) { return pts[static_cast<std::size_t>(i)]; }
    const glm::vec3& at(int i) const { return pts[static_cast<std::size_t>(i)]; }
    // The straight stretches between the points, and the middle of the one
    // after point i (where its "+" sits).
    int stretches() const { return count() < 2 ? 0 : (closed ? count() : count() - 1); }
    glm::vec3 mid(int i) const { return 0.5f * (at(i) + at((i + 1) % count())); }
};

// The curves whose points are handles while node `shown` is what the window
// shows: its own, if it holds a point list, and every one upstream whose line
// reaches it moved only as a whole -- the path of a pipe, the profile of a
// dome, a road's line under its railings. A bypassed one gives nothing
// downstream, and one whose list follows an expression is the expression's (a
// drag would write points the cook ignores). A Select points node shown has
// handles of its own instead (shapeHandles()).
std::vector<HandleCurve> handleCurves(const proc::Graph& g, int shown, const glm::mat4& model) {
    std::vector<HandleCurve> out;
    const proc::Node* sn = g.find(shown);
    if (!sn || std::string(sn->typeId()) == "selectpoints") return out;
    for (const proc::Carried& c : proc::carried(g, shown)) {
        const proc::Node* n = g.find(c.node);
        const std::string* src = n ? pointsOf(*n) : nullptr;
        if (!src || n->exprs.count("points") > 0 || (n->bypass && c.node != shown)) continue;
        HandleCurve h;
        h.node    = c.node;
        h.name    = c.node == shown ? std::string() : n->name;
        h.toWorld = model * c.xf;
        h.pts     = proc::parsePoints(*src);
        h.closed  = closedOf(*n) && h.count() >= 3;
        out.push_back(std::move(h));
    }
    return out;
}

} // namespace

// =============================================================================
// The object
// =============================================================================

namespace {

// One step of a graph's object for the undo history: the object itself, and
// the prefabs its graph had placed under it, before and after. A cook that
// changed the list takes the old placed objects out of the scene and puts new
// ones in, so undoing it has to swap them back -- the object's own snapshot
// alone would leave the new ones standing beside the old graph.
class ProcCookCmd : public Command {
public:
    ProcCookCmd(Entity rootBefore, Entity rootAfter, std::vector<Entity> madeBefore,
                std::vector<Entity> madeAfter)
        : m_rootBefore(std::move(rootBefore)), m_rootAfter(std::move(rootAfter)),
          m_madeBefore(std::move(madeBefore)), m_madeAfter(std::move(madeAfter)) {}
    void redo(Document& d) override { swapIn(d, m_madeBefore, m_madeAfter); assign(d, m_rootAfter); }
    void undo(Document& d) override { swapIn(d, m_madeAfter, m_madeBefore); assign(d, m_rootBefore); }
    const char* name() const override { return "Procedural"; }
    bool trivial() const {
        if (!sameEntity(m_rootBefore, m_rootAfter) || m_madeBefore.size() != m_madeAfter.size())
            return false;
        for (std::size_t i = 0; i < m_madeBefore.size(); ++i)
            if (!sameEntity(m_madeBefore[i], m_madeAfter[i])) return false;
        return true;
    }

private:
    static void assign(Document& d, const Entity& v) {
        if (Entity* e = d.find(v.id)) *e = v;
    }
    static void swapIn(Document& d, const std::vector<Entity>& out, const std::vector<Entity>& in) {
        auto& es = d.entities();
        es.erase(std::remove_if(es.begin(), es.end(), [&](const Entity& e) {
                     for (const Entity& o : out) if (o.id == e.id) return true;
                     return false;
                 }), es.end());
        for (const Entity& e : in) es.push_back(e);
    }
    Entity m_rootBefore, m_rootAfter;
    std::vector<Entity> m_madeBefore, m_madeAfter;
};

// Degrees in the scene's order (Rz * Ry * Rx) of a rotation matrix -- what
// an entity's rotation has to say for it to stand the way the graph put it.
glm::vec3 eulerOf(const glm::mat3& r) {
    const float y = std::asin(std::clamp(-r[0][2], -1.0f, 1.0f));
    const float x = std::atan2(r[1][2], r[2][2]);
    const float z = std::atan2(r[0][1], r[0][0]);
    return glm::degrees(glm::vec3(x, y, z));
}
glm::mat3 eulerMat(const glm::vec3& deg) {
    glm::mat4 m(1.0f);
    m = glm::rotate(m, glm::radians(deg.z), glm::vec3(0.0f, 0.0f, 1.0f));
    m = glm::rotate(m, glm::radians(deg.y), glm::vec3(0.0f, 1.0f, 0.0f));
    m = glm::rotate(m, glm::radians(deg.x), glm::vec3(1.0f, 0.0f, 0.0f));
    return glm::mat3(m);
}

} // namespace

Panel::Panel(Deps d) : m_d(std::move(d)) {}

std::vector<Entity> Panel::madeUnder(int owner) const {
    const std::vector<Entity>& es = m_d.ed.entities;
    std::vector<int> ids;
    for (const Entity& e : es)
        if (e.parent == owner && e.components.get<ProcMadeComponent>()) ids.push_back(e.id);
    // Everything below those, whatever depth (a prefab is a tree).
    for (bool grew = true; grew;) {
        grew = false;
        for (const Entity& e : es)
            if (e.parent >= 0 && std::find(ids.begin(), ids.end(), e.parent) != ids.end() &&
                std::find(ids.begin(), ids.end(), e.id) == ids.end()) {
                ids.push_back(e.id);
                grew = true;
            }
    }
    std::vector<Entity> out;
    for (const Entity& e : es)
        if (std::find(ids.begin(), ids.end(), e.id) != ids.end()) out.push_back(e);
    return out;
}

void Panel::placePrefabs(int owner) {
    EditorContext& ed = m_d.ed;
    // Which list this is, in one string: a placed object carries it, and a
    // cook that asks for the same list again finds it already there.
    std::string key;
    char buf[64];
    for (const proc::Instance& in : m_placeList) {
        key += in.prefab;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 3; ++r) {
                std::snprintf(buf, sizeof buf, ",%.4g", in.xf[c][r]);
                key += buf;
            }
        key += ';';
    }
    std::snprintf(buf, sizeof buf, "|%.4g,%.4g,%.4g", m_placePivot.x, m_placePivot.y, m_placePivot.z);
    key += buf;
    std::snprintf(buf, sizeof buf, "%016llx",
                  static_cast<unsigned long long>(std::hash<std::string>{}(key)));
    const std::string sig = buf;

    std::vector<int> roots;
    bool same = true;
    for (const Entity& e : ed.entities)
        if (e.parent == owner)
            if (const auto* pm = e.components.get<ProcMadeComponent>()) {
                roots.push_back(e.id);
                same = same && pm->sig == sig;
            }
    if (roots.size() != m_placeList.size()) same = false;
    if (same) return;

    // Out with the old...
    const int active = ed.sel.activeId();
    std::vector<int> gone;
    for (const Entity& e : madeUnder(owner)) gone.push_back(e.id);
    ed.entities.erase(std::remove_if(ed.entities.begin(), ed.entities.end(), [&](const Entity& e) {
                          return std::find(gone.begin(), gone.end(), e.id) != gone.end();
                      }), ed.entities.end());
    // ...in with the new: each a fresh copy of its prefab, hung under the
    // object where the graph put it -- in the object's own space, which is the
    // graph's moved by the pivot its mesh was centred by.
    std::vector<std::string> missing;
    for (const proc::Instance& in : m_placeList) {
        std::vector<Entity> ents = spawnPrefab ? spawnPrefab(in.prefab, ed.entityCounter)
                                               : std::vector<Entity>{};
        if (ents.empty()) {
            if (std::find(missing.begin(), missing.end(), in.prefab) == missing.end())
                missing.push_back(in.prefab);
            continue;
        }
        glm::mat3 m(in.xf);
        glm::vec3 len(glm::length(m[0]), glm::length(m[1]), glm::length(m[2]));
        for (int k = 0; k < 3; ++k) m[k] /= std::max(len[k], 1e-6f);
        // A mirrored copy cannot be an object; it stands the right way round.
        if (glm::determinant(m) < 0.0f) m[0] = -m[0];
        const float s = std::cbrt(std::max(len.x * len.y * len.z, 1e-9f));
        Entity& root = ents.front();
        root.parent        = owner;
        root.localCenter   = glm::vec3(in.xf[3]) - m_placePivot;
        root.localRotation = eulerOf(m * eulerMat(root.localRotation));
        root.center        = root.localCenter;
        root.rotation      = root.localRotation;
        if (std::fabs(s - 1.0f) > 1e-4f)
            for (std::size_t i = 0; i < ents.size(); ++i) {
                ents[i].half *= s;
                if (i > 0) ents[i].localCenter *= s;
            }
        auto tag = std::make_unique<ProcMadeComponent>();
        tag->sig = sig;
        root.components.items.push_back(std::move(tag));
        for (Entity& e : ents) ed.entities.push_back(std::move(e));
    }
    if (!missing.empty()) {
        m_note = "No prefab called";
        for (const std::string& n : missing) m_note += " \"" + n + "\"";
        m_note += " in this project.";
    }
    if (active >= 0 && ed.document.find(active)) ed.sel.select(active);
}

void Panel::bake(int id) {
    commit();
    EditorContext& ed = m_d.ed;
    Entity* e = ed.document.find(id);
    if (!e || !e->components.get<ProcGraphComponent>()) return;
    const Entity              before     = *e;
    const std::vector<Entity> madeBefore = madeUnder(id);
    auto& items = e->components.items;
    items.erase(std::remove_if(items.begin(), items.end(), [](const std::unique_ptr<ComponentBase>& c) {
                    return dynamic_cast<ProcGraphComponent*>(c.get()) != nullptr;
                }), items.end());
    // What the graph placed is no longer the graph's: no tag, so nothing ever
    // takes it out again -- it is the user's now, like anything else in the scene.
    for (Entity& x : ed.entities) {
        if (x.parent != id) continue;
        auto& xi = x.components.items;
        xi.erase(std::remove_if(xi.begin(), xi.end(), [](const std::unique_ptr<ComponentBase>& c) {
                     return dynamic_cast<ProcMadeComponent*>(c.get()) != nullptr;
                 }), xi.end());
    }
    std::vector<Entity> madeAfter;
    for (const Entity& m : madeBefore)
        if (const Entity* now = ed.document.find(m.id)) madeAfter.push_back(*now);
    ed.history.pushApplied(std::make_unique<ProcCookCmd>(before, *e, madeBefore, madeAfter));
    if (m_infoFor == id) m_infoFor = -1;
}

bool Panel::realizePrefab(const std::string& name, EditMesh& out) {
    if (!spawnPrefab) return false;
    int counter = 1 << 28;                  // scratch ids: these never enter the scene
    std::vector<Entity> ents = spawnPrefab(name, counter);
    if (ents.empty()) return false;
    scenegraph::resolve(ents);
    static const char* const kOk[] = {"mesh", "material", "physics", "prefab", "procgraph", "procmade"};
    EditMesh all;
    all.verts.clear();
    all.faces.clear();
    for (const Entity& e : ents) {
        for (const auto& c : e.components.items) {
            const std::string t = c->typeId();
            if (std::none_of(std::begin(kOk), std::end(kOk), [&](const char* k) { return t == k; }))
                return false;                // a model, a light, a script ...: not faces
        }
        const MeshComponent* mc = e.components.get<MeshComponent>();
        if (!mc) {
            if (e.type == EntityType::Empty) continue;   // a pivot, a group
            return false;                    // a part that is not an editable mesh
        }
        if (!e.activeInHierarchy) continue;  // switched off in the prefab: not drawn, not baked
        EditMesh m = mc->mesh;
        const glm::mat4 xf = scenegraph::compose(e.center, e.rotation, editmesh::fitScale(m, e.half));
        for (glm::vec3& v : m.verts) v = glm::vec3(xf * glm::vec4(v, 1.0f));
        if (glm::determinant(glm::mat3(xf)) < 0.0f) proc::kit::flipFaces(m);
        // Faces in the part's own material keep it: in the merged mesh "the
        // object's material" would be the procedural object's instead.
        if (const MaterialComponent* mat = e.components.get<MaterialComponent>(); mat && mat->material.valid()) {
            m.syncFaceMat();
            for (fitzel::AssetId& f : m.faceMat)
                if (!f.valid()) f = mat->material;
        }
        proc::kit::appendMesh(all, m);
    }
    if (all.faces.empty()) return false;
    out = std::move(all);
    return true;
}

void Panel::removePicked(Entity& e) {
    std::vector<int> ids = m_sel;
    if (ids.empty() && m_node >= 0) ids.push_back(m_node);
    if (ids.empty()) return;
    // One node taken out of a chain hands its place to its first input: the
    // pick goes there, so pressing the key again walks up the chain.
    int through = -1;
    if (ids.size() == 1)
        if (const proc::Node* n = e.components.get<ProcGraphComponent>()->graph.find(ids[0]))
            through = n->inputs.empty() ? -1 : n->inputs.front();
    change(e, [&](proc::Graph& g) {
        for (int id : ids) g.remove(id);
    });
    pickNode(through);
}

Entity* Panel::target() {
    EditorContext& ed = m_d.ed;
    if (!ed.sel.valid()) return nullptr;
    Entity& e = ed.entities[static_cast<std::size_t>(ed.sel.index())];
    return e.components.get<ProcGraphComponent>() ? &e : nullptr;
}

void Panel::change(Entity& e, const std::function<void(proc::Graph&)>& fn, bool cook) {
    if (m_editId != e.id) {
        commit();
        m_editId     = e.id;
        m_before     = e;
        m_madeBefore = madeUnder(e.id);
    }
    ProcGraphComponent* pg = e.components.get<ProcGraphComponent>();
    if (!pg) return;
    fn(pg->graph);
    if (cook) cookInto(e);
}

void Panel::commit() {
    if (m_editId < 0) return;
    EditorContext& ed = m_d.ed;
    // The prefabs the edit asked for go in first, so the step banks them.
    if (m_placeFor == m_editId) {
        placePrefabs(m_placeFor);
        m_placeFor = -1;
    }
    if (const Entity* e = ed.document.find(m_editId)) {
        auto cmd = std::make_unique<ProcCookCmd>(m_before, *e, m_madeBefore, madeUnder(m_editId));
        if (!cmd->trivial()) ed.history.pushApplied(std::move(cmd));
    }
    m_editId = -1;
    m_madeBefore.clear();
}

void Panel::cookInto(Entity& e) {
    ProcGraphComponent* pg = e.components.get<ProcGraphComponent>();
    if (!pg) return;
    MeshComponent* mc = e.components.get<MeshComponent>();
    if (!mc) {
        e.components.items.push_back(std::make_unique<MeshComponent>());
        mc = e.components.get<MeshComponent>();
        mc->mesh = EditMesh::box(e.half);
    }
    proc::CookInfo info;
    const proc::Geo geo = proc::cookGeo(pg->graph, pg->graph.output, &info);
    EditMesh m = proc::facesOf(geo);
    resolveBakes(e, *pg, geo, m);
    // Something to click, even when the output makes nothing (yet).
    if (m.faces.empty()) { m = EditMesh::box(glm::vec3(0.25f)); m.paint.clear(); }
    // The scale the object applies to its mesh (1 unless someone scaled it),
    // kept across the cook; the new geometry goes into the old mesh's space,
    // and the re-centre then moves the object by however far the middle of the
    // shape moved -- so what stayed the same in the graph stays put on screen.
    const glm::vec3 scale = editmesh::fitScale(mc->mesh, e.half);
    for (glm::vec3& v : m.verts) v -= pg->pivot;
    glm::vec3 mn, mx;
    m.bounds(mn, mx);
    const glm::vec3 shift = 0.5f * (mn + mx);
    mc->mesh = std::move(m);
    normalizeMeshEntity(m_d.ed.entities, e, *mc, scale);
    if (glm::dot(shift, shift) >= 1e-12f) pg->pivot += shift;
    // The prefabs it places go into the scene once the frame's drawing is
    // done -- that changes the entity list, which the panel is drawing from.
    m_placeFor   = e.id;
    m_placeList  = geo.instances;
    m_placePivot = pg->pivot;
    m_info     = std::move(info);
    m_infoFor  = e.id;
    m_infoHash = proc::hashOf(pg->graph);
}

Entity Panel::make(int preset, const std::function<void(proc::Graph&)>& tweak) {
    EditorContext& ed = m_d.ed;
    auto pg = std::make_unique<ProcGraphComponent>();
    pg->graph = procpreset::build(preset, ed.materials);
    if (tweak) tweak(pg->graph);
    const proc::Geo geo = proc::cookGeo(pg->graph, pg->graph.output);
    EditMesh m = proc::facesOf(geo);
    if (m.faces.empty()) { m = EditMesh::box(glm::vec3(0.25f)); m.paint.clear(); }
    pg->pivot = editmesh::recenter(m);
    glm::vec3 mn, mx;
    m.bounds(mn, mx);

    Entity e;
    e.type = EntityType::Box;
    const auto& presets = procpreset::list();
    e.name = preset >= 0 && preset < static_cast<int>(presets.size()) ? presets[static_cast<std::size_t>(preset)].name
                                                                       : "Procedural";
    e.id   = -1;   // the caller's to hand out, one per copy
    e.half = glm::max(0.5f * (mx - mn), glm::vec3(1e-3f));
    resolveBakes(e, *pg, geo, m);
    auto mc = std::make_unique<MeshComponent>();
    mc->mesh = std::move(m);
    mc->touch();
    e.components.items.push_back(std::move(mc));
    e.components.items.push_back(std::move(pg));
    auto ms = std::make_unique<ModifierStackComponent>();
    ms->smooth      = true;
    ms->smoothAngle = 40.0f;
    e.components.items.push_back(std::move(ms));
    return e;
}

int Panel::create(int preset, const std::function<void(proc::Graph&)>& tweak, const std::string& name) {
    EditorContext& ed = m_d.ed;
    commit();
    auto pg = std::make_unique<ProcGraphComponent>();
    pg->graph = procpreset::build(preset, ed.materials);
    if (tweak) tweak(pg->graph);
    const proc::Geo geo = proc::cookGeo(pg->graph, pg->graph.output);
    EditMesh m = proc::facesOf(geo);
    if (m.faces.empty()) { m = EditMesh::box(glm::vec3(0.25f)); m.paint.clear(); }
    pg->pivot = editmesh::recenter(m);
    glm::vec3 mn, mx;
    m.bounds(mn, mx);
    const glm::vec3 half = glm::max(0.5f * (mx - mn), glm::vec3(1e-3f));

    Entity e;
    e.type = EntityType::Box;
    const auto& presets = procpreset::list();
    e.name = preset >= 0 && preset < static_cast<int>(presets.size()) ? presets[static_cast<std::size_t>(preset)].name
                                                                       : "Procedural";
    if (!name.empty()) e.name = name;
    e.id   = ed.entityCounter++;
    e.half = half;
    resolveBakes(e, *pg, geo, m);
    // Far enough ahead to see the whole of it, standing on the ground there.
    const float reach = std::max({half.x, half.y, half.z});
    const glm::vec3 at = m_d.spawnPoint ? m_d.spawnPoint(std::max(20.0f, 2.5f * reach))
                                        : glm::vec3(0.0f);
    e.center = e.localCenter = at + glm::vec3(0.0f, half.y, 0.0f);
    auto mc = std::make_unique<MeshComponent>();
    mc->mesh = std::move(m);
    mc->touch();
    e.components.items.push_back(std::move(mc));
    e.components.items.push_back(std::move(pg));
    // Round things read as round: tubes and rings shaded smooth, creases kept.
    auto ms = std::make_unique<ModifierStackComponent>();
    ms->smooth      = true;
    ms->smoothAngle = 40.0f;
    e.components.items.push_back(std::move(ms));

    const int id = e.id;
    ed.history.push(std::make_unique<AddEntityCmd>(std::move(e)), ed.document);
    ed.sel.select(id);
    m_node = -1;
    m_nodeOf = -1;
    ed.status = std::string("Made a procedural object: ") +
                (!name.empty() ? name.c_str()
                 : preset >= 0 && preset < static_cast<int>(presets.size())
                     ? presets[static_cast<std::size_t>(preset)].name : "Procedural") + ".";
    return id;
}

int Panel::shownNode(const Entity& e, const proc::Graph& g) const {
    // Only once the window has shown this object: until then the picked node
    // is another graph's.
    return (m_nodeOf == e.id && g.find(m_node)) ? m_node : g.output;
}

bool Panel::handles(const ViewportFrame& view) {
    g_probe   = &probe;
    m_ptHover = m_plusHover = -1;
    m_ptHoverNode = m_plusHoverNode = -1;
    m_ptKeys  = false;
    Entity* e = m_open ? target() : nullptr;
    ProcGraphComponent* pg = e ? e->components.get<ProcGraphComponent>() : nullptr;
    const MeshComponent* mc = e ? e->components.get<MeshComponent>() : nullptr;
    proc::Node* node = (pg && mc && m_nodeOf == e->id) ? pg->graph.find(m_node) : nullptr;
    if (node && std::string(node->typeId()) == "selectpoints") {
        m_pt     = -1;
        m_ptDrag = false;
        return shapeHandles(view, *e, *pg, *mc, *node);
    }
    m_shHover = -1;
    m_shDrag  = false;
    std::vector<HandleCurve> curves;
    if (pg && mc) curves = handleCurves(pg->graph, shownNode(*e, pg->graph), graphToWorld(*e, *mc, *pg));
    if (curves.empty()) {
        m_pt     = -1;
        m_ptDrag = false;
        return false;
    }
    auto curveOf = [&](int nodeId) -> HandleCurve* {
        for (HandleCurve& c : curves)
            if (c.node == nodeId) return &c;
        return nullptr;
    };
    if (m_ptFor != e->id || !curveOf(m_ptNode)) {
        // Another object, or a curve that has no handles now: nothing of it picked.
        m_ptFor  = e->id;
        m_ptNode = -1;
        m_pt     = -1;
        m_ptDrag = false;
    }
    if (HandleCurve* c = curveOf(m_ptNode); c && m_pt >= c->count()) m_pt = -1;
    auto screen = [&](const HandleCurve& c, const glm::vec3& p, ImVec2& out) {
        return view.project(glm::vec3(c.toWorld * glm::vec4(p, 1.0f)), out);
    };
    // A curve's points written back: one change, cooked. Its undo step stays
    // open while a drag or a burst of nudges goes on (see draw()).
    auto write = [&](const HandleCurve& c) {
        const std::string text = proc::formatPoints(c.pts);
        const int nodeId = c.node;
        change(*e, [&](proc::Graph& g) {
            if (proc::Node* nn = g.find(nodeId))
                if (std::string* s = pointsOf(*nn)) *s = text;
        });
    };
    // Where the pointer's ray meets the plane the grabbed point moves in, in
    // the curve's own space.
    auto rayOnPlane = [&](const HandleCurve& c, glm::vec3& hit) {
        glm::vec3 ro, rd;
        view.mouseRay(ro, rd);
        const glm::mat4 toCurve = glm::inverse(c.toWorld);
        const glm::vec3 o(toCurve * glm::vec4(ro, 1.0f));
        const glm::vec3 d(toCurve * glm::vec4(rd, 0.0f));
        const int   k   = m_ptAxis;
        const float len = glm::length(d);
        // A plane seen edge-on gives no sensible hit: the point holds still.
        if (len < 1e-9f || std::abs(d[k]) < 0.03f * len) return false;
        const float t = (m_ptStart[k] - o[k]) / d[k];
        if (t <= 0.0f) return false;
        hit = o + d * t;
        return true;
    };
    const ImGuiIO& io = ImGui::GetIO();

    // --- What the pointer is over: a point first, else a stretch's "+" ---------
    if (view.hovered && !m_ptDrag) {
        float best = kPointReach;
        for (const HandleCurve& c : curves)
            for (int i = 0; i < c.count(); ++i) {
                ImVec2 s;
                if (!screen(c, c.at(i), s)) continue;
                const float d = std::hypot(s.x - view.mousePos.x, s.y - view.mousePos.y);
                if (d < best) { best = d; m_ptHover = i; m_ptHoverNode = c.node; }
            }
        if (m_ptHover < 0) {
            best = kPlusReach;
            for (const HandleCurve& c : curves)
                for (int i = 0; i < c.stretches(); ++i) {
                    ImVec2 s;
                    if (!screen(c, c.mid(i), s)) continue;
                    const float d = std::hypot(s.x - view.mousePos.x, s.y - view.mousePos.y);
                    if (d < best) { best = d; m_plusHover = i; m_plusHoverNode = c.node; }
                }
        }
    }
    // The harness clicks handles by name, like the window's own controls.
    if (g_probe && *g_probe) {
        for (const HandleCurve& c : curves)
            for (int i = 0; i < c.count() + c.stretches(); ++i) {
                ImVec2 s;
                const bool pt = i < c.count();
                if (!screen(c, pt ? c.at(i) : c.mid(i - c.count()), s)) continue;
                (*g_probe)(pt ? c.probe("pt:", i) : c.probe("plus:", i - c.count()),
                           ImVec2(s.x - 3.0f, s.y - 3.0f), ImVec2(s.x + 3.0f, s.y + 3.0f));
            }
    }

    // --- A press: grab a point, or put a new one in on a stretch ---------------
    auto grab = [&](const HandleCurve& c, int i) {
        m_ptNode   = c.node;
        m_pt       = i;
        m_ptScroll = true;
        m_ptDrag   = true;
        m_ptMoved  = false;
        m_ptLift   = io.KeyCtrl;
        m_ptAxis   = squareAxis(c.pts);
        m_ptStart  = c.at(i);
        m_ptPress  = view.mousePos;
        m_ptGrab   = glm::vec3(0.0f);
        glm::vec3 hit;
        if (!m_ptLift && rayOnPlane(c, hit)) m_ptGrab = m_ptStart - hit;
    };
    if (view.hovered && !m_ptDrag && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (HandleCurve* c = curveOf(m_ptHoverNode); c && m_ptHover >= 0) {
            grab(*c, m_ptHover);
        } else if (HandleCurve* p = curveOf(m_plusHoverNode); p && m_plusHover >= 0) {
            // Halfway along the stretch, picked and held: a drag from the "+"
            // carries the new point straight on.
            const int at = m_plusHover + 1;
            const glm::vec3 mid = p->mid(m_plusHover);
            p->pts.insert(p->pts.begin() + at, mid);
            write(*p);
            grab(*p, at);
            m_plusHover = -1;
        } else {
            m_pt = -1;   // a click anywhere else lets the point go
        }
    }
    HandleCurve* held = m_pt >= 0 ? curveOf(m_ptNode) : nullptr;

    // --- The drag ----------------------------------------------------------------
    // Absolute from the press, like every drag here: where the pointer is now
    // says where the point is -- the gesture, not the journey -- so a hand
    // that overshoots and comes back leaves the point where it stopped.
    if (m_ptDrag) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !held) {
            m_ptDrag = false;
        } else {
            HandleCurve& c = *held;
            const ImVec2 mp = view.mousePos;
            // A press that has not travelled is a click: it picks, and changes nothing.
            if (std::hypot(mp.x - m_ptPress.x, mp.y - m_ptPress.y) >= io.MouseDragThreshold)
                m_ptMoved = true;
            if (m_ptMoved) {
                const int k  = m_ptAxis;
                glm::vec3 to = m_ptStart;
                bool      ok = false;
                if (m_ptLift) {
                    // Square to the plane: as far along the axis as the pointer
                    // went along the axis's picture on screen.
                    glm::vec3 axis(0.0f);
                    axis[k] = 1.0f;
                    ImVec2 a, b;
                    if (screen(c, m_ptStart, a) && screen(c, m_ptStart + axis, b)) {
                        const glm::vec2 v(b.x - a.x, b.y - a.y);
                        const float vv = glm::dot(v, v);
                        if (vv > 1.0f) {   // an axis pointing at the eye moves nothing
                            const glm::vec2 dm(mp.x - m_ptPress.x, mp.y - m_ptPress.y);
                            to[k] = snapTo(m_ptStart[k] + glm::dot(dm, v) / vv, kPointSnap);
                            ok = true;
                        }
                    }
                } else {
                    glm::vec3 hit;
                    if (rayOnPlane(c, hit)) {
                        to = hit + m_ptGrab;
                        for (int a = 0; a < 3; ++a) to[a] = a == k ? m_ptStart[k] : snapTo(to[a], kPointSnap);
                        ok = true;
                    }
                }
                if (ok && to != c.at(m_pt)) {
                    c.at(m_pt) = to;
                    write(c);
                }
            }
        }
    }

    // --- Keys, for the picked point while the pointer is on the scene ----------
    if (held && view.hovered && !m_ptDrag && !io.WantTextInput) {
        HandleCurve& c = *held;
        // The Delete key is the point's: never the object's, nor the window's
        // (picked from the list, the window may still have the focus).
        m_ptKeys      = true;
        m_ptKeysFrame = ImGui::GetFrameCount();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
            if (c.count() > 2) {   // a curve keeps two at least
                c.pts.erase(c.pts.begin() + m_pt);
                write(c);
                // The one before is picked next: a second press -- meant or
                // not -- takes another point, never the whole object.
                m_pt = std::max(0, m_pt - 1);
            }
        } else {
            // Camera relative, because "left" means what you see. Of the two
            // axes in the plane, the one nearer the camera's right is
            // Left/Right; the other is Up/Down -- up on screen, or away from
            // the camera for a plane seen flat on. Page Up/Down go square to it.
            const float step = io.KeyShift ? 2.5f : 0.5f;
            const int   k = squareAxis(c.pts);
            const int   a = (k + 1) % 3, b = (k + 2) % 3;
            const glm::mat3 m3(c.toWorld);
            auto worldDir = [&](int ax) {
                glm::vec3 u(0.0f);
                u[ax] = 1.0f;
                const glm::vec3 w = m3 * u;
                return glm::length(w) > 1e-9f ? glm::normalize(w) : u;
            };
            const glm::vec3 fwd = glm::length(view.cameraFront) > 1e-6f ? glm::normalize(view.cameraFront)
                                                                       : glm::vec3(0.0f, 0.0f, -1.0f);
            glm::vec3 right = glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f));
            right = glm::length(right) > 1e-4f ? glm::normalize(right) : glm::vec3(1.0f, 0.0f, 0.0f);
            const glm::vec3 up = glm::cross(right, fwd);
            const glm::vec3 wa = worldDir(a), wb = worldDir(b);
            const bool  aRight = std::abs(glm::dot(wa, right)) >= std::abs(glm::dot(wb, right));
            const int   rAx = aRight ? a : b, uAx = aRight ? b : a;
            const glm::vec3 wr = aRight ? wa : wb, wu = aRight ? wb : wa;
            const float rSign = glm::dot(wr, right) >= 0.0f ? 1.0f : -1.0f;
            const float onUp  = glm::dot(wu, up);
            const float uSign = (std::abs(onUp) > 0.1f ? onUp : glm::dot(wu, fwd)) >= 0.0f ? 1.0f : -1.0f;
            // Page Up lifts a curve lying flat as the world sees it: one that
            // came in mirrored or turned over still goes up.
            const float kSign = worldDir(k).y < -0.5f ? -1.0f : 1.0f;
            glm::vec3 d(0.0f);
            if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) d[rAx] += rSign * step;
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow,  true)) d[rAx] -= rSign * step;
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow,    true)) d[uAx] += uSign * step;
            if (ImGui::IsKeyPressed(ImGuiKey_DownArrow,  true)) d[uAx] -= uSign * step;
            if (ImGui::IsKeyPressed(ImGuiKey_PageUp,     true)) d[k] += kSign * step;
            if (ImGui::IsKeyPressed(ImGuiKey_PageDown,   true)) d[k] -= kSign * step;
            if (d != glm::vec3(0.0f)) {
                c.at(m_pt) += d;
                m_ptNudge = true;
                write(c);
            }
        }
    }
    if (!nudgeHeld()) m_ptNudge = false;
    return m_ptDrag || m_ptHover >= 0 || m_plusHover >= 0;
}

bool Panel::shapeHandles(const ViewportFrame& view, Entity& e, ProcGraphComponent& pg,
                         const MeshComponent& mc, proc::Node& node) {
    m_shHover = -1;
    SelShape sh;
    if (!selectShape(pg.graph, node, sh)) {
        m_shDrag = false;
        return false;
    }
    const bool box = sh.box, ball = sh.ball;
    const glm::vec3 c = sh.center;
    auto axisOf = SelShape::axisOf;
    auto signOf = SelShape::signOf;
    const int nodeId = node.id;
    const glm::mat4 model   = graphToWorld(e, mc, pg);
    const glm::mat4 toGraph = glm::inverse(model);
    auto screen = [&](const glm::vec3& p, ImVec2& out) {
        return view.project(glm::vec3(model * glm::vec4(p, 1.0f)), out);
    };
    // The centre moves across the ground: where the pointer's ray meets the
    // level plane through it at the press.
    auto rayOnGround = [&](glm::vec3& hit) {
        glm::vec3 ro, rd;
        view.mouseRay(ro, rd);
        const glm::vec3 o(toGraph * glm::vec4(ro, 1.0f));
        const glm::vec3 d(toGraph * glm::vec4(rd, 0.0f));
        const float len = glm::length(d);
        if (len < 1e-9f || std::abs(d.y) < 0.03f * len) return false;
        const float t = (m_shCenter.y - o.y) / d.y;
        if (t <= 0.0f) return false;
        hit = o + d * t;
        return true;
    };
    // How far along graph axis `k` from `from` the pointer has gone since the
    // press, by the axis's picture on screen. False for an axis pointing at
    // the eye: it moves nothing.
    auto alongAxis = [&](const glm::vec3& from, int k, float& t) {
        glm::vec3 u(0.0f);
        u[k] = 1.0f;
        ImVec2 a, b;
        if (!screen(from, a) || !screen(from + u, b)) return false;
        const glm::vec2 v(b.x - a.x, b.y - a.y);
        const float vv = glm::dot(v, v);
        if (vv <= 1.0f) return false;
        const glm::vec2 dm(view.mousePos.x - m_shPress.x, view.mousePos.y - m_shPress.y);
        t = glm::dot(dm, v) / vv;
        return true;
    };
    const ImGuiIO& io = ImGui::GetIO();

    if (view.hovered && !m_shDrag) {
        float best = kPointReach;
        for (int i = 0; i < 7; ++i) {
            ImVec2 s;
            if (!sh.usable[i] || !screen(sh.at(i), s)) continue;
            const float d = std::hypot(s.x - view.mousePos.x, s.y - view.mousePos.y);
            // The centre wins a tie: a flat box's faces sit on top of it.
            if (d < best || (i == 0 && d <= best)) { best = d; m_shHover = i; }
        }
    }
    if (g_probe && *g_probe) {
        static const char* const names[] = {"sh:c", "sh:+x", "sh:-x", "sh:+y", "sh:-y", "sh:+z", "sh:-z"};
        for (int i = 0; i < 7; ++i) {
            ImVec2 s;
            if (sh.usable[i] && screen(sh.at(i), s))
                (*g_probe)(names[i], ImVec2(s.x - 3.0f, s.y - 3.0f), ImVec2(s.x + 3.0f, s.y + 3.0f));
        }
    }

    if (view.hovered && !m_shDrag && m_shHover >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_shHeld   = m_shHover;
        m_shDrag   = true;
        m_shMoved  = false;
        m_shLift   = io.KeyCtrl;
        m_shCenter = c;
        m_shSize   = sh.size;
        m_shRadius = sh.radius;
        m_shPress  = view.mousePos;
        m_shGrab   = glm::vec3(0.0f);
        glm::vec3 hit;
        if (m_shHeld == 0 && !m_shLift && rayOnGround(hit)) m_shGrab = c - hit;
    }
    if (m_shDrag) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || m_shHeld < 0) {
            m_shDrag = false;
        } else {
            const ImVec2 mp = view.mousePos;
            if (std::hypot(mp.x - m_shPress.x, mp.y - m_shPress.y) >= io.MouseDragThreshold) m_shMoved = true;
            glm::vec3 nc = m_shCenter, ns = m_shSize;
            float     nr = m_shRadius;
            bool      ok = false;
            if (m_shMoved && m_shHeld == 0) {
                // The centre: across the ground, or with Ctrl at the grab, up
                // and down.
                float t;
                glm::vec3 hit;
                if (m_shLift) {
                    if ((ok = alongAxis(m_shCenter, 1, t))) nc.y = snapTo(m_shCenter.y + t, kPointSnap);
                } else if ((ok = rayOnGround(hit))) {
                    nc.x = snapTo(hit.x + m_shGrab.x, kPointSnap);
                    nc.z = snapTo(hit.z + m_shGrab.z, kPointSnap);
                }
            } else if (m_shMoved) {
                const int   k = axisOf(m_shHeld);
                const float sgn = signOf(m_shHeld);
                const float h0 = box ? 0.5f * std::abs(m_shSize[k]) : std::max(m_shRadius, 0.0f);
                glm::vec3 face = m_shCenter;
                face[k] += sgn * h0;
                float t;
                if ((ok = alongAxis(face, k, t))) {
                    if (box && !io.KeyShift) {
                        // The face goes where it is dragged; the one across
                        // stays. Dragged past it, the box carries on out the
                        // other side -- never thinner than a tenth.
                        const float o = m_shCenter[k] - sgn * h0;
                        float f = snapTo(face[k] + t, kPointSnap);
                        if (std::abs(f - o) < kPointSnap) f = o + sgn * kPointSnap;
                        ns[k] = std::abs(f - o);
                        nc[k] = 0.5f * (f + o);
                    } else if (box) {
                        // Shift: both faces, the centre stays.
                        ns[k] = std::max(snapTo(2.0f * (h0 + sgn * t), kPointSnap), kPointSnap);
                    } else {
                        nr = std::max(snapTo(h0 + sgn * t, kPointSnap), 0.0f);
                    }
                }
            }
            if (ok && (nc != c || ns != sh.size || nr != sh.radius)) {
                change(e, [&](proc::Graph& g) {
                    proc::Node* nn = g.find(nodeId);
                    if (!nn) return;
                    for (const Property& pr : nn->props()) {
                        void* f = pr.field(nn);
                        if (pr.key == "center" && pr.kind == PropKind::Vec3) *static_cast<glm::vec3*>(f) = nc;
                        if (box && pr.key == "size" && pr.kind == PropKind::Vec3) *static_cast<glm::vec3*>(f) = ns;
                        if (ball && pr.key == "radius" && pr.kind == PropKind::Float) *static_cast<float*>(f) = nr;
                    }
                });
            }
        }
    }
    return m_shDrag || m_shHover >= 0;
}

void Panel::viewport(const ViewportFrame& view) {
    if (!m_open) return;
    Entity* e = target();
    if (!e) return;
    const ProcGraphComponent* pg = e->components.get<ProcGraphComponent>();
    const MeshComponent*      mc = e->components.get<MeshComponent>();
    if (!pg || !mc) return;
    const int node = shownNode(*e, pg->graph);
    const std::size_t h = proc::hashOf(pg->graph);
    if (m_overlayFor != e->id || m_overlayNode != node || m_overlayHash != h) {
        m_overlay     = proc::cookGeo(pg->graph, node);
        m_overlayFor  = e->id;
        m_overlayNode = node;
        m_overlayHash = h;
    }
    const glm::mat4 model = graphToWorld(*e, *mc, *pg);
    auto screen = [&](const glm::vec3& p, ImVec2& out) {
        return view.project(glm::vec3(model * glm::vec4(p, 1.0f)), out);
    };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 line = IM_COL32(90, 200, 255, 235);
    const ImU32 lit  = IM_COL32(255, 170, 40, 255);
    const ImU32 dim  = IM_COL32(205, 205, 215, 140);
    const proc::Node* hn = m_nodeOf == e->id ? pg->graph.find(m_node) : nullptr;
    // The curves whose points are handles (handles()): the shown node's own,
    // and those upstream that reach it moved only as a whole.
    const std::vector<HandleCurve> hcs = handleCurves(pg->graph, node, model);
    auto hscreen = [&](const HandleCurve& c, const glm::vec3& p, ImVec2& out) {
        return view.project(glm::vec3(c.toWorld * glm::vec4(p, 1.0f)), out);
    };
    // The line through the points as given, faint, under the curve: a smoothed
    // curve bends near it, not through the middle of each stretch.
    for (const HandleCurve& c : hcs)
        for (int i = 0; i < c.stretches(); ++i) {
            ImVec2 a, b;
            if (hscreen(c, c.at(i), a) && hscreen(c, c.at((i + 1) % c.count()), b))
                dl->AddLine(a, b, IM_COL32(205, 205, 215, 110), 1.0f);
        }
    // A Curve shown: its own points are the handles, and the dots of what it
    // made would only crowd them.
    const bool ownHandles = !hcs.empty() && hcs.front().node == node;
    const proc::Geo& g = m_overlay;
    for (const proc::Curve& c : g.curves) {
        const int n = static_cast<int>(c.pts.size());
        const int segs = c.loose ? 0 : c.closed ? n : n - 1;
        for (int i = 0; i < segs; ++i) {
            ImVec2 a, b;
            if (screen(c.pts[static_cast<std::size_t>(i)], a) &&
                screen(c.pts[static_cast<std::size_t>((i + 1) % n)], b))
                dl->AddLine(a, b, c.tag.empty() ? line : IM_COL32(120, 210, 170, 150), c.tag.empty() ? 2.0f : 1.0f);
        }
        // A building's markings (rooms, doors, windows) are many: lines, no points.
        if (ownHandles || !c.tag.empty()) continue;
        for (int i = 0; i < n; ++i) {
            ImVec2 s;
            if (!screen(c.pts[static_cast<std::size_t>(i)], s)) continue;
            const bool picked = g.hasSel && proc::Geo::curvePicked(c, i, true);
            dl->AddCircleFilled(s, picked ? 5.5f : 3.0f, picked ? lit : line);
        }
    }
    // The handles: a "+" halfway along each stretch, the points on top -- the
    // picked one lit, with where it is (and whose, when it is a curve upstream)
    // -- and while a point is lifted square to its plane, the line it travels on.
    for (const HandleCurve& c : hcs) {
        if (c.node == m_ptNode && m_ptDrag && m_ptMoved && m_ptLift) {
            glm::vec3 axis(0.0f);
            axis[m_ptAxis] = 1.0f;
            ImVec2 a, b;
            if (hscreen(c, m_ptStart - axis * 50.0f, a) && hscreen(c, m_ptStart + axis * 50.0f, b))
                dl->AddLine(a, b, IM_COL32(255, 210, 60, 120), 1.5f);
        }
        for (int i = 0; i < c.stretches(); ++i) {
            ImVec2 s;
            if (!hscreen(c, c.mid(i), s)) continue;
            const bool  hover = c.node == m_plusHoverNode && i == m_plusHover;
            const float r     = hover ? 6.5f : 4.5f;
            const ImU32 col   = hover ? IM_COL32(255, 255, 255, 255) : IM_COL32(215, 225, 235, 200);
            dl->AddCircleFilled(s, r, IM_COL32(20, 24, 30, 170));
            dl->AddCircle(s, r, col, 0, 1.5f);
            dl->AddLine(ImVec2(s.x - r * 0.55f, s.y), ImVec2(s.x + r * 0.55f, s.y), col, 1.5f);
            dl->AddLine(ImVec2(s.x, s.y - r * 0.55f), ImVec2(s.x, s.y + r * 0.55f), col, 1.5f);
        }
        for (int i = 0; i < c.count(); ++i) {
            ImVec2 s;
            if (!hscreen(c, c.at(i), s)) continue;
            const bool  picked = c.node == m_ptNode && i == m_pt;
            const bool  hover  = c.node == m_ptHoverNode && i == m_ptHover;
            const float rad    = picked ? 7.0f : (hover ? 6.5f : 5.0f);
            const ImU32 col    = picked ? IM_COL32(255, 210, 60, 255)
                               : hover  ? IM_COL32(210, 235, 255, 255)
                                        : IM_COL32(90, 180, 255, 235);
            dl->AddCircleFilled(s, rad, col);
            dl->AddCircle(s, rad, IM_COL32(0, 0, 0, 190), 0, 1.5f);
            if (picked || (hover && !c.name.empty())) {
                // A curve upstream says which node it is: the shown node's
                // settings are not the ones the point belongs to.
                const glm::vec3 p = c.at(i);
                char label[160];
                if (picked) std::snprintf(label, sizeof label, "%s%s%.1f  %.1f  %.1f", c.name.c_str(),
                                          c.name.empty() ? "" : "  ", p.x, p.y, p.z);
                else        std::snprintf(label, sizeof label, "%s", c.name.c_str());
                const ImVec2 at(s.x + rad + 3.0f, s.y + 2.0f);
                dl->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), IM_COL32(0, 0, 0, 200), label);
                dl->AddText(at, picked ? IM_COL32(255, 225, 140, 245) : IM_COL32(210, 235, 255, 235), label);
            }
        }
    }
    // A Select points picked that tests a box or a sphere: the box (its edges)
    // or the sphere (its three great circles) it tests, so what it reaches is
    // seen, not guessed from the lit dots -- and its handles (shapeHandles()):
    // the centre, and a face of the box or the sphere's skin on each axis.
    SelShape sh;
    if (hn && selectShape(pg->graph, *hn, sh)) {
        const ImU32 shape = IM_COL32(120, 255, 150, 230);
        // In short pieces, so an edge running past the camera still shows the
        // part in front of it.
        auto edge = [&](const glm::vec3& a, const glm::vec3& b) {
            constexpr int pieces = 16;
            for (int i = 0; i < pieces; ++i) {
                ImVec2 s0, s1;
                if (screen(glm::mix(a, b, float(i) / pieces), s0) &&
                    screen(glm::mix(a, b, float(i + 1) / pieces), s1))
                    dl->AddLine(s0, s1, shape, 1.75f);
            }
        };
        const glm::vec3 c = sh.center, hf = sh.half;
        if (sh.box) {
            auto C = [&](int i) {
                return c + glm::vec3(i & 1 ? hf.x : -hf.x, i & 2 ? hf.y : -hf.y, i & 4 ? hf.z : -hf.z);
            };
            for (int i = 0; i < 8; ++i)
                for (int bit : {1, 2, 4})
                    if (!(i & bit)) edge(C(i), C(i | bit));
        } else {
            constexpr int segs = 64;
            for (int axis = 0; axis < 3; ++axis)
                for (int i = 0; i < segs; ++i) {
                    auto P = [&](int k) {
                        const float t = 6.2831853f * float(k) / segs;
                        glm::vec3 o(0.0f);
                        o[(axis + 1) % 3] = std::cos(t) * hf.x;
                        o[(axis + 2) % 3] = std::sin(t) * hf.x;
                        return c + o;
                    };
                    ImVec2 s0, s1;
                    if (screen(P(i), s0) && screen(P(i + 1), s1)) dl->AddLine(s0, s1, shape, 1.75f);
                }
        }
        // The faces' handles squares in their axis's colour, the centre a
        // round one; the one under the pointer or held, lit and named.
        static const ImU32 axisCol[] = {IM_COL32(240, 90, 80, 255), IM_COL32(110, 220, 110, 255),
                                        IM_COL32(90, 150, 255, 255)};
        const int active = m_shDrag ? m_shHeld : m_shHover;
        for (int i = 6; i >= 0; --i) {
            ImVec2 s;
            if (!sh.usable[i] || !screen(sh.at(i), s)) continue;
            const bool  hot = i == active;
            const float r   = hot ? 7.0f : 5.5f;
            const ImU32 col = hot ? IM_COL32(255, 210, 60, 255)
                            : i == 0 ? shape : axisCol[SelShape::axisOf(i)];
            if (i == 0) dl->AddCircleFilled(s, r, col);
            else        dl->AddRectFilled(ImVec2(s.x - r, s.y - r), ImVec2(s.x + r, s.y + r), col);
            if (i == 0) dl->AddCircle(s, r, IM_COL32(0, 0, 0, 190), 0, 1.5f);
            else        dl->AddRect(ImVec2(s.x - r, s.y - r), ImVec2(s.x + r, s.y + r), IM_COL32(0, 0, 0, 190), 0.0f, 0, 1.5f);
            if (hot) {
                char label[80];
                if (i == 0)
                    std::snprintf(label, sizeof label, "%.1f  %.1f  %.1f", c.x, c.y, c.z);
                else if (sh.box)
                    std::snprintf(label, sizeof label, "%.1f x %.1f x %.1f", std::abs(sh.size.x),
                                  std::abs(sh.size.y), std::abs(sh.size.z));
                else
                    std::snprintf(label, sizeof label, "r %.1f", sh.radius);
                const ImVec2 lat(s.x + r + 3.0f, s.y + 2.0f);
                dl->AddText(ImVec2(lat.x + 1.0f, lat.y + 1.0f), IM_COL32(0, 0, 0, 200), label);
                dl->AddText(lat, IM_COL32(255, 225, 140, 245), label);
            }
        }
    }
    // Where prefabs go: a small cross each, so a Prefab node's placements can
    // be seen before (or without) the objects themselves.
    for (const proc::Instance& in : g.instances) {
        ImVec2 c, x, y, z;
        const glm::vec3 o(in.xf[3]);
        if (!screen(o, c)) continue;
        if (screen(o + glm::normalize(glm::vec3(in.xf[0])) * 1.5f, x)) dl->AddLine(c, x, IM_COL32(240, 90, 80, 230), 2.0f);
        if (screen(o + glm::normalize(glm::vec3(in.xf[1])) * 1.5f, y)) dl->AddLine(c, y, IM_COL32(110, 220, 110, 230), 2.0f);
        if (screen(o + glm::normalize(glm::vec3(in.xf[2])) * 1.5f, z)) dl->AddLine(c, z, IM_COL32(90, 150, 255, 230), 2.0f);
        dl->AddCircleFilled(c, 4.0f, lit);
    }
    // The faces' corners only once someone selects among them: a hull of ten
    // thousand dots says nothing until some of them are lit.
    if (g.hasSel) {
        const bool many = g.mesh.verts.size() > 20000;
        for (int i = 0; i < static_cast<int>(g.mesh.verts.size()); ++i) {
            const bool picked = g.meshPicked(i);
            if (!picked && many) continue;
            ImVec2 s;
            if (!screen(g.mesh.verts[static_cast<std::size_t>(i)], s)) continue;
            dl->AddCircleFilled(s, picked ? 4.5f : 2.0f, picked ? lit : dim);
        }
    }
}

void Panel::refreshInfo(const Entity& e, const ProcGraphComponent& pg) {
    const std::size_t h = proc::hashOf(pg.graph);
    if (m_infoFor == e.id && m_infoHash == h) return;
    // Undo, another object, or the scene just loaded: the mesh is already
    // what it should be, only the per-node numbers are missing.
    m_info = proc::CookInfo{};
    proc::cook(pg.graph, pg.graph.output, &m_info);
    m_infoFor  = e.id;
    m_infoHash = h;
}
// =============================================================================
// The window
// =============================================================================

void Panel::draw(bool& show) {
    g_probe = &probe;
    syncBakes();
    m_open = false;
    m_keys = false;
    // A drag or a burst of nudges of the curve handles ends with its button
    // and its keys, whether or not handles() ran this frame.
    if (m_ptDrag && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_ptDrag = false;
    if (m_shDrag && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_shDrag = false;
    if (m_ptNudge && !nudgeHeld()) m_ptNudge = false;
    if (!show) { commit(); return; }
    ImGui::SetNextWindowSize(ImVec2(1000.0f, 640.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Procedural", &show)) {
        ImGui::End();
        commit();
        return;
    }
    m_open = true;
    // The keyboard is this window's while the pointer is over it (or over a
    // menu it opened) or it has the focus: then main leaves the Delete key be.
    m_keys = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows) ||
             ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    Entity* e = target();
    ProcGraphComponent* pg = e ? e->components.get<ProcGraphComponent>() : nullptr;
    if (!e || !pg) {
        m_wireFrom = m_wireTo = -1;
        newObjectTiles();
    } else {
        if (m_nodeOf != e->id) {
            // Another object: start at what it shows.
            m_nodeOf = e->id;
            m_node   = pg->graph.output;
            m_scrollTo = true;
            m_wireFrom = m_wireTo = -1;
            m_wireDragFrom = m_wireDragTo = -1;
            m_dragNode = m_moveArmed = -1;
            m_boxing = false;
            m_sel.clear();
            if (m_node >= 0) m_sel.push_back(m_node);
            m_note.clear();
        }
        if (!pg->graph.find(m_node)) m_node = -1;
        // The pick, honest after an undo or a delete: only nodes that exist,
        // and the one whose settings show always among them.
        m_sel.erase(std::remove_if(m_sel.begin(), m_sel.end(),
                                   [&](int id) { return !pg->graph.find(id); }), m_sel.end());
        if (m_node >= 0 && std::find(m_sel.begin(), m_sel.end(), m_node) == m_sel.end())
            m_sel.push_back(m_node);
        refreshInfo(*e, *pg);
        toolbar(*e, *pg);

        const float avail = ImGui::GetContentRegionAvail().x;
        const float right = std::clamp(avail * 0.4f, ImGui::GetFontSize() * 22.0f,
                                       ImGui::GetFontSize() * 30.0f);
        ImGui::BeginChild("##procCanvas", ImVec2(std::max(avail - right - 8.0f, 100.0f), 0.0f),
                          ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
        // The canvas and the settings may both change the graph; each looks
        // the object up again rather than trusting a pointer across a cook.
        canvas(*e, *pg);
        ImGui::EndChild();
        tell("canvasview");
        ImGui::SameLine();
        ImGui::BeginChild("##procSettings", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
        if (Entity* e2 = target())
            if (ProcGraphComponent* pg2 = e2->components.get<ProcGraphComponent>()) {
                // Two pages: the picked node's settings, the object's own
                // parameters. Two big buttons rather than tabs: a target to
                // hit, and the one showing is lit.
                const float em = ImGui::GetFontSize();
                const float half = (ImGui::GetContentRegionAvail().x - em * 0.4f) * 0.5f;
                const ImVec2 pb(half, ImGui::GetFrameHeight() + em * 0.35f);
                auto page = [&](const char* label, int which, const char* key) {
                    const bool on = m_tab == which;
                    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    if (ImGui::Button(label, pb)) m_tab = which;
                    if (on) ImGui::PopStyleColor();
                    tell(key);
                };
                page("Node", 0, "page:node");
                ImGui::SetItemTooltip("The picked node's settings");
                ImGui::SameLine(0.0f, em * 0.4f);
                char pl[48];
                std::snprintf(pl, sizeof pl, "Parameters (%zu)###parmsPage", pg2->graph.parms.size());
                page(pl, 1, "page:parms");
                ImGui::SetItemTooltip("The object's own controls: the panel its Inspector card\n"
                                      "shows, and its layout (Edit interface)");
                ImGui::Spacing();
                if (m_tab == 1) parmsPage(*e2, *pg2);
                else            settings(*e2, *pg2);
            }
        ImGui::EndChild();
    }
    if (m_placeFor >= 0) {
        placePrefabs(m_placeFor);
        m_placeFor = -1;
    }
    if (m_pendingCreate >= 0) {
        create(m_pendingCreate);
        m_pendingCreate = -1;
    }
    if (m_pendingBake >= 0) {
        bake(m_pendingBake);
        m_pendingBake = -1;
    }
    // One interaction, one undo step: banked as soon as nothing is held down
    // (a stepper's click is over, a typed value was entered, a curve point's
    // drag or burst of nudges in the scene has ended).
    if (!ImGui::IsAnyItemActive() && !m_ptDrag && !m_shDrag && !m_ptNudge) commit();
    ImGui::End();
}

void Panel::newObjectTiles() {
    ui::title("No procedural object selected");
    ui::hint("Select one in the scene, or start a new one from a preset. A procedural\n"
             "object is a graph of nodes -- shapes, copies, panels, materials -- cooked\n"
             "into an ordinary mesh every time a number changes.");
    ImGui::Spacing();
    const float em = ImGui::GetFontSize();
    const ImVec2 tile(em * 12.0f, em * 4.0f);
    const auto& presets = procpreset::list();
    for (std::size_t i = 0; i < presets.size(); ++i) {
        if (i % 4 != 0) ImGui::SameLine();   // four to a row
        const bool make = ImGui::Button(presets[i].name, tile);
        tell("tile:" + std::to_string(i));
        ImGui::SetItemTooltip("%s", presets[i].tip);
        if (make) m_pendingCreate = static_cast<int>(i);
    }
}

void Panel::toolbar(Entity& e, ProcGraphComponent& pg) {
    const float em = ImGui::GetFontSize();
    const ImVec2 big(0.0f, ImGui::GetFrameHeight() + em * 0.35f);
    if (ImGui::Button("Add node", ImVec2(em * 7.0f, big.y))) ImGui::OpenPopup("##procAdd");
    tell("add");
    ImGui::SetItemTooltip("A new node, not wired to anything yet: wire it by dragging\n"
                          "from a dot to another, or by clicking the two.");
    if (ImGui::BeginPopup("##procAdd")) {
        std::string cat;
        for (const proc::TypeInfo& t : proc::registry()) {
            if (t.category != cat) {
                cat = t.category;
                ui::sectionText(cat.c_str());
            }
            const bool pick = ImGui::Selectable(t.displayName.c_str(), false, 0, ImVec2(em * 12.0f, em * 1.5f));
            tell("add:" + t.typeId);
            if (!t.tip.empty()) ImGui::SetItemTooltip("%s", t.tip.c_str());
            if (pick) addNode(e, t.typeId);
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("New...", ImVec2(em * 5.0f, big.y))) ImGui::OpenPopup("##procNew");
    ImGui::SetItemTooltip("Another procedural object, from a preset.");
    if (ImGui::BeginPopup("##procNew")) {
        const auto& presets = procpreset::list();
        for (std::size_t i = 0; i < presets.size(); ++i) {
            const bool pick = ImGui::Selectable(presets[i].name, false, 0, ImVec2(em * 12.0f, em * 1.5f));
            tell("new:" + std::to_string(i));
            ImGui::SetItemTooltip("%s", presets[i].tip);
            if (pick) m_pendingCreate = static_cast<int>(i);
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const bool rebuild = ImGui::Button("Rebuild", ImVec2(em * 5.0f, big.y));
    tell("rebuild");
    if (rebuild) change(e, [](proc::Graph&) {});
    ImGui::SetItemTooltip("Cook the graph again -- after a material was changed or\n"
                          "removed, or when the mesh was edited by hand.");
    ImGui::SameLine();
    if (ImGui::Button("Bake to mesh", ImVec2(em * 7.0f, big.y))) m_pendingBake = e.id;
    tell("bake");
    ImGui::SetItemTooltip("Fix the object as it is now: it keeps this mesh and loses\n"
                          "the graph (an ordinary mesh from here on, to edit by hand).\n"
                          "Prefabs the graph placed stay as ordinary objects. Undo brings\n"
                          "the graph back.");
    // The canvas's zoom: three plain buttons, never a wheel or a pinch.
    ImGui::SameLine(0.0f, em * 1.2f);
    if (ImGui::Button("-##zoom", ImVec2(em * 2.2f, big.y))) m_zoom = std::max(0.3f, m_zoom / 1.25f);
    tell("zoom-");
    ImGui::SetItemTooltip("Smaller nodes: more of the graph at once");
    ImGui::SameLine(0.0f, 3.0f);
    if (ImGui::Button("Fit", ImVec2(em * 3.2f, big.y))) m_fit = true;
    tell("fit");
    ImGui::SetItemTooltip("The whole graph in view");
    ImGui::SameLine(0.0f, 3.0f);
    if (ImGui::Button("+##zoom", ImVec2(em * 2.2f, big.y))) m_zoom = std::min(2.0f, m_zoom * 1.25f);
    tell("zoom+");
    ImGui::SetItemTooltip("Bigger nodes");
    ImGui::SameLine(0.0f, em * 1.2f);
    ImGui::BeginDisabled(!pg.graph.placedByHand());
    const bool arrange = ImGui::Button("Arrange", ImVec2(em * 5.5f, big.y));
    ImGui::EndDisabled();
    tell("arrange");
    ImGui::SetItemTooltip("Lay the graph out again by itself. Nodes you moved go back\n"
                          "into the layout (Undo brings your positions back).");
    if (arrange) {
        change(e, [](proc::Graph& g) { for (auto& n : g.nodes) n->placed = false; }, false);
        m_scrollTo = true;
    }
    ImGui::SameLine();
    const MeshComponent* mc = e.components.get<MeshComponent>();
    const proc::Node* out = pg.graph.find(pg.graph.output);
    ImGui::AlignTextToFramePadding();
    ui::hint("%s  |  %zu nodes  |  output: %s  |  %zu faces  |  %.1f ms",
             e.name.c_str(), pg.graph.nodes.size(), out ? out->name.c_str() : "(none)",
             mc ? mc->mesh.faces.size() : std::size_t(0), m_info.ms);
    // The line under the toolbar says what a click will do -- in a space of
    // fixed height, so the canvas below never jumps when the message changes
    // length: a target that moves the moment it is about to be clicked is the
    // last thing this editor may do to a shaking hand.
    const float statusY = ImGui::GetCursorPosY();
    const float statusH = ImGui::GetTextLineHeightWithSpacing() * 3.0f;
    if (!m_note.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.35f, 1.0f), "%s", m_note.c_str());
    } else if (const proc::Node* mv = pg.graph.find(m_moveArmed)) {
        ImGui::TextColored(ImVec4(0.45f, 0.75f, 1.0f, 1.0f),
                           "Moving %s: click an empty spot on the canvas. A node cancels.",
                           mv->name.c_str());
    } else if (m_wireFrom >= 0 || m_wireTo >= 0) {
        ImGui::TextColored(ImVec4(0.45f, 0.75f, 1.0f, 1.0f), "%s",
            m_wireFrom >= 0
                ? "Wiring: now click the node (or input dot) this should feed. Background cancels."
                : "Wiring: now click the node that should feed this input. Background cancels.");
    } else {
        ui::hint("Click picks a node (Shift: more), a drag on empty space boxes several; the\n"
                 "Delete key removes them. Shift+A or a right-click adds at the pointer. Drag\n"
                 "from a dot to wire (or click the dot, then the other end).");
    }
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), statusY + statusH));
}

void Panel::addNode(Entity& e, const std::string& kind) {
    const int picked = m_node;
    int made = -1;
    change(e, [&](proc::Graph& g) {
        std::unique_ptr<proc::Node> n = proc::make(kind);
        if (!n) return;
        const bool byHand = g.placedByHand();
        proc::Node& added = g.add(std::move(n));
        made = added.id;
        // Not wired to anything: that is the author's. Only the first node of
        // an empty graph is shown by itself -- there is nothing to wire it to.
        if (!g.find(g.output)) g.output = made;
        if (byHand) {
            // A graph laid out by hand keeps its layout: the newcomer goes
            // below the picked node, or beside it, wherever there is room.
            const proc::Node* at = g.find(picked);
            const glm::vec2 want = (at && at->placed) ? at->pos + glm::vec2(0.0f, kNodeH + kGapY)
                                                      : glm::vec2(kPad);
            added.pos    = freeSpot(g, want, nodeWidth(added), made);
            added.placed = true;
        }
    });
    if (made >= 0) pickNode(made);
}
// =============================================================================
// The canvas
// =============================================================================

void Panel::canvas(Entity& e, ProcGraphComponent& pg) {
    // The zoom is the text size: everything below is measured in it, so the
    // nodes, the gaps and the dots all scale with the writing on them.
    ImGui::PushFont(nullptr, ImGui::GetFontSize() * m_zoom);
    struct PopAtEnd { ~PopAtEnd() { ImGui::PopFont(); } } popAtEnd;
    ImGuiIO& io = ImGui::GetIO();
    const float em  = ImGui::GetFontSize();
    const float W   = em * kNodeW;
    const float H   = em * kNodeH;
    const float pad = em * kPad;
    const float dotR = std::max(em * 0.32f, 5.0f);
    // Dots are clicked by a big square -- as big as the gap between two dots
    // on a merge allows, so no two squares share a pixel.
    const float hitR = std::min(std::max(em * 0.75f, 12.0f), em * 1.0f);

    const proc::Graph& g = pg.graph;
    // The layout the canvas would make by itself; nodes placed by hand stand
    // where they were put instead.
    Layout L = layoutGraph(g, W, H, em * kGapX, em * kGapY, pad, em * kDotGap);
    if (g.placedByHand()) {
        float maxX = 0.0f, maxY = 0.0f;
        for (const auto& n : g.nodes) {
            if (n->placed) L.pos[n->id] = ImVec2(n->pos.x * em, n->pos.y * em);
            const ImVec2 p = L.pos[n->id];
            maxX = std::max(maxX, p.x + L.w(n->id));
            maxY = std::max(maxY, p.y + H);
        }
        L.size = ImVec2(maxX + pad, maxY + pad + em * kGapY);
    }
    const ImVec2 view = ImGui::GetContentRegionAvail();
    if (m_fit) {
        // Applied next frame, at the new size: the layout scales with the zoom.
        m_fit = false;
        const float k = std::min(view.x / std::max(L.size.x, 1.0f), view.y / std::max(L.size.y, 1.0f));
        m_zoom = std::clamp(m_zoom * k * 0.97f, 0.3f, 2.0f);
        ImGui::SetScrollX(0.0f);
        ImGui::SetScrollY(0.0f);
    } else if (m_scrollTo) {
        m_scrollTo = false;
        if (auto it = L.pos.find(m_node); it != L.pos.end()) {
            ImGui::SetScrollX(std::max(0.0f, it->second.x + 0.5f * L.w(m_node) - 0.5f * view.x));
            ImGui::SetScrollY(std::max(0.0f, it->second.y + 0.5f * H - 0.5f * view.y));
        }
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto at = [&](const ImVec2& p) { return ImVec2(origin.x + p.x, origin.y + p.y); };
    auto inDot = [&](int id, int s) {
        const proc::Node* n = g.find(id);
        const ImVec2 p = at(L.pos[id]);
        return ImVec2(portX(p, L.w(id), s, n ? shownSlots(*n) : 1), p.y);
    };
    auto outDot = [&](int id) {
        const ImVec2 p = at(L.pos[id]);
        return ImVec2(p.x + 0.5f * L.w(id), p.y + H);
    };
    auto picked = [&](int id) { return std::find(m_sel.begin(), m_sel.end(), id) != m_sel.end(); };
    // Where the pointer is on the canvas, in text heights: where a node made
    // from the Add menu goes.
    auto canvasAt = [&](ImVec2 screen) {
        return glm::vec2((screen.x - origin.x) / em, (screen.y - origin.y) / em);
    };
    const bool canvasHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    // ...unless a curve point picked in the scene has them (handles()).
    const bool keys = m_keys && !io.WantTextInput && !pointKeys();

    // The background first: it gives the canvas its extent (the scroll bars)
    // and takes the clicks nothing else takes -- a click puts down a wire in
    // the making (or a node being moved) and drops the pick, a drag draws a
    // box round nodes. Submitted before the nodes and open to overlap, so
    // every node and dot drawn over it keeps its own clicks.
    const ImVec2 room(std::max(L.size.x, view.x), std::max(L.size.y, view.y));
    ImGui::SetNextItemAllowOverlap();
    bool clickBackground = ImGui::InvisibleButton("##background", room);
    tell("background");
    if (ImGui::IsItemActivated()) {
        m_boxing  = true;
        m_boxFrom = canvasAt(io.MousePos);
    }
    if (clickBackground && draggedLeft()) clickBackground = false;
    const bool rightOnBackground = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    // The middle button pans, wherever on the canvas it is held.
    if (canvasHovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
        ImGui::SetScrollX(ImGui::GetScrollX() - io.MouseDelta.x);
        ImGui::SetScrollY(ImGui::GetScrollY() - io.MouseDelta.y);
    }

    // What the hand did, acted on after the drawing (the graph must not change
    // under the loop that draws it).
    int clickNode = -1, clickOut = -1, clickIn = -1, clickInSlot = 0;
    bool moveNodes = false, snapNodes = false;
    glm::vec2 moveBy(0.0f);
    bool openAdd = false, openNodeMenu = false;

    // Wires first, under the nodes.
    const ImU32 wire    = ImGui::GetColorU32(ImGuiCol_Text, 0.45f);
    const ImU32 wireSel = ImGui::GetColorU32(ImGuiCol_PlotLinesHovered);
    // A wire's bend: straight down out of the output, straight down into the input.
    auto bend = [&](ImVec2 a, ImVec2 b) { return std::max(std::fabs(b.y - a.y) * 0.5f, em * 1.5f); };
    auto bezier = [&](ImVec2 a, ImVec2 b, ImU32 c, float thick) {
        const float dy = bend(a, b);
        dl->AddBezierCubic(a, ImVec2(a.x, a.y + dy), ImVec2(b.x, b.y - dy), b, c, thick);
    };

    // A node let go over a wire goes into it: the wire's source feeds the node,
    // the node feeds what the wire fed -- Houdini's and Blender's drop onto a
    // link. Only a node free to take it: one input with nothing wired into it,
    // feeding nothing yet.
    auto insertable = [&](const proc::Node& n) {
        if (n.variadic() || n.inputSlots() != 1) return false;
        if (!n.inputs.empty() && n.inputs.front() >= 0) return false;
        for (const auto& o : g.nodes)
            for (int src : o->inputs)
                if (src == n.id) return false;
        return true;
    };
    // The wire running through a node's box (screen top-left `p`, `w` wide,
    // the node height tall), the one passing nearest its middle -- the box, not
    // the pointer, because the box is what the hand puts over the wire, and a
    // whole box is a generous target. Wires of node `self` don't count.
    struct WireHit { int consumer = -1, slot = 0, source = -1; };
    auto wireThrough = [&](ImVec2 p, float w, int self) {
        WireHit best;
        float bestD = 1e30f;
        const ImVec2 mid(p.x + 0.5f * w, p.y + 0.5f * H);
        const float pad = em * 0.4f;
        for (const auto& n : g.nodes)
            for (std::size_t s = 0; s < n->inputs.size(); ++s) {
                const int src = n->inputs[s];
                if (src < 0 || !g.find(src) || src == self || n->id == self) continue;
                const ImVec2 a = outDot(src), b = inDot(n->id, static_cast<int>(s));
                const float dy = bend(a, b);
                const ImVec2 c1(a.x, a.y + dy), c2(b.x, b.y - dy);
                for (int k = 0; k <= 32; ++k) {
                    const float t = static_cast<float>(k) / 32.0f, u = 1.0f - t;
                    const float w0 = u * u * u, w1 = 3.0f * u * u * t, w2 = 3.0f * u * t * t, w3 = t * t * t;
                    const ImVec2 q(w0 * a.x + w1 * c1.x + w2 * c2.x + w3 * b.x,
                                   w0 * a.y + w1 * c1.y + w2 * c2.y + w3 * b.y);
                    if (q.x < p.x - pad || q.x > p.x + w + pad || q.y < p.y - pad || q.y > p.y + H + pad) continue;
                    const float d = std::hypot(q.x - mid.x, q.y - mid.y);
                    if (d < bestD) {
                        bestD = d;
                        best  = {n->id, static_cast<int>(s), src};
                    }
                }
            }
        return best;
    };
    auto insertInto = [](proc::Graph& gg, int id, const WireHit& w) {
        gg.connect(id, 0, w.source);
        gg.connect(w.consumer, w.slot, id);
    };
    // One node being dragged that could go in: the wire it would go into,
    // lit while it is over it, so the drop is no surprise.
    WireHit dropWire;
    const int dragOne = (m_dragNode >= 0 && m_dragMoved && m_dragFrom.size() == 1) ? m_dragNode : -1;
    if (const proc::Node* dn = g.find(dragOne); dn && insertable(*dn) && L.pos.count(dragOne))
        dropWire = wireThrough(at(L.pos[dragOne]), L.w(dragOne), dragOne);

    for (const auto& n : g.nodes)
        for (std::size_t s = 0; s < n->inputs.size(); ++s) {
            const int src = n->inputs[s];
            if (src < 0 || !g.find(src)) continue;
            const bool hot  = picked(n->id) || picked(src);
            const bool into = n->id == dropWire.consumer && static_cast<int>(s) == dropWire.slot;
            bezier(outDot(src), inDot(n->id, static_cast<int>(s)), into ? col(ImGui::GetStyleColorVec4(ImGuiCol_CheckMark)) : hot ? wireSel : wire,
                   into ? 4.0f : hot ? 2.6f : 1.8f);
        }

    const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    const ImVec4 outBlue(0.30f, 0.62f, 1.0f, 1.0f);
    const bool wiring = m_wireFrom >= 0 || m_wireDragFrom >= 0;
    for (const auto& n : g.nodes) {
        const ImVec2 p0 = at(L.pos[n->id]);
        const float  nw = L.w(n->id);
        const ImVec2 p1(p0.x + nw, p0.y + H);
        const proc::TypeInfo* ti = proc::typeInfo(n->typeId());
        const ImVec4 tint = categoryTint(ti ? ti->category : "");
        const bool isOut = n->id == g.output;
        auto err = m_info.errors.find(n->id);
        const bool bad = err != m_info.errors.end();

        // The body is one big button: a press picks the node (Shift: adds it or
        // takes it away), a drag moves every picked node with it.
        ImGui::PushID(n->id);
        ImGui::SetCursorScreenPos(p0);
        ImGui::SetNextItemAllowOverlap();
        const bool pressed = ImGui::InvisibleButton("##node", ImVec2(nw, H));
        tell("node:" + n->name);
        if (ImGui::IsItemActivated()) {
            if (io.KeyShift) {
                if (picked(n->id)) m_sel.erase(std::find(m_sel.begin(), m_sel.end(), n->id));
                else               m_sel.push_back(n->id);
            } else if (!picked(n->id)) {
                m_sel.assign(1, n->id);
            }
            m_node = picked(n->id) ? n->id : (m_sel.empty() ? -1 : m_sel.back());
            m_dragNode  = n->id;
            m_dragMoved = false;
            m_dragFrom.clear();
            for (int id : m_sel)
                if (L.pos.count(id))
                    m_dragFrom.push_back({id, glm::vec2(L.pos[id].x / em, L.pos[id].y / em)});
        }
        // Absolute, not accumulated: every picked node sits where the pointer
        // is now relative to where the press began, so a hand that wobbles and
        // comes back leaves them where it let go, not where the wobble summed to.
        if (ImGui::IsItemActive() && m_dragNode == n->id && picked(n->id) &&
            ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            const ImVec2 d = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
            moveNodes = true;
            moveBy    = glm::vec2(d.x / em, d.y / em);
        }
        const bool wasDrag = m_dragNode == n->id && m_dragMoved;
        if (ImGui::IsItemDeactivated() && m_dragNode == n->id) {
            if (wasDrag) snapNodes = true;
            m_dragNode = -1;
        }
        if (pressed && !wasDrag) clickNode = n->id;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            if (!picked(n->id)) m_sel.assign(1, n->id);
            m_node       = n->id;
            m_menuNode   = n->id;
            openNodeMenu = true;
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov && m_dragNode < 0 && !m_boxing) {
            ImGui::BeginTooltip();
            ImGui::Text("%s  (%s)", n->name.c_str(), n->displayName());
            if (auto f = m_info.faces.find(n->id); f != m_info.faces.end())
                ui::hint("%zu faces", f->second);
            if (bad) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", err->second.c_str());
            if (n->bypass) ui::hint("Bypassed: passes its input through.");
            ui::hint("Drag to move it; right-click for its menu.");
            ImGui::EndTooltip();
        }

        const float rnd = em * 0.35f;
        dl->AddRectFilled(p0, p1, col(tint, n->bypass ? 0.35f : (hov ? 0.95f : 0.8f)), rnd);
        if (isOut) {
            // The output flag: a blue band down the right edge, as in Houdini.
            dl->AddRectFilled(ImVec2(p1.x - em * 0.9f, p0.y), p1, col(outBlue), rnd,
                              ImDrawFlags_RoundCornersRight);
        }
        const bool isPick   = picked(n->id);
        const bool isActive = n->id == m_node;
        const bool moving   = m_moveArmed == n->id;
        // Picked: the accent rim; the one whose settings show: a heavier one.
        const ImU32 rim = bad ? ImGui::GetColorU32(ImVec4(1.0f, 0.35f, 0.3f, 1.0f))
                        : (isPick || moving) ? col(accent) : ImGui::GetColorU32(ImGuiCol_Border);
        dl->AddRect(p0, p1, rim, rnd, 0, isActive || bad || moving ? 3.5f : isPick ? 2.0f : 1.0f);        ImGui::PushClipRect(p0, ImVec2(p1.x - (isOut ? em * 1.0f : em * 0.3f), p1.y), true);
        if (ImFont* bold = ui::boldFont()) ImGui::PushFont(bold, 0.0f);
        dl->AddText(ImVec2(p0.x + em * 0.55f, p0.y + em * 0.35f), ImGui::GetColorU32(ImGuiCol_Text),
                    n->name.c_str());
        if (ui::boldFont()) ImGui::PopFont();
        // What it made, in the fewest words: faces, else curves, else points --
        // and how many points are selected, where a selection exists.
        char sub[128];
        {
            auto count = [&](const std::unordered_map<int, std::size_t>& m) {
                auto it = m.find(n->id);
                return it == m.end() ? std::size_t(0) : it->second;
            };
            const std::size_t fc = count(m_info.faces), cc = count(m_info.curves),
                              pc = count(m_info.corners), ic = count(m_info.prefabs);
            const auto sl = m_info.selected.find(n->id);
            char made[48] = "";
            if (fc > 0)      std::snprintf(made, sizeof made, "  %zu f", fc);
            else if (cc > 0) std::snprintf(made, sizeof made, "  %zu crv", cc);
            else if (ic > 0) std::snprintf(made, sizeof made, "  %zu pf", ic);
            else if (pc > 0) std::snprintf(made, sizeof made, "  %zu pt", pc);
            char sel[32] = "";
            if (sl != m_info.selected.end()) std::snprintf(sel, sizeof sel, "  %zu sel", sl->second);
            std::snprintf(sub, sizeof sub, "%s%s%s", n->displayName(), made, sel);
        }
        dl->AddText(ImVec2(p0.x + em * 0.55f, p0.y + em * 1.55f),
                    ImGui::GetColorU32(ImGuiCol_Text, 0.65f), sub);
        ImGui::PopClipRect();
        if (isOut)
            dl->AddText(ImVec2(p1.x - em * 0.78f, p0.y + H * 0.5f - em * 0.5f),
                        IM_COL32(255, 255, 255, 230), "O");
        if (bad)
            dl->AddText(ImVec2(p1.x - em * (isOut ? 1.7f : 0.9f), p0.y + em * 0.3f),
                        IM_COL32(255, 120, 100, 255), "!");

        // Dots: inputs along the top, the output at the bottom. Click one and
        // then its partner, or drag from one to the other.
        const int slots = shownSlots(*n);
        for (int s = 0; s < slots; ++s) {
            const ImVec2 c = inDot(n->id, s);
            ImGui::SetCursorScreenPos(ImVec2(c.x - hitR, c.y - hitR));
            ImGui::PushID(1000 + s);
            if (ImGui::InvisibleButton("##in", ImVec2(hitR * 2.0f, hitR * 2.0f))) {
                clickIn = n->id;
                clickInSlot = s;
            }
            tell("in:" + n->name + ":" + std::to_string(s));
            if (ImGui::IsItemActivated()) { m_wireDragTo = n->id; m_wireDragToSlot = s; }
            const bool hovDot = ImGui::IsItemHovered();
            if (hovDot && m_wireDragFrom < 0 && m_wireDragTo < 0) {
                const bool extra = n->variadic() && s == slots - 1;
                ImGui::SetTooltip("%s", extra ? "Wire something more in"
                                              : n->inputName(s));
            }
            ImGui::PopID();
            const bool wired = s < static_cast<int>(n->inputs.size()) && n->inputs[static_cast<std::size_t>(s)] >= 0;
            const bool armed = wiring || (m_wireTo == n->id && m_wireToSlot == s);
            dl->AddCircleFilled(c, hovDot || armed ? dotR * 1.4f : dotR,
                                wired ? ImGui::GetColorU32(ImGuiCol_Text)
                                      : ImGui::GetColorU32(ImGuiCol_FrameBg));
            dl->AddCircle(c, hovDot || armed ? dotR * 1.4f : dotR,
                          ImGui::GetColorU32(ImGuiCol_Text), 0, 1.5f);
        }
        {
            const ImVec2 c = outDot(n->id);
            ImGui::SetCursorScreenPos(ImVec2(c.x - hitR, c.y - hitR));
            if (ImGui::InvisibleButton("##out", ImVec2(hitR * 2.0f, hitR * 2.0f))) clickOut = n->id;
            tell("out:" + n->name);
            if (ImGui::IsItemActivated()) m_wireDragFrom = n->id;
            const bool hovDot = ImGui::IsItemHovered();
            if (hovDot && m_wireDragFrom < 0 && m_wireDragTo < 0)
                ImGui::SetTooltip("Output: drag it onto the node it should feed,\n"
                                  "or click it and then that node");
            const bool armed = m_wireFrom == n->id || m_wireDragFrom == n->id;
            dl->AddCircleFilled(c, hovDot || armed ? dotR * 1.4f : dotR,
                                armed ? col(accent) : ImGui::GetColorU32(ImGuiCol_Text));
        }
        ImGui::PopID();
    }

    // --- The box round nodes --------------------------------------------------
    // Drawn while the button is held; let go, every node it touches is picked
    // (with Shift, added to the pick).
    if (m_boxing) {
        const ImVec2 a = at(ImVec2(m_boxFrom.x * em, m_boxFrom.y * em));
        const ImVec2 b = io.MousePos;
        const ImVec2 lo(std::min(a.x, b.x), std::min(a.y, b.y)), hi(std::max(a.x, b.x), std::max(a.y, b.y));
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (draggedLeft()) {
                dl->AddRectFilled(lo, hi, col(accent, 0.12f));
                dl->AddRect(lo, hi, col(accent, 0.9f), 0.0f, 0, 1.5f);
            }
        } else {
            if (draggedLeft()) {
                if (!io.KeyShift) m_sel.clear();
                for (const auto& n : g.nodes) {
                    const ImVec2 p0 = at(L.pos[n->id]);
                    const ImVec2 p1(p0.x + L.w(n->id), p0.y + H);
                    if (p0.x <= hi.x && p1.x >= lo.x && p0.y <= hi.y && p1.y >= lo.y && !picked(n->id))
                        m_sel.push_back(n->id);
                }
                if (!picked(m_node)) m_node = m_sel.empty() ? -1 : m_sel.front();
            }
            m_boxing = false;
        }
    }    // --- Keys, while the keyboard is this window's --------------------------
    bool removeIt = false;
    if (keys) {
        const bool plain = !io.KeyCtrl && !io.KeyShift && !io.KeyAlt;
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || (plain && ImGui::IsKeyPressed(ImGuiKey_X, false)))
            removeIt = true;
        if (ImGui::IsKeyPressed(ImGuiKey_A, false)) {
            if (io.KeyShift && !io.KeyCtrl && !io.KeyAlt) {
                openAdd = true;
            } else if (io.KeyAlt) {
                m_sel.clear();
                m_node = -1;
            } else if (plain) {
                m_sel.clear();
                for (const auto& n : g.nodes) m_sel.push_back(n->id);
            }
        }
    }
    if (rightOnBackground) openAdd = true;

    // --- The Add menu at the pointer -------------------------------------------
    // Shift+A or a right-click on the empty canvas. One list with its sections
    // and a search field on top -- no submenus that open on hover, which a
    // hand that wanders closes again. Typing narrows the list; Enter takes the
    // first that is left.
    std::string addKind;
    if (openAdd) {
        // Where the pointer was; with it off the canvas, the middle of the view.
        const ImVec2 at0 = canvasHovered ? io.MousePos
                                         : ImVec2(origin.x + ImGui::GetScrollX() + 0.5f * view.x,
                                                  origin.y + ImGui::GetScrollY() + 0.5f * view.y);
        m_addAt = canvasAt(at0);
        m_addFilter[0] = '\0';
        m_addFocus = true;
        ImGui::OpenPopup("##procAddHere");
    }
    if (ImGui::BeginPopup("##procAddHere")) {
        ui::title("Add node");
        if (m_addFocus) { ImGui::SetKeyboardFocusHere(); m_addFocus = false; }
        ImGui::SetNextItemWidth(em * 14.0f);
        const bool enter = ImGui::InputTextWithHint("##addFilter", "Search...", m_addFilter, sizeof m_addFilter,
                                                    ImGuiInputTextFlags_EnterReturnsTrue);
        tell("addhere:search");
        std::string cat, first;
        for (const proc::TypeInfo& t : proc::registry()) {
            if (!ui::icontains(t.displayName.c_str(), m_addFilter) &&
                !ui::icontains(t.typeId.c_str(), m_addFilter)) continue;
            if (first.empty()) first = t.typeId;
            if (t.category != cat) {
                cat = t.category;
                ui::sectionText(cat.c_str());
            }
            if (ImGui::Selectable(t.displayName.c_str(), false, 0, ImVec2(em * 14.0f, em * 1.5f)))
                addKind = t.typeId;
            tell("addhere:" + t.typeId);
            if (!t.tip.empty()) ImGui::SetItemTooltip("%s", t.tip.c_str());
        }
        if (enter && !first.empty()) addKind = first;
        // One Escape closes it, as in Blender -- not one for the search field
        // and a second for the menu.
        if (!addKind.empty() || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // --- A node's menu -----------------------------------------------------------
    bool menuShow = false, menuBypass = false;
    if (openNodeMenu) ImGui::OpenPopup("##procNodeMenu");
    if (ImGui::BeginPopup("##procNodeMenu")) {
        const proc::Node* mn = g.find(m_menuNode);
        if (!mn) {
            ImGui::CloseCurrentPopup();
        } else {
            ui::title("%s", mn->name.c_str());
            const ImVec2 row(em * 12.0f, em * 1.5f);
            if (ImGui::Selectable("Show as output", false, mn->id == g.output ? ImGuiSelectableFlags_Disabled : 0, row))
                menuShow = true;
            tell("menu:show");
            if (ImGui::Selectable(mn->bypass ? "Stop bypassing" : "Bypass", false, 0, row)) menuBypass = true;
            tell("menu:bypass");
            char label[48];
            std::snprintf(label, sizeof label, m_sel.size() > 1 ? "Delete %zu nodes" : "Delete", m_sel.size());
            if (ImGui::Selectable(label, false, 0, row)) removeIt = true;
            tell("menu:delete");
        }
        ImGui::EndPopup();
    }

    // --- Acting on what the hand did ------------------------------------------
    auto wireUp = [&](int consumer, int slot, int source) {
        bool ok = true;
        change(e, [&](proc::Graph& gg) {
            const proc::Node* c = gg.find(consumer);
            if (!c) { ok = false; return; }
            ok = gg.connect(consumer, slot, source);
        });
        m_note = ok ? "" : "That would make a loop: a node cannot feed what it is made from.";
        m_wireFrom = m_wireTo = -1;
    };
    // The input of a node an output was dropped on: its first empty one, a
    // merge's extra dot, or else its first.
    auto freeSlot = [&](int id) {
        const proc::Node* n = g.find(id);
        if (!n) return 0;
        if (n->variadic()) return static_cast<int>(n->inputs.size());
        for (int s = 0; s < n->inputSlots(); ++s)
            if (s >= static_cast<int>(n->inputs.size()) || n->inputs[static_cast<std::size_t>(s)] < 0) return s;
        return 0;
    };
    auto takesInput = [&](int id) {
        const proc::Node* n = g.find(id);
        return n && (n->variadic() || n->inputSlots() > 0);
    };

    // Picked nodes dragged: placed by hand from now on -- all of them, the
    // first time, so the rest stay where they stand.
    if (moveNodes) {
        change(e, [&](proc::Graph& gg) {
            pinAll(gg, L, em);
            for (const auto& [id, from] : m_dragFrom)
                if (proc::Node* n = gg.find(id)) {
                    n->pos    = glm::max(from + moveBy, glm::vec2(0.0f));
                    n->placed = true;
                }
        }, false);
        m_dragMoved = true;
    }
    // ...and let go: onto the grid, where they line up with their neighbours.
    // Snapped on release, not while moving, so the grid never fights the hand.
    if (snapNodes) {
        change(e, [&](proc::Graph& gg) {
            for (const auto& [id, from] : m_dragFrom)
                if (proc::Node* n = gg.find(id))
                    n->pos = glm::vec2(snapTo(n->pos.x, kGrid), snapTo(n->pos.y, kGrid));
        }, false);
        // ...and over a wire: into it (the same undo step as the move).
        if (dropWire.consumer >= 0) {
            const WireHit w = dropWire;
            change(e, [&](proc::Graph& gg) { insertInto(gg, dragOne, w); });
        }
    }

    // A wire dragged from a dot: drawn to the pointer while the button is
    // held, made where it is let go -- on an input dot, or on a node. An
    // input's wire pulled off and dropped on nothing comes out.
    if (m_wireDragFrom >= 0 || m_wireDragTo >= 0) {
        const ImVec2 mouse = io.MousePos;
        const bool dragged = draggedLeft();
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (dragged) {
                if (m_wireDragFrom >= 0 && g.find(m_wireDragFrom))
                    bezier(outDot(m_wireDragFrom), mouse, col(accent), 2.6f);
                else if (m_wireDragTo >= 0 && g.find(m_wireDragTo))
                    bezier(mouse, inDot(m_wireDragTo, m_wireDragToSlot), col(accent), 2.6f);
            }
        } else {
            if (dragged) {
                int dropNode = -1, dropIn = -1, dropSlot = 0;
                for (const auto& n : g.nodes) {
                    const ImVec2 p0 = at(L.pos[n->id]);
                    const int slots = shownSlots(*n);
                    for (int s = 0; s < slots; ++s) {
                        const ImVec2 c = inDot(n->id, s);
                        if (std::fabs(mouse.x - c.x) <= hitR && std::fabs(mouse.y - c.y) <= hitR) {
                            dropIn = n->id;
                            dropSlot = s;
                        }
                    }
                    if (mouse.x >= p0.x && mouse.x <= p0.x + L.w(n->id) &&
                        mouse.y >= p0.y - hitR && mouse.y <= p0.y + H + hitR)
                        dropNode = n->id;
                }
                if (m_wireDragFrom >= 0) {
                    if (dropIn >= 0 && dropIn != m_wireDragFrom)
                        wireUp(dropIn, dropSlot, m_wireDragFrom);
                    else if (dropNode >= 0 && dropNode != m_wireDragFrom && takesInput(dropNode))
                        wireUp(dropNode, freeSlot(dropNode), m_wireDragFrom);
                } else {
                    const proc::Node* c = g.find(m_wireDragTo);
                    const bool wired = c && m_wireDragToSlot < static_cast<int>(c->inputs.size()) &&
                                       c->inputs[static_cast<std::size_t>(m_wireDragToSlot)] >= 0;
                    if (dropNode >= 0 && dropNode != m_wireDragTo)
                        wireUp(m_wireDragTo, m_wireDragToSlot, dropNode);
                    else if (dropNode < 0 && wired) {
                        const int consumer = m_wireDragTo, slot = m_wireDragToSlot;
                        change(e, [&](proc::Graph& gg) { gg.connect(consumer, slot, -1); });
                        m_note.clear();
                    }
                }
                // A drag is not a click: whatever the release landed on must
                // not also arm a two-click wire.
                clickOut = clickIn = clickNode = -1;
            }
            m_wireDragFrom = m_wireDragTo = -1;
        }
    }

    if (clickBackground && clickNode < 0 && clickIn < 0 && clickOut < 0) {
        if (m_moveArmed >= 0 && g.find(m_moveArmed)) {
            // "Move" without a drag: the node goes where the click was.
            const int id = m_moveArmed;
            const glm::vec2 to = canvasAt(io.MousePos) - glm::vec2(0.5f * kNodeW, 0.5f * kNodeH);
            const glm::vec2 put(snapTo(std::max(to.x, 0.0f), kGrid), snapTo(std::max(to.y, 0.0f), kGrid));
            // Put down over a wire, it goes into it -- as a dragged one does.
            const proc::Node* mn = g.find(id);
            const WireHit w = (mn && insertable(*mn))
                                  ? wireThrough(at(ImVec2(put.x * em, put.y * em)), L.w(id), id) : WireHit{};
            change(e, [&](proc::Graph& gg) {
                pinAll(gg, L, em);
                if (proc::Node* n = gg.find(id)) {
                    n->pos    = put;
                    n->placed = true;
                }
                if (w.consumer >= 0) insertInto(gg, id, w);
            }, w.consumer >= 0);
        } else if (!io.KeyShift && m_wireFrom < 0 && m_wireTo < 0) {
            // A click on nothing drops the pick (a wire in the making is put
            // down first, by the same click).
            m_sel.clear();
            m_node = -1;
        }
        m_moveArmed = -1;
        m_wireFrom = m_wireTo = -1;
        m_note.clear();
    }

    if (clickOut >= 0) {
        m_note.clear();
        m_moveArmed = -1;
        if (m_wireTo >= 0) wireUp(m_wireTo, m_wireToSlot, clickOut);
        else m_wireFrom = (m_wireFrom == clickOut) ? -1 : clickOut;
    } else if (clickIn >= 0) {
        m_note.clear();
        m_moveArmed = -1;
        if (m_wireFrom >= 0) wireUp(clickIn, clickInSlot, m_wireFrom);
        else if (m_wireTo == clickIn && m_wireToSlot == clickInSlot) m_wireTo = -1;
        else {
            m_wireTo = clickIn;
            m_wireToSlot = clickInSlot;
            if (!picked(clickIn)) m_sel.assign(1, clickIn);
            m_node = clickIn;
        }
    } else if (clickNode >= 0) {
        m_moveArmed = -1;
        if (m_wireFrom >= 0 && takesInput(clickNode) && clickNode != m_wireFrom) {
            wireUp(clickNode, freeSlot(clickNode), m_wireFrom);
        } else if (m_wireTo >= 0 && clickNode != m_wireTo) {
            wireUp(m_wireTo, m_wireToSlot, clickNode);
        } else {
            m_wireFrom = m_wireTo = -1;
            m_note.clear();
        }
    }

    // The menus' choices, last: each changes the graph.
    if (menuShow && g.find(m_menuNode)) {
        const int id = m_menuNode;
        change(e, [&](proc::Graph& gg) { gg.output = id; });
    }
    if (menuBypass && g.find(m_menuNode)) {
        const int id = m_menuNode;
        change(e, [&](proc::Graph& gg) { if (proc::Node* n = gg.find(id)) n->bypass = !n->bypass; });
    }
    if (!addKind.empty()) {
        // At the pointer, which means placed by hand: the others are held
        // where they stand first, so none of them jumps.
        int made = -1;
        const glm::vec2 spot = m_addAt - glm::vec2(0.5f * kNodeW, 0.5f * kNodeH);
        const glm::vec2 put(snapTo(std::max(spot.x, 0.0f), kGrid), snapTo(std::max(spot.y, 0.0f), kGrid));
        // Added over a wire, a node that can goes into it.
        const WireHit w = wireThrough(at(ImVec2(put.x * em, put.y * em)), kNodeW * em, -1);
        change(e, [&](proc::Graph& gg) {
            std::unique_ptr<proc::Node> n = proc::make(addKind);
            if (!n) return;
            pinAll(gg, L, em);
            proc::Node& a = gg.add(std::move(n));
            made     = a.id;
            a.pos    = put;
            a.placed = true;
            if (!gg.find(gg.output)) gg.output = made;
            if (w.consumer >= 0 && !a.variadic() && a.inputSlots() == 1) insertInto(gg, made, w);
        });
        if (made >= 0) {
            m_node = made;
            m_sel.assign(1, made);
        }
    }
    if (removeIt) removePicked(e);
}
// =============================================================================
// The picked node's settings
// =============================================================================

bool Panel::materialCombo(std::string& s, float width, const std::string& key) {
    // The scene's materials, by name; stored as the GUID.
    EditorContext& ed = m_d.ed;
    const float em = ImGui::GetFontSize();
    bool changed = false;
    const fitzel::AssetId id = fitzel::AssetId::fromString(s);
    const MaterialDef* cur = nullptr;
    for (const MaterialDef& m : ed.materials)
        if (id.valid() && m.assetId == id) cur = &m;
    const char* shown = !id.valid() ? "(the object's own)"
                      : cur ? cur->name.c_str() : "(missing material)";
    ImGui::SetNextItemWidth(width);
    const bool open = ImGui::BeginCombo("##v", shown, ImGuiComboFlags_HeightLarge);
    tell(key);
    if (open) {
        ui::searchBox("##matFilter", m_matFilter, sizeof m_matFilter, "Find a material...");
        if (ImGui::Selectable("(the object's own)", !id.valid(), 0, ImVec2(0.0f, em * 1.5f))) {
            s.clear();
            changed = true;
        }
        for (const MaterialDef& m : ed.materials) {
            if (!m.assetId.valid() || !ui::icontains(m.name.c_str(), m_matFilter)) continue;
            ImGui::PushID(&m);
            const ImVec4 sw(m.albedo.x, m.albedo.y, m.albedo.z, 1.0f);
            ImGui::ColorButton("##sw", sw, ImGuiColorEditFlags_NoTooltip, ImVec2(em, em));
            ImGui::SameLine();
            const bool pick = ImGui::Selectable(m.name.c_str(), cur == &m);
            tell(key + ":" + m.name);
            if (pick) {
                s = m.assetId.toString();
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool Panel::prefabCombo(std::string& s, float width, const std::string& key) {
    // The project's prefabs, by name -- the name is what is kept.
    const float em = ImGui::GetFontSize();
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    const bool open = ImGui::BeginCombo("##v", s.empty() ? "(pick a prefab)" : s.c_str(),
                                        ImGuiComboFlags_HeightLarge);
    tell(key);
    if (open) {
        const std::vector<std::string> names = prefabNames ? prefabNames() : std::vector<std::string>{};
        if (names.empty()) ui::hint("No prefabs in this project yet:\nEdit > Save as Prefab.");
        for (const std::string& nm : names) {
            const bool pick = ImGui::Selectable(nm.c_str(), nm == s, 0, ImVec2(0.0f, em * 1.5f));
            tell(key + ":" + nm);
            if (pick) {
                s = nm;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool Panel::fileCombo(std::string& s, float width, const std::string& key) {
    // What is kept is the path from the project's folder when the file is in
    // it (proc::relativeFile), so the project can move.
    namespace fs = std::filesystem;
    const float em = ImGui::GetFontSize();
    bool changed = false;
    const std::string shown = s.empty() ? std::string("(pick an .svg)") : fs::path(s).filename().string();
    ImGui::SetNextItemWidth(width);
    const bool open = ImGui::BeginCombo("##v", shown.c_str(), ImGuiComboFlags_HeightLarge);
    tell(key);
    if (!s.empty()) ImGui::SetItemTooltip("%s", s.c_str());
    if (open) {
        const std::string dir = proc::projectDir() ? proc::projectDir()() : std::string();
        std::vector<std::string> files;
        std::error_code ec;
        if (!dir.empty())
            for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator() && files.size() < 2000; it.increment(ec)) {
                const std::string name = it->path().filename().string();
                if (it->is_directory(ec)) {
                    if (!name.empty() && (name[0] == '.' || name == "build" || name == "export")) it.disable_recursion_pending();
                    continue;
                }
                std::string ext = it->path().extension().string();
                for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
                if (ext == ".svg") files.push_back(proc::relativeFile(it->path().generic_string()));
            }
        std::sort(files.begin(), files.end());
        if (files.empty()) ui::hint(dir.empty() ? "No project open: Browse... for a file."
                                                : "No .svg in this project yet -- Browse..., or\ntrace a picture in the Image editor.");
        for (const std::string& f : files) {
            const bool pick = ImGui::Selectable(f.c_str(), f == s, 0, ImVec2(0.0f, em * 1.5f));
            tell(key + ":" + f);
            if (pick) {
                s = f;
                changed = true;
            }
        }
        ImGui::Separator();
        const bool browse = ImGui::Selectable("Browse...", false, 0, ImVec2(0.0f, em * 1.5f));
        tell(key + ":browse");
        ImGui::EndCombo();
        std::string out;
        const std::string from = !s.empty() ? fs::path(proc::resolveFile(s)).parent_path().generic_string() : dir;
        if (browse && ed::pickFile(out, from, "SVG drawings", "*.svg")) {
            s = proc::relativeFile(out);
            changed = true;
        }
    }
    return changed;
}

bool Panel::drawProps(proc::Node& n, const proc::Graph& g, std::string& promote) {
    const float em     = ImGui::GetFontSize();
    const float labelW = em * 8.5f;
    const float full   = ImGui::GetContentRegionAvail().x;
    bool changed = false;
    // Whether a row shows asks the node as it cooks: a setting an expression
    // switched on brings the rows that go with it.
    const std::unique_ptr<proc::Node> cooked = proc::resolved(g, n);
    const proc::Node& asCooked = cooked ? *cooked : n;
    const std::string tag = std::to_string(n.id) + ":";

    // A setting's expression, or null.
    auto exprOf = [&](const std::string& key) -> std::string* {
        auto it = n.exprs.find(key);
        return it == n.exprs.end() ? nullptr : &it->second;
    };
    auto followed = [&](const Property& pr) {
        if (exprOf(pr.key)) return true;
        if (pr.kind == PropKind::Vec3)
            for (const char* c : {".x", ".y", ".z"})
                if (exprOf(pr.key + c)) return true;
        return false;
    };
    // A setting's value written as a formula that gives it: what "Write an
    // expression" starts from, so turning one on changes nothing yet.
    auto asFormula = [&](const Property& pr, int comp) -> std::string {
        void* f = pr.field(&n);
        char b[64];
        switch (pr.kind) {
            case PropKind::Float: std::snprintf(b, sizeof b, "%g", *static_cast<float*>(f)); return b;
            case PropKind::Int:
            case PropKind::EnumInt: return std::to_string(*static_cast<int*>(f));
            case PropKind::Bool: return *static_cast<bool*>(f) ? "1" : "0";
            case PropKind::Vec3:
                std::snprintf(b, sizeof b, "%g", (*static_cast<glm::vec3*>(f))[comp < 0 ? 0 : comp]);
                return b;
            case PropKind::Text: {
                std::string t;
                for (char c : *static_cast<std::string*>(f)) { if (c == '$') t += '$'; t += c; }
                return t;
            }
            default: return "0";
        }
    };
    // The setting's name, as the button that opens what it can follow. Green
    // while it follows an expression, as in Houdini.
    const ImVec4 exprTint(0.45f, 0.85f, 0.45f, 1.0f);
    auto labelButton = [&](const Property& pr, float w) {
        const bool f = followed(pr);
        if (f) ImGui::PushStyleColor(ImGuiCol_Text, exprTint);
        const bool open = ImGui::Selectable(pr.label.c_str(), false, ImGuiSelectableFlags_AllowOverlap,
                                            ImVec2(w, 0.0f));
        if (f) ImGui::PopStyleColor();
        tell("link:" + pr.key);
        if (open || ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##link");
        ImGui::SetItemTooltip("%s", f ? "Follows an expression. Click: change what it follows,\n"
                                        "or keep the value and drop the expression."
                                      : "Click: make this a parameter of the object (Promote),\n"
                                        "follow one of its parameters, or write an expression.");
    };
    // What a setting can follow, in the menu its name opens.
    auto linkMenu = [&](const Property& pr) {
        if (!ImGui::BeginPopup("##link")) return;
        ui::sectionText(pr.label.c_str());
        const bool vec = pr.kind == PropKind::Vec3;
        if (ImGui::Selectable("Promote to parameter", false, 0, ImVec2(0.0f, em * 1.5f))) promote = pr.key;
        tell("promote:" + pr.key);
        ImGui::SetItemTooltip("A new parameter of the object, with this setting's value and\n"
                              "range; the setting follows it from now on. It shows on the\n"
                              "Parameters page and on the object's Inspector card.");
        // A material follows a Material (or a text), a prefab a Prefab.
        auto fits = [&](const proc::Parm& p) {
            if (!proc::linkable(pr.kind, p.type)) return false;
            if (vec) return p.type == proc::ParmType::Vector;
            if (pr.kind == PropKind::Text) {
                if (pr.key.rfind("material", 0) == 0) return p.type != proc::ParmType::Prefab;
                if (pr.key == "prefab") return p.type != proc::ParmType::Material;
            }
            return true;
        };
        bool any = false;
        for (const proc::Parm& p : g.parms) {
            if (!fits(p)) continue;
            if (!any) ui::sectionText("Follow a parameter");
            any = true;
            const std::string row = (p.label.empty() ? p.name : p.label) + "  (" + p.name + ")";
            const bool pick = ImGui::Selectable(row.c_str(), false, 0, ImVec2(0.0f, em * 1.5f));
            tell("follow:" + pr.key + ":" + p.name);
            if (pick) {
                if (vec) {
                    for (int k = 0; k < 3; ++k) n.exprs[pr.key + "." + "xyz"[k]] = proc::linkExpr(p, pr.kind, k);
                } else {
                    n.exprs[pr.key] = proc::linkExpr(p, pr.kind);
                }
                changed = true;
            }
        }
        ImGui::Separator();
        if (ImGui::Selectable(followed(pr) ? "Edit the expression" : "Write an expression", false, 0,
                              ImVec2(0.0f, em * 1.5f))) {
            if (vec) {
                for (int k = 0; k < 3; ++k) {
                    const std::string ck = pr.key + "." + "xyz"[k];
                    if (!exprOf(ck)) n.exprs[ck] = asFormula(pr, k);
                }
                m_exprFocus = tag + pr.key + ".x";
            } else {
                if (!exprOf(pr.key)) n.exprs[pr.key] = asFormula(pr, -1);
                m_exprFocus = tag + pr.key;
            }
            changed = true;
        }
        tell("writeexpr:" + pr.key);
        ImGui::SetItemTooltip("A formula over the object's parameters and the other nodes'\n"
                              "settings: ring_radius * 2,  hub.radius + 1,  ch(\"../hub/length\").\n"
                              "A text fills in $name. Emptied, the field keeps its value.");
        if (followed(pr)) {
            const bool keep = ImGui::Selectable("Keep the value, drop the expression", false, 0,
                                                ImVec2(0.0f, em * 1.5f));
            tell("freeze:" + pr.key);
            if (keep) {
                proc::freezeExpr(g, n, pr.key);
                for (const char* c : {".x", ".y", ".z"}) proc::freezeExpr(g, n, pr.key + c);
                changed = true;
            }
        }
        ImGui::EndPopup();
    };
    // The formula in place of the value: typed, Enter or a click away lands
    // it; emptied, the setting keeps the value it gives and is a number again.
    auto exprField = [&](const std::string& key, float w, bool valueBeside) {
        std::string* ex = exprOf(key);
        if (!ex) return;
        char buf[256];
        std::snprintf(buf, sizeof buf, "%s", ex->c_str());
        const std::string shown = proc::shownValue(g, n, key);
        const bool bad = shown.rfind("error: ", 0) == 0;
        ImGui::PushStyleColor(ImGuiCol_FrameBg, bad ? ImVec4(0.42f, 0.16f, 0.14f, 1.0f)
                                                    : ImVec4(0.16f, 0.32f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, bad ? ImVec4(1.0f, 0.75f, 0.70f, 1.0f) : ImVec4(0.75f, 1.0f, 0.75f, 1.0f));
        if (m_exprFocus == tag + key) {
            ImGui::SetKeyboardFocusHere();
            m_exprFocus.clear();
        }
        const float valW = valueBeside ? std::min(em * 5.0f, w * 0.35f) : 0.0f;
        ImGui::SetNextItemWidth(std::max(w - valW, em * 3.0f));
        ImGui::PushID(key.c_str());
        ImGui::InputText("##expr", buf, sizeof buf);
        ImGui::PopID();
        ImGui::PopStyleColor(2);
        tell("expr:" + key);
        ImGui::SetItemTooltip("%s", bad ? shown.c_str() : ("= " + shown).c_str());
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            std::string typed = buf;
            while (!typed.empty() && std::isspace(static_cast<unsigned char>(typed.back()))) typed.pop_back();
            if (typed.empty()) proc::freezeExpr(g, n, key);
            else *ex = typed;
            changed = true;
        }
        if (valueBeside) {
            ImGui::SameLine(0.0f, em * 0.3f);
            ImGui::AlignTextToFramePadding();
            if (bad) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "error");
            else     ImGui::TextDisabled("= %s", shown.c_str());
            ImGui::SetItemTooltip("%s", bad ? shown.c_str() : "What the expression gives now");
        }
    };

    for (const Property& pr : n.props()) {
        if (pr.visible && !pr.visible(const_cast<proc::Node*>(&asCooked))) continue;
        void* f = pr.field(&n);
        ImGui::PushID(pr.key.c_str());
        // A curve's points: a list, a row of three steppers each, with buttons
        // to add one (carrying the line on, or at the 3D cursor) and take one off.
        if (pr.kind == PropKind::Text && pr.key == "points") {
            std::string& s = *static_cast<std::string*>(f);
            std::vector<glm::vec3> pts = proc::parsePoints(s);
            ImGui::TextUnformatted(pr.label.c_str());
            // Two lines a point: its number with the button that takes it off,
            // then X, Y and Z across the whole width -- three steppers side by
            // side next to a label and a button would not fit a narrow panel.
            const float xw   = em * 2.4f;
            const float each = (full - 2.0f * em * 0.4f) / 3.0f;
            int  removeAt = -1;
            bool edited   = false;
            for (int i = 0; i < static_cast<int>(pts.size()); ++i) {
                ImGui::PushID(i);
                ImGui::AlignTextToFramePadding();
                // The row's name picks the point, as a click on its handle in
                // the scene does: lit there, where the arrow keys move it.
                const bool picked = m_drawing && m_ptFor == m_drawing->id && m_ptNode == n.id && m_pt == i;
                char rowName[24];
                std::snprintf(rowName, sizeof rowName, "Point %d", i + 1);
                if (ImGui::Selectable(rowName, picked, 0,
                                      ImVec2(std::max(full - xw, em * 6.0f) - em * 0.6f, 0.0f))) {
                    m_pt     = picked ? -1 : i;
                    m_ptNode = n.id;
                    m_ptFor  = m_drawing ? m_drawing->id : -1;
                }
                tell("points.pick." + std::to_string(i));
                ImGui::SetItemTooltip("Pick this point: its handle lights up in the scene,\n"
                                      "where the arrow keys move it (the pointer over the scene).");
                if (picked && m_ptScroll) {
                    ImGui::SetScrollHereY(0.35f);
                    m_ptScroll = false;
                }
                ImGui::SameLine(std::max(full - xw, em * 6.0f));
                ImGui::BeginDisabled(pts.size() <= 2);
                if (ImGui::Button("X", ImVec2(xw, 0.0f))) removeAt = i;
                ImGui::EndDisabled();
                tell("points.remove." + std::to_string(i));
                ImGui::SetItemTooltip("Take this point off (a curve keeps two at least)");
                const char* ids[3] = {"x", "y", "z"};
                for (int k = 0; k < 3; ++k) {
                    if (k > 0) ImGui::SameLine(0.0f, em * 0.4f);
                    edited |= numberField(ids[k], pts[static_cast<std::size_t>(i)][k], 0.5f, 0.0f, 0.0f, "%.1f",
                                          each, "points." + std::to_string(i) + "." + ids[k]);
                    ImGui::SetItemTooltip("%s", k == 0 ? "X" : k == 1 ? "Y" : "Z");
                }
                ImGui::PopID();
            }
            if (removeAt >= 0) {
                pts.erase(pts.begin() + removeAt);
                edited = true;
            }
            const ImVec2 btn(0.0f, ImGui::GetFrameHeight() + em * 0.35f);
            if (ImGui::Button("Add point", btn)) {
                // Carrying the line on the way its last stretch went.
                const glm::vec3 last = pts.empty() ? glm::vec3(0.0f) : pts.back();
                const glm::vec3 step = pts.size() >= 2 ? last - pts[pts.size() - 2] : glm::vec3(5.0f, 0.0f, 0.0f);
                pts.push_back(last + step);
                edited = true;
            }
            tell("points.add");
            ImGui::SameLine();
            glm::vec3 cur(0.0f);
            const bool haveCursor = m_d.cursor && m_d.cursor(cur) && m_drawing &&
                                    m_drawing->components.get<MeshComponent>() &&
                                    m_drawing->components.get<ProcGraphComponent>();
            ImGui::BeginDisabled(!haveCursor);
            if (ImGui::Button("Add point at the 3D cursor", btn) && haveCursor) {
                // From the world into the graph's own space: through the
                // object's transform, then back past the pivot its mesh was
                // centred by.
                const MeshComponent* mc = m_drawing->components.get<MeshComponent>();
                const ProcGraphComponent* pgc = m_drawing->components.get<ProcGraphComponent>();
                const glm::mat4 inv = glm::inverse(meshModelOf(*m_drawing, *mc));
                pts.push_back(glm::vec3(inv * glm::vec4(cur, 1.0f)) + pgc->pivot);
                edited = true;
            }
            ImGui::EndDisabled();
            tell("points.cursor");
            ImGui::SetItemTooltip("Put the 3D cursor where the point should go (Shift +\n"
                                  "right-click on the ground), then press this.");
            ui::hint("In the scene: drag a point (Ctrl: square to the curve's plane);\n"
                     "the + halfway along a stretch adds one; the arrow keys move\n"
                     "the picked one.");
            if (edited) {
                s = proc::formatPoints(pts);
                changed = true;
            }
            ImGui::PopID();
            continue;
        }
        // A position or an offset: three numbers need the whole width, so their
        // name goes on a line of its own.
        if (pr.kind == PropKind::Vec3) {
            labelButton(pr, std::min(full, labelW * 1.6f));
            linkMenu(pr);
            glm::vec3& v = *static_cast<glm::vec3*>(f);
            const float each = (full - 2.0f * em * 0.5f) / 3.0f;
            const char* fmt = pr.fmt.empty() ? "%.2f" : pr.fmt.c_str();
            for (int k = 0; k < 3; ++k) {
                if (k > 0) ImGui::SameLine(0.0f, em * 0.5f);
                const char* ids[3] = {"x", "y", "z"};
                const std::string ck = pr.key + "." + ids[k];
                if (exprOf(ck)) {
                    exprField(ck, each, false);
                    continue;
                }
                changed |= numberField(ids[k], v[k], pr.speed > 0.0f ? pr.speed : 0.1f,
                                       pr.min, pr.max, fmt, each, ck);
                ImGui::SetItemTooltip("%s", k == 0 ? "X" : k == 1 ? "Y" : "Z");
            }
            if (followed(pr))
                ui::hint("= %s, %s, %s", proc::shownValue(g, n, pr.key + ".x").c_str(),
                         proc::shownValue(g, n, pr.key + ".y").c_str(),
                         proc::shownValue(g, n, pr.key + ".z").c_str());
            ImGui::PopID();
            continue;
        }
        ImGui::AlignTextToFramePadding();
        labelButton(pr, labelW - em * 0.5f);
        linkMenu(pr);
        ImGui::SameLine(labelW);
        const float rest = std::max(full - labelW, em * 8.0f);
        if (exprOf(pr.key)) {
            exprField(pr.key, rest, true);
            ImGui::PopID();
            continue;
        }
        switch (pr.kind) {
            case PropKind::Float: {
                float& v = *static_cast<float*>(f);
                changed |= numberField("v", v, pr.speed > 0.0f ? pr.speed : 0.1f, pr.min, pr.max,
                                       pr.fmt.empty() ? "%.2f" : pr.fmt.c_str(), rest, pr.key);
                break;
            }
            case PropKind::Int: {
                int& v = *static_cast<int*>(f);
                float tmp = static_cast<float>(v);
                if (numberField("v", tmp, pr.speed >= 1.0f ? pr.speed : 1.0f, pr.min, pr.max, "%.0f", rest,
                                pr.key)) {
                    v = static_cast<int>(std::lround(tmp));
                    changed = true;
                }
                break;
            }
            case PropKind::Bool:
                changed |= ImGui::Checkbox("##v", static_cast<bool*>(f));
                tell(pr.key);
                break;
            case PropKind::EnumInt: {
                int& v = *static_cast<int*>(f);
                const int count = static_cast<int>(pr.enumLabels.size());
                const char* cur = (v >= 0 && v < count) ? pr.enumLabels[static_cast<std::size_t>(v)].c_str() : "?";
                ImGui::SetNextItemWidth(rest);
                const bool open = ImGui::BeginCombo("##v", cur, ImGuiComboFlags_HeightLarge);
                tell(pr.key);
                if (open) {
                    for (int i = 0; i < count; ++i) {
                        const bool pick = ImGui::Selectable(pr.enumLabels[static_cast<std::size_t>(i)].c_str(),
                                                            i == v, 0, ImVec2(0.0f, em * 1.5f));
                        tell(pr.key + ":" + std::to_string(i));
                        if (pick) {
                            v = i;
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                break;
            }
            case PropKind::Text: {
                std::string& s = *static_cast<std::string*>(f);
                if (pr.key.rfind("material", 0) == 0) {
                    // Every "material..." key is one (a facade has four).
                    changed |= materialCombo(s, rest, pr.key);
                } else if (pr.key == "prefab") {
                    changed |= prefabCombo(s, rest, pr.key);
                } else if (pr.key == "file") {
                    changed |= fileCombo(s, rest, pr.key);
                } else {
                    char buf[256];
                    std::snprintf(buf, sizeof buf, "%s", s.c_str());
                    ImGui::SetNextItemWidth(rest);
                    ImGui::InputText("##v", buf, sizeof buf);
                    if (ImGui::IsItemDeactivatedAfterEdit()) { s = buf; changed = true; }
                }
                break;
            }
            default:
                break;
        }
        ImGui::PopID();
    }
    return changed;
}

void Panel::settings(Entity& e, ProcGraphComponent& pg) {
    const float em = ImGui::GetFontSize();
    proc::Graph& g = pg.graph;
    proc::Node* n = g.find(m_node);
    if (!n) {
        ui::hint("Click a node on the left to see its settings.\n\n"
                 "Add node puts a new one in, not wired to anything:\n"
                 "drag from its dots, or click a dot and then the other end.");
        return;
    }
    const int id = n->id;
    const ImVec2 btn(0.0f, ImGui::GetFrameHeight() + em * 0.35f);

    // --- Name and kind --------------------------------------------------------
    if (m_nameFor != id) {
        std::snprintf(m_name, sizeof m_name, "%s", n->name.c_str());
        m_nameFor = id;
    }
    ui::title("%s", n->displayName());
    if (const proc::TypeInfo* ti = proc::typeInfo(n->typeId()); ti && !ti->tip.empty())
        ui::hint("%s", ti->tip.c_str());
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputText("##name", m_name, sizeof m_name);
    tell("name");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const std::string want = m_name;
        bool taken = want.empty();
        for (const auto& o : g.nodes) taken = taken || (o->id != id && o->name == want);
        if (taken) {
            m_note = want.empty() ? "A node needs a name." : "Another node is called that already.";
            std::snprintf(m_name, sizeof m_name, "%s", n->name.c_str());
        } else {
            m_note.clear();
            change(e, [&](proc::Graph& gg) { if (proc::Node* x = gg.find(id)) x->name = want; });
        }
        return;   // the cook replaced what `n` pointed into
    }

    // --- Flags ------------------------------------------------------------------
    const bool isOut = g.output == id;
    ImGui::BeginDisabled(isOut);
    const bool showIt = ImGui::Button(isOut ? "Shown as output" : "Show as output", btn);
    tell("show");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("What this node makes becomes the object -- the quickest way\n"
                          "to look at one step on its own. Set it back on the last node.");
    if (showIt) {
        change(e, [&](proc::Graph& gg) { gg.output = id; });
        return;
    }
    ImGui::SameLine();
    bool bypass = n->bypass;
    const bool flip = ImGui::Checkbox("Bypass", &bypass);
    tell("bypass");
    if (flip) {
        change(e, [&](proc::Graph& gg) { if (proc::Node* x = gg.find(id)) x->bypass = bypass; });
        return;
    }
    ImGui::SetItemTooltip("Skip this step: its input passes through untouched.");
    ImGui::SameLine();
    const bool drop = ImGui::Button(m_sel.size() > 1 ? "Delete all picked" : "Delete", btn);
    tell("delete");
    if (drop) {
        removePicked(e);
        return;
    }
    ImGui::SetItemTooltip("Take the picked nodes out (the Delete key does the same).\n"
                          "What one fed is fed by its first input instead, so a\n"
                          "chain stays closed. Undo brings them back.");
    ImGui::SameLine();
    const bool moveIt = ImGui::Button(m_moveArmed == id ? "Moving..." : "Move", btn);
    tell("move");
    ImGui::SetItemTooltip("Move the node without dragging: press this, then click\n"
                          "where it should go on the canvas.");
    if (moveIt) m_moveArmed = (m_moveArmed == id) ? -1 : id;
    const std::vector<int> used = g.upstream(g.output);
    if (std::find(used.begin(), used.end(), id) == used.end()) {
        const bool merge = ImGui::Button("Merge into output", btn);
        tell("merge");
        if (merge) {
            change(e, [&](proc::Graph& gg) { proc::mergeIntoOutput(gg, id); });
            return;
        }
        ImGui::SetItemTooltip("This node is not part of the object yet. Add what it makes\n"
                              "to the output.");
        ImGui::SameLine();
        ui::hint("Not part of the object yet.");
    }

    // --- Inputs -------------------------------------------------------------------
    const int slots = n->variadic() ? static_cast<int>(n->inputs.size()) : n->inputSlots();
    if (slots > 0 || n->variadic()) {
        ui::sectionText("Inputs");
        // The nodes that may feed `id` without making a loop.
        std::vector<const proc::Node*> feeders;
        for (const auto& o : g.nodes)
            if (!g.wouldCycle(id, o->id)) feeders.push_back(o.get());
        auto pick = [&](const char* label, int cur, int slot, bool removable) -> bool {
            const proc::Node* src = g.find(cur);
            ImGui::PushID(slot);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::SameLine(em * 8.5f);
            ImGui::SetNextItemWidth(removable ? -(em * 3.0f) : -1.0f);
            bool done = false;
            const bool open = ImGui::BeginCombo("##src", src ? src->name.c_str() : "(nothing)",
                                                ImGuiComboFlags_HeightLarge);
            tell("input:" + std::to_string(slot));
            if (open) {
                if (!removable && ImGui::Selectable("(nothing)", cur < 0, 0, ImVec2(0.0f, em * 1.5f))) {
                    change(e, [&](proc::Graph& gg) { gg.connect(id, slot, -1); });
                    done = true;
                }
                for (const proc::Node* o : feeders) {
                    if (done) break;
                    const bool chosen = ImGui::Selectable(o->name.c_str(), o->id == cur, 0,
                                                          ImVec2(0.0f, em * 1.5f));
                    tell("input:" + std::to_string(slot) + ":" + o->name);
                    if (chosen) {
                        const int sid = o->id;
                        change(e, [&](proc::Graph& gg) { gg.connect(id, slot, sid); });
                        done = true;
                    }
                }
                ImGui::EndCombo();
            }
            if (removable && !done) {
                ImGui::SameLine();
                const bool unwire = ImGui::Button("X", ImVec2(em * 2.4f, 0.0f));
                tell("unwire:" + std::to_string(slot));
                if (unwire) {
                    change(e, [&](proc::Graph& gg) { gg.connect(id, slot, -1); });
                    done = true;
                }
                ImGui::SetItemTooltip("Unwire this input");
            }
            ImGui::PopID();
            return done;
        };
        if (n->variadic()) {
            for (int s = 0; s < slots; ++s) {
                char label[32];
                std::snprintf(label, sizeof label, "Input %d", s + 1);
                if (pick(label, n->inputs[static_cast<std::size_t>(s)], s, true)) return;
            }
            if (pick("Add", -1, slots, false)) return;
        } else {
            for (int s = 0; s < slots; ++s) {
                const int cur = s < static_cast<int>(n->inputs.size()) ? n->inputs[static_cast<std::size_t>(s)] : -1;
                if (pick(n->inputName(s), cur, s, false)) return;
            }
        }
    }

    // --- Settings -----------------------------------------------------------------
    if (!n->props().empty()) {
        ui::sectionText("Settings");
        // Drawn against a copy: the undo step needs the object as it was BEFORE
        // the click, and a widget changes its value the moment it is clicked.
        std::unique_ptr<proc::Node> work = n->clone();
        m_drawing = &e;
        std::string promoteKey;
        const bool edited = drawProps(*work, g, promoteKey);
        m_drawing = nullptr;
        if (edited || !promoteKey.empty()) {
            std::string made;
            const std::string nodeName = n->name;   // `n` goes with the cook
            change(e, [&](proc::Graph& gg) {
                for (auto& slot : gg.nodes)
                    if (slot->id == id) { slot = std::move(work); break; }
                if (promoteKey.empty()) return;
                if (proc::Node* x = gg.find(id))
                    for (const Property& pr : x->props())
                        if (pr.key == promoteKey) { made = proc::promote(gg, *x, pr); break; }
            });
            if (!made.empty()) {
                m_note = "Promoted to parameter \"" + made + "\": it is on the Parameters page and on the\n"
                         "object's Inspector card; " + nodeName + "." + promoteKey + " follows it.";
                for (std::size_t i = 0; i < pg.graph.parms.size(); ++i)
                    if (pg.graph.parms[i].name == made) m_parmSel = static_cast<int>(i);
            }
            return;
        }
    }

    // --- What it made ---------------------------------------------------------------
    ImGui::Spacing();
    if (m_info.faces.find(id) == m_info.faces.end()) {
        proc::CookInfo more;
        proc::cook(g, id, &more);
        for (const auto& [k, v] : more.faces)   m_info.faces[k]   = v;
        for (const auto& [k, v] : more.corners) m_info.corners[k] = v;
        for (const auto& [k, v] : more.errors)  m_info.errors[k]  = v;
        for (const auto& [k, v] : more.curves)  m_info.curves[k]  = v;
        for (const auto& [k, v] : more.selected) m_info.selected[k] = v;
    }
    auto count = [&](const std::unordered_map<int, std::size_t>& m) {
        auto it = m.find(id);
        return it == m.end() ? std::size_t(0) : it->second;
    };
    if (m_info.faces.count(id)) {
        ui::hint("Makes %zu faces, %zu curves, %zu points.", count(m_info.faces),
                 count(m_info.curves), count(m_info.corners));
        if (count(m_info.prefabs) > 0)
            ui::hint("Places %zu prefabs (as objects under this one).", count(m_info.prefabs));
        if (m_info.selected.count(id))
            ui::hint("%zu of the points are selected (lit in the viewport).", count(m_info.selected));
    }
    if (auto err = m_info.errors.find(id); err != m_info.errors.end())
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", err->second.c_str());
    ImGui::Spacing();
    ui::hint("The object is cooked from this graph on every change; edits made\n"
             "to its mesh by hand are replaced by the next one.");
}

// =============================================================================
// The parameters
// =============================================================================

bool Panel::parmWidget(proc::Parm& p, const std::string& key) {
    const float em     = ImGui::GetFontSize();
    const float labelW = em * 8.5f;
    const float full   = ImGui::GetContentRegionAvail().x;
    const float rest   = std::max(full - labelW, em * 8.0f);
    const char* label  = p.label.empty() ? p.name.c_str() : p.label.c_str();
    auto tip = [&] { if (!p.tip.empty()) ImGui::SetItemTooltip("%s", p.tip.c_str()); };
    bool changed = false;
    switch (p.type) {
        case proc::ParmType::Label:
            ui::sectionText(label);
            return false;
        case proc::ParmType::Separator:
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            return false;
        case proc::ParmType::Vector: {
            ImGui::TextUnformatted(label);
            tip();
            const float each = (full - 2.0f * em * 0.5f) / 3.0f;
            const char* ids[3] = {"x", "y", "z"};
            for (int k = 0; k < 3; ++k) {
                if (k > 0) ImGui::SameLine(0.0f, em * 0.5f);
                changed |= numberField(ids[k], p.value[k], p.step > 0.0f ? p.step : 0.1f, p.min, p.max, "%g",
                                       each, key + "." + ids[k]);
                ImGui::SetItemTooltip("%s", k == 0 ? "X" : k == 1 ? "Y" : "Z");
            }
            return changed;
        }
        default: break;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    tip();
    ImGui::SameLine(labelW);
    switch (p.type) {
        case proc::ParmType::Float:
            changed = numberField("v", p.value.x, p.step > 0.0f ? p.step : 0.1f, p.min, p.max, "%g", rest, key);
            break;
        case proc::ParmType::Int: {
            float t = std::round(p.value.x);
            if (numberField("v", t, std::max(1.0f, std::round(p.step)), p.min, p.max, "%.0f", rest, key)) {
                p.value.x = std::round(t);
                changed = true;
            }
            break;
        }
        case proc::ParmType::Toggle: {
            bool b = p.value.x != 0.0f;
            if (ImGui::Checkbox("##v", &b)) {
                p.value.x = b ? 1.0f : 0.0f;
                changed = true;
            }
            tell(key);
            break;
        }
        case proc::ParmType::Menu: {
            const int count = static_cast<int>(p.items.size());
            const int v = static_cast<int>(std::lround(p.value.x));
            const char* cur = (v >= 0 && v < count) ? p.items[static_cast<std::size_t>(v)].c_str() : "?";
            ImGui::SetNextItemWidth(rest);
            const bool open = ImGui::BeginCombo("##v", cur, ImGuiComboFlags_HeightLarge);
            tell(key);
            if (open) {
                for (int i = 0; i < count; ++i) {
                    const bool pick = ImGui::Selectable(p.items[static_cast<std::size_t>(i)].c_str(), i == v, 0,
                                                        ImVec2(0.0f, em * 1.5f));
                    tell(key + ":" + std::to_string(i));
                    if (pick) {
                        p.value.x = static_cast<float>(i);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            break;
        }
        case proc::ParmType::String: {
            char buf[256];
            std::snprintf(buf, sizeof buf, "%s", p.text.c_str());
            ImGui::SetNextItemWidth(rest);
            ImGui::InputText("##v", buf, sizeof buf);
            tell(key);
            if (ImGui::IsItemDeactivatedAfterEdit()) { p.text = buf; changed = true; }
            break;
        }
        case proc::ParmType::Material: changed = materialCombo(p.text, rest, key); break;
        case proc::ParmType::Prefab:   changed = prefabCombo(p.text, rest, key); break;
        default: break;
    }
    tip();
    return changed;
}

bool Panel::drawParmValues(const proc::Graph& g, std::vector<proc::Parm>& work, const char* where) {
    // Folders in the order they first come up, the parameters without one
    // above them all.
    std::vector<std::string> folders{""};
    for (const proc::Parm& p : work)
        if (std::find(folders.begin(), folders.end(), p.folder) == folders.end()) folders.push_back(p.folder);
    bool changed = false;
    for (const std::string& f : folders) {
        if (!f.empty()) {
            ImGui::PushID(f.c_str());
            const bool open = ui::header(f.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            tell(std::string(where) + "folder:" + f);
            ImGui::PopID();
            if (!open) continue;
            ImGui::Indent();
        }
        for (std::size_t i = 0; i < work.size(); ++i) {
            proc::Parm& p = work[i];
            if (p.folder != f || proc::parmHidden(g, p)) continue;
            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginDisabled(proc::parmDisabled(g, p));
            changed |= parmWidget(p, std::string(where) + p.name);
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        if (!f.empty()) ImGui::Unindent();
    }
    return changed;
}

void Panel::parmsPage(Entity& e, ProcGraphComponent& pg) {
    const float em = ImGui::GetFontSize();
    const ImVec2 btn(0.0f, ImGui::GetFrameHeight() + em * 0.35f);
    proc::Graph& g = pg.graph;
    if (m_parmSel >= static_cast<int>(g.parms.size())) m_parmSel = static_cast<int>(g.parms.size()) - 1;

    if (ImGui::Button("Add parameter", btn)) ImGui::OpenPopup("##addParm");
    tell("parm.add");
    ImGui::SetItemTooltip("A new control on the object's panel. Or promote a node's\n"
                          "setting: click its name on the Node page.");
    if (ImGui::BeginPopup("##addParm")) {
        const auto& types = proc::parmTypeLabels();
        for (std::size_t t = 0; t < types.size(); ++t) {
            const bool pick = ImGui::Selectable(types[t].c_str(), false, 0, ImVec2(em * 10.0f, em * 1.5f));
            tell("parm.add:" + types[t]);
            if (!pick) continue;
            int at = -1;
            change(e, [&](proc::Graph& gg) {
                proc::Parm p;
                p.type  = static_cast<proc::ParmType>(t);
                p.name  = gg.uniqueParmName(p.type == proc::ParmType::Label ? "heading" : types[t]);
                p.label = p.type == proc::ParmType::Separator ? "" : p.type == proc::ParmType::Label ? "Heading"
                                                                                                   : types[t];
                switch (p.type) {
                    case proc::ParmType::Float:  p.value.x = 1.0f; p.max = 10.0f; p.step = 0.1f; break;
                    case proc::ParmType::Int:    p.value.x = 1.0f; p.max = 10.0f; p.step = 1.0f; break;
                    case proc::ParmType::Toggle: p.value.x = 1.0f; break;
                    case proc::ParmType::Menu:   p.items = {"First", "Second", "Third"}; break;
                    default: break;
                }
                // Next to the one picked, in its folder.
                at = m_parmSel >= 0 && m_parmSel < static_cast<int>(gg.parms.size()) ? m_parmSel + 1
                                                                                     : static_cast<int>(gg.parms.size());
                if (at < static_cast<int>(gg.parms.size()) + 1 && m_parmSel >= 0 &&
                    m_parmSel < static_cast<int>(gg.parms.size()))
                    p.folder = gg.parms[static_cast<std::size_t>(m_parmSel)].folder;
                gg.parms.insert(gg.parms.begin() + at, std::move(p));
            }, false);
            m_parmSel   = at;
            m_editIface = true;
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const bool iface = ImGui::Button(m_editIface ? "Done editing" : "Edit interface", btn);
    tell("parm.iface");
    ImGui::SetItemTooltip("Lay the panel out: names, labels, kinds, ranges, folders,\n"
                          "when a control hides itself. Done: back to using it.");
    if (iface) m_editIface = !m_editIface;
    ImGui::Spacing();

    if (m_editIface) {
        parmEditor(e, pg);
        return;
    }
    if (g.parms.empty()) {
        ui::hint("No parameters yet. A parameter is a control of the object's\n"
                 "own -- \"Ring radius\", \"Spokes\" -- that settings of any number\n"
                 "of nodes follow.\n\n"
                 "On the Node page, click a setting's name and Promote it;\n"
                 "or Add parameter here, then click a setting's name and\n"
                 "pick it under \"Follow a parameter\". A setting can also be\n"
                 "a formula over them: ring_radius - hub.radius.");
        return;
    }
    std::vector<proc::Parm> work = g.parms;
    if (drawParmValues(g, work, "parm:")) change(e, [&](proc::Graph& gg) { gg.parms = std::move(work); });
}

void Panel::parmEditor(Entity& e, ProcGraphComponent& pg) {
    const float em     = ImGui::GetFontSize();
    const float labelW = em * 7.0f;
    const ImVec2 btn(0.0f, ImGui::GetFrameHeight() + em * 0.35f);
    proc::Graph& g = pg.graph;
    const auto& types = proc::parmTypeLabels();

    // --- The list, in the panel's order -------------------------------------------
    if (g.parms.empty()) ui::hint("No parameters yet: Add parameter, or promote a setting.");
    // Not a scrolling box of its own: the page scrolls, and a row half out of
    // a box inside it is a target that is not quite there.
    if (!g.parms.empty()) {
        for (std::size_t i = 0; i < g.parms.size(); ++i) {
            const proc::Parm& p = g.parms[i];
            char row[192];
            std::snprintf(row, sizeof row, "%s%s%s   %s  [%s]", p.folder.empty() ? "" : p.folder.c_str(),
                          p.folder.empty() ? "" : " / ", p.label.empty() ? "--" : p.label.c_str(), p.name.c_str(),
                          types[static_cast<std::size_t>(p.type)].c_str());
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(row, m_parmSel == static_cast<int>(i), 0, ImVec2(0.0f, em * 1.4f)))
                m_parmSel = static_cast<int>(i);
            tell("parm.row:" + p.name);
            ImGui::PopID();
        }
        ImGui::Separator();
    }
    if (m_parmSel < 0 || m_parmSel >= static_cast<int>(g.parms.size())) {
        if (!g.parms.empty()) ui::hint("Click a parameter to lay it out.");
        return;
    }
    const std::size_t sel = static_cast<std::size_t>(m_parmSel);

    // --- Order, and out -------------------------------------------------------------
    ImGui::BeginDisabled(sel == 0);
    const bool up = ImGui::Button("Up", btn);
    ImGui::EndDisabled();
    tell("parm.up");
    ImGui::SameLine();
    ImGui::BeginDisabled(sel + 1 >= g.parms.size());
    const bool down = ImGui::Button("Down", btn);
    ImGui::EndDisabled();
    tell("parm.down");
    ImGui::SameLine();
    const bool drop = ImGui::Button("Delete", btn);
    tell("parm.delete");
    ImGui::SetItemTooltip("Take the parameter out. The settings that followed it keep\n"
                          "the value it gave them, as ordinary numbers.");
    if (up || down) {
        const std::size_t to = up ? sel - 1 : sel + 1;
        change(e, [&](proc::Graph& gg) { std::swap(gg.parms[sel], gg.parms[to]); }, false);
        m_parmSel = static_cast<int>(to);
        return;
    }
    if (drop) {
        const std::string nm = g.parms[sel].name;
        change(e, [&](proc::Graph& gg) { proc::removeParm(gg, nm); });
        m_parmSel = std::min(m_parmSel, static_cast<int>(pg.graph.parms.size()) - 1);
        return;
    }

    // --- Its definition -------------------------------------------------------------------
    proc::Parm p = g.parms[sel];
    const std::string was = p.name;
    bool edited = false;
    auto textRow = [&](const char* label, std::string& v, const char* key, const char* tipText) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(labelW);
        char buf[256];
        std::snprintf(buf, sizeof buf, "%s", v.c_str());
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText((std::string("##") + key).c_str(), buf, sizeof buf);
        tell(std::string("parm.") + key);
        if (tipText) ImGui::SetItemTooltip("%s", tipText);
        if (ImGui::IsItemDeactivatedAfterEdit()) { v = buf; return true; }
        return false;
    };
    ui::sectionText("Parameter");
    std::string name = p.name;
    if (textRow("Name", name, "name", "What expressions call it: letters, digits and _")) {
        const std::string ok = g.uniqueParmName(name);
        if (name == was) {
        } else if (ok != name) {
            m_note = "\"" + name + "\" cannot be a parameter's name (taken, or not a word an\n"
                     "expression can say). \"" + ok + "\" would do.";
        } else {
            m_note.clear();
            change(e, [&](proc::Graph& gg) { proc::renameParm(gg, was, name); });
            return;
        }
    }
    if (proc::parmHasValue(p.type) || p.type == proc::ParmType::Label)
        edited |= textRow("Label", p.label, "label", "What the panel says");
    // The kind: a number can become an integer or a toggle and keep its value.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Kind");
    ImGui::SameLine(labelW);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##kind", types[static_cast<std::size_t>(p.type)].c_str(), ImGuiComboFlags_HeightLarge)) {
        for (std::size_t t = 0; t < types.size(); ++t) {
            const bool pick = ImGui::Selectable(types[t].c_str(), static_cast<std::size_t>(p.type) == t, 0,
                                                ImVec2(0.0f, em * 1.5f));
            tell("parm.kind:" + types[t]);
            if (pick && static_cast<std::size_t>(p.type) != t) {
                p.type = static_cast<proc::ParmType>(t);
                if (p.type == proc::ParmType::Menu && p.items.empty()) p.items = {"First", "Second"};
                if (p.type == proc::ParmType::Int && p.step < 1.0f) p.step = 1.0f;
                edited = true;
            }
        }
        ImGui::EndCombo();
    }
    tell("parm.kind");
    // The folder: typed, or one the panel has already.
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Folder");
        ImGui::SameLine(labelW);
        char buf[128];
        std::snprintf(buf, sizeof buf, "%s", p.folder.c_str());
        ImGui::SetNextItemWidth(-(em * 2.6f));
        ImGui::InputTextWithHint("##folder", "(none: at the top)", buf, sizeof buf);
        tell("parm.folder");
        ImGui::SetItemTooltip("The heading it sits under on the panel; parameters of one\n"
                              "folder fold away together.");
        if (ImGui::IsItemDeactivatedAfterEdit()) { p.folder = buf; edited = true; }
        ImGui::SameLine();
        if (ImGui::Button("v##folders", ImVec2(em * 2.2f, 0.0f))) ImGui::OpenPopup("##folders");
        ImGui::SetItemTooltip("A folder the panel has already");
        if (ImGui::BeginPopup("##folders")) {
            std::vector<std::string> seen;
            if (ImGui::Selectable("(none)", p.folder.empty())) { p.folder.clear(); edited = true; }
            for (const proc::Parm& o : g.parms) {
                if (o.folder.empty() || std::find(seen.begin(), seen.end(), o.folder) != seen.end()) continue;
                seen.push_back(o.folder);
                if (ImGui::Selectable(o.folder.c_str(), o.folder == p.folder)) { p.folder = o.folder; edited = true; }
            }
            ImGui::EndPopup();
        }
    }
    if (proc::parmHasValue(p.type)) edited |= textRow("Tooltip", p.tip, "tip", "Said when the pointer rests on it");

    // Range and step, for the numbers.
    const bool numeric = p.type == proc::ParmType::Float || p.type == proc::ParmType::Int ||
                         p.type == proc::ParmType::Vector;
    if (numeric) {
        ui::sectionText("Range");
        const float rest = std::max(ImGui::GetContentRegionAvail().x - labelW, em * 8.0f);
        auto numRow = [&](const char* label, float& v, float step, const char* key) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::SameLine(labelW);
            return numberField(key, v, step, 0.0f, 0.0f, "%g", rest, std::string("parm.") + key);
        };
        edited |= numRow("Min", p.min, p.type == proc::ParmType::Int ? 1.0f : 0.5f, "min");
        edited |= numRow("Max", p.max, p.type == proc::ParmType::Int ? 1.0f : 0.5f, "max");
        edited |= numRow("Step", p.step, p.type == proc::ParmType::Int ? 1.0f : 0.05f, "step");
        p.step = std::max(p.step, p.type == proc::ParmType::Int ? 1.0f : 0.0001f);
        ui::hint(p.max > p.min ? "Kept between min and max." : "Max not above min: no limit.");
    }
    if (p.type == proc::ParmType::Menu) {
        ui::sectionText("Choices, one a line");
        std::string all;
        for (std::size_t i = 0; i < p.items.size(); ++i) all += (i ? "\n" : "") + p.items[i];
        char buf[1024];
        std::snprintf(buf, sizeof buf, "%s", all.c_str());
        ImGui::InputTextMultiline("##items", buf, sizeof buf, ImVec2(-1.0f, em * 6.0f));
        tell("parm.items");
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            p.items.clear();
            std::string line;
            for (const char* c = buf;; ++c) {
                if (*c == '\n' || *c == 0) {
                    if (!line.empty()) p.items.push_back(line);
                    line.clear();
                    if (*c == 0) break;
                } else {
                    line += *c;
                }
            }
            if (p.items.empty()) p.items.push_back("(none)");
            edited = true;
        }
    }
    if (proc::parmHasValue(p.type)) {
        ui::sectionText("Value");
        ImGui::PushID("value");
        edited |= parmWidget(p, "parm.value");
        ImGui::PopID();
    }

    // When it shows.
    ui::sectionText("Hide / grey out when");
    auto whenRow = [&](const char* label, std::string& v, const char* key) {
        const bool landed = textRow(label, v, key, "An expression over the parameters: \"!windows\",\n"
                                                   "\"style != 2\". Empty: never.");
        if (!v.empty()) {
            const proc::ExprResult r = proc::evalExpr(g, v);
            if (!r.ok()) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "  %s", r.error.c_str());
            else ui::hint("  now: %s", r.value != 0.0 ? "yes" : "no");
        }
        return landed;
    };
    edited |= whenRow("Hide when", p.hideWhen, "hide");
    edited |= whenRow("Grey when", p.disableWhen, "disable");

    // Who follows it.
    if (proc::parmHasValue(p.type)) {
        ui::sectionText("Followed by");
        const std::vector<std::string> users = proc::parmUsers(g, p.name);
        if (users.empty())
            ui::hint("Nothing yet. On the Node page, click a setting's name and\n"
                     "pick \"%s\" under Follow a parameter -- or name it in an\n"
                     "expression: %s * 2.", p.name.c_str(), p.name.c_str());
        for (const std::string& u : users) {
            const bool go = ImGui::Selectable(u.c_str(), false, 0, ImVec2(0.0f, em * 1.4f));
            tell("parm.user:" + u);
            ImGui::SetItemTooltip("Show this node");
            if (go) {
                const std::string nodeName = u.substr(0, u.find('.'));
                for (const auto& n : g.nodes)
                    if (n->name == nodeName) pickNode(n->id);
                m_tab = 0;
            }
        }
    }
    if (edited) change(e, [&](proc::Graph& gg) { gg.parms[sel] = std::move(p); });
}

bool Panel::parmCard(int id) {
    g_probe = &probe;
    Entity* e = nullptr;
    for (Entity& en : m_d.ed.entities)
        if (en.id == id) e = &en;
    ProcGraphComponent* pg = e ? e->components.get<ProcGraphComponent>() : nullptr;
    if (!pg) return false;
    if (pg->graph.parms.empty()) {
        ui::hint("No parameters yet: in the node graph, click a setting's\n"
                 "name and Promote it -- it shows up here, to set the\n"
                 "object up without opening the graph.");
        return false;
    }
    ImGui::PushID("procParms");
    std::vector<proc::Parm> work = pg->graph.parms;
    const bool changed = drawParmValues(pg->graph, work, "card:");
    ImGui::PopID();
    if (changed) change(*e, [&](proc::Graph& gg) { gg.parms = std::move(work); });
    return changed;
}

} // namespace procui
