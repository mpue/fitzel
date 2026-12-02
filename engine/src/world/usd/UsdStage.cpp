// Composition (UsdLayer.hpp): layers stacked, arcs followed, one prim tree.
//
// Every prim of the stage is composed from a list of "nodes" -- places in some
// layer stack where opinions about it are authored -- strongest first. A child
// starts from its parent's nodes (each node's own child path, where any layer
// says something there) and adds the arcs its own specs author: inherits,
// variants, references, payloads, specializes, in that order of strength, each
// right behind the node that named it. That is USD's LIVRPS without its finer
// points (an inherit that also reaches into the root stack, relocates, time
// offsets), which the files people export do not lean on.
//
// Paths authored inside a referenced asset ("</Asset/Looks/Paint>") are mapped
// through the arc that brought them in, so a mesh's material binding points at
// the material where the stage put it.
#include <fitzel/world/UsdLayer.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <unordered_set>

namespace fitzel::usd {

const Value& Property::at(double t) const {
    if (samples.more && !samples.more->samples.empty()) {
        const auto& s = samples.more->samples;
        std::size_t best = 0;
        for (std::size_t i = 0; i < s.size(); ++i)
            if (s[i].first <= t) best = i;
        return s[best].second;
    }
    return value;
}

const Property* Prim::prop(const std::string& n) const {
    const auto it = propIndex.find(n);
    return it == propIndex.end() ? nullptr : &properties[static_cast<std::size_t>(it->second)];
}

const Prim* Stage::find(const std::string& path) const {
    const auto it = byPath.find(path);
    return it == byPath.end() ? nullptr : &prims[static_cast<std::size_t>(it->second)];
}

namespace {

struct LayerStack {
    std::vector<const Layer*> layers;   // strongest first
};

struct Node {
    const LayerStack* stack = nullptr;
    std::string       path;      // in the stack (variant selections and all)
    std::string       srcRoot;   // the arc's target, as the stack names it
    std::string       dstRoot;   // where that lands in the stage
    int               depth = 0;
};

// A list edit together with the layer that authored it (asset paths in it are
// relative to that layer).
template <class T>
struct Anchored {
    T           item;
    std::string anchor;
    bool operator==(const Anchored& o) const { return item == o.item; }
};

constexpr int         kMaxArcDepth = 48;
constexpr std::size_t kMaxPrims    = 4'000'000;

class Composer {
public:
    Composer(Stage& st) : st_(st) {}

    const Layer* layer(const std::string& idIn) {
        std::string id = idIn;
        const std::string ext = lowerExt(id);
        if (ext == ".usdz") id = st_.resolver.packageRoot(id);
        if (id.empty()) return nullptr;
        if (auto it = layers_.find(id); it != layers_.end()) return it->second.get();
        auto L = std::make_unique<Layer>();
        L->id = id;
        std::string err;
        const std::vector<std::uint8_t> bytes = st_.resolver.read(id);
        if (!readLayer(bytes, *L, err)) {
            warn("cannot read " + id + ": " + err);
            layers_[id] = nullptr;
            return nullptr;
        }
        return (layers_[id] = std::move(L)).get();
    }

    void adopt(std::unique_ptr<Layer> L) { layers_[L->id] = std::move(L); }

    const LayerStack* stack(const std::string& id) {
        if (auto it = stacks_.find(id); it != stacks_.end()) return it->second.get();
        auto S = std::make_unique<LayerStack>();
        LayerStack* raw = S.get();
        stacks_[id] = std::move(S);
        std::unordered_set<const Layer*> seen;
        gather(id, *raw, seen, 0);
        return raw;
    }

    // The prims below `parent`, composed from its nodes.
    void children(int parent, const std::vector<Node>& nodes) {
        std::vector<std::string> names;
        std::unordered_set<std::string> seen;
        for (const Node& n : nodes)
            for (const Layer* L : n.stack->layers)
                if (const Spec* s = L->spec(n.path))
                    if (const Value* c = s->get("primChildren"))
                        for (const std::string& name : c->str)
                            if (seen.insert(name).second) names.push_back(name);
        const std::string parentPath = st_.prims[static_cast<std::size_t>(parent)].path;
        for (const std::string& name : names) {
            if (st_.prims.size() >= kMaxPrims) {
                warn("more prims than this reader takes; the rest left out");
                return;
            }
            std::vector<Node> kids;
            for (const Node& n : nodes) {
                const std::string cp = childPath(n.path, name);
                for (const Layer* L : n.stack->layers)
                    if (L->spec(cp)) {
                        kids.push_back({n.stack, cp, n.srcRoot, n.dstRoot, n.depth});
                        break;
                    }
            }
            if (kids.empty()) continue;
            const std::string path = childPath(parentPath, name);
            expand(kids, path);
            const int ix = make(parent, name, path, kids);
            if (st_.prims[static_cast<std::size_t>(ix)].active) children(ix, kids);
        }
    }

    std::vector<Node> rootNodes(const LayerStack* s) { return {Node{s, "/", "/", "/", 0}}; }

private:
    static std::string lowerExt(const std::string& id) {
        if (!id.empty() && id.back() == ']') return {};
        std::string e = std::filesystem::path(id).extension().string();
        for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return e;
    }

    void warn(const std::string& w) {
        if (st_.warnings.size() < 64) st_.warnings.push_back(w);
    }

    void gather(const std::string& id, LayerStack& out, std::unordered_set<const Layer*>& seen, int depth) {
        const Layer* L = layer(id);
        if (!L || depth > 32 || !seen.insert(L).second) return;
        out.layers.push_back(L);
        const Spec* root = L->spec("/");
        const Value* subs = root ? root->get("subLayers") : nullptr;
        if (!subs) return;
        for (const std::string& s : subs->str) gather(st_.resolver.resolve(L->id, s), out, seen, depth + 1);
    }

    // A list op field composed across a node's layers, weakest first.
    template <class T, class Pick>
    std::vector<Anchored<T>> composed(const Node& n, const char* field, Pick pick) {
        std::vector<Anchored<T>> items;
        for (auto it = n.stack->layers.rbegin(); it != n.stack->layers.rend(); ++it) {
            const Spec* s = (*it)->spec(n.path);
            const Value* v = s ? s->get(field) : nullptr;
            if (!v || !v->more) continue;
            const ListOp<T>& op = pick(*v->more);
            ListOp<Anchored<T>> a;
            a.isExplicit = op.isExplicit;
            const auto wrap = [&](const std::vector<T>& src, std::vector<Anchored<T>>& dst) {
                for (const T& x : src) dst.push_back({x, (*it)->id});
            };
            wrap(op.explicitItems, a.explicitItems);
            wrap(op.added, a.added);
            wrap(op.prepended, a.prepended);
            wrap(op.appended, a.appended);
            wrap(op.deleted, a.deleted);
            items = a.apply(std::move(items));
        }
        return items;
    }

    std::vector<std::string> tokenList(const Node& n, const char* field) {
        std::vector<std::string> out;
        for (auto& a : composed<std::string>(n, field, [](const Value::More& m) -> const ListOp<std::string>& { return m.op; }))
            out.push_back(a.item);
        return out;
    }

    std::string selection(const std::vector<Node>& nodes, const std::string& set) {
        for (const Node& n : nodes)
            for (const Layer* L : n.stack->layers)
                if (const Spec* s = L->spec(n.path))
                    if (const Value* v = s->get("variantSelection"); v && v->more)
                        for (const auto& [k, choice] : v->more->dict)
                            if (k == set) return choice.text();
        return {};
    }

    std::string defaultPrimOf(const LayerStack* s) {
        if (s->layers.empty()) return {};
        const Spec* root = s->layers[0]->spec("/");
        if (root)
            if (const Value* d = root->get("defaultPrim"); d && !d->text().empty()) {
                const std::string& p = d->text();
                return p[0] == '/' ? p : "/" + p;
            }
        // No defaultPrim: USD refuses; the first root prim is what was meant.
        if (root)
            if (const Value* c = root->get("primChildren"); c && !c->str.empty()) return "/" + c->str[0];
        return {};
    }

    // Follow the arcs the nodes author, adding the nodes they bring in.
    void expand(std::vector<Node>& nodes, const std::string& stagePath) {
        std::unordered_set<std::string> have;
        const auto key = [](const Node& n) { return std::to_string(reinterpret_cast<std::uintptr_t>(n.stack)) + n.path; };
        for (const Node& n : nodes) have.insert(key(n));
        std::vector<Node> weakest;   // specializes: weaker than everything else
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const Node n = nodes[i];
            if (n.depth > kMaxArcDepth) continue;
            std::vector<Node> add;
            const auto push = [&](std::vector<Node>& into, Node m) {
                if (!m.stack || m.path.empty() || !have.insert(key(m)).second) return;
                into.push_back(std::move(m));
            };
            const auto pathsOf = [&](const char* field) {
                return composed<std::string>(n, field, [](const Value::More& m) -> const ListOp<std::string>& { return m.op; });
            };
            for (const auto& a : pathsOf("inheritPaths"))
                push(add, {n.stack, a.item, stripVariants(a.item), stagePath, n.depth + 1});

            std::vector<std::string> sets = tokenList(n, "variantSetNames");
            for (const Layer* L : n.stack->layers)
                if (const Spec* s = L->spec(n.path))
                    if (const Value* c = s->get("variantSetChildren"))
                        for (const std::string& set : c->str)
                            if (std::find(sets.begin(), sets.end(), set) == sets.end()) sets.push_back(set);
            for (const std::string& set : sets) {
                const std::string sel = selection(nodes, set);
                if (sel.empty()) continue;
                const std::string vp = n.path + "{" + set + "=" + sel + "}";
                for (const Layer* L : n.stack->layers)
                    if (L->spec(vp)) {
                        push(add, {n.stack, vp, n.srcRoot, n.dstRoot, n.depth});
                        break;
                    }
            }

            for (const char* field : {"references", "payload"}) {
                const auto refs = composed<Reference>(n, field, [](const Value::More& m) -> const ListOp<Reference>& { return m.refs; });
                for (const auto& a : refs) {
                    const LayerStack* target = n.stack;
                    if (!a.item.asset.empty()) {
                        const std::string id = st_.resolver.resolve(a.anchor, a.item.asset);
                        target = stack(id);
                        if (target->layers.empty()) {
                            warn("missing " + std::string(field) + " " + a.item.asset + " at " + stagePath);
                            continue;
                        }
                    }
                    std::string prim = a.item.prim.empty() ? defaultPrimOf(target) : a.item.prim;
                    if (prim.empty()) {
                        warn("a reference at " + stagePath + " names no prim and its layer has none");
                        continue;
                    }
                    push(add, {target, prim, stripVariants(prim), stagePath, n.depth + 1});
                }
            }
            for (const auto& a : pathsOf("specializes"))
                push(weakest, {n.stack, a.item, stripVariants(a.item), stagePath, n.depth + 1});
            nodes.insert(nodes.begin() + static_cast<std::ptrdiff_t>(i) + 1, add.begin(), add.end());
        }
        nodes.insert(nodes.end(), weakest.begin(), weakest.end());
    }

    static std::string mapPath(const Node& n, const std::string& p) {
        if (n.srcRoot == "/" || n.srcRoot == n.dstRoot) return p;
        const std::string& s = n.srcRoot;
        if (p.compare(0, s.size(), s) == 0 &&
            (p.size() == s.size() || p[s.size()] == '/' || p[s.size()] == '.' || p[s.size()] == '{'))
            return n.dstRoot + p.substr(s.size());
        return p;
    }

    int make(int parent, const std::string& name, const std::string& path, const std::vector<Node>& nodes) {
        const int ix = static_cast<int>(st_.prims.size());
        st_.prims.emplace_back();
        st_.byPath[path] = ix;
        st_.prims[static_cast<std::size_t>(parent)].children.push_back(ix);
        Prim& p = st_.prims.back();
        p.name   = name;
        p.path   = path;
        p.parent = parent;

        bool haveActive = false, haveInst = false;
        std::vector<std::string> propNames;
        std::unordered_set<std::string> seenProps;
        for (const Node& n : nodes)
            for (const Layer* L : n.stack->layers) {
                const Spec* s = L->spec(n.path);
                if (!s) continue;
                if (const Value* v = s->get("typeName"); v && p.typeName.empty()) p.typeName = v->text();
                if (const Value* v = s->get("specifier"); v && p.specifier == "over") p.specifier = v->text();
                if (const Value* v = s->get("active"); v && !haveActive) { p.active = v->number() != 0; haveActive = true; }
                if (const Value* v = s->get("instanceable"); v && !haveInst) { p.instanceable = v->number() != 0; haveInst = true; }
                if (const Value* v = s->get("kind"); v && p.kind.empty()) p.kind = v->text();
                if (const Value* v = s->get("properties"))
                    for (const std::string& pn : v->str)
                        if (seenProps.insert(pn).second) propNames.push_back(pn);
            }
        if (p.specifier.empty()) p.specifier = "over";
        // apiSchemas: one list, edited weakest to strongest across every node.
        std::vector<std::string> api;
        for (auto it = nodes.rbegin(); it != nodes.rend(); ++it)
            for (const std::string& a : tokenList(*it, "apiSchemas"))
                if (std::find(api.begin(), api.end(), a) == api.end()) api.push_back(a);
        p.apiSchemas = std::move(api);

        for (const std::string& pn : propNames) {
            Property prop;
            prop.name = pn;
            bool haveValue = false, haveType = false, haveInterp = false, haveSize = false, haveVar = false;
            std::vector<std::string> targets;
            bool targetsSet = false;
            // Connections and targets: list ops, weakest opinion first.
            for (auto nit = nodes.rbegin(); nit != nodes.rend(); ++nit)
                for (auto lit = nit->stack->layers.rbegin(); lit != nit->stack->layers.rend(); ++lit) {
                    const Spec* s = (*lit)->spec(propertyPath(nit->path, pn));
                    if (!s) continue;
                    for (const char* field : {"connectionPaths", "targetPaths"}) {
                        const Value* v = s->get(field);
                        if (!v || !v->more) continue;
                        ListOp<std::string> op = v->more->op;
                        for (auto* list : {&op.explicitItems, &op.added, &op.prepended, &op.appended, &op.deleted})
                            for (std::string& t : *list) t = mapPath(*nit, t);
                        targets = op.apply(std::move(targets));
                        targetsSet = true;
                    }
                }
            for (const Node& n : nodes)
                for (const Layer* L : n.stack->layers) {
                    const Spec* s = L->spec(propertyPath(n.path, pn));
                    if (!s) continue;
                    if (s->type == SpecType::Relationship) prop.relationship = true;
                    if (const Value* v = s->get("typeName"); v && !haveType) { prop.typeName = v->text(); haveType = true; }
                    if (const Value* v = s->get("variability"); v && !haveVar) { prop.uniform = v->text() == "uniform"; haveVar = true; }
                    if (const Value* v = s->get("interpolation"); v && !haveInterp) { prop.interpolation = v->text(); haveInterp = true; }
                    if (const Value* v = s->get("elementSize"); v && !haveSize) { prop.elementSize = static_cast<int>(v->number(0, 1)); haveSize = true; }
                    if (const Value* v = s->get("colorSpace"); v && prop.colorSpace.empty()) prop.colorSpace = v->text();
                    if (haveValue) continue;
                    const Value* d  = s->get("default");
                    const Value* ts = s->get("timeSamples");
                    if (!d && !ts) continue;
                    haveValue = true;
                    if (d) prop.value = *d;
                    if (ts) prop.samples = *ts;
                    resolveAssets(prop.value, L->id);
                    if (prop.samples.more)
                        for (auto& [t, sv] : prop.samples.more->samples) resolveAssets(sv, L->id);
                }
            (void)targetsSet;
            prop.targets = std::move(targets);
            p.propIndex[pn] = static_cast<int>(p.properties.size());
            p.properties.push_back(std::move(prop));
        }
        return ix;
    }

    void resolveAssets(Value& v, const std::string& anchor) {
        if (v.kind != Value::Kind::String) return;
        if (v.type != "asset" && v.type != "asset[]") return;
        for (std::string& s : v.str) s = st_.resolver.resolve(anchor, s);
    }

    Stage& st_;
    std::unordered_map<std::string, std::unique_ptr<Layer>>      layers_;
    std::unordered_map<std::string, std::unique_ptr<LayerStack>> stacks_;
};

void stageMetadata(Stage& out, const Layer& root) {
    const Spec* s = root.spec("/");
    if (!s) return;
    if (const Value* v = s->get("upAxis"); v && !v->text().empty()) out.upAxis = v->text();
    if (const Value* v = s->get("metersPerUnit"); v && v->kind == Value::Kind::Number) {
        out.metersPerUnit  = v->number(0, 0.01);
        out.metersAuthored = true;
    }
    if (const Value* v = s->get("defaultPrim")) out.defaultPrim = v->text();
    if (const Value* v = s->get("startTimeCode")) out.startTime = v->number();
    if (const Value* v = s->get("framesPerSecond")) out.timeCodesPerSecond = v->number(0, 24.0);
    if (const Value* v = s->get("timeCodesPerSecond")) out.timeCodesPerSecond = v->number(0, 24.0);
}

void finish(Stage& out, Composer& c, const LayerStack* rootStack) {
    out.prims.clear();
    out.byPath.clear();
    out.prims.emplace_back();
    out.prims[0].name = "";
    out.prims[0].path = "/";
    out.prims[0].specifier = "def";
    out.byPath["/"] = 0;
    c.children(0, c.rootNodes(rootStack));
}

} // namespace

bool openStage(const std::string& path, Stage& out, std::string& err) {
    Composer c(out);
    std::string id = std::filesystem::path(path).lexically_normal().generic_string();
    out.rootId = id;
    const Layer* root = c.layer(id);
    if (!root) {
        err = out.warnings.empty() ? "cannot read " + path : out.warnings.back();
        return false;
    }
    stageMetadata(out, *root);
    finish(out, c, c.stack(id));
    return true;
}

bool composeStage(const Layer& root, Resolver resolver, Stage& out, std::string& err) {
    (void)err;
    out.resolver = std::move(resolver);
    out.rootId   = root.id;
    Composer c(out);
    c.adopt(std::make_unique<Layer>(root));
    stageMetadata(out, root);
    finish(out, c, c.stack(root.id));
    return true;
}

} // namespace fitzel::usd
