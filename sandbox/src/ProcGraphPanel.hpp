#pragma once

#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <imgui.h>

#include "ProcGraph.hpp"
#include "SceneTypes.hpp"   // Entity

namespace fitzel { class Texture; }

struct EditorContext;
struct ViewportFrame;

// The editor's "Procedural" window (View > Objects): the node graph of the
// selected procedural object, drawn, and the settings of the node picked in it.
// Every change cooks the graph into the object's mesh at once (see
// ProcGraph.hpp) and is one undo step.
//
// The wiring is the author's: a new node stands on its own until it is wired
// (only the first node of an empty graph becomes the output by itself). The
// canvas lays the graph out by itself until a node is moved by hand; from then
// on every node stays where it is, and "Arrange" lays it all out afresh.
//
// Dragging is offered and never required (see parkinson-tauglicher Editor):
//   - a wire: drag from a dot to its partner -- or click the one, then the
//     other (an output dot, then the node or input dot it should feed, or the
//     other way round); every wire can also be set from a list in the
//     settings. Pulling an input's wire off onto nothing takes it out.
//   - a node: drag it (it snaps to the grid when let go) -- or press "Move"
//     and click where it should go. Put down over a wire (dragged, moved, or
//     added from the menu there), a node with one input that is wired to
//     nothing yet goes into it: the wire's source feeds it, it feeds what the
//     wire fed. The wire lights up while a dragged node is over it;
//   - a number: a stepper, whose middle can be clicked to type a value.
//
// Nodes are picked like objects: a click takes one, Shift+click adds or takes
// one away, a drag on the empty canvas draws a box round several (A takes all,
// Alt+A none); dragging one of them moves them all. The Delete key (or X)
// removes the picked nodes -- while this window has the pointer or the
// keyboard, that key is its own and never removes an object of the scene.
// Shift+A (or a right-click on the empty canvas) opens the Add menu at the
// pointer; a right-click on a node, that node's menu. The middle button pans.
namespace procui {

class Panel {
public:
    struct Deps {
        EditorContext& ed;
        // Where a new object goes: a point about `dist` metres ahead, on the
        // ground (main's spawnPoint -- the 3D cursor when it is shown).
        std::function<glm::vec3(float)> spawnPoint;
        // The 3D cursor, when it is shown: where "Add point at the 3D cursor"
        // puts a curve's next point. False when there is none.
        std::function<bool(glm::vec3&)> cursor = {};
    };
    explicit Panel(Deps d);

    void draw(bool& show);
    // Into the Scene window, after the scene: the picked node's curves and
    // points over the object -- the selected points lit -- while this window
    // is open. Curves are never drawn by the renderer; this is where they are
    // seen. A Curve's own points get handles (see handles()).
    void viewport(const ViewportFrame& view);
    // Curve points as handles in the Scene window: those of the picked Curve,
    // and -- with a node further down picked (a Sweep, a Revolve, the output)
    // -- of every Curve upstream whose line reaches it moved only as a whole
    // (proc::carried(): through a Transform or the first of a row of copies
    // the handles move with it; a sweep's profile and the shape a Copy onto
    // points puts down have none). The input half, run ahead of the transform
    // gizmo so that a point under the pointer takes the click from it. A
    // click picks a point, a drag moves it in the plane the curve lies in (a
    // path on the ground stays on the ground, a profile standing up stays
    // standing; with Ctrl held at the grab, square to that plane instead),
    // snapped to a tenth of a metre in the curve's own numbers. The "+" halfway
    // along a stretch puts a new point there. Without any drag: the arrow keys
    // move the picked point half a metre (Shift: 2.5) as seen from the camera,
    // Page Up/Down square to the plane, the Delete key takes it off (and picks
    // the one before, so a second press never reaches the object; a curve keeps
    // two points). A click on the empty scene lets the point go. A drag, or a
    // burst of key presses, is one undo step; a click that never moved
    // changes nothing. Returns whether the left button is the handles' this
    // frame (one under the pointer, or a drag running): main keeps the gizmo
    // and click-to-select out of it then. The drawing is viewport()'s.
    // A Select points testing a box or a sphere gets handles too (shapeHandles()).
    bool handles(const ViewportFrame& view);

    // A new procedural object made from preset `i` (procpreset::list()),
    // selected, as one undo step. Returns its id. The window's tiles call this;
    // so does the harness -- and the Image editor's Trace to SVG, which sets
    // the drawing's file through `tweak` and names the object after it.
    int create(int preset, const std::function<void(proc::Graph&)>& tweak = {}, const std::string& name = {});
    // The same object WITHOUT putting it into the scene: cooked at the origin,
    // its maps baked into a material, ready to be copied. `tweak` sets the
    // preset's parameters first. For a generator that stands many copies of a
    // few kinds (the world generator's rocks): one bake per kind rather than
    // one per copy, and every copy still opens here as a graph.
    Entity make(int preset, const std::function<void(proc::Graph&)>& tweak = {});
    // Cook the graph of object `id` into its mesh -- what every change ends
    // with. Not an undo step by itself.
    void cookInto(Entity& e);
    // Write the maps painted since the last time (Rock texture) into the
    // project's textures/procedural folder now, instead of at the next pause.
    // The harness calls it; the window does it by itself.
    void writeBakes() { flushBakes(true); }
    // Show node `id` of the selected object's graph (its settings, its rim lit),
    // the canvas scrolled to it -- the one picked node.
    void pickNode(int id) {
        m_node = id;
        m_sel.clear();
        if (id >= 0) m_sel.push_back(id);
        m_scrollTo = true;
    }
    // The picked nodes (the one whose settings show is among them).
    const std::vector<int>& pickedNodes() const { return m_sel; }
    // Does this window own the keyboard this frame -- the pointer over it, or
    // it in focus, or a curve point picked while the pointer is on the scene?
    // Then the Delete key is its own: main must leave the scene be.
    bool ownsKeys() const { return m_keys || pointKeys(); }

    // The project's prefabs, for the Prefab node: their names (the picker),
    // and a fresh copy of one as scene entities, root first, ids taken from
    // `counter` (main: findPrefab + prefab::instantiate). Set after
    // construction, because main's prefab cache is made later than this panel.
    std::function<std::vector<std::string>()>                                 prefabNames;
    std::function<std::vector<Entity>(const std::string& name, int& counter)> spawnPrefab;

    // "Bake to mesh" (the Inspector's Procedural card, and this window): object
    // `id` keeps the mesh its graph cooked and loses the graph; the prefabs the
    // graph placed under it stay where they are, as ordinary objects. One undo step.
    void bake(int id);
    // The Realize node's look into a prefab (main hands this to proc::prefabMesh):
    // its mesh parts in its root's space, each face in its part's material. False
    // for an unknown prefab or one holding a model, light, script or the like.
    bool realizePrefab(const std::string& name, EditMesh& out);

    // The object's parameters as a panel of their own (see proc::Parm), for
    // the Inspector's Procedural card: the controls its author laid out, set
    // here as they are in this window -- each change cooks and is one undo
    // step of this panel's. Returns whether it changed the graph this frame
    // (the Inspector then leaves the undo step to it).
    bool parmCard(int id);
    // Bring the Parameters page up (the next time the window draws).
    void showParms() { m_tab = 1; }

    // For the harness (procpanelcheck): told where each control it may click
    // was drawn this frame, by name -- "add", "add:tube", "node:hub", "out:hub",
    // "in:merge1:0", "radius+", "size.x=" ... Unset in the editor.
    std::function<void(const std::string&, ImVec2, ImVec2)> probe;

private:
    // Is the keyboard a picked curve point's this frame? Only in a frame
    // handles() ran and found one picked with the pointer on the scene.
    bool pointKeys() const { return m_ptKeys && m_ptKeysFrame == ImGui::GetFrameCount(); }
    Entity* target();
    // Every change to a graph goes through here: the object as it was is kept
    // for undo (once per interaction), `fn` changes the graph, and it cooks --
    // unless `cook` is false, for what does not change the result (moving a
    // node on the canvas).
    void change(Entity& e, const std::function<void(proc::Graph&)>& fn, bool cook = true);
    void commit();

    void toolbar(Entity& e, ProcGraphComponent& pg);
    void canvas(Entity& e, ProcGraphComponent& pg);
    void settings(Entity& e, ProcGraphComponent& pg);
    void newObjectTiles();
    // handles() for a Select points node that tests a box or a sphere: its
    // centre, its six faces (the box) or its radius at six points (the sphere).
    bool shapeHandles(const ViewportFrame& view, Entity& e, ProcGraphComponent& pg,
                      const MeshComponent& mc, proc::Node& node);
    // The node whose geometry the overlay draws and whose curves have handles:
    // the picked one, else (another object's pick, or none) the output.
    int shownNode(const Entity& e, const proc::Graph& g) const;
    void addNode(Entity& e, const std::string& kind);
    // Take the picked nodes out, as one undo step.
    void removePicked(Entity& e);
    // Put the prefabs the last cook of object `owner` asked for into the scene
    // (see ProcMadeComponent), unless the ones there already are those.
    void placePrefabs(int owner);
    // The objects a graph placed under `owner`, whole subtrees, in scene order.
    std::vector<Entity> madeUnder(int owner) const;
    // The settings of `n` (a copy, the graph's `g` beside it for the values
    // its expressions give). A setting's name opens what it can follow:
    // promote it to a parameter, follow one, write an expression, keep the
    // value. A promote is the graph's to do: the key comes back in `promote`.
    bool drawProps(proc::Node& n, const proc::Graph& g, std::string& promote);
    // The parameters' values as their panel: `work` drawn and changed (a copy
    // of g.parms -- the hide / disable whens read `g`). `where` tells the
    // probe apart ("parm:" here, "card:" on the Inspector).
    bool drawParmValues(const proc::Graph& g, std::vector<proc::Parm>& work, const char* where);
    // The Parameters page: the panel, or (Edit interface) its layout.
    void parmsPage(Entity& e, ProcGraphComponent& pg);
    void parmEditor(Entity& e, ProcGraphComponent& pg);
    // The pickers a material and a prefab setting have, by name.
    bool materialCombo(std::string& s, float width, const std::string& key);
    bool prefabCombo(std::string& s, float width, const std::string& key);
    // The SVG node's file: the project's .svg files, and Browse... for one elsewhere.
    bool fileCombo(std::string& s, float width, const std::string& key);
    // One parameter's row of the panel (its widget by kind; a label is a
    // heading, a separator a line). True when its value changed.
    bool parmWidget(proc::Parm& p, const std::string& key);
    void refreshInfo(const Entity& e, const ProcGraphComponent& pg);

    // --- Painted textures (ProcGraphBakes.cpp) ---------------------------------------
    // A graph's bakes (proc::Bake) become library materials of the object's
    // own: the faces wearing a bake's stand-in get the material instead, the
    // maps go onto the GPU at once -- in place, so a slider dragged repaints
    // the rock as it moves -- and into PNG files once the editing pauses (a
    // PNG of a 1024 map takes longer to write than a frame). A material that
    // another object wears too -- a copy made before the change -- is left to
    // it, and the changed object gets a new one.
    void resolveBakes(Entity& e, ProcGraphComponent& pg, const proc::Geo& geo, EditMesh& m);
    // Every frame, whether the window is open or not: an object whose
    // material holds another bake than its own graph's (undo went back past
    // a repaint, a copy is still on the old one) is painted again, and maps
    // waiting to be written are, once nothing moved for a moment.
    void syncBakes();
    void flushBakes(bool now);
    // Does anything but object `id` wear `mat` and need it to show something
    // other than bake `want`?
    bool wornElsewhere(int id, const fitzel::AssetId& mat, std::uint64_t want) const;
    struct BakeWrite {
        std::shared_ptr<const proc::BakedMaps> maps;
        std::uint64_t hash = 0;
        int frame = 0;   // when it was painted
    };
    // The PNGs are written on threads of their own; their ids are taken once
    // the files are there.
    struct BakeJob {
        fitzel::AssetId   material;
        std::string       stem;
        std::future<bool> done;
    };
    std::unordered_map<fitzel::AssetId, BakeWrite>     m_bakeWrite;   // material -> maps to write
    std::vector<BakeJob>                               m_bakeJobs;
    // material -> the bake its maps hold now: on the GPU once painted this
    // session, else what the note beside its files says (0: no files).
    std::unordered_map<fitzel::AssetId, std::uint64_t> m_bakeShown;
    std::string m_bakeNote;   // said once: there is no project to write maps into
    // The textures made here from memory: written over in place by the next
    // painting, as a material's own files' textures are.
    std::vector<std::weak_ptr<fitzel::Texture>> m_bakeTex;

    Deps m_d;
    int  m_node = -1;          // the node whose settings are shown
    int  m_nodeOf = -1;        // ...in this object's graph
    // The interaction being edited: whose, and how it was before it -- the
    // object and the prefabs its graph had placed under it.
    int    m_editId = -1;
    Entity m_before;
    std::vector<Entity> m_madeBefore;
    // What the last cook asked to be placed, for placePrefabs at the end of
    // the frame (owner -1: nothing waiting).
    int                         m_placeFor = -1;
    std::vector<proc::Instance> m_placeList;
    glm::vec3                   m_placePivot{0.0f};
    // What the last cook said about each node (faces, errors), for the graph
    // it was made from.
    proc::CookInfo m_info;
    int            m_infoFor = -1;
    std::size_t    m_infoHash = 0;
    // A wire being made by two clicks: from an output (node id), or into an
    // input (node id + slot). -1 when none.
    int m_wireFrom = -1;
    int m_wireTo = -1, m_wireToSlot = 0;
    char m_name[64] = {};
    int  m_nameFor = -1;
    std::string m_note;        // the last refusal ("that would make a loop")
    // A preset asked for this frame, made once the drawing is done: a new
    // object grows the scene's entity list, and the object being drawn lives
    // in that list.
    int  m_pendingCreate = -1;
    // The same for "Bake to mesh" pressed in this window: it takes the graph
    // off the object being drawn.
    int  m_pendingBake = -1;
    // The canvas: its zoom (the node text size, relative to the editor's), a
    // request to fit the whole graph in, and one to bring the picked node into
    // view -- set by everything that picks a node somewhere other than on the
    // canvas itself (opening an object, Add, Delete, a list).
    float m_zoom = 1.0f;
    bool  m_fit = false;
    bool  m_scrollTo = true;
    // The picked nodes, and whether the keyboard is this window's.
    std::vector<int> m_sel;
    bool             m_keys = false;
    // A node being dragged: which, where the picked nodes were when the press
    // began (in text heights), and whether it has moved yet (a press that never
    // moved is a click). A wire being dragged out of an output dot, or into an
    // input dot. A box being drawn round nodes: where it started (canvas units).
    int       m_dragNode = -1;
    std::vector<std::pair<int, glm::vec2>> m_dragFrom;
    bool      m_dragMoved = false;
    bool      m_boxing = false;
    glm::vec2 m_boxFrom{0.0f};
    // The Add menu at the pointer: where the new node goes (text heights) and
    // what is typed into its search field.
    glm::vec2 m_addAt{0.0f};
    char      m_addFilter[48] = {};
    bool      m_addFocus = false;
    int       m_menuNode = -1;   // the node a right-click opened its menu on
    int       m_wireDragFrom = -1;
    int       m_wireDragTo = -1, m_wireDragToSlot = 0;
    // "Move" pressed for this node: the next click on the canvas puts it there.
    int       m_moveArmed = -1;
    // Was the window open this frame (the overlay shows only then), and the
    // object whose settings are being drawn (a Curve's "at the 3D cursor").
    bool      m_open = false;
    Entity*   m_drawing = nullptr;
    // What the overlay draws: the picked node's geometry, cooked again only
    // when the graph or the pick changed.
    proc::Geo   m_overlay;
    std::size_t m_overlayHash = 0;
    int         m_overlayNode = -1, m_overlayFor = -1;
    // The curve handles (handles()): the picked point -- of which node, of
    // which object -- and what is under the pointer (a point, or the "+" of
    // the stretch after point i, each of which node). A drag: whether it has gone past the drag
    // threshold yet, whether it lifts (Ctrl at the grab), the axis it does not
    // move along, where the point was, how far the pointer's hit on the plane
    // sat from it, and where the press was. A burst of nudges still open.
    int       m_pt = -1, m_ptNode = -1, m_ptFor = -1;
    int       m_ptHover = -1, m_plusHover = -1;
    int       m_ptHoverNode = -1, m_plusHoverNode = -1;
    bool      m_ptDrag = false, m_ptMoved = false, m_ptLift = false;
    int       m_ptAxis = 1;
    glm::vec3 m_ptStart{0.0f}, m_ptGrab{0.0f};
    ImVec2    m_ptPress{0.0f, 0.0f};
    bool      m_ptNudge = false;
    bool      m_ptKeys = false;     // a point picked, the pointer on the scene...
    int       m_ptKeysFrame = -1;   // ...in this frame (see pointKeys())
    bool      m_ptScroll = false;   // bring the picked point's row into view
    // The Select points' box or sphere as handles (shapeHandles()): 0 the
    // centre, 1 + 2*axis + (0 the + side, 1 the - side) a face (the box) or
    // the radius there (the sphere); -1 none. The one under the pointer, the
    // one held, and what the shape was at the press (the drag is absolute
    // from there, like a curve point's): centre, size, radius, the grab's
    // offset from the centre on the ground, whether Ctrl lifted it.
    int       m_shHover = -1, m_shHeld = -1;
    bool      m_shDrag = false, m_shMoved = false, m_shLift = false;
    glm::vec3 m_shCenter{0.0f}, m_shSize{0.0f}, m_shGrab{0.0f};
    float     m_shRadius = 0.0f;
    ImVec2    m_shPress{0.0f, 0.0f};
    char m_matFilter[64] = {};
    // The settings pane's page (0: the picked node, 1: the object's
    // parameters), whether the parameters show as their panel or as its
    // layout (Edit interface), and the parameter whose definition is open.
    int  m_tab = 0;
    bool m_editIface = false;
    int  m_parmSel = -1;
    // An expression field to take the keyboard next frame ("node:key").
    std::string m_exprFocus;
};

} // namespace procui