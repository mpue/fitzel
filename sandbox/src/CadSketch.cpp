#include "CadSketch.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <unordered_map>

namespace cad {

namespace {

constexpr double kPi  = 3.14159265358979323846;
constexpr double kTau = 2.0 * kPi;

double cross2(DV2 a, DV2 b) { return a.x * b.y - a.y * b.x; }

// An angle brought into [0, 2 pi).
double wrap0(double a) {
    a = std::fmod(a, kTau);
    if (a < 0.0) a += kTau;
    return a;
}
// An angle brought into (-pi, pi].
double wrapPi(double a) {
    a = std::fmod(a + kPi, kTau);
    if (a < 0.0) a += kTau;
    return a - kPi;
}

} // namespace

bool isDimension(ConType t) {
    return t == ConType::Distance || t == ConType::HDistance || t == ConType::VDistance ||
           t == ConType::Radius || t == ConType::Diameter || t == ConType::Angle;
}

const char* conName(ConType t) {
    switch (t) {
    case ConType::Coincident:    return "Coincident";
    case ConType::Horizontal:    return "Horizontal";
    case ConType::Vertical:      return "Vertical";
    case ConType::Parallel:      return "Parallel";
    case ConType::Perpendicular: return "Perpendicular";
    case ConType::Tangent:       return "Tangent";
    case ConType::Equal:         return "Equal";
    case ConType::Fix:           return "Fix";
    case ConType::PointOnCurve:  return "On curve";
    case ConType::Midpoint:      return "Midpoint";
    case ConType::Symmetric:     return "Symmetric";
    case ConType::Concentric:    return "Concentric";
    case ConType::Distance:      return "Distance";
    case ConType::HDistance:     return "Horizontal distance";
    case ConType::VDistance:     return "Vertical distance";
    case ConType::Radius:        return "Radius";
    case ConType::Diameter:      return "Diameter";
    case ConType::Angle:         return "Angle";
    }
    return "?";
}

// --- The sketch ----------------------------------------------------------------------

Sketch Sketch::blank() {
    Sketch s;
    s.points.push_back({kOrigin, {0.0, 0.0}, true, false, true});
    s.points.push_back({kXEnd, {1.0, 0.0}, true, true, true});
    s.points.push_back({kYEnd, {0.0, 1.0}, true, true, true});
    SkCurve x;
    x.id = kXAxis;
    x.p0 = kOrigin;
    x.p1 = kXEnd;
    x.construction = x.fixed = true;
    SkCurve y = x;
    y.id = kYAxis;
    y.p1 = kYEnd;
    s.curves.push_back(x);
    s.curves.push_back(y);
    return s;
}

SkPoint* Sketch::point(int id) {
    for (SkPoint& p : points)
        if (p.id == id) return &p;
    return nullptr;
}
const SkPoint* Sketch::point(int id) const { return const_cast<Sketch*>(this)->point(id); }
SkCurve* Sketch::curve(int id) {
    for (SkCurve& c : curves)
        if (c.id == id) return &c;
    return nullptr;
}
const SkCurve* Sketch::curve(int id) const { return const_cast<Sketch*>(this)->curve(id); }
SkConstraint* Sketch::con(int id) {
    for (SkConstraint& c : cons)
        if (c.id == id) return &c;
    return nullptr;
}
const SkConstraint* Sketch::con(int id) const { return const_cast<Sketch*>(this)->con(id); }

int Sketch::addPoint(DV2 p, bool construction) {
    SkPoint q;
    q.id = nextId++;
    q.p = p;
    q.construction = construction;
    points.push_back(q);
    return q.id;
}
int Sketch::addLine(int p0, int p1, bool construction) {
    SkCurve c;
    c.id = nextId++;
    c.type = CurveType::Line;
    c.p0 = p0;
    c.p1 = p1;
    c.construction = construction;
    curves.push_back(c);
    return c.id;
}
int Sketch::addCircle(int ctr, double r, bool construction) {
    SkCurve c;
    c.id = nextId++;
    c.type = CurveType::Circle;
    c.c = ctr;
    c.r = r;
    c.construction = construction;
    curves.push_back(c);
    return c.id;
}
int Sketch::addArc(int ctr, int p0, int p1, bool construction) {
    SkCurve c;
    c.id = nextId++;
    c.type = CurveType::Arc;
    c.c = ctr;
    c.p0 = p0;
    c.p1 = p1;
    c.construction = construction;
    curves.push_back(c);
    return c.id;
}
int Sketch::addCon(ConType t, int a, int b, int c, const std::string& expr) {
    SkConstraint k;
    k.id = nextId++;
    k.type = t;
    k.a = a;
    k.b = b;
    k.c = c;
    k.expr = expr;
    cons.push_back(k);
    return k.id;
}

double Sketch::radius(const SkCurve& c) const {
    if (c.type == CurveType::Circle) return c.r;
    const SkPoint* ctr = point(c.c);
    const SkPoint* a = point(c.p0);
    return ctr && a ? glm::length(a->p - ctr->p) : 0.0;
}

void Sketch::arcAngles(const SkCurve& c, double& a0, double& sweep) const {
    if (c.type == CurveType::Circle) { a0 = 0.0; sweep = kTau; return; }
    const SkPoint* ctr = point(c.c);
    const SkPoint* a = point(c.p0);
    const SkPoint* b = point(c.p1);
    if (!ctr || !a || !b) { a0 = 0.0; sweep = kTau; return; }
    a0 = std::atan2(a->p.y - ctr->p.y, a->p.x - ctr->p.x);
    const double a1 = std::atan2(b->p.y - ctr->p.y, b->p.x - ctr->p.x);
    sweep = wrap0(a1 - a0);
    if (sweep < 1e-12) sweep = kTau;
}

std::vector<int> Sketch::curvesAt(int id) const {
    std::vector<int> out;
    for (const SkCurve& c : curves)
        if (c.p0 == id || c.p1 == id) out.push_back(c.id);
    return out;
}

void Sketch::erase(const std::vector<int>& ids) {
    auto reserved = [](int id) { return id < kFirstUserId; };
    std::vector<int> pts, crv, cst;
    for (int id : ids) {
        if (reserved(id)) continue;
        if (point(id)) pts.push_back(id);
        else if (curve(id)) crv.push_back(id);
        else if (con(id)) cst.push_back(id);
    }
    auto has = [](const std::vector<int>& v, int id) { return std::find(v.begin(), v.end(), id) != v.end(); };
    // A point takes its curves with it.
    for (const SkCurve& c : curves)
        if (!c.fixed && (has(pts, c.p0) || has(pts, c.p1) || has(pts, c.c)) && !has(crv, c.id)) crv.push_back(c.id);
    // A curve takes the points nothing else uses.
    for (int cid : crv) {
        const SkCurve* c = curve(cid);
        if (!c) continue;
        for (int pid : {c->p0, c->p1, c->c}) {
            if (pid < 0 || reserved(pid) || has(pts, pid)) continue;
            bool used = false;
            for (const SkCurve& o : curves)
                if (!has(crv, o.id) && (o.p0 == pid || o.p1 == pid || o.c == pid)) used = true;
            if (!used) pts.push_back(pid);
        }
    }
    for (const SkConstraint& k : cons)
        for (int ref : {k.a, k.b, k.c})
            if (ref >= 0 && (has(pts, ref) || has(crv, ref))) {
                cst.push_back(k.id);
                break;
            }
    points.erase(std::remove_if(points.begin(), points.end(), [&](const SkPoint& p) { return has(pts, p.id); }),
                 points.end());
    curves.erase(std::remove_if(curves.begin(), curves.end(), [&](const SkCurve& c) { return has(crv, c.id); }),
                 curves.end());
    cons.erase(std::remove_if(cons.begin(), cons.end(), [&](const SkConstraint& c) { return has(cst, c.id); }),
               cons.end());
}

double Sketch::measure(const SkConstraint& k) const {
    const SkPoint* pa = point(k.a);
    const SkPoint* pb = point(k.b);
    const SkCurve* ca = curve(k.a);
    const SkCurve* cb = curve(k.b);
    auto P = [&](int id) { const SkPoint* p = point(id); return p ? p->p : DV2(0.0); };
    switch (k.type) {
    case ConType::Distance:
        if (pa && pb) return glm::length(pb->p - pa->p);
        if (pa && cb && cb->type == CurveType::Line) {
            const DV2 a = P(cb->p0), d = P(cb->p1) - a;
            const double l = glm::length(d);
            return l > 0.0 ? std::abs(cross2(d, pa->p - a)) / l : 0.0;
        }
        if (ca && cb && ca->type == CurveType::Line && cb->type == CurveType::Line) {
            const DV2 a = P(cb->p0), d = P(cb->p1) - a;
            const double l = glm::length(d);
            return l > 0.0 ? std::abs(cross2(d, P(ca->p0) - a)) / l : 0.0;
        }
        if (ca && ca->type == CurveType::Line) return glm::length(P(ca->p1) - P(ca->p0));
        return 0.0;
    case ConType::HDistance:
        if (pa && pb) return std::abs(pb->p.x - pa->p.x);
        if (ca && ca->type == CurveType::Line) return std::abs(P(ca->p1).x - P(ca->p0).x);
        return 0.0;
    case ConType::VDistance:
        if (pa && pb) return std::abs(pb->p.y - pa->p.y);
        if (ca && ca->type == CurveType::Line) return std::abs(P(ca->p1).y - P(ca->p0).y);
        return 0.0;
    case ConType::Radius:
        return ca ? radius(*ca) : 0.0;
    case ConType::Diameter:
        return ca ? 2.0 * radius(*ca) : 0.0;
    case ConType::Angle:
        if (ca && cb && ca->type == CurveType::Line && cb->type == CurveType::Line) {
            DV2 da = P(ca->p1) - P(ca->p0), db = P(cb->p1) - P(cb->p0);
            if (k.sense & 1) da = -da;
            if (k.sense & 2) db = -db;
            return std::abs(std::atan2(cross2(da, db), glm::dot(da, db))) * 180.0 / kPi;
        }
        return 0.0;
    default:
        return 0.0;
    }
}

// --- The solver ------------------------------------------------------------------------

namespace {

// Where each point and radius lives: an index into the unknowns, or fixed.
struct Vars {
    std::vector<double> x;
    std::unordered_map<int, int> pointVar;   // point id -> index of x (y at +1); fixed: absent
    std::unordered_map<int, int> radiusVar;  // circle id -> index
    std::unordered_map<int, DV2> fixedAt;
    std::vector<int> varPoint;               // index -> point id (or -1), for the report
    std::vector<int> varCircle;              // index -> circle id (or -1)
};

struct Eq {
    int con = -1;            // the constraint it comes from (-1: an arc's own)
    std::vector<int> vars;   // the unknowns it reads
    std::function<double(const std::vector<double>&)> f;
};

class System {
public:
    System(const Sketch& sk) : m_sk(sk) {
        for (const SkPoint& p : sk.points) {
            if (p.fixed) { m_v.fixedAt[p.id] = p.p; continue; }
            m_v.pointVar[p.id] = static_cast<int>(m_v.x.size());
            m_v.x.push_back(p.p.x);
            m_v.x.push_back(p.p.y);
            m_v.varPoint.push_back(p.id);
            m_v.varPoint.push_back(p.id);
            m_v.varCircle.push_back(-1);
            m_v.varCircle.push_back(-1);
        }
        for (const SkCurve& c : sk.curves)
            if (c.type == CurveType::Circle) {
                m_v.radiusVar[c.id] = static_cast<int>(m_v.x.size());
                m_v.x.push_back(c.r);
                m_v.varPoint.push_back(-1);
                m_v.varCircle.push_back(c.id);
            }
        for (const SkCurve& c : sk.curves)
            if (c.type == CurveType::Arc) addArc(c);
        for (const SkConstraint& k : sk.cons) add(k);
    }

    Vars& vars() { return m_v; }
    std::vector<Eq>& eqs() { return m_eqs; }

    void write(Sketch& sk) const {
        for (SkPoint& p : sk.points) {
            const auto it = m_v.pointVar.find(p.id);
            if (it != m_v.pointVar.end()) p.p = {m_v.x[static_cast<std::size_t>(it->second)],
                                                 m_v.x[static_cast<std::size_t>(it->second) + 1]};
        }
        for (SkCurve& c : sk.curves) {
            const auto it = m_v.radiusVar.find(c.id);
            if (it != m_v.radiusVar.end()) c.r = m_v.x[static_cast<std::size_t>(it->second)];
        }
    }

    // A pull of point `id` towards `to`.
    void addDrag(int id, DV2 to) {
        const auto it = m_v.pointVar.find(id);
        if (it == m_v.pointVar.end()) return;
        const int i = it->second;
        m_eqs.push_back({-2, {i}, [i, to](const std::vector<double>& x) { return x[static_cast<std::size_t>(i)] - to.x; }});
        m_eqs.push_back({-2, {i + 1}, [i, to](const std::vector<double>& x) { return x[static_cast<std::size_t>(i) + 1] - to.y; }});
    }

private:
    // Accessors that read a point from the unknowns, or from where it is fixed.
    struct PRef {
        int i = -1;
        DV2 fixed{0.0};
        DV2 operator()(const std::vector<double>& x) const {
            return i < 0 ? fixed : DV2(x[static_cast<std::size_t>(i)], x[static_cast<std::size_t>(i) + 1]);
        }
    };
    PRef pref(int id, std::vector<int>& vars) const {
        PRef r;
        const auto it = m_v.pointVar.find(id);
        if (it != m_v.pointVar.end()) {
            r.i = it->second;
            vars.push_back(r.i);
            vars.push_back(r.i + 1);
        } else {
            const auto f = m_v.fixedAt.find(id);
            if (f != m_v.fixedAt.end()) r.fixed = f->second;
        }
        return r;
    }
    // A circle's or arc's centre and radius as functions of the unknowns.
    struct CRef {
        PRef c, a;      // centre; an arc's start point
        int  ri = -1;   // a circle's radius unknown
        bool arc = false;
        double r0 = 0.0;
        double radius(const std::vector<double>& x) const {
            if (arc) return glm::length(a(x) - c(x));
            return ri >= 0 ? x[static_cast<std::size_t>(ri)] : r0;
        }
    };
    CRef cref(const SkCurve& cv, std::vector<int>& vars) const {
        CRef r;
        r.c = pref(cv.c, vars);
        if (cv.type == CurveType::Circle) {
            const auto it = m_v.radiusVar.find(cv.id);
            if (it != m_v.radiusVar.end()) {
                r.ri = it->second;
                vars.push_back(r.ri);
            }
            r.r0 = cv.r;
        } else {
            r.arc = true;
            r.a = pref(cv.p0, vars);
        }
        return r;
    }
    struct LRef {
        PRef a, b;
    };
    LRef lref(const SkCurve& cv, std::vector<int>& vars) const { return {pref(cv.p0, vars), pref(cv.p1, vars)}; }

    void push(int con, std::vector<int> vars, std::function<double(const std::vector<double>&)> f) {
        std::sort(vars.begin(), vars.end());
        vars.erase(std::unique(vars.begin(), vars.end()), vars.end());
        if (vars.empty()) {
            // Nothing to solve for: still a constraint that must hold (on the reference).
            m_fixedChecks.push_back({con, {}, std::move(f)});
            return;
        }
        m_eqs.push_back({con, std::move(vars), std::move(f)});
    }

    void addArc(const SkCurve& cv) {
        std::vector<int> vars;
        const PRef c = pref(cv.c, vars), a = pref(cv.p0, vars), b = pref(cv.p1, vars);
        push(-1, vars, [c, a, b](const std::vector<double>& x) {
            return glm::length(a(x) - c(x)) - glm::length(b(x) - c(x));
        });
    }

    void add(const SkConstraint& k) {
        if (k.reference) return;
        const SkCurve* ca = m_sk.curve(k.a);
        const SkCurve* cb = m_sk.curve(k.b);
        const SkCurve* cc = m_sk.curve(k.c);
        const bool pa = m_sk.point(k.a) != nullptr, pb = m_sk.point(k.b) != nullptr;
        const auto isLine = [](const SkCurve* c) { return c && c->type == CurveType::Line; };
        const auto isRound = [](const SkCurve* c) { return c && c->type != CurveType::Line; };
        const double v = k.value;
        const int id = k.id;
        std::vector<int> vars;
        switch (k.type) {
        case ConType::Coincident: {
            if (!pa || !pb) return;
            const PRef A = pref(k.a, vars), B = pref(k.b, vars);
            push(id, vars, [A, B](const std::vector<double>& x) { return A(x).x - B(x).x; });
            push(id, vars, [A, B](const std::vector<double>& x) { return A(x).y - B(x).y; });
            return;
        }
        case ConType::Horizontal:
        case ConType::Vertical: {
            PRef A, B;
            if (isLine(ca)) { const LRef L = lref(*ca, vars); A = L.a; B = L.b; }
            else if (pa && pb) { A = pref(k.a, vars); B = pref(k.b, vars); }
            else return;
            const bool h = k.type == ConType::Horizontal;
            push(id, vars, [A, B, h](const std::vector<double>& x) {
                return h ? A(x).y - B(x).y : A(x).x - B(x).x;
            });
            return;
        }
        case ConType::Parallel:
        case ConType::Perpendicular: {
            if (!isLine(ca) || !isLine(cb)) return;
            const LRef L1 = lref(*ca, vars), L2 = lref(*cb, vars);
            const bool par = k.type == ConType::Parallel;
            push(id, vars, [L1, L2, par](const std::vector<double>& x) {
                const DV2 d1 = L1.b(x) - L1.a(x), d2 = L2.b(x) - L2.a(x);
                const double l1 = glm::length(d1), l2 = glm::length(d2);
                if (l1 < 1e-12 || l2 < 1e-12) return 0.0;
                const double s = par ? cross2(d1, d2) : glm::dot(d1, d2);
                return s / (l1 * l2) * 0.5 * (l1 + l2);
            });
            return;
        }
        case ConType::Tangent: {
            if (isLine(ca) && isRound(cb)) std::swap(ca, cb);
            if (isRound(ca) && isLine(cb)) {
                const CRef C = cref(*ca, vars);
                const LRef L = lref(*cb, vars);
                const double side = k.sense < 0 ? -1.0 : 1.0;
                push(id, vars, [C, L, side](const std::vector<double>& x) {
                    const DV2 a = L.a(x), d = L.b(x) - a;
                    const double l = glm::length(d);
                    if (l < 1e-12) return 0.0;
                    return side * cross2(d, C.c(x) - a) / l - C.radius(x);
                });
                return;
            }
            if (isRound(ca) && isRound(cb)) {
                const CRef A = cref(*ca, vars), B = cref(*cb, vars);
                const bool inside = k.sense == 1;
                push(id, vars, [A, B, inside](const std::vector<double>& x) {
                    const double d = glm::length(A.c(x) - B.c(x));
                    const double ra = A.radius(x), rb = B.radius(x);
                    return inside ? d - std::abs(ra - rb) : d - (ra + rb);
                });
            }
            return;
        }
        case ConType::Equal: {
            if (isLine(ca) && isLine(cb)) {
                const LRef L1 = lref(*ca, vars), L2 = lref(*cb, vars);
                push(id, vars, [L1, L2](const std::vector<double>& x) {
                    return glm::length(L1.b(x) - L1.a(x)) - glm::length(L2.b(x) - L2.a(x));
                });
            } else if (isRound(ca) && isRound(cb)) {
                const CRef A = cref(*ca, vars), B = cref(*cb, vars);
                push(id, vars, [A, B](const std::vector<double>& x) { return A.radius(x) - B.radius(x); });
            }
            return;
        }
        case ConType::Fix: {
            if (!pa) return;
            const PRef A = pref(k.a, vars);
            const DV2 at = k.at;
            push(id, vars, [A, at](const std::vector<double>& x) { return A(x).x - at.x; });
            push(id, vars, [A, at](const std::vector<double>& x) { return A(x).y - at.y; });
            return;
        }
        case ConType::PointOnCurve: {
            if (!pa || !cb) return;
            const PRef P = pref(k.a, vars);
            if (isLine(cb)) {
                const LRef L = lref(*cb, vars);
                push(id, vars, [P, L](const std::vector<double>& x) {
                    const DV2 a = L.a(x), d = L.b(x) - a;
                    const double l = glm::length(d);
                    return l < 1e-12 ? 0.0 : cross2(d, P(x) - a) / l;
                });
            } else {
                const CRef C = cref(*cb, vars);
                push(id, vars, [P, C](const std::vector<double>& x) {
                    return glm::length(P(x) - C.c(x)) - C.radius(x);
                });
            }
            return;
        }
        case ConType::Midpoint: {
            if (!pa || !isLine(cb)) return;
            const PRef P = pref(k.a, vars);
            const LRef L = lref(*cb, vars);
            push(id, vars, [P, L](const std::vector<double>& x) { return P(x).x - 0.5 * (L.a(x).x + L.b(x).x); });
            push(id, vars, [P, L](const std::vector<double>& x) { return P(x).y - 0.5 * (L.a(x).y + L.b(x).y); });
            return;
        }
        case ConType::Symmetric: {
            if (!pa || !pb || !isLine(cc)) return;
            const PRef A = pref(k.a, vars), B = pref(k.b, vars);
            const LRef L = lref(*cc, vars);
            push(id, vars, [A, B, L](const std::vector<double>& x) {
                const DV2 a = L.a(x), d = L.b(x) - a;
                const double l = glm::length(d);
                return l < 1e-12 ? 0.0 : cross2(d, 0.5 * (A(x) + B(x)) - a) / l;
            });
            push(id, vars, [A, B, L](const std::vector<double>& x) {
                const DV2 d = L.b(x) - L.a(x);
                const double l = glm::length(d);
                return l < 1e-12 ? 0.0 : glm::dot(d, B(x) - A(x)) / l;
            });
            return;
        }
        case ConType::Concentric: {
            if (!isRound(ca) || !isRound(cb)) return;
            const PRef A = pref(ca->c, vars), B = pref(cb->c, vars);
            push(id, vars, [A, B](const std::vector<double>& x) { return A(x).x - B(x).x; });
            push(id, vars, [A, B](const std::vector<double>& x) { return A(x).y - B(x).y; });
            return;
        }
        case ConType::Distance: {
            if (pa && pb) {
                const PRef A = pref(k.a, vars), B = pref(k.b, vars);
                push(id, vars, [A, B, v](const std::vector<double>& x) { return glm::length(B(x) - A(x)) - v; });
            } else if (pa && isLine(cb)) {
                const PRef P = pref(k.a, vars);
                const LRef L = lref(*cb, vars);
                const double side = k.sense < 0 ? -1.0 : 1.0;
                push(id, vars, [P, L, v, side](const std::vector<double>& x) {
                    const DV2 a = L.a(x), d = L.b(x) - a;
                    const double l = glm::length(d);
                    return l < 1e-12 ? 0.0 : side * cross2(d, P(x) - a) / l - v;
                });
            } else if (isLine(ca) && isLine(cb)) {
                const LRef L1 = lref(*ca, vars), L2 = lref(*cb, vars);
                const double side = k.sense < 0 ? -1.0 : 1.0;
                push(id, vars, [L1, L2, v, side](const std::vector<double>& x) {
                    const DV2 a = L2.a(x), d = L2.b(x) - a;
                    const double l = glm::length(d);
                    return l < 1e-12 ? 0.0 : side * cross2(d, L1.a(x) - a) / l - v;
                });
            } else if (isLine(ca)) {
                const LRef L = lref(*ca, vars);
                push(id, vars, [L, v](const std::vector<double>& x) { return glm::length(L.b(x) - L.a(x)) - v; });
            }
            return;
        }
        case ConType::HDistance:
        case ConType::VDistance: {
            PRef A, B;
            if (pa && pb) { A = pref(k.a, vars); B = pref(k.b, vars); }
            else if (isLine(ca)) { const LRef L = lref(*ca, vars); A = L.a; B = L.b; }
            else return;
            const bool h = k.type == ConType::HDistance;
            const double s = k.sense < 0 ? -1.0 : 1.0;
            push(id, vars, [A, B, h, s, v](const std::vector<double>& x) {
                return s * (h ? B(x).x - A(x).x : B(x).y - A(x).y) - v;
            });
            return;
        }
        case ConType::Radius:
        case ConType::Diameter: {
            if (!isRound(ca)) return;
            const CRef C = cref(*ca, vars);
            const double want = k.type == ConType::Radius ? v : 0.5 * v;
            push(id, vars, [C, want](const std::vector<double>& x) { return C.radius(x) - want; });
            return;
        }
        case ConType::Angle: {
            if (!isLine(ca) || !isLine(cb)) return;
            const LRef L1 = lref(*ca, vars), L2 = lref(*cb, vars);
            const double s1 = (k.sense & 1) ? -1.0 : 1.0, s2 = (k.sense & 2) ? -1.0 : 1.0;
            const double want = v * kPi / 180.0;
            push(id, vars, [L1, L2, s1, s2, want](const std::vector<double>& x) {
                const DV2 d1 = s1 * (L1.b(x) - L1.a(x)), d2 = s2 * (L2.b(x) - L2.a(x));
                const double l1 = glm::length(d1), l2 = glm::length(d2);
                if (l1 < 1e-12 || l2 < 1e-12) return 0.0;
                // Measured either way round: the dimension is the size of the angle.
                const double a = std::abs(std::atan2(cross2(d1, d2), glm::dot(d1, d2)));
                return wrapPi(a - want) * 0.5 * (l1 + l2);
            });
            return;
        }
        }
    }

public:
    // The equations of constraints that only touch the reference: hold or not.
    std::vector<Eq> m_fixedChecks;

private:
    const Sketch& m_sk;
    Vars m_v;
    std::vector<Eq> m_eqs;
};

double maxAbs(const std::vector<double>& v) {
    double m = 0.0;
    for (double a : v) m = std::max(m, std::abs(a));
    return m;
}

std::vector<double> residuals(const std::vector<Eq>& eqs, const std::vector<double>& x) {
    std::vector<double> F(eqs.size());
    for (std::size_t i = 0; i < eqs.size(); ++i) F[i] = eqs[i].f(x);
    return F;
}

// Rows of the Jacobian, each over the equation's own unknowns (central differences).
using Row = std::vector<std::pair<int, double>>;
std::vector<Row> jacobian(const std::vector<Eq>& eqs, std::vector<double>& x) {
    std::vector<Row> J(eqs.size());
    for (std::size_t i = 0; i < eqs.size(); ++i) {
        const Eq& e = eqs[i];
        J[i].reserve(e.vars.size());
        for (int vi : e.vars) {
            double& xv = x[static_cast<std::size_t>(vi)];
            const double keep = xv;
            const double h = 1e-6 * std::max(1.0, std::abs(keep));
            xv = keep + h;
            const double fp = e.f(x);
            xv = keep - h;
            const double fm = e.f(x);
            xv = keep;
            const double d = (fp - fm) / (2.0 * h);
            if (d != 0.0) J[i].push_back({vi, d});
        }
    }
    return J;
}

// Solve (A) y = b for symmetric positive definite A (dense, m x m), in place.
bool cholesky(std::vector<double>& A, int m, std::vector<double>& b) {
    for (int j = 0; j < m; ++j) {
        double s = A[static_cast<std::size_t>(j * m + j)];
        for (int k = 0; k < j; ++k) s -= A[static_cast<std::size_t>(j * m + k)] * A[static_cast<std::size_t>(j * m + k)];
        if (!(s > 1e-300)) return false;
        const double d = std::sqrt(s);
        A[static_cast<std::size_t>(j * m + j)] = d;
        for (int i = j + 1; i < m; ++i) {
            double t = A[static_cast<std::size_t>(i * m + j)];
            for (int k = 0; k < j; ++k) t -= A[static_cast<std::size_t>(i * m + k)] * A[static_cast<std::size_t>(j * m + k)];
            A[static_cast<std::size_t>(i * m + j)] = t / d;
        }
    }
    for (int i = 0; i < m; ++i) {
        double t = b[static_cast<std::size_t>(i)];
        for (int k = 0; k < i; ++k) t -= A[static_cast<std::size_t>(i * m + k)] * b[static_cast<std::size_t>(k)];
        b[static_cast<std::size_t>(i)] = t / A[static_cast<std::size_t>(i * m + i)];
    }
    for (int i = m - 1; i >= 0; --i) {
        double t = b[static_cast<std::size_t>(i)];
        for (int k = i + 1; k < m; ++k) t -= A[static_cast<std::size_t>(k * m + i)] * b[static_cast<std::size_t>(k)];
        b[static_cast<std::size_t>(i)] = t / A[static_cast<std::size_t>(i * m + i)];
    }
    return true;
}

// Damped minimum-norm Gauss-Newton: each step dx = J^T (J J^T + lambda I)^-1 (-F)
// is the smallest change that (to first order) fixes every equation, so what
// is free stays where it was.
int iterate(const std::vector<Eq>& eqs, std::vector<double>& x, int maxIt) {
    const int m = static_cast<int>(eqs.size());
    if (m == 0) return 0;
    std::vector<double> F = residuals(eqs, x);
    double err = maxAbs(F);
    double lambda = 1e-9;
    int it = 0;
    for (; it < maxIt && err > 1e-11; ++it) {
        const std::vector<Row> J = jacobian(eqs, x);
        // J J^T, through a column -> (row, value) index of J's sparse rows.
        std::unordered_map<int, std::vector<std::pair<int, double>>> byVar;
        for (int i = 0; i < m; ++i)
            for (const auto& [v, d] : J[static_cast<std::size_t>(i)]) byVar[v].push_back({i, d});
        std::vector<double> JJ(static_cast<std::size_t>(m) * static_cast<std::size_t>(m), 0.0);
        for (const auto& [v, col] : byVar)
            for (const auto& [i, di] : col)
                for (const auto& [k, dk] : col) JJ[static_cast<std::size_t>(i * m + k)] += di * dk;
        bool better = false;
        for (int tries = 0; tries < 12 && !better; ++tries) {
            std::vector<double> A = JJ;
            double diag = 0.0;
            for (int i = 0; i < m; ++i) diag = std::max(diag, A[static_cast<std::size_t>(i * m + i)]);
            for (int i = 0; i < m; ++i) A[static_cast<std::size_t>(i * m + i)] += lambda * std::max(diag, 1e-12) + 1e-14;
            std::vector<double> y(F.size());
            for (int i = 0; i < m; ++i) y[static_cast<std::size_t>(i)] = -F[static_cast<std::size_t>(i)];
            if (!cholesky(A, m, y)) { lambda *= 10.0; continue; }
            std::vector<double> xn = x;
            for (int i = 0; i < m; ++i)
                for (const auto& [v, d] : J[static_cast<std::size_t>(i)]) xn[static_cast<std::size_t>(v)] += d * y[static_cast<std::size_t>(i)];
            const std::vector<double> Fn = residuals(eqs, xn);
            const double en = maxAbs(Fn);
            double s0 = 0.0, s1 = 0.0;
            for (double f : F) s0 += f * f;
            for (double f : Fn) s1 += f * f;
            if (std::isfinite(s1) && (s1 < s0 || en < 1e-11)) {
                x = std::move(xn);
                F = Fn;
                err = en;
                lambda = std::max(lambda * 0.2, 1e-12);
                better = true;
            } else {
                lambda *= 8.0;
            }
        }
        if (!better) break;
    }
    return it;
}

// Rank and the unknowns no constraint pins down: reduced row echelon form of J.
void analyse(const std::vector<Eq>& eqs, std::vector<double>& x, int n, int& rank, std::vector<char>& freeVar) {
    const int m = static_cast<int>(eqs.size());
    freeVar.assign(static_cast<std::size_t>(n), 1);
    rank = 0;
    if (n == 0) return;
    const std::vector<Row> J = jacobian(eqs, x);
    std::vector<double> A(static_cast<std::size_t>(m) * static_cast<std::size_t>(n), 0.0);
    for (int i = 0; i < m; ++i) {
        double norm = 0.0;
        for (const auto& [v, d] : J[static_cast<std::size_t>(i)]) norm += d * d;
        norm = std::sqrt(norm);
        if (norm < 1e-14) continue;
        for (const auto& [v, d] : J[static_cast<std::size_t>(i)]) A[static_cast<std::size_t>(i * n + v)] = d / norm;
    }
    std::vector<int> pivotRowOf(static_cast<std::size_t>(n), -1);
    int row = 0;
    constexpr double tol = 1e-7;
    for (int col = 0; col < n && row < m; ++col) {
        int best = -1;
        double bv = tol;
        for (int r = row; r < m; ++r) {
            const double a = std::abs(A[static_cast<std::size_t>(r * n + col)]);
            if (a > bv) { bv = a; best = r; }
        }
        if (best < 0) continue;
        if (best != row)
            for (int c = 0; c < n; ++c) std::swap(A[static_cast<std::size_t>(row * n + c)], A[static_cast<std::size_t>(best * n + c)]);
        const double p = A[static_cast<std::size_t>(row * n + col)];
        for (int c = 0; c < n; ++c) A[static_cast<std::size_t>(row * n + c)] /= p;
        for (int r = 0; r < m; ++r) {
            if (r == row) continue;
            const double f = A[static_cast<std::size_t>(r * n + col)];
            if (f == 0.0) continue;
            for (int c = 0; c < n; ++c) A[static_cast<std::size_t>(r * n + c)] -= f * A[static_cast<std::size_t>(row * n + c)];
        }
        pivotRowOf[static_cast<std::size_t>(col)] = row;
        ++row;
    }
    rank = row;
    // A pivot unknown is pinned when no free unknown appears in its row.
    for (int col = 0; col < n; ++col) {
        const int r = pivotRowOf[static_cast<std::size_t>(col)];
        if (r < 0) continue;
        bool pinned = true;
        for (int f = 0; f < n && pinned; ++f)
            if (pivotRowOf[static_cast<std::size_t>(f)] < 0 && std::abs(A[static_cast<std::size_t>(r * n + f)]) > 1e-6) pinned = false;
        freeVar[static_cast<std::size_t>(col)] = pinned ? 0 : 1;
    }
}

} // namespace

SolveReport solve(Sketch& sk, int drag, DV2 dragTo) {
    SolveReport rep;
    System sys(sk);
    std::vector<double>& x = sys.vars().x;
    const std::vector<double> x0 = x;
    std::vector<Eq> eqs = sys.eqs();
    bool dragged = false;
    if (drag >= 0 && sys.vars().pointVar.count(drag)) {
        System pulled(sk);
        pulled.addDrag(drag, dragTo);
        std::vector<double> xd = x0;
        rep.iterations = iterate(pulled.eqs(), xd, 60);
        const std::vector<double> F = residuals(eqs, xd);
        if (maxAbs(F) < 1e-7) {
            x = xd;
            dragged = true;
        }
    }
    if (!dragged) rep.iterations += iterate(eqs, x, 80);
    const std::vector<double> F = residuals(eqs, x);
    rep.residual = maxAbs(F);
    for (std::size_t i = 0; i < eqs.size(); ++i)
        if (std::abs(F[i]) > 1e-6 && eqs[i].con >= 0 &&
            std::find(rep.failing.begin(), rep.failing.end(), eqs[i].con) == rep.failing.end())
            rep.failing.push_back(eqs[i].con);
    for (const Eq& e : sys.m_fixedChecks)
        if (std::abs(e.f(x)) > 1e-6 && std::find(rep.failing.begin(), rep.failing.end(), e.con) == rep.failing.end())
            rep.failing.push_back(e.con);
    rep.ok = rep.failing.empty() && rep.residual < 1e-6;
    if (!rep.ok && !dragged) {
        // Keep the drawing where it was rather than a half-solved tangle.
        bool any = false;
        for (std::size_t i = 0; i < x.size(); ++i)
            if (!std::isfinite(x[i])) any = true;
        if (any) x = x0;
    }
    sys.write(sk);

    int rank = 0;
    std::vector<char> freeVar;
    const int n = static_cast<int>(x.size());
    analyse(eqs, x, n, rank, freeVar);
    rep.dof = n - rank;
    const Vars& V = sys.vars();
    for (int i = 0; i < n; ++i) {
        if (!freeVar[static_cast<std::size_t>(i)]) continue;
        const int pid = V.varPoint[static_cast<std::size_t>(i)];
        if (pid >= 0 && std::find(rep.freePoints.begin(), rep.freePoints.end(), pid) == rep.freePoints.end())
            rep.freePoints.push_back(pid);
        const int cid = V.varCircle[static_cast<std::size_t>(i)];
        if (cid >= 0 && std::find(rep.freeCurves.begin(), rep.freeCurves.end(), cid) == rep.freeCurves.end())
            rep.freeCurves.push_back(cid);
    }
    for (const SkCurve& c : sk.curves) {
        if (c.fixed) continue;
        for (int pid : {c.p0, c.p1, c.c})
            if (pid >= 0 && std::find(rep.freePoints.begin(), rep.freePoints.end(), pid) != rep.freePoints.end() &&
                std::find(rep.freeCurves.begin(), rep.freeCurves.end(), c.id) == rep.freeCurves.end())
                rep.freeCurves.push_back(c.id);
    }
    return rep;
}

bool tryAdd(Sketch& sk, const SkConstraint& c, std::string& why) {
    const Sketch before = sk;
    const SolveReport r0 = solve(sk);
    sk.cons.push_back(c);
    const SolveReport r1 = solve(sk);
    if (!r1.ok) {
        sk = before;
        solve(sk);
        why = r0.ok ? "it contradicts the sketch's other constraints" : "the sketch does not solve with it";
        return false;
    }
    if (r0.ok && r1.dof >= r0.dof) {
        sk = before;
        solve(sk);
        why = "it already holds through the other constraints";
        return false;
    }
    return true;
}

// --- Boundary pieces ---------------------------------------------------------------------

DV2 Seg2::at(double t) const {
    if (!arc) return a + (b - a) * t;
    const double th = a0 + sweep * t;
    return c + r * DV2(std::cos(th), std::sin(th));
}

DV2 Seg2::tangentAt(double t) const {
    if (!arc) {
        const DV2 d = b - a;
        const double l = glm::length(d);
        return l > 0.0 ? d / l : DV2(1.0, 0.0);
    }
    const double th = a0 + sweep * t;
    return DV2(-std::sin(th), std::cos(th));
}

double Seg2::length() const { return arc ? r * sweep : glm::length(b - a); }

double Seg2::distance(DV2 p) const {
    if (!arc) {
        const DV2 d = b - a;
        const double l2 = glm::dot(d, d);
        const double t = l2 > 0.0 ? std::clamp(glm::dot(p - a, d) / l2, 0.0, 1.0) : 0.0;
        return glm::length(p - (a + d * t));
    }
    const DV2 q = p - c;
    const double th = wrap0(std::atan2(q.y, q.x) - a0);
    if (th <= sweep) return std::abs(glm::length(q) - r);
    return std::min(glm::length(p - a), glm::length(p - b));
}

int Seg2::crossings(DV2 p) const {
    // A line, half-open in y: an end exactly at the ray's height counts with the
    // piece that rises above it, so two pieces meeting there count once.
    const auto line = [&](DV2 u, DV2 v) {
        if ((u.y > p.y) == (v.y > p.y)) return 0;
        const double x = u.x + (p.y - u.y) * (v.x - u.x) / (v.y - u.y);
        return x > p.x ? 1 : 0;
    };
    if (!arc) return line(a, b);
    // An arc, cut where it turns in y into pieces that run one way: each is a
    // line to the half-open rule, its crossing found on the circle.
    double cuts[4] = {0.0, 0.0, 0.0, 0.0};
    int nc = 0;
    for (double ext : {0.5 * kPi, 1.5 * kPi}) {
        const double t = wrap0(ext - a0);
        if (t > 0.0 && t < sweep) cuts[nc++] = t;
    }
    if (nc == 2 && cuts[1] < cuts[0]) std::swap(cuts[0], cuts[1]);
    double ts[6];
    int nt = 0;
    ts[nt++] = 0.0;
    for (int i = 0; i < nc; ++i) ts[nt++] = cuts[i];
    ts[nt++] = sweep;
    int n = 0;
    for (int i = 0; i + 1 < nt; ++i) {
        const double t0 = ts[i], t1 = ts[i + 1];
        const DV2 u = c + r * DV2(std::cos(a0 + t0), std::sin(a0 + t0));
        const DV2 v = c + r * DV2(std::cos(a0 + t1), std::sin(a0 + t1));
        if ((u.y > p.y) == (v.y > p.y)) continue;
        // The point of this monotone piece at height p.y.
        const double s = std::clamp((p.y - c.y) / r, -1.0, 1.0);
        const double base = std::asin(s);   // one of the two angles at that height
        double x = 0.0;
        bool found = false;
        for (double th : {base, kPi - base}) {
            const double t = wrap0(th - a0);
            if (t >= t0 - 1e-12 && t <= t1 + 1e-12) {
                x = c.x + r * std::cos(th);
                found = true;
                break;
            }
        }
        if (!found) x = 0.5 * (u.x + v.x);
        if (x > p.x) ++n;
    }
    return n;
}

double signedDistance(const std::vector<Seg2>& segs, DV2 p, int* nearest) {
    double d = 1e300;
    int cross = 0, best = -1;
    for (std::size_t i = 0; i < segs.size(); ++i) {
        const double di = segs[i].distance(p);
        if (di < d) { d = di; best = static_cast<int>(i); }
        cross += segs[i].crossings(p);
    }
    if (nearest) *nearest = best;
    return (cross & 1) ? -d : d;
}

std::vector<DV2> tessellate(const Seg2& s, double tol) {
    if (!s.arc) return {s.a, s.b};
    const double step = s.r > tol ? 2.0 * std::acos(std::max(-1.0, 1.0 - tol / s.r)) : kPi / 4.0;
    const int n = std::clamp(static_cast<int>(std::ceil(s.sweep / std::max(step, 1e-3))), 2, 512);
    std::vector<DV2> out;
    out.reserve(static_cast<std::size_t>(n) + 1);
    for (int i = 0; i <= n; ++i) out.push_back(s.at(static_cast<double>(i) / n));
    return out;
}

// --- Regions -------------------------------------------------------------------------------

namespace {

// A solid curve to cut up: a line or a counter-clockwise arc (circles are arcs of 2 pi).
struct Prim {
    int    curve = 0;
    bool   arc = false;
    DV2    a{0.0}, b{0.0};
    DV2    c{0.0};
    double r = 0.0, a0 = 0.0, sweep = 0.0;
    std::vector<double> cuts;   // lines: t in [0, 1]; arcs: offset from a0 in [0, sweep]

    DV2 at(double u) const {
        if (!arc) return a + (b - a) * u;
        return c + r * DV2(std::cos(a0 + u), std::sin(a0 + u));
    }
    double span() const { return arc ? sweep : 1.0; }
    // Where along it (its own parameter) point p is, if it is on it within eps.
    bool param(DV2 p, double eps, double& u) const {
        if (!arc) {
            const DV2 d = b - a;
            const double l2 = glm::dot(d, d);
            if (l2 <= 0.0) return false;
            u = glm::dot(p - a, d) / l2;
            const double tol = eps / std::sqrt(l2);
            if (u < -tol || u > 1.0 + tol) return false;
            u = std::clamp(u, 0.0, 1.0);
            return glm::length(p - at(u)) <= eps;
        }
        const DV2 q = p - c;
        if (std::abs(glm::length(q) - r) > eps) return false;
        u = wrap0(std::atan2(q.y, q.x) - a0);
        const double tol = eps / std::max(r, 1e-9);
        if (u > sweep + tol) {
            if (u > kTau - tol) u = 0.0;   // just before the start
            else return false;
        }
        u = std::clamp(u, 0.0, sweep);
        return true;
    }
};

void intersect(const Prim& A, const Prim& B, double eps, std::vector<DV2>& out) {
    if (!A.arc && !B.arc) {
        const DV2 d1 = A.b - A.a, d2 = B.b - B.a;
        const double den = cross2(d1, d2);
        if (std::abs(den) > 1e-14 * glm::length(d1) * glm::length(d2)) {
            const double t = cross2(B.a - A.a, d2) / den;
            out.push_back(A.a + d1 * t);
        }
        return;   // parallel: the end points on the other line are added anyway
    }
    if (A.arc && B.arc) {
        const DV2 d = B.c - A.c;
        const double l = glm::length(d);
        if (l < 1e-12 || l > A.r + B.r + eps || l < std::abs(A.r - B.r) - eps) return;
        const double x = (l * l + A.r * A.r - B.r * B.r) / (2.0 * l);
        const double h2 = A.r * A.r - x * x;
        const double h = h2 > 0.0 ? std::sqrt(h2) : 0.0;
        const DV2 e = d / l, n(-e.y, e.x);
        out.push_back(A.c + e * x + n * h);
        if (h > 0.0) out.push_back(A.c + e * x - n * h);
        return;
    }
    const Prim& L = A.arc ? B : A;
    const Prim& C = A.arc ? A : B;
    const DV2 d = L.b - L.a;
    const double l = glm::length(d);
    if (l <= 0.0) return;
    const DV2 e = d / l;
    const double t = glm::dot(C.c - L.a, e);
    const DV2 foot = L.a + e * t;
    const double h = glm::length(C.c - foot);
    if (h > C.r + eps) return;
    const double s = h < C.r ? std::sqrt(C.r * C.r - h * h) : 0.0;
    out.push_back(foot + e * s);
    if (s > 0.0) out.push_back(foot - e * s);
}

struct Piece {
    int  va = 0, vb = 0;
    Seg2 seg;   // from va to vb as cut (arcs counter-clockwise)
};

double loopArea(const std::vector<Seg2>& loop) {
    double A = 0.0;
    for (const Seg2& s : loop) {
        if (!s.arc) { A += 0.5 * cross2(s.a, s.b); continue; }
        // Green's theorem along the arc, either way it is walked (s.a -> s.b).
        const double t0 = s.a0, t1 = s.a0 + s.sweep;
        double I = s.r * s.c.x * (std::sin(t1) - std::sin(t0)) - s.r * s.c.y * (std::cos(t1) - std::cos(t0)) +
                   s.r * s.r * s.sweep;
        const DV2 start = s.c + s.r * DV2(std::cos(t0), std::sin(t0));
        if (glm::length(start - s.a) > glm::length(start - s.b)) I = -I;   // walked backwards
        A += 0.5 * I;
    }
    return A;
}

void loopBounds(const std::vector<Seg2>& loop, DV2& lo, DV2& hi) {
    lo = DV2(1e300);
    hi = DV2(-1e300);
    for (const Seg2& s : loop)
        for (const DV2& p : tessellate(s, 0.05)) {
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        }
}

bool insideLoop(const std::vector<Seg2>& loop, DV2 p) {
    int n = 0;
    for (const Seg2& s : loop) n += s.crossings(p);
    return (n & 1) != 0;
}

// A point well inside the area: on a few horizontal lines, the middle of the
// widest inside stretch, the one furthest from every edge.
DV2 samplePoint(const std::vector<Seg2>& segs, DV2 lo, DV2 hi) {
    DV2 best = 0.5 * (lo + hi);
    double bestD = -1.0;
    for (double f : {0.5, 0.37, 0.63, 0.25, 0.75, 0.13, 0.87, 0.05, 0.95}) {
        const double y = lo.y + (hi.y - lo.y) * f + 1e-7 * (hi.x - lo.x + 1.0);
        std::vector<double> xs;
        for (const Seg2& s : segs) {
            if (!s.arc) {
                if ((s.a.y > y) != (s.b.y > y)) xs.push_back(s.a.x + (y - s.a.y) * (s.b.x - s.a.x) / (s.b.y - s.a.y));
                continue;
            }
            const double dy = y - s.c.y;
            if (std::abs(dy) >= s.r) continue;
            const double dx = std::sqrt(s.r * s.r - dy * dy);
            for (double x : {s.c.x + dx, s.c.x - dx}) {
                const double t = wrap0(std::atan2(dy, x - s.c.x) - s.a0);
                if (t <= s.sweep) xs.push_back(x);
            }
        }
        std::sort(xs.begin(), xs.end());
        for (std::size_t i = 0; i + 1 < xs.size(); ++i) {
            const DV2 m(0.5 * (xs[i] + xs[i + 1]), y);
            const double d = -signedDistance(segs, m);
            if (d > bestD) { bestD = d; best = m; }
        }
    }
    return best;
}

} // namespace

std::vector<Region> regions(const Sketch& sk) {
    std::vector<Prim> prims;
    DV2 lo(1e300), hi(-1e300);
    for (const SkCurve& c : sk.curves) {
        if (c.construction || c.fixed) continue;
        Prim p;
        p.curve = c.id;
        if (c.type == CurveType::Line) {
            const SkPoint* a = sk.point(c.p0);
            const SkPoint* b = sk.point(c.p1);
            if (!a || !b || glm::length(a->p - b->p) < 1e-9) continue;
            p.a = a->p;
            p.b = b->p;
        } else {
            const SkPoint* ctr = sk.point(c.c);
            if (!ctr) continue;
            p.arc = true;
            p.c = ctr->p;
            p.r = sk.radius(c);
            if (!(p.r > 1e-9)) continue;
            sk.arcAngles(c, p.a0, p.sweep);
            p.a = p.at(0.0);
            p.b = p.at(p.sweep);
        }
        lo = glm::min(lo, glm::min(p.a, p.b) - (p.arc ? DV2(p.r) : DV2(0.0)));
        hi = glm::max(hi, glm::max(p.a, p.b) + (p.arc ? DV2(p.r) : DV2(0.0)));
        prims.push_back(p);
    }
    if (prims.empty()) return {};
    const double scale = std::max(1.0, glm::length(hi - lo));
    const double eps = 1e-7 * scale;

    // Cut every curve where another one crosses it or ends on it.
    for (Prim& p : prims) {
        p.cuts.push_back(0.0);
        p.cuts.push_back(p.span());
    }
    std::vector<DV2> xs;
    for (std::size_t i = 0; i < prims.size(); ++i)
        for (std::size_t j = i + 1; j < prims.size(); ++j) {
            xs.clear();
            intersect(prims[i], prims[j], eps, xs);
            for (const DV2& e : {prims[j].a, prims[j].b}) xs.push_back(e);
            for (const DV2& e : {prims[i].a, prims[i].b}) xs.push_back(e);
            for (const DV2& x : xs) {
                double ui = 0.0, uj = 0.0;
                if (prims[i].param(x, 10.0 * eps, ui) && prims[j].param(x, 10.0 * eps, uj)) {
                    prims[i].cuts.push_back(ui);
                    prims[j].cuts.push_back(uj);
                }
            }
        }

    // The pieces, their ends merged into vertices.
    std::vector<DV2> verts;
    const auto vertexOf = [&](DV2 p) {
        for (std::size_t i = 0; i < verts.size(); ++i)
            if (glm::length(verts[i] - p) <= 20.0 * eps) return static_cast<int>(i);
        verts.push_back(p);
        return static_cast<int>(verts.size()) - 1;
    };
    std::vector<Piece> pieces;
    for (Prim& p : prims) {
        std::sort(p.cuts.begin(), p.cuts.end());
        std::vector<double> u;
        for (double c : p.cuts)
            if (u.empty() || c - u.back() > (p.arc ? eps / std::max(p.r, 1e-9) : eps / glm::length(p.b - p.a)))
                u.push_back(c);
        if (p.arc && std::abs(p.sweep - kTau) < 1e-12) {
            // A whole circle: at least three pieces, so no piece starts where it ends.
            while (u.size() < 4) {
                double gap = 0.0;
                std::size_t at = 0;
                for (std::size_t i = 0; i + 1 < u.size(); ++i)
                    if (u[i + 1] - u[i] > gap) { gap = u[i + 1] - u[i]; at = i; }
                u.insert(u.begin() + static_cast<long>(at) + 1, 0.5 * (u[at] + u[at + 1]));
            }
        }
        for (std::size_t i = 0; i + 1 < u.size(); ++i) {
            Piece pc;
            pc.seg.curve = p.curve;
            pc.seg.a = p.at(u[i]);
            pc.seg.b = p.at(u[i + 1]);
            if (p.arc) {
                pc.seg.arc = true;
                pc.seg.c = p.c;
                pc.seg.r = p.r;
                pc.seg.a0 = p.a0 + u[i];
                pc.seg.sweep = u[i + 1] - u[i];
            }
            pc.va = vertexOf(pc.seg.a);
            pc.vb = vertexOf(pc.seg.b);
            if (pc.va == pc.vb) continue;
            pc.seg.a = verts[static_cast<std::size_t>(pc.va)];
            pc.seg.b = verts[static_cast<std::size_t>(pc.vb)];
            pieces.push_back(pc);
        }
    }

    // Pieces that dangle (an end no other piece meets) bound nothing.
    for (bool pruned = true; pruned;) {
        pruned = false;
        std::vector<int> deg(verts.size(), 0);
        for (const Piece& p : pieces) {
            ++deg[static_cast<std::size_t>(p.va)];
            ++deg[static_cast<std::size_t>(p.vb)];
        }
        const std::size_t n0 = pieces.size();
        pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [&](const Piece& p) {
                         return deg[static_cast<std::size_t>(p.va)] < 2 || deg[static_cast<std::size_t>(p.vb)] < 2;
                     }),
                     pieces.end());
        pruned = pieces.size() != n0;
    }
    if (pieces.empty()) return {};

    // Half-edges: 2k runs piece k forwards, 2k + 1 backwards. Round each vertex
    // they are sorted by the way they leave it (and how they curve, for two
    // that leave the same way).
    const int nh = static_cast<int>(pieces.size()) * 2;
    const auto from = [&](int h) { const Piece& p = pieces[static_cast<std::size_t>(h / 2)]; return h & 1 ? p.vb : p.va; };
    const auto to = [&](int h) { const Piece& p = pieces[static_cast<std::size_t>(h / 2)]; return h & 1 ? p.va : p.vb; };
    std::vector<double> ang(static_cast<std::size_t>(nh)), curv(static_cast<std::size_t>(nh));
    for (int h = 0; h < nh; ++h) {
        const Seg2& s = pieces[static_cast<std::size_t>(h / 2)].seg;
        const bool back = h & 1;
        DV2 t = s.tangentAt(back ? 1.0 : 0.0);
        if (back) t = -t;
        ang[static_cast<std::size_t>(h)] = std::atan2(t.y, t.x);
        // Turning left (counter-clockwise) is positive.
        curv[static_cast<std::size_t>(h)] = s.arc ? (back ? -1.0 : 1.0) / s.r : 0.0;
    }
    std::vector<std::vector<int>> out(verts.size());
    for (int h = 0; h < nh; ++h) out[static_cast<std::size_t>(from(h))].push_back(h);
    for (std::vector<int>& o : out)
        std::sort(o.begin(), o.end(), [&](int x, int y) {
            const double ax = ang[static_cast<std::size_t>(x)], ay = ang[static_cast<std::size_t>(y)];
            if (std::abs(ax - ay) > 1e-9) return ax < ay;
            return curv[static_cast<std::size_t>(x)] < curv[static_cast<std::size_t>(y)];
        });
    // next(h): at h's end, the edge leaving just clockwise of the way back --
    // the face on h's left, walked round.
    std::vector<int> next(static_cast<std::size_t>(nh), -1);
    for (int h = 0; h < nh; ++h) {
        const std::vector<int>& o = out[static_cast<std::size_t>(to(h))];
        const int twin = h ^ 1;
        const auto it = std::find(o.begin(), o.end(), twin);
        if (it == o.end()) continue;
        const std::size_t k = static_cast<std::size_t>(it - o.begin());
        next[static_cast<std::size_t>(h)] = o[(k + o.size() - 1) % o.size()];
    }

    struct Loop {
        std::vector<Seg2> segs;
        double area = 0.0;
    };
    std::vector<Loop> faces, outers;
    std::vector<char> seen(static_cast<std::size_t>(nh), 0);
    for (int h0 = 0; h0 < nh; ++h0) {
        if (seen[static_cast<std::size_t>(h0)]) continue;
        Loop L;
        bool closed = false;
        for (int h = h0, guard = 0; guard <= nh; ++guard) {
            if (h < 0) break;
            if (seen[static_cast<std::size_t>(h)]) { closed = h == h0; break; }
            seen[static_cast<std::size_t>(h)] = 1;
            Seg2 s = pieces[static_cast<std::size_t>(h / 2)].seg;
            if (h & 1) std::swap(s.a, s.b);   // walked backwards; arcs keep their angles
            L.segs.push_back(s);
            h = next[static_cast<std::size_t>(h)];
        }
        if (!closed || L.segs.size() < 2) continue;
        L.area = loopArea(L.segs);
        const double tiny = 1e-9 * scale * scale;
        if (L.area > tiny) faces.push_back(std::move(L));
        else if (L.area < -tiny) outers.push_back(std::move(L));
    }

    std::vector<Region> rs(faces.size());
    for (std::size_t i = 0; i < faces.size(); ++i) {
        rs[i].boundary = faces[i].segs;
        rs[i].outerCount = static_cast<int>(faces[i].segs.size());
        rs[i].area = faces[i].area;
        loopBounds(faces[i].segs, rs[i].lo, rs[i].hi);
    }
    // Each component's outline (walked clockwise) is a hole in the smallest
    // face of another component that holds it.
    for (const Loop& o : outers) {
        const Seg2& s = o.segs.front();
        const DV2 mid = s.at(0.5);
        DV2 t = s.tangentAt(0.5);
        if (glm::length(s.a - s.at(0.0)) > glm::length(s.a - s.at(1.0))) t = -t;
        const DV2 probe = mid + DV2(-t.y, t.x) * (1e-5 * scale);   // just to its left: outside it
        int best = -1;
        for (std::size_t i = 0; i < faces.size(); ++i) {
            if (!insideLoop(faces[i].segs, probe)) continue;
            if (best < 0 || faces[i].area < faces[static_cast<std::size_t>(best)].area) best = static_cast<int>(i);
        }
        if (best < 0) continue;
        Region& r = rs[static_cast<std::size_t>(best)];
        r.boundary.insert(r.boundary.end(), o.segs.begin(), o.segs.end());
        r.area += o.area;   // negative
    }
    for (Region& r : rs) {
        for (const Seg2& s : r.boundary) r.curves.push_back(s.curve);
        std::sort(r.curves.begin(), r.curves.end());
        r.curves.erase(std::unique(r.curves.begin(), r.curves.end()), r.curves.end());
        r.sample = samplePoint(r.boundary, r.lo, r.hi);
    }
    // Nesting: inside how many other regions' outlines (their holes not taken
    // out -- a disc in a plate's hole is one deep). A face is never inside its
    // neighbour's outline, so overlapping shapes all stay at the top.
    for (std::size_t i = 0; i < rs.size(); ++i)
        for (std::size_t j = 0; j < rs.size(); ++j)
            if (i != j && insideLoop(faces[j].segs, rs[i].sample)) ++rs[i].depth;
    // Big ones first: the order the panel lists them in.
    std::sort(rs.begin(), rs.end(), [](const Region& a, const Region& b) { return a.area > b.area; });
    return rs;
}

std::vector<Seg2> unionBoundary(const std::vector<Region>& rs, const std::vector<int>& chosen) {
    // A piece both of whose sides are chosen is inside the union: it appears
    // once in each of the two regions' outlines.
    const auto key = [](const Seg2& s) {
        auto q = [](double v) { return static_cast<long long>(std::llround(v * 1e5)); };
        long long ax = q(s.a.x), ay = q(s.a.y), bx = q(s.b.x), by = q(s.b.y);
        if (std::make_pair(ax, ay) > std::make_pair(bx, by)) { std::swap(ax, bx); std::swap(ay, by); }
        return std::make_tuple(s.curve, ax, ay, bx, by);
    };
    std::map<std::tuple<int, long long, long long, long long, long long>, int> count;
    for (int i : chosen)
        if (i >= 0 && i < static_cast<int>(rs.size()))
            for (const Seg2& s : rs[static_cast<std::size_t>(i)].boundary) ++count[key(s)];
    std::vector<Seg2> out;
    for (int i : chosen)
        if (i >= 0 && i < static_cast<int>(rs.size()))
            for (const Seg2& s : rs[static_cast<std::size_t>(i)].boundary)
                if (count[key(s)] == 1) out.push_back(s);
    return out;
}

std::vector<int> defaultRegions(const std::vector<Region>& rs) {
    std::vector<int> out;
    for (std::size_t i = 0; i < rs.size(); ++i)
        if (rs[i].depth % 2 == 0) out.push_back(static_cast<int>(i));
    return out;
}

int matchRegion(const std::vector<Region>& rs, const std::vector<int>& curves) {
    int best = -1;
    double bestScore = 0.0;
    for (std::size_t i = 0; i < rs.size(); ++i) {
        int common = 0;
        for (int c : curves)
            if (std::binary_search(rs[i].curves.begin(), rs[i].curves.end(), c)) ++common;
        const double uni = static_cast<double>(curves.size() + rs[i].curves.size() - static_cast<std::size_t>(common));
        const double score = uni > 0.0 ? common / uni : 0.0;
        if (score > bestScore + 1e-12) { bestScore = score; best = static_cast<int>(i); }
    }
    return bestScore >= 0.5 ? best : -1;
}

} // namespace cad
