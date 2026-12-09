#include "ProcGraph.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iterator>
#include <unordered_set>
#include <utility>

#include <nlohmann/json.hpp>

#include "PropertyMeta.hpp"   // writeProps / readProps

namespace proc {

// --- The registry -------------------------------------------------------------

namespace {
std::vector<TypeInfo>& registryRef() {
    static std::vector<TypeInfo> r;
    return r;
}

// The Add menus list the kinds a category at a time, in this order. The
// registrars of two files run in no fixed order, and a category whose kinds
// came in apart would show up twice.
int categoryRank(const std::string& c) {
    static const char* const order[] = {"Shapes", "Curves", "Points", "Combine", "Copies",
                                        "Detail", "Deform", "Buildings", "Structures", "Look"};
    for (int i = 0; i < static_cast<int>(std::size(order)); ++i)
        if (c == order[i]) return i;
    return 100;
}
} // namespace

void registerType(TypeInfo info) {
    std::vector<TypeInfo>& r = registryRef();
    const int rank = categoryRank(info.category);
    const auto at = std::find_if(r.begin(), r.end(),
                                 [&](const TypeInfo& t) { return categoryRank(t.category) > rank; });
    r.insert(at, std::move(info));
}
const std::vector<TypeInfo>& registry() { return registryRef(); }

const TypeInfo* typeInfo(const std::string& typeId) {
    for (const TypeInfo& t : registry())
        if (t.typeId == typeId) return &t;
    return nullptr;
}

std::unique_ptr<Node> make(const std::string& typeId) {
    const TypeInfo* t = typeInfo(typeId);
    return t ? t->make() : nullptr;
}

// --- The graph ----------------------------------------------------------------

Graph& Graph::operator=(const Graph& o) {
    if (this == &o) return *this;
    nodes.clear();
    nodes.reserve(o.nodes.size());
    for (const auto& n : o.nodes) {
        std::unique_ptr<Node> c = n->clone();
        // clone() copies the derived settings AND the base fields (it is a copy
        // construction of the whole object); said here because a kind that
        // forgot to derive from NodeOf would lose its wiring on every undo.
        nodes.push_back(std::move(c));
    }
    parms  = o.parms;
    output = o.output;
    nextId = o.nextId;
    return *this;
}

Node* Graph::find(int id) {
    for (auto& n : nodes)
        if (n->id == id) return n.get();
    return nullptr;
}

const Node* Graph::find(int id) const {
    for (const auto& n : nodes)
        if (n->id == id) return n.get();
    return nullptr;
}

std::string Graph::uniqueName(const std::string& base) const {
    // "tube3" asks for another tube: the number is not part of what it is.
    std::string stem = base;
    while (!stem.empty() && stem.back() >= '0' && stem.back() <= '9') stem.pop_back();
    if (stem.empty()) stem = "node";
    for (int k = 1;; ++k) {
        const std::string nm = stem + std::to_string(k);
        bool taken = false;
        for (const auto& n : nodes) taken = taken || n->name == nm;
        if (!taken) return nm;
    }
}

Node& Graph::add(std::unique_ptr<Node> n) {
    n->id = nextId++;
    if (n->name.empty()) n->name = uniqueName(n->typeId());
    if (!n->variadic()) n->inputs.resize(static_cast<std::size_t>(n->inputSlots()), -1);
    nodes.push_back(std::move(n));
    return *nodes.back();
}

void Graph::remove(int id) {
    const Node* gone = find(id);
    if (!gone) return;
    const int through = gone->inputs.empty() ? -1 : gone->inputs.front();
    for (auto& n : nodes) {
        if (n->id == id) continue;
        for (std::size_t s = 0; s < n->inputs.size();) {
            if (n->inputs[s] != id) { ++s; continue; }
            if (n->variadic() && through < 0) {
                // A merge just loses that strand; a gap in its list would be a
                // slot nobody asked for.
                n->inputs.erase(n->inputs.begin() + static_cast<std::ptrdiff_t>(s));
                continue;
            }
            n->inputs[s] = through;
            ++s;
        }
    }
    if (output == id) output = through;
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
                               [id](const std::unique_ptr<Node>& n) { return n->id == id; }),
                nodes.end());
}

std::vector<int> Graph::upstream(int id) const {
    std::vector<int> out;
    std::vector<int> todo{id};
    std::unordered_set<int> seen;
    while (!todo.empty()) {
        const int cur = todo.back();
        todo.pop_back();
        if (!seen.insert(cur).second) continue;
        const Node* n = find(cur);
        if (!n) continue;
        out.push_back(cur);
        for (int in : n->inputs)
            if (in >= 0) todo.push_back(in);
    }
    return out;
}

bool Graph::placedByHand() const {
    for (const auto& n : nodes)
        if (n->placed) return true;
    return false;
}

bool Graph::wouldCycle(int consumer, int source) const {
    if (source < 0) return false;
    if (source == consumer) return true;
    const std::vector<int> up = upstream(source);
    return std::find(up.begin(), up.end(), consumer) != up.end();
}

bool Graph::connect(int consumer, int slot, int source) {
    Node* n = find(consumer);
    if (!n || slot < 0) return false;
    if (source >= 0 && (!find(source) || wouldCycle(consumer, source))) return false;
    if (n->variadic()) {
        const std::size_t s = static_cast<std::size_t>(slot);
        if (s >= n->inputs.size()) {
            if (source >= 0) n->inputs.push_back(source);
        } else if (source < 0) {
            n->inputs.erase(n->inputs.begin() + static_cast<std::ptrdiff_t>(s));
        } else {
            n->inputs[s] = source;
        }
        return true;
    }
    if (slot >= n->inputSlots()) return false;
    n->inputs.resize(static_cast<std::size_t>(n->inputSlots()), -1);
    n->inputs[static_cast<std::size_t>(slot)] = source;
    return true;
}

// {"output": 7, "nextId": 12, "nodes": [{"id": 1, "kind": "tube", "name":
// "hub", "inputs": [], "bypass": false, <its settings>}, ...]}. "kind" for
// the same reason as the modifier stack: "type" is the component's.
void Graph::save(nlohmann::json& j) const {
    j["output"] = output;
    j["nextId"] = nextId;
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& n : nodes) {
        nlohmann::json e;
        e["id"]     = n->id;
        e["kind"]   = n->typeId();
        e["name"]   = n->name;
        e["inputs"] = n->inputs;
        if (n->bypass) e["bypass"] = true;
        if (n->placed) e["pos"] = nlohmann::json::array({n->pos.x, n->pos.y});
        if (!n->exprs.empty()) e["exprs"] = n->exprs;
        writeProps(e, n->props(), n.get());
        arr.push_back(std::move(e));
    }
    j["nodes"] = std::move(arr);
    // {"parms": [{"name": "ring_radius", "type": 0, "label": "Ring radius",
    // "value": [60, 0, 0], "min": 20, "max": 200, "step": 1}, ...]} -- only
    // what a parameter has: a label keeps no range, a number no text.
    if (!parms.empty()) {
        nlohmann::json pa = nlohmann::json::array();
        for (const Parm& p : parms) {
            nlohmann::json e;
            e["name"] = p.name;
            e["type"] = static_cast<int>(p.type);
            if (!p.label.empty())  e["label"]  = p.label;
            if (!p.folder.empty()) e["folder"] = p.folder;
            if (!p.tip.empty())    e["tip"]    = p.tip;
            if (parmHasValue(p.type) && !parmIsText(p.type)) {
                e["value"] = nlohmann::json::array({p.value.x, p.value.y, p.value.z});
                e["min"] = p.min;
                e["max"] = p.max;
                e["step"] = p.step;
            }
            if (parmIsText(p.type)) e["text"] = p.text;
            if (p.type == ParmType::Menu) e["items"] = p.items;
            if (!p.hideWhen.empty())    e["hideWhen"]    = p.hideWhen;
            if (!p.disableWhen.empty()) e["disableWhen"] = p.disableWhen;
            pa.push_back(std::move(e));
        }
        j["parms"] = std::move(pa);
    }
}

void Graph::load(const nlohmann::json& j) {
    nodes.clear();
    parms.clear();
    if (const auto pa = j.find("parms"); pa != j.end() && pa->is_array()) {
        for (const nlohmann::json& e : *pa) {
            if (!e.is_object()) continue;
            Parm p;
            p.name = e.value("name", std::string());
            const int t = e.value("type", 0);
            // A kind this build does not know yet is a label: its name and
            // place survive, and nothing reads a value from it.
            p.type = (t >= 0 && t < static_cast<int>(parmTypeLabels().size())) ? static_cast<ParmType>(t)
                                                                                : ParmType::Label;
            p.label       = e.value("label", std::string());
            p.folder      = e.value("folder", std::string());
            p.tip         = e.value("tip", std::string());
            p.min         = e.value("min", 0.0f);
            p.max         = e.value("max", 0.0f);
            p.step        = e.value("step", 0.1f);
            p.text        = e.value("text", std::string());
            p.hideWhen    = e.value("hideWhen", std::string());
            p.disableWhen = e.value("disableWhen", std::string());
            if (const auto v = e.find("value"); v != e.end() && v->is_array())
                for (std::size_t k = 0; k < 3 && k < v->size(); ++k)
                    if ((*v)[k].is_number()) p.value[static_cast<int>(k)] = (*v)[k].get<float>();
            if (const auto it = e.find("items"); it != e.end() && it->is_array())
                for (const nlohmann::json& s : *it)
                    if (s.is_string()) p.items.push_back(s.get<std::string>());
            // A name an expression cannot say, or one taken already, would
            // be a parameter nobody can reach: it gets one that works.
            if (p.name.empty() || parm(p.name)) p.name = uniqueParmName(p.name.empty() ? p.label : p.name);
            parms.push_back(std::move(p));
        }
    }
    output = j.value("output", -1);
    nextId = j.value("nextId", 1);
    const auto it = j.find("nodes");
    if (it == j.end() || !it->is_array()) return;
    for (const nlohmann::json& e : *it) {
        // The Roof once kept its shape under "kind" too, and writeProps ran
        // after the type was written: such a file holds the roof's shape (a
        // number) where the type belongs. Only the roof ever did that, so a
        // number here IS a roof, and the number is its shape. Read through
        // value() it threw, and that took the whole scene load down with it.
        nlohmann::json legacy;
        const nlohmann::json* src = &e;
        std::string kind;
        if (const auto k = e.find("kind"); k != e.end() && k->is_string()) {
            kind = k->get<std::string>();
        } else if (k != e.end() && k->is_number_integer()) {
            kind = "roof";
            legacy = e;
            legacy["shape"] = *k;
            src = &legacy;
        }
        std::unique_ptr<Node> n = make(kind);
        if (!n) {
            // A kind this build does not know: said, and left out. Whatever it
            // fed now reads an empty input, which the editor shows.
            std::fprintf(stderr, "[Fitzel] unknown procedural node '%s' dropped\n", kind.c_str());
            continue;
        }
        n->id     = e.value("id", 0);
        n->name   = e.value("name", std::string());
        n->bypass = e.value("bypass", false);
        if (const auto p = e.find("pos"); p != e.end() && p->is_array() && p->size() == 2) {
            n->pos    = glm::vec2((*p)[0].get<float>(), (*p)[1].get<float>());
            n->placed = true;
        }
        if (const auto in = e.find("inputs"); in != e.end() && in->is_array())
            for (const nlohmann::json& v : *in) n->inputs.push_back(v.is_number_integer() ? v.get<int>() : -1);
        if (!n->variadic()) n->inputs.resize(static_cast<std::size_t>(n->inputSlots()), -1);
        if (const auto ex = e.find("exprs"); ex != e.end() && ex->is_object())
            for (auto it = ex->begin(); it != ex->end(); ++it)
                if (it.value().is_string() && !it.value().get<std::string>().empty())
                    n->exprs[it.key()] = it.value().get<std::string>();
        readProps(*src, n->props(), n.get());
        nextId = std::max(nextId, n->id + 1);
        nodes.push_back(std::move(n));
    }
}

PrefabMeshFn& prefabMesh() {
    static PrefabMeshFn fn;
    return fn;
}

ProjectDirFn& projectDir() {
    static ProjectDirFn fn;
    return fn;
}

std::string resolveFile(const std::string& file) {
    const std::filesystem::path p(file);
    if (file.empty() || p.is_absolute() || !projectDir()) return file;
    const std::string dir = projectDir()();
    return dir.empty() ? file : (std::filesystem::path(dir) / p).generic_string();
}

std::string relativeFile(const std::string& path) {
    namespace fs = std::filesystem;
    const std::string dir = projectDir() ? projectDir()() : std::string();
    if (dir.empty() || path.empty()) return fs::path(path).generic_string();
    const fs::path rel = fs::path(path).lexically_normal().lexically_relative(fs::path(dir).lexically_normal());
    const std::string r = rel.generic_string();
    if (r.empty() || r == "." || r.rfind("..", 0) == 0) return fs::path(path).generic_string();
    return r;
}

void mergeIntoOutput(Graph& g, int id) {
    if (!g.find(id) || g.output == id) return;
    if (g.output < 0 || !g.find(g.output)) { g.output = id; return; }
    Node* out = g.find(g.output);
    if (out->variadic()) {
        g.connect(out->id, static_cast<int>(out->inputs.size()), id);
        return;
    }
    std::unique_ptr<Node> merge = make("merge");
    if (!merge) return;
    const int was = g.output;
    const int m = g.add(std::move(merge)).id;
    g.connect(m, 0, was);
    g.connect(m, 1, id);
    g.output = m;
}

std::vector<Carried> carried(const Graph& g, int id) {
    std::vector<Carried> out;
    std::unordered_set<int> seen;
    // Depth first along the slots in order, so a node is listed with the
    // route of the first wire that carries it there.
    std::function<void(int, const glm::mat4&)> walk = [&](int cur, const glm::mat4& xf) {
        const Node* n = g.find(cur);
        if (!n || !seen.insert(cur).second) return;
        out.push_back({cur, xf});
        const std::size_t wired = n->inputs.size();
        const std::size_t slots = n->bypass    ? std::min<std::size_t>(1, wired)
                                : n->variadic() ? wired
                                                : std::min(wired, static_cast<std::size_t>(n->inputSlots()));
        const std::unique_ptr<Node> r = n->bypass ? nullptr : resolved(g, *n);
        const Node& asCooked = r ? *r : *n;
        for (std::size_t s = 0; s < slots; ++s) {
            if (n->inputs[s] < 0) continue;
            glm::mat4 m(1.0f);
            if (!n->bypass && !asCooked.carries(static_cast<int>(s), m)) continue;
            walk(n->inputs[s], xf * m);
        }
    };
    walk(id, glm::mat4(1.0f));
    return out;
}

std::size_t hashOf(const Graph& g) {
    nlohmann::json j;
    g.save(j);
    for (nlohmann::json& n : j["nodes"]) n.erase("pos");
    return std::hash<std::string>{}(j.dump());
}

// --- Geometry ---------------------------------------------------------------------

fitzel::AssetId bakeSlot(const std::string& key) {
    // FNV-1a over the name, twice with different salts: 128 bits nobody's
    // real material is going to have.
    auto fnv = [&](std::uint64_t h) {
        for (unsigned char c : key) { h ^= c; h *= 0x100000001B3ull; }
        return h;
    };
    fitzel::AssetId id;
    id.hi = fnv(0xCBF29CE484222325ull ^ 0x70726F6362616B65ull) | 1ull;   // "procbake"
    id.lo = fnv(0x84222325CBF29CE4ull);
    return id;
}

void Geo::syncSel() {
    if (!hasSel) return;
    meshSel.resize(mesh.verts.size(), 0);
    for (Curve& c : curves) c.sel.resize(c.pts.size(), 0);
}

std::size_t Geo::pointCount() const {
    std::size_t n = mesh.verts.size();
    for (const Curve& c : curves) n += c.pts.size();
    return n;
}

std::size_t Geo::selectedCount() const {
    if (!hasSel) return 0;
    std::size_t n = 0;
    for (std::size_t i = 0; i < mesh.verts.size() && i < meshSel.size(); ++i) n += meshSel[i] ? 1 : 0;
    for (const Curve& c : curves)
        for (std::size_t i = 0; i < c.pts.size() && i < c.sel.size(); ++i) n += c.sel[i] ? 1 : 0;
    return n;
}

std::vector<glm::vec3> cornerNormals(const EditMesh& m) {
    std::vector<glm::vec3> nrm(m.verts.size(), glm::vec3(0.0f));
    // Newell's normal is as long as twice the face's area: summing it weights
    // a big face over a sliver without a second pass.
    for (int f = 0; f < static_cast<int>(m.faces.size()); ++f) {
        if (!m.validFace(f)) continue;
        const glm::vec3 n = m.faceNormal(f) * std::max(m.faceArea(f), 1e-6f);
        for (int v : m.faces[static_cast<std::size_t>(f)])
            if (v >= 0 && v < static_cast<int>(nrm.size())) nrm[static_cast<std::size_t>(v)] += n;
    }
    for (glm::vec3& n : nrm)
        n = glm::dot(n, n) > 1e-12f ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f);
    return nrm;
}

std::vector<glm::vec3> parsePoints(const std::string& s) {
    std::vector<glm::vec3> out;
    std::size_t at = 0;
    while (at <= s.size()) {
        const std::size_t end = std::min(s.find(';', at), s.size());
        const std::string one = s.substr(at, end - at);
        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (std::sscanf(one.c_str(), "%f %f %f", &x, &y, &z) == 3) out.emplace_back(x, y, z);
        at = end + 1;
    }
    return out;
}

std::string formatPoints(const std::vector<glm::vec3>& pts) {
    std::string s;
    char buf[96];
    for (const glm::vec3& p : pts) {
        std::snprintf(buf, sizeof buf, "%s%g %g %g", s.empty() ? "" : "; ", p.x, p.y, p.z);
        s += buf;
    }
    return s;
}

// --- Cooking ------------------------------------------------------------------

namespace {

// Painted textures go along with the faces that wear them, whatever the step
// did: one that made its result afresh (a copy onto points, a merge) has not
// carried them over, and one after which no face wears a bake any more --
// deleted, dressed over -- has no use for it. A node's own bake comes first,
// so it wins over an older one of the same slot coming in.
void carryBakes(const std::vector<const Geo*>& in, Geo& out) {
    std::vector<Bake> all = std::move(out.bakes);
    for (const Geo* g : in)
        if (g) all.insert(all.end(), g->bakes.begin(), g->bakes.end());
    out.bakes.clear();
    if (all.empty()) return;
    const std::unordered_set<fitzel::AssetId> worn(out.mesh.faceMat.begin(), out.mesh.faceMat.end());
    for (Bake& b : all) {
        if (!worn.count(b.slot)) continue;
        if (std::any_of(out.bakes.begin(), out.bakes.end(), [&](const Bake& o) { return o.slot == b.slot; })) continue;
        out.bakes.push_back(std::move(b));
    }
}

// One cook of one graph: every node made at most once, whatever number of
// nodes downstream want it -- a spoke copied four times and merged twice is
// still one tube.
struct Cooker {
    const Graph& g;
    CookInfo*    info;
    // Node ids -> what they made. An unordered_map keeps references to its
    // values valid while it grows, which is what lets get() hand out one while
    // cooking the next.
    std::unordered_map<int, Geo> done;
    std::unordered_set<int>      busy;

    const Geo& empty() {
        static const Geo none;
        return none;
    }

    void fail(int id, const std::string& why) {
        if (info && !why.empty()) info->errors[id] = why;
    }

    const Geo& get(int id) {
        if (auto it = done.find(id); it != done.end()) return it->second;
        const Node* n = g.find(id);
        if (!n) return empty();
        if (!busy.insert(id).second) {
            // Only a hand-edited file gets here: connect() refuses loops.
            fail(id, "Part of a loop");
            return empty();
        }
        const std::size_t slots = n->variadic() ? n->inputs.size()
                                                : static_cast<std::size_t>(n->inputSlots());
        std::vector<const Geo*> in(slots, nullptr);
        for (std::size_t s = 0; s < slots && s < n->inputs.size(); ++s)
            if (n->inputs[s] >= 0 && g.find(n->inputs[s])) in[s] = &get(n->inputs[s]);

        Geo out;
        if (n->bypass) {
            if (!in.empty() && in[0]) out = *in[0];
        } else {
            // Expressions first: the node cooks with the numbers they give.
            // One that fails is said, and the node goes on with the value its
            // field had -- a typo greys out nothing downstream.
            std::string exprErr;
            const std::unique_ptr<Node> r = resolved(g, *n, &exprErr);
            const std::string cookErr = (r ? *r : *n).cook(in, out);
            fail(id, !cookErr.empty() ? cookErr : exprErr);
        }
        // Whatever a node did to the point counts, the selection stays one
        // entry per point: new points come in unselected.
        out.syncSel();
        carryBakes(in, out);
        if (info) {
            info->faces[id]   = out.mesh.faces.size();
            info->corners[id] = out.pointCount();
            // Loose points are points, not curves: a Mesh to points node reads "pt".
            info->curves[id]  = static_cast<std::size_t>(std::count_if(
                out.curves.begin(), out.curves.end(), [](const Curve& c) { return !c.loose; }));
            if (out.hasSel) info->selected[id] = out.selectedCount();
            else            info->selected.erase(id);
            info->prefabs[id] = out.instances.size();
        }
        busy.erase(id);
        return done.emplace(id, std::move(out)).first->second;
    }
};

} // namespace

Geo cookGeo(const Graph& g, int id, CookInfo* info) {
    const auto t0 = std::chrono::steady_clock::now();
    Cooker c{g, info, {}, {}};
    Geo out = c.get(id);
    if (info)
        info->ms = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - t0).count();
    return out;
}

EditMesh cook(const Graph& g, int id, CookInfo* info) {
    return facesOf(cookGeo(g, id, info));
}

namespace {

double cross2(const glm::dvec2& a, const glm::dvec2& b) { return a.x * b.y - a.y * b.x; }

// Face `f` of `m` as triangles, when the renderer could not fan it from its
// first corner: one that turns back on itself somewhere, like the floor of an
// L-shaped house. Empty when it is convex and can stay as it is. Ears are
// clipped one at a time; a corner that only lies on a straight edge makes no
// triangle of its own (the faces beside still meet it).
std::vector<std::vector<int>> cutConcave(const EditMesh& m, const std::vector<int>& f) {
    const std::size_t n = f.size();
    if (n < 4) return {};
    glm::vec3 nrm(0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec3& a = m.verts[static_cast<std::size_t>(f[i])];
        const glm::vec3& b = m.verts[static_cast<std::size_t>(f[(i + 1) % n])];
        nrm += glm::vec3((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y));
    }
    if (glm::dot(nrm, nrm) < 1e-20f) return {};
    nrm = glm::normalize(nrm);
    const glm::dvec3 u = glm::normalize(std::fabs(nrm.x) < 0.9f ? glm::cross(glm::dvec3(nrm), glm::dvec3(1, 0, 0))
                                                                : glm::cross(glm::dvec3(nrm), glm::dvec3(0, 1, 0)));
    const glm::dvec3 v = glm::cross(glm::dvec3(nrm), u);
    // In doubles, from the first corner: a window's corners lie on its edges
    // to the last bit, and float noise would read a straight edge as a notch.
    const glm::dvec3 o(m.verts[static_cast<std::size_t>(f[0])]);
    std::vector<glm::dvec2> p(n);
    for (std::size_t i = 0; i < n; ++i) {
        const glm::dvec3 q = glm::dvec3(m.verts[static_cast<std::size_t>(f[i])]) - o;
        p[i] = glm::dvec2(glm::dot(q, u), glm::dot(q, v));
    }
    // How far corner b stands off the line from a to c (negative: a notch),
    // against what counts as straight: a hundredth of a millimetre on a
    // window, a little more on a big face.
    glm::dvec2 lo = p[0], hi = p[0];
    for (const glm::dvec2& q : p) { lo = glm::min(lo, q); hi = glm::max(hi, q); }
    const double straight = 1e-5 + 1e-6 * glm::length(hi - lo);
    auto turn = [&](std::size_t a, std::size_t b, std::size_t c) {
        const double ac = glm::length(p[c] - p[a]);
        const double off = ac > 1e-12 ? cross2(p[b] - p[a], p[c] - p[b]) / ac : 0.0;
        return std::pair<double, double>(off, straight);
    };
    bool reflex = false;
    for (std::size_t i = 0; i < n && !reflex; ++i) {
        const auto [cr, eps] = turn((i + n - 1) % n, i, (i + 1) % n);
        reflex = cr < -eps;
    }
    if (!reflex) return {};

    std::vector<std::size_t> left(n);
    for (std::size_t i = 0; i < n; ++i) left[i] = i;
    std::vector<std::vector<int>> tris;
    auto inside = [&](const glm::dvec2& q, std::size_t a, std::size_t b, std::size_t c) {
        const double d1 = cross2(p[b] - p[a], q - p[a]);
        const double d2 = cross2(p[c] - p[b], q - p[b]);
        const double d3 = cross2(p[a] - p[c], q - p[c]);
        return d1 >= -1e-12 && d2 >= -1e-12 && d3 >= -1e-12;
    };
    for (int guard = 0; left.size() > 3 && guard < 100000; ++guard) {
        const std::size_t k = left.size();
        bool cut = false;
        for (std::size_t i = 0; i < k && !cut; ++i) {
            const std::size_t a = left[(i + k - 1) % k], b = left[i], c = left[(i + 1) % k];
            const auto [cr, eps] = turn(a, b, c);
            if (cr <= eps) continue;
            bool empty = true;
            for (std::size_t j : left) {
                if (j == a || j == b || j == c) continue;
                const glm::dvec2& q = p[j];
                if (glm::length(q - p[a]) < 1e-6 || glm::length(q - p[b]) < 1e-6 || glm::length(q - p[c]) < 1e-6)
                    continue;
                if (inside(q, a, b, c)) { empty = false; break; }
            }
            if (!empty) continue;
            tris.push_back({f[a], f[b], f[c]});
            left.erase(left.begin() + static_cast<std::ptrdiff_t>(i));
            cut = true;
        }
        if (cut) continue;
        // No ear: what is left has a corner on a straight edge (or crosses
        // itself). Leave the straight one out; nothing is lost with it.
        for (std::size_t i = 0; i < k && !cut; ++i) {
            const auto [cr, eps] = turn(left[(i + k - 1) % k], left[i], left[(i + 1) % k]);
            if (std::fabs(cr) <= eps) {
                left.erase(left.begin() + static_cast<std::ptrdiff_t>(i));
                cut = true;
            }
        }
        if (!cut) break;
    }
    for (std::size_t i = 1; i + 1 < left.size(); ++i)
        if (turn(left[0], left[i], left[i + 1]).first > 0.0)
            tris.push_back({f[left[0]], f[left[i]], f[left[i + 1]]});
    return tris;
}

} // namespace

EditMesh facesOf(const Geo& geo) {
    EditMesh out = geo.mesh;
    // A corner no face uses -- left behind by a deleted face, or a point that
    // was only ever a point -- is nothing the object can show.
    {
        std::vector<char> used(out.verts.size(), 0);
        for (const auto& f : out.faces)
            for (int v : f)
                if (v >= 0 && v < static_cast<int>(used.size())) used[static_cast<std::size_t>(v)] = 1;
        if (std::find(used.begin(), used.end(), 0) != used.end()) {
            std::vector<int> remap(out.verts.size(), -1);
            EditMesh m;
            m.faces    = out.faces;
            m.faceMat  = out.faceMat;
            m.faceUV   = out.faceUV;
            for (std::size_t i = 0; i < out.verts.size(); ++i) {
                if (!used[i]) continue;
                remap[i] = static_cast<int>(m.verts.size());
                m.verts.push_back(out.verts[i]);
                if (!out.paint.empty()) m.paint.push_back(out.paintAt(static_cast<int>(i)));
            }
            for (auto& f : m.faces)
                for (int& v : f) v = remap[static_cast<std::size_t>(v)];
            out = std::move(m);
        }
    }
    // The renderer fans every face from its first corner; a face that turns
    // back on itself would fan across its own notch, so it goes in as
    // triangles (each wearing what the face wore).
    {
        constexpr std::size_t kMaxCorners = 64;   // what MeshComponent::load accepts
        std::vector<std::vector<int>> faces;
        std::vector<fitzel::AssetId> mats;
        std::vector<EditMesh::FaceUV> uvs;
        bool cut = false;
        for (int f = 0; f < static_cast<int>(out.faces.size()); ++f) {
            const std::vector<int>& loop = out.faces[static_cast<std::size_t>(f)];
            std::vector<std::vector<int>> tris = cutConcave(out, loop);
            if (!tris.empty()) {
                cut = true;
            } else if (loop.size() > kMaxCorners) {
                // A scene file keeps faces of up to 64 corners (more reads as
                // a broken file), and a roof whose eaves a facade cut has more:
                // a fan of convex pieces from the first corner.
                for (std::size_t k = 1; k + 1 < loop.size();) {
                    const std::size_t end = std::min(k + kMaxCorners - 2, loop.size() - 1);
                    std::vector<int> piece{loop[0]};
                    piece.insert(piece.end(), loop.begin() + static_cast<std::ptrdiff_t>(k),
                                 loop.begin() + static_cast<std::ptrdiff_t>(end) + 1);
                    tris.push_back(std::move(piece));
                    k = end;
                }
                cut = true;
            } else {
                tris.push_back(loop);
            }
            for (std::vector<int>& t : tris) {
                faces.push_back(std::move(t));
                mats.push_back(out.faceMaterial(f));
                uvs.push_back(out.faceUv(f));
            }
        }
        if (cut) {
            const bool hadMats = !out.faceMat.empty(), hadUvs = !out.faceUV.empty();
            out.faces = std::move(faces);
            if (hadMats) out.faceMat = std::move(mats);
            if (hadUvs)  out.faceUV  = std::move(uvs);
        }
    }
    // Arrays nobody filled stay empty: a generated mesh with a zero weight on
    // every corner would be saved -- and drawn -- as a painted one.
    if (!out.painted()) out.paint.clear();
    if (!out.dressed()) out.faceMat.clear();
    if (!out.unwrapped()) out.faceUV.clear();
    return out;
}

// --- Picking faces ------------------------------------------------------------

const std::vector<std::string>& faceSetLabels() {
    static const std::vector<std::string> labels = {
        "All faces", "Facing up (+Y)", "Facing down (-Y)", "Sides (level normal)",
        "Facing +X", "Facing -X", "Facing +Z", "Facing -Z",
        "Outside (away from Y axis)", "Inside (toward Y axis)",
        "Between selected points",
    };
    return labels;
}

namespace {

bool inSet(const Geo& g, int f, FaceSet set) {
    const EditMesh& m = g.mesh;
    if (set == FaceSet::All) return true;
    if (set == FaceSet::SelectedPoints) {
        for (int v : m.faces[static_cast<std::size_t>(f)])
            if (!g.meshPicked(v)) return false;
        return true;
    }
    const glm::vec3 n = m.faceNormal(f);
    // About 45 degrees either way: a face "facing up" on a gently domed cap
    // still counts, a wall does not.
    constexpr float kFacing = 0.7f;
    switch (set) {
        case FaceSet::Up:    return n.y >  kFacing;
        case FaceSet::Down:  return n.y < -kFacing;
        case FaceSet::Sides: return std::fabs(n.y) < 0.3f;
        case FaceSet::PosX:  return n.x >  kFacing;
        case FaceSet::NegX:  return n.x < -kFacing;
        case FaceSet::PosZ:  return n.z >  kFacing;
        case FaceSet::NegZ:  return n.z < -kFacing;
        case FaceSet::AwayFromAxis:
        case FaceSet::TowardAxis: {
            const glm::vec3 c = m.faceCenter(f);
            const glm::vec3 r(c.x, 0.0f, c.z);
            if (glm::dot(r, r) < 1e-8f) return false;
            const float d = glm::dot(glm::vec3(n.x, 0.0f, n.z), glm::normalize(r));
            return set == FaceSet::AwayFromAxis ? d > 0.5f : d < -0.5f;
        }
        default: return true;
    }
}

} // namespace

float random01(int index, int seed) {
    std::uint32_t h = static_cast<std::uint32_t>(index) * 0x9E3779B1u ^
                      (static_cast<std::uint32_t>(seed) + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 16; h *= 0x7FEB352Du;
    h ^= h >> 15; h *= 0x846CA68Bu;
    h ^= h >> 16;
    return static_cast<float>(h >> 8) / 16777216.0f;
}

std::vector<int> pickFaces(const Geo& g, FaceSet set, float share, int seed) {
    std::vector<int> out;
    const float keep = std::clamp(share, 0.0f, 1.0f);
    for (int f = 0; f < static_cast<int>(g.mesh.faces.size()); ++f) {
        if (g.mesh.faces[static_cast<std::size_t>(f)].size() < 3) continue;
        if (!inSet(g, f, set)) continue;
        if (keep < 1.0f && random01(f, seed) >= keep) continue;
        out.push_back(f);
    }
    return out;
}
} // namespace proc

// --- The component --------------------------------------------------------------

void ProcGraphComponent::save(nlohmann::json& j) const {
    graph.save(j);
    j["pivot"] = nlohmann::json::array({pivot.x, pivot.y, pivot.z});
    if (!baked.empty()) {
        // The hash as hex: 64 bits survive every JSON reader that way.
        nlohmann::json b = nlohmann::json::object();
        for (const auto& [key, rec] : baked) {
            char hex[17];
            std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(rec.hash));
            b[key] = {{"material", rec.material.toString()}, {"hash", hex}};
        }
        j["baked"] = std::move(b);
    }
}

void ProcGraphComponent::load(const nlohmann::json& j) {
    graph.load(j);
    pivot = glm::vec3(0.0f);
    if (const auto p = j.find("pivot"); p != j.end() && p->is_array() && p->size() == 3)
        pivot = glm::vec3((*p)[0].get<float>(), (*p)[1].get<float>(), (*p)[2].get<float>());
    baked.clear();
    if (const auto b = j.find("baked"); b != j.end() && b->is_object())
        for (auto it = b->begin(); it != b->end(); ++it) {
            if (!it.value().is_object()) continue;
            Baked rec;
            rec.material = fitzel::AssetId::fromString(it.value().value("material", std::string()));
            rec.hash     = std::strtoull(it.value().value("hash", std::string("0")).c_str(), nullptr, 16);
            if (rec.material.valid()) baked[it.key()] = rec;
        }
}

void ProcMadeComponent::save(nlohmann::json& j) const { j["sig"] = sig; }
void ProcMadeComponent::load(const nlohmann::json& j) { sig = j.value("sig", std::string()); }

namespace {
// Not in the Add Component menu: a graph on its own does nothing, and the
// Procedural window is where one is made -- together with the mesh it cooks.
// The tag on placed prefabs is the graph's to set, too.
struct RegisterProcGraph {
    RegisterProcGraph() {
        components::registerType({"procgraph", "Procedural",
            [] { return std::unique_ptr<ComponentBase>(std::make_unique<ProcGraphComponent>()); },
            false});
        components::registerType({"procmade", "Placed by a graph",
            [] { return std::unique_ptr<ComponentBase>(std::make_unique<ProcMadeComponent>()); },
            false});
    }
} g_registerProcGraph;
} // namespace