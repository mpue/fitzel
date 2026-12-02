// cadcheck -- parametric designs (CadDesign.hpp), without GL.
//
// A parametric part is only as good as the promise that changing a number
// changes the part and nothing else breaks. So the check builds designs the
// way the panel does -- a sketch, its constraints, features on top -- and
// measures what comes out: every body a closed 2-manifold (each edge walked
// once each way), its volume against one worked out by hand (a pocket, a
// counterbore, a shell's cavity, a fillet's ring by Pappus), and then the same
// design after a parameter, a dimension or a variant changed -- a sketch on a
// face has to follow the face, a pattern its count. Next to that the parts
// underneath: units in expressions, the solver's degrees of freedom and its
// refusals, regions of crossing and nested curves, a file saved and loaded.
//
// With an out dir it writes a .3mf per design for a slicer.
//   build/linux/bin/cadcheck [outdir]

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "../src/CadDesign.hpp"
#include "../src/CadExpr.hpp"
#include "../src/CadMesh.hpp"
#include "../src/CadSketch.hpp"
#include "../src/Component.hpp"
#include "../src/Export3mf.hpp"

using namespace cad;

namespace {

constexpr double kPi = 3.14159265358979323846;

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
bool near(double a, double b, double rel) { return std::abs(a - b) <= rel * std::max(1.0, std::abs(b)); }

std::string outDir;

// --- Sketch helpers ------------------------------------------------------------------

// A dimension of type t between a and b (or on a alone), reading `expr`, its
// sense taken from how the sketch stands (as the panel does).
int dim(Sketch& s, ConType t, int a, int b, const std::string& expr) {
    SkConstraint c;
    c.id = s.nextId++;
    c.type = t;
    c.a = a;
    c.b = b;
    c.expr = expr;
    const SkPoint* pa = s.point(a);
    const SkPoint* pb = s.point(b);
    if (pa && pb && (t == ConType::HDistance || t == ConType::VDistance)) {
        const double d = t == ConType::HDistance ? pb->p.x - pa->p.x : pb->p.y - pa->p.y;
        c.sense = d < 0.0 ? -1 : 1;
    }
    c.value = s.measure(c);
    s.cons.push_back(c);
    return c.id;
}

struct Rect {
    int a, b, c, d;           // corners from the bottom left, counter-clockwise
    int l0, l1, l2, l3;       // bottom, right, top, left
};

// A rectangle x0..x1, y0..y1, horizontal and vertical; with exprs, its width
// and height dimensioned and its bottom left corner placed from the origin.
Rect rect(Sketch& s, double x0, double y0, double x1, double y1, const std::string& w = {},
          const std::string& h = {}, const std::string& ox = {}, const std::string& oy = {}) {
    Rect r;
    r.a = s.addPoint({x0, y0});
    r.b = s.addPoint({x1, y0});
    r.c = s.addPoint({x1, y1});
    r.d = s.addPoint({x0, y1});
    r.l0 = s.addLine(r.a, r.b);
    r.l1 = s.addLine(r.b, r.c);
    r.l2 = s.addLine(r.c, r.d);
    r.l3 = s.addLine(r.d, r.a);
    s.addCon(ConType::Horizontal, r.l0);
    s.addCon(ConType::Horizontal, r.l2);
    s.addCon(ConType::Vertical, r.l1);
    s.addCon(ConType::Vertical, r.l3);
    if (!w.empty()) dim(s, ConType::Distance, r.l0, -1, w);
    if (!h.empty()) dim(s, ConType::Distance, r.l3, -1, h);
    if (!ox.empty()) dim(s, ConType::HDistance, kOrigin, r.a, ox);
    if (!oy.empty()) dim(s, ConType::VDistance, kOrigin, r.a, oy);
    return r;
}

// A rectangle centred on the sketch's origin, w x h (expressions).
Rect centred(Sketch& s, double w, double h, const std::string& we, const std::string& he) {
    Rect r = rect(s, -0.5 * w, -0.5 * h, 0.5 * w, 0.5 * h, we, he);
    s.addCon(ConType::Symmetric, r.a, r.b, kYAxis);
    s.addCon(ConType::Symmetric, r.a, r.d, kXAxis);
    return r;
}

int circle(Sketch& s, double cx, double cy, double r, const std::string& dia = {}) {
    const int c = s.addPoint({cx, cy});
    const int k = s.addCircle(c, r);
    if (!dia.empty()) dim(s, ConType::Diameter, k, -1, dia);
    return k;
}

// --- Designs ------------------------------------------------------------------------

struct Measured {
    bool ok = true;
    std::string err;
    double area = 0.0;
    std::vector<double> volumes;
    std::vector<std::size_t> tris;
    double ms = 0.0;
    bool closed = true;
    std::string why;
};

Measured measure(Design& d, int quality = 1, const char* file = nullptr) {
    Measured m;
    const auto t0 = std::chrono::steady_clock::now();
    Build b = rebuild(d);
    std::vector<SolidMesh> meshes;
    m.ok = meshBodies(d, b, quality, meshes, m.err) && b.errors == 0;
    if (b.errors) {
        for (const Feature& f : d.features)
            if (!f.error.empty()) m.err += (m.err.empty() ? "" : "; ") + f.name + ": " + f.error;
        for (const Param& p : d.params)
            if (!p.error.empty()) m.err += (m.err.empty() ? "" : "; ") + p.name + ": " + p.error;
    }
    m.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    for (const SolidMesh& s : meshes) {
        m.volumes.push_back(s.volume());
        m.area += s.area();
        m.tris.push_back(s.tris.size());
        std::string why;
        if (!s.tris.empty() && !closedManifold(s, &why)) {
            m.closed = false;
            m.why = why;
        }
    }
    if (file && !outDir.empty()) {
        export3mf::Shape sh;
        for (std::size_t i = 0; i < meshes.size(); ++i) {
            export3mf::Part p;
            p.name = d.bodyStyle(static_cast<int>(i)).name;
            const EditMesh e = toEditMesh(meshes[i]);
            for (const glm::vec3& v : e.verts) p.verts.push_back(glm::dvec3(v));
            p.tris = meshes[i].tris;
            p.triColor.assign(p.tris.size(), static_cast<int>(i));
            sh.parts.push_back(std::move(p));
            sh.colors.push_back({p.name, d.bodyStyle(static_cast<int>(i)).color});
        }
        sh.lo = glm::dvec3(1e300);
        sh.hi = glm::dvec3(-1e300);
        for (const auto& p : sh.parts)
            for (const auto& v : p.verts) {
                sh.lo = glm::min(sh.lo, v);
                sh.hi = glm::max(sh.hi, v);
            }
        std::string err;
        const std::string path = outDir + "/" + file + ".3mf";
        check(export3mf::write(path, sh, export3mf::Options{}, err), "written " + path, err);
    }
    return m;
}

double total(const Measured& m) {
    double v = 0.0;
    for (double x : m.volumes) v += x;
    return v;
}

void expectVolume(const std::string& what, Design& d, double want, double rel, const char* file = nullptr,
                  int quality = 1) {
    const Measured m = measure(d, quality, file);
    std::size_t tris = 0;
    for (std::size_t t : m.tris) tris += t;
    check(m.ok, what + ": builds", m.err);
    check(m.closed, what + ": closed 2-manifold", m.why);
    // The surface may stray by the quality's tolerance: no more volume than
    // that over its area, and a hair besides.
    const double slack = m.area * toleranceOf(quality) + rel * std::max(1.0, std::abs(want));
    check(std::abs(total(m) - want) <= slack, what + ": volume " + num(total(m)) + " mm3, worked out " + num(want),
          num(tris) + " triangles, " + num(m.ms) + " ms, off by " + num(total(m) - want) + " of " + num(slack));
}

Param param(const std::string& n, const std::string& e) { return {n, e, {}, {}, {}}; }

// The starter block: Width x Depth x Height on XY.
// Designs here keep references to their features while adding more: room
// for all of them up front, so none moves.
Design fresh() {
    Design d;
    d.features.reserve(32);
    return d;
}

Design block(const std::string& w = "40 mm", const std::string& dp = "30 mm", const std::string& h = "10 mm") {
    Design d = fresh();
    d.params = {param("Width", w), param("Depth", dp), param("Height", h)};
    Feature& s = d.add(FeatureKind::Sketch);
    centred(s.sketch, 40, 30, "Width", "Depth");
    Feature& x = d.add(FeatureKind::Extrude);
    x.sketchId = d.features.front().id;
    x.distance = "Height";
    return d;
}

void setParam(Design& d, const std::string& n, const std::string& e) {
    for (Param& p : d.params)
        if (p.name == n) p.expr = e;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
        outDir = argv[1];
        std::filesystem::create_directories(outDir);
    }

    // --- Expressions ---------------------------------------------------------------
    std::printf("Expressions\n");
    {
        Scope sc;
        sc.set("Width", {40.0, kLength, false});
        sc.set("N", {4.0, kBareUnit, true});
        sc.set("Area", {100.0, {2, 0}, false});
        const auto len = [&](const std::string& e, double want) {
            double v = 0.0;
            std::string err;
            const bool ok = sc.evalAs(e, kLength, v, err);
            check(ok && std::abs(v - want) < 1e-9, "\"" + e + "\" = " + num(want) + " mm", ok ? num(v) : err);
        };
        const auto angle = [&](const std::string& e, double want) {
            double v = 0.0;
            std::string err;
            const bool ok = sc.evalAs(e, kAngle, v, err);
            check(ok && std::abs(v - want) < 1e-9, "\"" + e + "\" = " + num(want) + " deg", ok ? num(v) : err);
        };
        const auto refuses = [&](const std::string& e, Unit u, const std::string& why) {
            double v = 0.0;
            std::string err;
            const bool ok = sc.evalAs(e, u, v, err);
            check(!ok && err.find(why) != std::string::npos, "\"" + e + "\" is refused (" + why + ")", ok ? num(v) : err);
        };
        len("10 mm * 2", 20.0);
        len("1 in", 25.4);
        len("2.5cm", 25.0);
        len("Width / 2 + 3", 23.0);
        len("Width / N", 10.0);
        len("sqrt(Area)", 10.0);
        len("N > 3 ? 2 mm : 1 mm", 2.0);
        len("max(Width, 50) - min(1 mm, 2 mm)", 49.0);
        len("40", 40.0);
        len("Width * sin(30)", 20.0);
        len("-(3 + 4) * 2 mm", -14.0);
        len("2 ^ 3 mm", 8.0);
        angle("30 deg + (pi / 6) rad", 60.0);
        angle("atan(1)", 45.0);
        angle("atan2(1 mm, 1 mm) * 2", 90.0);
        angle("90", 90.0);
        refuses("10 mm + 5 deg", kLength, "cannot add");
        refuses("Width * Width", kLength, "wants mm");
        refuses("Wdth + 1", kLength, "unknown name 'Wdth'");
        refuses("3 +", kLength, "unexpected end");
        refuses("sqrt(Width)", kLength, "sqrt of mm");
        refuses("foo(2)", kLength, "unknown function");

        std::vector<Param> ps = {param("A", "10 mm"), param("B", "A * 2"), param("C", "B + A"), param("X", "Y"),
                                 param("Y", "X + 1"), param("Z", "Q"), param("W", "Z * 2"), param("N", "4")};
        Scope s2;
        const bool all = evaluate(ps, nullptr, s2);
        check(!all, "a table with errors says so");
        check(ps[2].error.empty() && std::abs(ps[2].value.v - 30.0) < 1e-12 && ps[2].value.u == kLength,
              "C = B + A = 30 mm, in the order they depend on each other", ps[2].error);
        check(!ps[3].error.empty() && !ps[4].error.empty(), "X and Y read each other: both are a cycle", ps[3].error);
        check(ps[5].error.find("unknown name") != std::string::npos && ps[6].error.find("which has an error") != std::string::npos,
              "Z reads an unknown name, W reads Z", ps[5].error + " / " + ps[6].error);
        check(ps[7].error.empty() && ps[7].value.bare, "N = 4 is a plain number");
        Variant v;
        v.name = "Big";
        v.values = {{"A", "25 mm"}};
        evaluate(ps, &v, s2);
        check(std::abs(ps[2].value.v - 75.0) < 1e-12, "a variant's A = 25 mm makes C = 75 mm", num(ps[2].value.v));
        check(!validName("mm") && !validName("sin") && !validName("2x") && validName("M3_clearance"),
              "names: not a unit, a function or a number");
    }

    // --- Sketches -------------------------------------------------------------------
    std::printf("\nSketches\n");
    {
        Sketch s = Sketch::blank();
        Rect r = rect(s, 0.3, -0.2, 55.0, 41.0);
        s.addCon(ConType::Coincident, r.a, kOrigin);
        SolveReport rep = solve(s);
        check(rep.ok && rep.dof == 2, "a rectangle on the origin, no sizes: 2 degrees of freedom", "dof " + num(rep.dof));
        rep = solve(s, r.c, DV2(30.0, 25.0));
        const DV2 c = s.point(r.c)->p, b = s.point(r.b)->p, d = s.point(r.d)->p;
        check(rep.ok && glm::length(c - DV2(30.0, 25.0)) < 1e-6 && std::abs(b.y) < 1e-9 && std::abs(d.x) < 1e-9 &&
                  std::abs(b.x - 30.0) < 1e-6 && std::abs(d.y - 25.0) < 1e-6,
              "dragging the free corner to (30, 25) keeps it a rectangle", num(c.x) + ", " + num(c.y));
        const int w = dim(s, ConType::Distance, r.l0, -1, "60");
        const int h = dim(s, ConType::Distance, r.l3, -1, "40");
        s.con(w)->value = 60.0;
        s.con(h)->value = 40.0;
        rep = solve(s);
        check(rep.ok && rep.dof == 0 && rep.freePoints.empty(), "with width and height: fully constrained",
              "dof " + num(rep.dof));
        check(glm::length(s.point(r.c)->p - DV2(60.0, 40.0)) < 1e-9, "the far corner at (60, 40)");
        rep = solve(s, r.c, DV2(10.0, 10.0));
        check(glm::length(s.point(r.c)->p - DV2(60.0, 40.0)) < 1e-9, "a fully constrained corner does not drag");
        std::string why;
        SkConstraint par;
        par.id = s.nextId++;
        par.type = ConType::Parallel;
        par.a = r.l0;
        par.b = r.l2;
        check(!tryAdd(s, par, why) && why.find("already holds") != std::string::npos,
              "a parallel on two horizontals is refused as redundant", why);
        SkConstraint wide;
        wide.id = s.nextId++;
        wide.type = ConType::HDistance;
        wide.a = r.a;
        wide.b = r.b;
        wide.value = 70.0;
        check(!tryAdd(s, wide, why) && why.find("contradicts") != std::string::npos &&
                  glm::length(s.point(r.c)->p - DV2(60.0, 40.0)) < 1e-9,
              "a second width of 70 contradicts the 60 and is refused, the sketch unchanged", why);
        s.con(w)->value = 80.0;
        rep = solve(s);
        check(rep.ok && std::abs(s.point(r.c)->p.x - 80.0) < 1e-9, "the width changed to 80: the corner follows");

        // An arc tangent to two lines, its radius dimensioned.
        Sketch t = Sketch::blank();
        const int p0 = t.addPoint({0, 0}), p1 = t.addPoint({20, 0}), p2 = t.addPoint({30, 10}), p3 = t.addPoint({30, 30});
        const int cc = t.addPoint({21, 9});
        const int la = t.addLine(p0, p1), lb = t.addLine(p2, p3);
        const int arc = t.addArc(cc, p1, p2);
        t.addCon(ConType::Coincident, p0, kOrigin);
        t.addCon(ConType::Horizontal, la);
        t.addCon(ConType::Vertical, lb);
        SkConstraint tg;
        tg.type = ConType::Tangent;
        tg.id = t.nextId++;
        tg.a = arc;
        tg.b = la;
        tg.sense = 1;   // the centre left of the line, walked from p0 to p1
        t.cons.push_back(tg);
        tg.id = t.nextId++;
        tg.b = lb;
        tg.sense = 1;
        t.cons.push_back(tg);
        const int rd = dim(t, ConType::Radius, arc, -1, "10");
        t.con(rd)->value = 10.0;
        rep = solve(t);
        const DV2 ctr = t.point(cc)->p;
        check(rep.ok && std::abs(t.radius(*t.curve(arc)) - 10.0) < 1e-7 && std::abs(ctr.y - 10.0) < 1e-6 &&
                  std::abs(t.point(p3)->p.x - ctr.x - 10.0) < 1e-6,
              "an arc of radius 10 tangent to a horizontal and a vertical", "residual " + num(rep.residual));

        // An angle dimension.
        Sketch g = Sketch::blank();
        const int q0 = g.addPoint({0, 0}), q1 = g.addPoint({20, 0}), q2 = g.addPoint({15, 12});
        const int m0 = g.addLine(q0, q1), m1 = g.addLine(q0, q2);
        g.addCon(ConType::Coincident, q0, kOrigin);
        g.addCon(ConType::Horizontal, m0);
        const int an = dim(g, ConType::Angle, m0, m1, "30");
        g.con(an)->value = 30.0;
        rep = solve(g);
        const DV2 dq = g.point(q2)->p;
        check(rep.ok && std::abs(std::atan2(dq.y, dq.x) * 180.0 / kPi - 30.0) < 1e-6, "a 30 degree angle between two lines");

        // Erasing a line takes its constraints, keeps shared points.
        Sketch e = s;
        const std::size_t before = e.cons.size();
        e.erase({r.l0});
        check(!e.curve(r.l0) && e.point(r.a) && e.point(r.b) && e.cons.size() < before,
              "erasing a line takes its constraints and keeps its shared corners");
    }

    // --- Regions -----------------------------------------------------------------------
    std::printf("\nRegions\n");
    {
        Sketch s = Sketch::blank();
        rect(s, 0, 0, 40, 20);
        rect(s, 30, 10, 60, 40);
        std::vector<Region> rs = regions(s);
        double area = 0.0;
        int top = 0;
        for (const Region& r : rs) {
            area += r.area;
            top += r.depth == 0;
        }
        check(rs.size() == 3 && top == 3 && std::abs(area - (800.0 + 900.0 - 100.0)) < 1e-6,
              "two overlapping rectangles: three regions side by side", num(rs.size()) + " regions, " + num(area) + " mm2");
        Shape2 u;
        u.segs = unionBoundary(rs, defaultRegions(rs));
        check(u.dist(DV2(35, 15)) < 0.0 && u.dist(DV2(35, 15)) < -4.9 && u.dist(DV2(50, 5)) > 0.0,
              "their union has no inner edges (the overlap is deep inside)", num(u.dist(DV2(35, 15))));

        Sketch c = Sketch::blank();
        circle(c, 0, 0, 20);
        circle(c, 0, 0, 10);
        rs = regions(c);
        const std::vector<int> def = defaultRegions(rs);
        check(rs.size() == 2 && def.size() == 1 && std::abs(rs[static_cast<std::size_t>(def[0])].area - kPi * 300.0) < 1e-6,
              "two circles one inside the other: the ring is the default", num(rs.size()));

        // A slot: two lines and two half circles.
        Sketch o = Sketch::blank();
        const int a = o.addPoint({0, -5}), b = o.addPoint({30, -5}), cc = o.addPoint({30, 5}), dd = o.addPoint({0, 5});
        const int c1 = o.addPoint({30, 0}), c2 = o.addPoint({0, 0});
        o.addLine(a, b);
        o.addArc(c1, b, cc);
        o.addLine(cc, dd);
        o.addArc(c2, dd, a);
        rs = regions(o);
        check(rs.size() == 1 && std::abs(rs[0].area - (300.0 + kPi * 25.0)) < 1e-6, "a slot of lines and arcs is one region",
              rs.empty() ? "none" : num(rs[0].area));

        // A plate with a hole and a circle across its edge.
        Sketch p = Sketch::blank();
        rect(p, 0, 0, 50, 30);
        circle(p, 15, 15, 5);
        circle(p, 50, 15, 6);
        rs = regions(p);
        check(rs.size() == 4, "a plate, a hole and a circle across its edge: four regions", num(rs.size()));
    }

    // --- Designs ------------------------------------------------------------------------
    std::printf("\nDesigns\n");
    {
        Design d = block();
        expectVolume("block 40 x 30 x 10", d, 12000.0, 4e-4, "cad-block");
        setParam(d, "Width", "50 mm");
        expectVolume("Width = 50 mm", d, 15000.0, 4e-4);
        Variant big;
        big.name = "Tall";
        big.values = {{"Height", "20 mm"}};
        d.variants.push_back(big);
        d.activeVariant = 0;
        expectVolume("variant Tall (Height 20 mm)", d, 30000.0, 4e-4);
        d.activeVariant = -1;

        // The starter design builds as it is.
        Design st = starter();
        expectVolume("the starter design", st, 12000.0, 4e-4);

        // A pocket in the top face, which must follow it when the block grows.
        Design pk = block();
        Feature& s2 = pk.add(FeatureKind::Sketch);
        s2.plane.base = 3;
        s2.plane.face = makeTag(pk.features[1].id, 0, kRoleEnd);
        centred(s2.sketch, 20, 10, "20 mm", "10 mm");
        Feature& cut = pk.add(FeatureKind::Extrude);
        cut.sketchId = s2.id;
        cut.distance = "4 mm";
        cut.op = Op::Cut;
        cut.flip = true;
        expectVolume("a 20 x 10 x 4 pocket in the top face", pk, 12000.0 - 800.0, 4e-4, "cad-pocket");
        setParam(pk, "Height", "15 mm");
        expectVolume("Height = 15 mm: the pocket's sketch follows the top face", pk, 18000.0 - 800.0, 4e-4);
        cut.flip = false;
        expectVolume("the cut turned away from the block cuts nothing", pk, 18000.0, 4e-4);
        cut.flip = true;

        // Holes at the points of a sketch on the top face.
        Design h = block();
        Feature& hs = h.add(FeatureKind::Sketch);
        hs.plane.base = 3;
        hs.plane.face = makeTag(h.features[1].id, 0, kRoleEnd);
        for (DV2 p : {DV2(-12, -8), DV2(12, -8), DV2(12, 8), DV2(-12, 8)}) hs.sketch.addPoint(p);
        Feature& hf = h.add(FeatureKind::Hole);
        hf.sketchId = hs.id;
        hf.holeDia = "5 mm";
        expectVolume("four through holes of 5 mm", h, 12000.0 - 4.0 * kPi * 6.25 * 10.0, 5e-4, "cad-holes");
        hf.holeType = HoleType::Counterbore;
        hf.holeDia = "3.4";
        hf.cbDia = "6.5";
        hf.cbDepth = "3.4";
        expectVolume("four counterbored M3 holes", h,
                     12000.0 - 4.0 * (kPi * 1.7 * 1.7 * (10.0 - 3.4) + kPi * 3.25 * 3.25 * 3.4), 5e-4);
        hf.holeType = HoleType::Countersink;
        hf.csDia = "7";
        // A 90 degree cone from 7 mm at the face down to 3.4 mm (1.8 deep).
        const double cone = kPi * 1.8 / 3.0 * (3.5 * 3.5 + 3.5 * 1.7 + 1.7 * 1.7);
        expectVolume("four countersunk holes", h, 12000.0 - 4.0 * (cone + kPi * 1.7 * 1.7 * (10.0 - 1.8)), 6e-4);
        hf.holeType = HoleType::Simple;
        hf.through = false;
        hf.holeDepth = "6 mm";
        hf.drillPoint = true;
        const double tipH = 1.7 / std::tan(59.0 * kPi / 180.0);
        expectVolume("four blind holes 6 deep with a drill point", h,
                     12000.0 - 4.0 * (kPi * 1.7 * 1.7 * 6.0 + kPi * 1.7 * 1.7 * tipH / 3.0), 6e-4);

        // A revolution: a ring tube of 5..15 mm radius, 20 high, about Z.
        Design rv = fresh();
        Feature& rs = rv.add(FeatureKind::Sketch);
        rs.plane.base = 1;   // XZ: the sketch's y is Z, its Y axis the world's Z axis
        rect(rs.sketch, 5, 0, 15, 20);
        Feature& rf = rv.add(FeatureKind::Revolve);
        rf.sketchId = rs.id;
        rf.axis = kYAxis;
        expectVolume("a rectangle revolved about Z: a tube", rv, kPi * (225.0 - 25.0) * 20.0, 5e-4, "cad-tube");
        rf.angle = "90";
        expectVolume("revolved by 90 degrees only", rv, 0.25 * kPi * (225.0 - 25.0) * 20.0, 6e-4);

        // A shell: a box 40 x 30 x 20 with 2 mm walls, its top open.
        Design sh = fresh();
        Feature& bx = sh.add(FeatureKind::Box);
        bx.sizeX = "40";
        bx.sizeY = "30";
        bx.sizeZ = "20";
        Feature& sf = sh.add(FeatureKind::Shell);
        sf.thickness = "2 mm";
        sf.openFaces = {makeTag(bx.id, 0, kRoleBox + 5)};
        expectVolume("a box shelled 2 mm, its top open", sh, 24000.0 - 36.0 * 26.0 * 18.0, 5e-4, "cad-shell");
        sf.openFaces.clear();
        expectVolume("shelled closed: hollow inside", sh, 24000.0 - 36.0 * 26.0 * 16.0, 5e-4);

        // A grid of holes: one drilled, patterned 4 x 3.
        Design pt = block("40 mm", "30 mm", "5 mm");
        Feature& ps = pt.add(FeatureKind::Sketch);
        ps.plane.base = 3;
        ps.plane.face = makeTag(pt.features[1].id, 0, kRoleEnd);
        ps.sketch.addPoint({-15, -10});
        Feature& ph = pt.add(FeatureKind::Hole);
        ph.sketchId = ps.id;
        ph.holeDia = "4";
        Feature& pp = pt.add(FeatureKind::Pattern);
        pp.sources = {ph.id};
        pp.count1 = "4";
        pp.spacing1 = "10";
        pp.count2 = "3";
        pp.spacing2 = "10";
        expectVolume("one hole patterned 4 x 3", pt, 6000.0 - 12.0 * kPi * 4.0 * 5.0, 5e-4, "cad-grid");
        pp.count1 = "2";
        expectVolume("the pattern's count changed to 2 x 3", pt, 6000.0 - 6.0 * kPi * 4.0 * 5.0, 5e-4);

        // Bosses round a disc: a circular pattern, joined with a fillet.
        Design cp = fresh();
        Feature& disc = cp.add(FeatureKind::Cylinder);
        disc.sizeX = "60";
        disc.sizeZ = "5";
        Feature& boss = cp.add(FeatureKind::Cylinder);
        boss.plane.base = 3;
        boss.plane.face = makeTag(disc.id, 0, kRoleEnd);
        boss.px = "20";
        boss.sizeX = "6";
        boss.sizeZ = "10";
        boss.op = Op::Join;
        Feature& cpat = cp.add(FeatureKind::Pattern);
        cpat.pattern = PatternKind::Circular;
        cpat.sources = {boss.id};
        cpat.count = "6";
        expectVolume("six bosses round a disc", cp, kPi * 900.0 * 5.0 + 6.0 * kPi * 9.0 * 10.0, 6e-4, "cad-bosses");
        boss.blend = "1.5";
        // Pappus: the fillet's section r^2 (1 - pi/4), its centroid r (10 - 3 pi) / (12 - 3 pi) out from the boss.
        const double r = 1.5, sec = r * r * (1.0 - kPi / 4.0), xbar = r * (10.0 - 3.0 * kPi) / (12.0 - 3.0 * kPi);
        const double ring = 2.0 * kPi * (3.0 + xbar) * sec;
        expectVolume("the bosses joined with a 1.5 mm fillet", cp,
                     kPi * 900.0 * 5.0 + 6.0 * (kPi * 9.0 * 10.0 + ring), 1.2e-3, "cad-fillet");

        // A mirror across YZ.
        Design mr = fresh();
        Feature& mb = mr.add(FeatureKind::Box);
        mb.px = "15";
        mb.sizeX = "10";
        mb.sizeY = "10";
        mb.sizeZ = "10";
        Feature& mm = mr.add(FeatureKind::Mirror);
        mm.sources = {mb.id};
        mm.mirrorPlane.base = 2;
        expectVolume("a box mirrored across YZ", mr, 2000.0, 5e-4);

        // Its own edges rounded: the top edges of a 40 x 30 x 10 block, r 3.
        Design rd = block();
        rd.features[1].roundEnd = "3 mm";
        double removed = 0.0;
        {
            const int n = 2000;
            for (int i = 0; i < n; ++i) {
                const double sMid = (i + 0.5) * 3.0 / n;   // depth below the top
                const double e = 3.0 - std::sqrt(9.0 - (3.0 - sMid) * (3.0 - sMid));
                removed += (1200.0 - (40.0 - 2 * e) * (30.0 - 2 * e)) * 3.0 / n;
            }
        }
        expectVolume("the block's top edges rounded 3 mm", rd, 12000.0 - removed, 1e-3, "cad-rounded");

        // Drafted: 10 degrees in, a prismatoid.
        Design tp = block();
        tp.features[1].taper = "10";
        const double t10 = std::tan(10.0 * kPi / 180.0) * 10.0;
        const double A1 = 1200.0, A2 = (40.0 - 2 * t10) * (30.0 - 2 * t10), Am = (40.0 - t10) * (30.0 - t10);
        expectVolume("the block drafted 10 degrees", tp, 10.0 / 6.0 * (A1 + 4 * Am + A2), 5e-4);

        // A sketch on a side face, extruded out of it.
        Design sd = fresh();
        Feature& sb = sd.add(FeatureKind::Box);
        sb.sizeX = "20";
        sb.sizeY = "20";
        sb.sizeZ = "20";
        Feature& sk = sd.add(FeatureKind::Sketch);
        sk.plane.base = 3;
        sk.plane.face = makeTag(sb.id, 0, kRoleBox + 1);   // +X
        circle(sk.sketch, 0, 10, 4);
        Feature& se = sd.add(FeatureKind::Extrude);
        se.sketchId = sk.id;
        se.distance = "10";
        se.op = Op::Join;
        expectVolume("a cylinder extruded from the box's +X face", sd, 8000.0 + kPi * 16.0 * 10.0, 5e-4);

        // Intersect, cut with a chamfer, a torus.
        Design ix = fresh();
        Feature& ib = ix.add(FeatureKind::Box);
        ib.sizeX = ib.sizeY = ib.sizeZ = "20";
        Feature& is = ix.add(FeatureKind::Sphere);
        is.sizeX = "24";
        is.pz = "10";
        is.op = Op::Intersect;
        // The sphere r 12 beyond each face of the cube (half 10): six caps of height 2.
        const double capV = kPi * 4.0 * (3.0 * 12.0 - 2.0) / 3.0;
        expectVolume("a cube intersected with a sphere", ix, 4.0 / 3.0 * kPi * 1728.0 - 6.0 * capV, 8e-4);
        Design tor = fresh();
        Feature& tf = tor.add(FeatureKind::Torus);
        tf.sizeX = "40";
        tf.sizeY = "8";
        expectVolume("a torus 40 x 8", tor, 2.0 * kPi * kPi * 20.0 * 16.0, 8e-4);
        Design ch = block();
        Feature& cs = ch.add(FeatureKind::Cylinder);
        cs.sizeX = "10";
        cs.sizeZ = "10";
        cs.op = Op::Cut;
        cs.blend = "1";
        cs.chamfer = true;
        // A 1 mm 45 degree chamfer round both rims of a 5 mm radius hole.
        const double chamferRing = 2.0 * (2.0 * kPi * (5.0 + 1.0 / 3.0) * 0.5);
        expectVolume("a hole cut with 1 mm chamfers", ch, 12000.0 - kPi * 25.0 * 10.0 - chamferRing, 1.5e-3);

        // A feature that is wrong says so; the rest still builds.
        Design bad = block();
        Feature& bc = bad.add(FeatureKind::Cylinder);
        bc.sizeX = "Foo";
        bc.op = Op::Join;
        Feature& ok2 = bad.add(FeatureKind::Box);
        ok2.px = "40";
        ok2.sizeX = ok2.sizeY = ok2.sizeZ = "10";
        ok2.op = Op::Join;
        Build bb = rebuild(bad);
        std::vector<SolidMesh> ms;
        std::string err;
        meshBodies(bad, bb, 1, ms, err);
        check(bb.errors == 1 && bc.error.find("unknown name 'Foo'") != std::string::npos && !ms.empty() &&
                  near(ms[0].volume(), 13000.0, 5e-4),
              "a feature reading an unknown name fails alone, the next still builds", bc.error);
        bc.suppressed = true;
        bb = rebuild(bad);
        check(bb.errors == 0 && bc.info == "suppressed", "suppressed, it is no error");
        bad.rollback = 1;
        bb = rebuild(bad);
        meshBodies(bad, bb, 1, ms, err);
        check(!ms.empty() && near(ms[0].volume(), 12000.0, 5e-4) && ok2.info.find("marker") != std::string::npos,
              "rolled back to the extrusion: only the block");

        // Saved and loaded: the same file, the same part.
        Design src = pk;
        nlohmann::json j1, j2;
        save(j1, src);
        Design back;
        load(j1, back);
        save(j2, back);
        check(j1 == j2, "a design saved, loaded and saved again is the same file");
        const Measured m1 = measure(src), m2 = measure(back);
        check(near(total(m1), total(m2), 1e-9), "and builds the same part", num(total(m1)) + " / " + num(total(m2)));
        std::unique_ptr<ComponentBase> c = components::create("cad_design");
        check(c && dynamic_cast<CadComponent*>(c.get()), "the component is registered as cad_design");

        // The scene object.
        std::vector<MaterialDef> mats;
        int counter = 1;
        Build b2 = rebuild(pk);
        std::vector<SolidMesh> meshes;
        meshBodies(pk, b2, 1, meshes, err);
        std::vector<Entity> es = entities(pk, meshes, mats, counter, glm::vec3(1.0f, 0.0f, 2.0f));
        check(es.size() == 2 && es[0].components.get<CadComponent>() && es[1].parent == es[0].id &&
                  es[1].components.get<MeshComponent>(),
              "as entities: a root with the design, one body under it");
        if (es.size() == 2) {
            glm::vec3 mn, mx;
            es[1].components.get<MeshComponent>()->mesh.bounds(mn, mx);
            const glm::vec3 size = mx - mn;
            check(std::abs(size.x - 0.040f) < 1e-4f && std::abs(size.y - 0.015f) < 1e-4f && std::abs(size.z - 0.030f) < 1e-4f,
                  "in metres, Y up: 40 x 15 x 30 mm", num(size.x) + " " + num(size.y) + " " + num(size.z));
        }

        // The demo bracket, as itself and as each variant.
        for (int v = -1; v < 2; ++v) {
            Design dm = demo();
            dm.activeVariant = v;
            const Measured m = measure(dm, 1, v < 0 ? "cad-bracket" : nullptr);
            const std::string name = v < 0 ? "the demo bracket" : "the demo bracket, variant " + dm.variants[static_cast<std::size_t>(v)].name;
            check(m.ok && m.closed && m.volumes.size() == 1 && total(m) > 0.0,
                  name + ": builds, closed, " + num(total(m) / 1000.0) + " cm3", m.err + m.why + ", " + num(m.ms) + " ms");
        }
        {
            // Its plate, holes and cup by hand (the fillets and rounds aside).
            Design dm = demo();
            for (Feature& f : dm.features) {
                f.blend = "0";
                f.roundEnd = "0";
            }
            const double plateV = 60.0 * 40.0 * 5.0;
            const double holeV = kPi * 1.7 * 1.7 * (5.0 - 3.4) + kPi * (0.5 * 3.4 * 1.9) * (0.5 * 3.4 * 1.9) * 3.4;
            const double bossV = kPi * 81.0 * 16.0, cupV = kPi * 6.6 * 6.6 * 14.0;
            expectVolume("the demo bracket without its rounds", dm, plateV - 4.0 * holeV + bossV - cupV, 4e-4);
        }

        // Fine is finer.
        Design q = block();
        q.features[1].roundEnd = "3";
        const Measured draft = measure(q, 0), fine = measure(q, 2);
        check(draft.ok && fine.ok && near(total(fine), 12000.0 - removed, 4e-4),
              "fine quality: " + num(fine.ms) + " ms, draft " + num(draft.ms) + " ms", num(total(fine)));
    }

    std::printf("\n%s (%d failed)\n", failures ? "FAILED" : "all ok", failures);
    return failures ? 1 : 0;
}
