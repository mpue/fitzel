// The sketch editor of the "Parametric design" window (CadPanel.hpp): the
// sketch drawn flat, the tools that add to it, the constraints and
// dimensions that hold it.
//
// Drawing infers what one would otherwise click for: a line drawn within a
// few degrees of level is made horizontal (or vertical), a click on an
// existing point reuses that point (the lines are joined, not merely meeting),
// a click on a curve puts the new point on it. A rectangle comes with its four
// right angles, a centred one with its centre held by a diagonal.
//
// A fillet keeps the corner it rounds: the two lines become construction
// lines to the corner (every dimension on them still measures the sharp
// part), and the solid outline runs along them to the arc. Fusion drops the
// corner and with it the dimensions that were measured to it.
//
// The part as it stood before the sketch is cut by the sketch's plane and
// drawn underneath: where the face ends, where the holes already are.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <imgui.h>

#include "CadIcons.hpp"
#include "CadPanel.hpp"
#include "UiStyle.hpp"

namespace cadui {

using namespace cad;

namespace {

constexpr double kPi = 3.14159265358979323846;

struct View {
    ImVec2 o{0, 0}, size{1, 1};
    DV2    centre{0.0};
    double scale = 4.0;
    ImVec2 screen(DV2 p) const {
        return ImVec2(static_cast<float>(o.x + 0.5 * size.x + (p.x - centre.x) * scale),
                      static_cast<float>(o.y + 0.5 * size.y - (p.y - centre.y) * scale));
    }
    DV2 sketch(ImVec2 s) const {
        return {centre.x + (s.x - o.x - 0.5 * size.x) / scale, centre.y - (s.y - o.y - 0.5 * size.y) / scale};
    }
};

double cross2(DV2 a, DV2 b) { return a.x * b.y - a.y * b.x; }

// A curve as a boundary piece (circles whole).
Seg2 segOf(const Sketch& sk, const SkCurve& c) {
    Seg2 s;
    s.curve = c.id;
    if (c.type == CurveType::Line) {
        const SkPoint* a = sk.point(c.p0);
        const SkPoint* b = sk.point(c.p1);
        if (a && b) {
            s.a = a->p;
            s.b = b->p;
        }
        return s;
    }
    const SkPoint* ctr = sk.point(c.c);
    s.arc = true;
    s.c = ctr ? ctr->p : DV2(0.0);
    s.r = sk.radius(c);
    sk.arcAngles(c, s.a0, s.sweep);
    s.a = s.at(0.0);
    s.b = s.at(1.0);
    return s;
}

// The point of curve c nearest p.
DV2 nearestOn(const Sketch& sk, const SkCurve& c, DV2 p) {
    const Seg2 s = segOf(sk, c);
    if (!s.arc) {
        const DV2 d = s.b - s.a;
        const double l2 = glm::dot(d, d);
        const double t = l2 > 0.0 ? std::clamp(glm::dot(p - s.a, d) / l2, 0.0, 1.0) : 0.0;
        return s.a + d * t;
    }
    const DV2 q = p - s.c;
    const double l = glm::length(q);
    return l > 0.0 ? s.c + q / l * s.r : s.a;
}

bool isLine(const SkCurve* c) { return c && c->type == CurveType::Line; }
bool isRound(const SkCurve* c) { return c && c->type != CurveType::Line; }

// Which of the ways a constraint could hold the sketch holds now.
void senseFor(const Sketch& sk, SkConstraint& k) {
    const auto P = [&](int id) { const SkPoint* p = sk.point(id); return p ? p->p : DV2(0.0); };
    const SkCurve* ca = sk.curve(k.a);
    const SkCurve* cb = sk.curve(k.b);
    switch (k.type) {
    case ConType::Tangent: {
        const SkCurve* round = isRound(ca) ? ca : cb;
        const SkCurve* line = isLine(ca) ? ca : isLine(cb) ? cb : nullptr;
        if (round && line) {
            const DV2 a = P(line->p0), d = P(line->p1) - a;
            k.sense = cross2(d, P(round->c) - a) < 0.0 ? -1 : 1;
        } else if (isRound(ca) && isRound(cb)) {
            const double d = glm::length(P(ca->c) - P(cb->c));
            k.sense = d < std::max(sk.radius(*ca), sk.radius(*cb)) ? 1 : 0;
        }
        break;
    }
    case ConType::Distance:
        if (sk.point(k.a) && isLine(cb)) {
            const DV2 a = P(cb->p0), d = P(cb->p1) - a;
            k.sense = cross2(d, P(k.a) - a) < 0.0 ? -1 : 1;
        } else if (isLine(ca) && isLine(cb)) {
            const DV2 a = P(cb->p0), d = P(cb->p1) - a;
            k.sense = cross2(d, P(ca->p0) - a) < 0.0 ? -1 : 1;
        }
        break;
    case ConType::HDistance:
    case ConType::VDistance: {
        DV2 a, b;
        if (sk.point(k.a) && sk.point(k.b)) { a = P(k.a); b = P(k.b); }
        else if (isLine(ca)) { a = P(ca->p0); b = P(ca->p1); }
        const double d = k.type == ConType::HDistance ? b.x - a.x : b.y - a.y;
        k.sense = d < 0.0 ? -1 : 1;
        break;
    }
    default:
        break;
    }
}

// A constraint's picture: Fusion's glyphs, the same as on its button.
cadicon::Icon glyph(ConType t) {
    using cadicon::Icon;
    switch (t) {
    case ConType::Coincident:    return Icon::Coincident;
    case ConType::Horizontal:    return Icon::Horizontal;
    case ConType::Vertical:      return Icon::Vertical;
    case ConType::Parallel:      return Icon::Parallel;
    case ConType::Perpendicular: return Icon::Perpendicular;
    case ConType::Tangent:       return Icon::Tangent;
    case ConType::Equal:         return Icon::Equal;
    case ConType::Fix:           return Icon::Fix;
    case ConType::PointOnCurve:  return Icon::OnCurve;
    case ConType::Midpoint:      return Icon::Midpoint;
    case ConType::Symmetric:     return Icon::Symmetry;
    case ConType::Concentric:    return Icon::Concentric;
    default:                     return Icon::Dimension;
    }
}

// Where a constraint's glyph sits (sketch mm), beside what it holds.
DV2 glyphAt(const Sketch& sk, const SkConstraint& k, double pxToMm) {
    const auto P = [&](int id) { const SkPoint* p = sk.point(id); return p ? p->p : DV2(0.0); };
    const auto lineMid = [&](const SkCurve* c, double side) {
        const DV2 a = P(c->p0), b = P(c->p1);
        DV2 d = b - a;
        const double l = glm::length(d);
        d = l > 0.0 ? d / l : DV2(1.0, 0.0);
        return 0.5 * (a + b) + DV2(-d.y, d.x) * (side * 11.0 * pxToMm);
    };
    const SkCurve* ca = sk.curve(k.a);
    const SkCurve* cb = sk.curve(k.b);
    if (k.type == ConType::Horizontal || k.type == ConType::Vertical) {
        if (isLine(ca)) return lineMid(ca, 1.0);
        return 0.5 * (P(k.a) + P(k.b)) + DV2(0.0, 10.0 * pxToMm);
    }
    if (isLine(ca) && (k.type == ConType::Parallel || k.type == ConType::Perpendicular || k.type == ConType::Equal))
        return lineMid(ca, -1.0);
    if (k.type == ConType::Tangent || k.type == ConType::Equal || k.type == ConType::Concentric) {
        const SkCurve* round = isRound(ca) ? ca : cb;
        if (round) return P(round->c) + DV2(sk.radius(*round) * 0.7, sk.radius(*round) * 0.7);
    }
    if (k.type == ConType::Symmetric) return 0.5 * (P(k.a) + P(k.b)) + DV2(8.0, 8.0) * pxToMm;
    if (sk.point(k.a)) return P(k.a) + DV2(9.0, -9.0) * pxToMm;
    return DV2(0.0);
}

// The value a dimension shows: its name when it reads one, else the number.
std::string dimText(const SkConstraint& c) {
    std::string v = formatNumber(c.value);
    if (c.type == ConType::Diameter) v = "D " + v;
    if (c.type == ConType::Radius) v = "R " + v;
    if (c.type == ConType::Angle) v += " deg";
    // A number (with or without its unit) shows as the number; an expression
    // that reads a parameter shows what it reads too.
    Expr e;
    std::string err;
    const bool plain = c.expr.empty() || (e.parse(c.expr, err) && e.names().empty());
    if (!plain) v = c.expr + " = " + v;
    if (c.reference) v = "(" + v + ")";
    return v;
}

} // namespace

// --- The view ------------------------------------------------------------------------------

void CadTool::sketchView(ImVec2 size) {
    Feature* f = editing();
    if (!f) return;
    Sketch& sk = f->sketch;
    ImGuiIO& io = ImGui::GetIO();
    View v;
    v.o = ImGui::GetCursorScreenPos();
    v.size = size;
    m_skO = v.o;
    m_skSize = size;
    ImGui::InvisibleButton("##sketch", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                                 ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();

    // Fit: the sketch and the part under it.
    if (m_skFit) {
        DV2 lo(1e300), hi(-1e300);
        for (const SkPoint& p : sk.points)
            if (!p.hidden) {
                lo = glm::min(lo, p.p);
                hi = glm::max(hi, p.p);
            }
        for (const SkCurve& c : sk.curves)
            if (c.type != CurveType::Line) {
                const Seg2 s = segOf(sk, c);
                lo = glm::min(lo, s.c - DV2(s.r));
                hi = glm::max(hi, s.c + DV2(s.r));
            }
        // The part's extent in the plane.
        const Frame fr = sketchFrame(m_build, f->id);
        if (m_build.lo.x <= m_build.hi.x)
            for (int k = 0; k < 8; ++k) {
                const DV3 c(k & 1 ? m_build.hi.x : m_build.lo.x, k & 2 ? m_build.hi.y : m_build.lo.y,
                            k & 4 ? m_build.hi.z : m_build.lo.z);
                const DV2 q = fr.local(c);
                lo = glm::min(lo, q);
                hi = glm::max(hi, q);
            }
        if (lo.x > hi.x) { lo = DV2(-20.0); hi = DV2(20.0); }
        const DV2 ext = glm::max(hi - lo, DV2(10.0));
        m_skCenter = 0.5 * (lo + hi);
        m_skScale = std::min(size.x / ext.x, size.y / ext.y) * 0.8;
        m_skFit = false;
    }
    v.centre = m_skCenter;
    v.scale = m_skScale;
    const double pxToMm = 1.0 / v.scale;

    // Pan and zoom (about the mouse).
    if (hovered && io.MouseWheel != 0.0f) {
        const DV2 at = v.sketch(io.MousePos);
        m_skScale = std::clamp(m_skScale * std::pow(1.2, static_cast<double>(io.MouseWheel)), 0.01, 5000.0);
        v.scale = m_skScale;
        const DV2 after = v.sketch(io.MousePos);
        m_skCenter += at - after;
        v.centre = m_skCenter;
    }
    if (active && (ImGui::IsMouseDragging(ImGuiMouseButton_Middle) || ImGui::IsMouseDragging(ImGuiMouseButton_Right))) {
        m_skCenter -= DV2(io.MouseDelta.x, -io.MouseDelta.y) / v.scale;
        v.centre = m_skCenter;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(v.o, ImVec2(v.o.x + size.x, v.o.y + size.y), true);
    dl->AddRectFilled(v.o, ImVec2(v.o.x + size.x, v.o.y + size.y), IM_COL32(30, 34, 42, 255));

    // Grid: a step of 1, 2 or 5 times a power of ten, 25 px or more.
    {
        double step = 1e-3;
        for (double base = 1e-3; base < 1e6; base *= 10.0) {
            bool done = false;
            for (double m : {1.0, 2.0, 5.0})
                if (base * m * v.scale >= 25.0) {
                    step = base * m;
                    done = true;
                    break;
                }
            if (done) break;
        }
        const DV2 lo = v.sketch(ImVec2(v.o.x, v.o.y + size.y)), hi = v.sketch(ImVec2(v.o.x + size.x, v.o.y));
        for (double x = std::floor(lo.x / step) * step; x <= hi.x; x += step) {
            const bool major = std::abs(std::fmod(std::abs(x) + 1e-9, step * 5.0)) < 1e-6 * step;
            dl->AddLine(v.screen({x, lo.y}), v.screen({x, hi.y}), major ? IM_COL32(60, 66, 80, 255) : IM_COL32(42, 47, 58, 255));
        }
        for (double y = std::floor(lo.y / step) * step; y <= hi.y; y += step) {
            const bool major = std::abs(std::fmod(std::abs(y) + 1e-9, step * 5.0)) < 1e-6 * step;
            dl->AddLine(v.screen({lo.x, y}), v.screen({hi.x, y}), major ? IM_COL32(60, 66, 80, 255) : IM_COL32(42, 47, 58, 255));
        }
        dl->AddLine(v.screen({lo.x, 0}), v.screen({hi.x, 0}), IM_COL32(170, 70, 70, 200), 1.5f);
        dl->AddLine(v.screen({0, lo.y}), v.screen({0, hi.y}), IM_COL32(70, 170, 70, 200), 1.5f);
        char b[32];
        std::snprintf(b, sizeof b, "grid %s mm", formatNumber(step).c_str());
        dl->AddText(ImVec2(v.o.x + size.x - 110.0f, v.o.y + size.y - 20.0f), IM_COL32(150, 155, 170, 200), b);
    }

    // The part under the sketch, cut by its plane.
    if (m_showSection) {
        static auto lastSection = std::chrono::steady_clock::now();
        const DV2 lo = v.sketch(ImVec2(v.o.x, v.o.y + size.y)), hi = v.sketch(ImVec2(v.o.x + size.x, v.o.y));
        const bool covered = lo.x >= m_sectionLo.x && lo.y >= m_sectionLo.y && hi.x <= m_sectionHi.x && hi.y <= m_sectionHi.y &&
                             std::abs(m_sectionScale - v.scale) < 0.3 * v.scale;
        const auto now = std::chrono::steady_clock::now();
        if ((m_underGen != m_generation || !covered) &&
            std::chrono::duration<double>(now - lastSection).count() > 0.25) {
            lastSection = now;
            m_underGen = m_generation;
            m_section.clear();
            const int at = m_design.indexOf(f->id);
            if (at > 0) {
                Design d = m_design;
                d.rollback = at - 1;
                m_under = rebuild(d);
                const Frame fr = sketchFrame(m_build, f->id);
                const DV2 pad = 0.25 * (hi - lo);
                m_sectionLo = lo - pad;
                m_sectionHi = hi + pad;
                m_sectionScale = v.scale;
                const int nx = 220;
                const DV2 ext = m_sectionHi - m_sectionLo;
                const double h = ext.x / nx;
                const int ny = std::max(2, static_cast<int>(std::ceil(ext.y / h)));
                std::vector<double> val(static_cast<std::size_t>((nx + 1) * (ny + 1)));
                for (int j = 0; j <= ny; ++j)
                    for (int i = 0; i <= nx; ++i) {
                        const DV3 p = fr.world(m_sectionLo + DV2(i * h, j * h), -0.01);
                        double d0 = 1e9;
                        for (const BuiltBody& bb : m_under.bodies)
                            if (m_under.prog.valid(bb.root)) d0 = std::min(d0, m_under.prog.eval(bb.root, p));
                        val[static_cast<std::size_t>(j * (nx + 1) + i)] = d0;
                    }
                // Marching squares.
                const auto V = [&](int i, int j) { return val[static_cast<std::size_t>(j * (nx + 1) + i)]; };
                const auto P = [&](int i, int j) { return m_sectionLo + DV2(i * h, j * h); };
                for (int j = 0; j < ny; ++j)
                    for (int i = 0; i < nx; ++i) {
                        const double c[4] = {V(i, j), V(i + 1, j), V(i + 1, j + 1), V(i, j + 1)};
                        const DV2 q[4] = {P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)};
                        DV2 cut[4];
                        int n = 0;
                        for (int e = 0; e < 4; ++e) {
                            const double a = c[e], b = c[(e + 1) % 4];
                            if ((a <= 0.0) == (b <= 0.0)) continue;
                            const double t = a / (a - b);
                            cut[n++] = q[e] + (q[(e + 1) % 4] - q[e]) * t;
                        }
                        if (n >= 2) m_section.push_back({cut[0], cut[1]});
                        if (n == 4) m_section.push_back({cut[2], cut[3]});
                    }
            }
        }
        for (const auto& [a, b] : m_section) dl->AddLine(v.screen(a), v.screen(b), IM_COL32(150, 165, 190, 170), 2.0f);
    }

    const SolveReport rep = [&] {
        const auto it = m_build.sketchSolve.find(f->id);
        return it == m_build.sketchSolve.end() ? SolveReport{} : it->second;
    }();
    const auto isFreePoint = [&](int id) { return std::find(rep.freePoints.begin(), rep.freePoints.end(), id) != rep.freePoints.end(); };
    const auto isFreeCurve = [&](int id) { return std::find(rep.freeCurves.begin(), rep.freeCurves.end(), id) != rep.freeCurves.end(); };
    const auto isSel = [&](int id) { return std::find(m_skSel.begin(), m_skSel.end(), id) != m_skSel.end(); };
    const auto isFailing = [&](int id) { return std::find(rep.failing.begin(), rep.failing.end(), id) != rep.failing.end(); };

    // --- What is under the mouse -------------------------------------------------------
    const DV2 mouse = v.sketch(io.MousePos);
    struct Snap {
        int point = -1, curve = -1;
        DV2 at{0.0};
    };
    const auto snapAt = [&](ImVec2 sp, int skipPoint) {
        Snap s;
        s.at = v.sketch(sp);
        double best = 9.0;
        for (const SkPoint& p : sk.points) {
            if (p.hidden || p.id == skipPoint) continue;
            const ImVec2 q = v.screen(p.p);
            const double d = std::hypot(q.x - sp.x, q.y - sp.y);
            if (d < best) { best = d; s.point = p.id; s.at = p.p; }
        }
        if (s.point >= 0) return s;
        best = 6.0;
        for (const SkCurve& c : sk.curves) {
            if (c.fixed) continue;
            const DV2 q = nearestOn(sk, c, s.at);
            const double d = glm::length(q - v.sketch(sp)) * v.scale;
            if (d < best) { best = d; s.curve = c.id; }
        }
        if (s.curve >= 0) s.at = nearestOn(sk, *sk.curve(s.curve), s.at);
        return s;
    };
    // Hover for the select tool: a point, else a glyph or a label, else a curve.
    std::vector<std::pair<int, ImVec4>> labels;   // constraint id -> its rectangle (screen)
    m_skHover = -1;
    {
        const Snap s = snapAt(io.MousePos, -1);
        if (s.point >= 0 && !(s.point == kOrigin && m_tool != Tool::Select)) m_skHover = s.point;
        else if (s.point == kOrigin) m_skHover = kOrigin;
    }

    // --- Curves and points ------------------------------------------------------------------
    for (const SkCurve& c : sk.curves) {
        if (c.fixed) continue;
        const Seg2 s = segOf(sk, c);
        ImU32 color = c.construction ? IM_COL32(230, 160, 60, 230)
                    : isFreeCurve(c.id) ? IM_COL32(110, 170, 255, 255) : IM_COL32(235, 238, 245, 255);
        if (isSel(c.id)) color = IM_COL32(255, 220, 60, 255);
        const std::vector<DV2> pts = tessellate(s, 0.5 / v.scale);
        for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
            if (c.construction && (i % 2)) continue;   // dashed
            dl->AddLine(v.screen(pts[i]), v.screen(pts[i + 1]), color, isSel(c.id) ? 2.6f : 1.8f);
        }
        if (c.construction && !s.arc && pts.size() == 2) {
            // A straight construction line dashed by length.
            const DV2 a = pts[0], b = pts[1];
            const double l = glm::length(b - a) * v.scale;
            const int n = std::max(1, static_cast<int>(l / 8.0));
            for (int i = 0; i < n; i += 2)
                dl->AddLine(v.screen(a + (b - a) * (static_cast<double>(i) / n)),
                            v.screen(a + (b - a) * (static_cast<double>(std::min(i + 1, n)) / n)), color, 1.6f);
        }
    }
    // Hovered curve (for selecting).
    if (m_skHover < 0 && hovered) {
        double best = 6.0;
        for (const SkCurve& c : sk.curves) {
            if (c.fixed) continue;
            const double d = glm::length(nearestOn(sk, c, mouse) - mouse) * v.scale;
            if (d < best) { best = d; m_skHover = c.id; }
        }
        if (m_skHover >= 0 && m_tool == Tool::Select) {
            const Seg2 s = segOf(sk, *sk.curve(m_skHover));
            const std::vector<DV2> pts = tessellate(s, 0.5 / v.scale);
            for (std::size_t i = 0; i + 1 < pts.size(); ++i)
                dl->AddLine(v.screen(pts[i]), v.screen(pts[i + 1]), IM_COL32(150, 230, 255, 140), 5.0f);
        }
    }
    for (const SkPoint& p : sk.points) {
        if (p.hidden) continue;
        const ImVec2 q = v.screen(p.p);
        bool lone = true;
        for (const SkCurve& c : sk.curves)
            if (c.p0 == p.id || c.p1 == p.id || c.c == p.id) lone = false;
        ImU32 color = p.fixed ? IM_COL32(255, 120, 120, 255)
                    : isFreePoint(p.id) ? IM_COL32(110, 170, 255, 255) : IM_COL32(235, 238, 245, 255);
        if (isSel(p.id)) color = IM_COL32(255, 220, 60, 255);
        const float r = p.id == m_skHover ? 5.0f : 3.5f;
        if (lone && !p.fixed) {
            // A hole's centre: a cross in a ring.
            dl->AddCircle(q, 6.0f, color, 16, 1.5f);
            dl->AddLine(ImVec2(q.x - 4, q.y), ImVec2(q.x + 4, q.y), color);
            dl->AddLine(ImVec2(q.x, q.y - 4), ImVec2(q.x, q.y + 4), color);
        }
        dl->AddRectFilled(ImVec2(q.x - r, q.y - r), ImVec2(q.x + r, q.y + r), color);
    }

    // --- Constraints and dimensions ------------------------------------------------------------
    const auto P = [&](int id) { const SkPoint* p = sk.point(id); return p ? p->p : DV2(0.0); };
    // Glyphs that would land on each other are set side by side.
    std::vector<std::pair<ImVec2, int>> taken;
    for (SkConstraint& c : sk.cons) {
        const bool sel = isSel(c.id), fail = isFailing(c.id);
        if (!isDimension(c.type)) {
            if (c.type == ConType::Coincident) continue;   // shown by the shared point
            ImVec2 at = v.screen(glyphAt(sk, c, pxToMm));
            const float gs = std::round(ImGui::GetFontSize() * 1.15f);
            int same = 0;
            for (const auto& [q, n] : taken)
                if (std::abs(q.x - at.x) < gs * 0.8f && std::abs(q.y - at.y) < gs * 0.7f) same = std::max(same, n + 1);
            taken.push_back({at, same});
            at.x += (gs + 2.0f) * static_cast<float>(same);
            const ImVec4 r(at.x - gs * 0.5f, at.y - gs * 0.5f, at.x + gs * 0.5f, at.y + gs * 0.5f);
            dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.z, r.w),
                              fail ? IM_COL32(150, 40, 40, 230) : sel ? IM_COL32(160, 130, 20, 230) : IM_COL32(50, 56, 70, 220), 3.0f);
            cadicon::draw(dl, glyph(c.type), at, gs * 0.34f, IM_COL32(220, 225, 235, 255));
            labels.push_back({c.id, r});
            continue;
        }
        // A dimension: leader lines from what it measures to its label.
        const SkCurve* ca = sk.curve(c.a);
        const SkCurve* cb = sk.curve(c.b);
        DV2 a(0.0), b(0.0);
        bool twoEnds = true;
        if (sk.point(c.a) && sk.point(c.b)) { a = P(c.a); b = P(c.b); }
        else if (isLine(ca) && !cb && !sk.point(c.b)) { a = P(ca->p0); b = P(ca->p1); }
        else if (sk.point(c.a) && isLine(cb)) { a = P(c.a); b = nearestOn(sk, *cb, a); }
        else if (isLine(ca) && isLine(cb)) {
            a = 0.5 * (P(ca->p0) + P(ca->p1));
            b = c.type == ConType::Angle ? 0.5 * (P(cb->p0) + P(cb->p1)) : nearestOn(sk, *cb, a);
        } else if (isRound(ca)) {
            a = P(ca->c);
            twoEnds = false;
        }
        if (c.at == DV2(0.0)) c.at = 0.5 * (a + b) + DV2(0.0, 12.0 * pxToMm);
        const ImVec2 L = v.screen(c.at);
        const ImU32 lc = fail ? IM_COL32(255, 90, 80, 230) : c.reference ? IM_COL32(150, 150, 160, 200) : IM_COL32(120, 210, 255, 220);
        if (twoEnds && c.type != ConType::Angle) {
            DV2 d = b - a;
            if (c.type == ConType::HDistance) d = DV2(b.x - a.x, 0.0);
            if (c.type == ConType::VDistance) d = DV2(0.0, b.y - a.y);
            const double l = glm::length(d);
            const DV2 u = l > 0.0 ? d / l : DV2(1.0, 0.0), n(-u.y, u.x);
            const double off = glm::dot(c.at - a, n);
            const DV2 a2 = a + n * off, b2 = a + d + n * off;
            dl->AddLine(v.screen(a), v.screen(a2), lc, 1.0f);
            dl->AddLine(v.screen(a + d), v.screen(b2), lc, 1.0f);
            dl->AddLine(v.screen(a2), v.screen(b2), lc, 1.2f);
            for (const auto& [tip, dir] : {std::pair{a2, u}, std::pair{b2, -u}}) {
                const DV2 bk = tip + dir * (8.0 * pxToMm);
                dl->AddTriangleFilled(v.screen(tip), v.screen(bk + n * (3.0 * pxToMm)), v.screen(bk - n * (3.0 * pxToMm)), lc);
            }
        } else {
            dl->AddLine(v.screen(a), L, lc, 1.0f);
            if (c.type == ConType::Angle) dl->AddLine(v.screen(b), L, lc, 1.0f);
        }
        const std::string text = dimText(c);
        const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
        const ImVec4 r(L.x - ts.x * 0.5f - 4, L.y - ts.y * 0.5f - 2, L.x + ts.x * 0.5f + 4, L.y + ts.y * 0.5f + 2);
        dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.z, r.w), sel ? IM_COL32(120, 100, 20, 240) : IM_COL32(24, 28, 36, 235), 3.0f);
        dl->AddRect(ImVec2(r.x, r.y), ImVec2(r.z, r.w), lc, 3.0f);
        dl->AddText(ImVec2(L.x - ts.x * 0.5f, L.y - ts.y * 0.5f), IM_COL32(230, 240, 255, 255), text.c_str());
        labels.push_back({c.id, r});
    }
    int hoverLabel = -1;
    if (hovered)
        for (const auto& [id, r] : labels)
            if (io.MousePos.x >= r.x && io.MousePos.x <= r.z && io.MousePos.y >= r.y && io.MousePos.y <= r.w) hoverLabel = id;
    if (hoverLabel >= 0 && m_tool == Tool::Select) {
        const SkConstraint* c = sk.con(hoverLabel);
        if (c) ImGui::SetTooltip("%s%s", conName(c->type), isDimension(c->type) ? "\ndouble-click to type its value" : "\nclick to select, Del removes it");
    }

    // --- The tools -------------------------------------------------------------------------------
    bool edited = false;
    const auto newPoint = [&](const Snap& s) {
        if (s.point >= 0) return s.point;
        const int id = sk.addPoint(s.at);
        if (s.curve >= 0) {
            SkConstraint k;
            k.id = sk.nextId++;
            k.type = ConType::PointOnCurve;
            k.a = id;
            k.b = s.curve;
            sk.cons.push_back(k);
        }
        return id;
    };
    const auto addCon = [&](ConType t, int a, int b = -1, int c = -1) {
        SkConstraint k;
        k.id = sk.nextId++;
        k.type = t;
        k.a = a;
        k.b = b;
        k.c = c;
        senseFor(sk, k);
        std::string why;
        if (!tryAdd(sk, k, why)) {
            m_message = std::string(conName(t)) + ": " + why;
            m_messageTime = 0.0f;
            return false;
        }
        return true;
    };
    const bool clicked = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const bool cancel = (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !ImGui::IsMouseDragging(ImGuiMouseButton_Right)) ||
                        (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive());
    if (cancel) {
        if (!m_chain.empty()) {
            m_chain.clear();
            m_chainAt.clear();
        } else {
            m_tool = Tool::Select;
        }
    }
    const Snap here = snapAt(io.MousePos, -1);
    const ImU32 ghost = IM_COL32(255, 255, 255, 140);
    // An inferred horizontal or vertical for a line from `from` to `to`.
    const auto level = [&](DV2 from, DV2& to) {
        const DV2 d = to - from;
        if (glm::length(d) * v.scale < 8.0) return 0;
        const double ang = std::abs(std::atan2(d.y, d.x)) * 180.0 / kPi;
        if (ang < 3.0 || ang > 177.0) { to.y = from.y; return 1; }
        if (std::abs(ang - 90.0) < 3.0) { to.x = from.x; return 2; }
        return 0;
    };
    switch (m_tool) {
    case Tool::Line: {
        if (!m_chain.empty()) {
            DV2 to = here.point >= 0 ? here.at : mouse;
            const int lv = here.point >= 0 ? 0 : level(m_chainAt.back(), to);
            dl->AddLine(v.screen(m_chainAt.back()), v.screen(to), ghost, 1.5f);
            if (lv) {
                const float gs = std::round(ImGui::GetFontSize() * 0.5f);
                cadicon::draw(dl, lv == 1 ? cadicon::Icon::Horizontal : cadicon::Icon::Vertical,
                              ImVec2(v.screen(to).x + 8.0f + gs, v.screen(to).y - 10.0f - gs), gs * 0.7f, ghost);
            }
            const double len = glm::length(to - m_chainAt.back());
            char b[32];
            std::snprintf(b, sizeof b, "%s", formatNumber(std::round(len * 100.0) / 100.0).c_str());
            dl->AddText(ImVec2(v.screen(to).x + 8, v.screen(to).y + 4), ghost, b);
        }
        if (clicked) {
            if (m_chain.empty()) {
                const int id = newPoint(here);
                m_chain = {id};
                m_chainAt = {P(id)};
            } else {
                Snap s = here;
                int lv = 0;
                if (s.point < 0) {
                    lv = level(m_chainAt.back(), s.at);
                    if (lv) s.curve = -1;
                }
                const int id = newPoint(s);
                if (id != m_chain.back()) {
                    const int line = sk.addLine(m_chain.back(), id, m_construction);
                    if (lv == 1) addCon(ConType::Horizontal, line);
                    if (lv == 2) addCon(ConType::Vertical, line);
                    edited = true;
                }
                if (id == m_chain.front() || (s.point >= 0 && m_chain.size() > 1)) {
                    m_chain.clear();   // closed (or ended on something there)
                    m_chainAt.clear();
                } else {
                    m_chain.push_back(id);
                    m_chainAt.push_back(P(id));
                }
            }
        }
        break;
    }
    case Tool::Rect:
    case Tool::CenterRect: {
        if (!m_chain.empty()) {
            const DV2 a = m_chainAt[0], b = here.point >= 0 ? here.at : mouse;
            const DV2 lo = m_tool == Tool::Rect ? glm::min(a, b) : a - glm::abs(b - a);
            const DV2 hi = m_tool == Tool::Rect ? glm::max(a, b) : a + glm::abs(b - a);
            dl->AddRect(v.screen({lo.x, hi.y}), v.screen({hi.x, lo.y}), ghost, 0.0f, 0, 1.5f);
        }
        if (clicked) {
            if (m_chain.empty()) {
                const int id = m_tool == Tool::CenterRect || here.point >= 0 ? newPoint(here) : -1;
                m_chain = {id};
                m_chainAt = {here.at};
            } else {
                const DV2 a = m_chainAt[0], b = here.at;
                if (std::abs(b.x - a.x) * v.scale > 4.0 && std::abs(b.y - a.y) * v.scale > 4.0) {
                    DV2 c[4];
                    int ids[4] = {-1, -1, -1, -1};
                    if (m_tool == Tool::Rect) {
                        c[0] = a; c[1] = {b.x, a.y}; c[2] = b; c[3] = {a.x, b.y};
                        ids[0] = m_chain[0];
                        if (here.point >= 0) ids[2] = here.point;
                    } else {
                        const DV2 d = glm::abs(b - a);
                        c[0] = a - d; c[1] = {a.x + d.x, a.y - d.y}; c[2] = a + d; c[3] = {a.x - d.x, a.y + d.y};
                    }
                    for (int k = 0; k < 4; ++k)
                        if (ids[k] < 0) ids[k] = sk.addPoint(c[k]);
                    int l[4];
                    for (int k = 0; k < 4; ++k) l[k] = sk.addLine(ids[k], ids[(k + 1) % 4], m_construction);
                    addCon(ConType::Horizontal, l[0]);
                    addCon(ConType::Horizontal, l[2]);
                    addCon(ConType::Vertical, l[1]);
                    addCon(ConType::Vertical, l[3]);
                    if (m_tool == Tool::CenterRect) {
                        const int diag = sk.addLine(ids[0], ids[2], true);
                        addCon(ConType::Midpoint, m_chain[0], diag);
                    }
                    edited = true;
                }
                m_chain.clear();
                m_chainAt.clear();
            }
        }
        break;
    }
    case Tool::Circle: {
        if (!m_chain.empty()) dl->AddCircle(v.screen(m_chainAt[0]), static_cast<float>(glm::length(mouse - m_chainAt[0]) * v.scale), ghost, 64, 1.5f);
        if (clicked) {
            if (m_chain.empty()) {
                const int id = newPoint(here);
                m_chain = {id};
                m_chainAt = {P(id)};
            } else {
                const double r = glm::length(mouse - m_chainAt[0]);
                if (r * v.scale > 3.0) {
                    sk.addCircle(m_chain[0], r, m_construction);
                    edited = true;
                }
                m_chain.clear();
                m_chainAt.clear();
            }
        }
        break;
    }
    case Tool::Arc: {
        if (m_chain.size() == 1) dl->AddLine(v.screen(m_chainAt[0]), v.screen(mouse), ghost, 1.0f);
        if (m_chain.size() == 2) {
            const DV2 c = m_chainAt[0], s = m_chainAt[1];
            const double r = glm::length(s - c);
            double a0 = std::atan2(s.y - c.y, s.x - c.x), a1 = std::atan2(mouse.y - c.y, mouse.x - c.x);
            double sw = a1 - a0;
            while (sw <= -kPi) sw += 2 * kPi;
            while (sw > kPi) sw -= 2 * kPi;
            const int n = 32;
            for (int i = 0; i < n; ++i)
                dl->AddLine(v.screen(c + r * DV2(std::cos(a0 + sw * i / n), std::sin(a0 + sw * i / n))),
                            v.screen(c + r * DV2(std::cos(a0 + sw * (i + 1) / n), std::sin(a0 + sw * (i + 1) / n))), ghost, 1.5f);
        }
        if (clicked) {
            if (m_chain.size() < 2) {
                const int id = newPoint(here);
                m_chain.push_back(id);
                m_chainAt.push_back(P(id));
            } else {
                const DV2 c = m_chainAt[0], s = m_chainAt[1];
                const double r = glm::length(s - c);
                DV2 e = here.at;
                const bool onEnd = here.point >= 0;
                if (!onEnd) e = c + glm::normalize(mouse - c) * r;
                const int eid = onEnd ? here.point : sk.addPoint(e);
                // Counter-clockwise the short way round from where it was started.
                const bool ccw = cross2(s - c, e - c) >= 0.0;
                if (ccw) sk.addArc(m_chain[0], m_chain[1], eid, m_construction);
                else sk.addArc(m_chain[0], eid, m_chain[1], m_construction);
                edited = true;
                m_chain.clear();
                m_chainAt.clear();
            }
        }
        break;
    }
    case Tool::Point:
        if (clicked) {
            if (here.point < 0) {
                newPoint(here);
                edited = true;
            }
        }
        break;
    case Tool::Fillet: {
        // A corner of two solid lines under the mouse.
        int corner = -1, la = -1, lb = -1;
        if (here.point >= 0) {
            std::vector<int> ls;
            for (int cid : sk.curvesAt(here.point)) {
                const SkCurve* c = sk.curve(cid);
                if (isLine(c) && !c->construction) ls.push_back(cid);
            }
            if (ls.size() == 2) {
                corner = here.point;
                la = ls[0];
                lb = ls[1];
                const ImVec2 q = v.screen(P(corner));
                dl->AddCircle(q, 10.0f, IM_COL32(255, 220, 60, 255), 24, 2.0f);
            }
        }
        if (clicked && corner >= 0) {
            double r = 2.0;
            std::string err;
            if (!m_build.scope.evalAs(m_filletR, kLength, r, err) || !(r > 0.0)) {
                m_message = "Fillet radius: " + (err.empty() ? std::string("must be above zero") : err);
                break;
            }
            const SkCurve* A = sk.curve(la);
            const SkCurve* B = sk.curve(lb);
            const int oa = A->p0 == corner ? A->p1 : A->p0, ob = B->p0 == corner ? B->p1 : B->p0;
            const DV2 p = P(corner), u1 = glm::normalize(P(oa) - p), u2 = glm::normalize(P(ob) - p);
            const double th = std::acos(std::clamp(glm::dot(u1, u2), -1.0, 1.0));
            if (th < 1e-3 || th > kPi - 1e-3) { m_message = "The lines meet straight: nothing to round."; break; }
            const double d = r / std::tan(0.5 * th);
            if (d >= glm::length(P(oa) - p) || d >= glm::length(P(ob) - p)) { m_message = "That radius does not fit the lines."; break; }
            const DV2 t1 = p + u1 * d, t2 = p + u2 * d;
            const DV2 cc = p + glm::normalize(u1 + u2) * (r / std::sin(0.5 * th));
            // The lines to the corner stay, as construction: what is measured to
            // the corner still is.
            sk.curve(la)->construction = true;
            sk.curve(lb)->construction = true;
            const int i1 = sk.addPoint(t1), i2 = sk.addPoint(t2), ic = sk.addPoint(cc);
            const int n1 = sk.addLine(oa, i1), n2 = sk.addLine(ob, i2);
            const int arc = cross2(t1 - cc, t2 - cc) > 0.0 ? sk.addArc(ic, i1, i2) : sk.addArc(ic, i2, i1);
            for (const auto& [pt, ln] : {std::pair{i1, la}, std::pair{i2, lb}}) {
                SkConstraint k;
                k.id = sk.nextId++;
                k.type = ConType::PointOnCurve;
                k.a = pt;
                k.b = ln;
                sk.cons.push_back(k);
            }
            for (int ln : {n1, n2}) {
                SkConstraint k;
                k.id = sk.nextId++;
                k.type = ConType::Tangent;
                k.a = arc;
                k.b = ln;
                senseFor(sk, k);
                sk.cons.push_back(k);
            }
            SkConstraint rd;
            rd.id = sk.nextId++;
            rd.type = ConType::Radius;
            rd.a = arc;
            rd.expr = m_filletR;
            rd.value = r;
            rd.at = cc + (cc - p) * 0.5;
            sk.cons.push_back(rd);
            edited = true;
        }
        break;
    }
    case Tool::Dimension: {
        // Pick what is measured: up to two things, then where the label goes.
        int pick = -1;
        if (here.point >= 0) pick = here.point;
        else if (here.curve >= 0) pick = here.curve;
        if (pick >= 0) {
            if (const SkPoint* p = sk.point(pick)) dl->AddCircle(v.screen(p->p), 8.0f, IM_COL32(120, 210, 255, 255), 16, 2.0f);
            else {
                const Seg2 s = segOf(sk, *sk.curve(pick));
                const std::vector<DV2> pts = tessellate(s, 0.5 / v.scale);
                for (std::size_t i = 0; i + 1 < pts.size(); ++i)
                    dl->AddLine(v.screen(pts[i]), v.screen(pts[i + 1]), IM_COL32(120, 210, 255, 160), 5.0f);
            }
        }
        if (clicked) {
            const auto make = [&](ConType t, int a, int b) {
                SkConstraint k;
                k.id = sk.nextId++;
                k.type = t;
                k.a = a;
                k.b = b;
                senseFor(sk, k);
                k.value = sk.measure(k);
                k.expr = formatNumber(std::round(k.value * 1000.0) / 1000.0);
                k.at = mouse + DV2(0.0, 6.0 * pxToMm);
                std::string why;
                if (!tryAdd(sk, k, why)) {
                    // Already held: it can still show the number, driven.
                    k.reference = true;
                    sk.cons.push_back(k);
                    m_message = "Already determined: added as a driven (measuring) dimension.";
                    m_messageTime = 0.0f;
                }
                m_editDim = k.id;
                std::snprintf(m_dimText, sizeof m_dimText, "%s", k.expr.c_str());
                m_dimFocus = true;
                m_dimFrames = 0;
                edited = true;
            };
            const ConType mode = m_dimMode == 1 ? ConType::HDistance : m_dimMode == 2 ? ConType::VDistance : ConType::Distance;
            if (m_chain.empty()) {
                if (pick < 0) break;
                const SkCurve* c = sk.curve(pick);
                if (isRound(c)) {
                    make(c->type == CurveType::Circle ? ConType::Diameter : ConType::Radius, pick, -1);
                } else {
                    m_chain = {pick};
                    m_chainAt = {mouse};
                }
            } else {
                const int first = m_chain[0];
                const bool firstPoint = sk.point(first) != nullptr;
                if (pick < 0 || pick == first) {
                    // Nothing more: a line's length.
                    if (!firstPoint) make(mode, first, -1);
                } else if (firstPoint && sk.point(pick)) {
                    make(mode, first, pick);
                } else if (firstPoint && isLine(sk.curve(pick))) {
                    make(ConType::Distance, first, pick);
                } else if (!firstPoint && sk.point(pick)) {
                    make(ConType::Distance, pick, first);
                } else if (isLine(sk.curve(first)) && isLine(sk.curve(pick))) {
                    const SkCurve* a = sk.curve(first);
                    const SkCurve* b = sk.curve(pick);
                    const DV2 da = glm::normalize(P(a->p1) - P(a->p0)), db = glm::normalize(P(b->p1) - P(b->p0));
                    if (std::abs(cross2(da, db)) < 1e-6) make(ConType::Distance, first, pick);
                    else make(ConType::Angle, first, pick);
                }
                m_chain.clear();
                m_chainAt.clear();
            }
        }
        break;
    }
    case Tool::Select: {
        if (clicked) {
            int hit = hoverLabel >= 0 ? hoverLabel : m_skHover;
            if (hit == kOrigin) hit = -1;
            if (!io.KeyShift) m_skSel.clear();
            if (hit >= 0) {
                const auto it = std::find(m_skSel.begin(), m_skSel.end(), hit);
                if (it == m_skSel.end()) m_skSel.push_back(hit);
                else m_skSel.erase(it);
                if (sk.point(hit) && !sk.point(hit)->fixed) m_dragPoint = hit;
                m_dragMoved = false;
            }
        }
        if (hoverLabel >= 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const SkConstraint* c = sk.con(hoverLabel);
            if (c && isDimension(c->type)) {
                m_editDim = c->id;
                std::snprintf(m_dimText, sizeof m_dimText, "%s", c->expr.empty() ? formatNumber(c->value).c_str() : c->expr.c_str());
                m_dimFocus = true;
                m_dimFrames = 0;
            }
        }
        if (m_dragPoint >= 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
                solve(sk, m_dragPoint, mouse);
                m_dragMoved = true;
            }
        } else if (m_dragPoint >= 0) {
            if (m_dragMoved) edited = true;
            m_dragPoint = -1;
        }
        // A dimension's label moved by dragging it.
        if (hoverLabel >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f) && m_dragPoint < 0) {
            if (SkConstraint* c = sk.con(hoverLabel); c && isDimension(c->type)) c->at += DV2(io.MouseDelta.x, -io.MouseDelta.y) / v.scale;
        }
        break;
    }
    }

    // Keys while the mouse is over the sketch.
    if (hovered && !ImGui::IsAnyItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) {
            if (!m_skSel.empty()) {
                sk.erase(m_skSel);
                m_skSel.clear();
                edited = true;
            }
        }
        struct K { ImGuiKey key; Tool tool; };
        for (const K& k : {K{ImGuiKey_L, Tool::Line}, K{ImGuiKey_R, Tool::Rect}, K{ImGuiKey_C, Tool::Circle},
                           K{ImGuiKey_A, Tool::Arc}, K{ImGuiKey_P, Tool::Point}, K{ImGuiKey_D, Tool::Dimension},
                           K{ImGuiKey_F, Tool::Fillet}, K{ImGuiKey_S, Tool::Select}})
            if (ImGui::IsKeyPressed(k.key, false)) {
                m_tool = k.tool;
                m_chain.clear();
                m_chainAt.clear();
            }
        if (ImGui::IsKeyPressed(ImGuiKey_X, false)) m_construction = !m_construction;
    }

    // Typing a dimension's value: over its label.
    if (m_editDim >= 0) {
        SkConstraint* c = sk.con(m_editDim);
        if (!c) {
            m_editDim = -1;
        } else {
            const ImVec2 L = v.screen(c->at);
            ImGui::SetCursorScreenPos(ImVec2(L.x - 80.0f, L.y - ImGui::GetFrameHeight() * 0.5f));
            ImGui::SetNextItemWidth(160.0f);
            if (m_dimFocus) {
                ImGui::SetKeyboardFocusHere();
                m_dimFocus = false;
            }
            const bool enter = ImGui::InputText("##dimval", m_dimText, sizeof m_dimText,
                                                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            // Closed by clicking elsewhere -- once it has had its frames to take the focus.
            const bool gone = ++m_dimFrames > 3 && !ImGui::IsItemActive() && !enter && !ImGui::IsItemFocused();
            if (enter) {
                std::string text = m_dimText;
                // "Name = 40": the parameter made (or set) on the spot, the dimension reading it.
                const std::size_t eq = text.find('=');
                if (eq != std::string::npos && (eq + 1 >= text.size() || text[eq + 1] != '=') &&
                    (eq == 0 || (text[eq - 1] != '<' && text[eq - 1] != '>' && text[eq - 1] != '!'))) {
                    std::string name = text.substr(0, eq), rhs = text.substr(eq + 1);
                    const auto trim = [](std::string s) {
                        while (!s.empty() && s.front() == ' ') s.erase(s.begin());
                        while (!s.empty() && s.back() == ' ') s.pop_back();
                        return s;
                    };
                    name = trim(name);
                    rhs = trim(rhs);
                    if (validName(name) && !rhs.empty()) {
                        bool found = false;
                        for (Param& p : m_design.params)
                            if (p.name == name) { p.expr = rhs; found = true; }
                        if (!found) m_design.params.push_back({name, rhs, {}, {}, {}});
                        text = name;
                    }
                }
                c->expr = text;
                c->reference = false;
                m_editDim = -1;
                edited = true;
            } else if (gone || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                m_editDim = -1;
            }
        }
    }

    // The tool, and what it wants.
    {
        static const char* const hints[] = {
            "Select: click to pick (shift adds), drag a point, double-click a dimension to type it. Del removes.",
            "Line: click point after point; on an existing point it joins. Right-click or Esc ends.",
            "Rectangle: two opposite corners.",
            "Centre rectangle: the centre, then a corner.",
            "Circle: the centre, then a point on it.",
            "Arc: the centre, the start, the end (the short way round).",
            "Point: a lone point -- where a Hole feature drills.",
            "Fillet: click a corner of two lines.",
            "Dimension: a line, a circle, or two things -- then type the value (\"Width = 40\" makes a parameter).",
        };
        const char* h = hints[static_cast<int>(m_tool)];
        // Wrapped when the view is narrow, the band as tall as it needs.
        const float wrap = size.x - 16.0f;
        const float th = ImGui::CalcTextSize(h, nullptr, false, wrap).y;
        dl->AddRectFilled(ImVec2(v.o.x, v.o.y), ImVec2(v.o.x + size.x, v.o.y + th + 8.0f), IM_COL32(20, 24, 30, 200));
        dl->AddText(nullptr, 0.0f, ImVec2(v.o.x + 8.0f, v.o.y + 4.0f), IM_COL32(210, 215, 225, 255), h, nullptr, wrap);
        const char* dof = rep.dof == 0 ? "fully constrained" : nullptr;
        char b[64];
        if (!dof) {
            std::snprintf(b, sizeof b, "%d degrees of freedom", rep.dof);
            dof = b;
        }
        dl->AddText(ImVec2(v.o.x + 8.0f, v.o.y + size.y - 20.0f),
                    !rep.ok ? IM_COL32(255, 110, 100, 255) : rep.dof == 0 ? IM_COL32(140, 230, 140, 255) : IM_COL32(120, 180, 255, 255),
                    !rep.ok ? "constraints contradict each other" : dof);
    }
    dl->PopClipRect();

    if (edited) {
        solve(sk);
        changed();
    }
}

// --- Its side panel ---------------------------------------------------------------------------

namespace {

// Whether `w` more fits after the last item, `gap` from it.
bool fits(float w, float gap) {
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    return ImGui::GetItemRectMax().x + gap + w < right;
}
// The next button on this row if it fits, else on the next.
void flow(float w) {
    if (fits(w, ImGui::GetStyle().ItemSpacing.x)) ImGui::SameLine();
}

} // namespace

void CadTool::sketchProps() {
    using cadicon::Icon;
    Feature* f = editing();
    if (!f) return;
    Sketch& sk = f->sketch;
    const float s = std::round(ImGui::GetFrameHeight() * 1.25f);
    const float ss = ImGui::GetFrameHeight();
    const float gap = std::round(ImGui::GetFontSize() * 0.7f);
    if (cadicon::button("##finish", Icon::Finish, "Finish the sketch: back to the part", true, true, s)) {
        m_editSketch = -1;
        m_skSel.clear();
        m_chain.clear();
        return;
    }
    ImGui::SameLine();
    ImGui::BeginGroup();
    ui::title("%s", f->name.c_str());
    ui::hint("on %s", f->plane.base == 3 ? faceName(m_design, f->plane.face).c_str()
                       : f->plane.base == 0 ? "XY" : f->plane.base == 1 ? "XZ" : "YZ");
    ImGui::EndGroup();
    if (!f->error.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", f->error.c_str());
    else if (!f->info.empty()) ui::hint("%s", f->info.c_str());

    ui::sectionText("Draw");
    struct T {
        Tool t;
        Icon icon;
        const char* tip;
    };
    static const T tools[] = {
        {Tool::Select, Icon::Select, "Select (S) -- click to pick (shift adds), drag a point, double-click a dimension"},
        {Tool::Line, Icon::Line, "Line (L) -- point after point; on an existing point it joins"},
        {Tool::Rect, Icon::Rect, "Rectangle (R) -- two opposite corners"},
        {Tool::CenterRect, Icon::CenterRect, "Centre rectangle -- the centre, then a corner"},
        {Tool::Circle, Icon::Circle, "Circle (C) -- the centre, then a point on it"},
        {Tool::Arc, Icon::Arc, "Arc (A) -- the centre, the start, the end"},
        {Tool::Point, Icon::Point, "Point (P) -- a lone point: where a Hole feature drills"},
        {Tool::Fillet, Icon::SketchFillet, "Fillet (F) -- click a corner of two lines"},
        {Tool::Dimension, Icon::Dimension, "Dimension (D) -- a line, a circle or two things, then type the value "
                                           "(\"Width = 40\" makes a parameter)"},
    };
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
    for (int i = 0; i < 9; ++i) {
        if (i) flow(s);
        ImGui::PushID(i);
        if (cadicon::button("##tool", tools[i].icon, tools[i].tip, true, m_tool == tools[i].t, s)) {
            m_tool = tools[i].t;
            m_chain.clear();
            m_chainAt.clear();
        }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    if (fits(3.0f * s + 4.0f, gap)) ImGui::SameLine(0.0f, gap);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
    cadicon::toggle("##constr", Icon::Construction, "Construction (X): new curves are construction -- they guide, "
                    "they make no region", m_construction, s);
    ImGui::SameLine();
    cadicon::toggle("##section", Icon::Section, "The part's section underneath: where the plane cuts what is "
                    "already built", m_showSection, s);
    ImGui::SameLine();
    if (cadicon::button("##fit", Icon::Fit, "Fit the sketch into the view", true, false, s)) m_skFit = true;
    ImGui::PopStyleVar();
    if (m_tool == Tool::Fillet) exprField("fillet radius", m_filletR, kLength, 0.5f, "The radius the next fillet gets.");
    if (m_tool == Tool::Dimension)
        cadicon::choice("dimmode", m_dimMode,
                        {{Icon::DimAligned, "Aligned -- along what it measures"},
                         {Icon::DimHorizontal, "Horizontal -- only the X distance"},
                         {Icon::DimVertical, "Vertical -- only the Y distance"}},
                        ss);

    // --- Constraints from the selection ----------------------------------------------------
    ui::sectionText("Constrain");
    std::vector<int> pts, lines, rounds, cons;
    for (int id : m_skSel) {
        if (sk.point(id)) pts.push_back(id);
        else if (const SkCurve* c = sk.curve(id)) (c->type == CurveType::Line ? lines : rounds).push_back(id);
        else if (sk.con(id)) cons.push_back(id);
    }
    if (m_skSel.empty()) ui::hint("Select points and curves in the sketch (shift adds).");
    else ui::hint("%zu point(s), %zu line(s), %zu circle(s)/arc(s), %zu constraint(s)", pts.size(), lines.size(), rounds.size(), cons.size());
    bool edited = false;
    const std::size_t np = pts.size(), nl = lines.size(), nr = rounds.size();
    const std::size_t total = np + nl + nr;
    struct C {
        Icon icon;
        const char* tip;
        bool ok;
        ConType t;
        int a, b, c;
    };
    const C list[] = {
        {Icon::Horizontal, "Horizontal -- a line, or two points", (nl == 1 && total == 1) || (np == 2 && total == 2),
         ConType::Horizontal, nl ? lines[0] : np ? pts[0] : -1, np == 2 ? pts[1] : -1, -1},
        {Icon::Vertical, "Vertical -- a line, or two points", (nl == 1 && total == 1) || (np == 2 && total == 2),
         ConType::Vertical, nl ? lines[0] : np ? pts[0] : -1, np == 2 ? pts[1] : -1, -1},
        {Icon::Coincident, "Coincident -- two points made one", np == 2 && total == 2, ConType::Coincident,
         np ? pts[0] : -1, np > 1 ? pts[1] : -1, -1},
        {Icon::Parallel, "Parallel -- two lines", nl == 2 && total == 2, ConType::Parallel, nl ? lines[0] : -1,
         nl > 1 ? lines[1] : -1, -1},
        {Icon::Perpendicular, "Perpendicular -- two lines", nl == 2 && total == 2, ConType::Perpendicular,
         nl ? lines[0] : -1, nl > 1 ? lines[1] : -1, -1},
        {Icon::Equal, "Equal -- two lines (length) or two circles (radius)", (nl == 2 || nr == 2) && total == 2,
         ConType::Equal, nl == 2 ? lines[0] : nr == 2 ? rounds[0] : -1, nl == 2 ? lines[1] : nr == 2 ? rounds[1] : -1, -1},
        {Icon::Tangent, "Tangent -- a circle and a line, or two circles", ((nl == 1 && nr == 1) || nr == 2) && total == 2,
         ConType::Tangent, nr ? rounds[0] : -1, nl ? lines[0] : nr > 1 ? rounds[1] : -1, -1},
        {Icon::Concentric, "Concentric -- two circles", nr == 2 && total == 2, ConType::Concentric, nr ? rounds[0] : -1,
         nr > 1 ? rounds[1] : -1, -1},
        {Icon::OnCurve, "On the curve -- a point and a curve", np == 1 && (nl + nr) == 1, ConType::PointOnCurve,
         np ? pts[0] : -1, nl ? lines[0] : nr ? rounds[0] : -1, -1},
        {Icon::Midpoint, "Midpoint -- a point and a line", np == 1 && nl == 1 && total == 2, ConType::Midpoint,
         np ? pts[0] : -1, nl ? lines[0] : -1, -1},
        {Icon::Symmetry, "Symmetric -- two points and the line between them", np == 2 && nl == 1 && total == 3,
         ConType::Symmetric, np ? pts[0] : -1, np > 1 ? pts[1] : -1, nl ? lines[0] : -1},
        {Icon::Fix, "Fix -- a point held where it is", np == 1 && total == 1, ConType::Fix, np ? pts[0] : -1, -1, -1},
    };
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
    for (int i = 0; i < static_cast<int>(sizeof list / sizeof list[0]); ++i) {
        const C& c = list[i];
        if (i) flow(ss);
        ImGui::PushID(i);
        if (cadicon::button("##con", c.icon, c.tip, c.ok, false, ss)) {
            SkConstraint k;
            k.id = sk.nextId++;
            k.type = c.t;
            k.a = c.a;
            k.b = c.b;
            k.c = c.c;
            if (c.t == ConType::Fix) k.at = sk.point(c.a)->p;
            senseFor(sk, k);
            std::string why;
            if (tryAdd(sk, k, why)) edited = true;
            else {
                m_message = std::string(conName(c.t)) + ": " + why;
                m_messageTime = 0.0f;
            }
        }
        ImGui::PopID();
    }
    if (fits(3.0f * ss + 4.0f, gap)) ImGui::SameLine(0.0f, gap);
    if (cadicon::button("##constr2", Icon::Construction, "Construction on/off for the selected curves", nl + nr > 0, false, ss)) {
        for (int id : lines) sk.curve(id)->construction = !sk.curve(id)->construction;
        for (int id : rounds) sk.curve(id)->construction = !sk.curve(id)->construction;
        edited = true;
    }
    ImGui::SameLine();
    if (cadicon::button("##del", Icon::Remove, "Delete the selection (Del)", !m_skSel.empty(), false, ss)) {
        sk.erase(m_skSel);
        m_skSel.clear();
        edited = true;
    }
    ImGui::SameLine();
    if (cadicon::button("##desel", Icon::Deselect, "Select nothing", !m_skSel.empty(), false, ss)) m_skSel.clear();
    ImGui::PopStyleVar();

    // --- Dimensions: every one a field ------------------------------------------------------
    if (ui::header("Dimensions", ImGuiTreeNodeFlags_DefaultOpen)) {
        int drop = -1;
        for (SkConstraint& c : sk.cons) {
            if (!isDimension(c.type)) continue;
            ImGui::PushID(c.id);
            const bool sel = std::find(m_skSel.begin(), m_skSel.end(), c.id) != m_skSel.end();
            const char* what = c.type == ConType::Distance ? (sk.curve(c.a) && !sk.curve(c.b) && !sk.point(c.b) ? "length" : "distance")
                             : c.type == ConType::HDistance ? "horizontal" : c.type == ConType::VDistance ? "vertical"
                             : c.type == ConType::Radius ? "radius" : c.type == ConType::Diameter ? "diameter" : "angle (deg)";
            char label[64];
            std::snprintf(label, sizeof label, "%s%s", what, sel ? " *" : "");
            bool flipRef = false;
            const auto buttons = [&] {
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, ImGui::GetStyle().ItemSpacing.y));
                if (cadicon::button("##ref", c.reference ? Icon::Driven : Icon::Driving,
                                    c.reference ? "Driven: it only shows the size. Click to make it set it"
                                                : "Driving: it sets the size. Click to make it only show it",
                                    true, false, ss))
                    flipRef = true;
                ImGui::SameLine();
                if (cadicon::button("##x", Icon::Remove, "Remove the dimension", true, false, ss)) drop = c.id;
                ImGui::PopStyleVar();
            };
            if (exprField(label, c.expr, c.type == ConType::Angle ? kAngle : kLength, 1.0f, nullptr, buttons, 2.0f * ss + 2.0f)) {
                c.reference = false;
                edited = true;
            }
            if (flipRef) {
                c.reference = !c.reference;
                if (!c.reference) c.expr = formatNumber(c.value);
                edited = true;
            }
            ImGui::PopID();
        }
        if (drop >= 0) {
            sk.erase({drop});
            edited = true;
        }
    }
    if (ui::header("Constraints")) {
        int drop = -1;
        for (const SkConstraint& c : sk.cons) {
            if (isDimension(c.type)) continue;
            ImGui::PushID(c.id);
            if (cadicon::button("##x", Icon::Remove, "Remove the constraint", true, false, ss)) drop = c.id;
            ImGui::SameLine(0.0f, 4.0f);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(ss, ss));
            cadicon::draw(ImGui::GetWindowDrawList(), glyph(c.type), ImVec2(p.x + 0.5f * ss, p.y + 0.5f * ss), ss * 0.3f,
                          ImGui::GetColorU32(ImGuiCol_Text));
            ImGui::SameLine(0.0f, 4.0f);
            const bool sel = std::find(m_skSel.begin(), m_skSel.end(), c.id) != m_skSel.end();
            ImGui::AlignTextToFramePadding();
            if (ImGui::Selectable((std::string(conName(c.type)) + "  (" + std::to_string(c.a) +
                                   (c.b >= 0 ? ", " + std::to_string(c.b) : std::string()) +
                                   (c.c >= 0 ? ", " + std::to_string(c.c) : std::string()) + ")").c_str(), sel))
                m_skSel = {c.id};
            ImGui::PopID();
        }
        if (drop >= 0) {
            sk.erase({drop});
            edited = true;
        }
    }
    if (ui::header("Parameters")) parameters();
    if (edited) {
        solve(sk);
        changed();
    }
}

} // namespace cadui
