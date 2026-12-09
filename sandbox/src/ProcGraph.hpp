#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "Component.hpp"   // ComponentBase, Property
#include "EditMesh.hpp"

// --- Procedural graphs: a small Houdini --------------------------------------
// An object described by a network of nodes instead of by its faces: a tube, a
// torus, copies of a spoke round a hub, every hull face given a panel, the caps
// dressed in another material. Each node takes the geometry of the nodes wired
// into it and makes new geometry; the node with the OUTPUT flag is what the
// object shows. Change a number anywhere and everything downstream is made
// again, which is the whole point -- a space station's ring is one radius,
// not two hundred faces to move by hand.
//
// What comes out is an ordinary modelled mesh (MeshComponent). The graph lives
// beside it on the same object (ProcGraphComponent) and is "cooked" into that
// mesh whenever it changes, so everything that already knows meshes -- the
// renderer, picking, physics, the modifier stack, prefabs, export -- knows a
// procedural object without hearing of graphs. The scene file keeps both: the
// game never cooks, and an object whose graph is removed simply keeps the mesh
// it had, to be modelled by hand from there.
//
// Open by construction, like the modifier stack: a node kind is a class with
// its settings as Property rows (fields and file keys for free) and a cook(),
// plus one line in the registrar at the bottom of ProcNodes.cpp. The graph, the
// file format and the editor know nothing about any particular kind.
namespace proc {

// --- What flows along a wire ----------------------------------------------------
// A line through points of its own: a circle's rim, a path, a profile. Curves
// are not drawn in the game -- they are what faces are made FROM (swept into a
// pipe, turned into a dome, filled, copied onto) -- and the editor draws them
// over the scene while the graph is open.
//
// A `loose` curve is no line at all but a set of points -- what Mesh to points
// makes of a surface: copied onto, selected and deleted like a curve's points,
// but never swept, turned or resampled, and drawn as dots. Its `nrm` keeps
// which way the surface faced at each point, so a copy can still stand on it.
struct Curve {
    std::vector<glm::vec3> pts;
    std::vector<char>      sel;   // per point, parallel to pts (see Geo::hasSel)
    std::vector<glm::vec3> nrm;   // per point, parallel to pts; empty = straight up
    bool                   closed = false;
    bool                   loose  = false;
    // What this line stands for inside a building, "" for a plain line. The
    // interior nodes speak through it (ProcNodesInterior.cpp): a closed curve
    // tagged with a room kind ("kitchen") is a room's floor outline, and
    // "door", "window", "stair", "low" and "storey" are what a room has to keep
    // clear of. A copy, a move and a merge keep it; a step that makes new lines
    // from old ones does not.
    std::string            tag;
    // A room's clear height, a "low" zone's headroom. 0 = nobody said.
    float                  height = 0.0f;

    // Which way is up at point `i`: the surface it came from, else +Y.
    glm::vec3 normalAt(int i) const {
        return (i >= 0 && i < static_cast<int>(nrm.size())) ? nrm[static_cast<std::size_t>(i)]
                                                           : glm::vec3(0.0f, 1.0f, 0.0f);
    }
};

// The geometry a node makes: faces (the EditMesh -- the only part the object
// finally shows), curves, and which of the points are selected.
//
// The selection is Houdini's point group, one per stream: a Select points node
// makes it, the nodes after it act on it (copy onto the selected points, move
// only them, delete them, dress the faces between them), and while no
// selection exists every point counts as selected -- a step that reads the
// selection does the whole thing when nobody has narrowed it down. A step that
// rebuilds the faces (subdivide, thicken, lattice) renumbers their corners, so
// the faces' part of the selection is gone after it; the curves' part stays.
// A prefab placed by the graph: which one (by name, as the project's prefabs
// folder lists it) and where, in the graph's space. A graph does not hold
// prefabs -- it says where they go; the editor puts real objects there (see
// ProcMadeComponent), so their models, lights and scripts are all theirs.
struct Instance {
    std::string prefab;
    glm::mat4   xf{1.0f};
};

// A texture a node painted for its faces (Rock texture): the maps of one
// material, made for the coordinates it gave those faces. A graph holds no
// materials -- the library does -- so the faces wear a stand-in id, `slot`,
// until the editor puts the maps into a library material of the object's own
// and that material on them (ProcGraphPanel). The game never sees a slot: it
// loads the mesh the editor saved. A bake travels with the faces that wear its
// slot -- through copies, merges and moves -- and is dropped by the step after
// which none do.
struct BakedMaps {
    int w = 0, h = 0;
    std::vector<std::uint8_t> color, normal, orm;   // RGBA, top row first, as a PNG keeps them
    float roughness = 1.0f;                          // the ORM map's mean roughness, 0..1
};
struct Bake {
    std::string                      key;        // the node's name (unique in its graph)
    fitzel::AssetId                  slot;       // the stand-in its faces wear
    std::uint64_t                    hash = 0;   // everything the maps were made from
    std::shared_ptr<const BakedMaps> maps;
};
// The stand-in id for the bake of node `key`: the same on every cook.
fitzel::AssetId bakeSlot(const std::string& key);

struct Geo {
    EditMesh              mesh;
    std::vector<char>     meshSel;   // per mesh corner, parallel to mesh.verts
    std::vector<Curve>    curves;
    std::vector<Instance> instances; // moved, copied and merged like the rest
    std::vector<Bake>     bakes;     // textures painted for some of the faces
    bool                  hasSel = false;

    // Point `i` of the faces / of curve `c`: selected (or no selection made).
    bool meshPicked(int i) const {
        return !hasSel || (i >= 0 && i < static_cast<int>(meshSel.size()) && meshSel[static_cast<std::size_t>(i)]);
    }
    static bool curvePicked(const Curve& c, int i, bool hasSel) {
        return !hasSel || (i >= 0 && i < static_cast<int>(c.sel.size()) && c.sel[static_cast<std::size_t>(i)]);
    }
    // Bring the selection up to the point counts (new points unselected).
    void syncSel();
    // Forget the selection of the faces' corners (after their renumbering).
    void dropMeshSel() { if (hasSel) meshSel.assign(mesh.verts.size(), 0); }
    std::size_t pointCount() const;
    std::size_t selectedCount() const;   // 0 while no selection exists
};

// One node of a graph.
class Node {
public:
    virtual ~Node() = default;
    virtual std::unique_ptr<Node> clone() const = 0;
    virtual const char* typeId() const = 0;        // stable id (the scene file)
    virtual const char* displayName() const = 0;   // the editor's name for the kind
    // Its settings: the fields the editor draws and the keys the file keeps.
    virtual const std::vector<Property>& props() const = 0;

    // How many inputs it shows. A shape has none, a transform one, "copy to
    // points" two. A variadic node (Merge) takes as many as are wired into it.
    virtual int  inputSlots() const { return 0; }
    virtual bool variadic() const { return false; }
    virtual const char* inputName(int slot) const { return slot == 0 ? "Input" : "Input 2"; }

    // Make `out` (empty on entry) from the inputs, one per slot, null where a
    // slot is not wired. Returns "" or what went wrong, in a few words for the
    // node's tooltip; a node that fails gives empty geometry and the rest of
    // the graph goes on with it.
    virtual std::string cook(const std::vector<const Geo*>& in, Geo& out) const = 0;

    // Where what comes in at `slot` ends up in what this node makes: moved as
    // a whole by `xf` -- the identity for most steps, which add to their input
    // or work on it where it is (a path swept into a pipe, a profile turned
    // from where it stands, a footprint pulled up) -- or nowhere one matrix
    // can say (false): copied onto other points, laid along a path, moved by
    // what only the cook knows. Asked of the node as the cook sees it (its
    // expressions worked out). The editor puts a Curve's point handles on what
    // a node downstream shows through this (carried()).
    virtual bool carries(int slot, glm::mat4& xf) const {
        (void)slot;
        xf = glm::mat4(1.0f);
        return true;
    }

    int              id = 0;
    std::string      name;      // unique within its graph: "tube1", "ring"
    std::vector<int> inputs;    // node ids, one per slot; -1 = not wired
    // Houdini's bypass flag: the node passes its first input through untouched
    // (a shape gives nothing). The quickest way to see what a step does.
    bool             bypass = false;
    // Where the node sits on the editor's canvas, in text heights (so it keeps
    // its place at every zoom) -- once someone has placed it. Until then the
    // canvas lays the graph out by itself. Not part of what the node makes.
    glm::vec2        pos{0.0f};
    bool             placed = false;
    // Houdini's channel expressions: a setting (by its file key; one number of
    // a Vec3 as "key.x", "key.y", "key.z") that is not a number of its own but
    // follows a formula over the graph's parameters and the other nodes'
    // settings -- "ring_radius - ring.width / 2". The cook works it out first
    // and cooks the node with the result; the field itself keeps the last value
    // it had by hand, so taking the expression off leaves a number where it was
    // (the editor writes the result in at that moment). A Text setting's
    // expression is the text with "$name" / "${name}" filled in -- a material
    // shared by every node that says "$hull". Ordered, so a file saves the same.
    std::map<std::string, std::string> exprs;
};

// The boilerplate half of a kind: T only declares its settings and cook().
template <class T>
class NodeOf : public Node {
public:
    std::unique_ptr<Node> clone() const override {
        return std::make_unique<T>(static_cast<const T&>(*this));
    }
};

struct TypeInfo {
    std::string typeId;
    std::string displayName;
    std::string category;   // the Add menu's section: "Shapes", "Copies", ...
    std::string tip;        // what it does, a line or two for the Add menu
    std::function<std::unique_ptr<Node>()> make;
};
void registerType(TypeInfo info);
const std::vector<TypeInfo>& registry();
const TypeInfo* typeInfo(const std::string& typeId);
// A fresh node of this kind with its default settings (no id, no name), or null.
std::unique_ptr<Node> make(const std::string& typeId);

// --- Parameters: the object's own controls ------------------------------------
// Houdini's parameter interface (Type Properties) in small: named values the
// graph owns, laid out as a panel of their own -- in the Procedural window and
// on the object's Inspector card -- so a procedural object is set up by a
// handful of sliders that mean something ("Ring radius", "Spokes") instead of
// by hunting through nodes. A node's setting follows one by an expression
// (Node::exprs); one parameter can drive as many settings as want it, and a
// setting's formula can mix several. Labels and separators are parameters with
// no value, for laying the panel out; every parameter can sit under a folder
// heading, and be hidden or greyed out by an expression of its own ("hide
// when", "disable when" -- "!windows" hides the window settings while the
// windows are off).
// Stored by index, so new kinds are only ever appended.
enum class ParmType { Float = 0, Int, Toggle, Vector, Menu, String, Material, Prefab, Label, Separator };
const std::vector<std::string>& parmTypeLabels();
// Does a parameter of this kind carry a value (a label does not)?
bool parmHasValue(ParmType t);
// Is its value text (a String, a Material, a Prefab) rather than numbers?
bool parmIsText(ParmType t);

struct Parm {
    ParmType    type = ParmType::Float;
    std::string name;     // what an expression calls it: "ring_radius"
    std::string label;    // what the panel says: "Ring radius"
    std::string folder;   // the heading it sits under ("" = none)
    std::string tip;      // the panel's tooltip
    // A number's range (bounded when max > min) and one click of its stepper.
    float       min = 0.0f, max = 0.0f, step = 0.1f;
    // The value: x for Float / Int / Toggle / Menu (the item's index), all of
    // it for a Vector; text for a String, a Material (its GUID), a Prefab (its
    // name).
    glm::vec3   value{0.0f};
    std::string text;
    std::vector<std::string> items;   // a Menu's choices
    std::string hideWhen, disableWhen;   // expressions; "" = never
};

// A network of nodes. Nodes are kept in the order they were made; the wiring
// is by id, so that order means nothing to the result.
struct Graph {
    std::vector<std::unique_ptr<Node>> nodes;
    // The object's own controls, in the order the panel shows them.
    std::vector<Parm> parms;
    int output = -1;   // the node the object shows (-1: none)
    int nextId = 1;

    Graph() = default;
    Graph(const Graph& o) { *this = o; }
    Graph& operator=(const Graph& o);
    Graph(Graph&&) = default;
    Graph& operator=(Graph&&) = default;

    Node*       find(int id);
    const Node* find(int id) const;
    // A name nobody in the graph has yet: "tube" -> "tube1", "tube2", ...
    std::string uniqueName(const std::string& base) const;
    // Take `n` in, give it an id and (if it has none) a name. Returns it.
    Node& add(std::unique_ptr<Node> n);
    // Take node `id` out. Whatever it fed is fed by its first input instead, so
    // deleting a step out of a chain closes the chain; the output flag moves the
    // same way.
    void remove(int id);
    // Would wiring `source` into `consumer` make a loop (consumer upstream of
    // source, or the same node)?
    bool wouldCycle(int consumer, int source) const;
    // Wire `source` (-1: nothing) into slot `slot` of `consumer`. Refuses a loop.
    // A variadic node's slot equal to its input count appends.
    bool connect(int consumer, int slot, int source);
    // Ids of every node `id` depends on, itself included.
    std::vector<int> upstream(int id) const;
    // Has anyone placed a node by hand? Then the canvas keeps every node where
    // it is; otherwise it arranges them all.
    bool placedByHand() const;

    Parm*       parm(const std::string& name);
    const Parm* parm(const std::string& name) const;
    // A parameter name nobody has yet, from `base` made into a name an
    // expression can say ("Ring radius" -> "ring_radius", then "ring_radius2").
    std::string uniqueParmName(const std::string& base) const;

    void save(nlohmann::json& j) const;
    void load(const nlohmann::json& j);
};

// What a cook found out about each node it ran, for the editor: the size of
// what each one made and anything that went wrong.
struct CookInfo {
    std::unordered_map<int, std::string> errors;   // node id -> message
    std::unordered_map<int, std::size_t> faces;    // node id -> faces it made
    std::unordered_map<int, std::size_t> corners;  // node id -> points it made (faces' and curves')
    std::unordered_map<int, std::size_t> curves;   // node id -> curves it made
    std::unordered_map<int, std::size_t> selected; // node id -> points selected (with a selection)
    std::unordered_map<int, std::size_t> prefabs;  // node id -> prefabs it places
    double ms = 0.0;
};

// Everything node `id` makes, cooking whatever it needs upstream once each.
// An unknown id, or a loop that a hand-edited file smuggled in, gives nothing
// (and an error in `info`).
Geo cookGeo(const Graph& g, int id, CookInfo* info = nullptr);
// ...and the faces of it: what an object cooked from the graph shows.
EditMesh cook(const Graph& g, int id, CookInfo* info = nullptr);
// The faces of `g` as an object shows them: corners no face uses dropped,
// parallel arrays nobody filled left empty.
EditMesh facesOf(const Geo& g);

// The nodes whose geometry reaches node `id` moved only as a whole (see
// Node::carries), `id` itself first, each with the matrix from its own space
// to where `id` shows it. A bypassed node passes its first input through as
// it is. A node reached along several wires is listed once, by the first that
// carries it; one reached only through a copy onto points or a sweep's
// profile is not listed at all.
struct Carried {
    int       node = -1;
    glm::mat4 xf{1.0f};
};
std::vector<Carried> carried(const Graph& g, int id);

// One number for everything that decides the result: the graph as the file
// keeps it, less where the nodes sit on the canvas -- moving a node is not a
// reason to cook. What the editor compares to know a cook is out of date.
std::size_t hashOf(const Graph& g);

// Make what node `id` makes part of the object (the editor's "Merge into
// output" button): wired into the output when that is a Merge, else a new
// Merge of the old output and it becomes the output. With no output yet, `id`
// simply becomes it.
void mergeIntoOutput(Graph& g, int id);

// A prefab's faces, for the Realize node: every mesh part of prefab `name` in
// its root's space, each face wearing its part's material. False when there is
// no such prefab, or it holds anything a mesh cannot carry (a model, a light, a
// script ...) -- such a prefab stays an instance, placed as real objects. The
// editor sets this (it knows the project's prefabs); unset, every instance stays.
using PrefabMeshFn = std::function<bool(const std::string& name, EditMesh& out)>;
PrefabMeshFn& prefabMesh();

// The folder a node's file is read from when its setting is not a full path
// (the SVG node's drawing): the open project's. The editor sets this; unset, a
// name is read as it stands, from the working directory.
using ProjectDirFn = std::function<std::string()>;
ProjectDirFn& projectDir();
// `file` as a path to open: a full path as it is, else under projectDir().
std::string resolveFile(const std::string& file);
// The other way: a file inside the project as its path from there (what a
// node keeps, so the project can move), anything else as it is.
std::string relativeFile(const std::string& path);

// --- Expressions ------------------------------------------------------------------
// A formula over numbers, the graph's parameters and the other nodes' settings,
// in the shape Houdini's expressions have:
//   ring_radius * 2 + 1          a parameter, by name
//   size.x                       one number of a Vector parameter
//   hub.radius   hub.center.y    a setting of node "hub" (after its own expression)
//   ch("hub/radius")             the same, said the Houdini way
//   + - * / % ^  ( )  == != < <= > >=  && || !  a ? b : c
//   sin cos tan asin acos atan atan2 (degrees, as in Houdini) abs sign min max
//   clamp floor ceil round frac sqrt pow exp log lerp fit fit01 smooth rand
//   if(c, a, b)   pi  tau  true  false
// True is 1, false 0; a number is true when it is not 0.
struct ExprResult {
    double      value = 0.0;
    std::string error;   // "" = it worked
    bool ok() const { return error.empty(); }
};
ExprResult evalExpr(const Graph& g, const std::string& expr);
// A Text setting's expression: "$name" and "${name}" (also "${hub.material}")
// replaced by what they name -- a text parameter's text, a number written out.
// "$$" is a dollar sign.
std::string evalText(const Graph& g, const std::string& tmpl, std::string* error = nullptr);

// Node `n` as the cook sees it: a copy with every expression worked out into
// its field -- a Float clamped to its range, an Int rounded, a Toggle true
// unless 0, a choice one of its labels. Null when `n` has no expressions (cook
// `n` itself). An expression that fails leaves its field as it was and says so
// in `error` ("radius: no parameter or node called 'radus'").
std::unique_ptr<Node> resolved(const Graph& g, const Node& n, std::string* error = nullptr);
// The value setting `key` of node `n` has now (after its expression), as text
// for the editor to show beside the formula -- or what went wrong.
std::string shownValue(const Graph& g, const Node& n, const std::string& key);

// Is this parameter hidden / greyed out right now (its hideWhen / disableWhen)?
bool parmHidden(const Graph& g, const Parm& p);
bool parmDisabled(const Graph& g, const Parm& p);
// The settings ("node.key") whose expressions mention parameter `name`.
std::vector<std::string> parmUsers(const Graph& g, const std::string& name);
// Parameter `from` is called `to` from now on: every expression that named it
// (and every hide / disable when) says the new name.
void renameParm(Graph& g, const std::string& from, const std::string& to);
// Take parameter `name` out. Every setting that followed it keeps the value it
// had, as an ordinary number: its expression is worked out one last time.
void removeParm(Graph& g, const std::string& name);
// Setting `key` of node `n` stops following its expression and keeps the
// value it gives now.
void freezeExpr(const Graph& g, Node& n, const std::string& key);
// A new parameter made from setting `pr` of node `n` (Houdini's "promote"):
// its kind, range and value from the setting, a name from its key -- and the
// setting follows it from now on. Returns the parameter's name ("" when the
// setting is not one a parameter can carry).
std::string promote(Graph& g, Node& n, const Property& pr);
// Can a setting of this kind follow parameters of that one?
bool linkable(PropKind k, ParmType t);
// The expression that makes a setting follow parameter `p` as it is
// ("ring_radius", "size.x" for the X of a Vector, "$hull" for a text).
std::string linkExpr(const Parm& p, PropKind k, int component = -1);

// --- Shared helpers for the node kinds and the editor -------------------------

// Which faces a node acts on. The same choice on every node that picks faces
// (extrude, panels, material, delete), so it reads the same everywhere. "Away
// from axis" is the outside of anything round the Y axis -- a ring's outer
// wall, a hub's skin -- and "toward axis" its inside.
// "Between selected points" is every face all of whose corners are selected:
// how a Select points node reaches the faces. Stored by index, so new choices
// are only ever appended.
enum class FaceSet {
    All = 0, Up, Down, Sides, PosX, NegX, PosZ, NegZ, AwayFromAxis, TowardAxis,
    SelectedPoints
};
const std::vector<std::string>& faceSetLabels();
// The faces of `g.mesh` in `set`, then a random `share` of them (0..1, by `seed`).
std::vector<int> pickFaces(const Geo& g, FaceSet set, float share, int seed);

// The normal at each corner of `m`: the faces round it, weighted by area.
// Straight up for a corner no face uses.
std::vector<glm::vec3> cornerNormals(const EditMesh& m);

// A Curve node's points as its file keeps them -- "x y z; x y z; ..." -- and back.
std::vector<glm::vec3> parsePoints(const std::string& s);
std::string formatPoints(const std::vector<glm::vec3>& pts);

// The die every random choice in a graph rolls: the same index and seed give
// the same number in [0, 1) on every cook, so a panel that stuck out stays out.
float random01(int index, int seed);

} // namespace proc

// The tag on a prefab the graph of its parent placed (a Prefab node). Every
// cook that changes the list of placed prefabs takes the tagged objects away
// and puts new ones down; `sig` says which list a tagged object came from, so
// a cook that changes only the faces leaves them alone. Untagged children are
// the author's and are never touched.
class ProcMadeComponent : public ComponentBase {
public:
    std::string sig;

    std::unique_ptr<ComponentBase> clone() const override {
        return std::make_unique<ProcMadeComponent>(*this);
    }
    const char* typeId() const override { return "procmade"; }
    const char* displayName() const override { return "Placed by a graph"; }
    const std::vector<Property>& props() const override {
        static const std::vector<Property> none; return none;
    }
    void save(nlohmann::json& j) const override;
    void load(const nlohmann::json& j) override;
};

// The component that carries an object's graph. The cooked result is the
// object's MeshComponent; this keeps what made it.
class ProcGraphComponent : public ComponentBase {
public:
    proc::Graph graph;
    // Where the graph's origin sits in the object's mesh. A mesh is kept
    // centred on its object (normalizeMeshEntity), so a cook whose result
    // grew to one side moves the object by that much and shifts the mesh back;
    // remembering the shift is what lets the next cook put its geometry in the
    // same place instead of creeping.
    glm::vec3   pivot{0.0f};
    // The library materials the graph's painted textures went into, by the
    // painting node's name: which material, and the bake (proc::Bake::hash)
    // its maps hold. A copy of the object shares the material until one of
    // the two is changed; the changed one then gets a material of its own.
    struct Baked {
        fitzel::AssetId material;
        std::uint64_t   hash = 0;
    };
    std::map<std::string, Baked> baked;

    std::unique_ptr<ComponentBase> clone() const override {
        return std::make_unique<ProcGraphComponent>(*this);
    }
    const char* typeId() const override { return "procgraph"; }
    const char* displayName() const override { return "Procedural"; }
    // Bespoke editor (the Procedural window); the graph is not a property list.
    const std::vector<Property>& props() const override {
        static const std::vector<Property> none; return none;
    }
    void save(nlohmann::json& j) const override;
    void load(const nlohmann::json& j) override;
};