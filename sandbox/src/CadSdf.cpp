#include "CadSdf.hpp"

#include <algorithm>
#include <cmath>

namespace cad {

namespace {

constexpr double kPi  = 3.14159265358979323846;
constexpr double kTau = 2.0 * kPi;
constexpr double kHalf = 0.70710678118654752440;   // sqrt(1/2), a chamfer's slope

double wrap0(double a) {
    a = std::fmod(a, kTau);
    if (a < 0.0) a += kTau;
    return a;
}

double boxDistance(const DV3& p, const DV3& lo, const DV3& hi) {
    const DV3 d = glm::max(glm::max(lo - p, p - hi), DV3(0.0));
    return glm::length(d);
}

void grow(DV3& lo, DV3& hi, const DV3& p) {
    lo = glm::min(lo, p);
    hi = glm::max(hi, p);
}

// A rounded edge between two faces of one solid: a and b the distances to
// them (the solid where both are negative), r the radius.
double roundInter(double a, double b, double r) {
    const glm::dvec2 u = glm::max(glm::dvec2(r + a, r + b), glm::dvec2(0.0));
    return std::min(-r, std::max(a, b)) + glm::length(u);
}
double roundUnion(double a, double b, double r) {
    const glm::dvec2 u = glm::max(glm::dvec2(r - a, r - b), glm::dvec2(0.0));
    return std::max(r, std::min(a, b)) - glm::length(u);
}

} // namespace

// --- Shapes ---------------------------------------------------------------------------

void Shape2::finish() {
    lo = DV2(1e300);
    hi = DV2(-1e300);
    for (const Seg2& s : segs) {
        lo = glm::min(lo, glm::min(s.a, s.b));
        hi = glm::max(hi, glm::max(s.a, s.b));
        if (!s.arc) continue;
        for (int k = 0; k < 4; ++k) {
            const double th = k * 0.5 * kPi;
            if (wrap0(th - s.a0) <= s.sweep) {
                const DV2 p = s.c + s.r * DV2(std::cos(th), std::sin(th));
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
        }
    }
    if (segs.empty()) lo = hi = DV2(0.0);
}

double Shape2::dist(DV2 p, int* curve) const {
    int nearest = -1;
    const double d = signedDistance(segs, p, &nearest);
    if (curve) *curve = nearest >= 0 ? segs[static_cast<std::size_t>(nearest)].curve : 0;
    return d;
}

// --- Building ---------------------------------------------------------------------------

int Program::add(Node n) {
    bounds(n);
    nodes.push_back(std::move(n));
    return static_cast<int>(nodes.size()) - 1;
}

int Program::shape(Shape2 s) {
    s.finish();
    shapes.push_back(std::move(s));
    return static_cast<int>(shapes.size()) - 1;
}

int Program::extrude(const Frame& f, int sh, double z0, double z1, double taper, double roundStart, double roundEnd,
                     int feature, bool down) {
    Node n;
    n.kind = NodeKind::Extrude;
    n.f = f;
    n.shape = sh;
    n.z0 = std::min(z0, z1);
    n.z1 = std::max(z0, z1);
    n.taper = taper;
    n.down = down;
    const double hz = 0.5 * (n.z1 - n.z0);
    // round0/round1 belong to the bottom and the top cap.
    n.round0 = std::clamp(down ? roundEnd : roundStart, 0.0, 0.999 * hz);
    n.round1 = std::clamp(down ? roundStart : roundEnd, 0.0, 0.999 * hz);
    n.feature = feature;
    return add(std::move(n));
}

int Program::revolve(const Frame& f, int sh, double angle, int feature) {
    Node n;
    n.kind = NodeKind::Revolve;
    n.f = f;
    n.shape = sh;
    n.angle = std::clamp(angle, 1e-6, kTau);
    n.feature = feature;
    return add(std::move(n));
}

int Program::box(const Frame& f, DV3 half, double round, int feature) {
    Node n;
    n.kind = NodeKind::Box;
    n.f = f;
    n.half = glm::max(half, DV3(1e-6));
    n.r = std::clamp(round, 0.0, 0.999 * std::min({n.half.x, n.half.y, n.half.z}));
    n.feature = feature;
    return add(std::move(n));
}

int Program::cylinder(const Frame& f, double r, double h, int feature) {
    Node n;
    n.kind = NodeKind::Cylinder;
    n.f = f;
    n.r = std::max(r, 1e-6);
    n.h = h;
    n.feature = feature;
    return add(std::move(n));
}

int Program::sphere(const Frame& f, double r, int feature) {
    Node n;
    n.kind = NodeKind::Sphere;
    n.f = f;
    n.r = std::max(r, 1e-6);
    n.feature = feature;
    return add(std::move(n));
}

int Program::torus(const Frame& f, double ring, double tube, int feature) {
    Node n;
    n.kind = NodeKind::Torus;
    n.f = f;
    n.r = std::max(ring, 1e-6);
    n.r2 = std::max(tube, 1e-6);
    n.feature = feature;
    return add(std::move(n));
}

int Program::boolean(NodeKind k, int a, int b, double blend, bool chamfer, int feature) {
    if (!valid(b)) return a;
    if (!valid(a)) return k == NodeKind::Union ? b : a;
    Node n;
    n.kind = k;
    n.a = a;
    n.b = b;
    n.blend = std::max(0.0, blend);
    n.chamfer = chamfer;
    n.feature = feature;
    return add(std::move(n));
}

int Program::transform(int child, const glm::dmat4& toChild, int instance) {
    if (!valid(child)) return child;
    Node n;
    n.kind = NodeKind::Transform;
    n.a = child;
    n.toChild = toChild;
    n.instance = instance;
    return add(std::move(n));
}

int Program::shell(int child, double thick, std::vector<glm::dvec4> open, int feature) {
    if (!valid(child)) return child;
    Node n;
    n.kind = NodeKind::Shell;
    n.a = child;
    n.thick = std::max(thick, 1e-4);
    n.open = std::move(open);
    n.feature = feature;
    return add(std::move(n));
}

int Program::offset(int child, double d) {
    if (!valid(child)) return child;
    Node n;
    n.kind = NodeKind::Offset;
    n.a = child;
    n.thick = d;
    return add(std::move(n));
}

void Program::bounds(Node& n) const {
    DV3 lo(1e300), hi(-1e300);
    const auto frameBox = [&](const Frame& f, DV2 l2, DV2 h2, double z0, double z1) {
        for (int k = 0; k < 8; ++k)
            grow(lo, hi, f.world(DV2(k & 1 ? h2.x : l2.x, k & 2 ? h2.y : l2.y), k & 4 ? z1 : z0));
    };
    // A disc of radius r round the axis between o + n h0 and o + n h1.
    const auto cylBox = [&](const DV3& o, const DV3& ax, double r, double h0, double h1) {
        const DV3 e = r * glm::sqrt(glm::max(DV3(1.0) - ax * ax, DV3(0.0)));
        for (const DV3& c : {o + ax * h0, o + ax * h1}) {
            grow(lo, hi, c - e);
            grow(lo, hi, c + e);
        }
    };
    switch (n.kind) {
    case NodeKind::Empty:
        lo = hi = DV3(0.0);
        break;
    case NodeKind::Extrude: {
        const Shape2& s = shapes[static_cast<std::size_t>(n.shape)];
        const double g = n.taper < 0.0 ? std::tan(-n.taper) * (n.z1 - n.z0) * 1.01 : 0.0;
        frameBox(n.f, s.lo - DV2(g), s.hi + DV2(g), n.z0, n.z1);
        break;
    }
    case NodeKind::Revolve: {
        const Shape2& s = shapes[static_cast<std::size_t>(n.shape)];
        const double rmax = std::max(std::abs(s.lo.x), std::abs(s.hi.x));
        cylBox(n.f.o, n.f.n, rmax, s.lo.y, s.hi.y);
        break;
    }
    case NodeKind::Box:
        frameBox(n.f, -DV2(n.half.x, n.half.y), DV2(n.half.x, n.half.y), -n.half.z, n.half.z);
        break;
    case NodeKind::Cylinder:
        cylBox(n.f.o, n.f.n, n.r, std::min(0.0, n.h), std::max(0.0, n.h));
        break;
    case NodeKind::Sphere:
        lo = n.f.o - DV3(n.r);
        hi = n.f.o + DV3(n.r);
        break;
    case NodeKind::Torus:
        cylBox(n.f.o, n.f.n, n.r + n.r2, -n.r2, n.r2);
        break;
    case NodeKind::Union: {
        const Node& A = nodes[static_cast<std::size_t>(n.a)];
        const Node& B = nodes[static_cast<std::size_t>(n.b)];
        lo = glm::min(A.lo, B.lo) - DV3(n.blend);
        hi = glm::max(A.hi, B.hi) + DV3(n.blend);
        break;
    }
    case NodeKind::Subtract:
        lo = nodes[static_cast<std::size_t>(n.a)].lo;
        hi = nodes[static_cast<std::size_t>(n.a)].hi;
        break;
    case NodeKind::Intersect: {
        const Node& A = nodes[static_cast<std::size_t>(n.a)];
        const Node& B = nodes[static_cast<std::size_t>(n.b)];
        lo = glm::max(A.lo, B.lo);
        hi = glm::min(A.hi, B.hi);
        hi = glm::max(hi, lo);
        break;
    }
    case NodeKind::Transform: {
        const Node& A = nodes[static_cast<std::size_t>(n.a)];
        const glm::dmat4 toWorld = glm::inverse(n.toChild);
        for (int k = 0; k < 8; ++k) {
            const DV3 c(k & 1 ? A.hi.x : A.lo.x, k & 2 ? A.hi.y : A.lo.y, k & 4 ? A.hi.z : A.lo.z);
            grow(lo, hi, DV3(toWorld * glm::dvec4(c, 1.0)));
        }
        break;
    }
    case NodeKind::Shell:
        lo = nodes[static_cast<std::size_t>(n.a)].lo;
        hi = nodes[static_cast<std::size_t>(n.a)].hi;
        break;
    case NodeKind::Offset:
        lo = nodes[static_cast<std::size_t>(n.a)].lo - DV3(std::max(0.0, n.thick));
        hi = nodes[static_cast<std::size_t>(n.a)].hi + DV3(std::max(0.0, n.thick));
        break;
    }
    // A hair of room: a point on a face that lies on the box's side (a cap at
    // z = 0) must be answered by the face, not by the box.
    const DV3 eps = 1e-6 + 1e-9 * glm::abs(hi - lo);
    n.lo = lo - eps;
    n.hi = hi + eps;
}

void Program::finish() {
    for (Node& n : nodes) n.pad = 0.0;
    // Parents come after their children: walk back, handing each child the
    // reach of every blend above it.
    for (int i = static_cast<int>(nodes.size()) - 1; i >= 0; --i) {
        const Node& n = nodes[static_cast<std::size_t>(i)];
        const double reach = n.pad + n.blend + (n.kind == NodeKind::Offset ? std::max(0.0, n.thick) : 0.0);
        for (int c : {n.a, n.b})
            if (valid(c)) {
                double& p = nodes[static_cast<std::size_t>(c)].pad;
                p = std::max(p, reach);
            }
    }
}

// --- Evaluating -------------------------------------------------------------------------

double Program::eval(int ni, const DV3& p, Tag* tag) const {
    const Node& n = nodes[static_cast<std::size_t>(ni)];
    // Far from it (further than any blend above reaches): its box says enough.
    {
        const double d = boxDistance(p, n.lo - DV3(n.pad), n.hi + DV3(n.pad));
        if (d > 0.0) {
            if (tag) *tag = kNoTag;
            return std::max(d, n.pad);
        }
    }
    switch (n.kind) {
    case NodeKind::Empty:
        if (tag) *tag = kNoTag;
        return 1e9;

    case NodeKind::Extrude: {
        double z = 0.0;
        const DV2 q = n.f.local(p, &z);
        int curve = 0;
        double d2 = shapes[static_cast<std::size_t>(n.shape)].dist(q, &curve);
        if (n.taper != 0.0) d2 = (d2 + (n.down ? n.z1 - z : z - n.z0) * std::tan(n.taper)) * std::cos(n.taper);
        const double zc = 0.5 * (n.z0 + n.z1), hz = 0.5 * (n.z1 - n.z0);
        const double dz = std::abs(z - zc) - hz;
        const bool top = z > zc;
        const double r = top ? n.round1 : n.round0;
        const glm::dvec2 w(d2 + r, dz + r);
        const double d = std::min(std::max(w.x, w.y), 0.0) + glm::length(glm::max(w, glm::dvec2(0.0))) - r;
        if (tag) {
            int role;
            const bool endCap = top != n.down;
            if (r > 0.0 && w.x > 0.0 && w.y > 0.0) role = endCap ? kRoleEndRound : kRoleStartRound;
            else if (w.x >= w.y) role = kRoleSide + curve;
            else role = endCap ? kRoleEnd : kRoleStart;
            *tag = makeTag(n.feature, 0, role);
        }
        return d;
    }

    case NodeKind::Revolve: {
        const DV3 q = p - n.f.o;
        const double hgt = glm::dot(q, n.f.n);
        const double x = glm::dot(q, n.f.u), y = glm::dot(q, n.f.v);
        const double rad = std::sqrt(x * x + y * y);
        const Shape2& s = shapes[static_cast<std::size_t>(n.shape)];
        int curve = 0;
        if (n.angle >= kTau - 1e-9) {
            const double d = s.dist(DV2(rad, hgt), &curve);
            if (tag) *tag = makeTag(n.feature, 0, kRoleSide + curve);
            return d;
        }
        const double phi = wrap0(std::atan2(y, x));
        if (phi <= n.angle) {
            const double d2 = s.dist(DV2(rad, hgt), &curve);
            if (d2 >= 0.0) {
                if (tag) *tag = makeTag(n.feature, 0, kRoleSide + curve);
                return d2;
            }
            // Inside: the start and end faces may be nearer than the outline.
            const auto capDist = [&](double dphi) { return dphi < 0.5 * kPi ? rad * std::sin(dphi) : rad; };
            const double c0 = capDist(phi), c1 = capDist(n.angle - phi);
            const double c = std::min(c0, c1);
            if (-c > d2) {
                if (tag) *tag = makeTag(n.feature, 0, c0 <= c1 ? kRoleStart : kRoleEnd);
                return -c;
            }
            if (tag) *tag = makeTag(n.feature, 0, kRoleSide + curve);
            return d2;
        }
        // Beside the sweep: the nearer of its two flat faces.
        const double d0 = kTau - phi, d1 = phi - n.angle;
        const double dphi = std::min(d0, d1);
        const double off = rad * std::sin(std::min(dphi, kPi));
        const double inPlane = rad * std::cos(dphi);
        const double d2 = s.dist(DV2(inPlane, hgt));
        if (tag) *tag = makeTag(n.feature, 0, d0 <= d1 ? kRoleStart : kRoleEnd);
        return d2 > 0.0 ? std::sqrt(off * off + d2 * d2) : off;
    }

    case NodeKind::Box: {
        const DV3 q0 = p - n.f.o;
        const DV3 q(glm::dot(q0, n.f.u), glm::dot(q0, n.f.v), glm::dot(q0, n.f.n));
        const DV3 a = glm::abs(q) - n.half + DV3(n.r);
        const double d = glm::length(glm::max(a, DV3(0.0))) + std::min(std::max({a.x, a.y, a.z}), 0.0) - n.r;
        if (tag) {
            int pos = 0;
            if (a.y > a.x && a.y >= a.z) pos = 1;
            else if (a.z > a.x && a.z > a.y) pos = 2;
            int positive = 0;
            for (int k = 0; k < 3; ++k) positive += a[k] > 0.0;
            int role = kRoleBox + 2 * pos + (q[pos] > 0.0 ? 1 : 0);
            if (n.r > 0.0 && positive >= 2) role = kRoleBoxRound;
            *tag = makeTag(n.feature, 0, role);
        }
        return d;
    }

    case NodeKind::Cylinder: {
        double z = 0.0;
        const DV2 q = n.f.local(p, &z);
        const double h0 = std::min(0.0, n.h), h1 = std::max(0.0, n.h);
        const glm::dvec2 w(glm::length(q) - n.r, std::abs(z - 0.5 * (h0 + h1)) - 0.5 * (h1 - h0));
        const double d = std::min(std::max(w.x, w.y), 0.0) + glm::length(glm::max(w, glm::dvec2(0.0)));
        if (tag) {
            const int role = w.x >= w.y ? kRoleCylSide : (z > 0.5 * (h0 + h1) ? kRoleEnd : kRoleStart);
            *tag = makeTag(n.feature, 0, role);
        }
        return d;
    }

    case NodeKind::Sphere:
        if (tag) *tag = makeTag(n.feature, 0, kRoleSphere);
        return glm::length(p - n.f.o) - n.r;

    case NodeKind::Torus: {
        double z = 0.0;
        const DV2 q = n.f.local(p, &z);
        if (tag) *tag = makeTag(n.feature, 0, kRoleTorus);
        return glm::length(glm::dvec2(glm::length(q) - n.r, z)) - n.r2;
    }

    case NodeKind::Union:
    case NodeKind::Subtract:
    case NodeKind::Intersect: {
        Tag ta = kNoTag, tb = kNoTag;
        const double da = eval(n.a, p, tag ? &ta : nullptr);
        double db = eval(n.b, p, tag ? &tb : nullptr);
        const double r = n.blend;
        if (n.kind == NodeKind::Union) {
            const double plain = std::min(da, db);
            double d = plain;
            if (r > 0.0) d = n.chamfer ? std::min(plain, (da + db - r) * kHalf) : roundUnion(da, db, r);
            if (tag) *tag = d < plain - 1e-12 ? makeTag(n.feature, 0, kRoleBlend) : (da <= db ? ta : tb);
            return d;
        }
        if (n.kind == NodeKind::Subtract) db = -db;
        const double plain = std::max(da, db);
        double d = plain;
        if (r > 0.0) d = n.chamfer ? std::max(plain, (da + db + r) * kHalf) : roundInter(da, db, r);
        if (tag) *tag = d > plain + 1e-12 ? makeTag(n.feature, 0, kRoleBlend) : (da >= db ? ta : tb);
        return d;
    }

    case NodeKind::Transform: {
        const DV3 q(n.toChild * glm::dvec4(p, 1.0));
        Tag t = kNoTag;
        const double d = eval(n.a, q, tag ? &t : nullptr);
        if (tag) *tag = t == kNoTag ? t : withInstance(t, (tagInstance(t) * 31 + n.instance) & 0xffff);
        return d;
    }

    case NodeKind::Shell: {
        Tag t = kNoTag;
        const double f = eval(n.a, p, tag ? &t : nullptr);
        // The cavity: the solid drawn in by the wall, carried out through every
        // open face -- its section two walls' depth below the face (one wall
        // down, the cavity's own top would be just touching), pushed on up.
        DV3 q = p;
        for (const glm::dvec4& pl : n.open) {
            const DV3 nn(pl);
            const double hgt = glm::dot(nn, q) - pl.w;
            if (hgt > -2.0 * n.thick) q -= nn * (hgt + 2.0 * n.thick);
        }
        Tag ti = kNoTag;
        const double g = eval(n.a, q, tag ? &ti : nullptr) + n.thick;
        if (-g > f) {
            // The inside of each face is a face of its own: the face's name with
            // the inside bit set.
            if (tag) *tag = ti == kNoTag ? makeTag(n.feature, 0, kRoleShell) : withInstance(ti, tagInstance(ti) | kInsideBit);
            return -g;
        }
        if (tag) *tag = t;
        return f;
    }

    case NodeKind::Offset:
        return eval(n.a, p, tag) - n.thick;
    }
    return 1e9;
}

DV3 Program::normal(int node, const DV3& p, double h) const {
    // The four corners of a tetrahedron: four evaluations for a gradient.
    const DV3 k0(1, -1, -1), k1(-1, -1, 1), k2(-1, 1, -1), k3(1, 1, 1);
    const DV3 g = k0 * eval(node, p + k0 * h) + k1 * eval(node, p + k1 * h) + k2 * eval(node, p + k2 * h) +
                  k3 * eval(node, p + k3 * h);
    const double l = glm::length(g);
    return l > 0.0 ? g / l : DV3(0.0, 0.0, 1.0);
}

// --- Motions -------------------------------------------------------------------------------

glm::dmat4 translation(const DV3& d) {
    glm::dmat4 m(1.0);
    m[3] = glm::dvec4(d, 1.0);
    return m;
}

glm::dmat4 rotationAbout(const DV3& point, const DV3& axis, double radians) {
    const DV3 a = glm::normalize(axis);
    const double c = std::cos(radians), s = std::sin(radians), t = 1.0 - c;
    glm::dmat4 R(1.0);
    R[0] = glm::dvec4(t * a.x * a.x + c, t * a.x * a.y + s * a.z, t * a.x * a.z - s * a.y, 0.0);
    R[1] = glm::dvec4(t * a.x * a.y - s * a.z, t * a.y * a.y + c, t * a.y * a.z + s * a.x, 0.0);
    R[2] = glm::dvec4(t * a.x * a.z + s * a.y, t * a.y * a.z - s * a.x, t * a.z * a.z + c, 0.0);
    return translation(point) * R * translation(-point);
}

glm::dmat4 mirrorAcross(const DV3& point, const DV3& normal) {
    const DV3 n = glm::normalize(normal);
    glm::dmat4 M(1.0);
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) M[c][r] = (c == r ? 1.0 : 0.0) - 2.0 * n[c] * n[r];
    return translation(point) * M * translation(-point);
}

} // namespace cad
