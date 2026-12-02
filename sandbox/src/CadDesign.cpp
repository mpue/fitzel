#include "CadDesign.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <thread>

#include "Modifiers.hpp"

namespace cad {

namespace {

constexpr double kPi = 3.14159265358979323846;

DV3 axisVec(int a) { return a == 0 ? DV3(1, 0, 0) : a == 1 ? DV3(0, 1, 0) : DV3(0, 0, 1); }

Frame flipped(Frame f) {
    f.v = -f.v;
    f.n = -f.n;
    return f;
}

// A frame carried by a rigid motion (a mirror too: put right-handed again).
Frame moved(const Frame& f, const glm::dmat4& M) {
    Frame g;
    g.o = DV3(M * glm::dvec4(f.o, 1.0));
    g.u = glm::normalize(DV3(M * glm::dvec4(f.u, 0.0)));
    g.n = glm::normalize(DV3(M * glm::dvec4(f.n, 0.0)));
    g.v = glm::cross(g.n, g.u);
    return g;
}

// The instance number a copy's faces carry: which pattern made it, which copy.
int copyInstance(int featureId, int k) { return ((featureId & 0x3f) << 10) | (k & 0x3ff); }

// A sketch region's pieces carried into another 2D frame: p -> (dot(p - o, ex), dot(p - o, ey)).
std::vector<Seg2> mapSegs(const std::vector<Seg2>& in, DV2 o, DV2 ex, DV2 ey) {
    const bool mirror = ex.x * ey.y - ex.y * ey.x < 0.0;
    const auto map = [&](DV2 p) { return DV2(glm::dot(p - o, ex), glm::dot(p - o, ey)); };
    std::vector<Seg2> out;
    out.reserve(in.size());
    for (const Seg2& s : in) {
        Seg2 t = s;
        t.a = map(s.a);
        t.b = map(s.b);
        if (s.arc) {
            t.c = map(s.c);
            // The arc's own start, counter-clockwise: mirrored, its end is.
            const DV2 st = s.c + s.r * DV2(std::cos(s.a0), std::sin(s.a0));
            const DV2 en = s.c + s.r * DV2(std::cos(s.a0 + s.sweep), std::sin(s.a0 + s.sweep));
            const DV2 from = map(mirror ? en : st) - t.c;
            t.a0 = std::atan2(from.y, from.x);
        }
        out.push_back(t);
    }
    return out;
}

struct Tool {
    int  node = -1;
    Op   op = Op::NewBody;
    int  body = -1;
    double blend = 0.0;
    bool chamfer = false;
    std::vector<std::pair<Tag, Frame>> faces;   // as the tool's own (out of the tool)
};

class Builder {
public:
    Builder(Design& d, Build& b) : m_d(d), m_b(b) {}

    void run() {
        const Variant* var = m_d.activeVariant >= 0 && m_d.activeVariant < static_cast<int>(m_d.variants.size())
                                 ? &m_d.variants[static_cast<std::size_t>(m_d.activeVariant)]
                                 : nullptr;
        if (!evaluate(m_d.params, var, m_b.scope)) ++m_b.errors;
        const int n = static_cast<int>(m_d.features.size());
        const int last = m_d.rollback < 0 ? n - 1 : std::min(m_d.rollback, n - 1);
        for (int i = 0; i < n; ++i) {
            Feature& f = m_d.features[static_cast<std::size_t>(i)];
            f.error.clear();
            f.info.clear();
            if (i > last) { f.info = "after the marker: not built"; continue; }
            if (f.suppressed) { f.info = "suppressed"; continue; }
            m_err.clear();
            bool ok = false;
            switch (f.kind) {
            case FeatureKind::Sketch:   ok = sketch(f); break;
            case FeatureKind::Extrude:  ok = extrude(f); break;
            case FeatureKind::Revolve:  ok = revolve(f); break;
            case FeatureKind::Box:
            case FeatureKind::Cylinder:
            case FeatureKind::Sphere:
            case FeatureKind::Torus:    ok = primitive(f); break;
            case FeatureKind::Hole:     ok = hole(f); break;
            case FeatureKind::Shell:    ok = shell(f); break;
            case FeatureKind::Pattern:
            case FeatureKind::Mirror:   ok = copies(f); break;
            }
            if (!ok || !m_err.empty()) {
                f.error = m_err.empty() ? "could not be built" : m_err;
                ++m_b.errors;
            }
        }
        m_b.prog.finish();
        m_b.lo = DV3(1e300);
        m_b.hi = DV3(-1e300);
        for (const BuiltBody& bb : m_b.bodies)
            if (m_b.prog.valid(bb.root)) {
                m_b.lo = glm::min(m_b.lo, m_b.prog.nodes[static_cast<std::size_t>(bb.root)].lo);
                m_b.hi = glm::max(m_b.hi, m_b.prog.nodes[static_cast<std::size_t>(bb.root)].hi);
            }
        if (m_b.bodies.empty()) m_b.lo = m_b.hi = DV3(0.0);
    }

private:
    bool fail(const std::string& what) {
        if (m_err.empty()) m_err = what;
        return false;
    }
    bool len(const std::string& text, double& out, const char* what, double fallback = 0.0) {
        std::string e;
        if (m_b.scope.evalAs(text, kLength, out, e, fallback)) return true;
        return fail(std::string(what) + ": " + e);
    }
    bool ang(const std::string& text, double& out, const char* what, double fallback = 0.0) {
        std::string e;
        if (m_b.scope.evalAs(text, kAngle, out, e, fallback)) return true;
        return fail(std::string(what) + ": " + e);
    }
    bool cnt(const std::string& text, int& out, const char* what) {
        std::string e;
        if (m_b.scope.evalCount(text, 1, out, e)) return true;
        return fail(std::string(what) + ": " + e);
    }

    bool plane(const PlaneRef& p, Frame& out) {
        if (p.base >= 0 && p.base <= 2) {
            out = basePlane(p.base);
        } else {
            const auto it = m_b.faces.find(p.face);
            if (it == m_b.faces.end()) return fail("the face it stands on (" + faceName(m_d, p.face) + ") is not there");
            out = it->second;
        }
        double off = 0.0;
        if (!len(p.offset, off, "offset")) return false;
        out.o += out.n * off;
        if (p.flip) out = flipped(out);
        return true;
    }

    // The chosen regions of a sketch, as one outline.
    bool profile(const Feature& f, Shape2& shape, int* regionCount = nullptr) {
        const Feature* sk = m_d.feature(f.sketchId);
        if (!sk || sk->kind != FeatureKind::Sketch) return fail("pick the sketch it is made from");
        if (m_d.indexOf(sk->id) > m_d.indexOf(f.id)) return fail(sk->name + " comes after it in the timeline");
        const auto it = m_b.sketchRegions.find(sk->id);
        if (it == m_b.sketchRegions.end()) return fail(sk->name + " is not built (suppressed, or after the marker)");
        const std::vector<Region>& rs = it->second;
        if (rs.empty()) return fail(sk->name + " has no closed region to use");
        std::vector<int> chosen;
        int missing = 0;
        if (f.profiles.empty()) {
            chosen = defaultRegions(rs);
        } else {
            for (const ProfileRef& pr : f.profiles) {
                const int i = matchRegion(rs, pr.curves);
                if (i < 0) ++missing;
                else if (std::find(chosen.begin(), chosen.end(), i) == chosen.end()) chosen.push_back(i);
            }
        }
        if (chosen.empty()) return fail("the regions it was made from are gone from " + sk->name);
        shape.segs = unionBoundary(rs, chosen);
        if (shape.segs.empty()) return fail("the chosen regions have no outline");
        shape.finish();
        if (regionCount) *regionCount = static_cast<int>(chosen.size());
        if (missing > 0) m_warn = std::to_string(missing) + " chosen region(s) no longer in the sketch";
        return true;
    }

    // The tool made: joined to, cut from or intersected with a body, or a body
    // of its own; its faces registered (a cut's turned to face out of the body).
    bool apply(Feature& f, int node, std::vector<std::pair<Tag, Frame>> faces, double blend, bool chamfer) {
        Tool t;
        t.node = node;
        t.op = f.op;
        t.blend = blend;
        t.chamfer = chamfer;
        int target = f.body >= 0 ? f.body : static_cast<int>(m_b.bodies.size()) - 1;
        if (f.op == Op::NewBody || (f.op == Op::Join && m_b.bodies.empty())) {
            t.op = Op::NewBody;
            target = static_cast<int>(m_b.bodies.size());
            m_b.bodies.push_back({node, f.id});
            m_d.bodyStyle(target);
        } else {
            if (m_b.bodies.empty()) return fail(std::string("there is no body yet to ") + (f.op == Op::Cut ? "cut" : "intersect"));
            if (target < 0 || target >= static_cast<int>(m_b.bodies.size()))
                return fail("there is no body " + std::to_string(target + 1));
            const NodeKind k = f.op == Op::Join ? NodeKind::Union : f.op == Op::Cut ? NodeKind::Subtract : NodeKind::Intersect;
            BuiltBody& bb = m_b.bodies[static_cast<std::size_t>(target)];
            bb.root = m_b.prog.boolean(k, bb.root, node, blend, chamfer, f.id);
        }
        t.body = target;
        for (auto& [tag, fr] : faces) m_b.faces[tag] = f.op == Op::Cut ? flipped(fr) : fr;
        t.faces = std::move(faces);
        m_tools[f.id] = std::move(t);
        return true;
    }

    // --- Features ---------------------------------------------------------------

    bool sketch(Feature& f) {
        Frame fr;
        if (!plane(f.plane, fr)) {
            // Still solve it, so it can be edited while its plane is missing.
            fr = basePlane(0);
        }
        m_b.sketchFrames[f.id] = fr;
        int dims = 0;
        for (SkConstraint& c : f.sketch.cons) {
            if (!isDimension(c.type) || c.reference) continue;
            ++dims;
            double v = c.value;
            std::string e;
            const bool angle = c.type == ConType::Angle;
            if (!m_b.scope.evalAs(c.expr, angle ? kAngle : kLength, v, e, c.value)) {
                fail("dimension '" + c.expr + "': " + e);
                continue;
            }
            if (!angle && v < 0.0) { fail("dimension '" + c.expr + "' is negative"); continue; }
            c.value = v;
        }
        const SolveReport r = solve(f.sketch);
        m_b.sketchSolve[f.id] = r;
        std::vector<Region> rs = regions(f.sketch);
        char b[160];
        std::snprintf(b, sizeof b, "%zu region%s, %s", rs.size(), rs.size() == 1 ? "" : "s",
                      r.dof == 0 ? "fully constrained" : (std::to_string(r.dof) + " degrees of freedom").c_str());
        f.info = b;
        m_b.sketchRegions[f.id] = std::move(rs);
        if (!r.ok) fail(std::to_string(r.failing.size()) + " constraint(s) cannot hold together");
        (void)dims;
        return m_err.empty();
    }

    bool extrude(Feature& f) {
        Shape2 shape;
        int nreg = 0;
        if (!profile(f, shape, &nreg)) return false;
        const Frame fr = sketchFrame(m_b, f.sketchId);
        double d1 = 0, d2 = 0, taper = 0, r0 = 0, r1 = 0, blend = 0;
        if (!len(f.distance, d1, "distance") || !len(f.distance2, d2, "second distance") ||
            !ang(f.taper, taper, "taper") || !len(f.roundStart, r0, "start round") || !len(f.roundEnd, r1, "end round") ||
            !len(f.blend, blend, "fillet"))
            return false;
        double z0 = 0.0, z1 = d1;
        bool down = false;
        if (f.extent == Extent::Symmetric) { z0 = -0.5 * d1; z1 = 0.5 * d1; }
        else if (f.extent == Extent::TwoSides) { z0 = -d2; z1 = d1; }
        if (f.flip) {
            std::swap(z0, z1);
            z0 = -z0;
            z1 = -z1;
            down = f.extent == Extent::OneSide;
        }
        if (!(z1 - z0 > 1e-6)) return fail("it has no length");
        if (std::abs(taper) >= 89.0) return fail("the taper must stay under 89 degrees");
        const int sh = m_b.prog.shape(shape);
        const int node = m_b.prog.extrude(fr, sh, z0, z1, taper * kPi / 180.0, r0, r1, f.id, down);
        // Faces: the caps, and every straight side (not drafted ones).
        std::vector<std::pair<Tag, Frame>> faces;
        const double zs = down ? z1 : z0, ze = down ? z0 : z1;
        const auto cap = [&](double z, bool outUp) {
            Frame c = fr;
            c.o = fr.o + fr.n * z;
            return outUp ? c : flipped(c);
        };
        faces.push_back({makeTag(f.id, 0, kRoleStart), cap(zs, zs > ze)});
        faces.push_back({makeTag(f.id, 0, kRoleEnd), cap(ze, ze > zs)});
        if (taper == 0.0) {
            const Shape2& s = m_b.prog.shapes[static_cast<std::size_t>(sh)];
            for (const Seg2& seg : s.segs) {
                if (seg.arc) continue;
                DV2 a = seg.a, b = seg.b;
                const DV2 d = b - a;
                if (glm::length(d) < 1e-9) continue;
                const DV2 out2 = glm::normalize(DV2(d.y, -d.x));
                if (s.dist(0.5 * (a + b) + out2 * 1e-4) < 0.0) std::swap(a, b);
                Frame sf;
                sf.o = fr.world(a, z0);
                sf.u = glm::normalize(fr.world(b, z0) - sf.o);
                sf.v = fr.n;
                sf.n = glm::cross(sf.u, sf.v);
                faces.push_back({makeTag(f.id, 0, kRoleSide + seg.curve), sf});
            }
        }
        f.info = std::to_string(nreg) + " region" + (nreg == 1 ? "" : "s");
        if (!m_warn.empty()) { f.info += "; " + m_warn; m_warn.clear(); }
        return apply(f, node, std::move(faces), blend, f.chamfer);
    }

    bool revolve(Feature& f) {
        Shape2 shape;
        int nreg = 0;
        if (!profile(f, shape, &nreg)) return false;
        const Frame fr = sketchFrame(m_b, f.sketchId);
        const Feature* skf = m_d.feature(f.sketchId);
        DV2 A(0.0), D(0.0, 1.0);
        if (f.axis == kXAxis) D = DV2(1.0, 0.0);
        else if (f.axis != kYAxis) {
            const SkCurve* c = skf->sketch.curve(f.axis);
            if (!c || c->type != CurveType::Line) return fail("pick a line of the sketch as the axis");
            A = skf->sketch.point(c->p0)->p;
            D = skf->sketch.point(c->p1)->p - A;
            if (glm::length(D) < 1e-9) return fail("the axis line has no length");
            D = glm::normalize(D);
        }
        double angle = 360.0, blend = 0.0;
        if (!ang(f.angle, angle, "angle") || !len(f.blend, blend, "fillet")) return false;
        angle = std::clamp(angle, 0.01, 360.0);
        DV2 perp(-D.y, D.x);
        // Towards the profile.
        double side = 0.0;
        for (const Seg2& s : shape.segs) side += glm::dot(0.5 * (s.a + s.b) - A, perp);
        if (side < 0.0) perp = -perp;
        for (const Seg2& s : shape.segs)
            for (const DV2& p : tessellate(s, 0.01))
                if (glm::dot(p - A, perp) < -1e-6) return fail("the profile crosses the axis");
        Shape2 rh;
        rh.segs = mapSegs(shape.segs, A, perp, D);
        const int sh = m_b.prog.shape(rh);
        Frame rf;
        rf.o = fr.world(A);
        rf.n = glm::normalize(fr.u * D.x + fr.v * D.y);
        rf.u = glm::normalize(fr.u * perp.x + fr.v * perp.y);
        rf.v = glm::cross(rf.n, rf.u);
        if (f.flip) rf.v = -rf.v;
        const double th = angle * kPi / 180.0;
        const int node = m_b.prog.revolve(rf, sh, th, f.id);
        std::vector<std::pair<Tag, Frame>> faces;
        if (angle < 360.0) {
            Frame s0;
            s0.o = rf.o;
            s0.u = rf.u;
            s0.v = rf.n;
            s0.n = glm::cross(s0.u, s0.v);
            if (glm::dot(s0.n, rf.v) > 0.0) s0 = flipped(s0);
            faces.push_back({makeTag(f.id, 0, kRoleStart), s0});
            const DV3 dirEnd = rf.u * std::cos(th) + rf.v * std::sin(th);
            const DV3 outEnd = -rf.u * std::sin(th) + rf.v * std::cos(th);
            Frame s1;
            s1.o = rf.o;
            s1.u = rf.n;
            s1.v = dirEnd;
            s1.n = glm::cross(s1.u, s1.v);
            if (glm::dot(s1.n, outEnd) < 0.0) s1 = flipped(s1);
            faces.push_back({makeTag(f.id, 0, kRoleEnd), s1});
        }
        // A side at one height is a flat ring: something to sketch on.
        if (angle >= 360.0) {
            const Shape2& s = m_b.prog.shapes[static_cast<std::size_t>(sh)];
            for (const Seg2& seg : s.segs) {
                if (seg.arc || std::abs(seg.a.y - seg.b.y) > 1e-9) continue;
                const bool up = s.dist(DV2(0.5 * (seg.a.x + seg.b.x), seg.a.y + 1e-4)) > 0.0;
                Frame pf;
                pf.o = rf.o + rf.n * seg.a.y;
                pf.u = rf.u;
                pf.v = up ? glm::cross(rf.n, rf.u) : -glm::cross(rf.n, rf.u);
                pf.n = up ? rf.n : -rf.n;
                faces.push_back({makeTag(f.id, 0, kRoleSide + seg.curve), pf});
            }
        }
        f.info = std::to_string(nreg) + " region" + (nreg == 1 ? "" : "s");
        if (!m_warn.empty()) { f.info += "; " + m_warn; m_warn.clear(); }
        return apply(f, node, std::move(faces), blend, f.chamfer);
    }

    bool primitive(Feature& f) {
        Frame fr;
        if (!plane(f.plane, fr)) return false;
        double px = 0, py = 0, pz = 0, sx = 0, sy = 0, sz = 0, corner = 0, blend = 0;
        if (!len(f.px, px, "x") || !len(f.py, py, "y") || !len(f.pz, pz, "z") || !len(f.sizeX, sx, "size") ||
            !len(f.sizeY, sy, "size") || !len(f.sizeZ, sz, "size") || !len(f.corner, corner, "rounding") ||
            !len(f.blend, blend, "fillet"))
            return false;
        std::vector<std::pair<Tag, Frame>> faces;
        int node = -1;
        Frame at = fr;
        at.o = fr.world(DV2(px, py), pz);
        switch (f.kind) {
        case FeatureKind::Box: {
            if (!(sx > 0 && sy > 0 && sz > 0)) return fail("every size must be above zero");
            Frame c = at;
            c.o = at.o + at.n * (0.5 * sz);
            node = m_b.prog.box(c, DV3(0.5 * sx, 0.5 * sy, 0.5 * sz), corner, f.id);
            const DV3 h(0.5 * sx, 0.5 * sy, 0.5 * sz);
            const auto face = [&](int role, DV3 o, DV3 u, DV3 v) {
                Frame q;
                q.o = o;
                q.u = u;
                q.v = v;
                q.n = glm::cross(u, v);
                faces.push_back({makeTag(f.id, 0, role), q});
            };
            face(kRoleBox + 0, c.o - c.u * h.x, -c.v, c.n);
            face(kRoleBox + 1, c.o + c.u * h.x, c.v, c.n);
            face(kRoleBox + 2, c.o - c.v * h.y, c.u, c.n);
            face(kRoleBox + 3, c.o + c.v * h.y, -c.u, c.n);
            face(kRoleBox + 4, c.o - c.n * h.z, c.u, -c.v);
            face(kRoleBox + 5, c.o + c.n * h.z, c.u, c.v);
            break;
        }
        case FeatureKind::Cylinder: {
            if (!(sx > 0 && sz != 0)) return fail("diameter and height must be above zero");
            node = m_b.prog.cylinder(at, 0.5 * sx, sz, f.id);
            Frame top = at;
            top.o = at.o + at.n * sz;
            faces.push_back({makeTag(f.id, 0, kRoleStart), flipped(at)});
            faces.push_back({makeTag(f.id, 0, kRoleEnd), top});
            break;
        }
        case FeatureKind::Sphere:
            if (!(sx > 0)) return fail("the diameter must be above zero");
            node = m_b.prog.sphere(at, 0.5 * sx, f.id);
            break;
        case FeatureKind::Torus:
            if (!(sx > 0 && sy > 0)) return fail("both diameters must be above zero");
            node = m_b.prog.torus(at, 0.5 * sx, 0.5 * sy, f.id);
            break;
        default:
            return false;
        }
        return apply(f, node, std::move(faces), blend, f.chamfer);
    }

    bool hole(Feature& f) {
        const Feature* sk = m_d.feature(f.sketchId);
        if (!sk || sk->kind != FeatureKind::Sketch) return fail("pick the sketch whose points the holes go at");
        if (!m_b.sketchFrames.count(sk->id)) return fail(sk->name + " is not built");
        const Frame fr = sketchFrame(m_b, sk->id);
        std::vector<DV2> at;
        for (const SkPoint& p : sk->sketch.points) {
            if (p.fixed || p.hidden) continue;
            bool used = false;
            for (const SkCurve& c : sk->sketch.curves)
                if (c.p0 == p.id || c.p1 == p.id || c.c == p.id) used = true;
            if (!used) at.push_back(p.p);
        }
        if (at.empty()) return fail("draw a point in " + sk->name + " for every hole");
        double dia = 0, depth = 0, cb = 0, cbd = 0, cs = 0;
        if (!len(f.holeDia, dia, "diameter") || !len(f.holeDepth, depth, "depth") || !len(f.cbDia, cb, "counterbore") ||
            !len(f.cbDepth, cbd, "counterbore depth") || !len(f.csDia, cs, "countersink"))
            return false;
        if (!(dia > 0.0)) return fail("the diameter must be above zero");
        const double R = 0.5 * dia;
        if (f.through) {
            DV3 lo(0.0), hi(0.0);
            for (const BuiltBody& bb : m_b.bodies)
                if (m_b.prog.valid(bb.root)) {
                    lo = glm::min(lo, m_b.prog.nodes[static_cast<std::size_t>(bb.root)].lo);
                    hi = glm::max(hi, m_b.prog.nodes[static_cast<std::size_t>(bb.root)].hi);
                }
            depth = 2.0 * glm::length(hi - lo) + 10.0;
        }
        if (!(depth > 0.0)) return fail("the depth must be above zero");
        const double top = -std::max(1.0, R);   // starts above the face, so it opens cleanly
        const double tip = f.drillPoint && !f.through ? R / std::tan(59.0 * kPi / 180.0) : 0.0;
        std::vector<DV2> poly;
        poly.push_back({0.0, top});
        if (f.holeType == HoleType::Counterbore && cb > dia) {
            poly.push_back({0.5 * cb, top});
            poly.push_back({0.5 * cb, std::min(cbd, depth)});
            poly.push_back({R, std::min(cbd, depth)});
        } else if (f.holeType == HoleType::Countersink && cs > dia) {
            const double rc = 0.5 * cs;
            poly.push_back({rc - top, top});
            poly.push_back({R, rc - R});
        } else {
            poly.push_back({R, top});
        }
        poly.push_back({R, depth});
        poly.push_back({0.0, depth + tip});
        Shape2 s;
        for (std::size_t i = 0; i < poly.size(); ++i) {
            Seg2 g;
            g.a = poly[i];
            g.b = poly[(i + 1) % poly.size()];
            g.curve = static_cast<int>(i);
            s.segs.push_back(g);
        }
        const int sh = m_b.prog.shape(s);
        int all = -1;
        for (const DV2& p : at) {
            Frame rf;
            rf.o = fr.world(p);
            rf.n = -fr.n;
            rf.u = fr.u;
            rf.v = glm::cross(rf.n, rf.u);
            const int node = m_b.prog.revolve(rf, sh, 2.0 * kPi, f.id);
            all = all < 0 ? node : m_b.prog.boolean(NodeKind::Union, all, node, 0.0, false, f.id);
        }
        f.info = std::to_string(at.size()) + " hole" + (at.size() == 1 ? "" : "s");
        Op keep = f.op;
        f.op = Op::Cut;
        const bool ok = apply(f, all, {}, 0.0, false);
        f.op = keep;
        return ok;
    }

    bool shell(Feature& f) {
        if (m_b.bodies.empty()) return fail("there is no body to shell");
        const int target = f.body >= 0 ? f.body : static_cast<int>(m_b.bodies.size()) - 1;
        if (target >= static_cast<int>(m_b.bodies.size())) return fail("there is no body " + std::to_string(target + 1));
        double t = 0.0;
        if (!len(f.thickness, t, "thickness")) return false;
        if (!(t > 0.0)) return fail("the wall must be thicker than zero");
        std::vector<glm::dvec4> open;
        int gone = 0;
        for (Tag tag : f.openFaces) {
            const auto it = m_b.faces.find(tag);
            if (it == m_b.faces.end()) { ++gone; continue; }
            open.push_back(glm::dvec4(it->second.n, glm::dot(it->second.n, it->second.o)));
        }
        BuiltBody& bb = m_b.bodies[static_cast<std::size_t>(target)];
        bb.root = m_b.prog.shell(bb.root, t, std::move(open), f.id);
        f.info = f.openFaces.empty() ? "closed (hollow inside)"
                                     : std::to_string(f.openFaces.size() - static_cast<std::size_t>(gone)) + " face(s) open";
        if (gone) fail(std::to_string(gone) + " open face(s) are no longer there");
        return true;
    }

    // Pattern and Mirror: the motions, then the copies.
    bool copies(Feature& f) {
        std::vector<glm::dmat4> motions;
        if (f.kind == FeatureKind::Mirror) {
            Frame fr;
            if (!plane(f.mirrorPlane, fr)) return false;
            motions.push_back(mirrorAcross(fr.o, fr.n));
        } else if (f.pattern == PatternKind::Linear) {
            int n1 = 1, n2 = 1;
            double s1 = 0, s2 = 0;
            if (!cnt(f.count1, n1, "count") || !cnt(f.count2, n2, "second count") || !len(f.spacing1, s1, "spacing") ||
                !len(f.spacing2, s2, "second spacing"))
                return false;
            if (n1 * n2 > 2000) return fail("more than 2000 copies");
            for (int j = 0; j < n2; ++j)
                for (int i = 0; i < n1; ++i)
                    if (i || j) motions.push_back(translation(axisVec(f.dir1) * (s1 * i) + axisVec(f.dir2) * (s2 * j)));
        } else {
            int n = 1;
            double total = 360.0, px = 0, py = 0, pz = 0;
            if (!cnt(f.count, n, "count") || !ang(f.totalAngle, total, "angle") || !len(f.px, px, "x") ||
                !len(f.py, py, "y") || !len(f.pz, pz, "z"))
                return false;
            if (n > 2000) return fail("more than 2000 copies");
            const double step = std::abs(std::abs(total) - 360.0) < 1e-9 ? total / n : (n > 1 ? total / (n - 1) : 0.0);
            for (int k = 1; k < n; ++k)
                motions.push_back(rotationAbout(DV3(px, py, pz), axisVec(f.axisDir), step * k * kPi / 180.0));
        }
        if (motions.empty()) { f.info = "no copies"; return true; }

        if (f.ofBody) {
            if (m_b.bodies.empty()) return fail("there is no body to copy");
            const int target = f.body >= 0 ? f.body : static_cast<int>(m_b.bodies.size()) - 1;
            if (target >= static_cast<int>(m_b.bodies.size())) return fail("there is no body " + std::to_string(target + 1));
            BuiltBody& bb = m_b.bodies[static_cast<std::size_t>(target)];
            const int base = bb.root;
            int u = base;
            for (std::size_t k = 0; k < motions.size(); ++k) {
                const int c = m_b.prog.transform(base, glm::inverse(motions[k]), copyInstance(f.id, static_cast<int>(k) + 1));
                u = m_b.prog.boolean(NodeKind::Union, u, c, 0.0, false, f.id);
            }
            bb.root = u;
            // The faces seen so far, copied.
            std::vector<std::pair<Tag, Frame>> add;
            for (const auto& [tag, fr] : m_b.faces)
                for (std::size_t k = 0; k < motions.size(); ++k)
                    add.push_back({withInstance(tag, (tagInstance(tag) * 31 + copyInstance(f.id, static_cast<int>(k) + 1)) & 0xffff),
                                   moved(fr, motions[k])});
            for (auto& [tag, fr] : add) m_b.faces[tag] = fr;
            f.info = std::to_string(motions.size() + 1) + " copies of the body";
            return true;
        }

        if (f.sources.empty()) return fail("pick the features to copy");
        int done = 0;
        for (int sid : f.sources) {
            const auto it = m_tools.find(sid);
            const Feature* src = m_d.feature(sid);
            if (!src) { fail("a copied feature was deleted"); continue; }
            if (m_d.indexOf(sid) > m_d.indexOf(f.id)) { fail(src->name + " comes after it"); continue; }
            if (it == m_tools.end()) { fail(src->name + " made no solid (is it built?)"); continue; }
            const Tool& t = it->second;
            if (t.body < 0 || t.body >= static_cast<int>(m_b.bodies.size())) continue;
            int u = -1;
            for (std::size_t k = 0; k < motions.size(); ++k) {
                const int inst = copyInstance(f.id, static_cast<int>(k) + 1);
                const int c = m_b.prog.transform(t.node, glm::inverse(motions[k]), inst);
                u = u < 0 ? c : m_b.prog.boolean(NodeKind::Union, u, c, 0.0, false, sid);
                for (const auto& [tag, fr] : t.faces) {
                    const Frame mf = moved(fr, motions[k]);
                    m_b.faces[withInstance(tag, inst)] = t.op == Op::Cut ? flipped(mf) : mf;
                }
            }
            BuiltBody& bb = m_b.bodies[static_cast<std::size_t>(t.body)];
            const NodeKind k = t.op == Op::Cut ? NodeKind::Subtract : t.op == Op::Intersect ? NodeKind::Intersect
                                                                                          : NodeKind::Union;
            bb.root = m_b.prog.boolean(k, bb.root, u, t.blend, t.chamfer, sid);
            ++done;
        }
        f.info = std::to_string(done) + " feature(s), " + std::to_string(motions.size() + 1) + " each";
        return done > 0;
    }

    Design& m_d;
    Build&  m_b;
    std::string m_err, m_warn;
    std::unordered_map<int, Tool> m_tools;
};

const char* const kKindNames[] = {"Sketch", "Extrude", "Revolve", "Box", "Cylinder", "Sphere",
                                  "Torus", "Hole", "Shell", "Pattern", "Mirror"};

} // namespace

const char* kindName(FeatureKind k) {
    const int i = static_cast<int>(k);
    return i >= 0 && i < 11 ? kKindNames[i] : "?";
}

const char* opName(Op o) {
    switch (o) {
    case Op::NewBody:   return "New body";
    case Op::Join:      return "Join";
    case Op::Cut:       return "Cut";
    case Op::Intersect: return "Intersect";
    }
    return "?";
}

// --- The design ------------------------------------------------------------------------

Feature* Design::feature(int id) {
    for (Feature& f : features)
        if (f.id == id) return &f;
    return nullptr;
}
const Feature* Design::feature(int id) const { return const_cast<Design*>(this)->feature(id); }

int Design::indexOf(int id) const {
    for (std::size_t i = 0; i < features.size(); ++i)
        if (features[i].id == id) return static_cast<int>(i);
    return -1;
}

std::string Design::uniqueName(FeatureKind k) const {
    for (int n = 1;; ++n) {
        const std::string s = std::string(kindName(k)) + " " + std::to_string(n);
        bool used = false;
        for (const Feature& f : features)
            if (f.name == s) used = true;
        if (!used) return s;
    }
}

Feature& Design::add(FeatureKind k) {
    Feature f;
    f.id = nextId++;
    f.kind = k;
    f.name = uniqueName(k);
    if (k == FeatureKind::Box || k == FeatureKind::Cylinder || k == FeatureKind::Sphere || k == FeatureKind::Torus) {
        if (k == FeatureKind::Sphere) f.sizeX = "20";
        if (k == FeatureKind::Torus) { f.sizeX = "30"; f.sizeY = "8"; }
    }
    const int at = rollback >= 0 && rollback + 1 < static_cast<int>(features.size()) ? rollback + 1
                                                                                     : static_cast<int>(features.size());
    features.insert(features.begin() + at, std::move(f));
    if (rollback >= 0) rollback = at;
    return features[static_cast<std::size_t>(at)];
}

BodyStyle& Design::bodyStyle(int i) {
    static const glm::vec3 palette[] = {
        {0.36f, 0.62f, 0.86f}, {0.93f, 0.45f, 0.13f}, {0.40f, 0.72f, 0.42f}, {0.85f, 0.30f, 0.38f},
        {0.62f, 0.50f, 0.85f}, {0.90f, 0.78f, 0.25f}, {0.30f, 0.75f, 0.75f}, {0.60f, 0.60f, 0.62f},
    };
    while (static_cast<int>(bodies.size()) <= i) {
        BodyStyle s;
        const int k = static_cast<int>(bodies.size());
        s.name = "Body " + std::to_string(k + 1);
        s.color = palette[k % 8];
        bodies.push_back(s);
    }
    return bodies[static_cast<std::size_t>(i)];
}

Build rebuild(Design& d) {
    Build b;
    Builder(d, b).run();
    return b;
}

Frame basePlane(int base) {
    Frame f;
    if (base == 1) {   // XZ, the front: seen from -Y
        f.u = DV3(1, 0, 0);
        f.v = DV3(0, 0, 1);
        f.n = DV3(0, -1, 0);
    } else if (base == 2) {   // YZ, the right: seen from +X
        f.u = DV3(0, 1, 0);
        f.v = DV3(0, 0, 1);
        f.n = DV3(1, 0, 0);
    }
    return f;
}

Frame sketchFrame(const Build& b, int featureId) {
    const auto it = b.sketchFrames.find(featureId);
    return it == b.sketchFrames.end() ? basePlane(0) : it->second;
}

std::string faceName(const Design& d, Tag t) {
    if (t == kNoTag) return "nothing";
    const Feature* f = d.feature(tagFeature(t));
    std::string s = f ? f->name : "a deleted feature";
    const int role = tagRole(t);
    if (role >= kRoleSide) {
        s += ", side of curve " + std::to_string(role - kRoleSide);
    } else {
        static const char* const box[] = {"-X", "+X", "-Y", "+Y", "-Z", "+Z"};
        switch (role) {
        case kRoleStart:      s += ", start face"; break;
        case kRoleEnd:        s += ", end face"; break;
        case kRoleStartRound: s += ", start edge round"; break;
        case kRoleEndRound:   s += ", end edge round"; break;
        case kRoleBlend:      s += ", fillet"; break;
        case kRoleShell:      s += ", inside wall"; break;
        case kRoleBoxRound:   s += ", rounded edge"; break;
        case kRoleCylSide:    s += ", side"; break;
        case kRoleSphere:     s += ", surface"; break;
        case kRoleTorus:      s += ", surface"; break;
        default:
            if (role >= kRoleBox && role < kRoleBox + 6) s += std::string(", ") + box[role - kRoleBox] + " face";
            break;
        }
    }
    if (tagInstance(t) & kInsideBit) s += " (inside)";
    if (tagInstance(t) & ~kInsideBit) s += " (copy)";
    return s;
}

int cellsAcross(int quality) { return quality <= 0 ? 100 : quality == 1 ? 200 : 400; }

double toleranceOf(int quality) { return quality <= 0 ? 0.05 : quality == 1 ? 0.02 : 0.01; }

bool meshBodies(const Design& d, const Build& b, int quality, std::vector<SolidMesh>& out, std::string& err,
                const std::atomic<bool>* cancel) {
    out.assign(b.bodies.size(), SolidMesh{});
    bool ok = true;
    const double cell = cellFor(b.lo, b.hi, cellsAcross(quality), 0.03);
    for (std::size_t i = 0; i < b.bodies.size(); ++i) {
        if (i < d.bodies.size() && !d.bodies[i].visible) continue;
        MeshOptions mo;
        mo.cell = cell;
        mo.tolerance = toleranceOf(quality);
        mo.cancel = cancel;
        std::string e;
        if (!meshSolid(b.prog, b.bodies[i].root, mo, out[i], e)) {
            if (cancel && cancel->load()) { err = "cancelled"; return false; }
            if (err.empty()) err = "Body " + std::to_string(i + 1) + ": " + e;
            ok = false;
        }
    }
    return ok;
}

double density(const std::string& m) {
    if (m == "PETG") return 1.27;
    if (m == "ABS") return 1.04;
    if (m == "ASA") return 1.07;
    if (m == "TPU") return 1.21;
    if (m == "Nylon") return 1.14;
    if (m == "Resin") return 1.15;
    if (m == "Aluminium") return 2.70;
    if (m == "Steel") return 7.85;
    if (m == "Wood") return 0.60;
    return 1.24;   // PLA
}

const std::vector<std::string>& materials() {
    static const std::vector<std::string> m = {"PLA", "PETG", "ABS", "ASA", "TPU", "Nylon", "Resin",
                                               "Aluminium", "Steel", "Wood"};
    return m;
}

// --- JSON ---------------------------------------------------------------------------------

namespace {

nlohmann::json planeJson(const PlaneRef& p) {
    nlohmann::json j;
    j["base"] = p.base;
    if (p.base == 3) j["face"] = p.face;
    if (!p.offset.empty()) j["offset"] = p.offset;
    if (p.flip) j["flip"] = true;
    return j;
}
PlaneRef jsonPlane(const nlohmann::json& j) {
    PlaneRef p;
    if (!j.is_object()) return p;
    p.base = j.value("base", 0);
    p.face = j.value("face", kNoTag);
    p.offset = j.value("offset", std::string());
    p.flip = j.value("flip", false);
    return p;
}

nlohmann::json sketchJson(const Sketch& s) {
    nlohmann::json j;
    nlohmann::json pts = nlohmann::json::array(), crv = nlohmann::json::array(), cst = nlohmann::json::array();
    for (const SkPoint& p : s.points)
        pts.push_back({p.id, p.p.x, p.p.y, (p.fixed ? 1 : 0) | (p.hidden ? 2 : 0) | (p.construction ? 4 : 0)});
    for (const SkCurve& c : s.curves)
        crv.push_back({c.id, static_cast<int>(c.type), c.p0, c.p1, c.c, c.r, (c.construction ? 1 : 0) | (c.fixed ? 2 : 0)});
    for (const SkConstraint& c : s.cons) {
        nlohmann::json k;
        k["id"] = c.id;
        k["t"] = static_cast<int>(c.type);
        k["a"] = c.a;
        if (c.b >= 0) k["b"] = c.b;
        if (c.c >= 0) k["c"] = c.c;
        if (!c.expr.empty()) k["e"] = c.expr;
        if (isDimension(c.type) || c.type == ConType::Fix) k["v"] = c.value;
        if (c.type == ConType::Fix || isDimension(c.type)) k["at"] = {c.at.x, c.at.y};
        if (c.reference) k["ref"] = true;
        if (c.sense) k["s"] = c.sense;
        cst.push_back(std::move(k));
    }
    j["points"] = std::move(pts);
    j["curves"] = std::move(crv);
    j["cons"] = std::move(cst);
    j["nextId"] = s.nextId;
    return j;
}

Sketch jsonSketch(const nlohmann::json& j) {
    Sketch s;
    if (!j.is_object()) return Sketch::blank();
    for (const nlohmann::json& p : j.value("points", nlohmann::json::array())) {
        if (!p.is_array() || p.size() < 4) continue;
        SkPoint q;
        q.id = p[0].get<int>();
        q.p = {p[1].get<double>(), p[2].get<double>()};
        const int fl = p[3].get<int>();
        q.fixed = fl & 1;
        q.hidden = fl & 2;
        q.construction = fl & 4;
        s.points.push_back(q);
    }
    for (const nlohmann::json& c : j.value("curves", nlohmann::json::array())) {
        if (!c.is_array() || c.size() < 7) continue;
        SkCurve q;
        q.id = c[0].get<int>();
        q.type = static_cast<CurveType>(c[1].get<int>());
        q.p0 = c[2].get<int>();
        q.p1 = c[3].get<int>();
        q.c = c[4].get<int>();
        q.r = c[5].get<double>();
        const int fl = c[6].get<int>();
        q.construction = fl & 1;
        q.fixed = fl & 2;
        s.curves.push_back(q);
    }
    for (const nlohmann::json& k : j.value("cons", nlohmann::json::array())) {
        SkConstraint c;
        c.id = k.value("id", 0);
        c.type = static_cast<ConType>(k.value("t", 0));
        c.a = k.value("a", -1);
        c.b = k.value("b", -1);
        c.c = k.value("c", -1);
        c.expr = k.value("e", std::string());
        c.value = k.value("v", 0.0);
        if (k.contains("at") && k["at"].is_array() && k["at"].size() == 2) c.at = {k["at"][0].get<double>(), k["at"][1].get<double>()};
        c.reference = k.value("ref", false);
        c.sense = k.value("s", 0);
        s.cons.push_back(std::move(c));
    }
    s.nextId = j.value("nextId", kFirstUserId);
    // The reference is always there (a file from before it was, or a damaged one).
    if (!s.point(kOrigin) || !s.curve(kXAxis) || !s.curve(kYAxis)) {
        Sketch b = Sketch::blank();
        for (const SkPoint& p : b.points)
            if (!s.point(p.id)) s.points.push_back(p);
        for (const SkCurve& c : b.curves)
            if (!s.curve(c.id)) s.curves.push_back(c);
    }
    for (const SkPoint& p : s.points) s.nextId = std::max(s.nextId, p.id + 1);
    for (const SkCurve& c : s.curves) s.nextId = std::max(s.nextId, c.id + 1);
    for (const SkConstraint& c : s.cons) s.nextId = std::max(s.nextId, c.id + 1);
    return s;
}

nlohmann::json colJson(const glm::vec3& c) { return nlohmann::json::array({c.r, c.g, c.b}); }
glm::vec3 jsonCol(const nlohmann::json& j, const glm::vec3& def) {
    if (!j.is_array() || j.size() != 3) return def;
    return {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
}

} // namespace

void save(nlohmann::json& j, const Design& d) {
    j["name"] = d.name;
    j["nextId"] = d.nextId;
    j["rollback"] = d.rollback;
    j["quality"] = d.quality;
    j["material"] = d.material;
    j["activeVariant"] = d.activeVariant;
    nlohmann::json ps = nlohmann::json::array();
    for (const Param& p : d.params) ps.push_back({{"name", p.name}, {"expr", p.expr}, {"comment", p.comment}});
    j["params"] = std::move(ps);
    nlohmann::json vs = nlohmann::json::array();
    for (const Variant& v : d.variants) {
        nlohmann::json vals = nlohmann::json::array();
        for (const auto& [n, e] : v.values) vals.push_back({n, e});
        vs.push_back({{"name", v.name}, {"values", std::move(vals)}});
    }
    j["variants"] = std::move(vs);
    nlohmann::json bs = nlohmann::json::array();
    for (const BodyStyle& b : d.bodies) bs.push_back({{"name", b.name}, {"color", colJson(b.color)}, {"visible", b.visible}});
    j["bodies"] = std::move(bs);
    nlohmann::json fs = nlohmann::json::array();
    for (const Feature& f : d.features) {
        nlohmann::json k;
        k["id"] = f.id;
        k["kind"] = kindName(f.kind);
        k["name"] = f.name;
        if (f.suppressed) k["suppressed"] = true;
        switch (f.kind) {
        case FeatureKind::Sketch:
            k["plane"] = planeJson(f.plane);
            k["sketch"] = sketchJson(f.sketch);
            break;
        case FeatureKind::Extrude:
        case FeatureKind::Revolve: {
            k["sketch"] = f.sketchId;
            nlohmann::json pr = nlohmann::json::array();
            for (const ProfileRef& p : f.profiles) pr.push_back(p.curves);
            k["profiles"] = std::move(pr);
            k["extent"] = static_cast<int>(f.extent);
            k["distance"] = f.distance;
            k["distance2"] = f.distance2;
            k["taper"] = f.taper;
            k["flip"] = f.flip;
            k["axis"] = f.axis;
            k["angle"] = f.angle;
            k["roundStart"] = f.roundStart;
            k["roundEnd"] = f.roundEnd;
            break;
        }
        case FeatureKind::Box:
        case FeatureKind::Cylinder:
        case FeatureKind::Sphere:
        case FeatureKind::Torus:
            k["plane"] = planeJson(f.plane);
            k["at"] = {f.px, f.py, f.pz};
            k["size"] = {f.sizeX, f.sizeY, f.sizeZ};
            k["corner"] = f.corner;
            break;
        case FeatureKind::Hole:
            k["sketch"] = f.sketchId;
            k["holeType"] = static_cast<int>(f.holeType);
            k["dia"] = f.holeDia;
            k["depth"] = f.holeDepth;
            k["through"] = f.through;
            k["cbDia"] = f.cbDia;
            k["cbDepth"] = f.cbDepth;
            k["csDia"] = f.csDia;
            k["drillPoint"] = f.drillPoint;
            break;
        case FeatureKind::Shell:
            k["thickness"] = f.thickness;
            k["open"] = f.openFaces;
            break;
        case FeatureKind::Pattern:
        case FeatureKind::Mirror:
            k["sources"] = f.sources;
            k["ofBody"] = f.ofBody;
            k["pattern"] = static_cast<int>(f.pattern);
            k["dir"] = {f.dir1, f.dir2};
            k["count1"] = f.count1;
            k["spacing1"] = f.spacing1;
            k["count2"] = f.count2;
            k["spacing2"] = f.spacing2;
            k["axisDir"] = f.axisDir;
            k["count"] = f.count;
            k["totalAngle"] = f.totalAngle;
            k["at"] = {f.px, f.py, f.pz};
            k["mirrorPlane"] = planeJson(f.mirrorPlane);
            break;
        }
        k["op"] = static_cast<int>(f.op);
        k["body"] = f.body;
        k["blend"] = f.blend;
        k["chamfer"] = f.chamfer;
        fs.push_back(std::move(k));
    }
    j["features"] = std::move(fs);
}

void load(const nlohmann::json& j, Design& d) {
    d = Design{};
    if (!j.is_object()) return;
    d.name = j.value("name", d.name);
    d.nextId = j.value("nextId", 1);
    d.rollback = j.value("rollback", -1);
    d.quality = std::clamp(j.value("quality", 1), 0, 2);
    d.material = j.value("material", d.material);
    d.activeVariant = j.value("activeVariant", -1);
    for (const nlohmann::json& p : j.value("params", nlohmann::json::array())) {
        Param q;
        q.name = p.value("name", std::string());
        q.expr = p.value("expr", std::string());
        q.comment = p.value("comment", std::string());
        d.params.push_back(std::move(q));
    }
    for (const nlohmann::json& v : j.value("variants", nlohmann::json::array())) {
        Variant q;
        q.name = v.value("name", std::string());
        for (const nlohmann::json& e : v.value("values", nlohmann::json::array()))
            if (e.is_array() && e.size() == 2) q.values.push_back({e[0].get<std::string>(), e[1].get<std::string>()});
        d.variants.push_back(std::move(q));
    }
    if (d.activeVariant >= static_cast<int>(d.variants.size())) d.activeVariant = -1;
    for (const nlohmann::json& b : j.value("bodies", nlohmann::json::array())) {
        BodyStyle s;
        s.name = b.value("name", std::string("Body"));
        s.color = jsonCol(b.value("color", nlohmann::json()), s.color);
        s.visible = b.value("visible", true);
        d.bodies.push_back(std::move(s));
    }
    const auto str3 = [](const nlohmann::json& a, std::string& x, std::string& y, std::string& z) {
        if (!a.is_array() || a.size() != 3) return;
        x = a[0].get<std::string>();
        y = a[1].get<std::string>();
        z = a[2].get<std::string>();
    };
    for (const nlohmann::json& k : j.value("features", nlohmann::json::array())) {
        Feature f;
        f.id = k.value("id", 0);
        const std::string kind = k.value("kind", std::string("Sketch"));
        bool known = false;
        for (int i = 0; i < 11; ++i)
            if (kind == kKindNames[i]) { f.kind = static_cast<FeatureKind>(i); known = true; }
        if (!known || f.id <= 0) continue;
        f.name = k.value("name", std::string(kindName(f.kind)));
        f.suppressed = k.value("suppressed", false);
        f.plane = jsonPlane(k.value("plane", nlohmann::json()));
        if (f.kind == FeatureKind::Sketch) f.sketch = jsonSketch(k.value("sketch", nlohmann::json()));
        else f.sketchId = k.value("sketch", 0);
        for (const nlohmann::json& p : k.value("profiles", nlohmann::json::array()))
            if (p.is_array()) f.profiles.push_back({p.get<std::vector<int>>()});
        f.extent = static_cast<Extent>(std::clamp(k.value("extent", 0), 0, 2));
        f.distance = k.value("distance", f.distance);
        f.distance2 = k.value("distance2", f.distance2);
        f.taper = k.value("taper", f.taper);
        f.flip = k.value("flip", false);
        f.axis = k.value("axis", f.axis);
        f.angle = k.value("angle", f.angle);
        f.roundStart = k.value("roundStart", f.roundStart);
        f.roundEnd = k.value("roundEnd", f.roundEnd);
        if (k.contains("at")) str3(k["at"], f.px, f.py, f.pz);
        if (k.contains("size")) str3(k["size"], f.sizeX, f.sizeY, f.sizeZ);
        f.corner = k.value("corner", f.corner);
        f.holeType = static_cast<HoleType>(std::clamp(k.value("holeType", 0), 0, 2));
        f.holeDia = k.value("dia", f.holeDia);
        f.holeDepth = k.value("depth", f.holeDepth);
        f.through = k.value("through", f.through);
        f.cbDia = k.value("cbDia", f.cbDia);
        f.cbDepth = k.value("cbDepth", f.cbDepth);
        f.csDia = k.value("csDia", f.csDia);
        f.drillPoint = k.value("drillPoint", f.drillPoint);
        f.thickness = k.value("thickness", f.thickness);
        f.openFaces = k.value("open", std::vector<Tag>{});
        f.sources = k.value("sources", std::vector<int>{});
        f.ofBody = k.value("ofBody", false);
        f.pattern = static_cast<PatternKind>(std::clamp(k.value("pattern", 0), 0, 1));
        if (k.contains("dir") && k["dir"].is_array() && k["dir"].size() == 2) {
            f.dir1 = std::clamp(k["dir"][0].get<int>(), 0, 2);
            f.dir2 = std::clamp(k["dir"][1].get<int>(), 0, 2);
        }
        f.count1 = k.value("count1", f.count1);
        f.spacing1 = k.value("spacing1", f.spacing1);
        f.count2 = k.value("count2", f.count2);
        f.spacing2 = k.value("spacing2", f.spacing2);
        f.axisDir = std::clamp(k.value("axisDir", 2), 0, 2);
        f.count = k.value("count", f.count);
        f.totalAngle = k.value("totalAngle", f.totalAngle);
        f.mirrorPlane = jsonPlane(k.value("mirrorPlane", nlohmann::json()));
        f.op = static_cast<Op>(std::clamp(k.value("op", 0), 0, 3));
        f.body = k.value("body", -1);
        f.blend = k.value("blend", f.blend);
        f.chamfer = k.value("chamfer", false);
        d.nextId = std::max(d.nextId, f.id + 1);
        d.features.push_back(std::move(f));
    }
    if (d.rollback >= static_cast<int>(d.features.size())) d.rollback = -1;
}

Design starter() {
    Design d;
    d.params.push_back({"Width", "40 mm", "across (X)", {}, {}});
    d.params.push_back({"Depth", "30 mm", "front to back (Y)", {}, {}});
    d.params.push_back({"Height", "10 mm", "up (Z)", {}, {}});
    Feature& s = d.add(FeatureKind::Sketch);
    Sketch& k = s.sketch;
    const int a = k.addPoint({-20, -15}), b = k.addPoint({20, -15}), c = k.addPoint({20, 15}), e = k.addPoint({-20, 15});
    const int l0 = k.addLine(a, b), l1 = k.addLine(b, c), l2 = k.addLine(c, e), l3 = k.addLine(e, a);
    k.addCon(ConType::Horizontal, l0);
    k.addCon(ConType::Horizontal, l2);
    k.addCon(ConType::Vertical, l1);
    k.addCon(ConType::Vertical, l3);
    k.addCon(ConType::Symmetric, a, b, kYAxis);
    k.addCon(ConType::Symmetric, a, e, kXAxis);
    const int w = k.addCon(ConType::Distance, l0, -1, -1, "Width");
    k.con(w)->value = 40.0;
    k.con(w)->at = {0.0, -22.0};
    const int h = k.addCon(ConType::Distance, l3, -1, -1, "Depth");
    k.con(h)->value = 30.0;
    k.con(h)->at = {-27.0, 0.0};
    Feature& x = d.add(FeatureKind::Extrude);
    x.sketchId = d.features.front().id;
    x.distance = "Height";
    return d;
}

Design demo() {
    Design d;
    d.name = "Bracket";
    d.features.reserve(16);
    d.params = {
        {"Width", "60 mm", "the plate across", {}, {}},
        {"Depth", "40 mm", "the plate front to back", {}, {}},
        {"Thick", "5 mm", "the plate", {}, {}},
        {"Edge", "7 mm", "from the plate's edge to a hole's centre", {}, {}},
        {"HoleDia", "3.4 mm", "M3 clearance", {}, {}},
        {"BossDia", "18 mm", "", {}, {}},
        {"BossH", "16 mm", "above the plate", {}, {}},
        {"Wall", "2.4 mm", "of the cup in the boss", {}, {}},
        {"Fillet", "3 mm", "where the boss meets the plate", {}, {}},
    };
    Variant m4;
    m4.name = "M4";
    m4.values = {{"HoleDia", "4.5 mm"}, {"Edge", "8 mm"}};
    Variant big;
    big.name = "Large";
    big.values = {{"Width", "90 mm"}, {"Depth", "60 mm"}, {"BossDia", "26 mm"}, {"BossH", "24 mm"}};
    d.variants = {m4, big};

    // The plate.
    Feature& s1 = d.add(FeatureKind::Sketch);
    {
        Sketch& k = s1.sketch;
        const int a = k.addPoint({-30, -20}), b = k.addPoint({30, -20}), c = k.addPoint({30, 20}), e = k.addPoint({-30, 20});
        const int l0 = k.addLine(a, b), l1 = k.addLine(b, c), l2 = k.addLine(c, e), l3 = k.addLine(e, a);
        k.addCon(ConType::Horizontal, l0);
        k.addCon(ConType::Horizontal, l2);
        k.addCon(ConType::Vertical, l1);
        k.addCon(ConType::Vertical, l3);
        k.addCon(ConType::Symmetric, a, b, kYAxis);
        k.addCon(ConType::Symmetric, a, e, kXAxis);
        const int w = k.addCon(ConType::Distance, l0, -1, -1, "Width");
        k.con(w)->value = 60.0;
        k.con(w)->at = {0.0, -27.0};
        const int h = k.addCon(ConType::Distance, l1, -1, -1, "Depth");
        k.con(h)->value = 40.0;
        k.con(h)->at = {37.0, 0.0};
    }
    const int s1id = s1.id;
    Feature& plate = d.add(FeatureKind::Extrude);
    plate.name = "Plate";
    plate.sketchId = s1id;
    plate.distance = "Thick";
    plate.roundEnd = "1 mm";
    const int plateId = plate.id;

    // One counterbored hole in a corner, patterned to all four.
    Feature& s2 = d.add(FeatureKind::Sketch);
    s2.plane.base = 3;
    s2.plane.face = makeTag(plateId, 0, kRoleEnd);
    {
        Sketch& k = s2.sketch;
        const int p = k.addPoint({-23, -13});
        SkConstraint hx;
        hx.id = k.nextId++;
        hx.type = ConType::HDistance;
        hx.a = kOrigin;
        hx.b = p;
        hx.expr = "Width / 2 - Edge";
        hx.value = 23.0;
        hx.sense = -1;
        hx.at = {-11.5, -4.0};
        k.cons.push_back(hx);
        SkConstraint vy = hx;
        vy.id = k.nextId++;
        vy.type = ConType::VDistance;
        vy.expr = "Depth / 2 - Edge";
        vy.value = 13.0;
        vy.at = {-27.0, -6.5};
        k.cons.push_back(vy);
    }
    const int s2id = s2.id;
    Feature& hole = d.add(FeatureKind::Hole);
    hole.name = "Screw hole";
    hole.sketchId = s2id;
    hole.holeType = HoleType::Counterbore;
    hole.holeDia = "HoleDia";
    hole.cbDia = "HoleDia * 1.9";
    hole.cbDepth = "HoleDia";
    const int holeId = hole.id;
    Feature& pat = d.add(FeatureKind::Pattern);
    pat.name = "Four holes";
    pat.sources = {holeId};
    pat.count1 = "2";
    pat.spacing1 = "Width - 2 * Edge";
    pat.count2 = "2";
    pat.spacing2 = "Depth - 2 * Edge";

    // The boss, filleted into the plate, a cup in it.
    Feature& s3 = d.add(FeatureKind::Sketch);
    s3.plane.base = 3;
    s3.plane.face = makeTag(plateId, 0, kRoleEnd);
    {
        Sketch& k = s3.sketch;
        const int c = k.addCircle(kOrigin, 9.0);
        const int dm = k.addCon(ConType::Diameter, c, -1, -1, "BossDia");
        k.con(dm)->value = 18.0;
        k.con(dm)->at = {12.0, 12.0};
    }
    const int s3id = s3.id;
    Feature& boss = d.add(FeatureKind::Extrude);
    boss.name = "Boss";
    boss.sketchId = s3id;
    boss.distance = "BossH";
    boss.op = Op::Join;
    boss.blend = "Fillet";
    boss.roundEnd = "1.5 mm";
    const int bossId = boss.id;
    Feature& s4 = d.add(FeatureKind::Sketch);
    s4.plane.base = 3;
    s4.plane.face = makeTag(bossId, 0, kRoleEnd);
    {
        Sketch& k = s4.sketch;
        const int c = k.addCircle(kOrigin, 6.6);
        const int dm = k.addCon(ConType::Diameter, c, -1, -1, "BossDia - 2 * Wall");
        k.con(dm)->value = 13.2;
        k.con(dm)->at = {10.0, 10.0};
    }
    const int s4id = s4.id;
    Feature& cup = d.add(FeatureKind::Extrude);
    cup.name = "Cup";
    cup.sketchId = s4id;
    cup.distance = "BossH - 2 mm";
    cup.op = Op::Cut;
    cup.flip = true;
    cup.blend = "0.6 mm";
    d.bodyStyle(0).name = "Bracket";
    return d;
}

// --- The scene object -------------------------------------------------------------------------

namespace {
int toByte(float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); }
} // namespace

fitzel::AssetId ensureMaterial(std::vector<MaterialDef>& mats, const glm::vec3& c) {
    char name[64];
    std::snprintf(name, sizeof name, "Part #%02X%02X%02X", toByte(c.r), toByte(c.g), toByte(c.b));
    for (MaterialDef& m : mats) {
        if (m.name != name) continue;
        m.albedo = c;
        if (!m.assetId.valid()) m.assetId = fitzel::AssetId::generate();
        return m.assetId;
    }
    MaterialDef md;
    md.assetId = fitzel::AssetId::generate();
    md.name = name;
    md.albedo = c;
    md.reflectivity = 0.0f;
    md.roughness = 0.5f;
    mats.push_back(md);
    return md.assetId;
}

std::vector<Entity> entities(const Design& d, const std::vector<SolidMesh>& meshes,
                             std::vector<MaterialDef>& materials, int& counter, const glm::vec3& at) {
    // The bodies in the scene's frame first: the root stands in their middle.
    struct Piece {
        std::size_t index;
        EditMesh mesh;
        glm::vec3 shift;   // its middle, from the design's origin
        glm::vec3 lo, hi;
    };
    std::vector<Piece> pieces;
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        if (meshes[i].tris.empty()) continue;
        const BodyStyle* st = i < d.bodies.size() ? &d.bodies[i] : nullptr;
        if (st && !st->visible) continue;
        // Re-centred on its own bounds (the Modeling panel's invariant: pick
        // box, gizmo and collider describe the shape that is there).
        Piece pc{i, toEditMesh(meshes[i]), glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f)};
        pc.shift = editmesh::recenter(pc.mesh);
        pc.mesh.bounds(pc.lo, pc.hi);
        lo = glm::min(lo, pc.shift + pc.lo);
        hi = glm::max(hi, pc.shift + pc.hi);
        pieces.push_back(std::move(pc));
    }
    const glm::vec3 centre = pieces.empty() ? glm::vec3(0.0f) : 0.5f * (lo + hi);

    std::vector<Entity> out;
    Entity root;
    root.type        = EntityType::Empty;
    root.name        = d.name;
    root.id          = counter++;
    root.parent      = -1;
    root.half        = pieces.empty() ? glm::vec3(0.01f) : glm::max(0.5f * (hi - lo), glm::vec3(1e-3f));
    root.localCenter = root.center = at + centre;
    {
        auto cc = std::make_unique<CadComponent>();
        save(cc->design, d);
        cc->centre = centre;
        root.components.items.push_back(std::move(cc));
    }
    out.push_back(std::move(root));
    const int rootId = out.front().id;
    for (Piece& pc : pieces) {
        const BodyStyle* st = pc.index < d.bodies.size() ? &d.bodies[pc.index] : nullptr;
        Entity e;
        e.type        = EntityType::Box;
        e.name        = st ? st->name : "Body " + std::to_string(pc.index + 1);
        e.id          = counter++;
        e.parent      = rootId;
        e.half        = glm::max(0.5f * (pc.hi - pc.lo), glm::vec3(1e-4f));
        e.localCenter = pc.shift - centre;
        e.center      = at + pc.shift;
        auto bc = std::make_unique<CadBodyComponent>();
        bc->index = static_cast<int>(pc.index);
        e.components.items.push_back(std::move(bc));
        auto mc = std::make_unique<MeshComponent>();
        mc->mesh = std::move(pc.mesh);
        mc->touch();
        e.components.items.push_back(std::move(mc));
        auto mt = std::make_unique<MaterialComponent>();
        mt->material = ensureMaterial(materials, st ? st->color : glm::vec3(0.6f));
        e.components.items.push_back(std::move(mt));
        auto ph = std::make_unique<PhysicsComponent>();
        ph->dynamic = false;
        e.components.items.push_back(std::move(ph));
        // Curved faces read as curved, the creases stay sharp.
        auto ms = std::make_unique<ModifierStackComponent>();
        ms->smooth = true;
        ms->smoothAngle = 30.0f;
        e.components.items.push_back(std::move(ms));
        out.push_back(std::move(e));
    }
    return out;
}

EditMesh toEditMesh(const SolidMesh& m) {
    EditMesh e;
    e.verts.reserve(m.verts.size());
    for (const DV3& p : m.verts)
        e.verts.emplace_back(static_cast<float>(p.x * 0.001), static_cast<float>(p.z * 0.001), static_cast<float>(-p.y * 0.001));
    e.faces.reserve(m.tris.size());
    for (const glm::ivec3& t : m.tris) e.faces.push_back({t.x, t.y, t.z});
    return e;
}

namespace {
// Scene files name components by type id; this lets a saved part come back as
// a design, every feature and parameter with it.
struct RegisterCad {
    RegisterCad() {
        components::registerType({"cad_design", "Parametric design",
            [] { return std::unique_ptr<ComponentBase>(std::make_unique<CadComponent>()); },
            /*addable=*/false});
        components::registerType({"cad_body", "Parametric design",
            [] { return std::unique_ptr<ComponentBase>(std::make_unique<CadBodyComponent>()); },
            /*addable=*/false});
    }
} g_registerCad;
} // namespace

} // namespace cad
