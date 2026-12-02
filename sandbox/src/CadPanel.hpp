#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <glm/glm.hpp>
#include <imgui.h>

#include "CadDesign.hpp"

class CommandStack;
class Document;
class Selection;

// The editor's "Parametric design" window: Fusion 360's way of making a part,
// on the kernel of CadDesign.hpp. Across the top the tools that add the next
// feature, then the timeline -- every feature in the order it is built, a
// marker to roll back to, a click to select one. Below the part itself,
// drawn in the window and turned with the view's buttons, where a click on a
// face picks it (to sketch on, to leave open in a shell, to mirror across);
// or, while a sketch is open, the sketch: lines, rectangles, circles, arcs,
// points and fillets drawn with the mouse, constraints from the selection with
// one click, dimensions that are expressions. Beside it (or under it, when the
// window is docked narrow) what the selected feature is made of, the
// parameter table, the variants and the bodies with their volumes and weights.
//
// Every button is a picture (CadIcons.hpp) with its name and what it does in
// the tooltip; words are left for what has no shape -- numbers, names.
//
// A PART IS AN OBJECT IN THE SCENE LIKE ANY OTHER, and the window works on
// whichever one is selected: click a part in the viewport or the Hierarchy and
// the window edits it -- no "edit" step. The scene objects are an Empty root
// carrying the design (CadComponent) as big as the part, so a click picks the
// whole of it, and a child per body (CadBodyComponent). The Inspector shows
// the part's parameters on both (card()), so a part placed from a prefab is
// made wider or swapped to its M4 variant without opening this window.
//
// Every edit builds a draft at once for the window, then the design's own
// quality on a worker thread; when that lands, the placed part is rebuilt IN
// PLACE as one undo step (update()): the root and the bodies keep their ids,
// so their place in the hierarchy, the material and components given to them
// in the scene, the children hung on them and the selection all stay, and the
// design's origin stays where it stands in the scene. An undo of such a step
// is noticed (the root's revision) and the window follows it.
//
// Every number is a field that takes an expression; a number (with or
// without its unit) gets the editor's - and + beside it (no drags). Dragging
// in the sketch is there for those who want it, and never the only way:
// every dimension can be typed.
//
// Owns its state and its actions; main only constructs it and calls update()
// and panel() (see GridfinityPanel, the same shape).
namespace cadui {

class CadTool {
public:
    struct Deps {
        Document&     document;
        CommandStack& history;
        Selection&    sel;
        int&          entityCounter;
        std::function<glm::vec3(float)> spawnPoint;   // where a new part lands
        std::string&  status;                          // the editor's footer line
    };
    explicit CadTool(Deps d);
    ~CadTool();

    // Every frame, the window open or not: a finished mesh in, an undo
    // followed, a settled edit rebuilt into the scene.
    void update();
    void panel(bool& show);
    // The Inspector's card for `entityId` when it is part of a design (its
    // root or one of its bodies): the part's variant and parameters, a button
    // that opens this window on it and one that frames it in the viewport.
    // Edits go through the same rebuild as the window's. Nothing when the
    // entity is not part of a design.
    void card(int entityId, bool& showWindow);
    // The root of the design `entityId` is part of, or -1.
    int rootOf(int entityId) const;
    // How the viewport is pointed at a sphere (centre, radius; world metres).
    void setFrame(std::function<void(const glm::vec3&, float)> f) { m_frame = std::move(f); }

    // A new design (the starter: a sketched block, or `example`: the bracket)
    // placed at `at`, under `parentId` when that is an entity. Selected, and
    // the window edits it.
    void placeAt(const glm::vec3& at, int parentId = -1, bool example = false);
    // The design the next placeAt() places (the FITZEL_CAD test hook).
    void setDesign(const cad::Design& d) { m_next = d; m_haveNext = true; }
    // Open feature `id`'s sketch in the sketch editor; select feature `id`.
    void openSketch(int id);
    void selectFeature(int id);
    // Done building (no job running, nothing waiting for the scene) -- for
    // the test hook's screenshot.
    bool idle() const;
    const cad::Design& design() const { return m_design; }

    // --- For cadpanelcheck: where the last frame drew things, and what the
    // window's buttons do, without hunting for the buttons.
    ImVec2 sketchToScreen(cad::DV2 p) const;
    ImVec2 previewToScreen(const glm::dvec3& p) const;
    void addForTest(cad::FeatureKind k) { addFeature(k); }
    void pickForTest(cad::Tag t) { m_pickedFace = t; }
    cad::Tag picked() const { return m_pickedFace; }
    cad::Tag hovered() const { return m_hoverFace; }
    void finishSketch();
    cad::Design& editDesign() { return m_design; }
    void edited() { changed(); }
    const cad::Build& build() const { return m_build; }
    const std::vector<cad::SolidMesh>& meshes() const { return m_meshes; }
    int  liveId() const { return m_liveId; }
    int  editingSketch() const { return m_editSketch; }
    const std::string& message() const { return m_message; }
    const std::vector<int>& sketchSelection() const { return m_skSel; }
    bool narrow() const { return m_narrow; }

private:
    // --- Jobs: meshing on a worker -------------------------------------------
    struct Job;
    void changed();                 // the design changed: rebuild now, mesh later
    void startJob(int quality);
    void pollJob();
    void flush();                   // a waiting edit into the scene now (meshed here if need be)
    void pushToScene();             // the meshes into the placed part (one undo step)
    void followUndo();              // the placed part's design changed under us
    void followSelection();         // the window edits the part that is selected

    // --- Panes ----------------------------------------------------------------
    void emptyState();
    void toolbar();
    void timeline();
    void properties();
    void parameters();
    void variantPicker();
    void variants();
    void bodies();
    void featureProps(cad::Feature& f);
    void planeField(const char* label, cad::PlaneRef& p, bool allowFaces);
    void opFields(cad::Feature& f, bool canBeNew);
    void bodyField(cad::Feature& f);
    void profileFields(cad::Feature& f);
    void sourcesField(cad::Feature& f);
    // A number field: [-] expression [+] label, the value or the error under
    // it. `after` draws buttons at the end of the row, `afterW` wide.
    bool exprField(const char* label, std::string& text, cad::Unit unit, float step, const char* tip = nullptr,
                   const std::function<void()>& after = {}, float afterW = 0.0f);
    bool paramField(cad::Param& p, float labelW = 0.0f);
    void statusLine();
    void exportPane();
    void frameLive();

    // The part, drawn in the window.
    void preview(ImVec2 size);
    // The sketch editor (CadSketchView.cpp).
    void sketchView(ImVec2 size);
    void sketchProps();

    // --- Helpers ------------------------------------------------------------------
    cad::Feature* selected();
    cad::Feature* editing();      // the sketch being edited
    int  selectedEntity() const;  // the placed design the scene selection is part of, or -1
    void loadFrom(int rootId);
    void addFeature(cad::FeatureKind k);
    void removeFeature(int id);
    void moveFeature(int id, int by);
    void rollTo(int index);       // the marker after feature `index` (-1: everything)
    std::vector<int> sketchesBefore(int id) const;

    Deps m_d;
    cad::Design m_design;
    cad::Design m_next;
    bool m_haveNext = false;
    cad::Build  m_build;            // the last rebuild (synchronous)
    std::vector<cad::SolidMesh> m_meshes;   // the last meshes that came back
    int  m_meshQuality = -1;        // the quality m_meshes were made at
    std::uint64_t m_generation = 0; // bumped on every change
    std::uint64_t m_meshGen = 0;    // the change m_meshes belong to
    std::uint64_t m_pushedGen = 0;  // the change the scene shows
    bool m_wantPush = false;        // a change waits to go into the scene
    int  m_liveId = -1;             // the root of the placed part this window edits
    std::vector<int> m_ownRoots;    // every root this window made or edited (to follow undo)
    std::uint64_t m_revision = 0;   // its CadComponent's revision when we last wrote or read it
    bool m_raise = false;
    bool m_narrow = false;          // the last frame laid the view over the properties
    std::function<void(const glm::vec3&, float)> m_frame;

    std::unique_ptr<Job> m_job;
    std::thread m_worker;
    mutable std::mutex m_jobMutex;
    std::atomic<bool> m_cancel{false};

    int  m_selFeature = -1;         // feature id
    int  m_editSketch = -1;         // feature id of the sketch being edited, -1 none
    cad::Tag m_pickedFace = cad::kNoTag;
    cad::Tag m_hoverFace = cad::kNoTag;
    std::string m_message;          // the window's last word (a refused constraint, ...)
    float m_messageTime = 0.0f;

    // The preview's camera, and how the last frame projected with it.
    float m_yaw = 35.0f, m_pitch = 28.0f, m_zoom = 1.0f;
    glm::vec2 m_pan{0.0f};
    bool  m_edges = true;
    glm::vec3 m_pvCentre{0.0f}, m_pvRight{1, 0, 0}, m_pvUp{0, 0, 1};
    float m_pvScale = 1.0f;
    ImVec2 m_pvMid{0, 0};
    // The creases of the meshes the preview draws, found once per mesh: per
    // body, for every triangle its edges that border another face.
    struct Crease {
        int a, b;     // the edge's corners
        int other;    // the triangle across it
    };
    std::vector<std::vector<std::vector<Crease>>> m_creases;
    std::uint64_t m_creaseGen = ~0ull;
    // The sketch view as the last frame drew it.
    ImVec2 m_skO{0, 0}, m_skSize{1, 1};

    // --- The sketch editor's state --------------------------------------------------
    enum class Tool { Select, Line, Rect, CenterRect, Circle, Arc, Point, Fillet, Dimension };
    Tool m_tool = Tool::Select;
    bool m_construction = false;    // new curves are construction
    std::vector<int> m_skSel;       // selected sketch ids (points, curves, constraints)
    int  m_skHover = -1;
    std::vector<int> m_chain;       // tool clicks so far (point ids, or -1 for a free position)
    std::vector<cad::DV2> m_chainAt;
    int  m_dragPoint = -1;
    bool m_dragMoved = false;
    cad::DV2 m_skCenter{0.0};       // view centre (sketch mm)
    double m_skScale = 4.0;         // pixels per mm
    bool m_skFit = true;            // fit on the next frame
    int  m_editDim = -1;            // a dimension whose value is being typed
    char m_dimText[128] = {};
    bool m_dimFocus = false;
    int  m_dimFrames = 0;           // frames the value field has been open (focus takes one or two)
    int  m_dimMode = 0;             // Dimension tool: 0 aligned, 1 horizontal, 2 vertical
    std::string m_filletR = "2 mm";
    bool m_showSection = true;      // the part where the plane cuts it, underneath
    cad::Build m_under;             // the part as it was before the sketch (for the section)
    std::uint64_t m_underGen = ~0ull;
    std::vector<std::pair<cad::DV2, cad::DV2>> m_section;
    cad::DV2 m_sectionLo{0.0}, m_sectionHi{0.0};
    double m_sectionScale = 0.0;
};

} // namespace cadui
