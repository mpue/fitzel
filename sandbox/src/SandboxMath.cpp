#include "SandboxMath.hpp"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>   // glm::rotate
#include <glm/gtc/quaternion.hpp>

#include "CameraPath.hpp" // catmull() -- the uniform fallback

float vhash2(float x, float z) {
    const float h = std::sin(x * 127.1f + z * 311.7f) * 43758.5453f;
    return h - std::floor(h);
}

float valNoise2(float x, float z) {
    const float xi = std::floor(x), zi = std::floor(z);
    const float xf = x - xi, zf = z - zi;
    const float u = xf * xf * (3.0f - 2.0f * xf);
    const float v = zf * zf * (3.0f - 2.0f * zf);
    const float a = vhash2(xi, zi),     b = vhash2(xi + 1.0f, zi);
    const float c = vhash2(xi, zi + 1.0f), d = vhash2(xi + 1.0f, zi + 1.0f);
    return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v;
}

namespace {
// A distance squared, `pad` metres shorter (see lineWiden). Untouched without
// one, so a line with no widening answers exactly what it always did.
float padded(float d2, float pad) {
    if (pad <= 0.0f) return d2;
    const float d = std::max(std::sqrt(d2) - pad, 0.0f);
    return d * d;
}
} // namespace

float roadDistanceSq(const std::vector<glm::vec2>& line, float x, float z) {
    if (line.size() < 2) return 1e30f;
    const glm::vec2 p(x, z);
    float best = 1e30f, pad = 0.0f;
    for (size_t i = 0; i + 1 < line.size(); ++i) {
        const glm::vec2 a = line[i], b = line[i + 1];
        if (isLineBreak(a)) pad = isLineWiden(a) ? a.y : 0.0f;
        if (isLineBreak(a) || isLineBreak(b)) continue;  // one road ends here
        const glm::vec2 ab = b - a;
        const float len2 = glm::dot(ab, ab);
        float t = len2 > 1e-8f ? glm::dot(p - a, ab) / len2 : 0.0f;
        t = glm::clamp(t, 0.0f, 1.0f);
        const glm::vec2 d = p - (a + ab * t);
        best = std::min(best, padded(glm::dot(d, d), pad));
    }
    return best;
}

std::vector<float> gradeLine(const std::vector<float>& arc, const std::vector<float>& ground,
                             float maxGrade, float round) {
    const std::size_t n = std::min(arc.size(), ground.size());
    std::vector<float> out(ground.begin(), ground.begin() + static_cast<std::ptrdiff_t>(n));
    if (n < 3 || !(maxGrade > 0.0f) || !(arc[n - 1] > arc[0])) return out;
    // On an even spacing: the rounding below keeps to the limit only where its
    // three taps are equally far apart, and a spline's samples are not (a short
    // span gets as many as a long one).
    const float total = arc[n - 1] - arc[0];
    const std::size_t m = std::clamp<std::size_t>(static_cast<std::size_t>(total / 2.0f) + 1, 3, 200000);
    const float step = total / static_cast<float>(m - 1);
    std::vector<float> h(m);
    for (std::size_t k = 0, i = 1; k < m; ++k) {
        const float s = arc[0] + step * static_cast<float>(k);
        while (i + 1 < n && arc[i] < s) ++i;
        const float span = arc[i] - arc[i - 1];
        const float t = span > 1e-6f ? glm::clamp((s - arc[i - 1]) / span, 0.0f, 1.0f) : 1.0f;
        h[k] = glm::mix(out[i - 1], out[i], t);
    }
    // The two envelopes: every cone of the limit's slope hung from the ground
    // (under it for the upper line, over it for the lower), each found in one
    // sweep each way.
    const float run = maxGrade * step;
    std::vector<float> up = h, lo = h;
    for (std::size_t k = 1; k < m; ++k) {
        up[k] = std::min(up[k], up[k - 1] + run);
        lo[k] = std::max(lo[k], lo[k - 1] - run);
    }
    for (std::size_t k = m - 1; k-- > 0;) {
        up[k] = std::min(up[k], up[k + 1] + run);
        lo[k] = std::max(lo[k], lo[k + 1] - run);
    }
    for (std::size_t k = 0; k < m; ++k) h[k] = 0.5f * (up[k] + lo[k]);
    // Rounded with [1/4, 1/2, 1/4] passes: a mean of shifted copies of a line
    // that keeps to the limit keeps to it too. `round` is the spread (sigma) in
    // metres. The ends repeat themselves, which keeps them to it as well.
    if (round > 0.0f) {
        const int passes = std::clamp(static_cast<int>(2.0f * (round / step) * (round / step)), 1, 4000);
        std::vector<float> tmp = h;
        for (int p = 0; p < passes; ++p) {
            tmp[0] = 0.75f * h[0] + 0.25f * h[1];
            tmp[m - 1] = 0.75f * h[m - 1] + 0.25f * h[m - 2];
            for (std::size_t k = 1; k + 1 < m; ++k)
                tmp[k] = 0.5f * h[k] + 0.25f * (h[k - 1] + h[k + 1]);
            std::swap(h, tmp);
        }
    }
    // Back onto the caller's samples, linearly -- which keeps to it too.
    for (std::size_t i = 0; i < n; ++i) {
        const float f = glm::clamp((arc[i] - arc[0]) / step, 0.0f, static_cast<float>(m - 1));
        const std::size_t k = std::min(static_cast<std::size_t>(f), m - 2);
        out[i] = glm::mix(h[k], h[k + 1], f - static_cast<float>(k));
    }
    return out;
}

LineIndex::LineIndex(const std::vector<glm::vec2>& line) {
    glm::vec2 lo(1e30f), hi(-1e30f);
    float pad = 0.0f;
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        const glm::vec2 a = line[i], b = line[i + 1];
        if (isLineBreak(a)) pad = isLineWiden(a) ? std::max(a.y, 0.0f) : 0.0f;
        if (isLineBreak(a) || isLineBreak(b)) continue;
        m_segs.emplace_back(a, b);
        m_pads.push_back(pad);
        m_maxPad = std::max(m_maxPad, pad);
        lo = glm::min(lo, glm::min(a, b));
        hi = glm::max(hi, glm::max(a, b));
    }
    if (m_segs.empty()) return;
    // A cell of 8 m, coarser only for a line so long that the grid would pass
    // half a million cells (a 4 km track still gets its 8 m).
    const glm::vec2 ext = hi - lo;
    m_cell   = std::max(8.0f, std::max(ext.x, ext.y) / 512.0f);
    m_origin = lo;
    m_nx = static_cast<int>(ext.x / m_cell) + 1;
    m_nz = static_cast<int>(ext.y / m_cell) + 1;
    const std::size_t cells = static_cast<std::size_t>(m_nx) * static_cast<std::size_t>(m_nz);

    // Every cell a segment passes through, found by walking it in steps no
    // longer than a cell: each step's box spans at most 2 x 2 of them. A box
    // around the whole segment would put a long diagonal in hundreds of cells
    // it never touches.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> hits;   // cell, segment
    hits.reserve(m_segs.size() * 3);
    std::vector<std::uint32_t> last(cells, UINT32_MAX);           // no repeats per cell
    const auto cellOf = [&](float v, float o, int n) {
        return std::clamp(static_cast<int>((v - o) / m_cell), 0, n - 1);
    };
    for (std::uint32_t s = 0; s < m_segs.size(); ++s) {
        const glm::vec2 a(m_segs[s].x, m_segs[s].y), b(m_segs[s].z, m_segs[s].w);
        const int steps = std::max(1, static_cast<int>(std::ceil(glm::length(b - a) / m_cell)));
        for (int k = 0; k < steps; ++k) {
            const glm::vec2 p = glm::mix(a, b, static_cast<float>(k) / steps);
            const glm::vec2 q = glm::mix(a, b, static_cast<float>(k + 1) / steps);
            const int x0 = cellOf(std::min(p.x, q.x), m_origin.x, m_nx), x1 = cellOf(std::max(p.x, q.x), m_origin.x, m_nx);
            const int z0 = cellOf(std::min(p.y, q.y), m_origin.y, m_nz), z1 = cellOf(std::max(p.y, q.y), m_origin.y, m_nz);
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) {
                    const std::uint32_t c = static_cast<std::uint32_t>(z * m_nx + x);
                    if (last[c] == s) continue;
                    last[c] = s;
                    hits.emplace_back(c, s);
                }
        }
    }
    // Counted into place, cell by cell.
    m_start.assign(cells + 1, 0);
    for (const auto& h : hits) ++m_start[h.first + 1];
    for (std::size_t c = 0; c < cells; ++c) m_start[c + 1] += m_start[c];
    m_items.resize(hits.size());
    std::vector<std::uint32_t> fill(m_start.begin(), m_start.end() - 1);
    for (const auto& h : hits) m_items[fill[h.first]++] = h.second;
}

float LineIndex::distanceSq(float x, float z, float reach) const {
    if (m_segs.empty() || !(reach > 0.0f)) return 1e30f;
    // A widened run answers from `pad` further out than the caller asks.
    reach += m_maxPad;
    // The cells the disc of `reach` touches. A segment that comes within reach
    // of the point passes through one of them, so it is in one of their lists.
    const float fx0 = (x - reach - m_origin.x) / m_cell, fx1 = (x + reach - m_origin.x) / m_cell;
    const float fz0 = (z - reach - m_origin.y) / m_cell, fz1 = (z + reach - m_origin.y) / m_cell;
    if (fx1 < 0.0f || fz1 < 0.0f || fx0 >= m_nx || fz0 >= m_nz) return 1e30f;
    const int x0 = std::max(0, static_cast<int>(fx0)), x1 = std::min(m_nx - 1, static_cast<int>(fx1));
    const int z0 = std::max(0, static_cast<int>(fz0)), z1 = std::min(m_nz - 1, static_cast<int>(fz1));
    const glm::vec2 p(x, z);
    float best = 1e30f;
    for (int cz = z0; cz <= z1; ++cz)
        for (int cx = x0; cx <= x1; ++cx) {
            const std::size_t c = static_cast<std::size_t>(cz) * m_nx + cx;
            for (std::uint32_t i = m_start[c]; i < m_start[c + 1]; ++i) {
                // The same arithmetic as roadDistanceSq, so the same answer.
                const glm::vec4& sg = m_segs[m_items[i]];
                const glm::vec2 a(sg.x, sg.y), ab = glm::vec2(sg.z, sg.w) - a;
                const float len2 = glm::dot(ab, ab);
                float t = len2 > 1e-8f ? glm::dot(p - a, ab) / len2 : 0.0f;
                t = glm::clamp(t, 0.0f, 1.0f);
                const glm::vec2 d = p - (a + ab * t);
                best = std::min(best, padded(glm::dot(d, d), m_pads[m_items[i]]));
            }
        }
    return best;
}

bool inDiscs(const std::vector<glm::vec3>& discs, float x, float z) {
    for (const glm::vec3& d : discs) {
        const float dx = x - d.x, dz = z - d.y;
        if (dx * dx + dz * dz < d.z * d.z) return true;
    }
    return false;
}

float discGap(const std::vector<glm::vec3>& discs, float x, float z, float reach) {
    float gap = reach;
    for (const glm::vec3& d : discs) {
        const float dx = x - d.x, dz = z - d.y, r = d.z + gap;
        const float dd = dx * dx + dz * dz;
        if (r > 0.0f && dd < r * r) gap = std::sqrt(dd) - d.z;   // only ever shrinks
    }
    return gap;
}

float rayAABB(const glm::vec3& ro, const glm::vec3& rd,
              const glm::vec3& bmin, const glm::vec3& bmax) {
    float tmin = 0.0f, tmax = 1e30f;
    for (int i = 0; i < 3; ++i) {
        const float inv = 1.0f / rd[i];
        float t1 = (bmin[i] - ro[i]) * inv;
        float t2 = (bmax[i] - ro[i]) * inv;
        if (t1 > t2) std::swap(t1, t2);
        tmin = std::max(tmin, t1);
        tmax = std::min(tmax, t2);
        if (tmax < tmin) return -1.0f;
    }
    return tmin;
}

float rayTriangle(const glm::vec3& ro, const glm::vec3& rd,
                  const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    // Moller-Trumbore, without the backface cull: a face is pickable from either
    // side, because a mesh being modelled is routinely open and often looked into.
    const glm::vec3 e1 = b - a, e2 = c - a;
    const glm::vec3 p  = glm::cross(rd, e2);
    const float det = glm::dot(e1, p);
    if (std::abs(det) < 1e-8f) return -1.0f;   // ray parallel to the triangle
    const float inv = 1.0f / det;
    const glm::vec3 tv = ro - a;
    const float u = glm::dot(tv, p) * inv;
    if (u < 0.0f || u > 1.0f) return -1.0f;
    const glm::vec3 q = glm::cross(tv, e1);
    const float v = glm::dot(rd, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return -1.0f;
    const float t = glm::dot(e2, q) * inv;
    return t > 1e-5f ? t : -1.0f;              // behind the eye: not a hit
}

// --- Splines -----------------------------------------------------------------
// Sampling density: aim for a sample every kSampleStep metres so a long sweeping
// span gets as many samples as it needs to read as a curve instead of a chain of
// facets, while a short one stays cheap. Clamped at both ends.
namespace {
constexpr float kSampleStep = 2.0f;
constexpr int   kMinSub     = 6;
constexpr int   kMaxSub     = 128;
} // namespace

glm::vec2 catmullCentripetal(const glm::vec2& p0, const glm::vec2& p1,
                             const glm::vec2& p2, const glm::vec2& p3, float t) {
    auto next = [](float ti, const glm::vec2& a, const glm::vec2& b) {
        return ti + std::sqrt(glm::length(b - a));
    };
    const float t0 = 0.0f;
    const float t1 = next(t0, p0, p1);
    const float t2 = next(t1, p1, p2);
    const float t3 = next(t2, p2, p3);
    if (t1 - t0 < 1e-5f || t2 - t1 < 1e-5f || t3 - t2 < 1e-5f)
        return catmull(p0, p1, p2, p3, t);
    const float tt = t1 + t * (t2 - t1);
    const glm::vec2 a1 = ((t1 - tt) * p0 + (tt - t0) * p1) / (t1 - t0);
    const glm::vec2 a2 = ((t2 - tt) * p1 + (tt - t1) * p2) / (t2 - t1);
    const glm::vec2 a3 = ((t3 - tt) * p2 + (tt - t2) * p3) / (t3 - t2);
    const glm::vec2 b1 = ((t2 - tt) * a1 + (tt - t0) * a2) / (t2 - t0);
    const glm::vec2 b2 = ((t3 - tt) * a2 + (tt - t1) * a3) / (t3 - t1);
    return ((t2 - tt) * b1 + (tt - t1) * b2) / (t2 - t1);
}

std::vector<glm::vec2> sampleSpline(const std::vector<glm::vec2>& pts, bool closed,
                                    std::vector<int>* ptSample) {
    std::vector<glm::vec2> line;
    if (ptSample) ptSample->clear();
    const int n = static_cast<int>(pts.size());
    if (n < 2) return line;
    // A closed loop needs >= 3 points to be more than a back-and-forth. When
    // looping, control points wrap around (modulo n) so the tangents are
    // continuous across the seam; the extra segment n-1 -> 0 closes the ring.
    const bool loop = closed && n >= 3;
    auto pt = [&](int i) -> glm::vec2 {
        if (loop) return pts[((i % n) + n) % n];
        // Open ends: mirror a phantom point through the endpoint instead of
        // repeating it. A repeated point has zero knot spacing (degenerate for
        // the centripetal form) and flattens the first/last span's tangent;
        // mirroring lets the line leave its end point along the curve it is on.
        if (i < 0)     return 2.0f * pts[0] - pts[1];
        if (i > n - 1) return 2.0f * pts[n - 1] - pts[n - 2];
        return pts[i];
    };
    const int segs = loop ? n : n - 1;
    for (int i = 0; i < segs; ++i) {
        const glm::vec2 p0 = pt(i - 1);
        const glm::vec2 p1 = pt(i);
        const glm::vec2 p2 = pt(i + 1);
        const glm::vec2 p3 = pt(i + 2);
        // Sample count from this span's own length, so curvature is resolved the
        // same everywhere regardless of how far apart the user set the points.
        const int sub = std::clamp(
            static_cast<int>(std::lround(glm::length(p2 - p1) / kSampleStep)),
            kMinSub, kMaxSub);
        // Control point i is the span's first sample -- recorded for anything that
        // names a stretch by control-point index (a road's bridges, say).
        if (ptSample) ptSample->push_back(static_cast<int>(line.size()));
        // Each span drops its final sample (it repeats the next span's first);
        // only the very last segment keeps it, to terminate the open line or to
        // land back on the start point and close the loop.
        const int last = (i == segs - 1) ? sub : sub - 1;
        for (int s = 0; s <= last; ++s)
            line.push_back(catmullCentripetal(p0, p1, p2, p3,
                                              static_cast<float>(s) / sub));
    }
    // The line's final sample closes out the last control point (the loop's start
    // point, or the open line's end point).
    if (ptSample) ptSample->push_back(static_cast<int>(line.size()) - 1);
    return line;
}

glm::vec3 attitudeEuler(float yawDeg, float pitchDeg, float rollDeg) {
    // Nothing to convert when the craft is level: with no roll the two
    // conventions agree exactly, so a car, a loop's pitch and every scene saved
    // before this come through untouched.
    if (rollDeg == 0.0f) return glm::vec3(pitchDeg, yawDeg, 0.0f);

    // What we want, in the order an aircraft turns: heading, then nose, then
    // wings. Same order Unity's Euler angles use, for what it is worth.
    const glm::mat3 want =
        glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(yawDeg),   glm::vec3(0, 1, 0)) *
                  glm::rotate(glm::mat4(1.0f), glm::radians(pitchDeg), glm::vec3(1, 0, 0)) *
                  glm::rotate(glm::mat4(1.0f), glm::radians(rollDeg),  glm::vec3(0, 0, 1)));
    // ...expressed in the order the scene composes.
    return sceneEuler(want);
}

glm::vec3 sceneEuler(const glm::mat3& want) {
    // Rz(z) * Ry(y) * Rx(x). glm is column-major, so element [row][col] reads
    // want[col][row].
    const float r20 = want[0][2];
    const float ey  = std::asin(std::clamp(-r20, -1.0f, 1.0f));
    float ex, ez;
    if (std::abs(r20) < 0.99999f) {
        ex = std::atan2(want[1][2], want[2][2]);
        ez = std::atan2(want[0][1], want[0][0]);
    } else {
        // Straight up or down: only (roll -+ yaw) is determined, so pick the
        // solution that puts all of it in the craft's own axis.
        ez = 0.0f;
        ex = std::atan2(-want[2][1], want[1][1]);
    }
    return glm::vec3(glm::degrees(ex), glm::degrees(ey), glm::degrees(ez));
}

float sceneHeading(const glm::vec3& eulerDeg) {
    // glm's quaternion-from-Euler happens to compose in exactly the order the
    // scene does (Rz * Ry * Rx -- verified against ImGuizmo's Recompose), so this
    // is the orientation the renderer will actually use.
    const glm::quat q(glm::radians(eulerDeg));
    const glm::vec3 nose = q * glm::vec3(0.0f, 0.0f, 1.0f);
    if (glm::length(glm::vec2(nose.x, nose.z)) > 1e-3f)
        return std::atan2(nose.x, nose.z);
    // Pointing straight up or down: read the heading off the wings instead, which
    // are still level in exactly that case.
    const glm::vec3 right = q * glm::vec3(1.0f, 0.0f, 0.0f);
    return std::atan2(-right.z, right.x);
}
