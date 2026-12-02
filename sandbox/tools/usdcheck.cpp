// usdcheck -- USD in and out (Usd.hpp, UsdLayer.hpp).
//
// What a USD file says is spread over several layers of indirection: the text
// or the crate encoding, the layer stack, the arcs between prims, the binding
// from a mesh to a material and from the material to its maps. Each of them can
// be wrong while the model still "loads" -- a reference not followed is a prim
// missing, a quaternion read in the wrong order is a part turned, a V not
// flipped is a texture upside down. So each is measured on its own: the
// lexer's corners, both encodings written and read back field for field, LZ4
// and the integer coding against random data, composition (sublayers,
// references, payloads, variants, inherits, a binding inside a referenced
// asset) in files held in memory, every xform op and primitive shape by where
// its corners land, Z-up and centimetres turned into Fitzel's metres, and an
// export written as .usda, .usdc and .usdz and loaded again -- triangles,
// bounds, materials and maps. No GL.
//
//   build/linux/bin/usdcheck                    the checks
//   build/linux/bin/usdcheck model.usdz ...     what the reader makes of files
//   build/linux/bin/usdcheck --usda in out.usda one layer as text (like usdcat)
//   build/linux/bin/usdcheck --usdc in out.usdc one layer as crate
//   build/linux/bin/usdcheck --same a b         two files hold the same layer
//   build/linux/bin/usdcheck --summary f...     usdoracle.py's summary line
//   build/linux/bin/usdcheck --pose f s...      a skinned model posed at s seconds,
//                                               as usdoracle.py's pose prints UsdSkel's
//   build/linux/bin/usdcheck --rigged f...      which files the Retarget window lists
//                                               as characters, and how long it takes
//
// Files that OpenUSD itself wrote and read are the other half of the test:
// sandbox/tools/usdoracle.py runs inside Blender's Python, which carries pxr.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <tuple>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <fitzel/world/Model.hpp>
#include <fitzel/world/Usd.hpp>
#include <fitzel/world/UsdLayer.hpp>

#include "miniz.h"

#include "../../engine/src/world/usd/UsdCrate.hpp"

namespace {

using namespace fitzel;
using namespace fitzel::usd;

int failures = 0;
void check(bool ok, const std::string& what, const std::string& detail = {}) {
    std::printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what.c_str(), detail.empty() ? "" : "  -- ", detail.c_str());
    if (!ok) ++failures;
}
std::string num(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}
bool near(double a, double b, double eps = 1e-4) { return std::abs(a - b) <= eps * std::max(1.0, std::abs(b)); }

// --- Layers compared field by field ------------------------------------------------

bool sameValue(const Value& a, const Value& b, std::string& why) {
    if (a.kind != b.kind) { why = "kind " + std::to_string(int(a.kind)) + " vs " + std::to_string(int(b.kind)); return false; }
    if (a.num.size() != b.num.size()) { why = "number count"; return false; }
    for (std::size_t i = 0; i < a.num.size(); ++i)
        if (!(a.num[i] == b.num[i] || near(a.num[i], b.num[i], 1e-6) || (std::isnan(a.num[i]) && std::isnan(b.num[i])))) {
            why = "number " + std::to_string(i) + ": " + num(a.num[i]) + " vs " + num(b.num[i]);
            return false;
        }
    if (a.str != b.str) { why = "strings"; return false; }
    if (a.kind == Value::Kind::Number && a.array != b.array) { why = "array flag"; return false; }
    if (a.more && b.more) {
        const auto& x = *a.more;
        const auto& y = *b.more;
        if (x.dict.size() != y.dict.size()) { why = "dict size"; return false; }
        for (std::size_t i = 0; i < x.dict.size(); ++i) {
            // dictionaries may come back in another order
            const auto it = std::find_if(y.dict.begin(), y.dict.end(), [&](auto& e) { return e.first == x.dict[i].first; });
            if (it == y.dict.end() || !sameValue(x.dict[i].second, it->second, why)) { why = "dict " + x.dict[i].first + ": " + why; return false; }
        }
        if (x.op.explicitItems != y.op.explicitItems || x.op.prepended != y.op.prepended || x.op.appended != y.op.appended ||
            x.op.deleted != y.op.deleted || x.op.added != y.op.added || x.op.isExplicit != y.op.isExplicit) {
            why = "list op";
            return false;
        }
        const auto sameRefs = [](const std::vector<Reference>& p, const std::vector<Reference>& q) {
            if (p.size() != q.size()) return false;
            for (std::size_t i = 0; i < p.size(); ++i)
                if (!(p[i] == q[i]) || p[i].offset != q[i].offset || p[i].scale != q[i].scale) return false;
            return true;
        };
        if (!sameRefs(x.refs.explicitItems, y.refs.explicitItems) || !sameRefs(x.refs.prepended, y.refs.prepended) ||
            !sameRefs(x.refs.appended, y.refs.appended)) {
            why = "references";
            return false;
        }
        if (x.samples.size() != y.samples.size()) { why = "sample count"; return false; }
        for (std::size_t i = 0; i < x.samples.size(); ++i)
            if (x.samples[i].first != y.samples[i].first || !sameValue(x.samples[i].second, y.samples[i].second, why)) {
                why = "sample " + std::to_string(i) + ": " + why;
                return false;
            }
    } else if (bool(a.more) != bool(b.more)) {
        why = "nested value";
        return false;
    }
    return true;
}

// A field that only restates its fallback: OpenUSD's text parser writes some
// of these down on one path and not on another.
bool fallback(const std::string& name, const Value& v) {
    return (name == "custom" && v.number() == 0.0) || (name == "variability" && v.text() == "varying") ||
           (name == "specifier" && v.text() == "over");
}
std::size_t significant(const Spec& s) {
    std::size_t n = 0;
    for (const auto& [name, v] : s.fields) n += fallback(name, v) ? 0 : 1;
    return n;
}

// Every spec and field of `a` in `b` and the other way round.
bool sameLayer(const Layer& a, const Layer& b, std::string& why) {
    if (a.specs.size() != b.specs.size()) {
        why = std::to_string(a.specs.size()) + " specs vs " + std::to_string(b.specs.size());
        for (const auto& [p, s] : a.specs) if (!b.spec(p)) { why += ", missing " + p; break; }
        for (const auto& [p, s] : b.specs) if (!a.spec(p)) { why += ", extra " + p; break; }
        return false;
    }
    for (const auto& [path, s] : a.specs) {
        const Spec* t = b.spec(path);
        if (!t) { why = "missing " + path; return false; }
        if (s.type != t->type) { why = path + " spec type"; return false; }
        for (const auto& [name, v] : s.fields) {
            if (fallback(name, v)) continue;
            const Value* w = t->get(name);
            if (!w) { why = path + " lost " + name; return false; }
            std::string sub;
            // The order of a prim's properties means nothing (OpenUSD's text
            // writer sorts them, its crate keeps them as authored).
            if (name == "properties" || name == "variantChildren") {
                std::vector<std::string> x = v.str, y = w->str;
                std::sort(x.begin(), x.end());
                std::sort(y.begin(), y.end());
                if (x != y) { why = path + "." + name + " differ"; return false; }
                continue;
            }
            if (!sameValue(v, *w, sub)) { why = path + "." + name + ": " + sub; return false; }
        }
        if (significant(s) != significant(*t)) {
            why = path + " field count:";
            for (const auto& f : s.fields) why += " " + f.first;
            why += " vs";
            for (const auto& f : t->fields) why += " " + f.first;
            return false;
        }
    }
    return true;
}

// --- A layer with a bit of everything --------------------------------------------

const char* kEverything = R"USDA(#usda 1.0
(
    defaultPrim = "World"
    doc = """A "test" layer
with two lines"""
    metersPerUnit = 0.01
    upAxis = "Z"
    customLayerData = {
        string creator = "usdcheck"
        int[] numbers = [1, 2, 3]
        dictionary nested = {
            double pi = 3.14159
        }
    }
)

# a comment
def Xform "World" (
    kind = "assembly"
    prepend apiSchemas = ["GeomModelAPI"]
    variants = {
        string look = "red"
    }
    prepend variantSets = "look"
)
{
    double3 xformOp:translate = (1, 2.5, -3)   // trailing comment
    float3 xformOp:rotateXYZ = (0, 90, 0)
    float3 xformOp:scale.timeSamples = {
        0: (1, 1, 1),
        12.5: (2, 2, 2),
    }
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ", "xformOp:scale"]
    quatf xformOp:orient = (0.7071068, 0, 0.7071068, 0)
    matrix4d xformOp:transform = ( (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (10, 20, 30, 1) )
    custom string note = "esc\"aped\\n"
    asset tex = @./textures/a b.png@
    asset[] many = [@a.png@, @@@we@ird.png@@@]
    half h = 0.5
    bool flag = true
    int64 big = 4294967296
    float nan = nan
    double minf = -inf
    float none = None
    rel material:binding = </World/Looks/Red> (
        bindMaterialAs = "strongerThanDescendants"
    )
    prepend rel proxyPrim = [</World/A>, </World/B>]

    def Mesh "Tri" (
        prepend references = @other.usda@</Asset> (offset = 2; scale = 0.5)
        payload = @heavy.usdc@
        inherits = </_class_Thing>
        active = true
        instanceable = false
    )
    {
        point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        texCoord2f[] primvars:st = [(0, 0), (1, 0), (0, 1)] (
            interpolation = "faceVarying"
        )
        int[] primvars:st:indices = [0, 1, 2]
        color3f inputs:c.connect = </World/Looks/Red/Tex.outputs:rgb>
        normal3f[] normals = [(0, 0, 1), (0, 0, 1), (0, 0, 1)] (
            interpolation = "vertex"
            elementSize = 1
        )
    }

    variantSet "look" = {
        "red" (
            doc = "the red one"
        ) {
            over "Tri"
            {
                color3f[] primvars:displayColor = [(1, 0, 0)]
            }
        }
        "blue" {
            def Scope "Extra" {}
        }
    }
}

class "_class_Thing"
{
    token purpose = "render"
}
)USDA";

void testUsda() {
    std::printf("\n-- USDA text\n");
    Layer L;
    std::string err;
    const bool ok = parseUsda(kEverything, L, err);
    check(ok, "the everything layer parses", err);
    if (!ok) return;
    const Spec* root = L.spec("/");
    check(root && root->get("defaultPrim") && root->get("defaultPrim")->text() == "World", "defaultPrim");
    check(root && root->get("documentation") && root->get("documentation")->text() == "A \"test\" layer\nwith two lines",
          "triple-quoted doc keeps its quote and newline");
    check(root && root->get("metersPerUnit") && root->get("metersPerUnit")->number() == 0.01, "metersPerUnit");
    const Value* cld = root ? root->get("customLayerData") : nullptr;
    check(cld && cld->kind == Value::Kind::Dict && cld->more->dict.size() == 3, "a dictionary with a nested one");
    const Spec* w = L.spec("/World");
    check(w && w->get("specifier")->text() == "def" && w->get("typeName")->text() == "Xform", "def Xform \"World\"");
    check(w && w->get("variantSelection") && w->get("variantSelection")->more->dict[0].second.text() == "red", "variant selection");
    check(w && w->get("apiSchemas") && w->get("apiSchemas")->more->op.prepended == std::vector<std::string>{"GeomModelAPI"},
          "prepend apiSchemas");
    const Spec* tr = L.spec("/World.xformOp:translate");
    check(tr && tr->get("default")->num == std::vector<double>{1, 2.5, -3}, "a double3 past a // comment");
    const Spec* sc = L.spec("/World.xformOp:scale");
    check(sc && sc->get("timeSamples") && sc->get("timeSamples")->more->samples.size() == 2 &&
              sc->get("timeSamples")->more->samples[1].first == 12.5,
          "time samples with a trailing comma");
    const Spec* m = L.spec("/World.xformOp:transform");
    check(m && m->get("default")->num.size() == 16 && m->get("default")->num[12] == 10, "matrix4d rows");
    const Spec* note = L.spec("/World.note");
    check(note && note->get("default")->text() == "esc\"aped\\n" && note->get("custom"), "escapes and custom");
    const Spec* tex = L.spec("/World.tex");
    check(tex && tex->get("default")->text() == "./textures/a b.png", "an asset path with a space");
    const Spec* many = L.spec("/World.many");
    check(many && many->get("default")->str == std::vector<std::string>{"a.png", "we@ird.png"}, "@@@-quoted asset");
    const Spec* big = L.spec("/World.big");
    check(big && big->get("default")->number() == 4294967296.0, "int64 past 32 bits");
    const Spec* nan = L.spec("/World.nan");
    check(nan && std::isnan(nan->get("default")->number()), "nan");
    const Spec* minf = L.spec("/World.minf");
    check(minf && std::isinf(minf->get("default")->number()) && minf->get("default")->number() < 0, "-inf");
    const Spec* none = L.spec("/World.none");
    check(none && none->get("default")->kind == Value::Kind::Block, "None blocks the value");
    const Spec* rel = L.spec("/World.material:binding");
    check(rel && rel->type == SpecType::Relationship && rel->get("targetPaths")->more->op.explicitItems[0] == "/World/Looks/Red" &&
              rel->get("bindMaterialAs") && rel->get("bindMaterialAs")->text() == "strongerThanDescendants",
          "a relationship with metadata");
    const Spec* proxy = L.spec("/World.proxyPrim");
    check(proxy && proxy->get("targetPaths")->more->op.prepended.size() == 2, "prepend rel with two targets");
    const Spec* tri = L.spec("/World/Tri");
    check(tri && tri->get("references") && tri->get("references")->more->refs.prepended.size() == 1 &&
              tri->get("references")->more->refs.prepended[0].prim == "/Asset" &&
              tri->get("references")->more->refs.prepended[0].offset == 2,
          "a reference with a prim path and a layer offset");
    check(tri && tri->get("payload") && tri->get("payload")->more->refs.explicitItems.size() == 1, "payload");
    check(tri && tri->get("inheritPaths") && tri->get("inheritPaths")->more->op.explicitItems[0] == "/_class_Thing", "inherits");
    const Spec* st = L.spec("/World/Tri.primvars:st");
    check(st && st->get("interpolation")->text() == "faceVarying" && st->get("default")->width == 2, "a primvar's interpolation");
    const Spec* c = L.spec("/World/Tri.inputs:c");
    check(c && c->get("connectionPaths")->more->op.explicitItems[0] == "/World/Looks/Red/Tex.outputs:rgb", "a connection");
    check(L.spec("/World{look=red}Tri.primvars:displayColor") != nullptr, "an over inside a variant");
    check(L.spec("/World{look=blue}Extra") != nullptr, "a def inside the other variant");
    const Spec* vs = L.spec("/World{look=}");
    check(vs && vs->get("variantChildren")->str == std::vector<std::string>{"red", "blue"}, "the variant set's variants");
    check(L.spec("/_class_Thing") && L.spec("/_class_Thing")->get("specifier")->text() == "class", "a class");

    Layer bad;
    std::string berr;
    check(!parseUsda("#usda 1.0\ndef Xform \"A\" {\n  float x = (1, \n", bad, berr) && berr.find("line") != std::string::npos,
          "a broken file says where", berr);

    // Text out and in again.
    Layer back;
    std::string why;
    const std::string text = writeUsda(L);
    check(parseUsda(text, back, err), "its own USDA parses", err);
    check(sameLayer(L, back, why), "USDA round trip keeps every field", why);
    // Crate out and in again.
    const std::vector<std::uint8_t> crate = writeUsdc(L);
    Layer fromCrate;
    check(readUsdc(crate.data(), crate.size(), fromCrate, err), "its own crate reads", err);
    check(sameLayer(L, fromCrate, why), "USDC round trip keeps every field", why);
    // A crate read back and written again is the same bytes.
    check(writeUsdc(fromCrate) == crate, "USDC written twice is the same file");
}

// --- Compression ----------------------------------------------------------------------

void testCoding() {
    std::printf("\n-- LZ4 and integer coding\n");
    std::mt19937 rng(7);
    bool lzOk = true, intOk = true, i64Ok = true;
    for (int round = 0; round < 60; ++round) {
        const std::size_t n = static_cast<std::size_t>(rng() % (round < 30 ? 300 : 200000));
        std::vector<std::uint8_t> data(n);
        const int mode = round % 3;
        for (std::size_t i = 0; i < n; ++i)
            data[i] = mode == 0 ? static_cast<std::uint8_t>(rng()) : mode == 1 ? static_cast<std::uint8_t>(i / 7 % 5)
                                                                           : static_cast<std::uint8_t>("abcabcabd"[i % 9]);
        const std::vector<std::uint8_t> c = crate::fastCompress(data.data(), data.size());
        std::vector<std::uint8_t> back;
        lzOk = lzOk && crate::fastDecompress(c.data(), c.size(), back, n) && back == data;

        std::vector<std::int32_t> ints(n / 4 + 1);
        for (std::size_t i = 0; i < ints.size(); ++i)
            ints[i] = mode == 0 ? static_cast<std::int32_t>(rng()) : mode == 1 ? static_cast<std::int32_t>(i * 3) : static_cast<std::int32_t>(rng() % 300) - 150;
        const std::vector<std::uint8_t> e = crate::encodeInts32(ints);
        std::vector<std::int32_t> ib;
        intOk = intOk && crate::decodeInts32(e.data(), e.size(), ints.size(), ib) && ib == ints;

        std::vector<std::int64_t> big(n / 8 + 1);
        for (std::size_t i = 0; i < big.size(); ++i) big[i] = (static_cast<std::int64_t>(rng()) << 20) - static_cast<std::int64_t>(rng());
        const std::vector<std::uint8_t> e64 = crate::encodeInts64(big);
        std::vector<std::int64_t> bb;
        i64Ok = i64Ok && crate::decodeInts64(e64.data(), e64.size(), big.size(), bb) && bb == big;
    }
    check(lzOk, "LZ4: 60 random, repetitive and periodic buffers back byte for byte");
    check(intOk, "32-bit integer coding back exactly (deltas, small, large, negative)");
    check(i64Ok, "64-bit integer coding back exactly");
    std::vector<std::uint8_t> same(100000, 42);
    const auto c = crate::fastCompress(same.data(), same.size());
    check(c.size() < 2000, "a run of one byte shrinks", std::to_string(c.size()) + " bytes");
    bool halves = true;
    for (float f : {0.0f, 1.0f, -2.5f, 0.333f, 65504.0f, 1e-5f, -0.0f})
        halves = halves && std::abs(crate::halfToFloat(crate::floatToHalf(f)) - f) <= std::abs(f) * 1e-3f + 1e-7f;
    check(halves, "half floats there and back");
}

// --- Composition from memory ---------------------------------------------------------

std::map<std::string, std::string> files;

Resolver memResolver() {
    Resolver r;
    r.readFile = [](const std::string& id) {
        const auto it = files.find(id);
        return it == files.end() ? std::vector<std::uint8_t>{} : std::vector<std::uint8_t>(it->second.begin(), it->second.end());
    };
    return r;
}

bool composeMem(const std::string& rootId, Stage& st) {
    Layer L;
    std::string err;
    if (!parseUsda(files[rootId], L, err)) {
        std::printf("   parse %s: %s\n", rootId.c_str(), err.c_str());
        return false;
    }
    L.id = rootId;
    return composeStage(L, memResolver(), st, err);
}

void testComposition() {
    std::printf("\n-- Composition\n");
    files["/m/asset.usda"] = R"(#usda 1.0
(
    defaultPrim = "Asset"
)
def Xform "Asset"
{
    def Mesh "Body"
    {
        float size = 1
        rel material:binding = </Asset/Looks/Paint>
    }
    def Scope "Looks"
    {
        def Material "Paint" {}
    }
}
def Xform "Other"
{
    float size = 7
}
)";
    files["/m/sub.usda"] = R"(#usda 1.0
over "World"
{
    float fromSub = 3
    over "Car"
    {
        float weak = 1
    }
}
)";
    files["/m/root.usda"] = R"(#usda 1.0
(
    subLayers = [@./sub.usda@]
)
def Xform "World"
{
    def "Car" (
        references = @./asset.usda@
    )
    {
        over "Body"
        {
            float size = 2
        }
    }
    def "Second" (
        prepend references = @./asset.usda@</Other>
    )
    {
    }
    def "Internal" (
        references = </World/Car>
    )
    {
    }
    def "Lazy" (
        payload = @./asset.usda@
    )
    {
    }
    def Xform "Pick" (
        variants = {
            string lod = "low"
        }
        prepend variantSets = "lod"
    )
    {
        variantSet "lod" = {
            "high" {
                def Mesh "HighMesh" {}
            }
            "low" {
                def Mesh "LowMesh" {}
                float detail = 0.25
            }
        }
    }
    def "Kid" (
        inherits = </_Base>
    )
    {
    }
    def "Gone" (
        active = false
    )
    {
        def "Below" {}
    }
    def "Missing" (
        references = @./nowhere.usda@
    )
    {
    }
}
class "_Base"
{
    float inherited = 5
    def Cube "FromClass" {}
}
)";
    Stage st;
    check(composeMem("/m/root.usda", st), "the stage composes");
    const Prim* body = st.find("/World/Car/Body");
    check(body != nullptr, "a referenced asset's child is there");
    check(body && body->prop("size") && body->prop("size")->value.number() == 2, "the referencing layer's opinion is stronger",
          body && body->prop("size") ? num(body->prop("size")->value.number()) : "none");
    check(body && body->prop("material:binding") && !body->prop("material:binding")->targets.empty() &&
              body->prop("material:binding")->targets[0] == "/World/Car/Looks/Paint",
          "a binding inside the asset points at the material where the stage put it",
          body && body->prop("material:binding") && !body->prop("material:binding")->targets.empty()
              ? body->prop("material:binding")->targets[0] : "");
    check(st.find("/World/Car/Looks/Paint") && st.find("/World/Car/Looks/Paint")->typeName == "Material", "the material came along");
    const Prim* car = st.find("/World/Car");
    check(car && car->prop("weak") && car->prop("weak")->value.number() == 1, "a sublayer's over reaches into the reference");
    check(st.find("/World") && st.find("/World")->prop("fromSub"), "a sublayer's opinion on the root prim");
    const Prim* second = st.find("/World/Second");
    check(second && second->prop("size") && second->prop("size")->value.number() == 7, "a reference to a named prim");
    check(st.find("/World/Internal/Body") != nullptr, "an internal reference");
    check(st.find("/World/Lazy/Body") != nullptr, "a payload is loaded");
    check(st.find("/World/Pick/LowMesh") != nullptr && st.find("/World/Pick/HighMesh") == nullptr, "the selected variant only");
    check(st.find("/World/Pick") && st.find("/World/Pick")->prop("detail"), "a variant's own property");
    const Prim* kid = st.find("/World/Kid");
    check(kid && kid->prop("inherited") && kid->prop("inherited")->value.number() == 5, "an inherited class's property");
    check(st.find("/World/Kid/FromClass") != nullptr, "and its child");
    check(st.find("/World/Gone") && !st.find("/World/Gone")->active && !st.find("/World/Gone/Below"),
          "an inactive prim's children are not composed");
    bool warned = false;
    for (const std::string& w : st.warnings) warned = warned || w.find("nowhere.usda") != std::string::npos;
    check(warned, "a missing reference is a warning, not a failure");
    check(st.find("/World/Missing") != nullptr, "and the prim stays");

    // The same root written as crate composes the same.
    Layer L;
    std::string err;
    parseUsda(files["/m/root.usda"], L, err);
    const auto crate = writeUsdc(L);
    files["/m/rootc.usdc"] = std::string(crate.begin(), crate.end());
    Layer C;
    readUsdc(crate.data(), crate.size(), C, err);
    C.id = "/m/rootc.usdc";
    Stage sc;
    composeStage(C, memResolver(), sc, err);
    check(sc.prims.size() == st.prims.size(), "the crate form of the root composes to as many prims",
          std::to_string(sc.prims.size()) + " vs " + std::to_string(st.prims.size()));

    // Time across arcs. Samples at 0 and 10 in a layer, brought in four ways;
    // where they land is what OpenUSD gave for the same files.
    const auto anim = [](const char* meta) {
        return std::string("#usda 1.0\n(\n    ") + meta + "\n)\ndef \"P\"\n{\n    double v.timeSamples = {\n"
               "        0: 0,\n        10: 10,\n    }\n}\n";
    };
    files["/t/a24.usda"] = anim("upAxis = \"Y\"");
    files["/t/a60.usda"] = anim("framesPerSecond = 60");
    files["/t/r1.usda"] = "#usda 1.0\n(\n    framesPerSecond = 60\n    subLayers = [@a24.usda@]\n)\n";
    files["/t/r2.usda"] = "#usda 1.0\n(\n    timeCodesPerSecond = 12\n)\ndef \"Q\" (\n"
                          "    references = @a60.usda@</P> (offset = 5; scale = 2)\n)\n{\n}\n";
    files["/t/mid.usda"] = "#usda 1.0\ndef \"Q\" (\n    references = @a24.usda@</P> (offset = 1)\n)\n{\n}\n";
    files["/t/r3.usda"] = "#usda 1.0\n(\n    subLayers = [@mid.usda@ (offset = 100; scale = 3)]\n)\n";
    files["/t/mid60.usda"] = "#usda 1.0\n(\n    framesPerSecond = 60\n)\ndef \"Q\" (\n    references = @a24.usda@</P>\n)\n{\n}\n";
    files["/t/r4.usda"] = "#usda 1.0\n(\n    timeCodesPerSecond = 12\n    subLayers = [@mid60.usda@]\n)\n";
    const auto times = [](const char* root, const char* prim) {
        Stage ts;
        std::string out;
        if (!composeMem(root, ts) || !ts.find(prim) || !ts.find(prim)->prop("v")) return std::string("none");
        const Property* v = ts.find(prim)->prop("v");
        if (v->samples.more)
            for (const auto& [t, sv] : v->samples.more->samples) out += (out.empty() ? "" : " ") + num(t);
        return out;
    };
    std::string t = times("/t/r1.usda", "/P");
    check(t == "0 25", "a sublayer at 24 time codes a second under one at 60: rescaled", t);
    t = times("/t/r2.usda", "/Q");
    check(t == "5 9", "a reference's offset and scale, and 60 into 12", t);
    t = times("/t/r3.usda", "/Q");
    check(t == "103 133", "a reference inside a sublayer: both offsets, the sublayer's outside", t);
    t = times("/t/r4.usda", "/Q");
    check(t == "0 5", "rescaled through a sublayer and a reference: 24 into 60 into 12", t);
}

// --- Geometry -----------------------------------------------------------------------

struct Box {
    glm::vec3 lo{1e30f}, hi{-1e30f};
    std::size_t tris = 0;
};
Box boxOf(const ModelData& md) {
    Box b;
    for (const ModelPrimitive& p : md.primitives) {
        for (std::size_t i = 0; i + 7 < p.vertices.size(); i += 8) {
            const glm::vec3 v(p.vertices[i], p.vertices[i + 1], p.vertices[i + 2]);
            b.lo = glm::min(b.lo, v);
            b.hi = glm::max(b.hi, v);
        }
        b.tris += p.vertices.size() / 24;
    }
    return b;
}
std::string str(glm::vec3 v) { return "(" + num(v.x) + ", " + num(v.y) + ", " + num(v.z) + ")"; }
bool nearV(glm::vec3 a, glm::vec3 b, float eps = 1e-3f) { return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec3(eps))); }

std::filesystem::path scratch;

void writeText(const std::filesystem::path& p, const std::string& s) {
    std::ofstream f(p, std::ios::binary);
    f << s;
}

void testGeometry() {
    std::printf("\n-- Transforms, shapes, units\n");
    const auto load = [&](const std::string& name, const std::string& body, const char* head = "metersPerUnit = 1") {
        const std::filesystem::path p = scratch / name;
        writeText(p, std::string("#usda 1.0\n(\n    ") + head + "\n)\n" + body);
        return loadUsd(p.string());
    };
    {
        const ModelData md = load("cube.usda", R"(def Cube "C" { double size = 2 double3 xformOp:translate = (1, 2, 3) uniform token[] xformOpOrder = ["xformOp:translate"] })");
        const Box b = boxOf(md);
        check(b.tris == 12 && nearV(b.lo, {0, 1, 2}) && nearV(b.hi, {2, 3, 4}), "a Cube of size 2, moved", str(b.lo) + " " + str(b.hi));
    }
    {
        // rotateXYZ: X first, then Y, then Z. (0, 90, 0) turns +X to -Z.
        const ModelData md = load("rot.usda", R"(def Cube "C" { double size = 1
            float3 xformOp:rotateXYZ = (0, 90, 0) double3 xformOp:translate = (5, 0, 0)
            uniform token[] xformOpOrder = ["xformOp:rotateXYZ", "xformOp:translate"] })");
        const Box b = boxOf(md);
        check(nearV(0.5f * (b.lo + b.hi), {0, 0, -5}), "rotate after translate: the offset turns with it", str(0.5f * (b.lo + b.hi)));
    }
    {
        // orient (w, x, y, z): 90 degrees about Z turns +X to +Y.
        const ModelData md = load("orient.usda", R"(def Xform "P" { quatf xformOp:orient = (0.70710678, 0, 0, 0.70710678)
            uniform token[] xformOpOrder = ["xformOp:orient"]
            def Cube "C" { double size = 1 double3 xformOp:translate = (3, 0, 0) uniform token[] xformOpOrder = ["xformOp:translate"] } })");
        const Box b = boxOf(md);
        check(nearV(0.5f * (b.lo + b.hi), {0, 3, 0}), "a quaternion is (w, x, y, z), the parent's turn applies", str(0.5f * (b.lo + b.hi)));
    }
    {
        // A matrix is rows; the translation is the last row.
        const ModelData md = load("matrix.usda", R"(def Cube "C" { double size = 1
            matrix4d xformOp:transform = ( (2, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (7, 8, 9, 1) )
            uniform token[] xformOpOrder = ["xformOp:transform"] })");
        const Box b = boxOf(md);
        check(nearV(b.lo, {6, 7.5f, 8.5f}) && nearV(b.hi, {8, 8.5f, 9.5f}), "matrix4d rows, scale and translation", str(b.lo) + " " + str(b.hi));
    }
    {
        // A pivot: scale about (1, 0, 0) via translate, scale, !invert!translate.
        const ModelData md = load("pivot.usda", R"(def Cube "C" { double size = 2
            double3 xformOp:translate:pivot = (1, 0, 0) float3 xformOp:scale = (3, 1, 1)
            uniform token[] xformOpOrder = ["xformOp:translate:pivot", "xformOp:scale", "!invert!xformOp:translate:pivot"] })");
        const Box b = boxOf(md);
        check(nearV(b.lo, {-5, -1, -1}) && nearV(b.hi, {1, 1, 1}), "a pivot undone by !invert!", str(b.lo) + " " + str(b.hi));
    }
    {
        const ModelData md = load("reset.usda", R"(def Xform "P" { double3 xformOp:translate = (100, 0, 0) uniform token[] xformOpOrder = ["xformOp:translate"]
            def Cube "C" { double size = 2 uniform token[] xformOpOrder = ["!resetXformStack!"] } })");
        const Box b = boxOf(md);
        check(nearV(b.lo, {-1, -1, -1}), "!resetXformStack! drops the parent", str(b.lo));
    }
    {
        // Z up and centimetres: a 200 cm cube standing on z = 0 stands on y = 0, 2 m tall.
        const ModelData md = load("zup.usda", R"(def Cube "C" { double size = 200 double3 xformOp:translate = (0, 0, 100) uniform token[] xformOpOrder = ["xformOp:translate"] })",
                                  "upAxis = \"Z\"\n    metersPerUnit = 0.01");
        const Box b = boxOf(md);
        check(nearV(b.lo, {-1, 0, -1}) && nearV(b.hi, {1, 2, 1}), "Z up and centimetres turned into Y up metres", str(b.lo) + " " + str(b.hi));
        // and nothing authored: centimetres, as USD says
        const ModelData cm = load("nounits.usda", R"(def Cube "C" { double size = 100 })", "doc = \"\"");
        const Box c = boxOf(cm);
        check(nearV(c.hi - c.lo, {1, 1, 1}), "no metersPerUnit: centimetres", str(c.hi - c.lo));
    }
    {
        const ModelData md = load("shapes.usda", R"(
def Sphere "S" { double radius = 2 }
def Cylinder "Cy" { double radius = 1 double height = 4 token axis = "Y" double3 xformOp:translate = (10, 0, 0) uniform token[] xformOpOrder = ["xformOp:translate"] }
def Cone "Co" { double radius = 1 double height = 2 token axis = "X" double3 xformOp:translate = (20, 0, 0) uniform token[] xformOpOrder = ["xformOp:translate"] }
def Capsule "Ca" { double radius = 0.5 double height = 1 double3 xformOp:translate = (30, 0, 0) uniform token[] xformOpOrder = ["xformOp:translate"] }
def Plane "Pl" { double width = 4 double length = 2 double3 xformOp:translate = (40, 0, 0) uniform token[] xformOpOrder = ["xformOp:translate"] }
)");
        bool sphere = false, cyl = false, cone = false, caps = false, plane = false;
        // One node per shape, each measured on its own.
        const auto nodes = loadUsdNodes((scratch / "shapes.usda").string());
        for (const ModelNode& n : nodes) {
            const Box b = boxOf(n.data);
            const glm::vec3 size = b.hi - b.lo;
            if (n.name == "S") sphere = nearV(size, {4, 4, 4}, 2e-2f) && nearV(n.center, {0, 0, 0}, 1e-2f);
            if (n.name == "Cy") cyl = nearV(size, {2, 4, 2}, 2e-2f) && nearV(n.center, {10, 0, 0}, 1e-2f);
            if (n.name == "Co") cone = nearV(size, {2, 2, 2}, 2e-2f) && nearV(n.center, {20, 0, 0}, 1e-2f);
            if (n.name == "Pl") plane = nearV(size, {4, 2, 0}, 1e-3f);
            if (n.name == "Ca") caps = nearV(size, {1, 1, 2}, 2e-2f);
        }
        check(nodes.size() == 5, "five shapes, five nodes", std::to_string(nodes.size()));
        check(sphere, "Sphere radius 2");
        check(cyl, "Cylinder along Y, radius 1, height 4");
        check(cone, "Cone along X");
        check(caps, "Capsule along Z (the default), height 1 plus two half balls");
        check(plane, "Plane along Z: width X, length Y");
    }
    {
        // A concave L of six corners: ear clipping covers exactly its area.
        const ModelData md = load("concave.usda", R"(def Mesh "L" {
            point3f[] points = [(0,0,0), (2,0,0), (2,1,0), (1,1,0), (1,2,0), (0,2,0)]
            int[] faceVertexCounts = [6] int[] faceVertexIndices = [0, 1, 2, 3, 4, 5]
            uniform token subdivisionScheme = "none" })");
        double area = 0.0;
        bool up = true;
        for (const ModelPrimitive& p : md.primitives)
            for (std::size_t i = 0; i + 23 < p.vertices.size(); i += 24) {
                const glm::vec3 a(p.vertices[i], p.vertices[i + 1], p.vertices[i + 2]);
                const glm::vec3 b(p.vertices[i + 8], p.vertices[i + 9], p.vertices[i + 10]);
                const glm::vec3 c(p.vertices[i + 16], p.vertices[i + 17], p.vertices[i + 18]);
                const glm::vec3 n = glm::cross(b - a, c - a);
                area += 0.5 * n.z;
                up = up && n.z >= -1e-6f && p.vertices[i + 5] > 0.99f;
            }
        check(near(area, 3.0, 1e-5), "a concave hexagon triangulates to its area (3)", num(area));
        check(up, "counter-clockwise, flat normals facing the winding");
    }
    {
        // leftHanded flips the winding; a negative scale mirrors and flips it back.
        const ModelData md = load("left.usda", R"(def Mesh "T" { uniform token orientation = "leftHanded"
            point3f[] points = [(0,0,0), (0,1,0), (1,0,0)] int[] faceVertexCounts = [3] int[] faceVertexIndices = [0, 1, 2] })");
        bool front = false;
        for (const ModelPrimitive& p : md.primitives)
            if (p.vertices.size() >= 24) {
                const glm::vec3 a(p.vertices[0], p.vertices[1], p.vertices[2]), b(p.vertices[8], p.vertices[9], p.vertices[10]),
                    c(p.vertices[16], p.vertices[17], p.vertices[18]);
                front = glm::cross(b - a, c - a).z > 0.0f && p.vertices[5] > 0.0f;
            }
        check(front, "leftHanded: wound round to face +Z, the normal with it");
    }
    {
        // Indexed face-varying st, flipped into Fitzel's V-down; an uniform displayColor.
        const ModelData md = load("uv.usda", R"(def Mesh "Q" {
            point3f[] points = [(0,0,0), (1,0,0), (1,1,0), (0,1,0)]
            int[] faceVertexCounts = [4] int[] faceVertexIndices = [0, 1, 2, 3]
            texCoord2f[] primvars:st = [(0, 0), (1, 0), (1, 1), (0, 1)] ( interpolation = "faceVarying" )
            int[] primvars:st:indices = [0, 1, 2, 3]
            color3f[] primvars:displayColor = [(0.25, 0.5, 1)] })");
        bool uv = md.primitives.size() == 1;
        if (uv) {
            const auto& v = md.primitives[0].vertices;
            for (std::size_t i = 0; i + 7 < v.size(); i += 8) uv = uv && near(v[i + 6], v[i]) && near(v[i + 7], 1.0 - v[i + 1]);
        }
        check(uv, "st through its indices, V turned to run down");
        check(md.primitives.size() == 1 && near(md.primitives[0].baseColor[2], 1.0), "displayColor without a material");
    }
    {
        // A point instancer: three copies of a prototype, one hidden, one scaled.
        const ModelData md = load("inst.usda", R"(def PointInstancer "I" {
            rel prototypes = [</I/Protos/Box>]
            int[] protoIndices = [0, 0, 0]
            point3f[] positions = [(0, 0, 0), (10, 0, 0), (20, 0, 0)]
            float3[] scales = [(1, 1, 1), (2, 2, 2), (1, 1, 1)]
            int64[] invisibleIds = [2]
            def Scope "Protos" { def Cube "Box" { double size = 1 } }
        })");
        const Box b = boxOf(md);
        check(b.tris == 24 && nearV(b.lo, {-0.5f, -1, -1}) && nearV(b.hi, {11, 1, 1}),
              "a point instancer: prototypes only through instances, hidden ids left out",
              std::to_string(b.tris) + " tris " + str(b.lo) + " " + str(b.hi));
    }
    {
        // Transparent surfaces: mostly see-through is glass (with the file's
        // index), a little is a blended surface, "presence" is never glass.
        const auto quad = [](const char* name, const char* mat, int x) {
            return std::string("def Mesh \"") + name + "\" { point3f[] points = [(" + std::to_string(x) + ",0,0), (" +
                   std::to_string(x + 1) + ",0,0), (" + std::to_string(x + 1) + ",1,0), (" + std::to_string(x) +
                   ",1,0)] int[] faceVertexCounts = [4] int[] faceVertexIndices = [0, 1, 2, 3]\n"
                   "rel material:binding = </Looks/" + mat + "> }\n";
        };
        const auto material = [](const char* name, const char* inputs) {
            return std::string("def Material \"") + name + "\" { token outputs:surface.connect = </Looks/" + name +
                   "/S.outputs:surface>\n def Shader \"S\" { uniform token info:id = \"UsdPreviewSurface\"\n" + inputs +
                   "\n token outputs:surface } }\n";
        };
        const ModelData md = load("glass.usda",
            quad("Pane", "Pane", 0) + quad("Smoke", "Smoke", 2) + quad("Ghost", "Ghost", 4) +
            "def Scope \"Looks\" {\n" +
            material("Pane", "color3f inputs:diffuseColor = (0.8, 0.9, 0.8) float inputs:opacity = 0 float inputs:ior = 1.45") +
            material("Smoke", "float inputs:opacity = 0.8") +
            material("Ghost", "float inputs:opacity = 0 token inputs:opacityMode = \"presence\"") + "}\n");
        const auto find = [&](const char* n) -> const ModelPrimitive* {
            for (const ModelPrimitive& p : md.primitives)
                if (p.materialName == n) return &p;
            return nullptr;
        };
        const ModelPrimitive* pane = find("Pane");
        const ModelPrimitive* smoke = find("Smoke");
        const ModelPrimitive* ghost = find("Ghost");
        check(pane && pane->glass && near(pane->ior, 1.45) && near(pane->baseColor[1], 0.9),
              "opacity 0 (transparent, still reflecting): glass with the file's index, tinted by its colour");
        check(smoke && !smoke->glass && near(smoke->baseColor[3], 0.8), "opacity 0.8: a blended surface, not glass");
        check(ghost && !ghost->glass, "opacityMode presence: coverage, never glass");
    }
    {
        // Purpose and visibility.
        const ModelData md = load("purpose.usda", R"(
def Cube "Shown" { double size = 1 }
def Cube "Guide" { double size = 1 uniform token purpose = "guide" }
def Cube "Hidden" { double size = 1 token visibility = "invisible" }
def Xform "Proxy" { uniform token purpose = "proxy" def Cube "P" { double size = 1 } }
def Cube "Render" { double size = 1 uniform token purpose = "render" }
over "NotDefined" { def Cube "X" { double size = 1 } }
)");
        check(boxOf(md).tris == 24, "guides, invisible prims, proxies beside render prims and undefined overs left out",
              std::to_string(boxOf(md).tris / 12) + " cubes");
    }
}

// --- An image in memory -------------------------------------------------------------

std::vector<std::uint8_t> png(int w, int h, int channels, std::uint8_t seed) {
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * channels);
    for (std::size_t i = 0; i < px.size(); ++i) px[i] = static_cast<std::uint8_t>((i * 37 + seed) & 0xFF);
    std::size_t len = 0;
    void* data = tdefl_write_image_to_png_file_in_memory_ex(px.data(), w, h, channels, &len, 6, MZ_FALSE);
    std::vector<std::uint8_t> out(static_cast<std::uint8_t*>(data), static_cast<std::uint8_t*>(data) + len);
    mz_free(data);
    return out;
}

ExportScene exportScene() {
    ExportScene s;
    s.rootName = "Export Test";
    s.comment  = "usdcheck";
    s.images.push_back({"paint color.png", png(8, 4, 4, 1)});
    s.images.push_back({"orm.png", png(16, 16, 3, 2)});
    s.images.push_back({"normal.png", png(4, 4, 3, 3)});
    ExportMaterial a;
    a.name = "Paint";
    a.diffuse = glm::vec3(1.0f);
    a.diffuseMap = 0;
    a.opacityFromMap = true;
    a.cutoff = 0.5f;
    a.ormMap = 1;
    a.normalMap = 2;
    a.roughness = 0.7f;
    a.metallic = 0.2f;
    ExportMaterial b;
    b.name = "Glow";
    b.diffuse = glm::vec3(0.1f, 0.2f, 0.3f);
    b.emissive = glm::vec3(2.0f, 1.0f, 0.5f);
    b.roughness = 0.25f;
    ExportMaterial pane;
    pane.name = "Pane";
    pane.diffuse = glm::vec3(0.9f, 0.95f, 1.0f);
    pane.opacity = 0.0f;      // what ExportUsd writes for Fitzel's glass
    pane.ior = 1.45f;
    s.materials = {a, b, pane};
    // A unit box: two faces in Paint, the rest in Glow.
    ExportPrim box;
    box.name = "Box";
    box.local = glm::translate(glm::dmat4(1.0), glm::dvec3(1, 2, 3));
    for (int f = 0; f < 6; ++f) {
        ExportMesh m;
        m.material = f < 2 ? 0 : 1;
        const int ax = f / 2;
        const float sg = (f % 2) ? -1.0f : 1.0f;
        glm::vec3 n(0.0f), u(0.0f), v(0.0f);
        n[ax] = sg;
        u[(ax + 1) % 3] = 1.0f;
        v[(ax + 2) % 3] = 1.0f;
        if (sg < 0) std::swap(u, v);
        for (glm::vec3 c : {n - u - v, n + u - v, n + u + v, n - u + v}) {
            m.points.push_back(0.5f * c);
            m.normals.push_back(n);
        }
        m.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        m.indices = {0, 1, 2, 0, 2, 3};
        box.meshes.push_back(m);
    }
    ExportPrim child = box;
    child.name = "Box";   // the same name twice: made unique
    child.local = glm::translate(glm::dmat4(1.0), glm::dvec3(0, 5, 0));
    child.meshes.resize(2);
    child.meshes[0].material = 1;
    child.meshes[1].material = 2;     // one face of glass
    s.prims = {box, child};
    s.prims[0].children = {1};
    s.roots = {0};
    return s;
}

// A skeleton of two joints, A and A/B, bind pose B one up; a triangle on B
// whose third corner a blend shape lifts by half; the animation -- in a
// sublayer of its own, as Character Creator writes it -- turns B 90 degrees
// about Z and weights the shape from 0 to 1 over ten time codes, ten a second.
// The SkelRoot stands at x = 10; the mesh's own transform (x = 100) must not
// count, its geomBindTransform (z + 1) must. Worked by hand: at 0 s the corners
// are (10,1,1) (11,1,1) (10,2,1); at 1 s B has turned them about (10,1) to
// (10,1,1) (10,2,1) and the lifted (10,2.5,1) to (8.5,1,1).
const char* kSkelRoot = R"(
def SkelRoot "R" (
    prepend apiSchemas = ["SkelBindingAPI"]
)
{
    double3 xformOp:translate = (10, 0, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]

    def Skeleton "Skel" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        uniform token[] joints = ["A", "A/B"]
        uniform matrix4d[] bindTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)), ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 1, 0, 1))]
        uniform matrix4d[] restTransforms = [((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)), REST_B]
        rel skel:animationSource = </R/Skel/Anim>
    }

    def Mesh "M" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        double3 xformOp:translate = (100, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
        point3f[] points = [(0, 1, 0), (1, 1, 0), (0, 2, 0)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        rel skel:skeleton = </R/Skel>
        uniform token[] skel:joints = ["A/B", "A"]
        int[] primvars:skel:jointIndices = [0, 1, 0, 1, 0, 1] (
            interpolation = "vertex"
            elementSize = 2
        )
        float[] primvars:skel:jointWeights = [1, 0, 1, 0, 1, 0] (
            interpolation = "vertex"
            elementSize = 2
        )
        matrix4d primvars:skel:geomBindTransform = ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 1, 1))
        uniform token[] skel:blendShapes = ["up"]
        rel skel:blendShapeTargets = [</R/M/Up>]

        def BlendShape "Up"
        {
            uniform vector3f[] offsets = [(0, 0.5, 0)]
            uniform int[] pointIndices = [2]
        }
    }
STATIC}
)";

const char* kSkelMotion = R"(#usda 1.0
(
    upAxis = "Y"
    timeCodesPerSecond = 10
)

over "R"
{
    over "Skel"
    {
        def SkelAnimation "Anim"
        {
            uniform token[] joints = ["A/B"]
            float3[] translations = [(0, 1, 0)]
            quatf[] rotations.timeSamples = {
                0: [(1, 0, 0, 0)],
                10: [(0.70710678, 0, 0, 0.70710678)],
            }
            half3[] scales = [(1, 1, 1)]
            uniform token[] blendShapes = ["up", "never"]
            float[] blendShapeWeights.timeSamples = {
                0: [0, 0],
                10: [1, 0],
                30: [0, 0],
            }
        }
    }
}
)";

// The model posed at `sec`: its bounds, every primitive skinned and morphed.
Box posedBox(const ModelData& md, float sec) {
    const std::vector<glm::mat4> palette = sampleSkeleton(md, 0, sec);
    std::vector<float> weights;
    sampleMorphWeights(md, 0, sec, weights);
    std::vector<Vertex> out;
    Box b;
    for (const ModelPrimitive& p : md.primitives) {
        skinPrimitive(p, palette, out, &weights);
        for (const Vertex& v : out) {
            b.lo = glm::min(b.lo, v.position);
            b.hi = glm::max(b.hi, v.position);
        }
        b.tris += out.size() / 3;
    }
    return b;
}

void testSkeleton() {
    std::printf("\n-- Skeletons, animation, blend shapes\n");
    const std::string ident = "((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 1, 0, 1))";
    const auto root = [&](const std::string& name, const std::string& restB, const std::string& extra, bool motion) {
        std::string body = kSkelRoot;
        body.replace(body.find("REST_B"), 6, restB);
        body.replace(body.find("STATIC"), 6, extra);
        std::string head = "#usda 1.0\n(\n    upAxis = \"Y\"\n    metersPerUnit = 1\n    timeCodesPerSecond = 10\n";
        if (motion) head += "    subLayers = [@skel_motion.usda@]\n";
        writeText(scratch / name, head + ")\n" + body);
        return (scratch / name).string();
    };
    writeText(scratch / "skel_motion.usda", kSkelMotion);
    {
        const std::string path = root("skel.usda", ident,
                                      "    def Cube \"Static\"\n    {\n        double size = 1\n"
                                      "        double3 xformOp:translate = (0, -5, 0)\n"
                                      "        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n    }\n", true);
        const ModelData md = loadUsd(path);
        check(md.animated() && md.skeleton.size() == 2 && md.skeleton[1].parent == 0, "a Skeleton's joints, B under A",
              std::to_string(md.skeleton.size()));
        check(md.animated() && md.animations[0].name == "skel_motion", "the clip is named after the layer it came from",
              md.animated() ? md.animations[0].name : "");
        check(md.animated() && std::abs(md.animations[0].duration - 1.0f) < 1e-4f,
              "the joints set the clip's length; the weights running on to 30 are cut",
              md.animated() ? num(md.animations[0].duration) : "");
        check(md.morphs.size() == 1 && md.morphs[0] == "up", "a channel the animation weights; one it leaves at 0 is none",
              std::to_string(md.morphs.size()));
        // The static cube shares the skinned triangle's primitive (same colour):
        // its vertices skinned with weight 0 stay where they are.
        if (md.animated()) {
            const Box b0 = posedBox(md, 0.0f);
            const Box b1 = posedBox(md, 1.0f);
            check(nearV(b0.hi, {11, 2, 1}), "bind pose: the skeleton's place, geomBind, not the mesh's own transform",
                  str(b0.hi));
            // (the cube is the SkelRoot's child too: x 9.5 to 10.5)
            check(nearV(b1.lo, {8.5f, -5.5f, -0.5f}) && nearV(b1.hi, {10.5f, 2, 1}),
                  "a static cube in the same primitive does not move", str(b1.lo) + " " + str(b1.hi));
            // The triangle alone at 1 s: its lifted, turned corner at x = 8.5.
            ModelData tri = md;
            for (ModelPrimitive& p : tri.primitives) {
                std::vector<float> v;
                std::vector<VertexSkin> s;
                for (std::size_t i = 0; i < p.skin.size(); ++i)
                    if (p.skin[i].weights[0] > 0.0f) {
                        v.insert(v.end(), p.vertices.begin() + static_cast<std::ptrdiff_t>(i * 8),
                                 p.vertices.begin() + static_cast<std::ptrdiff_t>(i * 8 + 8));
                        s.push_back(p.skin[i]);
                    }
                // (the morph's vertex indices: the triangle was placed first)
                p.vertices = std::move(v);
                p.skin     = std::move(s);
            }
            const Box t1 = posedBox(tri, 1.0f);
            check(nearV(t1.lo, {8.5f, 1, 1}) && nearV(t1.hi, {10, 2, 1}),
                  "B turned 90 degrees, the blend shape at full weight before it", str(t1.lo) + " " + str(t1.hi));
            const Box th = posedBox(tri, 0.5f);
            // Half way: 45 degrees, the corner lifted by a quarter: (0, 2.25) about (0, 1).
            const float r = 1.25f * std::sqrt(0.5f);
            check(nearV(th.lo, {10 - r, 1, 1}), "half way: half the turn, half the weight", str(th.lo));
        }
    }
    {
        // No animation: the rest pose (B already turned) baked into the points.
        const std::string restB = "((0, 1, 0, 0), (-1, 0, 0, 0), (0, 0, 1, 0), (0, 1, 0, 1))";
        const ModelData md = loadUsd(root("skel_rest.usda", restB, "", false));
        const Box b = boxOf(md);
        check(!md.animated() && md.skeleton.empty(), "a skeleton without animation is no animated model");
        check(nearV(b.lo, {9, 1, 1}) && nearV(b.hi, {10, 2, 1}), "it stands in its rest pose, not its bind pose",
              str(b.lo) + " " + str(b.hi));
    }
}

void testExport() {
    std::printf("\n-- Export, three ways, and back in\n");
    const ExportScene s = exportScene();
    for (const char* ext : {".usda", ".usdc", ".usdz"}) {
        const std::filesystem::path p = scratch / (std::string("export") + ext);
        std::string err;
        const bool wrote = writeUsd(p.string(), s, err);
        check(wrote, std::string("wrote ") + p.filename().string(), err);
        if (!wrote) continue;
        const ModelData md = loadUsd(p.string());
        const Box b = boxOf(md);
        // 12 + 4 triangles; the box at (1,2,3), the child two faces 5 up from it.
        check(b.tris == 16, std::string(ext) + ": 16 triangles back", std::to_string(b.tris));
        check(nearV(b.lo, {0.5f, 1.5f, 2.5f}) && nearV(b.hi, {1.5f, 7.5f, 3.5f}), std::string(ext) + ": where they were",
              str(b.lo) + " " + str(b.hi));
        const ModelPrimitive* paint = nullptr;
        const ModelPrimitive* glow = nullptr;
        const ModelPrimitive* glass = nullptr;
        for (const ModelPrimitive& mp : md.primitives) {
            if (mp.materialName == "Paint") paint = &mp;
            if (mp.materialName == "Glow") glow = &mp;
            if (mp.materialName == "Pane") glass = &mp;
        }
        check(glass && glass->glass && near(glass->ior, 1.45) && glow && !glow->glass && paint && !paint->glass,
              std::string(ext) + ": glass comes back as glass with its index, nothing else does");
        check(paint && glow, std::string(ext) + ": both materials by name");
        if (paint) {
            check(paint->texWidth == 8 && paint->texHeight == 4 && paint->alphaCutout, std::string(ext) + ": the colour map, cut out by its alpha");
            check(paint->ormWidth == 16 && near(paint->roughness, 0.7) && near(paint->metallic, 0.2),
                  std::string(ext) + ": ORM map with its factors", num(paint->roughness) + " " + num(paint->metallic));
            check(paint->normalWidth == 4, std::string(ext) + ": the normal map");
            bool uvs = true;
            for (std::size_t i = 0; i + 7 < paint->vertices.size(); i += 8)
                uvs = uvs && (paint->vertices[i + 6] == 0.0f || paint->vertices[i + 6] == 1.0f) &&
                      (paint->vertices[i + 7] == 0.0f || paint->vertices[i + 7] == 1.0f);
            check(uvs && paint->vertices.size() == 2 * 6 * 8, std::string(ext) + ": UVs back as they went (two faces)");
        }
        if (glow)
            check(near(glow->emissive[0], 2.0) && near(glow->baseColor[1], 0.2) && near(glow->roughness, 0.25),
                  std::string(ext) + ": flat colour, emission, roughness");
        const auto nodes = loadUsdNodes(p.string());
        check(nodes.size() == 2, std::string(ext) + ": two objects, two nodes", std::to_string(nodes.size()));
    }
    // The text names what a reader expects to find.
    std::ifstream f(scratch / "export.usda");
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    check(text.find("defaultPrim = \"Export_Test\"") != std::string::npos, "the root a reference lands on, named for USD");
    check(text.find("@export_textures/paint color.png@") != std::string::npos, "textures beside a .usda, in their own folder");
    check(text.find("def GeomSubset") != std::string::npos && text.find("familyName = \"materialBind\"") != std::string::npos,
          "two materials on one mesh: a subset each");
    check(text.find("\"Box_2\"") == std::string::npos, "a child's name is unique among its own siblings only");
    check(std::filesystem::exists(scratch / "export_textures" / "orm.png"), "the maps written beside it");

    // The package: stored, the root layer first, every file 64-byte aligned.
    std::ifstream z(scratch / "export.usdz", std::ios::binary);
    const std::vector<std::uint8_t> zip((std::istreambuf_iterator<char>(z)), std::istreambuf_iterator<char>());
    mz_zip_archive a{};
    bool aligned = mz_zip_reader_init_mem(&a, zip.data(), zip.size(), 0);
    std::string first;
    for (mz_uint i = 0; aligned && i < mz_zip_reader_get_num_files(&a); ++i) {
        mz_zip_archive_file_stat st;
        mz_zip_reader_file_stat(&a, i, &st);
        if (i == 0) first = st.m_filename;
        const std::uint8_t* h = zip.data() + st.m_local_header_ofs;
        const std::size_t data = st.m_local_header_ofs + 30 + (h[26] | (h[27] << 8)) + (h[28] | (h[29] << 8));
        aligned = aligned && data % 64 == 0 && st.m_method == 0 && st.m_comp_size == st.m_uncomp_size;
    }
    if (aligned) mz_zip_reader_end(&a);
    check(aligned, "usdz: stored, data on 64-byte boundaries, miniz reads it");
    check(first == "export.usdc", "usdz: the crate root layer first", first);

    const auto deps = dependencies((scratch / "export.usda").string());
    check(deps.size() == 3, "a .usda depends on its three maps", std::to_string(deps.size()));
}

// --- Files ----------------------------------------------------------------------------

int inspectFiles(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::printf("%s\n", argv[i]);
        if (!isUsdPath(argv[i])) {   // another model, for comparison: through the glTF loader
            const ModelData md = loadGltf(argv[i]);
            const Box b = boxOf(md);
            std::printf("  as a model: %zu primitives, %zu triangles, bounds %s .. %s\n", md.primitives.size(), b.tris,
                        str(b.lo).c_str(), str(b.hi).c_str());
            for (const ModelPrimitive& p : md.primitives)
                std::printf("    %-28s %7zu tris  colour %dx%d normal %dx%d orm %dx%d emission %dx%d  base (%.3g %.3g %.3g %.3g)%s%s\n",
                            p.materialName.empty() ? "(none)" : p.materialName.c_str(), p.vertices.size() / 24,
                            p.texWidth, p.texHeight, p.normalWidth, p.normalHeight, p.ormWidth, p.ormHeight,
                            p.emissionWidth, p.emissionHeight, p.baseColor[0], p.baseColor[1], p.baseColor[2],
                            p.baseColor[3], p.alphaCutout ? " cutout" : "", p.glass ? (" glass ior " + num(p.ior)).c_str() : "");
            continue;
        }
        const StageReport r = inspect(argv[i]);
        if (!r.ok) {
            std::printf("  cannot read: %s\n", r.error.c_str());
            ++failures;
            continue;
        }
        std::printf("  up %s, %g m per unit; %d prims, %d meshes, %d shapes, %d instances, %d materials, %d maps, %zu triangles\n",
                    r.upAxis.c_str(), r.metersPerUnit, r.prims, r.meshes, r.shapes, r.instances, r.materials, r.textures,
                    r.triangles);
        if (r.skeletons)
            std::printf("  %d skeleton(s), %d joints, %d skinned gprims; clip \"%s\" %.3f s\n", r.skeletons, r.joints,
                        r.skinned, r.clip.c_str(), r.clipSeconds);
        for (const std::string& w : r.warnings) std::printf("  warning: %s\n", w.c_str());
        const ModelData md = loadUsd(argv[i]);
        const Box b = boxOf(md);
        std::printf("  as a model: %zu primitives, %zu triangles, bounds %s .. %s\n", md.primitives.size(), b.tris,
                    str(b.lo).c_str(), str(b.hi).c_str());
        if (md.animated()) {
            std::size_t targets = 0;
            for (const ModelPrimitive& p : md.primitives) targets += p.morphs.size();
            std::printf("  animated: %zu joints, clip \"%s\" %.3f s, %zu blend-shape channels (%zu targets)\n",
                        md.skeleton.size(), md.animations[0].name.c_str(), md.animations[0].duration, md.morphs.size(),
                        targets);
        }
        for (const ModelPrimitive& p : md.primitives)
            std::printf("    %-28s %7zu tris  colour %dx%d normal %dx%d orm %dx%d emission %dx%d  base (%.3g %.3g %.3g %.3g)%s%s\n",
                        p.materialName.empty() ? "(none)" : p.materialName.c_str(), p.vertices.size() / 24,
                        p.texWidth, p.texHeight, p.normalWidth, p.normalHeight, p.ormWidth, p.ormHeight,
                        p.emissionWidth, p.emissionHeight, p.baseColor[0], p.baseColor[1], p.baseColor[2],
                        p.baseColor[3], p.alphaCutout ? " cutout" : "", p.glass ? (" glass ior " + num(p.ior)).c_str() : "");
    }
    return failures ? 1 : 0;
}

// One line per file, the format usdoracle.py's summary prints.
int summaries(int argc, char** argv) {
    for (int i = 2; i < argc; ++i) {
        const StageReport r = inspect(argv[i]);
        if (!r.ok) {
            std::printf("FITZEL summary %s cannot open\n", std::filesystem::path(argv[i]).filename().c_str());
            continue;
        }
        std::printf("FITZEL summary %s meshes %d triangles %zu materials %d lo %.4g %.4g %.4g hi %.4g %.4g %.4g\n",
                    std::filesystem::path(argv[i]).filename().c_str(), r.meshes, r.meshTriangles, r.materials,
                    r.meshLo.x, r.meshLo.y, r.meshLo.z, r.meshHi.x, r.meshHi.y, r.meshHi.z);
    }
    return 0;
}

// The model posed at each time (seconds from the clip's start): per material
// the mean and bounds of its triangle corners, the format usdoracle.py's pose
// prints for UsdSkel's.
int poses(int argc, char** argv) {
    const ModelData md = loadUsd(argv[2]);
    if (!md.animated()) {
        std::printf("FITZEL pose %s is not animated\n", argv[2]);
        return 1;
    }
    std::vector<Vertex> posed;
    for (int i = 3; i < argc; ++i) {
        const float sec = std::strtof(argv[i], nullptr);
        const std::vector<glm::mat4> palette = sampleSkeleton(md, 0, sec);
        std::vector<float> weights;
        sampleMorphWeights(md, 0, sec, weights);
        std::map<std::string, std::tuple<glm::dvec3, std::size_t, glm::dvec3, glm::dvec3>> groups;
        for (const ModelPrimitive& p : md.primitives) {
            if (p.skin.empty()) continue;
            skinPrimitive(p, palette, posed, &weights);
            auto& [sum, n, lo, hi] = groups.try_emplace(p.materialName, glm::dvec3(0.0), 0, glm::dvec3(1e30), glm::dvec3(-1e30)).first->second;
            for (const Vertex& v : posed) {
                sum += glm::dvec3(v.position);
                lo = glm::min(lo, glm::dvec3(v.position));
                hi = glm::max(hi, glm::dvec3(v.position));
            }
            n += posed.size();
        }
        for (const auto& [name, g] : groups) {
            const auto& [sum, n, lo, hi] = g;
            const glm::dvec3 mean = sum / static_cast<double>(std::max<std::size_t>(n, 1));
            std::printf("FITZEL pose %s %s %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f %.5f\n", argv[i], name.c_str(), mean.x,
                        mean.y, mean.z, lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
        }
    }
    return 0;
}

Layer layerOf(const std::string& path, std::string& err) {
    Resolver r;
    std::string id = path;
    if (std::filesystem::path(path).extension() == ".usdz") id = r.packageRoot(path);
    Layer L;
    if (!readLayer(r.read(id), L, err)) err = path + ": " + err;
    return L;
}

// Two files, one layer: the same specs and fields?
int same(const char* a, const char* b) {
    std::string ea, eb, why;
    const Layer A = layerOf(a, ea), B = layerOf(b, eb);
    if (!ea.empty() || !eb.empty()) {
        std::printf("FAIL  %s\n", (ea + " " + eb).c_str());
        return 1;
    }
    const bool ok = sameLayer(A, B, why);
    std::printf("%s  %s == %s  (%zu specs)%s%s\n", ok ? "ok  " : "FAIL", a, b, A.specs.size(), ok ? "" : "  -- ", why.c_str());
    return ok ? 0 : 1;
}

int convert(const char* mode, const char* in, const char* out) {
    Resolver r;
    std::string id = in;
    std::string e = std::filesystem::path(in).extension().string();
    if (e == ".usdz") id = r.packageRoot(in);
    Layer L;
    std::string err;
    if (!readLayer(r.read(id), L, err)) {
        std::fprintf(stderr, "%s: %s\n", in, err.c_str());
        return 1;
    }
    std::ofstream f(out, std::ios::binary);
    if (std::strcmp(mode, "--usda") == 0) {
        f << writeUsda(L);
    } else {
        const auto b = writeUsdc(L);
        f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    }
    return f ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 4 && (std::strcmp(argv[1], "--usda") == 0 || std::strcmp(argv[1], "--usdc") == 0))
        return convert(argv[1], argv[2], argv[3]);
    if (argc == 4 && std::strcmp(argv[1], "--same") == 0) return same(argv[2], argv[3]);
    if (argc > 2 && std::strcmp(argv[1], "--summary") == 0) return summaries(argc, argv);
    if (argc > 3 && std::strcmp(argv[1], "--pose") == 0) return poses(argc, argv);
    if (argc > 2 && std::strcmp(argv[1], "--rigged") == 0) {
        const auto t0 = std::chrono::steady_clock::now();
        int n = 0;
        for (int i = 2; i < argc; ++i)
            if (usd::rigged(argv[i])) {
                std::printf("rigged  %s\n", argv[i]);
                ++n;
            }
        std::printf("%d of %d rigged, %.0f ms\n", n, argc - 2,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        return 0;
    }
    if (argc > 1) return inspectFiles(argc, argv);
    scratch = std::filesystem::temp_directory_path() / "fitzel-usdcheck";
    std::filesystem::create_directories(scratch);
    testUsda();
    testCoding();
    testComposition();
    testGeometry();
    testSkeleton();
    testExport();
    std::printf("\n%s (%d failed)\n", failures ? "FAILED" : "all passed", failures);
    return failures ? 1 : 0;
}
