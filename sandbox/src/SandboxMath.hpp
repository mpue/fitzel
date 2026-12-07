#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

// Small math / noise helpers used across the sandbox (vegetation placement,
// road clearance, viewport picking).

// Smooth 2D value noise (~0..1) for meadow patchiness in vegetation placement.
float vhash2(float x, float z);
float valNoise2(float x, float z);

// A point that ENDS one run of a polyline and starts the next, so several
// separate lines can travel as one flat vector<vec2> -- which is what the
// vegetation's tile workers need (they take a copy and read it from another
// thread, so a vector-of-vectors would cost them a second allocation each).
//
// Without it, joining two roads' centrelines end to end would invent a segment
// between them and mow a strip of grass along a road that is not there.
constexpr glm::vec2 kLineBreak{3.0e38f, 3.0e38f};
inline bool isLineBreak(const glm::vec2& p) { return p.x >= 1.0e38f; }
// A break that also says the run after it is WIDER than the clearance the
// caller asks about, by `pad` metres each side: an Autobahn among lanes, which
// a single clearance for every road would either leave overgrown or mow every
// lane twenty metres wide for. Distances to that run come back `pad` shorter.
// It is a break like any other to everything that does not read it.
inline glm::vec2 lineWiden(float pad) { return {2.0e38f, pad}; }
inline bool isLineWiden(const glm::vec2& p) { return p.x >= 1.0e38f && p.x < 2.5e38f; }

// Squared distance from (x,z) to a polyline in the XZ plane. Returns a huge
// value for an empty/degenerate line, so callers can test "< clearance^2"
// unconditionally. Used to keep vegetation off the road. Segments that touch a
// kLineBreak point are skipped -- see above -- and a lineWiden run's distance
// is taken `pad` off (never below 0).
float roadDistanceSq(const std::vector<glm::vec2>& line, float x, float z);

// A road's GRADE LINE over `ground` (heights at arc lengths `arc`): the highest
// line under the ground and the lowest over it that climb no steeper than
// `maxGrade` (rise over run), averaged -- as much cutting as embankment -- and
// rounded off over about `round` metres so crests and sags are curves, not
// kinks. Neither step can make it steeper than the limit. Shared by
// RoadSystem::maxGrade and the world generator, which names the viaducts the
// same line will need before any road exists.
std::vector<float> gradeLine(const std::vector<float>& arc, const std::vector<float>& ground,
                             float maxGrade, float round);

// The same question for a line of thousands of segments -- every road of a
// real place, one after another. Asking roadDistanceSq that walks all of them
// per point: a tree lattice of nine hundred points over a town's sixty
// thousand segments was 170 ms on the render thread, every 25 m of flight. So
// the segments are binned on a grid once, and a query only reads the cells
// within `reach` of the point. Built from a copy, read from any thread.
class LineIndex {
public:
    LineIndex() = default;
    explicit LineIndex(const std::vector<glm::vec2>& line);

    // roadDistanceSq(line, x, z) wherever that is under reach^2; otherwise
    // something at least reach^2 -- every caller only asks "closer than this?".
    float distanceSq(float x, float z, float reach) const;

private:
    float m_cell = 8.0f;
    glm::vec2 m_origin{0.0f};
    int m_nx = 0, m_nz = 0;
    float m_maxPad = 0.0f;                // the widest lineWiden, so a query reaches it
    std::vector<glm::vec4>     m_segs;    // a.xy, b.xy
    std::vector<float>         m_pads;    // per segment, from its run's lineWiden
    std::vector<std::uint32_t> m_start;   // first entry of each cell in m_items, then the end
    std::vector<std::uint32_t> m_items;   // segment indices, cell by cell
};

// Is (x,z) inside one of a list of keep-out discs, given as (x, z, radius)? The
// brooks and ponds vegetation must not stand in. Linear, because the list is a
// few hundred entries at most and every caller is already doing several terrain
// height samples per candidate.
bool inDiscs(const std::vector<glm::vec3>& discs, float x, float z);
// How far (x,z) is outside the nearest disc's rim: negative inside one, and
// `reach` when none comes within `reach` metres. One pass for callers that ask
// "in the water, on the bank, or near it" of the same point.
float discGap(const std::vector<glm::vec3>& discs, float x, float z, float reach);

// Ray vs AABB (slab test). Returns the entry distance, or -1 on a miss.
float rayAABB(const glm::vec3& ro, const glm::vec3& rd,
              const glm::vec3& bmin, const glm::vec3& bmax);

// Ray vs triangle (Moller-Trumbore). Returns the hit distance along the ray, or
// -1 on a miss. Double-sided: picking a face you are looking at from inside a
// shape has to work, and a modelled mesh is routinely open.
float rayTriangle(const glm::vec3& ro, const glm::vec3& rd,
                  const glm::vec3& a, const glm::vec3& b, const glm::vec3& c);

// The turn, in degrees as an entity's rotation, that lays an unturned box flat
// on a surface facing `normal`: its +Y along the normal and its +X level, so its
// -Z points up the surface -- upright on a wall, and on a floor (or a ceiling)
// towards -Z as an unturned box has it. A tilt about X, then a heading about Y.
inline glm::vec3 rotationOnto(const glm::vec3& normal) {
    const float len = glm::length(normal);
    if (len < 1e-6f) return glm::vec3(0.0f);
    const glm::vec3 n = normal / len;
    const float tilt    = std::acos(std::clamp(n.y, -1.0f, 1.0f));
    const float heading = std::abs(n.x) + std::abs(n.z) > 1e-6f ? std::atan2(n.x, n.z) : 0.0f;
    return glm::degrees(glm::vec3(tilt, heading, 0.0f));
}

// --- Splines -----------------------------------------------------------------
// Centripetal Catmull-Rom (alpha = 0.5) through b and c. The uniform variant
// (CameraPath's catmull()) assumes evenly spaced control points; where authored
// points are not -- a tight corner right after a long straight is the usual case
// -- it overshoots and can loop back on itself. Knot spacing by sqrt(distance)
// removes that: the curve stays inside the control polygon and corners come out
// round rather than bulged. Falls back to the uniform form on coincident points.
glm::vec2 catmullCentripetal(const glm::vec2& p0, const glm::vec2& p1,
                             const glm::vec2& p2, const glm::vec2& p3, float t);

// Densely sample the centripetal spline through `pts` (world XZ). Sample density
// follows span length -- roughly one sample every two metres -- so control point
// i is *not* at a fixed sample stride: pass `ptSample` to get the sample index of
// each control point (one entry per point, plus a closing one for the last point
// or the loop seam). `closed` welds the line into a ring (needs >= 3 points).
//
// One definition of "how a spline curves", shared by the road and by the
// fence/wall/track paths, so the two can never drift into bending differently.
std::vector<glm::vec2> sampleSpline(const std::vector<glm::vec2>& pts, bool closed,
                                    std::vector<int>* ptSample = nullptr);

// --- Attitude ----------------------------------------------------------------
// The entity Euler triple (degrees, X/Y/Z as SceneTypes stores them) that renders
// as an AIRCRAFT attitude: yaw about world up, pitch about the craft's own right
// axis, roll about its own nose.
//
// It exists because those are not the same thing here. A scene rotation is
// composed by ImGuizmo as X, then Y, then Z -- which in world terms rolls about
// the world Z axis LAST. Feed a bank straight into rotation.z and a craft heading
// north banks correctly, one heading east tips its nose 22 degrees into the sky,
// and one heading west tips it into the ground. Pitch is unaffected (it is the
// innermost axis, so it is already the craft's own), and so is a craft that never
// rolls -- which is why the car was fine and the gliders were not.
//
// Near vertical (pitch within a fraction of a degree of straight up or down) yaw
// and roll stop being separable; the conversion picks the solution with no yaw,
// which is the standard gimbal-lock fallback and is what a loop's apex hits.
glm::vec3 attitudeEuler(float yawDeg, float pitchDeg, float rollDeg);

// The entity Euler triple (degrees) that composes to rotation `r` in the scene's
// order, Rz * Ry * Rx -- any orientation, e.g. a physics body's (a tumbling
// wreck). Near straight up/down it takes the gimbal fallback attitudeEuler does.
glm::vec3 sceneEuler(const glm::mat3& r);

// Which way an entity with this Euler triple points, as a heading in radians in
// the convention every craft here uses: dir = (sin H, 0, cos H), i.e.
// atan2(nose.x, nose.z) for a +Z nose.
//
// NOT the same as `rotation.y`, and that is the whole reason it exists. The
// triple is only ever "whatever composes to the wanted orientation" (see
// attitudeEuler): as soon as an object rolls, the middle component stops being
// the heading -- a craft flying due east with 22 degrees of bank stores y = 68.
// Anything that wants a facing must ask the rotation, not one of its numbers.
//
// Falls back to the craft's own right axis when the nose is within a whisker of
// vertical, where a nose direction has no horizontal part to read a heading from.
float sceneHeading(const glm::vec3& eulerDeg);
