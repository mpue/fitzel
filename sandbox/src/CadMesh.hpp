#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "CadSdf.hpp"

// A solid of a parametric design (CadSdf.hpp) as triangles: what the editor
// draws, the physics collides with and a slicer prints.
//
// ONLY WHERE THE SURFACE IS. The grid is cut into blocks of 8^3 cells, and a
// block whose middle is further from the surface than the block is wide holds
// none of it -- one evaluation decides that for 512 cells (and one for a
// group of 512 blocks before that). Only the thin shell of blocks the surface
// runs through is sampled point by point, so a part 200 mm long meshes at a
// tenth of a millimetre in the time a dense grid would take at a millimetre. A
// block that finds the surface crossing into a neighbour it had skipped wakes
// that neighbour up, so a field whose bound was too hopeful still closes.
//
// MARCHING TETRAHEDRA, AS IN TraceMesh.hpp: every cube cut into Kuhn's six
// tetrahedra, every crossing found on its grid edge by regula falsi on the
// distance (on the real surface to a millionth of a cell), the result a
// closed 2-manifold by construction. The creases are put back the same way
// too: an edge whose ends' normals disagree is split at the point on the
// crease, and the two new corners of a triangle joined.
//
// THEN MADE SMALL. A grid's triangles are many and tiny -- a flat face of a
// box is thousands of them. They are collapsed edge by edge (Garland and
// Heckbert's quadrics, a corner always moving onto a neighbour, so every
// corner left is still exactly on the surface) for as long as the result
// stays within `tolerance` of the original, never across the border between
// two faces (by tag) and never along a crease that is not one: a flat face
// ends as a handful of triangles, a cylinder as a fan of strips, and the
// creases stay where they are.
//
// No GL. Threads for the sampling.
namespace cad {

struct SolidMesh {
    std::vector<DV3>        verts;   // mm
    std::vector<glm::ivec3> tris;    // counter-clockwise seen from outside
    std::vector<Tag>        tags;    // per triangle: whose face it is
    DV3 lo{0.0}, hi{0.0};
    double volume() const;           // mm3
    double area() const;             // mm2
};

struct MeshOptions {
    double cell = 0.5;          // grid spacing, mm
    double tolerance = 0.02;    // how far the simplified mesh may stray (mm); <= 0: not simplified
    int    threads = 0;         // 0: all but one
    int    maxCells = 3000;     // per axis
    bool   sharpen = true;
    const std::atomic<bool>* cancel = nullptr;   // set to stop
};

// Triangulate node `root` of `prog` (finish()ed). False with `err` when it has
// no extent, is too fine, was cancelled or has nothing inside at this spacing.
bool meshSolid(const Program& prog, int root, const MeshOptions& opt, SolidMesh& out, std::string& err);

// The cell size for a part whose bounds are `lo`..`hi`: `across` cells along
// its longest side, never finer than `finest` mm.
double cellFor(const DV3& lo, const DV3& hi, int across, double finest = 0.02);

// Collapse `m` within `tolerance` (see above). Exposed for the check.
void simplify(SolidMesh& m, double tolerance);

// Does every edge have exactly two triangles, running opposite ways? (`why`
// says the first that does not.)
bool closedManifold(const SolidMesh& m, std::string* why = nullptr);

} // namespace cad
