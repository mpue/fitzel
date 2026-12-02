#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "CadSketch.hpp"

// The solids of a parametric design (CadDesign.hpp) as signed distance fields:
// a program of nodes -- extrusions and revolutions of sketch regions, boxes,
// cylinders, spheres, tori, booleans, copies, shells -- that answers, for any
// point, how far it is from the surface (negative inside) and whose face is
// nearest.
//
// WHY DISTANCES AND NOT FACES AND EDGES. A boundary representation (what Fusion
// and every commercial CAD keeps) has to intersect surfaces exactly to cut one
// solid by another, and that is where those programs fail: a fillet that
// "could not be computed", a shell that gives up at a sharp corner, a cut that
// leaves a sliver face. A distance field never has to intersect anything. A
// union is min(a, b), a cut max(a, -b), a shell max(f, -(f + t)); a fillet
// where a boss meets a plate is the round union of the two, a chamfer the same
// with a straight blend -- each a line of arithmetic that holds for every shape
// there will ever be. Nothing to fail, at any value of any parameter. The
// mesh is made afterwards (CadMesh.hpp), with the creases put back.
//
// FACES BY NAME. Each answer carries a tag: the feature, the copy of it (a
// pattern's third instance) and the role of the face in it -- an extrusion's
// start and end caps, the side swept from sketch curve 17, a box's +Z face,
// the round of a blend. Those are what a later sketch is drawn on or a shell
// leaves open, and they mean the same face after any change of any number.
//
// The values are exact distances for the primitives and lower bounds once
// combined (the min of two distances is not the distance to the union
// everywhere inside it), which is all the mesher needs: the sign is exact, and
// a value is never more than the true distance -- so a block of space whose
// centre is further from the surface than its own radius holds no surface.
//
// Millimetres, Z up. Pure data: no GL, no ImGui; safe to evaluate from several
// threads at once.
namespace cad {

using DV3 = glm::dvec3;

// --- Face names -----------------------------------------------------------------------

using Tag = std::uint64_t;
constexpr Tag kNoTag = 0;

// Roles within a feature.
enum : int {
    kRoleStart      = 1,     // an extrusion's start cap, a revolution's start face
    kRoleEnd        = 2,
    kRoleStartRound = 3,     // the rounded edge round the start cap
    kRoleEndRound   = 4,
    kRoleBlend      = 5,     // a fillet or chamfer where a feature meets the body
    kRoleShell      = 6,     // a shell's inside
    kRoleBox        = 10,    // + 0..5: -X +X -Y +Y -Z +Z of the box's own frame
    kRoleBoxRound   = 16,
    kRoleCylSide    = 20,
    kRoleSphere     = 30,
    kRoleTorus      = 31,
    kRoleSide       = 1000,  // + the sketch curve's id: the face swept from it
};

inline Tag makeTag(int feature, int instance, int role) {
    return (static_cast<Tag>(static_cast<std::uint16_t>(feature)) << 48) |
           (static_cast<Tag>(static_cast<std::uint16_t>(instance)) << 32) | static_cast<std::uint32_t>(role);
}
inline int tagFeature(Tag t) { return static_cast<int>((t >> 48) & 0xffff); }
inline int tagInstance(Tag t) { return static_cast<int>((t >> 32) & 0xffff); }
inline int tagRole(Tag t) { return static_cast<int>(t & 0xffffffffu); }
// A shell's inside wall: the face it lies under, with this bit in its instance.
constexpr int kInsideBit = 0x8000;
inline Tag withInstance(Tag t, int inst) {
    return (t & ~(static_cast<Tag>(0xffff) << 32)) | (static_cast<Tag>(static_cast<std::uint16_t>(inst)) << 32);
}

// A plane with axes: a sketch's, a face's, a primitive's placement.
struct Frame {
    DV3 o{0.0}, u{1.0, 0.0, 0.0}, v{0.0, 1.0, 0.0}, n{0.0, 0.0, 1.0};   // n = u x v
    DV3 world(DV2 p, double z = 0.0) const { return o + u * p.x + v * p.y + n * z; }
    DV2 local(const DV3& p, double* z = nullptr) const {
        const DV3 q = p - o;
        if (z) *z = glm::dot(q, n);
        return {glm::dot(q, u), glm::dot(q, v)};
    }
};

// A sketch region (or several), ready to be measured from.
struct Shape2 {
    std::vector<Seg2> segs;
    DV2 lo{0.0}, hi{0.0};
    void finish();   // the bounds
    double dist(DV2 p, int* curve = nullptr) const;
    bool empty() const { return segs.empty(); }
};

enum class NodeKind : int {
    Empty, Extrude, Revolve, Box, Cylinder, Sphere, Torus,
    Union, Subtract, Intersect, Transform, Shell, Offset,
};

struct Node {
    NodeKind kind = NodeKind::Empty;
    int    a = -1, b = -1;        // children
    int    feature = 0;           // whose faces these are (for the tags)
    Frame  f;
    // Extrude: the shape between z0 and z1 along f.n, drafted by `taper`
    // (radians, in going up), the caps' edges rounded by round0 and round1.
    // `down`: it was extruded towards -n, so it starts at z1 (the start cap,
    // the draft measured from there) and ends at z0.
    int    shape = -1;
    double z0 = 0.0, z1 = 0.0, taper = 0.0, round0 = 0.0, round1 = 0.0;
    bool   down = false;
    // Revolve: the shape's (x, y) = (distance from the axis, along it), the
    // axis f.n through f.o, swept from f.u towards f.v by `angle` radians.
    double angle = 0.0;
    // Box: half sizes, corners rounded by `r`. Cylinder: r, height `h`. Sphere:
    // r. Torus: r (the ring), r2 (the tube). All in f, the cylinder standing
    // on f.o, the rest centred on it.
    DV3    half{0.0};
    double r = 0.0, r2 = 0.0, h = 0.0;
    // Booleans: a fillet (or chamfer) of radius `blend` where a and b meet.
    double blend = 0.0;
    bool   chamfer = false;
    // Transform: world -> child (a rigid motion, a mirror allowed), and which
    // copy this is.
    glm::dmat4 toChild{1.0};
    int    instance = 0;
    // Shell: walls `thick` inside a's surface, open at the planes (n, d),
    // n.p = d, n out of the solid. Offset: a grown by `thick`.
    double thick = 0.0;
    std::vector<glm::dvec4> open;

    DV3    lo{0.0}, hi{0.0};      // the bounds, world
    double pad = 0.0;             // how far a blend above it reaches
};

class Program {
public:
    std::vector<Node>   nodes;
    std::vector<Shape2> shapes;

    int shape(Shape2 s);
    // round0/round1: the edges round the start and the end cap.
    int extrude(const Frame& f, int shape, double z0, double z1, double taper, double roundStart, double roundEnd,
                int feature, bool down = false);
    int revolve(const Frame& f, int shape, double angle, int feature);
    int box(const Frame& f, DV3 half, double round, int feature);
    int cylinder(const Frame& f, double r, double h, int feature);
    int sphere(const Frame& f, double r, int feature);
    int torus(const Frame& f, double ring, double tube, int feature);
    int boolean(NodeKind k, int a, int b, double blend, bool chamfer, int feature);
    int transform(int child, const glm::dmat4& toChild, int instance);
    int shell(int child, double thick, std::vector<glm::dvec4> open, int feature);
    int offset(int child, double d);

    // Pads, once everything is in: call before evaluating.
    void finish();

    double eval(int node, const DV3& p, Tag* tag = nullptr) const;
    DV3    normal(int node, const DV3& p, double h) const;

    bool valid(int node) const { return node >= 0 && node < static_cast<int>(nodes.size()); }

private:
    int add(Node n);
    void bounds(Node& n) const;
};

// Rigid motions for patterns and mirrors (world -> world).
glm::dmat4 rotationAbout(const DV3& point, const DV3& axis, double radians);
glm::dmat4 translation(const DV3& d);
glm::dmat4 mirrorAcross(const DV3& point, const DV3& normal);

} // namespace cad
