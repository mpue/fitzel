#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <fitzel/asset/AssetId.hpp>

#include "CadExpr.hpp"
#include "CadMesh.hpp"
#include "CadSdf.hpp"
#include "CadSketch.hpp"
#include "Component.hpp"
#include "EditMesh.hpp"
#include "SceneTypes.hpp"

// A parametric design: the editor's answer to Fusion 360's timeline. A part
// is a list of features, each one built on the ones before it -- sketches on
// planes or on faces of what is already there, extrusions and revolutions of
// their regions, boxes and cylinders, holes, shells, patterns, mirrors --
// and every number in it an expression over a table of named parameters.
// Change a parameter, a dimension, a variant, and the whole list is built
// again from the top.
//
// WHAT IT DOES BETTER THAN THE ORIGINAL, AND WHY IT CAN:
//
//  - Nothing fails to compute. The solids are distance fields (CadSdf.hpp):
//    a cut, a shell, a fillet where a boss meets a plate are arithmetic that
//    holds for every shape, so no value of any parameter makes a feature give
//    up with "could not compute fillet". A feature that IS wrong (a sketch
//    with no closed region, a name nobody defined) says so on its own row and
//    is left out -- everything after it still builds.
//
//  - No topological naming problem. A face is named by what made it: "the
//    end cap of Extrude 1", "the side swept from line 17 of Sketch 2", "copy 3
//    of that". Those names survive any change of any number, so a sketch on a
//    face stays on that face when the part grows, and a shell keeps its open
//    face. The ids the names are made of are never reused.
//
//  - Rounding lives where the edge comes from: an extrusion rounds its own
//    start and end edges, and a feature that joins or cuts says how the seam
//    with the body is filleted or chamfered. No picking of a hundred edges,
//    nothing to lose when the part changes.
//
//  - Variants are part of the design: an M3 and an M4 version, a small and a
//    large one, switched with one click and exported side by side.
//
//  - Every field takes an expression with units ("Width / 2 + 3 mm"), and a
//    dimension typed as "Wall = 2.4" makes the parameter on the spot.
//
// Millimetres, Z up, the design's own frame; the scene object is in metres, Y
// up (x, z, -y), like every other generator for printing. Pure data, no GL,
// no ImGui: the panel (CadPanel.hpp), the check and the scene loader share it.
namespace cad {

enum class FeatureKind : int {
    Sketch = 0, Extrude, Revolve, Box, Cylinder, Sphere, Torus, Hole, Shell, Pattern, Mirror,
};
enum class Op : int { NewBody = 0, Join, Cut, Intersect };
enum class Extent : int { OneSide = 0, Symmetric, TwoSides };
enum class PatternKind : int { Linear = 0, Circular };
enum class HoleType : int { Simple = 0, Counterbore, Countersink };

const char* kindName(FeatureKind k);
const char* opName(Op o);

// Where a sketch, a primitive or a mirror stands: one of the design's three
// planes through the origin, or a flat face of an earlier feature -- moved
// along its normal by `offset`, turned over by `flip`.
struct PlaneRef {
    int  base = 0;           // 0 XY (top), 1 XZ (front), 2 YZ (right), 3 a face
    Tag  face = kNoTag;      // base 3
    std::string offset;      // mm along the normal
    bool flip = false;
};

// A sketch region, by the curves round it (CadSketch.hpp regions()).
struct ProfileRef {
    std::vector<int> curves;
};

struct Feature {
    int         id = 0;
    FeatureKind kind = FeatureKind::Sketch;
    std::string name;
    bool        suppressed = false;

    // Sketch.
    PlaneRef plane;          // also where a primitive stands
    Sketch   sketch = Sketch::blank();

    // Extrude, Revolve, Hole: the sketch they are made from (its feature id).
    int sketchId = 0;
    std::vector<ProfileRef> profiles;   // empty: the sketch's default regions
    Extent      extent = Extent::OneSide;
    std::string distance = "10";
    std::string distance2 = "10";       // TwoSides: the other way
    std::string taper = "0";            // degrees, positive draws in
    bool        flip = false;           // the other way along the plane's normal
    int         axis = kYAxis;          // Revolve: a sketch line, or its X or Y axis
    std::string angle = "360";          // Revolve (degrees)

    // How a solid-making feature meets the part.
    Op          op = Op::NewBody;
    int         body = -1;              // which body (its index); -1: the last one made
    std::string blend = "0";            // fillet (or chamfer) where it meets that body
    bool        chamfer = false;
    std::string roundStart = "0", roundEnd = "0";   // Extrude: its own cap edges rounded

    // Box, Cylinder, Sphere, Torus: on `plane` at (px, py) of it.
    std::string px = "0", py = "0", pz = "0";
    std::string sizeX = "20", sizeY = "20", sizeZ = "20";   // see the panel for each kind
    std::string corner = "0";           // Box: its edges rounded

    // Hole: at every lone point of the sketch, into the face it is drawn on.
    HoleType    holeType = HoleType::Simple;
    std::string holeDia = "3.4", holeDepth = "10";
    bool        through = true;
    std::string cbDia = "6.5", cbDepth = "3.4";   // counterbore
    std::string csDia = "7";                      // countersink (90 degrees)
    bool        drillPoint = true;                // a blind hole ends in a 118 degree point

    // Shell: of `body`, walls this thick, these faces left open.
    std::string thickness = "2";
    std::vector<Tag> openFaces;

    // Pattern, Mirror: copies of features (their ids) or of a whole body.
    std::vector<int> sources;
    bool        ofBody = false;
    PatternKind pattern = PatternKind::Linear;
    int         dir1 = 0, dir2 = 1;               // Linear: 0 X, 1 Y, 2 Z
    std::string count1 = "3", spacing1 = "20", count2 = "1", spacing2 = "20";
    int         axisDir = 2;                      // Circular: about X, Y or Z through (px, py, pz)
    std::string count = "6", totalAngle = "360";
    PlaneRef    mirrorPlane;

    // Set by rebuild():
    std::string error;
    std::string info;
};

// How a body looks and is called.
struct BodyStyle {
    std::string name;
    glm::vec3   color{0.36f, 0.62f, 0.86f};
    bool        visible = true;
};

struct Design {
    std::string name = "Part";
    std::vector<Param>   params;
    std::vector<Variant> variants;
    int activeVariant = -1;              // -1: the table's own values
    std::vector<Feature> features;
    std::vector<BodyStyle> bodies;       // by body index, grown as bodies appear
    int rollback = -1;                   // build only up to this feature index; -1 all
    int nextId = 1;
    int quality = 1;                     // 0 draft, 1 normal, 2 fine
    std::string material = "PLA";        // for the weight

    Feature*       feature(int id);
    const Feature* feature(int id) const;
    int            indexOf(int id) const;
    // A new feature at the end (or just after the rollback marker), named
    // "<Kind> <n>".
    Feature& add(FeatureKind k);
    std::string uniqueName(FeatureKind k) const;
    // The style of body `i`, made up when it is new.
    BodyStyle& bodyStyle(int i);
};

// The outcome of building a design: the field to mesh, a root per body, and
// what later features (and the panel) look things up in.
struct BuiltBody {
    int root = -1;
    int createdBy = 0;   // feature id
};

struct Build {
    Program prog;
    std::vector<BuiltBody> bodies;
    std::unordered_map<Tag, Frame> faces;              // the flat faces, by name
    std::unordered_map<int, Frame> sketchFrames;       // feature id -> its plane
    std::unordered_map<int, std::vector<Region>> sketchRegions;
    std::unordered_map<int, SolveReport> sketchSolve;
    Scope scope;
    int errors = 0;
    DV3 lo{0.0}, hi{0.0};                              // everything built
};

// Build `d` from the top: the parameters (with the active variant), every
// sketch solved (its dimensions evaluated: the sketch moves), every feature
// up to the rollback marker. Each feature's `error` and `info` are set.
Build rebuild(Design& d);

// The frame of one of the design's three planes.
Frame basePlane(int base);
// A face's name for people: "Extrude 2, end face", "Box 1, +Z face (copy 3)".
std::string faceName(const Design& d, Tag t);
// The sketch's frame as the last build placed it, or the XY plane.
Frame sketchFrame(const Build& b, int featureId);

// Cells across the longest side for each quality, and how far the simplified
// surface may stray from the true one (mm).
int cellsAcross(int quality);
double toleranceOf(int quality);
// Mesh every visible body; in the order of b.bodies (an empty mesh for a
// hidden one). False with `err` when one fails (the others are still there).
bool meshBodies(const Design& d, const Build& b, int quality, std::vector<SolidMesh>& out, std::string& err,
                const std::atomic<bool>* cancel = nullptr);

// Grams per cubic centimetre of the design's material, and the materials known.
double density(const std::string& material);
const std::vector<std::string>& materials();

// The design as JSON and back. load() keeps what it understands of a newer file.
void save(nlohmann::json& j, const Design& d);
void load(const nlohmann::json& j, Design& d);

// A starting design: a sketch on XY with a 40 x 30 rectangle, extruded 10 mm,
// parameters Width, Depth, Height.
Design starter();
// The showcase: a bracket -- a plate with its top edges rounded, four
// counterbored M3 holes (one, patterned), a boss filleted into it with a cup
// in it; nine parameters, an M4 and a Large variant.
Design demo();

// --- The scene object ---------------------------------------------------------------

// The material for a body's colour ("Part #5C9EDB").
fitzel::AssetId ensureMaterial(std::vector<MaterialDef>& materials, const glm::vec3& color);

// The design as an entity subtree with its origin at `at`: an Empty root
// carrying it (CadComponent), and one child per body (CadBodyComponent) --
// its mesh (metres, Y up), its colour, a static collider, smooth shading
// below 30 degrees. front() is the root.
//
// The root stands in the middle of everything built and is as big as it
// (its half), so a click in the viewport lands on the PART first -- the
// gizmo moves and turns the whole of it, the Inspector shows its parameters
// -- and a second click on the same spot on the body (the viewport's pick
// cycles through what overlaps). Where the design's origin is, relative to
// that middle, the root's CadComponent keeps (`centre`), so a rebuild that
// grows the part keeps its origin where it was in the scene.
// `meshes` as meshBodies() made them.
std::vector<Entity> entities(const Design& d, const std::vector<SolidMesh>& meshes,
                             std::vector<MaterialDef>& materials, int& entityCounter, const glm::vec3& at);

// A mesh in the editor's frame (metres, Y up), and back: for the panel's
// preview of a placed part.
EditMesh toEditMesh(const SolidMesh& m);

} // namespace cad

// The design a part was built from, on its root -- so the panel can re-open it
// and rebuild it. Saved with the scene and with a prefab. `revision` changes
// with every edit the panel makes, which is how it tells an undo from its own.
// `centre` is where the root stands in the design's own frame (metres, Y up):
// the middle of what was built, the design's origin at minus it.
class CadComponent : public ComponentBase {
public:
    nlohmann::json design;
    std::uint64_t  revision = 0;
    glm::vec3      centre{0.0f};

    std::unique_ptr<ComponentBase> clone() const override { return std::make_unique<CadComponent>(*this); }
    const char* typeId() const override { return "cad_design"; }
    const char* displayName() const override { return "Parametric design"; }
    const std::vector<Property>& props() const override {
        static const std::vector<Property> none;
        return none;   // its card is drawn by the Parametric design window (CadTool::card)
    }
    void save(nlohmann::json& j) const override {
        j["design"] = design;
        j["revision"] = revision;
        j["centre"] = {centre.x, centre.y, centre.z};
    }
    void load(const nlohmann::json& j) override {
        design = j.value("design", nlohmann::json::object());
        revision = j.value("revision", static_cast<std::uint64_t>(0));
        centre = glm::vec3(0.0f);
        if (const auto it = j.find("centre"); it != j.end() && it->is_array() && it->size() == 3)
            centre = glm::vec3((*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>());
    }
};

// Marks a body of a placed design (a child of the root above): which of the
// design's bodies it is, so a rebuild puts the new mesh into the SAME object --
// its id, its place in the hierarchy, the material, components and children
// given to it in the scene all stay.
class CadBodyComponent : public ComponentBase {
public:
    int index = 0;

    std::unique_ptr<ComponentBase> clone() const override { return std::make_unique<CadBodyComponent>(*this); }
    const char* typeId() const override { return "cad_body"; }
    const char* displayName() const override { return "Parametric design"; }
    const std::vector<Property>& props() const override {
        static const std::vector<Property> none;
        return none;   // the card shows its part's (CadTool::card)
    }
    void save(nlohmann::json& j) const override { j["index"] = index; }
    void load(const nlohmann::json& j) override { index = j.value("index", 0); }
};
