// A picture traced into a vector drawing (ImageTrace.hpp).
#include "ImageTrace.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace imgtrace {

namespace {

using DV2 = glm::dvec2;

constexpr double kPi = 3.14159265358979323846;

float inkOf(const std::uint8_t* p, Source s) {
    const float a = p[3] / 255.0f;
    const float lum = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.0f;
    switch (s) {
    case Source::Light: return lum * a;                     // as seen over black
    case Source::Alpha: return a;
    default:            return 1.0f - (lum * a + 1.0f - a); // as seen over white
    }
}

// --- Outlines: marching squares over the pixel centres ------------------------------------
// The field gets a border of nothing all round, so every outline closes. Each
// crossing is named by the grid edge it lies on; every cell's pieces run with
// the inside on the same hand, so a crossing has exactly one piece leaving it
// and following them walks each outline once.

struct Field {
    int W = 0, H = 0;           // with the border: pixels + 2
    std::vector<float> s;       // ink - threshold; >= 0 inside (never exactly 0)
    float at(int i, int j) const { return s[std::size_t(j) * std::size_t(W) + std::size_t(i)]; }
};

// Grid point (i, j) is the centre of pixel (i - 1, j - 1).
DV2 gridPos(int i, int j) { return {i - 0.5, j - 0.5}; }

// Edge ids: horizontal from (i, j) to (i + 1, j), vertical from (i, j) to (i, j + 1).
std::uint64_t edgeH(const Field& f, int i, int j) { return (std::uint64_t(j) * std::uint64_t(f.W) + std::uint64_t(i)) << 1; }
std::uint64_t edgeV(const Field& f, int i, int j) { return ((std::uint64_t(j) * std::uint64_t(f.W) + std::uint64_t(i)) << 1) | 1u; }

DV2 crossing(const Field& f, std::uint64_t id) {
    const std::uint64_t cell = id >> 1;
    const int i = int(cell % std::uint64_t(f.W)), j = int(cell / std::uint64_t(f.W));
    const int i2 = (id & 1u) ? i : i + 1, j2 = (id & 1u) ? j + 1 : j;
    const double a = f.at(i, j), b = f.at(i2, j2);
    const double t = a / (a - b);
    return gridPos(i, j) + t * (gridPos(i2, j2) - gridPos(i, j));
}

std::vector<std::vector<DV2>> outlines(const Field& f) {
    std::unordered_map<std::uint64_t, std::uint64_t> next;
    for (int j = 0; j + 1 < f.H; ++j) {
        for (int i = 0; i + 1 < f.W; ++i) {
            // Corners clockwise from the top-left, edges top, right, bottom, left.
            const float v[4] = {f.at(i, j), f.at(i + 1, j), f.at(i + 1, j + 1), f.at(i, j + 1)};
            const bool in[4] = {v[0] >= 0.0f, v[1] >= 0.0f, v[2] >= 0.0f, v[3] >= 0.0f};
            if (in[0] == in[1] && in[1] == in[2] && in[2] == in[3]) continue;
            const std::uint64_t e[4] = {edgeH(f, i, j), edgeV(f, i + 1, j), edgeH(f, i, j + 1), edgeV(f, i, j)};
            const DV2 c[4] = {gridPos(i, j), gridPos(i + 1, j), gridPos(i + 1, j + 1), gridPos(i, j + 1)};
            // Edge k runs from corner k to corner k + 1; corner k sits between edges k - 1 and k.
            std::vector<std::pair<int, int>> pieces;   // edges
            int crossings = 0;
            for (int k = 0; k < 4; ++k) crossings += in[k] != in[(k + 1) & 3];
            if (crossings == 2) {
                int a = -1, b = -1;
                for (int k = 0; k < 4; ++k)
                    if (in[k] != in[(k + 1) & 3]) (a < 0 ? a : b) = k;
                pieces.push_back({a, b});
            } else {
                // A saddle: the middle decides which two corners join.
                const bool mid = (v[0] + v[1] + v[2] + v[3]) * 0.25f >= 0.0f;
                for (int k = 0; k < 4; ++k)
                    if (in[k] != mid) pieces.push_back({(k + 3) & 3, k});   // cut corner k off
            }
            for (auto [ea, eb] : pieces) {
                const DV2 A = crossing(f, e[ea]), B = crossing(f, e[eb]);
                // A corner on one side of the piece: the one it cuts off when the
                // edges meet there, any otherwise.
                int k = 0;
                if (((ea + 1) & 3) == eb) k = eb;
                else if (((eb + 1) & 3) == ea) k = ea;
                const DV2 ab = B - A, ap = c[k] - A;
                const bool left = ab.x * ap.y - ab.y * ap.x > 0.0;
                if (left == in[k]) next[e[ea]] = e[eb];
                else               next[e[eb]] = e[ea];
            }
        }
    }
    std::vector<std::vector<DV2>> loops;
    while (!next.empty()) {
        const std::uint64_t first = next.begin()->first;
        std::vector<DV2> loop;
        std::uint64_t at = first;
        while (true) {
            const auto it = next.find(at);
            if (it == next.end()) break;
            loop.push_back(crossing(f, at));
            at = it->second;
            next.erase(it);
            if (at == first) break;
        }
        if (loop.size() >= 3) loops.push_back(std::move(loop));
    }
    return loops;
}

double area(const std::vector<DV2>& p) {
    double a = 0.0;
    for (std::size_t i = 0, n = p.size(); i < n; ++i) {
        const DV2& u = p[i];
        const DV2& v = p[(i + 1) % n];
        a += u.x * v.y - v.x * u.y;
    }
    return 0.5 * a;
}

// --- Corners ------------------------------------------------------------------------------
// How far the line turns at each point, measured between points `reach` away
// along it on either side: wide enough that a pixel staircase reads as the
// slope it is, narrow enough that a real corner reads as one. A corner is a
// turn past the limit that is the sharpest within reach.

std::vector<char> corners(const std::vector<DV2>& p, double limitDeg, double reach) {
    const int n = int(p.size());
    std::vector<double> turn(std::size_t(n), 0.0);
    auto idx = [n](int i) { return ((i % n) + n) % n; };
    for (int i = 0; i < n; ++i) {
        int a = i, b = i;
        double da = 0.0, db = 0.0;
        for (int s = 0; s < n && da < reach; ++s) { da += glm::length(p[std::size_t(idx(a))] - p[std::size_t(idx(a - 1))]); a = idx(a - 1); }
        for (int s = 0; s < n && db < reach; ++s) { db += glm::length(p[std::size_t(idx(b + 1))] - p[std::size_t(idx(b))]); b = idx(b + 1); }
        const DV2 u = p[std::size_t(i)] - p[std::size_t(a)], v = p[std::size_t(b)] - p[std::size_t(i)];
        const double lu = glm::length(u), lv = glm::length(v);
        if (lu < 1e-9 || lv < 1e-9) continue;
        turn[std::size_t(i)] = std::acos(std::clamp(glm::dot(u, v) / (lu * lv), -1.0, 1.0)) * 180.0 / kPi;
    }
    std::vector<char> c(std::size_t(n), 0);
    for (int i = 0; i < n; ++i) {
        const double t = turn[std::size_t(i)];
        if (t <= limitDeg) continue;
        bool best = true;
        double d = 0.0;
        for (int k = 1; k < n && d < reach && best; ++k) {
            d += glm::length(p[std::size_t(idx(i + k))] - p[std::size_t(idx(i + k - 1))]);
            const double o = turn[std::size_t(idx(i + k))];
            best = o < t || (o == t && idx(i + k) > i);
        }
        d = 0.0;
        for (int k = 1; k < n && d < reach && best; ++k) {
            d += glm::length(p[std::size_t(idx(i - k + 1))] - p[std::size_t(idx(i - k))]);
            const double o = turn[std::size_t(idx(i - k))];
            best = o < t || (o == t && idx(i - k) > i);
        }
        c[std::size_t(i)] = best;
    }
    return c;
}

// Where a corner really is: marching squares cuts a square corner off
// diagonally, so the point found sits half a pixel off it. The lines coming in
// and going out (fitted to the few pixels before and after, the cut left out)
// meet at the corner; it moves there when that is close.
void placeCorners(std::vector<DV2>& p, const std::vector<char>& corner, double reach) {
    const int n = int(p.size());
    auto idx = [n](int i) { return ((i % n) + n) % n; };
    // The line through the points from `near` to `far` px away on one side
    // (dir -1 before, +1 after), stopping at another corner.
    auto side = [&](int c, int dir, DV2& at, DV2& along) {
        std::vector<DV2> pts;
        double d = 0.0;
        for (int k = 1; k < n; ++k) {
            const int i = idx(c + dir * k);
            d += glm::length(p[std::size_t(i)] - p[std::size_t(idx(c + dir * (k - 1)))]);
            if (d > 0.75 + 2.0 * reach || corner[std::size_t(i)]) break;
            if (d >= 0.75) pts.push_back(p[std::size_t(i)]);
        }
        if (pts.size() < 2) return false;
        DV2 m(0.0);
        for (const DV2& q : pts) m += q;
        m /= double(pts.size());
        double xx = 0.0, xy = 0.0, yy = 0.0;
        for (const DV2& q : pts) { const DV2 e = q - m; xx += e.x * e.x; xy += e.x * e.y; yy += e.y * e.y; }
        const double a = 0.5 * std::atan2(2.0 * xy, xx - yy);
        at = m;
        along = DV2(std::cos(a), std::sin(a));
        return true;
    };
    std::vector<DV2> moved = p;
    for (int c = 0; c < n; ++c) {
        if (!corner[std::size_t(c)]) continue;
        DV2 a0, da, b0, db;
        if (!side(c, -1, a0, da) || !side(c, 1, b0, db)) continue;
        const double den = da.x * db.y - da.y * db.x;
        if (std::fabs(den) < 0.2) continue;   // nearly straight on: no corner to find
        const DV2 w = b0 - a0;
        const DV2 x = a0 + (w.x * db.y - w.y * db.x) / den * da;
        if (glm::length(x - p[std::size_t(c)]) <= 1.5) moved[std::size_t(c)] = x;
    }
    p = std::move(moved);
}

// --- Fitting (Schneider, "An algorithm for automatically fitting digitized curves") -------

DV2 bez(const DV2 b[4], double t) {
    const double s = 1.0 - t;
    return s * s * s * b[0] + 3.0 * s * s * t * b[1] + 3.0 * s * t * t * b[2] + t * t * t * b[3];
}
DV2 bez1(const DV2 b[4], double t) {
    const double s = 1.0 - t;
    return 3.0 * (s * s * (b[1] - b[0]) + 2.0 * s * t * (b[2] - b[1]) + t * t * (b[3] - b[2]));
}
DV2 bez2(const DV2 b[4], double t) {
    return 6.0 * ((1.0 - t) * (b[2] - 2.0 * b[1] + b[0]) + t * (b[3] - 2.0 * b[2] + b[1]));
}

void generate(const std::vector<DV2>& d, int first, int last, const std::vector<double>& u, DV2 t1, DV2 t2, DV2 out[4]) {
    const DV2 p0 = d[std::size_t(first)], p3 = d[std::size_t(last)];
    double C[2][2] = {{0, 0}, {0, 0}}, X[2] = {0, 0};
    for (int i = 0; i <= last - first; ++i) {
        const double t = u[std::size_t(i)], s = 1.0 - t;
        const double b0 = s * s * s, b1 = 3.0 * s * s * t, b2 = 3.0 * s * t * t, b3 = t * t * t;
        const DV2 a0 = t1 * b1, a1 = t2 * b2;
        C[0][0] += glm::dot(a0, a0);
        C[0][1] += glm::dot(a0, a1);
        C[1][1] += glm::dot(a1, a1);
        const DV2 tmp = d[std::size_t(first + i)] - (p0 * (b0 + b1) + p3 * (b2 + b3));
        X[0] += glm::dot(a0, tmp);
        X[1] += glm::dot(a1, tmp);
    }
    C[1][0] = C[0][1];
    const double det = C[0][0] * C[1][1] - C[1][0] * C[0][1];
    double al = 0.0, ar = 0.0;
    if (std::fabs(det) > 1e-12) {
        al = (X[0] * C[1][1] - X[1] * C[0][1]) / det;
        ar = (C[0][0] * X[1] - C[1][0] * X[0]) / det;
    }
    const double len = glm::length(p3 - p0);
    if (al < 1e-6 * len || ar < 1e-6 * len) al = ar = len / 3.0;
    out[0] = p0;
    out[1] = p0 + t1 * al;
    out[2] = p3 + t2 * ar;
    out[3] = p3;
}

double maxError(const std::vector<DV2>& d, int first, int last, const DV2 b[4], const std::vector<double>& u, int& split) {
    double worst = 0.0;
    split = (first + last) / 2;
    for (int i = 1; i < last - first; ++i) {
        const DV2 q = bez(b, u[std::size_t(i)]) - d[std::size_t(first + i)];
        const double e = glm::dot(q, q);
        if (e > worst) { worst = e; split = first + i; }
    }
    return worst;
}

void fit(const std::vector<DV2>& d, int first, int last, DV2 t1, DV2 t2, double tol2, std::vector<svg::Seg>& out, int depth) {
    const DV2 p0 = d[std::size_t(first)], p3 = d[std::size_t(last)];
    if (last - first == 1) {
        const double dist = glm::length(p3 - p0) / 3.0;
        out.push_back({p0 + t1 * dist, p3 + t2 * dist, p3, true});
        return;
    }
    std::vector<double> u(std::size_t(last - first + 1), 0.0);
    for (int i = first + 1; i <= last; ++i)
        u[std::size_t(i - first)] = u[std::size_t(i - first - 1)] + glm::length(d[std::size_t(i)] - d[std::size_t(i - 1)]);
    const double total = u.back();
    if (total < 1e-12) return;
    for (double& x : u) x /= total;
    DV2 b[4];
    generate(d, first, last, u, t1, t2, b);
    int split = 0;
    double err = maxError(d, first, last, b, u, split);
    if (err < tol2) { out.push_back({b[1], b[2], b[3], true}); return; }
    if (err < 4.0 * tol2) {
        for (int it = 0; it < 4; ++it) {
            for (int i = 1; i < last - first; ++i) {   // Newton: each u nearer its point
                double& t = u[std::size_t(i)];
                const DV2 q = bez(b, t) - d[std::size_t(first + i)], q1 = bez1(b, t), q2 = bez2(b, t);
                const double den = glm::dot(q1, q1) + glm::dot(q, q2);
                if (std::fabs(den) > 1e-12) t = std::clamp(t - glm::dot(q, q1) / den, 0.0, 1.0);
            }
            generate(d, first, last, u, t1, t2, b);
            err = maxError(d, first, last, b, u, split);
            if (err < tol2) { out.push_back({b[1], b[2], b[3], true}); return; }
        }
    }
    if (depth > 40) { out.push_back({b[1], b[2], b[3], true}); return; }
    split = std::clamp(split, first + 1, last - 1);
    DV2 mid = d[std::size_t(split - 1)] - d[std::size_t(split + 1)];
    if (glm::length(mid) < 1e-12) mid = d[std::size_t(split - 1)] - d[std::size_t(split)];
    mid = glm::normalize(mid);
    fit(d, first, split, t1, mid, tol2, out, depth + 1);
    fit(d, split, last, -mid, t2, tol2, out, depth + 1);
}

// Which way the line leaves point `from` towards `towards`: past the first
// pixel or so, so the staircase does not decide it.
DV2 tangent(const std::vector<DV2>& d, int from, int towards) {
    const int step = towards > from ? 1 : -1;
    DV2 t(0.0);
    for (int k = from + step; k != towards + step; k += step) {
        t = d[std::size_t(k)] - d[std::size_t(from)];
        if (glm::length(t) >= 1.5) break;
    }
    const double l = glm::length(t);
    return l > 1e-12 ? t / l : DV2(1.0, 0.0);
}

// A cubic whose handles lie on its chord is the straight line it looks like.
void straighten(DV2 from, std::vector<svg::Seg>& segs, double tol) {
    for (svg::Seg& s : segs) {
        const DV2 d = s.to - from;
        const double len = glm::length(d);
        if (len > 1e-12) {
            const DV2 n(-d.y / len, d.x / len);
            const double t1 = glm::dot(s.c1 - from, d) / (len * len), t2 = glm::dot(s.c2 - from, d) / (len * len);
            if (std::fabs(glm::dot(s.c1 - from, n)) < tol && std::fabs(glm::dot(s.c2 - from, n)) < tol &&
                t1 >= -0.01 && t1 <= 1.01 && t2 >= -0.01 && t2 <= 1.01)
                s.cubic = false;
        }
        if (!s.cubic) s.c1 = s.c2 = s.to;
        from = s.to;
    }
}

// A corner the outline cut off -- marching squares steps across a square
// corner diagonally -- goes back to a point: a short line between two longer
// lines becomes the point where those two meet, when that is close by.
void sharpen(svg::Subpath& sp) {
    auto cross = [](DV2 a, DV2 b) { return a.x * b.y - a.y * b.x; };
    for (bool again = true; again && sp.segs.size() > 3;) {
        again = false;
        const std::size_t n = sp.segs.size();
        auto startOf = [&](std::size_t k) { return k == 0 ? sp.from : sp.segs[k - 1].to; };
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t ip = (i + n - 1) % n, in = (i + 1) % n;
            if (sp.segs[ip].cubic || sp.segs[i].cubic || sp.segs[in].cubic) continue;
            const DV2 p0 = startOf(ip), p1 = startOf(i), p2 = sp.segs[i].to, p3 = sp.segs[in].to;
            const double cut = glm::length(p2 - p1);
            const DV2 d1 = p1 - p0, d2 = p3 - p2;
            if (cut > 1.6 || glm::length(d1) < 2.0 * cut || glm::length(d2) < 2.0 * cut) continue;
            const double den = cross(d1, d2);
            if (std::fabs(den) < 1e-6 * glm::length(d1) * glm::length(d2)) continue;
            const DV2 x = p0 + cross(p2 - p0, d2) / den * d1;
            if (glm::length(x - 0.5 * (p1 + p2)) > 1.2) continue;
            sp.segs[ip].to = sp.segs[ip].c1 = sp.segs[ip].c2 = x;
            if (i == 0 || in == 0) sp.from = x;   // the loop starts (and so ends) there
            sp.segs.erase(sp.segs.begin() + std::ptrdiff_t(i));
            again = true;
            break;
        }
    }
}

svg::Subpath fitLoop(std::vector<DV2> p, const Options& o) {
    const double reach = 2.0 + o.smooth;
    std::vector<char> corner = corners(p, std::clamp(double(o.corner), 5.0, 179.0), reach);
    placeCorners(p, corner, reach);
    // Knock the pixel steps down a little between the corners (they stay put).
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<DV2> q = p;
        const std::size_t n = p.size();
        for (std::size_t i = 0; i < n; ++i)
            if (!corner[i]) q[i] = 0.25 * p[(i + n - 1) % n] + 0.5 * p[i] + 0.25 * p[(i + 1) % n];
        p = std::move(q);
    }
    const int n = int(p.size());
    int start = 0;
    while (start < n && !corner[std::size_t(start)]) ++start;
    const bool round = start == n;
    if (round) start = 0;
    std::rotate(p.begin(), p.begin() + start, p.end());
    std::rotate(corner.begin(), corner.begin() + start, corner.end());
    p.push_back(p.front());   // the run closes on its own start
    corner.push_back(1);
    svg::Subpath sp;
    sp.from = p.front();
    sp.closed = true;
    const double tol2 = std::max(0.05, double(o.smooth)) * std::max(0.05, double(o.smooth));
    if (round) {
        // No corner anywhere: one run all the way round, the same tangent at
        // both ends, so the seam is as smooth as the rest.
        DV2 t = p[1] - p[std::size_t(n - 1)];
        t = glm::length(t) > 1e-12 ? glm::normalize(t) : DV2(1.0, 0.0);
        fit(p, 0, n, t, -t, tol2, sp.segs, 0);
    } else {
        int a = 0;
        for (int b = 1; b <= n; ++b) {
            if (!corner[std::size_t(b)]) continue;
            if (b - a == 1) {
                sp.segs.push_back({p[std::size_t(b)], p[std::size_t(b)], p[std::size_t(b)], false});
            } else {
                fit(p, a, b, tangent(p, a, b), tangent(p, b, a), tol2, sp.segs, 0);
            }
            a = b;
        }
    }
    straighten(sp.from, sp.segs, 0.1 * std::max(0.25, double(o.smooth)));
    sharpen(sp);
    return sp;
}

} // namespace

Result trace(const std::uint8_t* rgba, int w, int h, const Options& o) {
    Result r;
    r.drawing.size = {double(std::max(w, 0)), double(std::max(h, 0))};
    if (!rgba || w <= 0 || h <= 0) return r;
    Field f;
    f.W = w + 2;
    f.H = h + 2;
    const float th = std::clamp(o.threshold, 0.01f, 0.99f);
    f.s.assign(std::size_t(f.W) * std::size_t(f.H), -th);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float s = inkOf(rgba + (std::size_t(y) * std::size_t(w) + std::size_t(x)) * 4, o.source) - th;
            if (s == 0.0f) s = 1e-6f;
            f.s[std::size_t(y + 1) * std::size_t(f.W) + std::size_t(x + 1)] = s;
        }

    svg::Shape shape;
    shape.fill = true;
    shape.evenOdd = true;
    shape.id = "traced";
    for (std::vector<DV2>& loop : outlines(f)) {
        if (std::fabs(area(loop)) < std::max(0.0f, o.speckle)) continue;
        svg::Subpath sp = fitLoop(std::move(loop), o);
        if (sp.segs.empty()) continue;
        r.pieces += int(sp.segs.size());
        const std::vector<DV2> pts = svg::flatten(sp, 0.25);
        std::vector<glm::vec2> pv;
        pv.reserve(pts.size());
        for (const DV2& q : pts) pv.emplace_back(float(q.x), float(q.y));
        r.preview.push_back(std::move(pv));
        shape.subs.push_back(std::move(sp));
    }
    r.outlines = int(shape.subs.size());
    if (!shape.subs.empty()) r.drawing.shapes.push_back(std::move(shape));
    return r;
}

} // namespace imgtrace
