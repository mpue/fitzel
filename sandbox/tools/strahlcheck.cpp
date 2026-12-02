// The Strahl check.
//
// A scene language has two ways of being wrong that look fine: a script that
// means something other than it says (an object put in the scene twice, a
// `let` that leaks one, a default that never applies), and a picture that is
// subtly not the scene -- a pattern compiled for the tracer that disagrees
// with the same function run by the interpreter, a CSG surface missing where
// two operands meet, a normal pointing into the solid. Neither shows as an
// error, and both show as a render that is merely odd. So:
//
//   * the language: small scripts whose values are known, and where their
//     objects end up;
//   * interpreter against compiler: every prelude pattern and a set of
//     functions using every construct the compiler handles, evaluated both
//     ways at a few hundred points -- they must agree;
//   * shapes and CSG: random rays against every primitive and combination,
//     checked against the shape's own inside() -- a crossing must change
//     inside to outside, its normal must point out, and a ray that reports no
//     hit must not pass through the solid;
//   * light: a white furnace around an exact sphere comes back at radiance 1;
//   * prints: solids meshed for a 3D printer (StrahlPrint.hpp) come out closed
//     and wound outward, hold the volume the formula says, have every corner
//     on the real surface and a box's edges sharp, and wear their colours;
//   * POV-Ray: the importer's reading of that language against what POV-Ray
//     3.7 says itself (the expected values were printed by it), its scenes'
//     shapes where they belong, and the standard textures' library;
//   * the reference (docs/strahl.md) has a row for every name the language
//     knows, and describes no call that is gone;
//   * every bundled example builds.
//
// Console program, non-zero on failure. Writes small renders of the examples
// into [outDir] when given one.
//   build/release/bin/strahlcheck [outDir]

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#define TINYEXR_IMPLEMENTATION
#define TINYEXR_USE_MINIZ 1
#include <tinyexr.h>

#include "../src/DocPanel.hpp"
#include "../src/PathTrace.hpp"
#include "../src/PovImport.hpp"
#include "../src/StrahlComplete.hpp"
#include "../src/StrahlInternal.hpp"
#include "../src/StrahlPrint.hpp"
#include "../src/TraceMesh.hpp"

namespace fs = std::filesystem;
using namespace strahl;

namespace {

int g_failures = 0;

void check(bool ok, const std::string& what, const std::string& detail = {}) {
    std::printf("  [%s] %s%s%s\n", ok ? " ok " : "FAIL", what.c_str(), detail.empty() ? "" : " -- ",
                detail.c_str());
    if (!ok) ++g_failures;
}

std::string num(double x) {
    char b[64];
    std::snprintf(b, sizeof b, "%.6g", x);
    return b;
}

// Run a script; hand back the interpreter so its globals and scene can be read.
std::unique_ptr<Interp> run(const std::string& src, std::string* error = nullptr) {
    static Options opts;
    auto in = std::make_unique<Interp>(opts);
    try {
        in->runSource(src, "<test>");
    } catch (const Error& e) {
        if (error) *error = std::to_string(e.loc.line) + ":" + std::to_string(e.loc.col) + ": " + e.what();
        else std::printf("      script error %d:%d: %s\n", e.loc.line, e.loc.col, e.what());
        return nullptr;
    }
    return in;
}

Value global(Interp& in, const std::string& name) {
    Value* v = in.globals->find(name);
    return v ? *v : Value::nil();
}

bool numIs(const Value& v, double x, double tol = 1e-9) {
    return v.t == T::Num && std::fabs(v.v[0] - x) <= tol;
}

bool vecIs(const Value& v, glm::dvec3 x, double tol = 1e-9) {
    return v.t == T::Vec && v.n == 3 && glm::length(v.vec3() - x) <= tol;
}

// --- The language --------------------------------------------------------------
void language() {
    std::printf("\nthe language\n");
    auto in = run(R"(
        let a = 1 + 2 * 3 ^ 2 - -4 / 2          // 1 + 18 + 2
        let b = [1, 2, 3] * 2 + 1
        let c = b.zyx
        let d = (b.x + b.y) * 2
        fn add(x, y = 10) = x + y
        let e = add(1) + add(1, 2) + add(y: 5, x: 1)
        fn fact(n) { if n <= 1 { 1 } else { n * fact(n - 1) } }
        let f = fact(6)
        fn counter() { let n = 0; fn() { n = n + 1; n } }
        let g = counter()
        g(); g()
        let h = g()
        let l = []
        for i in 0..5 { push(l, i * i) }
        let li = l[-1] + len(l)
        let s = 0
        for i, v in [10, 20, 30] { s += i * v }
        let w = 0
        while w < 100 { w = w * 2 + 1 }
        let r = len(0..10) + len(0..=10) + len(range(0, 1, 0.25))
        let m = sum(map(filter(range(10), fn(x) => x % 2 == 0), fn(x) => x * x))
        let str1 = "a" ++ 1 ++ [2, 3]
        let t = if a > 20 { "big" } else { "small" }
        let br = 0
        for i in 0..100 { if i == 7 { break }; br = i }
        let mat = translation([1, 2, 3]) * rotation([0, 90, 0])
        let pt = mat * [1, 0, 0]
        let nested = [[1, 2], [3, 4]][1][0]
        let col = hsv(120, 1, 1)
        let sw = [1, 2].yx
    )");
    if (!in) { check(false, "the language script runs"); return; }
    check(numIs(global(*in, "a"), 21.0), "precedence: 1 + 2 * 3 ^ 2 - -4 / 2 is 21", in->describe(global(*in, "a")));
    check(vecIs(global(*in, "b"), {3, 5, 7}), "vectors: [1,2,3] * 2 + 1", in->describe(global(*in, "b")));
    check(vecIs(global(*in, "c"), {7, 5, 3}), "swizzle .zyx", in->describe(global(*in, "c")));
    check(numIs(global(*in, "d"), 16.0), "members in arithmetic", in->describe(global(*in, "d")));
    check(numIs(global(*in, "e"), 11 + 3 + 6), "defaults and named arguments", in->describe(global(*in, "e")));
    check(numIs(global(*in, "f"), 720.0), "recursion: fact(6)", in->describe(global(*in, "f")));
    check(numIs(global(*in, "h"), 3.0), "a closure keeps its own state", in->describe(global(*in, "h")));
    check(numIs(global(*in, "li"), 16 + 5), "lists: push, negative index, len", in->describe(global(*in, "li")));
    check(numIs(global(*in, "s"), 0 * 10 + 1 * 20 + 2 * 30), "for with an index", in->describe(global(*in, "s")));
    check(numIs(global(*in, "w"), 127.0), "while", in->describe(global(*in, "w")));
    check(numIs(global(*in, "r"), 10 + 11 + 4), "ranges: len of .., ..= and stepped", in->describe(global(*in, "r")));
    check(numIs(global(*in, "m"), 0 + 4 + 16 + 36 + 64), "map, filter, sum", in->describe(global(*in, "m")));
    const Value s1 = global(*in, "str1");
    check(s1.t == T::Str && s1.string() == "a1[2, 3]", "string concatenation", in->describe(s1));
    const Value t = global(*in, "t");
    check(t.t == T::Str && t.string() == "big", "if as a value", in->describe(t));
    check(numIs(global(*in, "br"), 6.0), "break inside an if inside a for", in->describe(global(*in, "br")));
    check(vecIs(global(*in, "pt"), {1, 2, 2}, 1e-9), "matrices: translation * rotation applied to a point",
          in->describe(global(*in, "pt")));
    check(numIs(global(*in, "nested"), 3.0), "nested lists", in->describe(global(*in, "nested")));
    check(vecIs(global(*in, "col"), {0, 1, 0}, 1e-9), "hsv(120) is green", in->describe(global(*in, "col")));
    const Value sw = global(*in, "sw");
    check(sw.t == T::Vec && sw.n == 2 && sw.v[0] == 2 && sw.v[1] == 1, "vec2 swizzle", in->describe(sw));
}

// Where objects go.
void emission() {
    std::printf("\nwhere objects go\n");
    auto in = run(R"(
        let kept = sphere { radius: 1 }             // a let puts nothing in the scene
        sphere { radius: 2 }                        // a statement does
        fn ring(n) { for i in 0..n { sphere { center: [i, 0, 0], radius: 0.1 } } }
        ring(4)                                      // one group of four
        let r = ring(3)                              // nothing
        let kit = []
        push(kit, sphere { radius: 3 })              // into the list, not the scene
        if true { box { size: 1 } } else { box { size: 2 } }
        let chosen = if false { box { size: 1 } } else { box { size: 3 } }   // nothing
        union { kept; kept { translate: [1, 0, 0] }; [sphere { radius: 0.5 }, sphere { radius: 0.6 }] }
        fn two() { sphere { radius: 1 }; 42 }
        let tv = two()
        fn num() = 3
        num()                                        // a number statement: nothing
    )");
    if (!in) { check(false, "the emission script runs"); return; }
    std::vector<std::string> kinds;
    for (const Value& v : in->scene) kinds.push_back(v.t == T::Obj ? v.objRef().kind : "?");
    std::string got;
    for (const std::string& k : kinds) got += k + " ";
    check(kinds.size() == 4 && kinds[0] == "sphere" && kinds[1] == "group" && kinds[2] == "box" &&
              kinds[3] == "union",
          "statements emit; lets, ifs used as values and number calls do not", got);
    if (kinds.size() >= 2)
        check(in->scene[1].objRef().children.size() == 4, "a function returns what it made as one group",
              std::to_string(in->scene[1].objRef().children.size()));
    if (kinds.size() >= 4)
        check(in->scene[3].objRef().children.size() == 4, "a block's statements and lists become its children",
              std::to_string(in->scene[3].objRef().children.size()));
    const Value tv = global(*in, "tv");
    check(tv.t == T::Obj && tv.objRef().kind == "sphere", "a function that made something returns it, not its last value");
    const Value chosen = global(*in, "chosen");
    check(chosen.t == T::Obj && chosen.objRef().find("size") && chosen.objRef().find("size")->value.v[0] == 3,
          "an if used as a value yields its branch's object");

    // Modifiers copy: the original is untouched.
    auto in2 = run(R"(
        let base = sphere { radius: 1, center: [0, 0, 0] }
        let moved = base { translate: [5, 0, 0], radius: 2 }
        let pos = sphere([1, 2, 3], 4)
        let gm = sphere { [0, 1, 0], 0.5, gold }
        let based = material { matte(red), roughness: 0.2 }
        let recol = material { gold, #ff0000 }
        let pure = #ff0000
    )");
    if (in2) {
        const Obj& b = global(*in2, "base").objRef();
        const Obj& m = global(*in2, "moved").objRef();
        check(b.find("radius")->value.v[0] == 1.0 && b.xf[3][0] == 0.0 &&
                  m.find("radius")->value.v[0] == 2.0 && m.xf[3][0] == 5.0,
              "a modifier block makes a changed copy");
        const Obj& p = global(*in2, "pos").objRef();
        check(p.find("center") && vecIs(p.find("center")->value, {1, 2, 3}) && numIs(p.find("radius")->value, 4),
              "positional values map to the kind's parameters");
        const Obj& g = global(*in2, "gm").objRef();
        check(g.find("material") != nullptr, "a material among unnamed values is the material");
        const Obj& bm = global(*in2, "based").objRef();
        check(bm.find("roughness") && numIs(bm.find("roughness")->value, 0.2) && bm.find("color"),
              "a material among a material's values is what it starts from, changed by the block");
        const Obj& rc = global(*in2, "recol").objRef();
        check(rc.find("color") && vecIs(rc.find("color")->value, global(*in2, "pure").vec3()) &&
                  rc.find("metallic") && numIs(rc.find("metallic")->value, 1.0),
              "...and a colour after it replaces its colour");
    } else {
        check(false, "the modifier script runs");
    }

    // -D: a name given from outside wins over the script's own let.
    Options o;
    o.defines.emplace_back("quality", "7");
    Interp d(o);
    d.runSource("let quality = 1\nlet q2 = quality * 2", "<test>");
    check(numIs(global(d, "q2"), 14.0), "a define overrides the script's let", d.describe(global(d, "q2")));
}

// --- The compiler against the interpreter ------------------------------------
void compiler() {
    std::printf("\ninterpreter and compiled functions agree\n");
    const char* fns[][2] = {
        {"checker", "checker(red, blue, size: 0.3)"},
        {"stripes", "stripes(white, black, 0.2, [1, 1, 0])"},
        {"rings", "rings(white, brown, 0.1)"},
        {"gradient", "gradient(black, white, -1, 1, [0, 1, 0])"},
        {"clouds", "clouds()"},
        {"marble", "marble()"},
        {"wood", "wood()"},
        {"granite", "granite()"},
        {"spots", "spots()"},
        {"bricks", "bricks()"},
        {"tiles", "tiles(white, gray(0.3))"},
        {"nested", "checker(marble(), wood(), size: 0.5)"},
        {"bumps", "bumps()"},
        {"wrinkles", "wrinkles()"},
        {"dents", "dents()"},
        {"ripples", "ripples()"},
        {"waves", "waves()"},
        {"hsv per ray", "fn(p) => hsv(p.x * 90, 0.5 + 0.3 * sin(p.y * 40), 1)"},
        {"kelvin per ray", "fn(p) => kelvin(4000 + 3000 * noise(p))"},
        {"rounded box sdf", "rounded_box(size: [1, 0.6, 0.8], radius: 0.1).function"},
        {"blob field", "blob([[0, 0, 0], [0.5, 0.2, 0]], 0.4).function"},
        {"if / return / assign / for",
         R"(fn(p) {
                let acc = 0
                let amp = 1
                for i in 0..4 { acc += amp * noise(p * pow(2, i)); amp *= 0.5 }
                if acc > 0.1 { return [acc, 0, 1] }
                let v = [p.x, p.y, acc]
                if p.z < 0 { v = v.zyx } else { v = v * 2 }
                v
            })"},
        {"maths", "fn(p) => [atan2(p.y, p.x) / 180, clamp(p.z, -0.3, 0.3) + fract(p.x * 3), "
                  "smoothstep(-1, 1, p.y) * step(0, p.x) + mod(p.z, 0.7)]"},
        {"vectors", "fn(p, n, uv) => normalize(cross(p, [0.3, 1, 0.2])) * dot(p, n) + reflect(p, n) * length(uv)"},
        {"cells", "fn(p) => [voronoi(p * 3), cell_id(p * 3), hash(floor(p * 4))]"},
        {"crackle", "fn(p) => crackle(p * 2)"},
        {"dturbulence", "fn(p) => dturbulence(p, 4, 0.6, 2.2)"},
        {"polygon", "fn(p) => [polygon(p.xy, [[0, 0], [1, 0], [0.4, 1.2]]), "
                    "polygon(p.xz, [[[-1, -1], [1, -1], [1, 1], [-1, 1]], [[-0.4, -0.4], [0.4, -0.4], [0, 0.5]]]), 0]"},
        {"metaballs", "fn(p) => metaballs(p, [[[0, 0, 0], 1.2, 1], [[0.5, 0, 0], [0.5, 1, 0], 0.8, -0.5]])"},
        {"random", "fn(p) => random(floor(p * 5), -1, 1)"},
        {"ramp", "fn(p) => ramp(0.5 + 0.5 * noise(p * 2), [black, [0.3, red], [0.6, yellow], white])"},
        {"min max lists", "fn(p) => min(p.x, p.y, p.z) + max(p, 0.2)"},
    };
    int compiled = 0;
    for (const auto& f : fns) {
        std::string err;
        auto in = run(std::string("let f = ") + f[1], &err);
        if (!in) { check(false, std::string(f[0]) + " runs", err); continue; }
        const Value fv = global(*in, "f");
        std::shared_ptr<const pathtrace::Func> vm;
        try {
            vm = compile(*in, fv, Loc{});
        } catch (const Error& e) {
            check(false, std::string(f[0]) + " compiles", e.what());
            continue;
        }
        ++compiled;
        const std::size_t np = fv.closure().fn->params.size();
        double worst = 0.0;
        glm::vec3 worstAt(0.0f);
        for (int i = 0; i < 300; ++i) {
            const glm::vec3 p(pathtrace::fn::hash(glm::vec3(i, 1, 7)) * 4 - 2,
                              pathtrace::fn::hash(glm::vec3(i, 2, 7)) * 4 - 2,
                              pathtrace::fn::hash(glm::vec3(i, 3, 7)) * 4 - 2);
            const glm::vec3 n = glm::normalize(glm::vec3(pathtrace::fn::hash(glm::vec3(i, 4, 7)) - 0.5f, 1.0f, 0.3f));
            const glm::vec3 uv(pathtrace::fn::hash(glm::vec3(i, 5, 7)), pathtrace::fn::hash(glm::vec3(i, 6, 7)), 0.0f);
            std::vector<Value> args = {Value::vec(glm::dvec3(p)), Value::vec(glm::dvec3(n)),
                                       Value::vec(glm::dvec3(uv.x, uv.y, 0.0))};
            args[2].n = 2;
            args.resize(std::min<std::size_t>(np, 3));
            Value r;
            try {
                r = in->callValue(fv, args, Loc{});
            } catch (const Error& e) {
                check(false, std::string(f[0]) + " interprets", e.what());
                worst = -1;
                break;
            }
            const glm::vec3 c = vm->eval(p, n, uv);
            glm::dvec3 want = r.vec3();
            if (r.t == T::Vec && r.n == 2) want.z = 0.0;
            const double d = glm::length(glm::dvec3(c) - want);
            if (d > worst) { worst = d; worstAt = p; }
        }
        if (worst < 0) continue;
        check(worst < 2e-3, std::string(f[0]) + " (" + std::to_string(vm->code.size()) + " instructions)",
              "worst difference " + num(worst) + " at " + num(worstAt.x) + "," + num(worstAt.y) + "," + num(worstAt.z));
    }

    // What must be refused, refused with a reason.
    const char* bad[][2] = {
        {"while", "fn(p) { let i = 0; while i < 3 { i += 1 }; i }"},
        {"loop over the point", "fn(p) { let s = 0; for i in 0..p.x { s += 1 }; s }"},
        {"recursion", "fn(p) { fn g(x) = g(x); g(p) }"},
        {"an object", "fn(p) => sphere { radius: p.x }"},
    };
    for (const auto& b : bad) {
        auto in = run(std::string("let f = ") + b[1]);
        if (!in) { check(false, std::string("refuses ") + b[0] + ": runs"); continue; }
        bool refused = false;
        std::string why;
        try { compile(*in, global(*in, "f"), Loc{}); }
        catch (const Error& e) { refused = true; why = e.what(); }
        check(refused, std::string("refuses ") + b[0], why);
    }
}

// --- Shapes and CSG ------------------------------------------------------------
// Random rays against a scene of one shape, held against its own inside().
struct ShapeStats { int rays = 0, hits = 0, badCross = 0, badNormal = 0, missedSolid = 0; };

ShapeStats probeShape(const pathtrace::Shapes& s, int root, const glm::vec3& centre, float extent,
                      bool solid) {
    ShapeStats st;
    for (int i = 0; i < 2000; ++i) {
        const glm::vec3 a(pathtrace::fn::hash(glm::vec3(i, 11, 3)) * 2 - 1,
                          pathtrace::fn::hash(glm::vec3(i, 12, 3)) * 2 - 1,
                          pathtrace::fn::hash(glm::vec3(i, 13, 3)) * 2 - 1);
        const glm::vec3 b(pathtrace::fn::hash(glm::vec3(i, 14, 3)) * 2 - 1,
                          pathtrace::fn::hash(glm::vec3(i, 15, 3)) * 2 - 1,
                          pathtrace::fn::hash(glm::vec3(i, 16, 3)) * 2 - 1);
        // From outside, aimed through the shape's middle region.
        const glm::vec3 o = centre + glm::normalize(a + glm::vec3(1e-3f)) * extent * 3.0f;
        const glm::vec3 target = centre + b * extent * 0.7f;
        const glm::vec3 d = glm::normalize(target - o);
        ++st.rays;
        pathtrace::ShapeHit h;
        const float eps = 2e-4f * extent;
        if (s.closest(root, o, d, 1e-4f, 1e9f, h)) {
            ++st.hits;
            const glm::vec3 P = o + d * h.t;
            if (solid) {
                // Where a CSG cut meets a face the solid tapers to an edge,
                // and a ray can cross a sliver thinner than the probe step.
                // That is the shape being thin, not the crossing being wrong:
                // it shows as a second crossing straight after the first.
                pathtrace::ShapeHit h2;
                const bool sliver = s.closest(root, o, d, h.t + 1e-6f, h.t + 2.0f * eps, h2);
                const bool before = s.inside(root, o + d * (h.t - eps));
                const bool after  = s.inside(root, o + d * (h.t + eps));
                if (!sliver && (before || !after)) ++st.badCross;   // from outside, the first crossing goes in
                if (!sliver && (s.inside(root, P + h.n * eps) || !s.inside(root, P - h.n * eps))) ++st.badNormal;
            }
            // Nothing solid between the ray's start and its first hit.
            for (int k = 1; k < 200 && solid; ++k) {
                const float t = h.t * static_cast<float>(k) / 200.0f;
                if (t > h.t - eps) break;
                if (s.inside(root, o + d * t)) { ++st.missedSolid; break; }
            }
        } else if (solid) {
            for (int k = 0; k < 600; ++k) {
                const float t = extent * 6.0f * static_cast<float>(k) / 600.0f;
                if (s.inside(root, o + d * t)) { ++st.missedSolid; break; }
            }
        }
    }
    return st;
}

std::shared_ptr<pathtrace::Scene> sceneOf(const std::string& src, std::string* err = nullptr) {
    Options o;
    Result r = build(src, o);
    if (!r.ok) {
        if (err) *err = r.errors.empty() ? "?" : r.errors[0].format();
        return nullptr;
    }
    return r.scene;
}

void shapes() {
    std::printf("\nexact shapes and CSG, against their own inside()\n");
    struct Case { const char* name; const char* src; bool solid; float extent; };
    const Case cases[] = {
        {"sphere", "sphere { center: [0.3, -0.2, 0.1], radius: 0.8 }", true, 1.0f},
        {"ellipsoid (scaled, rotated sphere)", "sphere { radius: 1, scale: [1, 0.4, 0.7], rotate: [20, 40, 10] }", true, 1.0f},
        {"box", "box { min: [-0.7, -0.3, -0.5], max: [0.6, 0.9, 0.4], rotate: [10, 30, 5] }", true, 1.0f},
        {"cylinder", "cylinder { from: [-0.5, -0.6, 0], to: [0.4, 0.7, 0.2], radius: 0.35 }", true, 1.0f},
        {"cone", "cone { from: [0, -0.7, 0], to: [0.2, 0.8, 0.1], radius: 0.6, top_radius: 0.15 }", true, 1.0f},
        {"pointed cone", "cone { from: [0, -0.7, 0], to: [0, 0.8, 0], radius: 0.6 }", true, 1.0f},
        {"torus", "torus { major: 0.7, minor: 0.22, rotate: [60, 10, 0] }", true, 1.0f},
        {"isosurface (sphere field)", "isosurface { function: fn(p) => length(p) - 0.8, bound: 1 }", true, 1.0f},
        {"isosurface (noisy)", "isosurface { function: fn(p) => length(p) - 0.7 + 0.1 * noise(p * 4), bound: 1 }", true, 1.0f},
        {"isosurface cut by its box", "isosurface { function: fn(p) => length(p) - 1.2, bound: 0.8 }", true, 1.0f},
        {"difference: box minus sphere", "difference { box { size: 1.6 }; sphere { radius: 1.0 } }", true, 1.0f},
        {"difference: three holes", "difference { box { size: 1.4 }; cylinder([0,-1,0],[0,1,0],0.3); "
                                    "cylinder([-1,0,0],[1,0,0],0.3); cylinder([0,0,-1],[0,0,1],0.3) }", true, 1.0f},
        {"intersection: lens", "intersection { sphere([0.4, 0, 0], 0.8); sphere([-0.4, 0, 0], 0.8) }", true, 1.0f},
        {"merge", "merge { sphere([0.3, 0, 0], 0.5); box { size: 0.7 } }", true, 1.0f},
        {"nested", "difference { intersection { box { size: 1.5 }; sphere { radius: 0.95 } }; "
                   "merge { cylinder([0,-1,0],[0,1,0],0.25); torus { major: 0.6, minor: 0.12 } } }", true, 1.0f},
        {"difference: a union cut away", "difference { box { size: 1.5 }; union { box { size: 0.9, translate: [0.4, 0, 0] }; "
                                         "box { size: 0.9, translate: [-0.1, 0.3, 0] } } }", true, 1.0f},
        {"clip by a solid", "clip { sphere { radius: 0.9 }; sphere { radius: 1.1 } }", true, 1.0f},
        {"a matrix of twelve numbers", "box { size: 1, matrix: [1, 0.3, 0, 0, 1, 0.2, 0, 0, 1, 0.1, 0, 0] }", true, 1.0f},
        {"prism (polygon)", "isosurface { function: fn(p) => max(polygon(p.xz, [[-0.8, -0.6], [0.8, -0.6], [0, 0.8]]), "
                            "abs(p.y) - 0.4), bound: 1 }", true, 1.0f},
        {"rounded box", "rounded_box(size: [1.2, 0.8, 1], radius: 0.15)", true, 1.0f},
        {"capsule", "capsule([0, -0.5, 0], [0.3, 0.5, 0], 0.3)", true, 1.0f},
    };
    for (const Case& c : cases) {
        std::string err;
        auto sc = sceneOf(c.src, &err);
        if (!sc || !sc->shapes || sc->shapes->roots.empty()) { check(false, c.name, "did not build: " + err); continue; }
        const int root = sc->shapes->roots[0];
        const ShapeStats st = probeShape(*sc->shapes, root, glm::vec3(0.0f), c.extent, c.solid);
        const bool ok = st.hits > 100 && st.badCross <= st.rays / 500 && st.badNormal <= st.rays / 500 &&
                        st.missedSolid <= st.rays / 500;
        check(ok, c.name,
              std::to_string(st.hits) + "/" + std::to_string(st.rays) + " hit, crossing wrong " +
                  std::to_string(st.badCross) + ", normal wrong " + std::to_string(st.badNormal) +
                  ", solid passed through " + std::to_string(st.missedSolid));
    }

    // Answers known in advance.
    auto sph = sceneOf("sphere { radius: 2 }");
    pathtrace::ShapeHit h;
    const bool hit = sph && sph->shapes->closest(sph->shapes->roots[0], glm::vec3(0, 0, -10), glm::vec3(0, 0, 1),
                                                 1e-4f, 1e9f, h);
    check(hit && std::fabs(h.t - 8.0f) < 1e-4f && glm::length(h.n - glm::vec3(0, 0, -1)) < 1e-4f,
          "a ray meets a sphere of radius 2 at distance 8, facing back", hit ? num(h.t) : "missed");
    auto cut = sceneOf("difference { box { size: 2 }; sphere { radius: 1.3 } }");
    const bool through = cut && cut->shapes->closest(cut->shapes->roots[0], glm::vec3(-10, 0, 0), glm::vec3(1, 0, 0),
                                                     1e-4f, 1e9f, h);
    check(!through, "down the axis of a cube with a bigger sphere cut out, there is nothing to hit");
    const glm::vec3 dd = glm::normalize(glm::vec3(1, 1, 1));
    const bool corner = cut && cut->shapes->closest(cut->shapes->roots[0], -dd * 10.0f, dd, 1e-4f, 1e9f, h);
    check(corner && std::fabs(h.t - (10.0f - std::sqrt(3.0f))) < 1e-3f,
          "but the cube's corner is still there", corner ? num(h.t) : "missed");
    auto tor = sceneOf("torus { major: 2, minor: 0.5 }");
    const bool th = tor && tor->shapes->closest(tor->shapes->roots[0], glm::vec3(-10, 0, 0), glm::vec3(1, 0, 0),
                                                1e-4f, 1e9f, h);
    check(th && std::fabs(h.t - 7.5f) < 1e-4f, "a torus of radii 2 and 0.5 is met at 7.5", th ? num(h.t) : "missed");
    const bool hole = tor && tor->shapes->closest(tor->shapes->roots[0], glm::vec3(0, 10, 0), glm::vec3(0, -1, 0),
                                                  1e-4f, 1e9f, h);
    check(!hole, "and its hole is empty");
    auto open = sceneOf("clip { sphere { radius: 1 }; plane { normal: [0, 1, 0] } }");
    const bool bowl = open && open->shapes->closest(open->shapes->roots[0], glm::vec3(0.2f, 5, 0), glm::vec3(0, -1, 0),
                                                    1e-4f, 1e9f, h);
    check(bowl && std::fabs(h.t - (5.0f + std::sqrt(0.96f))) < 1e-3f, "a clipped sphere is an open bowl",
          bowl ? num(h.t) : "missed");
    auto nosh = sceneOf("group { shadow: false; sphere { radius: 1, material: gold } }\nsphere { radius: 1, material: gold }");
    const auto casts = [&](int root) {
        const auto& n = nosh->shapes->nodes[static_cast<std::size_t>(nosh->shapes->roots[static_cast<std::size_t>(root)])];
        return nosh->materials[static_cast<std::size_t>(n.material)].castsShadow;
    };
    check(nosh && nosh->shapes->roots.size() == 2 && !casts(0) && casts(1),
          "shadow: false holds for what is in the group, and for nothing else of that material");
    // Without perspective: a sphere as big wherever it stands.
    {
        Options o;
        Result r = build("camera { position: [0, 0, 10], look_at: [0, 0, 0], ortho: 4 }\n"
                         "sky { zenith: [0,0,0], horizon: [0,0,0], ground: [0,0,0] }\n"
                         "let m = material { color: [0,0,0], emission: [1,1,1], strength: 1 }\n"
                         "sphere { center: [-1, 0, 6], radius: 0.5, material: m }\n"
                         "sphere { center: [1, 0, -30], radius: 0.5, material: m }", o);
        int left = 0, right = 0;
        if (r.ok) {
            pathtrace::Settings s = r.settings;
            s.width = s.height = 64;
            s.samples = 16;
            s.threads = 2;
            pathtrace::Job job;
            job.start(r.scene, s);
            while (job.running()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            std::vector<unsigned char> px;
            job.snapshotLdr(px);
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 64; ++x)
                    if (px[static_cast<std::size_t>(y * 64 + x) * 4] > 40) ++(x < 32 ? left : right);
        }
        // A disc of 8 pixels' radius: 201 of them.
        check(r.ok && std::abs(left - 201) < 30 && std::abs(right - 201) < 30,
              "an ortho camera sees a near and a far sphere equally big",
              std::to_string(left) + " and " + std::to_string(right) + " pixels");
    }
}

// --- Prints ----------------------------------------------------------------------
// What a slicer insists on and what a print shows: every edge in exactly two
// triangles, once each way (closed, consistently wound); the volume positive
// (wound outward) and the solid's; and the corners on the surface.
struct MeshStats {
    long long edges = 0, open = 0, over = 0;   // directed edges; without a twin; used more than once
    int degenerate = 0;
    double volume = 0.0;
};

MeshStats meshStats(const std::vector<glm::dvec3>& v, const std::vector<glm::ivec3>& t) {
    MeshStats st;
    std::unordered_map<std::uint64_t, int> dir;
    dir.reserve(t.size() * 3);
    const auto key = [](int a, int b) {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) << 32) | static_cast<std::uint32_t>(b);
    };
    for (const glm::ivec3& tr : t) {
        const glm::dvec3 &a = v[static_cast<std::size_t>(tr.x)], &b = v[static_cast<std::size_t>(tr.y)],
                         &c = v[static_cast<std::size_t>(tr.z)];
        st.volume += glm::dot(a, glm::cross(b, c)) / 6.0;
        if (glm::length(glm::cross(b - a, c - a)) <= 0.0) ++st.degenerate;
        for (int k = 0; k < 3; ++k) ++dir[key(tr[k], tr[(k + 1) % 3])];
    }
    for (const auto& [k, n] : dir) {
        ++st.edges;
        if (n > 1) ++st.over;
        const auto twin = dir.find((k << 32) | (k >> 32));
        if (twin == dir.end() || twin->second != n) ++st.open;
    }
    return st;
}

// The volume of a node by its own inside test, on a fine regular grid.
double volumeByInside(const pathtrace::Shapes& s, int node, int n = 160) {
    const pathtrace::ShapeNode& sn = s.nodes[static_cast<std::size_t>(node)];
    const glm::dvec3 lo(sn.lo), size = glm::dvec3(sn.hi) - lo;
    long long in = 0;
    for (int k = 0; k < n; ++k)
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i)
                if (s.inside(node, glm::vec3(lo + size * ((glm::dvec3(i, j, k) + 0.5) / static_cast<double>(n)))))
                    ++in;
    return static_cast<double>(in) / (static_cast<double>(n) * n * n) * size.x * size.y * size.z;
}

void prints() {
    std::printf("\nprints: solids meshed for a 3D printer\n");
    constexpr double kPi = 3.14159265358979323846;
    struct Case { const char* name; const char* src; double cell; double volume; double tol; };
    const Case cases[] = {
        {"sphere", "sphere { radius: 0.8 }", 0.03, 4.0 / 3.0 * kPi * 0.512, 0.01},
        {"rotated box", "box { size: [1.2, 0.7, 0.9], rotate: [20, 30, 10] }", 0.03, 1.2 * 0.7 * 0.9, 0.005},
        {"torus", "torus { major: 0.7, minor: 0.22, rotate: [60, 10, 0] }", 0.02, 2.0 * kPi * kPi * 0.7 * 0.22 * 0.22, 0.02},
        {"box minus sphere", "difference { box { size: 1.6 }; sphere { radius: 1.0 } }", 0.03, 0.0, 0.01},
        {"isosurface: p-norm cube", "isosurface { function: fn(p) => pow(pow(abs(p.x), 6) + pow(abs(p.y), 6) + "
                                    "pow(abs(p.z), 6), 1 / 6) - 0.5, bound: 0.6, max_gradient: 1.5 }", 0.02, 0.0, 0.01},
        {"isosurface: gyroid in a sphere", "intersection { isosurface { function: fn(p) => abs(sin(p.x * 400) * "
                                           "cos(p.y * 400) + sin(p.y * 400) * cos(p.z * 400) + sin(p.z * 400) * "
                                           "cos(p.x * 400)) - 0.35, bound: 0.8 }; sphere { radius: 0.78 } }",
         0.012, 0.0, 0.03},
        {"isosurface: noise rock", "isosurface { function: fn(p) => length(p) - 0.6 + 0.15 * fbm(p * 2.2, 4), "
                                   "bound: 0.95 }", 0.02, 0.0, 0.02},
    };
    for (const Case& c : cases) {
        std::string err;
        auto sc = sceneOf(c.src, &err);
        if (!sc || !sc->shapes || sc->shapes->roots.empty()) { check(false, c.name, "did not build: " + err); continue; }
        const pathtrace::Shapes& S = *sc->shapes;
        const int node = S.roots[0];
        pathtrace::SolidMeshOptions mo;
        mo.cell = c.cell;
        pathtrace::SolidMesh m;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = pathtrace::meshSolid(S, node, mo, m, err);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (!ok) { check(false, std::string(c.name) + " meshes", err); continue; }
        const MeshStats st = meshStats(m.verts, m.tris);
        check(st.open == 0 && st.over == 0 && st.degenerate == 0, std::string(c.name) + ": closed, every edge in two triangles",
              std::to_string(m.tris.size()) + " triangles, " + std::to_string(st.open) + " edges open, " +
                  std::to_string(st.over) + " used twice the same way, " + std::to_string(st.degenerate) +
                  " degenerate, " + num(secs) + "s");
        const double want = c.volume > 0.0 ? c.volume : volumeByInside(S, node);
        check(st.volume > 0.0 && std::fabs(st.volume - want) <= c.tol * want,
              std::string(c.name) + ": wound outward, with the solid's volume",
              num(st.volume) + " against " + num(want) + (c.volume > 0.0 ? " (the formula)" : " (its inside test)"));
        // Every corner on the surface: just inside a little way in, just
        // outside a little way out (along the mesh's normal there).
        std::vector<glm::dvec3> vn(m.verts.size(), glm::dvec3(0.0));
        for (const glm::ivec3& tr : m.tris) {
            const glm::dvec3 n = glm::cross(m.verts[static_cast<std::size_t>(tr.y)] - m.verts[static_cast<std::size_t>(tr.x)],
                                            m.verts[static_cast<std::size_t>(tr.z)] - m.verts[static_cast<std::size_t>(tr.x)]);
            for (int k = 0; k < 3; ++k) vn[static_cast<std::size_t>(tr[k])] += n;
        }
        int off = 0;
        for (std::size_t i = 0; i < m.verts.size(); ++i) {
            const double l = glm::length(vn[i]);
            if (!(l > 0.0)) { ++off; continue; }
            const glm::dvec3 d = vn[i] / l * (0.2 * c.cell);
            if (!S.inside(node, glm::vec3(m.verts[i] - d)) || S.inside(node, glm::vec3(m.verts[i] + d))) ++off;
        }
        check(off <= static_cast<int>(m.verts.size() / 100), std::string(c.name) + ": its corners lie on the surface",
              std::to_string(off) + " of " + std::to_string(m.verts.size()) + " not");
    }

    // Sharp edges: a rotated box meshed coarsely is a box, not a bevelled one
    // -- its triangles lie in its faces, not across its edges.
    {
        auto sc = sceneOf("box { size: 1, rotate: [20, 30, 10] }");
        const pathtrace::Shapes& S = *sc->shapes;
        const int node = S.roots[0];
        const pathtrace::ShapeNode& leaf = S.nodes[static_cast<std::size_t>(node)];
        const auto bevelled = [&](bool sharpen) {
            pathtrace::SolidMeshOptions mo;
            mo.cell = 0.04;
            mo.sharpen = sharpen;
            pathtrace::SolidMesh m;
            std::string err;
            if (!pathtrace::meshSolid(S, node, mo, m, err)) return -1.0;
            int off = 0;
            for (const glm::ivec3& tr : m.tris) {
                const glm::dvec3 c = (m.verts[static_cast<std::size_t>(tr.x)] + m.verts[static_cast<std::size_t>(tr.y)] +
                                      m.verts[static_cast<std::size_t>(tr.z)]) / 3.0;
                const glm::vec3 q = glm::vec3(leaf.toLocal * glm::vec4(glm::vec3(c), 1.0f));
                const double depth = 0.5 * (1.0 - std::max({std::fabs(q.x), std::fabs(q.y), std::fabs(q.z)}));
                if (depth > 0.05 * mo.cell) ++off;   // below the surface: cutting a corner
            }
            return static_cast<double>(off) / static_cast<double>(m.tris.size());
        };
        const double raw = bevelled(false), sharp = bevelled(true);
        check(raw > 0.0 && sharp >= 0.0 && sharp < 0.0025 && sharp < raw * 0.1,
              "a box's edges come out sharp, not bevelled",
              num(sharp * 100.0) + "% of the triangles cut a corner, " + num(raw * 100.0) + "% without");
    }

    // The scene's pieces: solids only, the isosurfaces picked first.
    {
        Options o;
        Result r = build("plane {}\n"
                         "light { position: [0, 3, 0] }\n"
                         "sphere { radius: 0.5, translate: [2, 0, 0] }\n"
                         "isosurface { function: fn(p) => length(p) - 0.4, bound: 0.5 }\n"
                         "mesh { vertices: [[0,0,0],[1,0,0],[0,1,0]], faces: [[0,1,2]] }\n", o);
        const std::vector<print::Piece> ps = print::pieces(r);
        check(ps.size() == 2 && ps[0].kind == "sphere" && ps[1].kind == "isosurface" && ps[1].line == 4,
              "a plane, a lamp's bulb and a mesh are not pieces to print; a sphere and an isosurface are",
              std::to_string(ps.size()) + " pieces" + (ps.empty() ? "" : ", first " + ps[0].label()));
        const std::vector<int> pick = print::defaultPick(ps);
        check(pick.size() == 1 && pick[0] == 1, "without a choice, the isosurface is what is printed");
        check(ps.size() == 2 && std::fabs(ps[1].hi.x - ps[1].lo.x - 0.8) < 0.08,
              "a piece's size is the solid's, not its isosurface box's",
              ps.size() == 2 ? num(ps[1].hi.x - ps[1].lo.x) : "-");
    }

    // Colours, size, and the file.
    {
        Options o;
        Result r = build("difference { box { size: 1, material: #ff0000 }; sphere { radius: 0.6, material: #0000ff } }\n", o);
        const std::vector<print::Piece> ps = print::pieces(r);
        print::Options po;
        po.longestMm = 40.0;
        po.cellMm = 0.8;
        export3mf::Shape shape;
        double mm = 0.0;
        std::vector<std::string> notes;
        std::string err;
        const bool ok = !ps.empty() && print::mesh(r, ps, {0}, po, shape, mm, notes, err);
        check(ok, "a difference meshes into a print", err);
        if (ok) {
            int red = -1, blue = -1;
            for (int i = 0; i < static_cast<int>(shape.colors.size()); ++i) {
                if (shape.colors[static_cast<std::size_t>(i)].name == "#FF0000") red = i;
                if (shape.colors[static_cast<std::size_t>(i)].name == "#0000FF") blue = i;
            }
            // The cut faces are the sphere's, so blue; the box's outside red.
            int right = 0, total = 0;
            const export3mf::Part& p = shape.parts[0];
            for (std::size_t t = 0; t < p.tris.size(); ++t) {
                const glm::dvec3 c = (p.verts[static_cast<std::size_t>(p.tris[t].x)] + p.verts[static_cast<std::size_t>(p.tris[t].y)] +
                                      p.verts[static_cast<std::size_t>(p.tris[t].z)]) / 3.0;
                const bool cut = glm::length(c) < 0.595;
                const bool face = std::max({std::fabs(c.x), std::fabs(c.y), std::fabs(c.z)}) > 0.499;
                if (cut == face) continue;   // a crease: either
                ++total;
                if (p.triColor[t] == (cut ? blue : red)) ++right;
            }
            check(shape.colors.size() == 2 && red >= 0 && blue >= 0 && right >= total * 99 / 100,
                  "the box's outside is red and the faces the sphere cut are blue",
                  std::to_string(shape.colors.size()) + " colours, " + std::to_string(right) + "/" +
                      std::to_string(total) + " triangles right");
            const glm::vec3 size = export3mf::printSize(shape, export3mf::Options{static_cast<float>(mm)});
            check(std::fabs(std::max({size.x, size.y, size.z}) - 40.0f) < 1e-3f,
                  "fitted to 40 mm, its longest side is 40 mm", num(std::max({size.x, size.y, size.z})));
            const fs::path f = fs::temp_directory_path() / "strahlcheck-print.3mf";
            const bool wrote = export3mf::write(f.string(), shape, export3mf::Options{static_cast<float>(mm)}, err);
            std::error_code ec;
            check(wrote && fs::file_size(f, ec) > 1000, "and it is written as a .3mf", wrote ? f.string() : err);
            fs::remove(f, ec);
        }
    }
}

// --- Light -----------------------------------------------------------------------
void furnace() {
    std::printf("\nlight\n");
    // A white sphere in a white world: whatever bounces where, every path
    // comes back with radiance 1. An integrator that loses or invents energy
    // on an exact surface -- a wrong normal, a self-intersection -- fails here.
    auto sc = sceneOf(R"(
        render { width: 48, height: 48, samples: 256, bounces: 32, clamp: 0 }
        camera { position: [0, 0, 4], look_at: [0, 0, 0], fov: 20 }
        sky { zenith: white, horizon: white, ground: white }
        sphere { radius: 1, material: material { color: white, roughness: 1 } }
    )");
    if (!sc) { check(false, "the furnace builds"); return; }
    pathtrace::Settings s;
    s.width = 48; s.height = 48; s.samples = 256; s.maxBounces = 32; s.clampIndirect = 0.0f;
    pathtrace::Job job;
    job.start(sc, s);
    while (job.running()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::vector<float> hdr;
    job.snapshotHdr(hdr);
    double sum = 0.0;
    int n = 0;
    for (int y = 18; y < 30; ++y)
        for (int x = 18; x < 30; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * 48 + x) * 3;
            sum += (hdr[i] + hdr[i + 1] + hdr[i + 2]) / 3.0;
            ++n;
        }
    const double mean = sum / n;
    check(std::fabs(mean - 1.0) < 0.03, "a white furnace around an exact sphere comes back at 1", num(mean));
}

// --- Errors ---------------------------------------------------------------------
void errors() {
    std::printf("\nerrors point at the line\n");
    struct E { const char* src; int line; const char* says; };
    const E es[] = {
        {"sphere { radius: 1 }\nsphere { radus: 2 }", 2, "did you mean 'radius'"},
        {"let a = 1\nlet b = a + [1, 2]\nlet c = b + [1, 2, 3]", 3, "cannot add"},
        {"fn f(x) = x\n\nf(1, 2)", 3, "takes 1"},
        {"sphere {\n  radius: 1\n", 1, "never closed"},
        {"let m = material { color: fn(p) { while true { } } }\nsphere { material: m }", 1, "while"},
        {"box { color: red }", 1, "material"},
        {"sphere {\n  material: material { color: gold }\n}", 2, "not a material"},
    };
    for (const E& e : es) {
        Options o;
        Result r = build(e.src, o);
        const bool ok = !r.ok && !r.errors.empty() && r.errors[0].line == e.line &&
                        r.errors[0].message.find(e.says) != std::string::npos;
        check(ok, std::string("\"") + e.says + "\" on line " + std::to_string(e.line),
              r.errors.empty() ? "no error" : r.errors[0].format());
    }
}

// --- The bundled examples ----------------------------------------------------------
fs::path examplesDir() {
    for (const fs::path& p : {fs::path("strahl-lib/examples"), fs::path("sandbox/strahl/examples"),
                              fs::path("../../../sandbox/strahl/examples")})
        if (fs::is_directory(p)) return p;
    return {};
}

// Completion: what the editor offers at a caret, written as `|` in the text.
void completion() {
    std::printf("\ncompletion\n");
    const fs::path lib = examplesDir().empty() ? fs::path() : examplesDir().parent_path();
    const auto ask = [&](std::string text, bool manual = false) {
        complete::Request q;
        q.caret = text.find('|');
        text.erase(q.caret, 1);
        q.text = text;
        q.manual = manual;
        if (!lib.empty()) q.libraryDirs.push_back(lib);
        return complete::complete(q);
    };
    const auto first = [](const complete::Result& r) {
        return r.items.empty() ? std::string("(nothing)") : r.items[0].label;
    };
    const auto shown = [](const complete::Result& r, std::size_t n = 6) {
        std::string s;
        for (std::size_t i = 0; i < r.items.size() && i < n; ++i) s += (i ? " " : "") + r.items[i].label;
        return s.empty() ? std::string("(nothing)") : s;
    };
    const auto has = [](const complete::Result& r, const std::string& label, std::size_t within) {
        for (std::size_t i = 0; i < r.items.size() && i < within; ++i)
            if (r.items[i].label == label) return true;
        return false;
    };

    complete::Result r = ask("sphere { ra|");
    check(first(r) == "radius" && r.items[0].insert == "radius: ", "a sphere's block offers its properties",
          shown(r));
    r = ask("sphere {\n    |\n}", true);
    check(first(r) == "center" && has(r, "radius", 2), "asked for in an empty block: the positional ones first",
          shown(r));
    r = ask("sphere { material: go|");
    check(first(r) == "gold", "after material: a material", shown(r));
    r = ask("sphere { material: | }", true);
    check(has(r, "gold", 30) && has(r, "metal", 30) && !has(r, "sin", 30), "material: offers materials, not maths",
          shown(r, 10));
    r = ask("cylinder { op|");
    check(first(r) == "open", "a cylinder's open", shown(r));
    r = ask("cylinder { open: t|");
    check(first(r) == "true", "a flag wants true", shown(r));
    r = ask("material { bump: |", true);
    check(has(r, "fn(p) =>", 4) && has(r, "bumps", 12), "bump: offers a function and the bump maps", shown(r, 12));
    r = ask("render { tonemap: | }", true);
    check(first(r).front() == '"', "tonemap: offers the names", shown(r));
    r = ask("le|");
    check(first(r) == "let" && r.items[0].insert == "let ", "a statement starts with a keyword", shown(r));
    r = ask("sph|");
    check(first(r) == "sphere" && r.items[0].insert == "sphere {  }" && r.items[0].caret == 9,
          "a kind is inserted with its block, the caret inside", shown(r));
    r = ask("let s = sphere { }\ns { ra|");
    check(first(r) == "radius", "a block on a variable knows the variable's kind", shown(r));
    r = ask("fn ring(n = 8, radius = 2) { }\nri|");
    check(first(r) == "ring" && r.items[0].insert == "ring()" && r.items[0].caret == 5 &&
              r.items[0].detail == "(n = 8, radius = 2)",
          "the script's own functions, with their parameters", r.items.empty() ? "" : r.items[0].detail);
    r = ask("fn f(alpha, beta) {\n    al|\n}");
    check(first(r) == "alpha", "parameters inside the body", shown(r));
    r = ask("let g = fn(px) => p|");
    check(first(r) == "px", "parameters of an expression body", shown(r));
    r = ask("let g = fn(px) => 1\nlet h = p|");
    check(first(r) != "px", "...and not after it", shown(r));
    r = ask("for idx in 0..4 {\n    print(id|)\n}");
    check(first(r) == "idx", "a loop variable inside its loop", shown(r));
    r = ask("// sph|");
    check(r.items.empty(), "nothing in a comment", shown(r));
    r = ask("print(\"sph|\")");
    check(r.items.empty(), "nothing in a string", shown(r));
    r = ask("let v = [1, 2, 3]\nprint(v.x|)");
    check(r.items.empty(), "nothing after a dot (swizzles)", shown(r));
    r = ask("let ra|");
    check(r.items.empty(), "nothing where a new name is written", shown(r));
    r = ask("let col = #ff|");
    check(r.items.empty(), "nothing in a #colour", shown(r));

    r = ask("plane { material: matte(checker(#ddd, #555, si|");
    check(first(r) == "size" && r.items[0].insert == "size: ", "a call offers its parameters by name", shown(r));
    check(r.hasSignature && r.signature.label == "checker(a = white, b = black, size = 1)" && r.signature.active == 2,
          "the signature of the call, at the third parameter",
          r.signature.label + " @" + std::to_string(r.signature.active));
    r = ask("marble(scale: 2, |)", true);
    check(!has(r, "scale", 1000) && has(r, "base", 6), "a named argument given is not offered again", shown(r));
    r = ask("marble(scale: |)");
    check(r.hasSignature && r.signature.active >= 0 &&
              r.signature.label.substr(static_cast<std::size_t>(r.signature.params[static_cast<std::size_t>(r.signature.active)].first), 5) == "scale",
          "a named argument is the active parameter", r.signature.label);
    r = ask("sphere([0, 1, 0], |)");
    check(r.hasSignature && r.signature.label.rfind("sphere(center, radius", 0) == 0 && r.signature.active == 1,
          "a kind called like a function", r.signature.label + " @" + std::to_string(r.signature.active));
    r = ask("let x = fbm(p, oc|");
    check(first(r) == "octaves" && r.hasSignature && r.signature.label == "fbm(p, octaves = 5)",
          "built-ins have their parameter names", shown(r) + " / " + r.signature.label);

    if (!lib.empty()) {
        r = ask("import \"stu|\"");
        check(r.inString && first(r) == "studio", "import offers the library's files", shown(r));
        r = ask("import \"studio\"\ncyc|");
        check(first(r) == "cyclorama" && r.items[0].detail.find("width") != std::string::npos,
              "an import's functions, with their parameters", r.items.empty() ? "" : r.items[0].detail);
    }

    // The camera written back: the script's own camera moves, in whatever form it has.
    const glm::dvec3 P(1, 2, 3), T(0, 0.5, -1);
    struct C { const char* src; const char* expect; const char* what; };
    const C cs[] = {
        {"camera { position: [0, 1.5, 5], look_at: [0, 0.5, 0], fov: 40 }",
         "camera { position: [1, 2, 3], look_at: [0, 0.5, -1], fov: 40 }", "a block's position and look_at"},
        {"camera {\n    position: [0, 1.5, 5]\n    look_at: [0, 0.5, 0]\n}",
         "camera {\n    position: [1, 2, 3]\n    look_at: [0, 0.5, -1]\n}", "a block over several lines"},
        {"camera { [0, 1.5, 5], [0, 0.5, 0] }", "camera { [1, 2, 3], [0, 0.5, -1] }", "unnamed values by the kind's order"},
        {"camera([0, 1.5, 5], [0, 0.5, 0], fov: 40)", "camera([1, 2, 3], [0, 0.5, -1], fov: 40)", "a camera called like a function"},
        {"camera { position: [0, 1, 5], fov: 30 }", "camera { position: [1, 2, 3], fov: 30, look_at: [0, 0.5, -1] }",
         "a missing look_at is added"},
        {"camera { }", "camera { position: [1, 2, 3], look_at: [0, 0.5, -1] }", "an empty block gets both"},
        {"camera { position: [0, 1, 5], direction: [0, 0, -1] }",
         "camera { position: [1, 2, 3], direction: [-0.228, -0.342, -0.912] }", "a camera aimed by direction keeps it"},
    };
    for (const C& c : cs) {
        const complete::CameraEdit e = complete::setCamera(c.src, 1, 1, P, T);
        check(e.ok && e.text == c.expect, std::string("camera written: ") + c.what, e.ok ? e.text : e.why);
    }
    complete::CameraEdit e = complete::setCamera("camera { position: [0, 1, 5], look_at: [0, 0, 0] }", 1, 1, P, T, 35.5);
    check(e.ok && e.text == "camera { position: [1, 2, 3], look_at: [0, 0.5, -1], fov: 35.5 }",
          "camera written: a fov is added when given", e.ok ? e.text : e.why);
    const std::string anim = "camera { position: [5 * sin(time * 360), 2, 5], look_at: [0, 0, 0] }";
    e = complete::setCamera(anim, 1, 1, P, T);
    check(!e.ok && e.text == anim && e.why.find("position") != std::string::npos,
          "a computed position is left alone, and said so", e.why);
    e = complete::setCamera("render { width: 640 }\nsphere { }\n", 0, 0, P, T);
    check(e.ok && e.text == "render { width: 640 }\ncamera { position: [1, 2, 3], look_at: [0, 0.5, -1] }\nsphere { }\n",
          "no camera: one is added after render", e.text);
    e = complete::setCamera("sphere { }\ncamera { position: [0, 1, 5] }", 1, 1, P, T);
    check(!e.ok, "a stale place is refused", e.why);
    e = complete::setCamera("camera([0, 1, 5], [0, 0, 0]) { fov: 30 }", 1, 30, P, T);
    check(e.ok && e.text == "camera([1, 2, 3], [0, 0.5, -1]) { fov: 30 }",
          "camera written: found from the block after a call", e.ok ? e.text : e.why);
    e = complete::setCamera("let cam = camera { position: [0, 1, 5] }\ncam { fov: 30 }", 2, 5, P, T);
    check(e.ok && e.text == "let cam = camera { position: [0, 1, 5] }\ncam { fov: 30, position: [1, 2, 3], look_at: [0, 0.5, -1] }",
          "camera written: a changed copy gets its own values", e.ok ? e.text : e.why);
    // Round trip: what is written is where the built camera stands.
    {
        const std::string src = "let h = 2\nsphere { }\ncamera { position: [0, 1.5, 5], look_at: [0, 0.5, 0] }\n";
        Options o;
        const Result r0 = build(src, o);
        e = complete::setCamera(src, r0.camera.line, r0.camera.col, P, T);
        const Result r1 = e.ok ? build(e.text, o) : Result{};
        check(r0.ok && r0.camera.line == 3 && e.ok && r1.ok &&
                  glm::length(glm::dvec3(r1.scene->camera.position) - P) < 1e-4 &&
                  glm::length(r1.camera.target - T) < 1e-4,
              "the camera written is the camera built", e.ok ? "" : e.why);
    }

    // Every name the language knows is documented.
    std::string missing;
    const Vocabulary& v = vocabulary();
    for (const std::vector<std::string>* names : {&v.functions, &v.objects, &v.properties})
        for (const std::string& n : *names)
            if (complete::documentation(n).empty()) missing += " " + n;
    check(missing.empty(), "every kind, property and function has documentation", missing);
}

// The reference (docs/strahl.md, Help -> Strahl Reference): every name the
// language knows has a table row of its own -- the row F1 lands on, found by
// the same rule (DocPanel.hpp) -- and every call a row names still exists.
void reference() {
    std::printf("\nthe reference\n");
    fs::path file;
    for (const fs::path& p : {fs::path("strahl.md"), fs::path("docs/strahl.md"), fs::path("../../../docs/strahl.md")})
        if (fs::is_regular_file(p)) { file = p; break; }
    if (file.empty()) { check(false, "strahl.md is found"); return; }
    std::vector<std::string> lines;
    {
        std::ifstream in(file);
        for (std::string l; std::getline(in, l);) lines.push_back(l);
    }
    const auto defined = [&](const std::string& word) {
        for (const std::string& l : lines)
            if (docpanel::defines(l, word)) return true;
        return false;
    };

    const Vocabulary& v = vocabulary();
    std::string missing;
    for (const std::vector<std::string>* names : {&v.keywords, &v.objects, &v.properties})
        for (const std::string& n : *names)
            if (!defined(n)) missing += " " + n;
    for (const std::string& n : v.functions)
        if (!defined(n + "(")) missing += " " + n + "(";
    Options o;
    Interp in(o);
    std::vector<std::string> values;
    for (const auto& [name, val] : in.globals->vars)
        if (val.t != T::Func && val.t != T::Native) values.push_back(name);
    for (const std::string& n : values)
        if (!defined(n)) missing += " " + n;
    check(missing.empty(), "every keyword, kind, property, function and value has a row (" +
                               std::to_string(v.keywords.size() + v.objects.size() + v.properties.size() +
                                              v.functions.size() + values.size()) + " names)",
          missing);

    // The other way round: a row for a call that is gone sends F1 to a lie.
    // The library's own fns (import "studio") count as known.
    std::vector<std::string> known = v.functions;
    known.insert(known.end(), v.objects.begin(), v.objects.end());
    if (const fs::path lib = examplesDir(); !lib.empty())
        for (const auto& e : fs::directory_iterator(lib.parent_path())) {
            if (e.path().extension() != ".strahl") continue;
            std::ifstream f(e.path());
            for (std::string l; std::getline(f, l);)
                if (l.rfind("fn ", 0) == 0) known.push_back(l.substr(3, l.find('(') - 3));
        }
    std::string stale;
    int calls = 0;
    for (const std::string& l : lines)
        for (const std::string& span : docpanel::definedSpans(l)) {
            std::size_t e = 0;
            while (e < span.size() && (std::isalnum(static_cast<unsigned char>(span[e])) || span[e] == '_')) ++e;
            if (e == 0 || e >= span.size() || span[e] != '(') continue;
            ++calls;
            if (std::find(known.begin(), known.end(), span.substr(0, e)) == known.end()) stale += " " + span;
        }
    check(stale.empty() && calls > 0, "every call the reference describes exists (" + std::to_string(calls) + ")",
          stale);
}

// --- POV-Ray -------------------------------------------------------------------
namespace povray {

struct Files {
    fs::path dir;
    Files() : dir(fs::temp_directory_path() / ("strahlcheck-" + std::to_string(
                      std::chrono::steady_clock::now().time_since_epoch().count()))) { fs::create_directories(dir); }
    ~Files() { std::error_code ec; fs::remove_all(dir, ec); }
    void put(const std::string& name, const std::string& text) { std::ofstream(dir / name, std::ios::binary) << text; }
};

pov::ImportOptions options() {
    pov::ImportOptions o;
    if (const fs::path ex = examplesDir(); !ex.empty()) o.libraryDirs.push_back(ex.parent_path());
    return o;
}

pov::ImportResult import(const std::string& src, const Files& files) {
    return pov::importSource(src, files.dir / "test.pov", options());
}

// What a scene said with Say("name", value): #warning name=value.
const char* kSay = "#macro Say(N, V) #warning concat(N, \"=\", str(V, 0, 5)) #end\n";
std::string said(const pov::ImportResult& r, const std::string& name) {
    for (const std::string& w : r.warnings) {
        const std::size_t at = w.find(": " + name + "=");
        if (at != std::string::npos) return w.substr(at + name.size() + 3);
    }
    return r.ok ? "(nothing)" : "(" + (r.errors.empty() ? std::string("?") : r.errors[0].format()) + ")";
}

Result buildIt(const pov::ImportResult& r) {
    Options o;
    o.libraryDirs = options().libraryDirs;
    return build(r.strahl, o);
}

// Is a point of POV-Ray's world in one of the scene's shapes?
bool inside(const Result& b, glm::vec3 p, bool mirrored = true) {
    if (!b.ok || !b.scene->shapes) return false;
    if (mirrored) p.z = -p.z;
    for (int r : b.scene->shapes->roots)
        if (b.scene->shapes->inside(r, p)) return true;
    return false;
}

} // namespace povray

void povImport() {
    using namespace povray;
    std::printf("\nPOV-Ray scenes\n");
    Files files;

    // Values POV-Ray 3.7 printed for the same lines.
    struct Case { const char* name; const char* src; const char* want; };
    files.put("nums.txt", "\"PCM\", 3,\n<1, 2,3>, -4.5e0,\n7\n");
    const Case values[] = {
        {"precedence", "Say(\"v\", 1 + 2*3 - 4/2)", "5.00000"},
        {"comparisons in parentheses", "Say(\"v\", (2 > 1) + 10*(3 < 2) + 100*(2 <= 2 & 1) + 1000*(0 | !0))", "1101.00000"},
        {"?: in parentheses", "Say(\"v\", (0 ? 7 : 8))", "8.00000"},
        {"vectors without commas", "#declare A = <1 2 3>; Say(\"v\", A.x + 10*A.y + 100*vdot(A, z) + vlength(<3,4,0>))", "326.00000"},
        {"a minus after a vector is another component", "#declare A = <1, -2, 3> - <0, 1, 1>; Say(\"v\", A.y)", "-3.00000"},
        {"a scalar spreads", "#declare A = <1,2,3>*2 + 1; Say(\"v\", A.x*100 + A.y*10 + A.z)", "357.00000"},
        {"#declare in a macro is global, #local is not",
         "#declare G = 1; #macro M() #local G = 5; #declare H = 9; #end M() Say(\"v\", G*10 + H)", "19.00000"},
        {"#declare changes the caller's #local",
         "#macro In() #declare K = 7; #end #macro Out() #local K = 1; In() Say(\"v\", K) #end Out()", "7.00000"},
        {"macro arguments by reference", "#macro Inc(X) #declare X = X + 1; #end #declare N = 4; Inc(N) Inc(N) Say(\"v\", N)", "6.00000"},
        {"a macro is an expression", "#macro Sq(X) (X*X) #end Say(\"v\", Sq(3) + Sq(4))", "25.00000"},
        {"recursion", "#macro Fac(N) #if (N < 2) #local R = 1; #else #local R = N*Fac(N-1); #end R #end Say(\"v\", Fac(6))", "720.00000"},
        {"#while and #break", "#declare I = 0; #while (1) #declare I = I + 1; #if (I = 7) #break #end #end Say(\"v\", I)", "7.00000"},
        {"#for counts both ends", "#declare S = 0; #for (I, 1, 10, 3) #declare S = S*10 + I; #end Say(\"v\", S)", "1480.00000"},
        {"#switch falls through",
         "#declare R = 0; #switch (2) #case (1) #declare R = R + 1; #break #case (2) #declare R = R + 10; "
         "#range (3, 5) #declare R = R + 100; #break #else #declare R = R + 1000; #end Say(\"v\", R)", "110.00000"},
        {"#if inside what is skipped", "#if (0) #if (1) Say(\"v\", 1) #else Say(\"v\", 2) #end #else Say(\"v\", 3) #end", "3.00000"},
        {"#ifdef and #undef", "#declare A = 1; #undef A #ifdef (A) Say(\"v\", 1) #else Say(\"v\", 2) #end", "2.00000"},
        {"arrays", "#declare A = array[2][3] { {1,2,3}, {4,5,6} } Say(\"v\", A[1][2]*100 + dimension_size(A,2)*10 + dimensions(A))", "632.00000"},
        {"strings", "Say(\"v\", strlen(concat(\"ab\", chr(67), str(1.5,0,1))) + strcmp(\"a\", \"a\") + val(\"2.5\") + asc(\"A\"))", "73.50000"},
        {"vstr", "Say(\"v\", strlen(vstr(3, <1, 2.5, 3>, \",\", 0, 1)) + val(substr(vstr(2, <7, 8>, \"\", 0, 0), 2, 1)))", "19.00000"},
        {"a colour is a vector", "#declare C = color rgb <1,0.5,0.2> filter 0.3; Say(\"v\", C.green*10 + C.filter)", "5.30000"},
        {"rand(seed(42))", "#declare R = seed(42); Say(\"v\", rand(R) + 10*rand(R))", "4.02338"},
        {"rand(seed(0)), the second", "#declare R = seed(0); #declare D = rand(R); Say(\"v\", rand(R))", "0.46656"},
        {"vrotate", "#declare V = vrotate(<1,0,0>, <0,90,0>); Say(\"v\", V.x + 10*V.y - V.z)", "1.00000"},
        {"vaxis_rotate", "#declare V = vaxis_rotate(<1,0,0>, y, 90); Say(\"v\", V.z)", "-1.00000"},
        {"functions", "#declare F = function(x, y) { pow(x, 2) + select(y, 10, 20, 30) } Say(\"v\", F(3, 0) + F(1, -1))", "40.00000"},
        {"a spline", "#declare S = spline { linear_spline 0, <0,0,0> 1, <2,4,6> } #declare V = S(0.25); Say(\"v\", V.x + V.y + V.z)", "3.00000"},
        {"trace()", "#declare N = <0,0,0>; #declare O = sphere { <1,0,0>, 2 } #declare P = trace(O, <1,9,0>, -y, N); "
                    "Say(\"v\", P.y*100 + N.y*10 + inside(O, <1,1,1>))", "211.00000"},
        {"max_extent()", "#declare O = box { -1, 1 scale <2,3,1> translate x } #declare E = max_extent(O); Say(\"v\", E.x*10 + E.y)", "33.00000"},
        {"an array filled right after it", "#declare A = array[3] #declare I = 0; #while (I < 3) #declare A[I] = I*2; #declare I = I + 1; #end "
                                           "Say(\"v\", A[2]*10 + A[1])", "42.00000"},
        {"#read", "#fopen F \"nums.txt\" read #read (F, T, N, V, X) #while (defined(F)) #read (F, Y) #end "
                  "Say(\"v\", N + V.y*10 + X + Y*100 + strlen(T))", "721.50000"},
        {"trace() down the edge two triangles share",
         "#declare O = mesh { triangle { <0,1,0>, <2,1,0>, <0,1,2> } triangle { <2,1,0>, <2,1,2>, <0,1,2> } } "
         "#declare P = trace(O, <1,5,1>, -y); Say(\"v\", P.y)", "1.00000"},
        {"a pigment asked for its colour",
         "#declare P = function { pigment { gradient x color_map { [0 rgb 0] [1 rgb <1,0.5,0>] } } } "
         "#declare C = P(0.5, 0, 0); Say(\"v\", C.red*10 + C.green)", "5.25000"},
    };
    for (const Case& c : values) {
        const pov::ImportResult r = import(std::string("#version 3.7;\n") + kSay + c.src + "\n", files);
        const std::string got = said(r, "v");
        check(got == c.want, c.name, got == c.want ? "" : got + ", POV-Ray says " + c.want);
    }

    // Include files: found whatever their case, and wherever they stand.
    files.put("Middle.inc", "<0, 1, 2>, Size pigment { rgb 1 }");
    files.put("deep.inc", "#declare Size = 0.5; #include \"middle2.inc\"");
    files.put("middle2.inc", "#declare Twice = Size*2;");
    pov::ImportResult r = import(std::string(kSay) + "#include \"deep.inc\" sphere { #include \"middle.INC\" translate x*Twice }", files);
    Result b = buildIt(r);
    check(r.ok && r.files.size() == 4 && inside(b, {1, 1, 2}) && inside(b, {1, 1.45f, 2}) && !inside(b, {1, 1.55f, 2}) &&
              !inside(b, {1, 1, 2}, false),
          "an include in the middle of an object, another in an include",
          r.ok ? (b.ok ? std::to_string(r.files.size()) + " files" : b.errors[0].format()) : r.errors[0].format());

    // Where things end up: POV-Ray's axes, the mirror, its order of rotations.
    r = import("#version 3.7; box { <-1,-1,-1>, <1,1,1> scale <3,1,0.5> rotate <0,30,90> translate <5,0,2> }", files);
    b = buildIt(r);
    {
        // The box's own (2.8, 0.9, 0.4), through the same transforms by hand.
        const glm::dvec3 q(2.8, 0.9, 0.4);
        const double c = std::cos(glm::radians(30.0)), sn = std::sin(glm::radians(30.0));
        const glm::dvec3 ry(q.x * c + q.z * sn, q.y, -q.x * sn + q.z * c);   // about y, then about z
        const glm::dvec3 rz(-ry.y, ry.x, ry.z);
        const glm::vec3 at(rz + glm::dvec3(5, 0, 2));
        const glm::dvec3 q2(3.1, 0.9, 0.4);
        const glm::dvec3 ry2(q2.x * c + q2.z * sn, q2.y, -q2.x * sn + q2.z * c);
        const glm::vec3 out(glm::dvec3(-ry2.y, ry2.x, ry2.z) + glm::dvec3(5, 0, 2));
        check(r.ok && inside(b, at) && !inside(b, out), "scale, rotate and translate in POV-Ray's axes");
    }
    r = import("#version 3.7; camera { location <0,1,-5> right -x*1.33 up y direction z } sphere { <0,0,3>, 1 }", files);
    b = buildIt(r);
    check(r.ok && inside(b, {0, 0, 3}, false) && !inside(b, {0, 0, 3}),
          "right -x: the scene is right-handed already and stays as it is");
    r = import("#version 3.7; difference { sphere { 0, 1 } box { <0,-2,-2>, <2,2,2> } translate <0,0,4> }"
               "intersection { box { -1, 1 } sphere { 0, 1.2 inverse } translate <9,0,0> }", files);
    b = buildIt(r);
    check(r.ok && inside(b, {-0.5f, 0, 4}) && !inside(b, {0.5f, 0, 4}) && inside(b, {9.9f, 0.9f, 0.9f}) && !inside(b, {9, 0, 0}),
          "difference, and an inverse sphere in an intersection");
    r = import("#version 3.7; sphere { 0, 1 clipped_by { plane { y, 0 } } }", files);
    b = buildIt(r);
    {
        pathtrace::ShapeHit h;
        const bool hit = b.ok && b.scene->shapes && b.scene->shapes->closest(b.scene->shapes->roots[0], {0.2f, 5, 0}, {0, -1, 0},
                                                                             1e-4f, 1e9f, h);
        check(hit && std::fabs(h.t - 5.9798f) < 1e-3f, "clipped_by leaves it open", hit ? num(h.t) : "missed");
    }

    // Colours: linear from 3.7 on, as shown on the screen before.
    const auto colourAt = [&](const std::string& src, glm::vec3 p) {
        const pov::ImportResult ir = import(src, files);
        const Result br = buildIt(ir);
        if (!br.ok || !br.scene->shapes) return glm::vec3(-1.0f);
        const pathtrace::ShapeNode& node = br.scene->shapes->nodes[static_cast<std::size_t>(br.scene->shapes->roots[0])];
        const pathtrace::Material& m = br.scene->materials[static_cast<std::size_t>(node.material)];
        p.z = -p.z;
        return m.colorFn ? m.colorFn->eval(glm::vec3(node.toPattern * glm::vec4(p, 1.0f))) : m.albedo;
    };
    glm::vec3 c = colourAt("#version 3.7; global_settings { assumed_gamma 1 } box { 0, 4 pigment { checker rgb 1 rgb 0.4 } finish { diffuse 1 ambient 0 } }",
                           {1.5f, 0.5f, 0.5f});
    check(std::fabs(c.x - 0.6652f) < 0.01f && c.x == c.y, "0.4 of linear light is sRGB 0.665", num(c.x));
    c = colourAt("#version 3.1; box { 0, 4 pigment { checker rgb 1 rgb 0.4 } finish { diffuse 1 ambient 0 } }", {1.5f, 0.5f, 0.5f});
    check(std::fabs(c.x - 0.4f) < 0.01f && c.x == c.y, "and 0.4 in an older scene is sRGB 0.4", num(c.x));
    c = colourAt("#version 3.1; box { 0, 4 pigment { gradient y color_map { [0 rgb 0] [0.5 rgb <1,0,0>] [1 rgb <0,0,1>] } scale 4 }"
                 " finish { diffuse 1 ambient 0 } }", {0.5f, 3.0f, 0.5f});
    check(std::fabs(c.x - 0.5f) < 0.01f && std::fabs(c.z - 0.5f) < 0.01f, "a colour map, half way", num(c.x) + ", " + num(c.z));
    c = colourAt("#version 3.1; box { 0, 4 texture { pigment { rgb <0,0,1> } finish { diffuse 1 ambient 0 } } "
                 "texture { pigment { rgbt <1,0,0,0.25> } finish { diffuse 1 ambient 0 } } }", {0.5f, 0.5f, 0.5f});
    check(std::fabs(c.x - 0.75f) < 0.02f && std::fabs(c.z - 0.25f) < 0.02f, "a layer a quarter clear over another",
          num(c.x) + ", " + num(c.z));
    c = colourAt("#version 3.1; box { 0, 4 pigment { checker rgb 1 rgb 0 scale 2 translate x } finish { diffuse 1 ambient 0 } translate <0,0,2> }",
                 {0.5f, 0.5f, 2.5f});
    const glm::vec3 c2 = colourAt("#version 3.1; box { 0, 4 pigment { checker rgb 1 rgb 0 scale 2 translate x } finish { diffuse 1 ambient 0 } translate <0,0,2> }",
                                  {1.5f, 0.5f, 2.5f});
    check(std::fabs(c.x) < 0.01f && std::fabs(c2.x - 1.0f) < 0.01f, "a pattern's own transforms, and the object's after it",
          num(c.x) + ", " + num(c2.x));
    const glm::vec3 s0 = colourAt("#version 3.1; box { -4, 4 pigment { square rgb <1,0,0> rgb <0,1,0> rgb <0,0,1> rgb 1 } finish { diffuse 1 ambient 0 } }", {0.5f, 4, -0.5f});
    const glm::vec3 s1 = colourAt("#version 3.1; box { -4, 4 pigment { triangular rgb 0, rgb <1,0,0> rgb <0,1,0>, rgb <0,0,1> rgb 1 rgb 0.5 } finish { diffuse 1 ambient 0 } }", {0.2f, 4, 0.2f});
    check(glm::length(s0 - glm::vec3(0, 0, 1)) < 0.01f && glm::length(s1 - glm::vec3(0, 1, 0)) < 0.01f,
          "square and triangular: which of them is where", num(s0.z) + ", " + num(s1.y));

    // Everything else a scene may hold, in one: it builds.
    files.put("grey.pgm", "P5\n2 2\n255\n" + std::string("\x10\x55\xaa\xff"));
    r = import(R"(#version 3.7;
        global_settings { assumed_gamma 1 max_trace_level 8 radiosity { count 20 } }
        #default { finish { ambient 0 diffuse 0.8 } }
        camera { orthographic location <0,3,-9> look_at 0 right 8*x up 6*y }
        sky_sphere { pigment { gradient y color_map { [0 rgb 0.8] [1 rgb <0.2,0.4,0.9>] } } pigment { bozo color_map { [0 rgbt 1] [1 rgbt <1,1,1,0.5>] } scale 0.2 } }
        fog { distance 80 rgb 0.7 }
        light_source { <3,9,-4> rgb 1 spotlight radius 10 falloff 25 point_at 0 fade_distance 8 fade_power 2 }
        light_source { 0 rgb 0.5 shadowless looks_like { sphere { 0, 0.1 pigment { rgb 1 } finish { emission 1 } } } translate <-2,4,0> }
        #declare T = texture { pigment { marble turbulence 0.6 color_map { [0 rgb 1] [1 rgb <0.3,0.2,0.1>] } } normal { bumps 0.4 scale 0.1 } finish { specular 0.5 roughness 0.02 } }
        #declare F = function(x,y,z) { x*x + y*y + z*z - 1 + 0.2*sin(x*9) }
        superellipsoid { <0.3,0.3> texture { T } translate <-3,0,0> }
        blob { threshold 0.5 sphere { 0, 1, 1 } cylinder { 0, y, 0.5, 1 } pigment { wood } translate <-1,0,0> }
        lathe { cubic_spline 5, <0.2,-1>, <0.5,0>, <0.7,0.5>, <0.3,1>, <0.2,1.4> texture { T } translate <1,0,0> }
        sor { 4, <0.4,-1>, <0.5,0>, <0.3,1>, <0.2,1.2> pigment { rgb 1 } translate <2.5,0,0> }
        prism { linear_sweep linear_spline 0, 1, 4, <0,0>, <1,0>, <0.5,1>, <0,0> pigment { brick } translate <3,0,0> }
        sphere_sweep { b_spline 5, <-1,0,0>,0.2, <0,0,0>,0.3, <1,1,0>,0.2, <2,0,0>,0.1, <3,0,0>,0.2 pigment { rgb <1,0,0> } }
        quadric { <1,0.5,1>, <0,0,0>, <0,0,0>, -1 pigment { hexagon } translate <0,0,4> }
        isosurface { function { F(x,y,z) } contained_by { box { -1.5, 1.5 } } max_gradient 6 pigment { granite } translate <3,0,4> }
        torus { 1, 0.3 pigment { image_map { pgm "grey.pgm" } } normal { wrinkles } rotate x*90 translate <-3,0,4> }
        mesh { triangle { <0,0,0>, <1,0,0>, <0,1,0> } smooth_triangle { 0, y, x, y, z, y } pigment { agate } }
        mesh2 { vertex_vectors { 3, <0,0,0>, <1,0,0>, <0,0,1> } face_indices { 1, <0,1,2> } pigment { rgb 1 } }
        height_field { pgm "grey.pgm" water_level 0.1 scale 2 pigment { slope y color_map { [0 rgb 0] [1 rgb 1] } } translate <0,-2,0> }
        height_field { function 20, 20 { x*y } smooth pigment { rgb 1 } translate <0,-3,0> }
        parametric { function { sin(u)*cos(v) } function { sin(u)*sin(v) } function { cos(u) } <0,0>, <pi,2*pi> contained_by { box { -1.1, 1.1 } } pigment { rgb 1 } }
        bicubic_patch { type 1 u_steps 3 v_steps 3 <0,0,0> <1,0,0> <2,0,0> <3,0,0> <0,0,1> <1,1,1> <2,1,1> <3,0,1> <0,0,2> <1,1,2> <2,1,2> <3,0,2> <0,0,3> <1,0,3> <2,0,3> <3,0,3> pigment { rgb 1 } }
        sphere { 0, 1 pigment { rgbf <0.9,1,0.9,0.9> } finish { reflection { 0.05, 1 fresnel } conserve_energy } interior { ior 1.5 fade_distance 1 fade_power 1001 fade_color <0.9,1,0.9> } translate <0,0,-3> }
        union { sphere { 0, 1 } box { 0, 1 } texture { pigment_pattern { crackle } texture_map { [0 T] [1 pigment { leopard }] } } no_shadow }
        plane { y, -3 pigment { radial frequency 8 } normal { average normal_map { [1 ripples] [1 waves 0.3] } } }
    )", files);
    b = buildIt(r);
    check(r.ok && b.ok && b.scene->shapes && !b.scene->instances.empty() && b.scene->lamps.size() == 2,
          "a scene of every kind of object builds",
          !r.ok ? r.errors[0].format() : !b.ok ? b.errors[0].format()
              : std::to_string(r.objects) + " objects, " + std::to_string(r.lights) + " lights, " +
                std::to_string(b.functions) + " functions, " + std::to_string(r.warnings.size()) + " notes");
    for (const std::string& w : r.warnings) std::printf("      note: %s\n", w.c_str());

    // MegaPOV, the POV-Ray 3.1 of its day with more in it.
    r = import(std::string("#version unofficial MegaPov 0.7;\n") + kSay + R"(
        $P = pigment { gradient x color_map { [0 rgb 0] [1 rgb 1] } }
        #macro Grey(C) C.x*0.5 + C.y*0.5 #end
        #macro M(A, P) %V = A * 2; %V = V + 1; Say("local", V + Grey(eval_pigment(P, <0.25,0,0>)) * 100) #end
        %V = 7; M(5) Say("outer", V)
        sphere { 0, 1 pigment { P } finish { reflection_type 1 } interior { ior 1.4 } })", files);
    check(said(r, "local") == "23.62500" && said(r, "outer") == "7.00000" && buildIt(r).ok,
          "MegaPOV: $ and %, eval_pigment(), a value left out that a name outside stands for", said(r, "local") + ", " + said(r, "outer"));

    // Thousands of copies: one mesh, a table of where they stand.
    r = [&] {
        pov::ImportOptions o = options();
        o.dataName = "copies_data";
        return pov::importSource("#version 3.7; #declare T = mesh { triangle { 0, x, y } triangle { 0, y, z } pigment { rgb 1 } }\n"
                                 "#declare B = sphere { 0, 0.4 }\n#declare I = 0;\n"
                                 "#while (I < 3000) union { object { T rotate y*I translate <I,0,0> } object { B scale 2 } translate <0,0,I> } #declare I = I + 1; #end",
                                 files.dir / "test.pov", o);
    }();
    {
        Options o;
        o.libraryDirs = options().libraryDirs;
        o.files.emplace_back("copies_data.strahl", r.data);
        b = build(r.strahl, o);
        check(r.ok && b.ok && b.scene->meshes.size() == 1 && b.scene->instances.size() == 3000 &&
                  b.scene->shapes->roots.size() == 3000 && inside(b, {0, 0, 2999.7f}) && r.strahl.size() < 4000 && r.data.size() > 100000,
              "copies share their mesh and stand in a table beside the script",
              !r.ok ? r.errors[0].format() : !b.ok ? b.errors[0].format()
                  : std::to_string(b.scene->meshes.size()) + " meshes, " + std::to_string(b.scene->instances.size()) + " copies, script " +
                    std::to_string(r.strahl.size()) + " bytes");
    }

    // A picture's alpha is clear; what is given after a layered texture is its
    // top layer's; a height field has its zeros too.
    {
        const unsigned char px[] = {255, 0, 0, 255, 0, 255, 0, 0};
        stbi_write_png((files.dir / "half.png").string().c_str(), 2, 1, 4, px, 8);
        r = import("#version 3.7; global_settings { assumed_gamma 1 } box { 0, 1 pigment { image_map { png \"half.png\" } } }", files);
        b = buildIt(r);
        const pathtrace::ShapeNode* n = b.ok && b.scene->shapes ? &b.scene->shapes->nodes[static_cast<std::size_t>(b.scene->shapes->roots[0])] : nullptr;
        const pathtrace::Material* m = n ? &b.scene->materials[static_cast<std::size_t>(n->material)] : nullptr;
        const float left = m && m->opacityFn ? m->opacityFn->eval(glm::vec3(0.25f, 0.5f, 0)).x : -1.0f;
        const float right = m && m->opacityFn ? m->opacityFn->eval(glm::vec3(0.75f, 0.5f, 0)).x : -1.0f;
        check(left == 1.0f && right == 0.0f, "an image map's alpha", num(left) + ", " + num(right));
        const unsigned char low[] = {0, 0, 0, 0, 0, 0, 255, 255, 255};
        stbi_write_png((files.dir / "low.png").string().c_str(), 3, 3, 1, low, 3);
        r = import("#version 3.7; height_field { png \"low.png\" }", files);
        b = buildIt(r);
        check(b.ok && b.scene->triangleCount() == 128, "a height field's cells at height 0 are there",
              b.ok ? std::to_string(b.scene->triangleCount()) : "does not build");
    }
    c = colourAt("#version 3.1; #declare L = texture { pigment { rgb <0,0,1> } finish { ambient 0 diffuse 0.5 } } "
                 "texture { pigment { rgbt <1,0,0,0.5> } finish { ambient 0 diffuse 0.5 } } box { 0, 4 texture { L } finish { ambient 0 diffuse 1 } }",
                 {0.5f, 0.5f, 0.5f});
    check(std::fabs(c.x - 0.5f) < 0.02f && std::fabs(c.z - 0.25f) < 0.02f, "a finish given after a layered texture is the top layer's",
          num(c.x) + ", " + num(c.z));

    // Textures of all patterns: every one builds into a function.
    std::string all = "#version 3.7;\n";
    int n = 0;
    for (const char* p : {"agate", "boxed", "bozo", "bumps", "cells", "crackle", "cylindrical", "dents", "gradient x", "granite",
                          "leopard", "marble", "onion", "planar", "quilted", "radial", "ripples", "spherical", "spiral1 3",
                          "spiral2 5", "spotted", "waves", "wood", "wrinkles", "tiling 3", "pavement", "square", "triangular"})
        all += "sphere { x*" + std::to_string(n++) + ", 0.4 pigment { " + p + " color_map { [0 rgb 0] [1 rgb 1] } } normal { " + p + " 0.3 } }\n";
    r = import(all, files);
    b = buildIt(r);
    check(r.ok && b.ok && static_cast<int>(b.scene->shapes->roots.size()) == n, std::to_string(n) + " patterns build",
          !r.ok ? r.errors[0].format() : !b.ok ? b.errors[0].format() : std::to_string(b.functions) + " functions");
    for (const std::string& w : r.warnings) std::printf("      note: %s\n", w.c_str());

    // What is wrong is said, where it is.
    files.put("bad.inc", "#declare A = 1;\n#declare B = A +* 2;\n");
    r = import("sphere { 0, 1 }\n#include \"bad.inc\"\n", files);
    check(!r.ok && !r.errors.empty() && r.errors[0].line == 2 && r.errors[0].file.find("bad.inc") != std::string::npos,
          "an error in an include names the include and its line", r.ok ? "no error" : r.errors[0].format());
    r = import("#include \"nowhere.inc\" sphere { 0, 1 } object { Tree scale 2 } Forest(1, 2) union { Forest(3) box { 0, 1 } }", files);
    b = buildIt(r);
    check(r.ok && !r.warnings.empty() && r.warnings[0].find("nowhere.inc") != std::string::npos && b.ok &&
              b.scene->shapes->roots.size() == 2,
          "a scene whose include is missing comes without what it declares", r.ok ? r.warnings[0] : r.errors[0].format());
    r = import("#include \"nowhere.inc\" sphere { 0, Size }", files);
    check(!r.ok && r.errors[0].message.find("Size") != std::string::npos && r.errors[0].message.find("nowhere.inc") != std::string::npos,
          "...and where that will not do, the include is named", r.ok ? "no error" : r.errors[0].message);
    r = import("#error \"stop here\"", files);
    check(!r.ok && r.errors[0].message.find("stop here") != std::string::npos, "#error stops the import");
    r = import("#macro A() A() #end A()", files);
    check(!r.ok, "a macro that calls itself for ever is stopped", r.ok ? "no error" : r.errors[0].message);
    {
        pov::ImportOptions o = options();
        int asked = 0;
        o.cancelled = [&] { return ++asked > 3; };
        r = pov::importSource("#while (1) #end", files.dir / "test.pov", o);
        check(!r.ok, "a loop without end can be cancelled", r.ok ? "no error" : r.errors[0].message);
    }

    // An include on its own is a library for other scripts.
    files.put("things.inc", "#declare Red = texture { pigment { rgb <1,0,0> } }\n#declare Ball = sphere { 0, 1 texture { Red } }\n");
    r = pov::importFile(files.dir / "things.inc", options());
    files.put("things.strahl", r.strahl);
    files.put("main.strahl", "import \"things\"\nBall { translate: [3, 0, 0] }\nsphere { radius: 0.5, material: Red }\n");
    {
        Options o;
        o.libraryDirs = options().libraryDirs;
        const Result m = buildFile(files.dir / "main.strahl", o);
        check(r.ok && m.ok && m.scene->shapes->roots.size() == 2, "an include file imported on its own is a library",
              !r.ok ? r.errors[0].format() : !m.ok ? m.errors[0].format() : "");
    }

    // Through a file: every line of it, from a .pov saved on Windows.
    std::string crlf = "#version 3.7;\n// a comment\n/* and\n another */\nsphere {\n  0, 1\n}\n";
    for (std::size_t at = 0; (at = crlf.find('\n', at)) != std::string::npos; at += 2) crlf.insert(at, "\r");
    files.put("crlf.pov", crlf);
    r = pov::importFile(files.dir / "crlf.pov", options());
    check(r.ok && buildIt(r).ok, "Windows line ends and comments", r.ok ? "" : r.errors[0].format());
}

void examples(const fs::path& outDir) {
    std::printf("\nthe examples\n");
    const fs::path dir = examplesDir();
    if (dir.empty()) { check(false, "the examples folder is found"); return; }
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(dir))
        if (e.path().extension() == ".strahl") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    check(!files.empty(), "there are examples", dir.string());
    for (const auto& e : fs::directory_iterator(dir)) {
        if (e.path().extension() != ".pov") continue;
        // A POV-Ray scene: as the script it becomes.
        pov::ImportOptions io;
        io.libraryDirs.push_back(dir.parent_path());
        const pov::ImportResult ir = pov::importFile(e.path(), io);
        check(ir.ok, e.path().filename().string() + " imports",
              ir.ok ? std::to_string(ir.objects) + " objects, " + std::to_string(ir.files.size()) + " files, " +
                          std::to_string(ir.warnings.size()) + " notes"
                    : ir.errors[0].format());
        if (!ir.ok) continue;
        Options o;
        o.libraryDirs = io.libraryDirs;
        const Result r = build(ir.strahl, o);
        check(r.ok, "...and builds", r.ok ? std::to_string(r.shapes) + " shapes" : r.errors[0].format());
    }
    for (const fs::path& f : files) {
        Options o;
        o.libraryDirs.push_back(dir.parent_path());
        Result r = buildFile(f, o);
        check(r.ok, f.filename().string() + " builds",
              r.ok ? std::to_string(r.shapes) + " shapes, " + std::to_string(r.triangles) + " triangles, " +
                         std::to_string(r.functions) + " functions, " + num(r.seconds) + "s"
                   : r.errors[0].format());
        if (!r.ok || outDir.empty()) continue;
        pathtrace::Settings s = r.settings;
        const float aspect = static_cast<float>(s.width) / static_cast<float>(s.height);
        s.height = 180;
        s.width = static_cast<int>(180 * aspect);
        s.samples = 24;
        pathtrace::Job job;
        job.start(r.scene, s);
        while (job.running()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::vector<unsigned char> px;
        job.snapshotLdr(px);
        const fs::path png = outDir / ("strahl-" + f.stem().string() + ".png");
        stbi_write_png(png.string().c_str(), s.width, s.height, 4, px.data(), s.width * 4);
        std::printf("      wrote %s (%.1fs)\n", png.string().c_str(), job.elapsedSeconds());
    }
}

} // namespace

int main(int argc, char** argv) {
    const fs::path outDir = argc > 1 ? fs::path(argv[1]) : fs::path();
    if (!outDir.empty()) fs::create_directories(outDir);
    std::printf("strahlcheck\n");
    language();
    emission();
    compiler();
    shapes();
    prints();
    furnace();
    errors();
    completion();
    reference();
    povImport();
    examples(outDir);
    std::printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "passed", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
