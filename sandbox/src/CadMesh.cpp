#include "CadMesh.hpp"

#include "PolyFill.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <queue>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace cad {

namespace {

constexpr int    kBlock   = 8;      // cells along a block's side
constexpr int    kSuper   = 8;      // blocks along a group's side
constexpr double kEdgeMin = 0.001;  // a crossing never closer to a grid point than this (cells)

void parallelFor(int n, int threads, const std::function<void(int, int)>& body) {
    if (n <= 0) return;
    if (threads <= 1 || n < 32) { body(0, n); return; }
    const int chunk = std::max(1, std::min(64, n / (threads * 8)));
    std::atomic<int> next{0};
    std::vector<std::thread> pool;
    pool.reserve(static_cast<std::size_t>(threads));
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (;;) {
                const int a = next.fetch_add(chunk);
                if (a >= n) return;
                body(a, std::min(n, a + chunk));
            }
        });
    for (std::thread& th : pool) th.join();
}

struct Grid {
    DV3    origin{0.0};
    double h = 1.0;
    int    n[3] = {0, 0, 0};   // points per axis
    int    nb[3] = {0, 0, 0};  // blocks per axis
    DV3 at(int i, int j, int k) const { return origin + DV3(i, j, k) * h; }
    bool border(int i, int j, int k) const {
        return i == 0 || j == 0 || k == 0 || i == n[0] - 1 || j == n[1] - 1 || k == n[2] - 1;
    }
    int blockIndex(int bx, int by, int bz) const { return (bz * nb[1] + by) * nb[0] + bx; }
};

std::uint64_t edgeKey(int i, int j, int k, int m) {
    return ((((static_cast<std::uint64_t>(i) << 13) | static_cast<std::uint64_t>(j)) << 13 |
             static_cast<std::uint64_t>(k))
            << 3) |
           static_cast<std::uint64_t>(m);
}

enum : std::uint8_t { kOut = 0, kIn = 1, kActive = 2, kDone = 3 };

struct BlockOut {
    std::vector<std::pair<std::uint64_t, DV3>> verts;
    std::vector<std::array<std::uint64_t, 3>>  tris;
    // Per face (-x +x -y +y -z +z): any point inside, any outside.
    std::array<std::uint8_t, 6> in{}, out{};
};

// The six tetrahedra of a cube as corner chains (corner = bit mask 1 x, 2 y, 4 z).
constexpr int kTets[6][4] = {
    {0, 1, 3, 7}, {0, 1, 5, 7}, {0, 2, 3, 7}, {0, 2, 6, 7}, {0, 4, 5, 7}, {0, 4, 6, 7},
};

DV3 cornerVec(int c) { return DV3(c & 1, (c >> 1) & 1, (c >> 2) & 1); }

void meshBlock(const Program& prog, int root, const Grid& g, int bx, int by, int bz, BlockOut& out) {
    const int i0 = bx * kBlock, j0 = by * kBlock, k0 = bz * kBlock;
    const int i1 = std::min(i0 + kBlock, g.n[0] - 1), j1 = std::min(j0 + kBlock, g.n[1] - 1),
              k1 = std::min(k0 + kBlock, g.n[2] - 1);
    const int nx = i1 - i0 + 1, ny = j1 - j0 + 1, nz = k1 - k0 + 1;
    if (nx < 2 || ny < 2 || nz < 2) return;
    std::vector<double> val(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) * static_cast<std::size_t>(nz));
    const auto L = [&](int i, int j, int k) {
        return (static_cast<std::size_t>(k - k0) * static_cast<std::size_t>(ny) + static_cast<std::size_t>(j - j0)) *
                   static_cast<std::size_t>(nx) + static_cast<std::size_t>(i - i0);
    };
    for (int k = k0; k <= k1; ++k)
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                double v = prog.eval(root, g.at(i, j, k));
                // The grid's outermost layer is outside, whatever the field says:
                // a solid cut by the grid's box still closes.
                if (g.border(i, j, k)) v = std::max(v, g.h);
                val[L(i, j, k)] = v;
            }
    const auto inside = [&](int i, int j, int k) { return val[L(i, j, k)] <= 0.0; };

    for (int k = k0; k <= k1; ++k)
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                const std::uint8_t s = inside(i, j, k) ? 1 : 0;
                const auto mark = [&](int f) { (s ? out.in : out.out)[static_cast<std::size_t>(f)] = 1; };
                if (i == i0) mark(0);
                if (i == i1) mark(1);
                if (j == j0) mark(2);
                if (j == j1) mark(3);
                if (k == k0) mark(4);
                if (k == k1) mark(5);
            }

    std::unordered_map<std::uint64_t, int> local;
    const auto edgeVert = [&](int ci, int cj, int ck, int a, int b) -> std::uint64_t {
        if ((a & b) != a) std::swap(a, b);   // a is the lower end
        const int m = a ^ b;
        const int pi = ci + (a & 1), pj = cj + ((a >> 1) & 1), pk = ck + ((a >> 2) & 1);
        const std::uint64_t key = edgeKey(pi, pj, pk, m);
        if (local.count(key)) return key;
        const int qi = pi + (m & 1), qj = pj + ((m >> 1) & 1), qk = pk + ((m >> 2) & 1);
        const DV3 A = g.at(pi, pj, pk), B = g.at(qi, qj, qk);
        double f0 = val[L(pi, pj, pk)], f1 = val[L(qi, qj, qk)];
        double t0 = 0.0, t1 = 1.0, t = 0.5;
        int side = 0;
        // Regula falsi, Illinois: a few evaluations for a crossing on the surface.
        for (int it = 0; it < 12; ++it) {
            t = (t0 * f1 - t1 * f0) / (f1 - f0);
            if (!(t > t0 && t < t1)) t = 0.5 * (t0 + t1);
            const double f = prog.eval(root, A + (B - A) * t);
            if (std::abs(f) < 1e-7 * g.h) break;
            if ((f <= 0.0) == (f0 <= 0.0)) {
                t0 = t;
                f0 = f;
                if (side == -1) f1 *= 0.5;
                side = -1;
            } else {
                t1 = t;
                f1 = f;
                if (side == 1) f0 *= 0.5;
                side = 1;
            }
        }
        t = std::clamp(t, kEdgeMin, 1.0 - kEdgeMin);
        local.emplace(key, static_cast<int>(out.verts.size()));
        out.verts.push_back({key, A + (B - A) * t});
        return key;
    };

    for (int ck = k0; ck < k1; ++ck)
        for (int cj = j0; cj < j1; ++cj)
            for (int ci = i0; ci < i1; ++ci) {
                bool in[8];
                int any = 0, all = 1;
                for (int c = 0; c < 8; ++c) {
                    in[c] = inside(ci + (c & 1), cj + ((c >> 1) & 1), ck + ((c >> 2) & 1));
                    any |= in[c];
                    all &= in[c];
                }
                if (!any || all) continue;
                for (const auto& tet : kTets) {
                    int ins[4], outs[4], ni = 0, no = 0;
                    for (int v = 0; v < 4; ++v) (in[tet[v]] ? ins[ni++] : outs[no++]) = tet[v];
                    if (ni == 0 || no == 0) continue;
                    if (ni == 1 || no == 1) {
                        const bool loneIn = ni == 1;
                        const int Lc = loneIn ? ins[0] : outs[0];
                        const int* o = loneIn ? outs : ins;
                        std::uint64_t v0 = edgeVert(ci, cj, ck, Lc, o[0]), v1 = edgeVert(ci, cj, ck, Lc, o[1]),
                                      v2 = edgeVert(ci, cj, ck, Lc, o[2]);
                        const DV3 pL = cornerVec(Lc);
                        const DV3 m0 = 0.5 * (pL + cornerVec(o[0])), m1 = 0.5 * (pL + cornerVec(o[1])),
                                  m2 = 0.5 * (pL + cornerVec(o[2]));
                        const DV3 nn = glm::cross(m1 - m0, m2 - m0);
                        if ((glm::dot(nn, m0 - pL) > 0.0) != loneIn) std::swap(v1, v2);
                        out.tris.push_back({v0, v1, v2});
                    } else {
                        const int I0 = ins[0], I1 = ins[1], O0 = outs[0], O1 = outs[1];
                        std::uint64_t q[4] = {edgeVert(ci, cj, ck, I0, O0), edgeVert(ci, cj, ck, I0, O1),
                                              edgeVert(ci, cj, ck, I1, O1), edgeVert(ci, cj, ck, I1, O0)};
                        const DV3 a = 0.5 * (cornerVec(I0) + cornerVec(O0)), b = 0.5 * (cornerVec(I0) + cornerVec(O1)),
                                  d = 0.5 * (cornerVec(I1) + cornerVec(O0));
                        const DV3 nn = glm::cross(b - a, d - a);
                        const DV3 outward = 0.5 * (cornerVec(O0) + cornerVec(O1)) - 0.5 * (cornerVec(I0) + cornerVec(I1));
                        if (glm::dot(nn, outward) < 0.0) std::swap(q[1], q[3]);
                        const auto P = [&](std::uint64_t key) { return out.verts[static_cast<std::size_t>(local[key])].second; };
                        if (glm::length(P(q[0]) - P(q[2])) <= glm::length(P(q[1]) - P(q[3]))) {
                            out.tris.push_back({q[0], q[1], q[2]});
                            out.tris.push_back({q[0], q[2], q[3]});
                        } else {
                            out.tris.push_back({q[0], q[1], q[3]});
                            out.tris.push_back({q[1], q[2], q[3]});
                        }
                    }
                }
            }
}

// The creases put back (TraceMesh.hpp's sharpen(), on a distance field): every
// edge across a crease split at a corner on it, those corners joined within
// each triangle.
void sharpen(const Program& prog, int root, double cell, int threads, SolidMesh& m) {
    const int nv = static_cast<int>(m.verts.size());
    const int nt = static_cast<int>(m.tris.size());
    std::vector<DV3>& P = m.verts;
    const auto V = [&](int i) -> DV3& { return P[static_cast<std::size_t>(i)]; };
    const auto faceN = [&](const glm::ivec3& t) { return glm::cross(V(t.y) - V(t.x), V(t.z) - V(t.x)); };

    std::vector<DV3> pn(static_cast<std::size_t>(nv));
    const double hn = 1e-4 * cell;
    parallelFor(nv, threads, [&](int a, int b) {
        for (int v = a; v < b; ++v) pn[static_cast<std::size_t>(v)] = prog.normal(root, V(v), hn);
    });

    constexpr double kAcross = 0.85;   // ends' normals more than ~30 degrees apart
    const auto key = [](int a, int b) {
        if (a > b) std::swap(a, b);
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) << 32) | static_cast<std::uint32_t>(b);
    };
    std::vector<std::uint64_t> across;
    for (const glm::ivec3& tr : m.tris)
        for (int k = 0; k < 3; ++k) {
            const int a = tr[k], b = tr[(k + 1) % 3];
            if (a > b) continue;
            const double d = glm::dot(pn[static_cast<std::size_t>(a)], pn[static_cast<std::size_t>(b)]);
            if (d < kAcross && d > -0.5) across.push_back(key(a, b));
        }
    std::vector<DV3> at(across.size());
    std::vector<std::uint8_t> good(across.size(), 0);
    parallelFor(static_cast<int>(across.size()), threads, [&](int lo, int hi) {
        for (int e = lo; e < hi; ++e) {
            const int a = static_cast<int>(across[static_cast<std::size_t>(e)] >> 32);
            const int b = static_cast<int>(across[static_cast<std::size_t>(e)] & 0xffffffffu);
            const DV3 &na = pn[static_cast<std::size_t>(a)], &nb = pn[static_cast<std::size_t>(b)];
            const DV3 mid = 0.5 * (V(a) + V(b));
            const double gg = glm::dot(na, nb);
            const double det = 1.0 - gg * gg;
            if (det < 1e-6) continue;
            const double ra = glm::dot(na, V(a) - mid);
            const double rb = glm::dot(nb, V(b) - mid);
            const double ca = (ra - gg * rb) / det, cb = (rb - gg * ra) / det;
            const DV3 x = mid + na * ca + nb * cb;
            if (!(glm::length(x - mid) < cell)) continue;
            const DV3 nAvg = na + nb;
            const double la = glm::length(nAvg);
            if (!(la > 0.0)) continue;
            const DV3 step = nAvg / la * (0.15 * cell);
            if (!(prog.eval(root, x - step) <= 0.0) || prog.eval(root, x + step) <= 0.0) continue;
            at[static_cast<std::size_t>(e)] = x;
            good[static_cast<std::size_t>(e)] = 1;
        }
    });
    std::unordered_map<std::uint64_t, int> splitAt;
    splitAt.reserve(across.size() * 2 + 16);
    std::unordered_map<std::uint64_t, DV3> where;
    where.reserve(across.size() * 2 + 16);
    for (std::size_t e = 0; e < across.size(); ++e)
        if (good[e]) {
            splitAt.emplace(across[e], -1);
            where.emplace(across[e], at[e]);
        }
    if (splitAt.empty()) return;

    const auto pieces = [&](const glm::ivec3& t, const int f[3], const auto& pos, glm::ivec3 out[4]) {
        const int n = (f[0] >= 0) + (f[1] >= 0) + (f[2] >= 0);
        if (n == 0) { out[0] = t; return 1; }
        if (n == 3) {
            out[0] = {t.x, f[0], f[2]};
            out[1] = {f[0], t.y, f[1]};
            out[2] = {f[2], f[1], t.z};
            out[3] = {f[0], f[1], f[2]};
            return 4;
        }
        if (n == 1) {
            const int k = f[0] >= 0 ? 0 : f[1] >= 0 ? 1 : 2;
            const int a = t[k], b = t[(k + 1) % 3], c = t[(k + 2) % 3];
            out[0] = {a, f[k], c};
            out[1] = {f[k], b, c};
            return 2;
        }
        const int k = f[0] < 0 ? 1 : f[1] < 0 ? 2 : 0;
        const int a = t[k], s = t[(k + 1) % 3], c = t[(k + 2) % 3];
        const int fa = f[k], fc = f[(k + 1) % 3];
        out[0] = {fa, s, fc};
        if (glm::length(pos(a) - pos(fc)) <= glm::length(pos(fa) - pos(c))) {
            out[1] = {a, fa, fc};
            out[2] = {a, fc, c};
        } else {
            out[1] = {a, fa, c};
            out[2] = {fa, fc, c};
        }
        return 3;
    };

    const int nt0 = nt;
    for (int round = 0; round < 6; ++round) {
        std::vector<std::uint64_t> undo;
        for (int t = 0; t < nt0; ++t) {
            const glm::ivec3& tr = m.tris[static_cast<std::size_t>(t)];
            int f[3];
            std::uint64_t ek[3];
            int any = 0;
            for (int k = 0; k < 3; ++k) {
                ek[k] = key(tr[k], tr[(k + 1) % 3]);
                f[k] = -1;
                if (splitAt.count(ek[k])) { f[k] = nv + k; ++any; }
            }
            if (!any) continue;
            const auto pos = [&](int i) -> DV3 { return i >= nv ? where[ek[i - nv]] : V(i); };
            glm::ivec3 out[4];
            const int n = pieces(tr, f, pos, out);
            const DV3 n0 = faceN(tr);
            const double l0 = glm::length(n0);
            bool folds = false;
            for (int i = 0; i < n && !folds; ++i) {
                const DV3 ni = glm::cross(pos(out[i].y) - pos(out[i].x), pos(out[i].z) - pos(out[i].x));
                DV3 ref(0.0);
                for (int j = 0; j < 3; ++j)
                    if (out[i][j] < nv) ref += pn[static_cast<std::size_t>(out[i][j])];
                if (glm::dot(ref, ref) < 1e-12) ref = l0 > 0.0 ? n0 / l0 : DV3(0.0);
                if (!(glm::dot(ni, ref) > 1e-6 * l0)) folds = true;
            }
            if (folds)
                for (int k = 0; k < 3; ++k)
                    if (f[k] >= 0) undo.push_back(ek[k]);
        }
        if (undo.empty()) break;
        for (std::uint64_t k : undo) splitAt.erase(k);
    }
    if (splitAt.empty()) return;

    for (auto& [k, idx] : splitAt) {
        idx = static_cast<int>(P.size());
        P.push_back(where[k]);
    }
    for (int t = 0; t < nt0; ++t) {
        const glm::ivec3 tr = m.tris[static_cast<std::size_t>(t)];
        int f[3];
        int any = 0;
        for (int k = 0; k < 3; ++k) {
            const auto it = splitAt.find(key(tr[k], tr[(k + 1) % 3]));
            f[k] = it == splitAt.end() ? -1 : it->second;
            any += f[k] >= 0;
        }
        if (!any) continue;
        glm::ivec3 out[4];
        const int n = pieces(tr, f, [&](int i) -> DV3 { return V(i); }, out);
        m.tris[static_cast<std::size_t>(t)] = out[0];
        for (int i = 1; i < n; ++i) m.tris.push_back(out[i]);
    }
}

// --- Simplifying --------------------------------------------------------------------

struct Quadric {
    double a00 = 0, a01 = 0, a02 = 0, a11 = 0, a12 = 0, a22 = 0, b0 = 0, b1 = 0, b2 = 0, c = 0, w = 0;
    void addPlane(const DV3& n, double d, double wt) {
        a00 += wt * n.x * n.x; a01 += wt * n.x * n.y; a02 += wt * n.x * n.z;
        a11 += wt * n.y * n.y; a12 += wt * n.y * n.z; a22 += wt * n.z * n.z;
        b0 += wt * n.x * d; b1 += wt * n.y * d; b2 += wt * n.z * d;
        c += wt * d * d;
        w += wt;
    }
    void add(const Quadric& q) {
        a00 += q.a00; a01 += q.a01; a02 += q.a02; a11 += q.a11; a12 += q.a12; a22 += q.a22;
        b0 += q.b0; b1 += q.b1; b2 += q.b2; c += q.c; w += q.w;
    }
    // The weighted mean of the squared distances to its planes.
    double mean(const DV3& p) const {
        const double e = a00 * p.x * p.x + 2 * a01 * p.x * p.y + 2 * a02 * p.x * p.z + a11 * p.y * p.y +
                         2 * a12 * p.y * p.z + a22 * p.z * p.z + 2 * (b0 * p.x + b1 * p.y + b2 * p.z) + c;
        return w > 0.0 ? std::max(0.0, e) / w : 0.0;
    }
};

// --- Flat faces drawn again ----------------------------------------------------

// Every flat face (a tag whose triangles lie in one plane) filled anew from
// its outline: its thousands of grid triangles become one per corner. The
// outline keeps every corner it shares with a face that is not flat (a hole's
// rim, a fillet's edge): those are put back into the fill's edges, so the
// surface stays closed. Corners on the straight crease between two flat
// faces go from both -- a crease of two planes is a line.
void remeshPlanar(SolidMesh& m, double h, int threads) {
    const int nt = static_cast<int>(m.tris.size());
    const int nv = static_cast<int>(m.verts.size());
    if (nt == 0 || m.tags.size() != m.tris.size()) return;
    const std::vector<DV3>& P = m.verts;
    const auto triN = [&](const glm::ivec3& t) {
        return glm::cross(P[static_cast<std::size_t>(t.y)] - P[static_cast<std::size_t>(t.x)],
                          P[static_cast<std::size_t>(t.z)] - P[static_cast<std::size_t>(t.x)]);
    };
    // The faces, and which of their triangles lie in their plane.
    std::unordered_map<Tag, std::vector<int>> groups;
    for (int t = 0; t < nt; ++t) groups[m.tags[static_cast<std::size_t>(t)]].push_back(t);
    struct Face {
        Tag tag;
        DV3 n, u, v;
        std::vector<int> members;
        bool ok = true;
        std::vector<glm::ivec3> tris;   // the new fill
    };
    std::vector<Face> faces;
    std::vector<int> faceOf(static_cast<std::size_t>(nt), -1);
    const double planeTol = 1e-5 * h;
    for (auto& [tag, ts] : groups) {
        if (tag == kNoTag || ts.size() < 4) continue;
        // The plane most of the face lies in: of a few candidate triangles (the
        // biggest, and some spread through the list -- the biggest can be a
        // corner's bevel), the one whose plane holds the most area.
        std::vector<double> area(ts.size());
        double all = 0.0;
        for (std::size_t i = 0; i < ts.size(); ++i) {
            area[i] = glm::length(triN(m.tris[static_cast<std::size_t>(ts[i])]));
            all += area[i];
        }
        if (!(all > 0.0)) continue;
        std::vector<std::size_t> cand;
        {
            std::size_t big = 0;
            for (std::size_t i = 1; i < ts.size(); ++i)
                if (area[i] > area[big]) big = i;
            cand.push_back(big);
            for (int k = 1; k <= 7; ++k) cand.push_back(ts.size() * static_cast<std::size_t>(k) / 8);
        }
        // A sliver the grid left (a crossing a hair from a grid point) has a
        // normal that means nothing: it is in the plane if its corners are.
        const double tiny = 2.0 * (0.05 * h) * (0.05 * h);
        const auto coplanar = [&](const DV3& n0, double d0, std::vector<int>* members) {
            double inA = 0.0;
            for (std::size_t i = 0; i < ts.size(); ++i) {
                const glm::ivec3& tr = m.tris[static_cast<std::size_t>(ts[i])];
                if (area[i] > tiny && glm::dot(triN(tr) / area[i], n0) < 1.0 - 1e-7) continue;
                bool on = true;
                for (int k = 0; k < 3; ++k)
                    if (std::abs(glm::dot(n0, P[static_cast<std::size_t>(tr[k])]) - d0) > planeTol) on = false;
                if (!on) continue;
                if (members) members->push_back(ts[i]);
                inA += area[i];
            }
            return inA;
        };
        double bestA = 0.0;
        DV3 n0(0.0);
        double d0 = 0.0;
        for (std::size_t c : cand) {
            if (!(area[c] > tiny)) continue;
            const glm::ivec3& tr = m.tris[static_cast<std::size_t>(ts[c])];
            const DV3 n = triN(tr) / area[c];
            const double d = glm::dot(n, P[static_cast<std::size_t>(tr.x)]);
            const double a = coplanar(n, d, nullptr);
            if (a > bestA) { bestA = a; n0 = n; d0 = d; }
            if (bestA > 0.95 * all) break;
        }
        if (bestA < 0.9 * all) continue;
        Face f;
        f.tag = tag;
        f.n = n0;
        coplanar(n0, d0, &f.members);
        if (f.members.size() < 4) continue;
        const DV3 ref = std::abs(n0.x) < 0.8 ? DV3(1, 0, 0) : DV3(0, 1, 0);
        f.u = glm::normalize(glm::cross(ref, n0));
        f.v = glm::cross(n0, f.u);
        for (int t : f.members) faceOf[static_cast<std::size_t>(t)] = static_cast<int>(faces.size());
        faces.push_back(std::move(f));
    }
    if (faces.empty()) return;

    // Which triangles round each corner.
    std::vector<std::vector<int>> vt(static_cast<std::size_t>(nv));
    for (int t = 0; t < nt; ++t)
        for (int k = 0; k < 3; ++k) vt[static_cast<std::size_t>(m.tris[static_cast<std::size_t>(t)][k])].push_back(t);

    std::vector<char> keepCorner(static_cast<std::size_t>(nv), 1);
    // Rounds until one goes through with nothing changed: a face that gave up
    // (or gave up triangles) keeps corners its neighbours had dropped.
    bool settled = false;
    for (int round = 0; round < 8 && !settled; ++round) {
        // A corner may go when every triangle round it is in a flat face being
        // filled and there are exactly two such faces: a crease of two planes.
        std::fill(keepCorner.begin(), keepCorner.end(), 1);
        for (int v = 0; v < nv; ++v) {
            int fa = -1, fb = -1;
            bool flat = !vt[static_cast<std::size_t>(v)].empty();
            for (int t : vt[static_cast<std::size_t>(v)]) {
                const int f = faceOf[static_cast<std::size_t>(t)];
                if (f < 0 || !faces[static_cast<std::size_t>(f)].ok) { flat = false; break; }
                if (fa < 0 || fa == f) fa = f;
                else if (fb < 0 || fb == f) fb = f;
                else { flat = false; break; }
            }
            if (flat && fb >= 0) keepCorner[static_cast<std::size_t>(v)] = 0;
        }
        std::atomic<bool> anyFailed{false};
        parallelFor(static_cast<int>(faces.size()), threads, [&](int fa0, int fb0) {
        for (int fi = fa0; fi < fb0; ++fi) {
            Face& f = faces[static_cast<std::size_t>(fi)];
            bool failed = false;
            struct Flag {
                bool& f;
                std::atomic<bool>& any;
                ~Flag() { if (f) any = true; }
            } flag{failed, anyFailed};
            if (!f.ok) continue;
            f.tris.clear();
            // The outline: edges of the face's triangles whose way back is not.
            // A corner the outline runs through twice (two loops touching, a
            // bevel's triangle poking in) is left to its old triangles: the face
            // gives up the triangles round it and tries again.
            const auto key = [](int a, int b) {
                return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) << 32) | static_cast<std::uint32_t>(b);
            };
            (void)key;
            std::unordered_map<int, int> next;
            bool pinch = false;
            // The triangle across edge a-b of t (closed manifold: exactly one).
            const auto across = [&](int t, int a, int b) {
                for (int o : vt[static_cast<std::size_t>(a)]) {
                    if (o == t) continue;
                    const glm::ivec3& q = m.tris[static_cast<std::size_t>(o)];
                    if (q.x == b || q.y == b || q.z == b) return o;
                }
                return -1;
            };
            for (int shrink = 0; shrink < 6; ++shrink) {
                next.clear();
                std::unordered_set<int> pinched;
                for (int t : f.members)
                    for (int k = 0; k < 3; ++k) {
                        const int a = m.tris[static_cast<std::size_t>(t)][k], b = m.tris[static_cast<std::size_t>(t)][(k + 1) % 3];
                        const int o = across(t, a, b);
                        if (o >= 0 && faceOf[static_cast<std::size_t>(o)] == fi) continue;
                        if (!next.emplace(a, b).second) pinched.insert(a);
                    }
                pinch = !pinched.empty();
                if (!pinch) break;
                std::vector<int> keep;
                for (int t : f.members) {
                    const glm::ivec3& tr = m.tris[static_cast<std::size_t>(t)];
                    if (pinched.count(tr.x) || pinched.count(tr.y) || pinched.count(tr.z)) faceOf[static_cast<std::size_t>(t)] = -1;
                    else keep.push_back(t);
                }
                f.members = std::move(keep);
                failed = true;   // the corners round those triangles stay: another round
            }
            if (pinch || next.empty()) { f.ok = false; failed = true; continue; }
            std::vector<std::vector<int>> loops;
            {
                std::unordered_set<int> seen;
                for (const auto& [a0, b0] : next) {
                    if (seen.count(a0)) continue;
                    std::vector<int> loop;
                    int a = a0;
                    bool closed = false;
                    for (std::size_t guard = 0; guard <= next.size(); ++guard) {
                        if (seen.count(a)) { closed = a == a0; break; }
                        seen.insert(a);
                        loop.push_back(a);
                        const auto it = next.find(a);
                        if (it == next.end()) break;
                        a = it->second;
                    }
                    if (!closed) { pinch = true; break; }
                    loops.push_back(std::move(loop));
                }
            }
            if (pinch) { f.ok = false; failed = true; continue; }
            const auto at2 = [&](int id) {
                const DV3& p = P[static_cast<std::size_t>(id)];
                return DV2(glm::dot(p, f.u), glm::dot(p, f.v));
            };
            // Kept: the corners that stay and do not lie on a straight run
            // (the fill would drop those) -- the runs put back afterwards.
            std::vector<std::vector<int>> kept;
            std::map<std::pair<int, int>, std::vector<int>> between;
            for (const std::vector<int>& loop : loops) {
                std::vector<int> stay;
                for (int v : loop)
                    if (keepCorner[static_cast<std::size_t>(v)]) stay.push_back(v);
                std::vector<int> k = stay;
                for (bool again = true; again && k.size() >= 3;) {
                    again = false;
                    for (std::size_t i = 0; i < k.size() && k.size() >= 3; ++i) {
                        const DV2 a = at2(k[(i + k.size() - 1) % k.size()]), b = at2(k[i]), c = at2(k[(i + 1) % k.size()]);
                        const double cr = (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x);
                        const double span = glm::length(c - a);
                        // PolyFill's own measure of straight (SolidBuild's region()).
                        if (b == c || std::abs(cr) < 1e-9 || span <= 0.0 || std::abs(cr) / span < 1e-5) {
                            k.erase(k.begin() + static_cast<std::ptrdiff_t>(i));
                            again = true;
                            break;
                        }
                    }
                }
                if (k.size() < 3) continue;
                const std::size_t n = stay.size();
                std::size_t first = 0;
                while (stay[first] != k.front()) ++first;
                std::vector<int> run;
                int from = k.front();
                std::unordered_set<int> inK(k.begin(), k.end());
                for (std::size_t s = 1; s <= n; ++s) {
                    const int v = stay[(first + s) % n];
                    if (inK.count(v)) {
                        if (!run.empty()) between[{from, v}] = run;
                        run.clear();
                        from = v;
                    } else {
                        run.push_back(v);
                    }
                }
                kept.push_back(std::move(k));
            }
            if (kept.empty()) { f.ok = false; failed = true; continue; }
            std::vector<std::vector<polyfill::DV>> outlines;
            for (const std::vector<int>& k : kept) {
                outlines.emplace_back();
                for (int v : k) outlines.back().push_back(at2(v));
            }
            polyfill::Fill fill;
            if (!polyfill::fill(outlines, fill, true) || fill.loops.size() != kept.size()) {
               
                f.ok = false;
                failed = true;
                continue;
            }
            std::vector<int> id(fill.points.size(), -1);
            bool lost = false;
            for (std::size_t l = 0; l < kept.size() && !lost; ++l) {
                if (fill.loops[l].size() != kept[l].size()) { lost = true; break; }
                for (int pi : fill.loops[l]) {
                    const DV2 p = fill.points[static_cast<std::size_t>(pi)];
                    double best = 1e-6 * std::max(1.0, glm::length(p));
                    for (int v : kept[l]) {
                        const double d = glm::length(at2(v) - p);
                        if (d < best) {
                            best = d;
                            id[static_cast<std::size_t>(pi)] = v;
                        }
                    }
                    if (id[static_cast<std::size_t>(pi)] < 0) { lost = true; break; }
                }
            }
            if (lost) { f.ok = false; failed = true; continue; }
            std::vector<glm::ivec3> tris;
            for (const glm::ivec3& t : fill.tris) {
                glm::ivec3 q(id[static_cast<std::size_t>(t.x)], id[static_cast<std::size_t>(t.y)], id[static_cast<std::size_t>(t.z)]);
                // Facing the face's way.
                if (glm::dot(triN(q), f.n) < 0.0) std::swap(q.y, q.z);
                tris.push_back(q);
            }
            // The runs back into the edges they lie along: a fan from the
            // opposite corner.
            for (std::size_t i = 0; i < tris.size(); ++i) {
                for (int k = 0; k < 3; ++k) {
                    const int a = tris[i][k], b = tris[i][(k + 1) % 3], c = tris[i][(k + 2) % 3];
                    const auto it = between.find({a, b});
                    if (it == between.end()) continue;
                    std::vector<int> chain{a};
                    chain.insert(chain.end(), it->second.begin(), it->second.end());
                    chain.push_back(b);
                    between.erase(it);
                    tris[i] = {chain[0], chain[1], c};
                    for (std::size_t j = 1; j + 1 < chain.size(); ++j) tris.push_back({chain[j], chain[j + 1], c});
                    --i;   // look at this one again: its other edges may carry runs too
                    break;
                }
            }
            if (!between.empty()) { f.ok = false; failed = true; continue; }
            // Every piece facing the face's way, none flat: else the old triangles stay.
            bool sound = true;
            for (const glm::ivec3& t : tris) {
                const DV3 nn = triN(t);
                const double l = glm::length(nn);
                if (!(l > 1e-12) || glm::dot(nn / l, f.n) < 0.99) { sound = false; break; }
            }
            if (!sound) { f.ok = false; failed = true; continue; }
            f.tris = std::move(tris);
        }
        });
        settled = !anyFailed.load();
    }
    if (!settled) return;   // leave the grid's triangles as they are

    std::vector<glm::ivec3> tris;
    std::vector<Tag> tags;
    tris.reserve(static_cast<std::size_t>(nt));
    for (int t = 0; t < nt; ++t) {
        const int f = faceOf[static_cast<std::size_t>(t)];
        if (f >= 0 && faces[static_cast<std::size_t>(f)].ok) continue;
        tris.push_back(m.tris[static_cast<std::size_t>(t)]);
        tags.push_back(m.tags[static_cast<std::size_t>(t)]);
    }
    for (std::size_t fi = 0; fi < faces.size(); ++fi) {
        const Face& f = faces[fi];
        if (!f.ok) continue;
        for (const glm::ivec3& t : f.tris) {
            tris.push_back(t);
            tags.push_back(f.tag);
        }
    }
    // Whatever went wrong somewhere: nothing changed is better than a hole.
    {
        SolidMesh probe;
        probe.tris = tris;
        if (!closedManifold(probe)) return;
    }
    m.tris = std::move(tris);
    m.tags = std::move(tags);
    std::vector<int> remap(static_cast<std::size_t>(nv), -1);
    std::vector<DV3> verts;
    for (glm::ivec3& t : m.tris)
        for (int k = 0; k < 3; ++k) {
            int& r = remap[static_cast<std::size_t>(t[k])];
            if (r < 0) {
                r = static_cast<int>(verts.size());
                verts.push_back(P[static_cast<std::size_t>(t[k])]);
            }
            t[k] = r;
        }
    m.verts = std::move(verts);
}

} // namespace

namespace {

// At most this many neighbours round a corner while simplifying (see check).
constexpr int kMaxRing = 24;

// A handful of ints, each once: a corner's neighbours, its faces.
template <typename T, int N>
struct Small {
    T   v[N];
    int n = 0;
    bool full = false;
    bool has(T x) const {
        for (int i = 0; i < n; ++i)
            if (v[i] == x) return true;
        return false;
    }
    void add(T x) {
        if (has(x)) return;
        if (n < N) v[n++] = x;
        else full = true;
    }
};

// The collapses (see simplify()); corners marked in `locked` never move.
void collapse(SolidMesh& m, double tol, const std::vector<char>* locked) {
    if (!(tol > 0.0) || m.tris.empty()) return;
    const int nv = static_cast<int>(m.verts.size());
    const int nt = static_cast<int>(m.tris.size());
    std::vector<glm::ivec3>& T = m.tris;
    const std::vector<DV3>& P = m.verts;
    if (m.tags.size() != T.size()) m.tags.assign(T.size(), kNoTag);
    const std::vector<Tag>& tag = m.tags;
    std::vector<char> dead(static_cast<std::size_t>(nt), 0);
    std::vector<std::vector<int>> vt(static_cast<std::size_t>(nv));
    for (int t = 0; t < nt; ++t)
        for (int k = 0; k < 3; ++k) vt[static_cast<std::size_t>(T[static_cast<std::size_t>(t)][k])].push_back(t);

    const auto normalOf = [&](const glm::ivec3& t, double* area) {
        const DV3 n = glm::cross(P[static_cast<std::size_t>(t.y)] - P[static_cast<std::size_t>(t.x)],
                                 P[static_cast<std::size_t>(t.z)] - P[static_cast<std::size_t>(t.x)]);
        const double l = glm::length(n);
        if (area) *area = 0.5 * l;
        return l > 0.0 ? n / l : DV3(0.0);
    };
    std::vector<Quadric> Q(static_cast<std::size_t>(nv));
    for (int t = 0; t < nt; ++t) {
        double area = 0.0;
        const DV3 n = normalOf(T[static_cast<std::size_t>(t)], &area);
        if (!(area > 0.0)) continue;
        const double d = -glm::dot(n, P[static_cast<std::size_t>(T[static_cast<std::size_t>(t)].x)]);
        for (int k = 0; k < 3; ++k) Q[static_cast<std::size_t>(T[static_cast<std::size_t>(t)][k])].addPlane(n, d, area);
    }
    const auto has = [](const glm::ivec3& t, int v) { return t.x == v || t.y == v || t.z == v; };
    const auto isLocked = [&](int v) { return locked && (*locked)[static_cast<std::size_t>(v)]; };

    std::vector<std::uint32_t> version(static_cast<std::size_t>(nv), 0);
    struct Cand {
        double cost;
        int u, v;
        std::uint32_t vu, vv;
        bool operator<(const Cand& o) const { return cost > o.cost; }
    };
    std::priority_queue<Cand> heap;
    const double tol2 = tol * tol;

    // Can u move onto v? Its cost when it can, -1 when not.
    const auto check = [&](int u, int v) -> double {
        if (isLocked(u)) return -1.0;
        Small<int, kMaxRing> nu, nvv;
        Small<Tag, 4> gu, gv;
        int onEdge[2] = {-1, -1}, ne = 0, liveU = 0;
        for (int t : vt[static_cast<std::size_t>(u)]) {
            if (dead[static_cast<std::size_t>(t)]) continue;
            ++liveU;
            const glm::ivec3& tr = T[static_cast<std::size_t>(t)];
            gu.add(tag[static_cast<std::size_t>(t)]);
            for (int k = 0; k < 3; ++k)
                if (tr[k] != u) nu.add(tr[k]);
            if (has(tr, v)) {
                if (ne < 2) onEdge[ne] = t;
                ++ne;
            }
        }
        if (ne != 2 || nu.full || gu.full) return -1.0;
        // Faces: inside one face u may move anywhere on it; on the border of
        // two only along that border; a corner of three or more stays.
        if (gu.n >= 3) return -1.0;
        if (gu.n == 2 && tag[static_cast<std::size_t>(onEdge[0])] == tag[static_cast<std::size_t>(onEdge[1])]) return -1.0;
        for (int t : vt[static_cast<std::size_t>(v)]) {
            if (dead[static_cast<std::size_t>(t)]) continue;
            const glm::ivec3& tr = T[static_cast<std::size_t>(t)];
            gv.add(tag[static_cast<std::size_t>(t)]);
            for (int k = 0; k < 3; ++k)
                if (tr[k] != v) nvv.add(tr[k]);
        }
        if (nvv.full) return -1.0;
        for (int i = 0; i < gu.n; ++i)
            if (!gv.has(gu.v[i])) return -1.0;
        // The link condition: an edge shares exactly two neighbours with its
        // ends; more, and the collapse pinches the surface into a fin.
        int common = 0;
        for (int i = 0; i < nu.n; ++i) common += nvv.has(nu.v[i]);
        if (common != 2) return -1.0;
        // No fans: a corner that swallowed its neighbours makes slivers.
        if (nu.n + nvv.n - 4 > kMaxRing - 2) return -1.0;
        Quadric q = Q[static_cast<std::size_t>(u)];
        q.add(Q[static_cast<std::size_t>(v)]);
        const double cost = q.mean(P[static_cast<std::size_t>(v)]);
        if (cost > tol2) return -1.0;
        // No triangle may turn over, and where u was must stay near.
        for (int t : vt[static_cast<std::size_t>(u)]) {
            if (dead[static_cast<std::size_t>(t)]) continue;
            const glm::ivec3& tr = T[static_cast<std::size_t>(t)];
            if (has(tr, v)) continue;
            glm::ivec3 moved = tr;
            for (int k = 0; k < 3; ++k)
                if (moved[k] == u) moved[k] = v;
            double a0 = 0.0, a1 = 0.0;
            const DV3 n0 = normalOf(tr, &a0), n1 = normalOf(moved, &a1);
            if (!(a1 > 1e-14) || glm::dot(n0, n1) < 0.5) return -1.0;
            if (std::abs(glm::dot(n1, P[static_cast<std::size_t>(u)] - P[static_cast<std::size_t>(v)])) > tol) return -1.0;
        }
        (void)liveU;
        return cost;
    };
    // Candidates go in on their cost alone, the cheaper way round; whether a
    // collapse may be made is asked when one comes out.
    const auto qcost = [&](int u, int v) {
        Quadric q = Q[static_cast<std::size_t>(u)];
        q.add(Q[static_cast<std::size_t>(v)]);
        const DV3 d = P[static_cast<std::size_t>(u)] - P[static_cast<std::size_t>(v)];
        // Ties (every edge of a flat patch costs nothing): the shortest first,
        // so it thins out evenly instead of round one corner.
        return q.mean(P[static_cast<std::size_t>(v)]) + 1e-9 * glm::dot(d, d);
    };
    const auto push = [&](int a, int b) {
        double ab = isLocked(a) ? 1e300 : qcost(a, b), ba = isLocked(b) ? 1e300 : qcost(b, a);
        const bool fwd = ab <= ba;
        const double c = fwd ? ab : ba;
        if (c > tol2 + 1e-6) return;
        const int u = fwd ? a : b, v = fwd ? b : a;
        heap.push({c, u, v, version[static_cast<std::size_t>(u)], version[static_cast<std::size_t>(v)]});
    };
    const auto doCollapse = [&](int u, int v) {
        for (int t : vt[static_cast<std::size_t>(u)]) {
            if (dead[static_cast<std::size_t>(t)]) continue;
            glm::ivec3& tr = T[static_cast<std::size_t>(t)];
            if (has(tr, v)) { dead[static_cast<std::size_t>(t)] = 1; continue; }
            for (int k = 0; k < 3; ++k)
                if (tr[k] == u) tr[k] = v;
            vt[static_cast<std::size_t>(v)].push_back(t);
        }
        vt[static_cast<std::size_t>(u)].clear();
        Q[static_cast<std::size_t>(v)].add(Q[static_cast<std::size_t>(u)]);
        ++version[static_cast<std::size_t>(u)];
        ++version[static_cast<std::size_t>(v)];
        std::vector<int>& lv = vt[static_cast<std::size_t>(v)];
        lv.erase(std::remove_if(lv.begin(), lv.end(), [&](int t) { return dead[static_cast<std::size_t>(t)] != 0; }),
                 lv.end());
        Small<int, 64> nb;
        for (int t : lv)
            for (int k = 0; k < 3; ++k)
                if (T[static_cast<std::size_t>(t)][k] != v) nb.add(T[static_cast<std::size_t>(t)][k]);
        for (int i = 0; i < nb.n; ++i) push(v, nb.v[i]);
    };

    // Two passes: an edge a collapse made possible next to it is only found by
    // the pass after.
    for (int pass = 0; pass < 2; ++pass) {
        heap = {};
        for (int t = 0; t < nt; ++t) {
            if (dead[static_cast<std::size_t>(t)]) continue;
            const glm::ivec3& tr = T[static_cast<std::size_t>(t)];
            for (int k = 0; k < 3; ++k) {
                const int a = tr[k], b = tr[(k + 1) % 3];
                if (a < b) push(a, b);   // each edge once (its other triangle has it b -> a)
            }
        }
        int collapsed = 0;
        while (!heap.empty()) {
            const Cand c = heap.top();
            heap.pop();
            if (version[static_cast<std::size_t>(c.u)] != c.vu || version[static_cast<std::size_t>(c.v)] != c.vv) continue;
            if (check(c.u, c.v) >= 0.0) doCollapse(c.u, c.v);
            else if (check(c.v, c.u) >= 0.0) doCollapse(c.v, c.u);
            else continue;
            ++collapsed;
        }
        if (collapsed == 0) break;
    }

    std::vector<glm::ivec3> tris;
    std::vector<Tag> tags;
    tris.reserve(static_cast<std::size_t>(nt));
    for (int t = 0; t < nt; ++t)
        if (!dead[static_cast<std::size_t>(t)]) {
            tris.push_back(T[static_cast<std::size_t>(t)]);
            tags.push_back(m.tags[static_cast<std::size_t>(t)]);
        }
    m.tris = std::move(tris);
    m.tags = std::move(tags);
}

// Drop the corners nothing uses any more.
void compact(SolidMesh& m) {
    std::vector<int> remap(m.verts.size(), -1);
    std::vector<DV3> verts;
    verts.reserve(m.verts.size());
    for (glm::ivec3& t : m.tris)
        for (int k = 0; k < 3; ++k) {
            int& r = remap[static_cast<std::size_t>(t[k])];
            if (r < 0) {
                r = static_cast<int>(verts.size());
                verts.push_back(m.verts[static_cast<std::size_t>(t[k])]);
            }
            t[k] = r;
        }
    m.verts = std::move(verts);
}

} // namespace

void simplify(SolidMesh& m, double tol) {
    if (!(tol > 0.0) || m.tris.empty()) return;
    const int threads = std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1);
    // Big meshes in pieces at once: the surface cut by a grid of boxes, each
    // piece simplified on its own thread with the corners it shares with
    // another piece held still, then the whole -- by then a fraction of the
    // size -- once more to close the seams.
    constexpr std::size_t kPiece = 60000;
    if (m.tris.size() > 2 * kPiece && threads > 1) {
        DV3 lo(1e300), hi(-1e300);
        for (const DV3& p : m.verts) {
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        }
        const DV3 size = glm::max(hi - lo, DV3(1e-9));
        const double pieces = static_cast<double>(m.tris.size()) / kPiece;
        // Boxes about as many as the pieces wanted, on the surface's own scale.
        const double area = m.area();
        const double side = std::max(std::sqrt(area / pieces), 1e-6);
        const glm::ivec3 n = glm::max(glm::ivec3(glm::ceil(size / side)), glm::ivec3(1));
        const auto pieceOf = [&](const DV3& p) {
            const glm::ivec3 c = glm::clamp(glm::ivec3((p - lo) / side), glm::ivec3(0), n - 1);
            return (c.z * n.y + c.y) * n.x + c.x;
        };
        const int np = n.x * n.y * n.z;
        std::vector<std::vector<int>> trisOf(static_cast<std::size_t>(np));
        std::vector<int> owner(m.verts.size(), -1);
        std::vector<char> shared(m.verts.size(), 0);
        for (std::size_t t = 0; t < m.tris.size(); ++t) {
            const glm::ivec3& tr = m.tris[t];
            const int pc = pieceOf((m.verts[static_cast<std::size_t>(tr.x)] + m.verts[static_cast<std::size_t>(tr.y)] +
                                    m.verts[static_cast<std::size_t>(tr.z)]) / 3.0);
            trisOf[static_cast<std::size_t>(pc)].push_back(static_cast<int>(t));
            for (int k = 0; k < 3; ++k) {
                int& o = owner[static_cast<std::size_t>(tr[k])];
                if (o < 0) o = pc;
                else if (o != pc) shared[static_cast<std::size_t>(tr[k])] = 1;
            }
        }
        std::vector<SolidMesh> parts(static_cast<std::size_t>(np));
        std::vector<std::vector<int>> globalOf(static_cast<std::size_t>(np));
        parallelFor(np, threads, [&](int a, int b) {
            for (int pc = a; pc < b; ++pc) {
                const std::vector<int>& ts = trisOf[static_cast<std::size_t>(pc)];
                if (ts.empty()) continue;
                SolidMesh& sm = parts[static_cast<std::size_t>(pc)];
                std::vector<int>& g = globalOf[static_cast<std::size_t>(pc)];
                std::unordered_map<int, int> local;
                std::vector<char> lock;
                for (int t : ts) {
                    glm::ivec3 tr = m.tris[static_cast<std::size_t>(t)];
                    for (int k = 0; k < 3; ++k) {
                        const auto [it, fresh] = local.emplace(tr[k], static_cast<int>(sm.verts.size()));
                        if (fresh) {
                            sm.verts.push_back(m.verts[static_cast<std::size_t>(tr[k])]);
                            g.push_back(tr[k]);
                            lock.push_back(shared[static_cast<std::size_t>(tr[k])]);
                        }
                        tr[k] = it->second;
                    }
                    sm.tris.push_back(tr);
                    sm.tags.push_back(m.tags[static_cast<std::size_t>(t)]);
                }
                collapse(sm, 0.7 * tol, &lock);
            }
        });
        std::vector<glm::ivec3> tris;
        std::vector<Tag> tags;
        for (int pc = 0; pc < np; ++pc) {
            const SolidMesh& sm = parts[static_cast<std::size_t>(pc)];
            const std::vector<int>& g = globalOf[static_cast<std::size_t>(pc)];
            for (std::size_t t = 0; t < sm.tris.size(); ++t) {
                const glm::ivec3& tr = sm.tris[t];
                tris.emplace_back(g[static_cast<std::size_t>(tr.x)], g[static_cast<std::size_t>(tr.y)], g[static_cast<std::size_t>(tr.z)]);
                tags.push_back(sm.tags[t]);
            }
        }
        m.tris = std::move(tris);
        m.tags = std::move(tags);
        compact(m);
        collapse(m, 0.7 * tol, nullptr);
    } else {
        collapse(m, tol, nullptr);
    }
    compact(m);
}

double SolidMesh::volume() const {
    double v = 0.0;
    for (const glm::ivec3& t : tris)
        v += glm::dot(verts[static_cast<std::size_t>(t.x)],
                      glm::cross(verts[static_cast<std::size_t>(t.y)], verts[static_cast<std::size_t>(t.z)]));
    return v / 6.0;
}

double SolidMesh::area() const {
    double a = 0.0;
    for (const glm::ivec3& t : tris)
        a += 0.5 * glm::length(glm::cross(verts[static_cast<std::size_t>(t.y)] - verts[static_cast<std::size_t>(t.x)],
                                          verts[static_cast<std::size_t>(t.z)] - verts[static_cast<std::size_t>(t.x)]));
    return a;
}

bool closedManifold(const SolidMesh& m, std::string* why) {
    std::unordered_map<std::uint64_t, int> count;
    count.reserve(m.tris.size() * 3);
    for (const glm::ivec3& t : m.tris)
        for (int k = 0; k < 3; ++k) {
            const int a = t[k], b = t[(k + 1) % 3];
            if (a == b) {
                if (why) *why = "a triangle with a repeated corner";
                return false;
            }
            const std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) << 32) |
                                      static_cast<std::uint32_t>(b);
            if (++count[key] > 1) {
                if (why) *why = "an edge walked the same way twice";
                return false;
            }
        }
    for (const auto& [key, n] : count) {
        const std::uint64_t rev = (key << 32) | (key >> 32);
        if (!count.count(rev)) {
            if (why) *why = "an edge with one triangle (a hole)";
            return false;
        }
    }
    return true;
}

double cellFor(const DV3& lo, const DV3& hi, int across, double finest) {
    const DV3 s = hi - lo;
    const double longest = std::max({s.x, s.y, s.z, 1e-3});
    return std::max(finest, longest / std::max(across, 8));
}

bool meshSolid(const Program& prog, int root, const MeshOptions& opt, SolidMesh& out, std::string& err) {
    out = SolidMesh{};
    if (!prog.valid(root)) { err = "there is no solid"; return false; }
    const Node& rn = prog.nodes[static_cast<std::size_t>(root)];
    const DV3 lo = rn.lo, hi = rn.hi;
    if (!(hi.x > lo.x && hi.y > lo.y && hi.z > lo.z) || !std::isfinite(hi.x - lo.x)) {
        err = "the solid is empty";
        return false;
    }
    Grid g;
    g.h = opt.cell > 0.0 ? opt.cell : 0.5;
    const DV3 size = hi - lo;
    for (int a = 0; a < 3; ++a) {
        g.n[a] = static_cast<int>(std::ceil(size[a] / g.h)) + 5;
        if (g.n[a] - 1 > opt.maxCells) {
            err = "too fine: " + std::to_string(g.n[a] - 1) + " cells across, at most " + std::to_string(opt.maxCells);
            return false;
        }
        g.nb[a] = (g.n[a] - 1 + kBlock - 1) / kBlock;
    }
    const DV3 span = DV3(g.n[0] - 1, g.n[1] - 1, g.n[2] - 1) * g.h;
    // Off the round numbers: a face at x = 0 or z = 10 would otherwise lie
    // exactly on a layer of grid points, where every crossing sits at an end of
    // its edge and is nudged a hundredth of a cell out -- a part measurably too
    // big. Snapped to the cell, then a fraction of one aside.
    g.origin = glm::floor((0.5 * (lo + hi) - 0.5 * span) / g.h) * g.h + DV3(0.3183, 0.2719, 0.2357) * g.h;
    const int threads = opt.threads > 0 ? opt.threads
                                        : std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1);
    const auto cancelled = [&] { return opt.cancel && opt.cancel->load(); };
    // CAD_TIMING=1: where the time goes, on stderr.
    static const bool timing = std::getenv("CAD_TIMING") != nullptr;
    auto stamp = std::chrono::steady_clock::now();
    const auto phase = [&](const char* what, std::size_t n) {
        if (!timing) return;
        if (std::getenv("CAD_CHECK")) {
            std::string why;
            if (!out.tris.empty() && !closedManifold(out, &why)) std::fprintf(stderr, "  [cad mesh] after %s: %s\n", what, why.c_str());
        }
        const auto now = std::chrono::steady_clock::now();
        std::fprintf(stderr, "  [cad mesh] %-10s %8.1f ms  (%zu)\n", what,
                     std::chrono::duration<double, std::milli>(now - stamp).count(), n);
        stamp = now;
    };

    // Which blocks the surface may run through: a group of blocks first, then
    // the blocks of the groups near it.
    const std::size_t nBlocks = static_cast<std::size_t>(g.nb[0]) * static_cast<std::size_t>(g.nb[1]) *
                                static_cast<std::size_t>(g.nb[2]);
    std::vector<std::uint8_t> state(nBlocks, kOut);
    const double blockR = 0.5 * std::sqrt(3.0) * kBlock * g.h;
    const auto blockCentre = [&](int bx, int by, int bz) {
        return g.origin + (DV3(bx, by, bz) * static_cast<double>(kBlock) + DV3(0.5 * kBlock)) * g.h;
    };
    const int ns[3] = {(g.nb[0] + kSuper - 1) / kSuper, (g.nb[1] + kSuper - 1) / kSuper, (g.nb[2] + kSuper - 1) / kSuper};
    const int nSuper = ns[0] * ns[1] * ns[2];
    const double superR = blockR * kSuper;
    parallelFor(nSuper, threads, [&](int a, int b) {
        for (int s = a; s < b; ++s) {
            if (cancelled()) return;
            const int sx = s % ns[0], sy = (s / ns[0]) % ns[1], sz = s / (ns[0] * ns[1]);
            const DV3 c = g.origin + (DV3(sx, sy, sz) * static_cast<double>(kSuper * kBlock) +
                                      DV3(0.5 * kSuper * kBlock)) * g.h;
            const double d = prog.eval(root, c);
            const bool near = std::abs(d) <= 1.5 * superR + g.h;
            for (int bz = sz * kSuper; bz < std::min(g.nb[2], (sz + 1) * kSuper); ++bz)
                for (int by = sy * kSuper; by < std::min(g.nb[1], (sy + 1) * kSuper); ++by)
                    for (int bx = sx * kSuper; bx < std::min(g.nb[0], (sx + 1) * kSuper); ++bx) {
                        std::uint8_t st;
                        if (!near) st = d <= 0.0 ? kIn : kOut;
                        else {
                            const double db = prog.eval(root, blockCentre(bx, by, bz));
                            st = std::abs(db) <= 1.5 * blockR + g.h ? kActive : (db <= 0.0 ? kIn : kOut);
                        }
                        state[static_cast<std::size_t>(g.blockIndex(bx, by, bz))] = st;
                    }
        }
    });
    if (cancelled()) { err = "cancelled"; return false; }
    phase("classify", nBlocks);

    // Mesh the active blocks; a block that finds the surface crossing into a
    // skipped neighbour wakes it, round after round until none does.
    std::vector<std::pair<std::uint64_t, DV3>> allVerts;
    std::vector<std::array<std::uint64_t, 3>> allTris;
    std::vector<int> todo;
    for (std::size_t i = 0; i < nBlocks; ++i)
        if (state[i] == kActive) todo.push_back(static_cast<int>(i));
    for (int round = 0; !todo.empty() && round < 64; ++round) {
        std::vector<BlockOut> res(todo.size());
        parallelFor(static_cast<int>(todo.size()), threads, [&](int a, int b) {
            for (int i = a; i < b; ++i) {
                if (cancelled()) return;
                const int bi = todo[static_cast<std::size_t>(i)];
                meshBlock(prog, root, g, bi % g.nb[0], (bi / g.nb[0]) % g.nb[1], bi / (g.nb[0] * g.nb[1]),
                          res[static_cast<std::size_t>(i)]);
            }
        });
        if (cancelled()) { err = "cancelled"; return false; }
        std::vector<int> woken;
        for (std::size_t i = 0; i < todo.size(); ++i) {
            const int bi = todo[i];
            state[static_cast<std::size_t>(bi)] = kDone;
            const int bx = bi % g.nb[0], by = (bi / g.nb[0]) % g.nb[1], bz = bi / (g.nb[0] * g.nb[1]);
            const BlockOut& r = res[i];
            const int d[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
            for (int f = 0; f < 6; ++f) {
                const int x = bx + d[f][0], y = by + d[f][1], z = bz + d[f][2];
                if (x < 0 || y < 0 || z < 0 || x >= g.nb[0] || y >= g.nb[1] || z >= g.nb[2]) continue;
                std::uint8_t& st = state[static_cast<std::size_t>(g.blockIndex(x, y, z))];
                if (st != kIn && st != kOut) continue;
                const bool clash = (st == kIn && r.out[static_cast<std::size_t>(f)]) ||
                                   (st == kOut && r.in[static_cast<std::size_t>(f)]);
                if (clash) {
                    st = kActive;
                    woken.push_back(g.blockIndex(x, y, z));
                }
            }
            allVerts.insert(allVerts.end(), r.verts.begin(), r.verts.end());
            allTris.insert(allTris.end(), r.tris.begin(), r.tris.end());
        }
        todo = std::move(woken);
    }

    // One corner per grid edge, however many blocks found it.
    std::sort(allVerts.begin(), allVerts.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    allVerts.erase(std::unique(allVerts.begin(), allVerts.end(),
                               [](const auto& a, const auto& b) { return a.first == b.first; }),
                   allVerts.end());
    out.verts.reserve(allVerts.size());
    for (const auto& [k, p] : allVerts) out.verts.push_back(p);
    const auto indexOf = [&](std::uint64_t key) {
        const auto it = std::lower_bound(allVerts.begin(), allVerts.end(), key,
                                         [](const auto& a, std::uint64_t k) { return a.first < k; });
        return static_cast<int>(it - allVerts.begin());
    };
    out.tris.reserve(allTris.size());
    for (const auto& t : allTris) out.tris.emplace_back(indexOf(t[0]), indexOf(t[1]), indexOf(t[2]));
    allTris.clear();
    allTris.shrink_to_fit();
    phase("blocks", out.tris.size());
    if (out.tris.empty()) {
        err = "nothing inside it at this spacing (is it thinner than a cell?)";
        return false;
    }

    if (opt.sharpen) sharpen(prog, root, g.h, threads, out);
    phase("sharpen", out.tris.size());
    if (cancelled()) { err = "cancelled"; return false; }

    out.tags.assign(out.tris.size(), kNoTag);
    parallelFor(static_cast<int>(out.tris.size()), threads, [&](int a, int b) {
        for (int t = a; t < b; ++t) {
            const glm::ivec3& tr = out.tris[static_cast<std::size_t>(t)];
            const DV3& A = out.verts[static_cast<std::size_t>(tr.x)];
            const DV3& B = out.verts[static_cast<std::size_t>(tr.y)];
            const DV3& C = out.verts[static_cast<std::size_t>(tr.z)];
            // A hundredth of a cell in: whose surface it is, asked from its side.
            const DV3 nn = glm::cross(B - A, C - A);
            const double l = glm::length(nn);
            const DV3 c = (A + B + C) / 3.0 - (l > 0.0 ? nn / l : DV3(0.0)) * (0.01 * g.h);
            Tag tg = kNoTag;
            prog.eval(root, c, &tg);
            out.tags[static_cast<std::size_t>(t)] = tg;
        }
    });
    phase("tags", out.tris.size());
    if (opt.tolerance > 0.0) {
        remeshPlanar(out, g.h, threads);
        phase("flat faces", out.tris.size());
        simplify(out, opt.tolerance);
    }
    phase("simplify", out.tris.size());
    out.lo = DV3(1e300);
    out.hi = DV3(-1e300);
    for (const DV3& p : out.verts) {
        out.lo = glm::min(out.lo, p);
        out.hi = glm::max(out.hi, p);
    }
    return true;
}

} // namespace cad
