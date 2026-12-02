#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

// A sketch of a parametric design (CadDesign.hpp): points, lines, circles and
// arcs on a plane, held in shape by constraints -- the drawing a feature is
// extruded or revolved from. Millimetres, the sketch plane's own (x, y).
//
// GEOMETRY AND RULES SEPARATELY. The entities carry where they are now; the
// constraints say what must stay true -- this line horizontal, these two equal,
// that distance "Width / 2". solve() moves the entities the least it can until
// every constraint holds (the minimum-norm Newton step: a sketch that is only
// partly constrained does not jump about, the free parts stay where they were
// drawn), and says how many degrees of freedom are left and which points are
// pinned down -- what the panel draws black, the rest blue.
//
// IDS, NOT INDICES. Every point, curve and constraint has an id that never
// changes and is never reused, so a feature that names "the region bounded by
// curves 12, 13, 14 and 15" or "the face swept from line 12" still means that
// after any edit of the dimensions. That is what keeps a parametric model from
// falling apart when an early number changes.
//
// Ids 1..5 are the sketch's own reference: 1 the origin, 2 and 3 the X and Y
// axes (construction lines through it), 4 and 5 their hidden far ends. They are
// fixed, never solved for, and can be constrained to like anything else.
//
// regions() finds the closed areas the solid curves bound, as a slicer would:
// curves are cut where they cross, the pieces walked into faces, and faces
// inside faces become holes -- so two overlapping rectangles are three regions
// and a plate with circles in it is a plate with holes.
//
// Pure data, no GL, no ImGui.
namespace cad {

using DV2 = glm::dvec2;

constexpr int kOrigin = 1, kXAxis = 2, kYAxis = 3, kXEnd = 4, kYEnd = 5;
constexpr int kFirstUserId = 10;

struct SkPoint {
    int  id = 0;
    DV2  p{0.0};
    bool fixed = false;          // the reference: never moved by the solver
    bool hidden = false;         // the axes' far ends: not drawn, not picked
    bool construction = false;   // a lone point that is not a hole centre
};

enum class CurveType : int { Line = 0, Circle = 1, Arc = 2 };

struct SkCurve {
    int       id = 0;
    CurveType type = CurveType::Line;
    int       p0 = -1, p1 = -1;   // line: from, to; arc: start, end (counter-clockwise round c)
    int       c = -1;             // circle, arc: the centre point
    double    r = 10.0;           // circle: the radius (solved for); arcs keep theirs in |p0 - c|
    bool      construction = false;   // drawn dashed, bounds no region
    bool      fixed = false;          // the reference axes
};

enum class ConType : int {
    Coincident = 0,   // a, b points
    Horizontal,       // a line, or a and b points
    Vertical,
    Parallel,         // a, b lines
    Perpendicular,
    Tangent,          // a, b: a line and a circle/arc, or two circles/arcs (c: 1 inside)
    Equal,            // a, b: two lines (lengths) or two circles/arcs (radii)
    Fix,              // a point, kept at `at`
    PointOnCurve,     // a point, b curve
    Midpoint,         // a point, b line
    Symmetric,        // a, b points about c line
    Concentric,       // a, b circles/arcs
    // Dimensions: `expr` evaluated in the design's scope into `value`.
    Distance,         // a, b points; a point, b line; or a line alone (its length)
    HDistance,        // a, b points (b.x - a.x), or a line alone
    VDistance,
    Radius,           // a circle/arc
    Diameter,
    Angle,            // a, b lines: from a to b counter-clockwise, degrees
};

struct SkConstraint {
    int         id = 0;
    ConType     type = ConType::Coincident;
    int         a = -1, b = -1, c = -1;
    std::string expr;          // dimensions only
    double      value = 0.0;   // dimensions: mm or degrees, set before solve()
    DV2         at{0.0};       // Fix: where; dimensions: where the label sits (sketch mm)
    bool        reference = false;   // a dimension that only measures (not driving)
    // Which of the ways it could hold it holds, fixed when it is made so the
    // solver never flips a part over to the other one: the side of the line a
    // point's distance or a tangent circle is on (+1/-1), circles tangent
    // inside (1) or outside (0), the direction a horizontal or vertical
    // distance runs, the lines' directions an angle is measured between.
    int         sense = 0;
};

bool isDimension(ConType t);
const char* conName(ConType t);

struct Sketch {
    std::vector<SkPoint>      points;
    std::vector<SkCurve>      curves;
    std::vector<SkConstraint> cons;
    int nextId = kFirstUserId;

    // The reference entities, in a fresh sketch.
    static Sketch blank();

    SkPoint*       point(int id);
    const SkPoint* point(int id) const;
    SkCurve*       curve(int id);
    const SkCurve* curve(int id) const;
    SkConstraint*       con(int id);
    const SkConstraint* con(int id) const;

    int addPoint(DV2 p, bool construction = false);
    int addLine(int p0, int p1, bool construction = false);
    int addCircle(int c, double r, bool construction = false);
    int addArc(int c, int p0, int p1, bool construction = false);
    int addCon(ConType t, int a, int b = -1, int c = -1, const std::string& expr = {});

    // An arc's or circle's radius as it stands.
    double radius(const SkCurve& c) const;
    // An arc's start and sweep (radians, counter-clockwise, sweep in (0, 2 pi]).
    void arcAngles(const SkCurve& c, double& a0, double& sweep) const;

    // Remove these (points, curves or constraints, by id) and what hangs on
    // them: a point's curves, a curve's lone end points, every constraint
    // that names any of it. The reference stays.
    void erase(const std::vector<int>& ids);

    // What a dimension measures as the sketch stands (mm or degrees) -- the
    // value a new dimension starts at, and a reference dimension shows.
    double measure(const SkConstraint& c) const;

    // Lines and arcs that end at point `id`.
    std::vector<int> curvesAt(int id) const;
};

struct SolveReport {
    bool   ok = true;            // every constraint holds
    int    dof = 0;              // degrees of freedom left
    double residual = 0.0;       // the largest error left (mm)
    std::vector<int> failing;    // constraints that do not hold
    std::vector<int> freePoints; // points that can still move (drawn blue)
    std::vector<int> freeCurves; // curves with a free point or radius
    int    iterations = 0;
};

// Solve `sk` in place. With `drag` a point id, that point is also pulled to
// `dragTo` -- as hard as the constraints allow; when they do not allow it at
// all the sketch stays as it was solved without the pull.
SolveReport solve(Sketch& sk, int drag = -1, DV2 dragTo = DV2(0.0));

// Would adding `c` leave the sketch solvable, and does it pin down anything
// not already pinned? `why` says which when not. `sk` is left solved with it
// when it may stay.
bool tryAdd(Sketch& sk, const SkConstraint& c, std::string& why);

// --- Regions ------------------------------------------------------------------------

// A piece of boundary: a straight segment or a counter-clockwise arc. `curve`
// is the sketch curve it is cut from (the face it sweeps is named by it).
struct Seg2 {
    DV2    a{0.0}, b{0.0};
    bool   arc = false;
    DV2    c{0.0};
    double r = 0.0;
    double a0 = 0.0, sweep = 0.0;   // arc: from a0 counter-clockwise by sweep
    int    curve = 0;

    DV2    at(double t) const;            // t in [0, 1]
    double distance(DV2 p) const;         // unsigned
    // How often a ray from p towards +x crosses it, half-open at the ends.
    int    crossings(DV2 p) const;
    DV2    tangentAt(double t) const;     // the way it runs at t (unit)
    double length() const;
};

struct Region {
    std::vector<Seg2> boundary;   // the outline (the first outerCount pieces), then the holes'
    int    outerCount = 0;
    std::vector<int>  curves;     // the curves it is bounded by, sorted, each once
    DV2    sample{0.0};           // a point well inside it
    DV2    lo{0.0}, hi{0.0};
    double area = 0.0;            // mm2, holes taken out
    int    depth = 0;             // how many other regions it lies inside
};

// The closed areas the solid (non-construction) curves bound.
std::vector<Region> regions(const Sketch& sk);

// Every point inside one of `rs`' areas is inside the outline made of the
// pieces that separate a chosen region from an unchosen one (or from outside):
// the union of the chosen regions, its inner edges gone.
std::vector<Seg2> unionBoundary(const std::vector<Region>& rs, const std::vector<int>& chosen);

// The regions a new extrusion takes by default: material where the curves
// nest an even number of times deep -- a plate, its holes left open.
std::vector<int> defaultRegions(const std::vector<Region>& rs);

// The region `curves` names best (most curves in common, both ways), -1 none.
int matchRegion(const std::vector<Region>& rs, const std::vector<int>& curves);

// Signed distance to the area `segs` bound (negative inside), and the seg nearest.
double signedDistance(const std::vector<Seg2>& segs, DV2 p, int* nearest = nullptr);

// Points, lines and arcs as the user drew them, for drawing: arcs and circles
// as polylines at about `tol` mm.
std::vector<DV2> tessellate(const Seg2& s, double tol);

} // namespace cad
