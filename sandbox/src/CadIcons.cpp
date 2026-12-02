#include "CadIcons.hpp"

#include <algorithm>
#include <cmath>

#include "Pictogram.hpp"

namespace cadicon {

namespace {

constexpr float kPi = 3.14159265f;

ImU32 fade(ImU32 col, float k) {
    const unsigned a = (col >> IM_COL32_A_SHIFT) & 0xFFu;
    return (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(static_cast<float>(a) * k) << IM_COL32_A_SHIFT);
}

// Everything below draws in a -1..1 square round the centre, y down.
struct Pen {
    ImDrawList* dl;
    ImVec2 c;
    float r, t;
    ImU32 col;

    ImVec2 P(float x, float y) const { return ImVec2(c.x + x * r, c.y + y * r); }
    void line(float x0, float y0, float x1, float y1, float k = 1.0f, ImU32 cc = 0) const {
        dl->AddLine(P(x0, y0), P(x1, y1), cc ? cc : col, t * k);
    }
    void rect(float x0, float y0, float x1, float y1, float k = 1.0f, ImU32 cc = 0) const {
        dl->AddRect(P(x0, y0), P(x1, y1), cc ? cc : col, r * 0.06f, 0, t * k);
    }
    void fill(float x0, float y0, float x1, float y1, ImU32 cc = 0) const {
        dl->AddRectFilled(P(x0, y0), P(x1, y1), cc ? cc : col, r * 0.06f);
    }
    void ring(float x, float y, float rad, float k = 1.0f, ImU32 cc = 0) const {
        dl->AddCircle(P(x, y), rad * r, cc ? cc : col, 0, t * k);
    }
    void dot(float x, float y, float rad, ImU32 cc = 0) const { dl->AddCircleFilled(P(x, y), rad * r, cc ? cc : col); }
    void tri(float x0, float y0, float x1, float y1, float x2, float y2, ImU32 cc = 0) const {
        dl->AddTriangleFilled(P(x0, y0), P(x1, y1), P(x2, y2), cc ? cc : col);
    }
    // A polygon through points given in the square; `fillCol` fills it (any shape).
    void poly(std::initializer_list<ImVec2> pts, bool closed, float k = 1.0f, ImU32 fillCol = 0, ImU32 cc = 0) const {
        ImVec2 q[16];
        int n = 0;
        for (const ImVec2& p : pts)
            if (n < 16) q[n++] = P(p.x, p.y);
        if (fillCol) dl->AddConcavePolyFilled(q, n, fillCol);
        dl->AddPolyline(q, n, cc ? cc : col, closed ? ImDrawFlags_Closed : ImDrawFlags_None, t * k);
    }
    // Part of an ellipse, angles in radians (screen: +y down, so 0..pi is the lower half).
    void arc(float x, float y, float rx, float ry, float a0, float a1, float k = 1.0f, ImU32 cc = 0) const {
        const int n = std::max(6, static_cast<int>(std::abs(a1 - a0) * 8.0f));
        for (int i = 0; i <= n; ++i) {
            const float a = a0 + (a1 - a0) * static_cast<float>(i) / static_cast<float>(n);
            dl->PathLineTo(P(x + rx * std::cos(a), y + ry * std::sin(a)));
        }
        dl->PathStroke(cc ? cc : col, ImDrawFlags_None, t * k);
    }
    void head(float x, float y, float dx, float dy, float s = 0.38f, ImU32 cc = 0) const {
        const float l = std::max(1e-4f, std::sqrt(dx * dx + dy * dy));
        dx /= l;
        dy /= l;
        tri(x, y, x - dx * s - dy * s * 0.62f, y - dy * s + dx * s * 0.62f, x - dx * s + dy * s * 0.62f,
            y - dy * s - dx * s * 0.62f, cc);
    }
    void arrow(float x0, float y0, float x1, float y1, float s = 0.38f, float k = 1.0f, ImU32 cc = 0) const {
        const float dx = x1 - x0, dy = y1 - y0, l = std::max(1e-4f, std::sqrt(dx * dx + dy * dy));
        line(x0, y0, x1 - dx / l * s * 0.7f, y1 - dy / l * s * 0.7f, k, cc);
        head(x1, y1, dx, dy, s, cc);
    }
    void dashed(float x0, float y0, float x1, float y1, int dashes = 4, float k = 1.0f, ImU32 cc = 0) const {
        for (int i = 0; i < dashes; ++i) {
            const float u0 = static_cast<float>(2 * i) / static_cast<float>(2 * dashes - 1);
            const float u1 = static_cast<float>(2 * i + 1) / static_cast<float>(2 * dashes - 1);
            line(x0 + (x1 - x0) * u0, y0 + (y1 - y0) * u0, x0 + (x1 - x0) * u1, y0 + (y1 - y0) * u1, k, cc);
        }
    }
    void plus(float x, float y, float s, float k = 1.0f) const {
        line(x - s, y, x + s, y, k);
        line(x, y - s, x, y + s, k);
    }
    // A pencil lying from its end (x0, y0) to its tip (x1, y1).
    void pencil(float x0, float y0, float x1, float y1, float w = 0.2f) const {
        const float dx = x1 - x0, dy = y1 - y0, l = std::sqrt(dx * dx + dy * dy);
        const float ux = dx / l, uy = dy / l, nx = -uy * w, ny = ux * w;
        const float bx = x1 - ux * 0.35f, by = y1 - uy * 0.35f;   // where the point starts
        poly({ImVec2(x0 + nx, y0 + ny), ImVec2(bx + nx, by + ny), ImVec2(x1, y1), ImVec2(bx - nx, by - ny),
              ImVec2(x0 - nx, y0 - ny)},
             true, 0.9f, fade(col, 0.25f));
        line(bx + nx, by + ny, bx - nx, by - ny, 0.8f);
    }
};

// A box seen from above and to the right, as picto draws every modelling icon
// on (Pictogram.cpp): front face, back face, faint hidden edges. `s` scales it
// about (x, y).
struct Box {
    ImVec2 f[4], b[4];   // top-left, top-right, bottom-right, bottom-left
};
Box box(float x = 0.0f, float y = 0.0f, float s = 1.0f) {
    const auto p = [&](float u, float v) { return ImVec2(x + u * s, y + v * s); };
    Box o;
    o.f[0] = p(-0.82f, -0.32f); o.f[1] = p(0.32f, -0.32f); o.f[2] = p(0.32f, 0.82f); o.f[3] = p(-0.82f, 0.82f);
    o.b[0] = p(-0.32f, -0.82f); o.b[1] = p(0.82f, -0.82f); o.b[2] = p(0.82f, 0.32f); o.b[3] = p(-0.32f, 0.32f);
    return o;
}
void drawBox(const Pen& p, const Box& x, float k = 1.0f, bool hidden = true) {
    auto L = [&](ImVec2 a, ImVec2 b, float kk, ImU32 c = 0) { p.line(a.x, a.y, b.x, b.y, kk, c); };
    for (int i = 0; i < 4; ++i) L(x.f[i], x.f[(i + 1) % 4], k);
    L(x.b[0], x.b[1], k);
    L(x.b[1], x.b[2], k);
    for (int i = 0; i < 3; ++i) L(x.f[i], x.b[i], k);
    if (!hidden) return;
    const ImU32 h = fade(p.col, 0.35f);
    L(x.b[2], x.b[3], k * 0.7f, h);
    L(x.b[3], x.b[0], k * 0.7f, h);
    L(x.f[3], x.b[3], k * 0.7f, h);
}
void fillQuad(const Pen& p, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImU32 col) {
    p.dl->AddQuadFilled(p.P(a.x, a.y), p.P(b.x, b.y), p.P(c.x, c.y), p.P(d.x, d.y), col);
}

void eye(const Pen& p, bool open) {
    p.arc(0.0f, 0.55f, 1.05f, 0.95f, -kPi * 0.82f, -kPi * 0.18f);
    p.arc(0.0f, -0.55f, 1.05f, 0.95f, kPi * 0.18f, kPi * 0.82f);
    p.ring(0.0f, 0.0f, 0.24f);
    if (!open) p.line(-0.8f, 0.8f, 0.8f, -0.8f, 1.1f);
}

// The two squares of the boolean pictures.
void booleans(const Pen& p, int which) {
    const ImU32 soft = fade(p.col, 0.4f);
    switch (which) {
    case 0:   // join: their union
        p.poly({ImVec2(-0.85f, -0.25f), ImVec2(-0.25f, -0.25f), ImVec2(-0.25f, -0.85f), ImVec2(0.85f, -0.85f),
                ImVec2(0.85f, 0.25f), ImVec2(0.25f, 0.25f), ImVec2(0.25f, 0.85f), ImVec2(-0.85f, 0.85f)},
               true, 1.0f, soft);
        break;
    case 1:   // cut: the first less the second
        p.poly({ImVec2(-0.85f, -0.25f), ImVec2(-0.25f, -0.25f), ImVec2(-0.25f, 0.25f), ImVec2(0.25f, 0.25f),
                ImVec2(0.25f, 0.85f), ImVec2(-0.85f, 0.85f)},
               true, 1.0f, soft);
        p.dashed(-0.25f, -0.85f, 0.85f, -0.85f, 3, 0.8f);
        p.dashed(0.85f, -0.85f, 0.85f, 0.25f, 3, 0.8f);
        p.dashed(-0.25f, -0.85f, -0.25f, -0.25f, 2, 0.8f);
        p.dashed(0.25f, 0.25f, 0.85f, 0.25f, 2, 0.8f);
        break;
    default:   // intersect: what they share
        p.rect(-0.85f, -0.25f, 0.25f, 0.85f, 0.7f, fade(p.col, 0.45f));
        p.rect(-0.25f, -0.85f, 0.85f, 0.25f, 0.7f, fade(p.col, 0.45f));
        p.fill(-0.25f, -0.25f, 0.25f, 0.25f);
        break;
    }
}

// A profile corner, rounded (fillet) or cut (chamfer), the sharp one faint.
void corner(const Pen& p, bool round) {
    const ImU32 h = fade(p.col, 0.35f);
    p.dashed(-0.75f, 0.05f, -0.75f, -0.8f, 2, 0.8f, h);
    p.dashed(-0.75f, -0.8f, 0.1f, -0.8f, 2, 0.8f, h);
    p.line(-0.75f, 0.85f, -0.75f, 0.05f, 1.1f);
    p.line(0.1f, -0.8f, 0.9f, -0.8f, 1.1f);
    if (round) p.arc(0.1f, 0.05f, 0.85f, 0.85f, kPi, kPi * 1.5f, 1.1f);
    else p.line(-0.75f, 0.05f, 0.1f, -0.8f, 1.1f);
}

// A dimension between two extension lines, at angle `a` (0 = level).
void dimension(const Pen& p, float a, bool dashedLine) {
    const float ca = std::cos(a), sa = std::sin(a);
    const auto R = [&](float x, float y) { return ImVec2(x * ca - y * sa, x * sa + y * ca); };
    const ImVec2 e0 = R(-0.85f, -0.55f), e1 = R(-0.85f, 0.45f), f0 = R(0.85f, -0.55f), f1 = R(0.85f, 0.45f);
    const ImU32 h = fade(p.col, 0.5f);
    p.line(e0.x, e0.y, e1.x, e1.y, 0.75f, h);
    p.line(f0.x, f0.y, f1.x, f1.y, 0.75f, h);
    const ImVec2 a0 = R(-0.85f, 0.0f), a1 = R(0.85f, 0.0f);
    const ImVec2 i0 = R(-0.45f, 0.0f), i1 = R(0.45f, 0.0f);
    if (dashedLine) p.dashed(i0.x, i0.y, i1.x, i1.y, 2, 0.9f);
    else p.line(i0.x, i0.y, i1.x, i1.y, 0.9f);
    p.head(a0.x, a0.y, a0.x - i0.x, a0.y - i0.y, 0.42f);
    p.head(a1.x, a1.y, a1.x - i1.x, a1.y - i1.y, 0.42f);
}

void magnifier(const Pen& p, int sign) {
    p.ring(-0.18f, -0.18f, 0.6f);
    p.line(0.26f, 0.26f, 0.85f, 0.85f, 1.8f);
    p.line(-0.45f, -0.18f, 0.09f, -0.18f);
    if (sign > 0) p.line(-0.18f, -0.45f, -0.18f, 0.09f);
}

void corners(const Pen& p, float e = 0.9f, float leg = 0.35f) {
    for (float sx : {-1.0f, 1.0f})
        for (float sy : {-1.0f, 1.0f}) {
            p.line(sx * e, sy * e, sx * (e - leg), sy * e);
            p.line(sx * e, sy * e, sx * e, sy * (e - leg));
        }
}

void trash(const Pen& p) {
    p.line(-0.8f, -0.55f, 0.8f, -0.55f);
    p.poly({ImVec2(-0.25f, -0.55f), ImVec2(-0.25f, -0.82f), ImVec2(0.25f, -0.82f), ImVec2(0.25f, -0.55f)}, false, 0.9f);
    p.poly({ImVec2(-0.6f, -0.4f), ImVec2(-0.48f, 0.88f), ImVec2(0.48f, 0.88f), ImVec2(0.6f, -0.4f)}, false);
    p.line(-0.18f, -0.15f, -0.15f, 0.6f, 0.75f);
    p.line(0.18f, -0.15f, 0.15f, 0.6f, 0.75f);
}

void lock(const Pen& p, bool closed) {
    p.fill(-0.6f, -0.05f, 0.6f, 0.85f, fade(p.col, 0.3f));
    p.rect(-0.6f, -0.05f, 0.6f, 0.85f);
    if (closed) p.arc(0.0f, -0.35f, 0.38f, 0.45f, kPi, 2.0f * kPi);
    else p.arc(0.35f, -0.45f, 0.38f, 0.45f, kPi, 2.0f * kPi);
    p.line(-0.38f, -0.35f, -0.38f, -0.05f);
    p.line(closed ? 0.38f : 0.73f, -0.35f, closed ? 0.38f : 0.73f, closed ? -0.05f : -0.45f);
}

void paint(ImDrawList* dl, int which, ImVec2 c, float r, ImU32 col) {
    draw(dl, static_cast<Icon>(which), c, r, col);
}

} // namespace

float small() { return ImGui::GetFrameHeight(); }

void draw(ImDrawList* dl, Icon icon, ImVec2 c, float r, ImU32 col) {
    const Pen p{dl, c, r, std::max(1.5f, r * 0.15f), col};
    const ImU32 soft = fade(col, 0.4f);
    const ImU32 hid = fade(col, 0.35f);
    switch (icon) {
    // --- the part ------------------------------------------------------------------
    case Icon::Design:
        // A profile and the dimension that sizes it.
        p.poly({ImVec2(-0.95f, 0.92f), ImVec2(0.95f, 0.92f), ImVec2(0.95f, 0.35f), ImVec2(-0.15f, 0.35f),
                ImVec2(-0.15f, -0.25f), ImVec2(-0.95f, -0.25f)},
               true, 1.0f, soft);
        p.line(-0.95f, -0.98f, -0.95f, -0.55f, 0.75f);
        p.line(0.95f, -0.98f, 0.95f, -0.55f, 0.75f);
        p.line(-0.65f, -0.78f, 0.65f, -0.78f, 0.75f);
        p.head(-0.95f, -0.78f, -1.0f, 0.0f, 0.32f);
        p.head(0.95f, -0.78f, 1.0f, 0.0f, 0.32f);
        break;
    case Icon::NewPart: {
        drawBox(p, box(-0.15f, 0.18f, 0.78f));
        p.plus(0.62f, -0.62f, 0.3f, 1.1f);
        break;
    }
    case Icon::Example: {
        // The bracket: a plate, a boss on it, a hole in each corner.
        p.poly({ImVec2(-0.95f, 0.35f), ImVec2(0.35f, 0.35f), ImVec2(0.95f, -0.15f), ImVec2(-0.35f, -0.15f)}, true, 1.0f, soft);
        p.line(-0.95f, 0.35f, -0.95f, 0.6f);
        p.line(0.35f, 0.35f, 0.35f, 0.6f);
        p.line(0.95f, -0.15f, 0.95f, 0.1f);
        p.line(-0.95f, 0.6f, 0.35f, 0.6f);
        p.line(0.35f, 0.6f, 0.95f, 0.1f);
        p.line(-0.2f, 0.1f, -0.2f, -0.6f);
        p.line(0.4f, 0.1f, 0.4f, -0.6f);
        p.arc(0.1f, -0.6f, 0.3f, 0.12f, 0.0f, 2.0f * kPi);
        p.arc(0.1f, 0.1f, 0.3f, 0.12f, 0.0f, kPi);
        p.dot(-0.62f, 0.22f, 0.08f);
        p.dot(0.62f, -0.02f, 0.08f);
        break;
    }
    case Icon::Frame:
        corners(p);
        drawBox(p, box(0.0f, 0.0f, 0.45f), 0.8f, false);
        break;

    // --- features ---------------------------------------------------------------------
    case Icon::Sketch:
    case Icon::EditSketch:
        p.rect(-0.85f, -0.25f, 0.4f, 0.85f);
        p.dot(-0.85f, -0.25f, 0.11f);
        p.dot(0.4f, 0.85f, 0.11f);
        p.pencil(0.92f, -0.92f, 0.05f, -0.05f, icon == Icon::Sketch ? 0.18f : 0.2f);
        if (icon == Icon::Sketch) p.plus(-0.55f, -0.7f, 0.22f, 0.9f);
        break;
    case Icon::Extrude: {
        const auto prof = [&](float y, float k, ImU32 cc) {
            p.poly({ImVec2(-0.85f, y), ImVec2(0.25f, y), ImVec2(0.75f, y - 0.4f), ImVec2(-0.35f, y - 0.4f)}, true, k, 0, cc);
        };
        p.poly({ImVec2(-0.85f, 0.85f), ImVec2(0.25f, 0.85f), ImVec2(0.75f, 0.45f), ImVec2(-0.35f, 0.45f)}, true, 0.9f, soft);
        prof(0.15f, 1.0f, 0);
        p.line(-0.85f, 0.85f, -0.85f, 0.15f);
        p.line(0.25f, 0.85f, 0.25f, 0.15f);
        p.line(0.75f, 0.45f, 0.75f, -0.25f);
        p.line(-0.35f, 0.45f, -0.35f, -0.25f, 0.7f, hid);
        p.arrow(-0.05f, -0.05f, -0.05f, -0.95f, 0.4f, 1.1f);
        break;
    }
    case Icon::Revolve:
        p.dashed(-0.35f, -0.95f, -0.35f, 0.95f, 5, 0.8f, hid);
        p.poly({ImVec2(-0.35f, -0.55f), ImVec2(0.25f, -0.55f), ImVec2(0.45f, -0.1f), ImVec2(0.25f, 0.35f), ImVec2(-0.35f, 0.35f)},
               true, 1.0f, soft);
        p.arc(-0.35f, 0.6f, 0.95f, 0.3f, kPi * 1.05f, kPi * 0.02f);
        p.head(0.58f, 0.62f, 0.25f, -0.6f, 0.36f);
        break;
    case Icon::Box:
        drawBox(p, box());
        break;
    case Icon::Cylinder:
        p.arc(0.0f, -0.55f, 0.72f, 0.28f, 0.0f, 2.0f * kPi);
        p.line(-0.72f, -0.55f, -0.72f, 0.6f);
        p.line(0.72f, -0.55f, 0.72f, 0.6f);
        p.arc(0.0f, 0.6f, 0.72f, 0.28f, 0.0f, kPi);
        p.arc(0.0f, 0.6f, 0.72f, 0.28f, kPi, 2.0f * kPi, 0.7f, hid);
        break;
    case Icon::Sphere:
        p.ring(0.0f, 0.0f, 0.86f);
        p.arc(0.0f, 0.0f, 0.86f, 0.3f, 0.0f, kPi);
        p.arc(0.0f, 0.0f, 0.86f, 0.3f, kPi, 2.0f * kPi, 0.7f, hid);
        break;
    case Icon::Torus:
        p.arc(0.0f, 0.05f, 0.95f, 0.55f, 0.0f, 2.0f * kPi);
        p.arc(0.0f, 0.1f, 0.42f, 0.16f, 0.0f, kPi);
        p.arc(0.0f, -0.02f, 0.36f, 0.12f, kPi * 1.1f, kPi * 1.9f);
        break;
    case Icon::Hole:
        p.poly({ImVec2(-0.95f, 0.35f), ImVec2(0.35f, 0.35f), ImVec2(0.95f, -0.15f), ImVec2(-0.35f, -0.15f)}, true, 1.0f, soft);
        p.line(-0.95f, 0.35f, -0.95f, 0.65f);
        p.line(0.35f, 0.35f, 0.35f, 0.65f);
        p.line(0.95f, -0.15f, 0.95f, 0.15f);
        p.line(-0.95f, 0.65f, 0.35f, 0.65f);
        p.line(0.35f, 0.65f, 0.95f, 0.15f);
        p.arc(0.0f, 0.1f, 0.3f, 0.12f, 0.0f, 2.0f * kPi);
        p.arrow(0.0f, -0.95f, 0.0f, 0.02f, 0.34f);
        break;
    case Icon::Shell: {
        const Box b = box();
        drawBox(p, b);
        // The top hollowed: its face shrunk towards its middle, the walls down.
        const ImVec2 m((b.f[0].x + b.b[1].x) * 0.5f, (b.f[0].y + b.b[1].y) * 0.5f);
        const auto in = [&](ImVec2 q) { return ImVec2(m.x + (q.x - m.x) * 0.62f, m.y + (q.y - m.y) * 0.62f); };
        const ImVec2 a = in(b.f[0]), bb = in(b.f[1]), cc = in(b.b[1]), d = in(b.b[0]);
        p.poly({a, bb, cc, d}, true, 0.8f, soft);
        p.line(a.x, a.y, a.x, a.y + 0.45f, 0.7f, hid);
        p.line(bb.x, bb.y, bb.x, bb.y + 0.45f, 0.7f, hid);
        break;
    }
    case Icon::Pattern:
        p.fill(-0.85f, -0.85f, -0.15f, -0.15f, soft);
        p.rect(-0.85f, -0.85f, -0.15f, -0.15f);
        p.rect(0.15f, -0.85f, 0.85f, -0.15f, 0.8f);
        p.rect(-0.85f, 0.15f, -0.15f, 0.85f, 0.8f);
        p.rect(0.15f, 0.15f, 0.85f, 0.85f, 0.8f);
        break;
    case Icon::Mirror:
        p.dashed(0.0f, -0.95f, 0.0f, 0.95f, 5, 0.9f);
        p.poly({ImVec2(-0.9f, 0.7f), ImVec2(-0.22f, 0.7f), ImVec2(-0.22f, -0.7f)}, true, 1.0f, soft);
        p.poly({ImVec2(0.9f, 0.7f), ImVec2(0.22f, 0.7f), ImVec2(0.22f, -0.7f)}, true, 0.9f);
        break;

    // --- the timeline ---------------------------------------------------------------------
    case Icon::ToStart:
        p.fill(-0.75f, -0.65f, -0.5f, 0.65f);
        p.tri(-0.4f, 0.0f, 0.75f, -0.65f, 0.75f, 0.65f);
        break;
    case Icon::StepBack:
        p.tri(-0.6f, 0.0f, 0.55f, -0.65f, 0.55f, 0.65f);
        break;
    case Icon::StepForward:
        p.tri(0.6f, 0.0f, -0.55f, -0.65f, -0.55f, 0.65f);
        break;
    case Icon::ToEnd:
        p.fill(0.5f, -0.65f, 0.75f, 0.65f);
        p.tri(0.4f, 0.0f, -0.75f, -0.65f, -0.75f, 0.65f);
        break;
    case Icon::RollHere:
        // The marker, and the arrow back to it.
        p.fill(0.28f, -0.92f, 0.52f, 0.92f);
        p.tri(0.52f, -0.92f, 0.95f, -0.7f, 0.52f, -0.48f);
        p.arrow(0.05f, 0.1f, -0.9f, 0.1f, 0.42f, 1.1f);
        break;
    case Icon::Suppress:
        eye(p, false);
        break;
    case Icon::Unsuppress:
        eye(p, true);
        break;

    // --- how it goes into the part -------------------------------------------------------
    case Icon::NewBody:
        p.fill(-0.85f, -0.35f, 0.35f, 0.85f, soft);
        p.rect(-0.85f, -0.35f, 0.35f, 0.85f);
        p.plus(0.62f, -0.62f, 0.3f, 1.1f);
        break;
    case Icon::Join:      booleans(p, 0); break;
    case Icon::Cut:       booleans(p, 1); break;
    case Icon::Intersect: booleans(p, 2); break;
    case Icon::Fillet:
    case Icon::SketchFillet:
        corner(p, true);
        break;
    case Icon::Chamfer:
        corner(p, false);
        break;

    // --- which way ------------------------------------------------------------------------------
    case Icon::OneWay:
        p.line(-0.9f, 0.6f, 0.9f, 0.6f, 1.3f);
        p.arrow(0.0f, 0.6f, 0.0f, -0.92f, 0.4f);
        break;
    case Icon::Symmetric:
        p.line(-0.9f, 0.0f, 0.9f, 0.0f, 1.3f);
        p.arrow(0.0f, 0.0f, 0.0f, -0.9f, 0.36f);
        p.arrow(0.0f, 0.0f, 0.0f, 0.9f, 0.36f);
        break;
    case Icon::TwoWays:
        p.line(-0.9f, 0.3f, 0.9f, 0.3f, 1.3f);
        p.arrow(0.0f, 0.3f, 0.0f, -0.92f, 0.36f);
        p.arrow(0.0f, 0.3f, 0.0f, 0.92f, 0.3f);
        break;
    case Icon::Flip:
        p.arrow(-0.38f, 0.85f, -0.38f, -0.85f, 0.38f);
        p.arrow(0.38f, -0.85f, 0.38f, 0.85f, 0.38f);
        break;

    // --- planes ---------------------------------------------------------------------------------
    case Icon::PlaneXY:
        p.poly({ImVec2(-0.95f, 0.4f), ImVec2(0.35f, 0.4f), ImVec2(0.95f, -0.4f), ImVec2(-0.35f, -0.4f)}, true, 1.0f, soft);
        break;
    case Icon::PlaneXZ:
        p.fill(-0.72f, -0.78f, 0.72f, 0.78f, soft);
        p.rect(-0.72f, -0.78f, 0.72f, 0.78f);
        break;
    case Icon::PlaneYZ:
        p.poly({ImVec2(-0.4f, -0.4f), ImVec2(0.4f, -0.95f), ImVec2(0.4f, 0.4f), ImVec2(-0.4f, 0.95f)}, true, 1.0f, soft);
        break;
    case Icon::PlaneFace: {
        const Box b = box();
        fillQuad(p, b.f[0], b.f[1], b.b[1], b.b[0], fade(col, 0.6f));
        drawBox(p, b);
        break;
    }

    // --- holes ---------------------------------------------------------------------------------
    case Icon::HoleSimple:
        p.poly({ImVec2(-0.95f, -0.5f), ImVec2(-0.32f, -0.5f), ImVec2(-0.32f, 0.5f), ImVec2(-0.95f, 0.5f)}, false, 1.0f, soft);
        p.poly({ImVec2(0.95f, -0.5f), ImVec2(0.32f, -0.5f), ImVec2(0.32f, 0.5f), ImVec2(0.95f, 0.5f)}, false, 1.0f, soft);
        p.dashed(0.0f, -0.9f, 0.0f, 0.9f, 4, 0.7f, hid);
        break;
    case Icon::HoleCounterbore:
        p.poly({ImVec2(-0.95f, -0.5f), ImVec2(-0.6f, -0.5f), ImVec2(-0.6f, -0.08f), ImVec2(-0.3f, -0.08f),
                ImVec2(-0.3f, 0.5f), ImVec2(-0.95f, 0.5f)},
               false, 1.0f, soft);
        p.poly({ImVec2(0.95f, -0.5f), ImVec2(0.6f, -0.5f), ImVec2(0.6f, -0.08f), ImVec2(0.3f, -0.08f), ImVec2(0.3f, 0.5f),
                ImVec2(0.95f, 0.5f)},
               false, 1.0f, soft);
        p.dashed(0.0f, -0.9f, 0.0f, 0.9f, 4, 0.7f, hid);
        break;
    case Icon::HoleCountersink:
        p.poly({ImVec2(-0.95f, -0.5f), ImVec2(-0.68f, -0.5f), ImVec2(-0.3f, -0.12f), ImVec2(-0.3f, 0.5f), ImVec2(-0.95f, 0.5f)},
               false, 1.0f, soft);
        p.poly({ImVec2(0.95f, -0.5f), ImVec2(0.68f, -0.5f), ImVec2(0.3f, -0.12f), ImVec2(0.3f, 0.5f), ImVec2(0.95f, 0.5f)},
               false, 1.0f, soft);
        p.dashed(0.0f, -0.9f, 0.0f, 0.9f, 4, 0.7f, hid);
        break;
    case Icon::Through:
        p.fill(-0.9f, -0.22f, 0.9f, 0.22f, soft);
        p.rect(-0.9f, -0.22f, 0.9f, 0.22f);
        p.arrow(0.0f, -0.95f, 0.0f, 0.95f, 0.36f, 1.1f);
        break;
    case Icon::DrillPoint:
        p.poly({ImVec2(-0.95f, -0.8f), ImVec2(-0.35f, -0.8f), ImVec2(-0.35f, 0.25f), ImVec2(0.0f, 0.75f), ImVec2(0.35f, 0.25f),
                ImVec2(0.35f, -0.8f), ImVec2(0.95f, -0.8f)},
               false);
        break;

    // --- patterns ----------------------------------------------------------------------------
    case Icon::PatternLinear:
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 2; ++j) {
                const float x = -0.66f + 0.66f * static_cast<float>(i), y = -0.35f + 0.7f * static_cast<float>(j);
                if (i == 0 && j == 0) p.dot(x, y, 0.24f);
                else p.ring(x, y, 0.22f, 0.8f);
            }
        break;
    case Icon::PatternCircular:
        p.line(-0.15f, 0.0f, 0.15f, 0.0f, 0.7f, hid);
        p.line(0.0f, -0.15f, 0.0f, 0.15f, 0.7f, hid);
        for (int i = 0; i < 6; ++i) {
            const float a = -kPi * 0.5f + kPi / 3.0f * static_cast<float>(i);
            if (i == 0) p.dot(0.7f * std::cos(a), 0.7f * std::sin(a), 0.22f);
            else p.ring(0.7f * std::cos(a), 0.7f * std::sin(a), 0.19f, 0.8f);
        }
        break;
    case Icon::AllRegions:
        p.fill(-0.9f, -0.55f, 0.05f, 0.55f, soft);
        p.rect(-0.9f, -0.55f, 0.05f, 0.55f);
        p.dot(0.5f, 0.0f, 0.42f, soft);
        p.ring(0.5f, 0.0f, 0.42f);
        break;
    case Icon::WholeBody: {
        const Box b = box();
        fillQuad(p, b.f[0], b.f[1], b.f[2], b.f[3], fade(col, 0.3f));
        fillQuad(p, b.f[0], b.f[1], b.b[1], b.b[0], fade(col, 0.45f));
        fillQuad(p, b.f[1], b.b[1], b.b[2], b.f[2], fade(col, 0.2f));
        drawBox(p, b, 1.0f, false);
        break;
    }

    // --- the view ---------------------------------------------------------------------------------
    case Icon::ViewIso:
    case Icon::ViewTop:
    case Icon::ViewFront:
    case Icon::ViewRight:
    case Icon::ViewBack: {
        const Box b = box();
        const ImU32 f = fade(col, 0.55f);
        if (icon == Icon::ViewTop) fillQuad(p, b.f[0], b.f[1], b.b[1], b.b[0], f);
        if (icon == Icon::ViewFront) fillQuad(p, b.f[0], b.f[1], b.f[2], b.f[3], f);
        if (icon == Icon::ViewRight) fillQuad(p, b.f[1], b.b[1], b.b[2], b.f[2], f);
        if (icon == Icon::ViewBack) fillQuad(p, b.b[0], b.b[1], b.b[2], b.b[3], f);
        drawBox(p, b, 1.0f, icon == Icon::ViewBack || icon == Icon::ViewIso);
        break;
    }
    case Icon::ZoomIn:  magnifier(p, 1); break;
    case Icon::ZoomOut: magnifier(p, -1); break;
    case Icon::TurnLeft:
    case Icon::TurnRight: {
        const bool right = icon == Icon::TurnRight;
        p.dashed(0.0f, -0.9f, 0.0f, 0.5f, 3, 0.7f, hid);
        p.arc(0.0f, 0.15f, 0.9f, 0.45f, right ? kPi * 0.95f : kPi * 0.05f, right ? kPi * 0.12f : kPi * 0.88f);
        const float a = right ? kPi * 0.12f : kPi * 0.88f;
        p.head(0.9f * std::cos(a), 0.15f + 0.45f * std::sin(a), right ? 0.6f : -0.6f, -0.55f, 0.4f);
        break;
    }
    case Icon::Edges: {
        const Box b = box();
        fillQuad(p, b.f[0], b.f[1], b.f[2], b.f[3], fade(col, 0.22f));
        fillQuad(p, b.f[0], b.f[1], b.b[1], b.b[0], fade(col, 0.35f));
        fillQuad(p, b.f[1], b.b[1], b.b[2], b.f[2], fade(col, 0.12f));
        drawBox(p, b, 1.25f, false);
        break;
    }
    case Icon::Pick:
        p.poly({ImVec2(-0.95f, 0.15f), ImVec2(0.2f, 0.15f), ImVec2(0.7f, -0.45f), ImVec2(-0.45f, -0.45f)}, true, 0.9f, soft);
        p.poly({ImVec2(0.05f, -0.2f), ImVec2(0.05f, 0.92f), ImVec2(0.32f, 0.62f), ImVec2(0.52f, 0.95f), ImVec2(0.66f, 0.86f),
                ImVec2(0.47f, 0.55f), ImVec2(0.82f, 0.55f)},
               true, 0.9f, col);
        break;
    case Icon::ClearPick:
        p.line(-0.6f, -0.6f, 0.6f, 0.6f, 1.2f);
        p.line(-0.6f, 0.6f, 0.6f, -0.6f, 1.2f);
        break;

    // --- quality: how fine the grid it is meshed on ---------------------------------------
    case Icon::Draft:
    case Icon::Normal:
    case Icon::Fine: {
        const int n = icon == Icon::Draft ? 2 : icon == Icon::Normal ? 3 : 5;
        p.rect(-0.82f, -0.82f, 0.82f, 0.82f);
        for (int i = 1; i < n; ++i) {
            const float u = -0.82f + 1.64f * static_cast<float>(i) / static_cast<float>(n);
            p.line(u, -0.82f, u, 0.82f, 0.6f);
            p.line(-0.82f, u, 0.82f, u, 0.6f);
        }
        break;
    }

    // --- the sketch ---------------------------------------------------------------------------
    case Icon::Finish:
        p.poly({ImVec2(-0.75f, 0.0f), ImVec2(-0.22f, 0.55f), ImVec2(0.8f, -0.6f)}, false, 1.5f);
        break;
    case Icon::Select:
        p.poly({ImVec2(-0.5f, -0.88f), ImVec2(-0.5f, 0.55f), ImVec2(-0.15f, 0.22f), ImVec2(0.1f, 0.82f), ImVec2(0.32f, 0.72f),
                ImVec2(0.07f, 0.14f), ImVec2(0.52f, 0.14f)},
               true, 1.0f, soft);
        break;
    case Icon::Line:
        p.line(-0.72f, 0.62f, 0.72f, -0.62f);
        p.dot(-0.72f, 0.62f, 0.15f);
        p.dot(0.72f, -0.62f, 0.15f);
        break;
    case Icon::Rect:
        p.rect(-0.8f, -0.55f, 0.8f, 0.55f);
        p.dot(-0.8f, -0.55f, 0.14f);
        p.dot(0.8f, 0.55f, 0.14f);
        break;
    case Icon::CenterRect:
        p.rect(-0.8f, -0.55f, 0.8f, 0.55f);
        p.dashed(0.0f, 0.0f, 0.8f, 0.55f, 2, 0.7f);
        p.dot(0.0f, 0.0f, 0.14f);
        p.dot(0.8f, 0.55f, 0.14f);
        break;
    case Icon::Circle:
        p.ring(0.0f, 0.0f, 0.78f);
        p.dot(0.0f, 0.0f, 0.13f);
        p.dashed(0.0f, 0.0f, 0.55f, -0.55f, 2, 0.7f, hid);
        break;
    case Icon::Arc:
        p.arc(0.0f, 0.45f, 0.85f, 0.85f, kPi * 1.12f, kPi * 1.88f);
        p.dot(0.85f * std::cos(kPi * 1.12f), 0.45f + 0.85f * std::sin(kPi * 1.12f), 0.13f);
        p.dot(0.85f * std::cos(kPi * 1.88f), 0.45f + 0.85f * std::sin(kPi * 1.88f), 0.13f);
        p.dot(0.0f, -0.4f, 0.13f);
        break;
    case Icon::Point:
        p.line(-0.55f, 0.0f, 0.55f, 0.0f, 0.8f);
        p.line(0.0f, -0.55f, 0.0f, 0.55f, 0.8f);
        p.dot(0.0f, 0.0f, 0.2f);
        break;
    case Icon::Dimension:
    case Icon::DimHorizontal:
        dimension(p, 0.0f, false);
        break;
    case Icon::DimAligned:
        dimension(p, -kPi * 0.2f, false);
        break;
    case Icon::DimVertical:
        dimension(p, kPi * 0.5f, false);
        break;
    case Icon::Construction:
        p.dashed(-0.75f, 0.65f, 0.75f, -0.65f, 4);
        p.ring(-0.75f, 0.65f, 0.13f, 0.8f);
        p.ring(0.75f, -0.65f, 0.13f, 0.8f);
        break;
    case Icon::Section: {
        p.rect(-0.82f, -0.6f, 0.82f, 0.6f);
        p.dl->PushClipRect(p.P(-0.82f, -0.6f), p.P(0.82f, 0.6f), true);
        for (int i = -3; i <= 3; ++i) {
            const float x = static_cast<float>(i) * 0.42f;
            p.line(x - 0.6f, 0.6f, x + 0.6f, -0.6f, 0.6f, soft);
        }
        p.dl->PopClipRect();
        p.ring(0.0f, 0.0f, 0.3f);
        break;
    }
    case Icon::Fit:
        corners(p);
        p.rect(-0.38f, -0.3f, 0.38f, 0.3f, 0.8f);
        break;
    case Icon::Deselect:
        for (float y : {-0.62f, 0.62f}) p.dashed(-0.8f, y, 0.8f, y, 3, 0.8f);
        for (float x : {-0.8f, 0.8f}) p.dashed(x, -0.62f, x, 0.62f, 2, 0.8f);
        p.line(-0.3f, -0.3f, 0.3f, 0.3f);
        p.line(-0.3f, 0.3f, 0.3f, -0.3f);
        break;

    // --- constraints: Fusion's glyphs ------------------------------------------------------------
    case Icon::Horizontal:
        p.line(-0.8f, 0.0f, 0.8f, 0.0f, 1.4f);
        p.line(-0.8f, -0.25f, -0.8f, 0.25f, 0.7f, hid);
        p.line(0.8f, -0.25f, 0.8f, 0.25f, 0.7f, hid);
        break;
    case Icon::Vertical:
        p.line(0.0f, -0.8f, 0.0f, 0.8f, 1.4f);
        p.line(-0.25f, -0.8f, 0.25f, -0.8f, 0.7f, hid);
        p.line(-0.25f, 0.8f, 0.25f, 0.8f, 0.7f, hid);
        break;
    case Icon::Coincident:
        p.line(-0.85f, 0.7f, 0.0f, 0.0f);
        p.line(0.85f, 0.55f, 0.0f, 0.0f);
        p.ring(0.0f, 0.0f, 0.3f, 1.0f);
        p.dot(0.0f, 0.0f, 0.14f);
        break;
    case Icon::Parallel:
        p.line(-0.65f, 0.8f, 0.05f, -0.8f, 1.2f);
        p.line(-0.05f, 0.8f, 0.65f, -0.8f, 1.2f);
        break;
    case Icon::Perpendicular:
        p.line(-0.8f, 0.7f, 0.8f, 0.7f, 1.2f);
        p.line(0.0f, 0.7f, 0.0f, -0.85f, 1.2f);
        p.rect(0.0f, 0.38f, 0.32f, 0.7f, 0.7f);
        break;
    case Icon::Equal:
        p.line(-0.7f, -0.28f, 0.7f, -0.28f, 1.3f);
        p.line(-0.7f, 0.28f, 0.7f, 0.28f, 1.3f);
        break;
    case Icon::Tangent:
        p.ring(0.0f, 0.25f, 0.58f);
        p.line(-0.95f, -0.33f, 0.95f, -0.33f, 1.2f);
        break;
    case Icon::Concentric:
        p.ring(0.0f, 0.0f, 0.82f);
        p.ring(0.0f, 0.0f, 0.42f);
        p.dot(0.0f, 0.0f, 0.1f);
        break;
    case Icon::OnCurve:
        p.arc(0.0f, 1.0f, 1.15f, 1.15f, kPi * 1.18f, kPi * 1.82f);
        p.dot(0.0f, -0.15f, 0.2f);
        break;
    case Icon::Midpoint:
        p.line(-0.88f, 0.45f, 0.88f, 0.45f, 1.1f);
        p.tri(-0.3f, 0.45f, 0.3f, 0.45f, 0.0f, -0.1f);
        p.dot(-0.88f, 0.45f, 0.12f);
        p.dot(0.88f, 0.45f, 0.12f);
        break;
    case Icon::Symmetry:
        p.dashed(0.0f, -0.95f, 0.0f, 0.95f, 4, 0.8f);
        p.tri(-0.9f, -0.38f, -0.9f, 0.38f, -0.3f, 0.0f);
        p.tri(0.9f, -0.38f, 0.9f, 0.38f, 0.3f, 0.0f);
        break;
    case Icon::Fix:
        lock(p, true);
        break;
    case Icon::Driving:
        dimension(p, 0.0f, false);
        break;
    case Icon::Driven:
        dimension(p, 0.0f, true);
        p.arc(-0.2f, 0.0f, 1.05f, 0.95f, kPi * 0.78f, kPi * 1.22f, 0.8f, hid);
        p.arc(0.2f, 0.0f, 1.05f, 0.95f, -kPi * 0.22f, kPi * 0.22f, 0.8f, hid);
        break;

    // --- lists ---------------------------------------------------------------------------------
    case Icon::Add:
        p.plus(0.0f, 0.0f, 0.7f, 1.2f);
        break;
    case Icon::Remove:
        trash(p);
        break;
    case Icon::Visible:
        eye(p, true);
        break;
    case Icon::Hidden:
        eye(p, false);
        break;
    case Icon::Export:
    case Icon::ExportAll:
        p.poly({ImVec2(-0.85f, 0.15f), ImVec2(-0.85f, 0.85f), ImVec2(0.85f, 0.85f), ImVec2(0.85f, 0.15f)}, false);
        if (icon == Icon::Export) {
            p.arrow(0.0f, 0.55f, 0.0f, -0.92f, 0.4f);
        } else {
            p.arrow(-0.32f, 0.55f, -0.32f, -0.92f, 0.34f);
            p.arrow(0.32f, 0.55f, 0.32f, -0.6f, 0.34f);
        }
        break;
    case Icon::Variant:
        p.rect(-0.55f, -0.85f, 0.85f, 0.35f, 0.8f, hid);
        p.fill(-0.85f, -0.4f, 0.55f, 0.82f, soft);
        p.rect(-0.85f, -0.4f, 0.55f, 0.82f);
        p.line(-0.6f, 0.0f, 0.3f, 0.0f, 0.7f);
        p.line(-0.6f, 0.4f, 0.1f, 0.4f, 0.7f);
        break;
    case Icon::Material:
        p.dot(0.0f, 0.0f, 0.82f, soft);
        p.ring(0.0f, 0.0f, 0.82f);
        p.arc(-0.2f, -0.2f, 0.4f, 0.4f, kPi * 1.05f, kPi * 1.45f, 1.1f);
        break;
    case Icon::Parameters:
        p.rect(-0.85f, -0.75f, 0.85f, 0.75f);
        p.line(-0.85f, -0.25f, 0.85f, -0.25f, 0.7f);
        p.line(-0.85f, 0.25f, 0.85f, 0.25f, 0.7f);
        p.line(-0.15f, -0.75f, -0.15f, 0.75f, 0.7f);
        break;
    case Icon::Bodies:
        drawBox(p, box(-0.3f, 0.3f, 0.6f), 0.9f, false);
        drawBox(p, box(0.35f, -0.3f, 0.5f), 0.8f, false);
        break;
    case Icon::Up:
        // The part above the body: up the hierarchy to its root.
        p.fill(-0.9f, -0.9f, -0.2f, -0.2f, soft);
        p.rect(-0.9f, -0.9f, -0.2f, -0.2f);
        p.rect(0.2f, 0.2f, 0.9f, 0.9f, 0.8f);
        p.line(-0.55f, -0.2f, -0.55f, 0.55f, 0.8f);
        p.line(-0.55f, 0.55f, 0.2f, 0.55f, 0.8f);
        break;
    }
}

bool button(const char* id, Icon icon, const char* tip, bool enabled, bool active, float size) {
    if (size <= 0.0f) size = picto::size();
    return picto::buttonPainted(id, paint, static_cast<int>(icon), tip, enabled, active, ImVec2(size, size));
}

bool toggle(const char* id, Icon icon, const char* tip, bool& on, float size) {
    if (!button(id, icon, tip, true, on, size)) return false;
    on = !on;
    return true;
}

bool choice(const char* id, int& v, std::initializer_list<Choice> items, float size) {
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, ImGui::GetStyle().ItemSpacing.y));
    bool changed = false;
    int i = 0;
    for (const Choice& c : items) {
        if (i) ImGui::SameLine();
        ImGui::PushID(i);
        if (button("##c", c.icon, c.tip, true, v == i, size) && v != i) {
            v = i;
            changed = true;
        }
        ImGui::PopID();
        ++i;
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

} // namespace cadicon
