// What a POV-Ray scene asks its own objects while it is being read: where a ray
// meets one (trace()), whether a point is in one (inside()). A field of grass
// is planted on a hill that way, a chain hung from a hook.
//
// The object is written as Strahl and built, as the whole scene will be in the
// end, and the ray is put to that: the very shapes that are drawn answer.

#include <algorithm>
#include <cmath>

#include "PathTrace.hpp"
#include "PovInternal.hpp"
#include "Strahl.hpp"
#include "StrahlInternal.hpp"

namespace strahl::pov {

struct Query::Impl {
    std::shared_ptr<pathtrace::Scene> scene;
    std::unique_ptr<pathtrace::Picker> pick;
};

Query::Query(const std::shared_ptr<const PObj>& object, const Scene& from, const ImportOptions& options)
    : m(std::make_unique<Impl>()) {
    Scene sc;
    sc.files = from.files;
    sc.defaultTexture = from.defaultTexture;
    sc.assumedGamma = from.assumedGamma;
    sc.version = from.version;
    auto ref = std::make_shared<PObj>();
    ref->kind = "ref";
    ref->base = object;
    sc.items.push_back(ref);
    int a = 0, b = 0, c = 0;
    ImportOptions here = options;   // asked from memory: its files by their whole names
    here.outputDir.clear();
    here.dataName.clear();
    const std::string script = emit(sc, "object", here, a, b, c);
    strahl::Options o;
    o.libraryDirs = options.libraryDirs;
    Result r = build(script, o);
    if (!r.ok) { error = r.errors.empty() ? "it does not build" : r.errors[0].message; return; }
    m->scene = r.scene;
    m->pick = std::make_unique<pathtrace::Picker>(r.scene);
}

Query::~Query() = default;

bool Query::trace(const glm::dvec3& start, const glm::dvec3& dir, glm::dvec3& at, glm::dvec3& normal) const {
    if (!m->scene || glm::length(dir) < 1e-12) return false;
    // The script's world is POV-Ray's mirrored in z.
    const glm::vec3 o(start.x, start.y, -start.z), d = glm::normalize(glm::vec3(dir.x, dir.y, -dir.z));
    float t = 0.0f;
    glm::vec3 n(0.0f);
    if (!m->pick->closest(o, d, t, n)) {
        // A scene asks on its grid: straight down the edge two triangles share,
        // between which a ray can slip. A hair to one side there is one.
        const float hair = 1e-5f * (1.0f + glm::length(o));
        bool found = false;
        for (int i = 0; i < 4 && !found; ++i)
            found = m->pick->closest(o + hair * glm::vec3(i & 1 ? 1.0f : -0.9f, 0.1f, i & 2 ? 0.8f : -1.1f), d, t, n);
        if (!found) return false;
    }
    const glm::vec3 p = o + d * t;
    // A triangle has no outside: the side the ray comes from.
    if (glm::dot(n, d) > 0.0f) n = -n;
    at = glm::dvec3(p.x, p.y, -p.z);
    normal = glm::dvec3(n.x, n.y, -n.z);
    return true;
}

bool Query::inside(const glm::dvec3& p) const {
    if (!m->scene || !m->scene->shapes) return false;
    const glm::vec3 q(p.x, p.y, -p.z);
    for (int r : m->scene->shapes->roots)
        if (m->scene->shapes->inside(r, q)) return true;
    return false;
}

struct FunctionQuery::Impl {
    std::shared_ptr<const pathtrace::Func> fn;
};

FunctionQuery::FunctionQuery(const std::shared_ptr<const PFunc>& f, const std::vector<double>& more, const Scene& from,
                             const ImportOptions& options)
    : m(std::make_unique<Impl>()) {
    // fn asked(x, y, z) = f(x, y, z, more ...), as the only thing declared.
    auto call = std::make_shared<FNode>();
    call->k = FNode::Call;
    call->fn = f;
    for (int i = 0; i < 3; ++i) {
        auto p = std::make_shared<FNode>();
        p->k = FNode::Param;
        p->index = i;
        call->args.push_back(p);
    }
    for (double x : more) {
        auto c = std::make_shared<FNode>();
        c->k = FNode::Num;
        c->num = x;
        call->args.push_back(c);
    }
    auto asked = std::make_shared<PFunc>();
    asked->name = "asked";
    asked->kind = PFunc::Expr;
    asked->params = {"x", "y", "z"};
    asked->body = call;
    Scene sc;
    sc.files = from.files;
    sc.defaultTexture = from.defaultTexture;
    sc.assumedGamma = from.assumedGamma;
    sc.version = from.version;
    sc.decls.push_back({asked->name, asked, Decl::Function, 0});
    int a = 0, b = 0, c = 0;
    ImportOptions here = options;
    here.outputDir.clear();
    here.dataName.clear();
    const std::string script = emit(sc, "function", here, a, b, c) + "\nlet asked_at = fn(p) => asked(p.x, p.y, p.z)\n";
    strahl::Options o;
    o.libraryDirs = options.libraryDirs;
    try {
        Interp in(o);
        in.runSource(script, "<function>");
        const Value* v = in.globals->find("asked_at");
        if (!v) { error = "it does not build"; return; }
        m->fn = compile(in, *v, Loc{});
    } catch (const Error& e) {
        error = e.what();
    }
}

FunctionQuery::~FunctionQuery() = default;

glm::dvec3 FunctionQuery::eval(const glm::dvec3& p) const {
    return m->fn ? glm::dvec3(m->fn->eval(glm::vec3(p))) : glm::dvec3(0.0);
}

} // namespace strahl::pov
