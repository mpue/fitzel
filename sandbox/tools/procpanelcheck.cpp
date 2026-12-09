// procpanelcheck: the Procedural window (ProcGraphPanel.cpp), driven by real
// ImGui mouse and key events in a frame nobody draws -- the same way a person
// uses it. The panel tells the harness where it drew each control (its probe),
// and the harness clicks there:
//   - a preset tile makes a procedural object, selected, as one undo step;
//   - a node is picked by clicking it; a stepper's + changes its value and
//     re-cooks the object, one undo step; a typed value lands too;
//   - Add node puts a node in unwired; a wire is two clicks (an output dot,
//     then a node) or a drag from dot to dot, a loop is refused and said so,
//     an input's wire pulled off onto nothing comes out, a click on the
//     background puts a wire in the making down;
//   - a dragged node lands where the pointer let go, on the grid, the others
//     staying put, as one undo step and without a cook; Move + a click does
//     the same without a drag; Arrange gives the layout back to the canvas;
//   - Delete closes the chain, Show as output makes one node the object, and
//     undoing everything brings back the preset as it was made.
//   build/release/bin/procpanelcheck.exe
//   build/release/bin/procpanelcheck.exe --png out.png [--size WxH] [--node name] [--preset i]
//                                        [--page node|parms]
// The second form draws the window through the editor's own Gui and theme,
// the Ring station open with one node picked, and writes a picture of it.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <GLFW/glfw3.h>
#include <fitzel/asset/AssetDatabase.hpp>
#include <fitzel/core/Window.hpp>
#include <fitzel/rhi/Device.hpp>
#include <fitzel/scene/Camera.hpp>
#include <fitzel/ui/Gui.hpp>
#include <imgui.h>
#include <nlohmann/json.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "../src/Command.hpp"
#include "../src/Component.hpp"
#include "../src/Document.hpp"
#include "../src/EditorContext.hpp"
#include "../src/ModelLibrary.hpp"
#include "../src/Modifiers.hpp"
#include "../src/ProcGraph.hpp"
#include "../src/ProcGraphPanel.hpp"
#include "../src/ProcPresets.hpp"
#include "../src/SceneGraph.hpp"
#include "../src/Selection.hpp"
#include "../src/UiStyle.hpp"
#include "../src/ViewportFrame.hpp"

namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const std::string& what, const std::string& detail = {}) {
    std::printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what.c_str(),
                detail.empty() ? "" : "  -- ", detail.c_str());
    if (!ok) ++failures;
}

// --png: the window as the editor draws it.
int picture(const std::string& out, int w, int h, const std::string& nodeName, int preset,
            const std::string& page) {
    fitzel::Window window(fitzel::WindowConfig{
        .width = w, .height = h, .title = "procpanelcheck", .vsync = false, .maximized = false});
    fitzel::Gui gui(window);
    fitzel::rhi::Device& gpu = window.device();
    ui::setBoldFont(gui.boldFont());
    ImGui::GetIO().IniFilename = nullptr;

    const fs::path dir = fs::temp_directory_path() / "fitzel-procpanelcheck";
    std::error_code ec;
    fs::create_directories(dir, ec);
    Document                  document;
    std::vector<Entity>&      entities  = document.entities();
    std::vector<MaterialDef>& materials = document.materials();
    Selection                 sel(entities);
    CommandStack              history;
    ModelLibrary              models;
    fitzel::AssetDatabase     assetDb{dir.generic_string()};
    fitzel::Camera            camera({0.0f, 0.0f, 10.0f});
    int         matSel = -1, faceOwner = -1, faceSel = -1, nextId = 1000;
    std::string status;
    EditorContext ed{document, entities, sel, history, materials, matSel, assetDb, models,
                     camera, status, faceOwner, faceSel, nextId,
                     [](glm::vec3, int) {}, [](glm::vec3, const std::string&) {},
                     [](const std::string&) { return false; }};
    procui::Panel panel({ed, [](float) { return glm::vec3(0.0f); }});
    panel.create(preset);
    if (page == "parms") panel.showParms();

    bool show = true;
    for (int frame = 0; frame < 12; ++frame) {
        window.pollEvents();
        if (frame == 1 && sel.valid())
            if (auto* pg = entities[static_cast<std::size_t>(sel.index())].components.get<ProcGraphComponent>())
                for (const auto& n : pg->graph.nodes)
                    if (n->name == nodeName) panel.pickNode(n->id);
        gpu.setClearColor(glm::vec4(0.10f, 0.11f, 0.13f, 1.0f));
        gpu.clear(fitzel::rhi::ClearColor);
        gui.beginFrame();
        ImGui::SetNextWindowPos(ImVec2(8.0f, 8.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(static_cast<float>(w) - 16.0f, static_cast<float>(h) - 16.0f),
                                 ImGuiCond_Always);
        panel.draw(show);
        gui.endFrame();
        if (frame + 1 < 12) window.swapBuffers();
    }
    int fw = 0, fh = 0;
    window.framebufferSize(fw, fh);
    std::vector<unsigned char> px(static_cast<std::size_t>(fw) * fh * 4);
    gpu.readPixels({}, 0, fitzel::rhi::Rect{0, 0, fw, fh}, fitzel::rhi::Format::RGBA8, px.data());
    stbi_flip_vertically_on_write(1);
    const bool wrote = stbi_write_png(out.c_str(), fw, fh, 4, px.data(), fw * 4) != 0;
    std::printf(wrote ? "[procpanelcheck] wrote %s (%dx%d)\n" : "[procpanelcheck] could not write %s\n",
                out.c_str(), fw, fh);
    return wrote ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 2 && std::string(argv[1]) == "--png") {
        int w = 1600, h = 900;
        std::string nodeName = "hub";
        int preset = 0;
        std::string page = "node";
        for (int i = 3; i + 1 < argc; i += 2) {
            const std::string a = argv[i];
            if (a == "--size") std::sscanf(argv[i + 1], "%dx%d", &w, &h);
            if (a == "--node") nodeName = argv[i + 1];
            if (a == "--preset") preset = std::atoi(argv[i + 1]);
            if (a == "--page") page = argv[i + 1];
        }
        return picture(argv[2], w, h, nodeName, preset, page);
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // every line out before anything can go wrong
    const fs::path dir = fs::temp_directory_path() / "fitzel-procpanelcheck";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    Document                  document;
    std::vector<Entity>&      entities  = document.entities();
    std::vector<MaterialDef>& materials = document.materials();
    Selection                 sel(entities);
    CommandStack              history;
    ModelLibrary              models;
    fitzel::AssetDatabase     assetDb{dir.generic_string()};
    fitzel::Camera            camera({0.0f, 0.0f, 10.0f});
    int         matSel = -1, faceOwner = -1, faceSel = -1, nextId = 1000;
    std::string status;
    EditorContext ed{document, entities, sel, history, materials, matSel, assetDb, models,
                     camera, status, faceOwner, faceSel, nextId,
                     [](glm::vec3, int) {}, [](glm::vec3, const std::string&) {},
                     [](const std::string&) { return false; }};

    procui::Panel panel({ed, [](float) { return glm::vec3(0.0f, 0.0f, 0.0f); }});
    std::map<std::string, std::pair<ImVec2, ImVec2>> where;
    panel.probe = [&](const std::string& k, ImVec2 a, ImVec2 b) { where[k] = {a, b}; };

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    // Wide enough that the station's whole graph is on the canvas at once: a
    // node scrolled out of the child window cannot be clicked, by anyone.
    io.DisplaySize = ImVec2(3800.0f, 1400.0f);
    io.DeltaTime   = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.ConfigInputTrickleEventQueue = false;

    bool show = true;
    ImVec2 mouse(3790.0f, 1390.0f);
    bool sized = false;
    int  cardFor = -1;
    bool cardChanged = false;
    auto frame = [&](bool lmb) {
        where.clear();
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, lmb);
        ImGui::NewFrame();
        // The window's own first size is the editor's; this one is the harness's.
        if (sized) ImGui::SetWindowSize("Procedural", ImVec2(3700.0f, 1350.0f));
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        panel.draw(show);
        // The Inspector's Procedural card, while the window is shut (procCard).
        if (cardFor >= 0) {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(900.0f, 1200.0f));
            ImGui::Begin("Inspector");
            cardChanged = panel.parmCard(cardFor) || cardChanged;
            ImGui::End();
        }
        ImGui::Render();
        sized = true;
        scenegraph::resolve(entities);
    };
    // Click the middle of control `k` as drawn last frame: hover, press, let go.
    auto click = [&](const std::string& k) -> bool {
        auto it = where.find(k);
        if (it == where.end()) {
            check(false, "the panel drew \"" + k + "\"");
            return false;
        }
        mouse = ImVec2(0.5f * (it->second.first.x + it->second.second.x),
                       0.5f * (it->second.first.y + it->second.second.y));
        frame(false);
        frame(false);
        frame(true);
        frame(false);
        frame(false);
        return true;
    };
    auto graph = [&]() -> proc::Graph* {
        if (!sel.valid()) return nullptr;
        auto* pg = entities[static_cast<std::size_t>(sel.index())].components.get<ProcGraphComponent>();
        return pg ? &pg->graph : nullptr;
    };
    auto byName = [&](const std::string& name) -> proc::Node* {
        proc::Graph* g = graph();
        if (!g) return nullptr;
        for (auto& n : g->nodes)
            if (n->name == name) return n.get();
        return nullptr;
    };
    auto setting = [&](const std::string& node, const char* key) -> nlohmann::json {
        proc::Graph* g = graph();
        if (!g) return {};
        nlohmann::json j;
        g->save(j);
        for (const auto& n : j["nodes"])
            if (n.value("name", std::string()) == node && n.contains(key)) return n[key];
        return {};
    };
    auto meshFaces = [&]() -> std::size_t {
        if (!sel.valid()) return 0;
        const auto* mc = entities[static_cast<std::size_t>(sel.index())].components.get<MeshComponent>();
        return mc ? mc->mesh.faces.size() : 0;
    };

    // --- A new object ------------------------------------------------------------------
    frame(false);
    frame(false);
    const unsigned rev0 = history.revision();
    click("tile:0");
    proc::Graph* g = graph();
    check(g != nullptr && entities.size() == 1, "the Ring station tile makes one procedural object, selected");
    if (!g) { std::printf("\nprocpanelcheck: FAILED\n"); return 1; }
    const std::size_t presetHash = proc::hashOf(*g);
    const std::size_t presetFaces = meshFaces();
    check(history.revision() == rev0 + 1 && presetFaces > 5000,
          "...as one undo step, cooked into its mesh", std::to_string(presetFaces) + " faces");
    const auto* ms = entities[0].components.get<ModifierStackComponent>();
    check(ms != nullptr && ms->smooth, "...shaded smooth (a modifier stack with no modifiers)");
    check(materials.size() == 6, "...and its palette is in the library", std::to_string(materials.size()));

    // --- Picking a node, a stepper, a typed value ------------------------------------------
    click("node:hub");
    check(where.count("radius+") == 1, "clicking a node shows its settings");
    const unsigned rev1 = history.revision();
    click("radius+");
    check(setting("hub", "radius") == 8.25 && history.revision() == rev1 + 1,
          "the stepper's + moves the radius one step, as one undo step",
          setting("hub", "radius").dump());
    history.undo(document);
    frame(false);
    check(setting("hub", "radius") == 8.0, "...and undo puts it back");

    click("radius=");
    frame(false);   // the field takes the keyboard the frame after it appears
    check(ImGui::IsAnyItemActive(), "clicking a stepper's value opens it for typing");
    io.AddInputCharactersUTF8("11.5");
    frame(false);
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame(false);
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frame(false);
    frame(false);
    check(setting("hub", "radius") == 11.5, "a typed value lands", setting("hub", "radius").dump());

    // --- Adding: a node that stands on its own --------------------------------------------------
    auto centreOf = [&](const std::string& k) {
        auto it = where.find(k);
        if (it == where.end()) return ImVec2(-1.0f, -1.0f);
        return ImVec2(0.5f * (it->second.first.x + it->second.second.x),
                      0.5f * (it->second.first.y + it->second.second.y));
    };
    auto topLeft = [&](const std::string& k) {
        auto it = where.find(k);
        return it == where.end() ? ImVec2(-1e6f, -1e6f) : it->second.first;
    };
    // Press at `from`, move there in steps with the button held, let go.
    auto drag = [&](ImVec2 from, ImVec2 to) {
        mouse = from;
        frame(false);
        frame(false);
        frame(true);
        for (int k = 1; k <= 8; ++k) {
            mouse = ImVec2(from.x + (to.x - from.x) * k / 8.0f, from.y + (to.y - from.y) * k / 8.0f);
            frame(true);
        }
        frame(false);
        frame(false);
    };
    auto near2 = [](ImVec2 a, ImVec2 b, float tol) {
        return std::abs(a.x - b.x) <= tol && std::abs(a.y - b.y) <= tol;
    };
    const float em = ImGui::GetFontSize();

    click("node:hub");
    const unsigned rev2 = history.revision();
    const std::size_t facesBefore = meshFaces();
    const int outBefore = graph()->output;
    click("add");
    click("add:transform");
    proc::Node* tr = byName("transform1");
    proc::Node* plates = byName("hub_plates");
    proc::Node* hub = byName("hub");
    check(tr && plates && hub && tr->inputs[0] == -1 && plates->inputs[0] == hub->id &&
              graph()->output == outBefore && history.revision() == rev2 + 1 && meshFaces() == facesBefore,
          "Add node puts the node in unwired; the graph and the object stay as they were");
    click("add");
    click("add:box");
    const proc::Node* station = byName("station");
    const std::size_t stationIn = station ? station->inputs.size() : 0;
    const proc::Node* box = byName("box1");
    check(box && stationIn == 10 && graph()->output == station->id,
          "a new shape is not wired into the output either");

    // --- Wiring: two clicks, or a drag ------------------------------------------------------------
    click("out:box1");
    click("node:transform1");
    tr = byName("transform1");
    box = byName("box1");
    check(tr && box && tr->inputs[0] == box->id, "output dot, then a node: wired into it");

    drag(centreOf("out:transform1"), centreOf("in:station:10"));
    station = byName("station");
    tr = byName("transform1");
    check(station && tr && station->inputs.size() == 11 && station->inputs[10] == tr->id &&
              meshFaces() == facesBefore + 6,
          "dragging an output onto a merge's free dot wires it in, and the object grows",
          std::to_string(station ? station->inputs.size() : 0) + " inputs");

    const std::size_t h0 = proc::hashOf(*graph());
    click("out:station");
    click("in:transform1:0");
    check(proc::hashOf(*graph()) == h0 && byName("transform1")->inputs[0] == byName("box1")->id,
          "a wire that would make a loop is refused");

    // An empty spot of the canvas: its bottom right corner, which the graph
    // does not reach in a window this wide.
    const ImVec2 empty(where["canvasview"].second.x - 60.0f, where["canvasview"].second.y - 60.0f);
    drag(centreOf("in:transform1:0"), empty);
    check(byName("transform1")->inputs[0] == -1, "pulling an input's wire off onto nothing takes it out");

    click("out:ring");
    mouse = empty;
    frame(false); frame(false); frame(true); frame(false); frame(false);
    click("in:transform1:0");
    check(byName("transform1")->inputs[0] == -1,
          "a click on the background puts a wire in the making down");
    mouse = empty;
    frame(false); frame(false); frame(true); frame(false); frame(false);

    // --- Moving nodes --------------------------------------------------------------------------------
    check(!graph()->placedByHand(), "until a node is moved, the canvas lays the graph out itself");
    const ImVec2 hub0 = topLeft("node:hub"), spine0 = topLeft("node:spine");
    const std::uint64_t meshRev = entities[0].components.get<MeshComponent>()->revision;
    const unsigned rev3 = history.revision();
    const ImVec2 grab = centreOf("node:hub");
    drag(grab, ImVec2(grab.x + 300.0f, grab.y + 120.0f));
    frame(false);
    const ImVec2 hub1 = topLeft("node:hub");
    check(graph()->placedByHand() && near2(hub1, ImVec2(hub0.x + 300.0f, hub0.y + 120.0f), em * 0.5f + 1.0f),
          "a node goes where it is dragged (onto the grid)",
          std::to_string(hub1.x - hub0.x) + ", " + std::to_string(hub1.y - hub0.y));
    bool allPinned = true;
    for (const auto& n : graph()->nodes) allPinned = allPinned && n->placed;
    check(near2(topLeft("node:spine"), spine0, 0.5f) && allPinned,
          "...and every other node stays where it stood, held there from now on");
    check(history.revision() == rev3 + 1, "one undo step for the whole drag");
    check(entities[0].components.get<MeshComponent>()->revision == meshRev,
          "moving a node does not cook the object again");
    history.undo(document);
    frame(false);
    frame(false);
    check(!graph()->placedByHand() && near2(topLeft("node:hub"), hub0, 0.5f),
          "undo: back to the layout the canvas makes itself");
    history.redo(document);
    frame(false);
    frame(false);

    // A spot on the canvas that nothing drawn there covers (a node, a dot):
    // from the bottom right, row by row, the first point clear of all of them.
    auto clearSpot = [&](float fromRight, float fromBottom) {
        const auto view = where["canvasview"];
        for (float y = view.second.y - fromBottom; y > view.first.y + 40.0f; y -= 25.0f)
            for (float x = view.second.x - fromRight; x > view.first.x + 40.0f; x -= 25.0f) {
                bool free = true;
                for (const auto& [k, r] : where) {
                    if (k.rfind("node:", 0) != 0 && k.rfind("in:", 0) != 0 && k.rfind("out:", 0) != 0) continue;
                    if (x > r.first.x - 15.0f && x < r.second.x + 15.0f &&
                        y > r.first.y - 15.0f && y < r.second.y + 15.0f) { free = false; break; }
                }
                if (free) return ImVec2(x, y);
            }
        return ImVec2(view.second.x - fromRight, view.second.y - fromBottom);
    };
    click("node:spine");
    click("move");
    const ImVec2 target = clearSpot(300.0f, 150.0f);
    mouse = target;
    frame(false); frame(false); frame(true); frame(false); frame(false);
    const ImVec2 spine1 = topLeft("node:spine");
    const ImVec2 sz(where["node:spine"].second.x - spine1.x, where["node:spine"].second.y - spine1.y);
    check(near2(ImVec2(spine1.x + 0.5f * sz.x, spine1.y + 0.5f * sz.y), target, em * 0.5f + 1.0f),
          "Move, then a click: the node goes there without a drag");

    click("add");
    click("add:sphere");
    const proc::Node* sph = byName("sphere1");
    const proc::Node* sp  = byName("spine");
    check(sph && sp && sph->placed && sph->pos.y > sp->pos.y,
          "laid out by hand, a new node is placed below the picked one");

    click("arrange");
    check(!graph()->placedByHand(), "Arrange lays everything out by itself again");

    // --- Delete, bypass, show ---------------------------------------------------------------------
    click("out:box1");
    click("in:transform1:0");
    click("node:transform1");
    click("delete");
    station = byName("station");
    box = byName("box1");
    check(!byName("transform1") && station && box && station->inputs.back() == box->id,
          "Delete closes the chain: what the step fed reads its input");

    click("node:hub_plates");
    click("bypass");
    check(byName("hub_plates") && byName("hub_plates")->bypass, "Bypass is a click");

    click("node:ring");
    click("show");
    check(graph()->output == byName("ring")->id && meshFaces() == 96 * 4,
          "Show as output makes one node the object", std::to_string(meshFaces()) + " faces");
    const glm::vec3 half = entities[0].half;
    check(std::abs(half.x - 65.0f) < 0.01f && std::abs(half.y - 3.5f) < 0.01f,
          "...and the object's box follows its mesh", std::to_string(half.x) + ", " + std::to_string(half.y));
    // --- A curve: its points as a list; the overlay -------------------------------------------------
    click("add");
    click("add:curve");
    auto curvePts = [&] {
        const nlohmann::json s = setting("curve1", "points");
        return s.is_string() ? proc::parsePoints(s.get<std::string>()) : std::vector<glm::vec3>{};
    };
    check(curvePts().size() == 4 && where.count("points.add") == 1, "a new Curve shows its points as a list");
    click("points.add");
    check(curvePts().size() == 5 && curvePts().back() == glm::vec3(40.0f, 0.0f, 6.0f),
          "Add point carries the line on the way its last stretch went");
    click("points.0.y+");
    check(curvePts().front() == glm::vec3(0.0f, 0.5f, 0.0f), "a point's stepper moves it");
    click("points.remove.4");
    check(curvePts().size() == 4, "and X takes a point off");

    // The overlay: the picked node's curve, drawn into the Scene window.
    const fitzel::Camera eye({0.0f, 40.0f, 260.0f});
    const ViewportFrame view = ViewportFrame::looking(eye, ImVec2(0.0f, 0.0f), 1600.0f, 900.0f,
                                                      ImVec2(0.0f, 0.0f), true);
    auto overlayVerts = [&] {
        where.clear();
        io.AddMousePosEvent(mouse.x, mouse.y);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        panel.draw(show);
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(1600.0f, 900.0f));
        ImGui::Begin("Scene", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
        const int before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
        panel.viewport(view);
        const int drawn = ImGui::GetWindowDrawList()->VtxBuffer.Size - before;
        ImGui::End();
        ImGui::Render();
        return drawn;
    };
    const int curveDrawn = overlayVerts();
    check(curveDrawn > 0, "the picked curve is drawn over the scene", std::to_string(curveDrawn) + " vertices");
    click("add");
    click("add:selectpoints");
    click("out:curve1");
    click("node:selectpoints1");
    click("node:selectpoints1");
    proc::Node* selNode = byName("selectpoints1");
    check(selNode && selNode->inputs[0] == byName("curve1")->id, "a Select points node wired after the curve");
    // Against the same curve passed through with nothing selected (the Curve
    // node itself draws handles over its points, see below).
    if (selNode) selNode->bypass = true;
    const int lineDrawn = overlayVerts();
    if (selNode) selNode->bypass = false;
    const int selDrawn = overlayVerts();
    check(selDrawn > lineDrawn, "...and its selected points are lit on top of the line",
          std::to_string(selDrawn) + " vertices, " + std::to_string(lineDrawn) + " without the selection");
    show = false;
    check(overlayVerts() == 0, "with the window closed, nothing is drawn");
    show = true;
    frame(false);

    // --- The curve's points as handles in the scene ------------------------------------------------
    {
        click("node:curve1");
        // A Scene window below the Procedural one, so a click on a handle
        // never lands on the canvas.
        io.DisplaySize = ImVec2(3800.0f, 2400.0f);
        const ImVec2 sceneAt(0.0f, 1420.0f);
        bool owned = false, keysOwned = false;
        // One frame with the pointer at `at`: the handles first (main runs them
        // ahead of the gizmo, and asks ownsKeys() before the Delete key), the
        // overlay, then the window.
        auto sceneFrame = [&](ImVec2 at, bool lmb) {
            where.clear();
            mouse = at;
            io.AddMousePosEvent(at.x, at.y);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, lmb);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(sceneAt);
            ImGui::SetNextWindowSize(ImVec2(1600.0f, 900.0f));
            // The editor's Scene window never goes away; this one does (between
            // the clicks on the panel) and must not take the focus on coming back.
            ImGui::Begin("Scene", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                               ImGuiWindowFlags_NoFocusOnAppearing);
            const ViewportFrame v = ViewportFrame::looking(eye, sceneAt, 1600.0f, 900.0f, at, true);
            owned     = panel.handles(v);
            keysOwned = panel.ownsKeys();
            panel.viewport(v);
            ImGui::End();
            ImGui::SetWindowSize("Procedural", ImVec2(3700.0f, 1350.0f));
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            panel.draw(show);
            ImGui::Render();
            scenegraph::resolve(entities);
        };
        // Press a key with the pointer at `at`; whether the keyboard was the
        // point's in the frame it went down.
        auto sceneKey = [&](ImGuiKey k, ImVec2 at) {
            io.AddKeyEvent(k, true);
            sceneFrame(at, false);
            const bool had = keysOwned;
            io.AddKeyEvent(k, false);
            sceneFrame(at, false);
            sceneFrame(at, false);
            return had;
        };
        // Press at `from`, move to `to` in steps with the button held, let go.
        auto sceneDrag = [&](ImVec2 from, ImVec2 to) {
            sceneFrame(from, false);
            sceneFrame(from, false);
            sceneFrame(from, true);
            for (int k = 1; k <= 8; ++k)
                sceneFrame(ImVec2(from.x + (to.x - from.x) * k / 8.0f, from.y + (to.y - from.y) * k / 8.0f), true);
            sceneFrame(to, false);
            sceneFrame(to, false);
        };
        auto onTenth = [](float v) { return std::abs(v * 10.0f - std::round(v * 10.0f)) < 1e-3f; };
        auto str3 = [](const glm::vec3& p) {
            return std::to_string(p.x) + " " + std::to_string(p.y) + " " + std::to_string(p.z);
        };
        const ImVec2 away(1500.0f, 2250.0f);
        sceneFrame(away, false);
        sceneFrame(away, false);
        check(where.count("pt:3") == 1 && where.count("pt:4") == 0 && where.count("plus:2") == 1 &&
                  where.count("plus:3") == 0,
              "the picked Curve shows a handle on each point and a + on each stretch");
        check(!owned, "...and away from them the left button stays the scene's");
        const std::vector<glm::vec3> pts0 = curvePts();
        const ImVec2 p1 = centreOf("pt:1");
        sceneFrame(p1, false);
        check(owned, "a point under the pointer takes the left button (from the gizmo and click-to-select)");

        // A click with a tremor's two pixels in it: picks, changes nothing.
        const unsigned revA = history.revision();
        sceneFrame(p1, true);
        sceneFrame(ImVec2(p1.x + 2.0f, p1.y + 1.0f), true);
        sceneFrame(ImVec2(p1.x + 2.0f, p1.y + 1.0f), false);
        sceneFrame(p1, false);
        check(curvePts() == pts0 && history.revision() == revA,
              "a click on a point (a tremor's two pixels included) only picks it");

        // Across: in the curve's plane (it is not flat in any, so the ground's),
        // onto a tenth of a metre, as one undo step.
        sceneDrag(p1, ImVec2(p1.x + 120.0f, p1.y));
        std::vector<glm::vec3> pts1 = curvePts();
        const glm::vec3 q = pts1.size() == 4 ? pts1[1] : glm::vec3(0.0f);
        check(pts1.size() == 4 && q.x > 20.0f && q.y == pts0[1].y && std::abs(q.z - pts0[1].z) < 1e-4f &&
                  onTenth(q.x) && history.revision() == revA + 1,
              "dragging a point moves it in the plane, snapped, as one undo step", str3(q));
        check(pts1.size() == 4 && pts1[0] == pts0[0] && pts1[2] == pts0[2] && pts1[3] == pts0[3],
              "...and nothing else");
        history.undo(document);
        sceneFrame(away, false);
        check(curvePts() == pts0, "...and undo puts it back");

        // Ctrl at the grab: square to the plane, and only that.
        const ImVec2 p2 = centreOf("pt:2");
        sceneFrame(p2, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        sceneFrame(p2, true);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        for (int k = 1; k <= 8; ++k) sceneFrame(ImVec2(p2.x, p2.y - 10.0f * k), true);
        sceneFrame(ImVec2(p2.x, p2.y - 80.0f), false);
        sceneFrame(away, false);
        pts1 = curvePts();
        const glm::vec3 r2 = pts1.size() == 4 ? pts1[2] : glm::vec3(0.0f);
        check(pts1.size() == 4 && r2.y > 5.0f && r2.x == pts0[2].x && r2.z == pts0[2].z && onTenth(r2.y),
              "with Ctrl held at the grab, the point goes square to the plane instead", str3(r2));

        // A click on a +: a new point halfway along that stretch, picked.
        const std::vector<glm::vec3> before = curvePts();
        const unsigned revB = history.revision();
        const ImVec2 plus0 = centreOf("plus:0");
        sceneFrame(plus0, false);
        sceneFrame(plus0, true);
        sceneFrame(plus0, false);
        sceneFrame(away, false);
        std::vector<glm::vec3> pts2 = curvePts();
        const glm::vec3 mid = before.size() == 4 ? 0.5f * (before[0] + before[1]) : glm::vec3(0.0f);
        check(pts2.size() == 5 && glm::length(pts2[1] - mid) < 1e-3f && history.revision() == revB + 1,
              "a click on a + puts a new point halfway along that stretch, as one undo step",
              std::to_string(pts2.size()) + " points");

        // The keys, for the new point: as seen from the camera (looking down -Z,
        // so Up is away from it), Page Up square to the plane.
        sceneKey(ImGuiKey_RightArrow, away);
        sceneKey(ImGuiKey_UpArrow, away);
        const bool keysThePoints = sceneKey(ImGuiKey_PageUp, away);
        pts2 = curvePts();
        const glm::vec3 m2 = pts2.size() == 5 ? pts2[1] : glm::vec3(0.0f);
        check(glm::length(m2 - (mid + glm::vec3(0.5f, 0.5f, -0.5f))) < 1e-3f,
              "the arrow keys move the picked point half a metre as seen from the camera, Page Up lifts it",
              str3(m2));
        check(keysThePoints, "with a point picked and the pointer on the scene, the keyboard is the point's");

        // The list picks a point too -- and leaves the window in focus, whose
        // own Delete key takes nodes.
        io.DisplaySize = ImVec2(3800.0f, 1400.0f);
        frame(false);
        click("points.pick.2");
        io.DisplaySize = ImVec2(3800.0f, 2400.0f);
        sceneFrame(away, false);
        check(keysOwned, "picking a point's row in the list picks its handle");
        const std::size_t nodesNow = graph()->nodes.size();
        const std::vector<glm::vec3> five = curvePts();
        sceneKey(ImGuiKey_Delete, away);
        const std::vector<glm::vec3> four = curvePts();
        check(four.size() == 4 && five.size() == 5 && four[1] == five[1] && four[2] == five[3] &&
                  graph()->nodes.size() == nodesNow && byName("curve1") != nullptr,
              "the Delete key takes the picked point off -- not the node, though the window has the focus");
        sceneFrame(away, false);
        check(keysOwned, "...and picks the one before, so the key goes on taking points, never the object");
        sceneKey(ImGuiKey_Delete, away);
        sceneKey(ImGuiKey_Delete, away);
        const bool stillThePoints = sceneKey(ImGuiKey_Delete, away);
        check(curvePts().size() == 2 && stillThePoints,
              "a curve keeps two points; the Delete key stays the point's");
        sceneFrame(away, true);
        sceneFrame(away, false);
        sceneFrame(away, false);
        check(!keysOwned, "a click on the empty scene lets the point go");

        // --- The Select points' box and sphere as handles ----------------------------------------
        auto vec3Of = [&](const char* key) {
            const nlohmann::json j = setting("selectpoints1", key);
            return j.is_array() && j.size() == 3 ? glm::vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>())
                                                 : glm::vec3(-999.0f);
        };
        auto setField = [&](const char* key, auto value) {
            proc::Node* n = byName("selectpoints1");
            if (!n) return;
            for (const Property& pr : n->props())
                if (pr.key == key) *static_cast<decltype(value)*>(pr.field(n)) = value;
        };
        // A box big enough on screen that its handles stand apart.
        setField("size", glm::vec3(60.0f, 40.0f, 60.0f));
        setField("by", 0);
        io.DisplaySize = ImVec2(3800.0f, 1400.0f);
        frame(false);
        click("node:selectpoints1");
        io.DisplaySize = ImVec2(3800.0f, 2400.0f);
        sceneFrame(away, false);
        sceneFrame(away, false);
        check(where.count("sh:c") == 1 && where.count("sh:+x") == 1 && where.count("sh:-x") == 1 &&
                  where.count("sh:+y") == 1 && where.count("pt:0") == 0,
              "a Select points testing a box shows handles on its centre and faces");
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(sceneAt);
            ImGui::SetNextWindowSize(ImVec2(1600.0f, 900.0f));
            ImGui::Begin("Scene", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                               ImGuiWindowFlags_NoFocusOnAppearing);
            const ViewportFrame v = ViewportFrame::looking(eye, sceneAt, 1600.0f, 900.0f, away, true);
            const int b0 = ImGui::GetWindowDrawList()->VtxBuffer.Size;
            panel.viewport(v);
            const int withBox = ImGui::GetWindowDrawList()->VtxBuffer.Size - b0;
            ImGui::End();
            ImGui::Render();
            setField("by", 5);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(sceneAt);
            ImGui::SetNextWindowSize(ImVec2(1600.0f, 900.0f));
            ImGui::Begin("Scene", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                               ImGuiWindowFlags_NoFocusOnAppearing);
            const int b1 = ImGui::GetWindowDrawList()->VtxBuffer.Size;
            panel.viewport(v);
            const int without = ImGui::GetWindowDrawList()->VtxBuffer.Size - b1;
            ImGui::End();
            ImGui::Render();
            setField("by", 0);
            check(withBox > without + 200, "...and the box itself is drawn over the scene",
                  std::to_string(withBox) + " vertices, " + std::to_string(without) + " testing all");
        }
        sceneFrame(away, false);
        const glm::vec3 c0 = vec3Of("center"), s0 = vec3Of("size");
        const unsigned revS = history.revision();
        // The +X face: dragged right, it goes; the -X face stays.
        const ImVec2 fx = centreOf("sh:+x");
        sceneFrame(fx, false);
        check(owned, "a box handle under the pointer takes the left button");
        sceneDrag(fx, ImVec2(fx.x + 60.0f, fx.y));
        const glm::vec3 c1 = vec3Of("center"), s1 = vec3Of("size");
        check(s1.x > s0.x + 5.0f && onTenth(s1.x) && std::abs((c1.x - 0.5f * s1.x) - (c0.x - 0.5f * s0.x)) < 1e-3f &&
                  s1.y == s0.y && s1.z == s0.z && c1.y == c0.y && c1.z == c0.z && history.revision() == revS + 1,
              "dragging a face of the box moves that face only, snapped, as one undo step",
              "size " + str3(s1) + " centre " + str3(c1));
        history.undo(document);
        sceneFrame(away, false);
        check(vec3Of("size") == s0 && vec3Of("center") == c0, "...and undo puts the box back");

        // Shift on the top face: both faces, the centre stays.
        sceneFrame(away, false);
        const ImVec2 fy = centreOf("sh:+y");
        io.AddKeyEvent(ImGuiMod_Shift, true);
        sceneDrag(fy, ImVec2(fy.x, fy.y - 40.0f));
        io.AddKeyEvent(ImGuiMod_Shift, false);
        sceneFrame(away, false);
        const glm::vec3 c2 = vec3Of("center"), s2 = vec3Of("size");
        check(s2.y > s0.y + 5.0f && c2 == c0 && s2.x == s0.x,
              "with Shift, a face drags its opposite along: the centre stays", "size " + str3(s2));
        history.undo(document);

        // The centre: across the ground.
        sceneFrame(away, false);
        const ImVec2 cc = centreOf("sh:c");
        sceneDrag(cc, ImVec2(cc.x + 60.0f, cc.y));
        const glm::vec3 c3 = vec3Of("center");
        check(c3.x > c0.x + 5.0f && c3.y == c0.y && onTenth(c3.x) && vec3Of("size") == s0,
              "dragging the centre moves the box across the ground", str3(c3));
        history.undo(document);

        // A sphere: the handles set its radius.
        setField("by", 1);
        setField("radius", 25.0f);
        sceneFrame(away, false);
        sceneFrame(away, false);
        const ImVec2 rx = centreOf("sh:+x");
        check(where.count("sh:c") == 1 && rx.x > 0.0f, "a sphere shows its centre and its radius as handles");
        sceneDrag(rx, ImVec2(rx.x + 45.0f, rx.y));
        const nlohmann::json r1 = setting("selectpoints1", "radius");
        check(r1.is_number() && r1.get<float>() > 30.0f && onTenth(r1.get<float>()) && vec3Of("center") == c0,
              "dragging a sphere's handle sets its radius", r1.dump());
        history.undo(document);

        // A setting that follows an expression is the expression's: no handle.
        if (proc::Node* n = byName("selectpoints1")) n->exprs["center"] = "[1, 2, 3]";
        sceneFrame(away, false);
        sceneFrame(away, false);
        check(where.count("sh:c") == 0 && where.count("sh:+x") == 1,
              "a centre that follows an expression gets no handle");
        if (proc::Node* n = byName("selectpoints1")) n->exprs.erase("center");
        setField("by", 5);
        sceneFrame(away, false);
        check(where.count("sh:c") == 0, "testing anything else, the node shows no handles");

        // --- A Curve's handles with a node further down picked ---------------------------------
        // Through a Transform: the handles sit where it puts the curve, named
        // after their node, and a drag lands in the curve's own numbers -- the
        // handle stays under the pointer however the curve was turned.
        const std::size_t hUp = proc::hashOf(*graph());
        const unsigned revUp = history.revision();
        io.DisplaySize = ImVec2(3800.0f, 1400.0f);
        frame(false);
        click("add");
        click("add:transform");
        std::string tName;
        for (const auto& n : graph()->nodes)
            if (std::string(n->typeId()) == "transform") tName = n->name;
        click("out:curve1");
        click("in:" + tName + ":0");
        click("node:" + tName);
        proc::Node* tn = byName(tName);
        check(tn && !tn->inputs.empty() && tn->inputs[0] == byName("curve1")->id,
              "a Transform wired after the curve, picked", tName);
        auto setOn = [&](const std::string& node, const char* key, auto value) {
            proc::Node* n = byName(node);
            if (!n) return;
            for (const Property& pr : n->props())
                if (pr.key == key) *static_cast<decltype(value)*>(pr.field(n)) = value;
        };
        io.DisplaySize = ImVec2(3800.0f, 2400.0f);
        sceneFrame(away, false);
        sceneFrame(away, false);
        const ImVec2 still = centreOf("pt:curve1:1");
        check(where.count("pt:curve1:0") == 1 && where.count("pt:curve1:1") == 1 &&
                  where.count("plus:curve1:0") == 1 && where.count("pt:0") == 0,
              "with a node further down picked, the Curve's points are handles still, under its name");
        setOn(tName, "move", glm::vec3(30.0f, 0.0f, 0.0f));
        sceneFrame(away, false);
        const ImVec2 moved = centreOf("pt:curve1:1");
        check(moved.x > still.x + 10.0f && std::abs(moved.y - still.y) < 0.5f,
              "...where the Transform puts the curve (moved along X: across the screen only)",
              std::to_string(still.x) + "," + std::to_string(still.y) + " -> " + std::to_string(moved.x) + "," +
                  std::to_string(moved.y));
        setOn(tName, "turn", glm::vec3(0.0f, 25.0f, 0.0f));
        sceneFrame(away, false);
        const std::vector<glm::vec3> ptsUp = curvePts();
        const unsigned revDrag = history.revision();
        unsigned pushed = revDrag - revUp;
        const ImVec2 h1 = centreOf("pt:curve1:1");
        // Sideways: the camera sees the curve's plane nearly edge-on, where a
        // pointer moved up or down soon leaves it (and the point holds still).
        const ImVec2 to(h1.x + 90.0f, h1.y);
        sceneDrag(h1, to);
        sceneFrame(away, false);
        const ImVec2 h1b = centreOf("pt:curve1:1");
        const std::vector<glm::vec3> ptsDragged = curvePts();
        const glm::vec3 q1 = ptsDragged.size() == ptsUp.size() && ptsUp.size() >= 2 ? ptsDragged[1] : glm::vec3(0.0f);
        // The plane it moves in, as the editor picks it: flat in one of the
        // graph's planes, else the ground's.
        int k = 1;
        if (ptsUp.size() >= 2) {
            const glm::vec3 ext = glm::abs(ptsUp[1] - ptsUp[0]);
            k = ext.y <= 1e-3f ? 1 : ext.z <= 1e-3f ? 2 : ext.x <= 1e-3f ? 0 : 1;
        }
        const int a = (k + 1) % 3, b = (k + 2) % 3;
        check(ptsDragged.size() == ptsUp.size() && ptsUp.size() >= 2 && ptsDragged[0] == ptsUp[0] &&
                  q1 != ptsUp[1] && q1[k] == ptsUp[1][k] && onTenth(q1[a]) && onTenth(q1[b]) &&
                  history.revision() == revDrag + 1,
              "dragging it moves the Curve's own point, in its plane, snapped, as one undo step", str3(q1));
        check(std::hypot(h1b.x - to.x, h1b.y - to.y) < 2.0f,
              "...and the handle ends under the pointer, through the Transform's move and turn",
              std::to_string(h1b.x - to.x) + ", " + std::to_string(h1b.y - to.y) + " px off");
        history.undo(document);
        sceneFrame(away, false);
        check(curvePts() == ptsUp, "...and undo puts it back");
        const unsigned revMark = history.revision();

        // Only the selected points moved is a reshape: no handles through it.
        setOn(tName, "onlySelected", true);
        sceneFrame(away, false);
        check(where.count("pt:curve1:0") == 0, "a Transform of the selected points only gives no handles");
        setOn(tName, "onlySelected", false);

        // A Sweep: its path's points are handles (here through the Transform),
        // its profile's are not -- the profile is laid along the path.
        io.DisplaySize = ImVec2(3800.0f, 1400.0f);
        frame(false);
        click("add");
        click("add:curve");
        click("add");
        click("add:sweep");
        std::string sName;
        for (const auto& n : graph()->nodes)
            if (std::string(n->typeId()) == "sweep") sName = n->name;
        click("out:" + tName);
        click("in:" + sName + ":0");
        click("out:curve2");
        click("in:" + sName + ":1");
        click("node:" + sName);
        const proc::Node* sw = byName(sName);
        check(sw && sw->inputs.size() >= 2 && sw->inputs[0] == byName(tName)->id &&
                  byName("curve2") && sw->inputs[1] == byName("curve2")->id,
              "a Sweep along the moved curve with a second Curve as its profile, picked", sName);
        io.DisplaySize = ImVec2(3800.0f, 2400.0f);
        sceneFrame(away, false);
        sceneFrame(away, false);
        check(where.count("pt:curve1:0") == 1 && where.count("pt:curve2:0") == 0,
              "...shows the path's points as handles, not the profile's");
        pushed += history.revision() - revMark;
        for (unsigned i = 0; i < pushed; ++i) history.undo(document);
        io.DisplaySize = ImVec2(3800.0f, 1400.0f);
        frame(false);
        check(proc::hashOf(*graph()) == hUp, "...and undoing it all leaves the graph as it was",
              std::to_string(pushed) + " steps");
        frame(false);
    }

    // --- Picking nodes: one, several, a box --------------------------------------------------------
    auto key = [&](ImGuiKey k, ImGuiKey mod = ImGuiKey_None) {
        if (mod != ImGuiKey_None) io.AddKeyEvent(mod, true);
        io.AddKeyEvent(k, true);
        frame(false);
        io.AddKeyEvent(k, false);
        if (mod != ImGuiKey_None) io.AddKeyEvent(mod, false);
        frame(false);
        frame(false);
    };
    auto clickWith = [&](const std::string& k, ImGuiKey mod) {
        io.AddKeyEvent(mod, true);
        click(k);
        io.AddKeyEvent(mod, false);
        frame(false);
    };
    auto rightClick = [&](ImVec2 at) {
        mouse = at;
        frame(false);
        frame(false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        frame(false);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frame(false);
        frame(false);
    };
    auto pickedNames = [&] {
        std::vector<std::string> out;
        for (int id : panel.pickedNodes())
            if (const proc::Node* n = graph()->find(id)) out.push_back(n->name);
        std::sort(out.begin(), out.end());
        std::string s;
        for (const auto& n : out) s += n + " ";
        return s;
    };
    click("arrange");
    click("node:hub");
    check(pickedNames() == "hub ", "a click picks one node", pickedNames());
    clickWith("node:spine", ImGuiMod_Shift);
    check(pickedNames() == "hub spine ", "Shift+click adds one", pickedNames());
    clickWith("node:hub", ImGuiMod_Shift);
    check(pickedNames() == "spine ", "...and Shift+click on a picked one takes it away", pickedNames());
    {
        const auto hubR = where["node:hub"], spineR = where["node:spine"];
        const ImVec2 from(std::min(hubR.first.x, spineR.first.x) - 6.0f, std::min(hubR.first.y, spineR.first.y) - 6.0f);
        const ImVec2 to(std::max(hubR.second.x, spineR.second.x) + 6.0f, std::max(hubR.second.y, spineR.second.y) - 4.0f);
        drag(from, to);
    }
    check(pickedNames() == "hub spine ", "a box drawn on the empty canvas picks what it touches", pickedNames());
    {
        const ImVec2 hub0 = topLeft("node:hub"), spine0 = topLeft("node:spine");
        const unsigned rev = history.revision();
        const ImVec2 grab = centreOf("node:hub");
        drag(grab, ImVec2(grab.x + 160.0f, grab.y + 40.0f));
        frame(false);
        const ImVec2 hub1 = topLeft("node:hub"), spine1 = topLeft("node:spine");
        check(near2(ImVec2(hub1.x - hub0.x, hub1.y - hub0.y), ImVec2(spine1.x - spine0.x, spine1.y - spine0.y), em + 1.0f) &&
                  hub1.x - hub0.x > 100.0f && history.revision() == rev + 1,
              "dragging one picked node moves all the picked ones, one undo step");
    }

    // --- The Delete key: nodes, never the object --------------------------------------------------
    {
        mouse = empty;
        frame(false);
        frame(false);
        check(panel.ownsKeys(), "with the pointer on the window, the keyboard is the window's");
        const std::size_t ents = entities.size();
        const std::size_t nodes = graph()->nodes.size();
        const unsigned rev = history.revision();
        key(ImGuiKey_Delete);
        check(!byName("hub") && !byName("spine") && graph()->nodes.size() == nodes - 2 &&
                  entities.size() == ents && history.revision() == rev + 1,
              "Delete takes the picked nodes out -- the object stays -- in one undo step");
        history.undo(document);
        frame(false);
        check(byName("hub") && byName("spine"), "...and undo brings both back");
        key(ImGuiKey_A);
        check(panel.pickedNodes().size() == graph()->nodes.size(), "A picks every node");
        key(ImGuiKey_A, ImGuiMod_Alt);
        check(panel.pickedNodes().empty(), "Alt+A picks none");
    }

    // --- Shift+A: the Add menu at the pointer ---------------------------------------------------------
    {
        const ImVec2 spot(empty.x - 200.0f, empty.y - 120.0f);
        mouse = spot;
        frame(false);
        key(ImGuiKey_A, ImGuiMod_Shift);
        check(where.count("addhere:search") == 1 && where.count("addhere:box") == 1,
              "Shift+A opens the Add menu, with a search field");
        click("addhere:box");
        const proc::Node* b2 = byName("box2");
        frame(false);
        const ImVec2 c = centreOf("node:box2");
        check(b2 && b2->placed && near2(c, spot, em * 1.2f),
              "a node from the menu lands where the pointer was",
              std::to_string(c.x - spot.x) + ", " + std::to_string(c.y - spot.y));
        mouse = ImVec2(spot.x, spot.y + 200.0f);
        frame(false);
        key(ImGuiKey_A, ImGuiMod_Shift);
        io.AddInputCharactersUTF8("swe");
        frame(false);
        key(ImGuiKey_Enter);
        check(byName("sweep1") != nullptr, "typing into the menu and Enter adds the first match (sweep)");
        rightClick(ImVec2(spot.x - 260.0f, spot.y));
        check(where.count("addhere:search") == 1, "a right-click on the empty canvas opens it too");
        key(ImGuiKey_Escape);
        rightClick(centreOf("node:box2"));
        check(where.count("menu:bypass") == 1, "a right-click on a node opens its menu");
        click("menu:bypass");
        check(byName("box2") && byName("box2")->bypass, "...whose Bypass is a click");
        rightClick(centreOf("node:box2"));
        click("menu:delete");
        check(!byName("box2"), "...and so is Delete");
    }

    // --- A node put down over a wire goes into it ---------------------------------------------------
    {
        // The wire from hub into hub_plates: its middle is halfway between its dots.
        auto wireMid = [&] {
            const ImVec2 a = centreOf("out:hub"), b = centreOf("in:hub_plates:0");
            return ImVec2(0.5f * (a.x + b.x), 0.5f * (a.y + b.y));
        };
        const int hubId = byName("hub")->id;
        // Two inputs (Sweep): not a node that goes into a wire.
        drag(centreOf("node:sweep1"), wireMid());
        const proc::Node* sw = byName("sweep1");
        check(byName("hub_plates")->inputs[0] == hubId && sw && (sw->inputs.empty() || sw->inputs[0] < 0),
              "a node with two inputs dropped on a wire is only moved");
        history.undo(document);
        frame(false);
        // One input, nothing wired: dragged over the wire, it goes in between.
        mouse = ImVec2(empty.x - 200.0f, empty.y - 320.0f);
        frame(false);
        key(ImGuiKey_A, ImGuiMod_Shift);
        io.AddInputCharactersUTF8("transf");
        frame(false);
        key(ImGuiKey_Enter);
        const proc::Node* t = panel.pickedNodes().empty() ? nullptr : graph()->find(panel.pickedNodes()[0]);
        const std::string tName = t ? t->name : "";
        frame(false);
        const unsigned rev1 = history.revision();
        const std::size_t faces1 = meshFaces();
        drag(centreOf("node:" + tName), wireMid());
        frame(false);
        const proc::Node* tn = byName(tName);
        check(tn && tn->inputs.size() == 1 && tn->inputs[0] == hubId &&
                  byName("hub_plates")->inputs[0] == tn->id && history.revision() == rev1 + 1,
              "a node with one input dragged onto a wire is wired in between, as one undo step", tName);
        check(meshFaces() == faces1, "...and the object is cooked through it (a Transform keeps the faces)");
        history.undo(document);
        frame(false);
        tn = byName(tName);
        check(tn && (tn->inputs.empty() || tn->inputs[0] < 0) && byName("hub_plates")->inputs[0] == hubId,
              "...and undo takes it out again");
        // Straight from the Add menu, opened over the wire.
        mouse = wireMid();
        frame(false);
        key(ImGuiKey_A, ImGuiMod_Shift);
        io.AddInputCharactersUTF8("transf");
        frame(false);
        key(ImGuiKey_Enter);
        const proc::Node* t2 = panel.pickedNodes().empty() ? nullptr : graph()->find(panel.pickedNodes()[0]);
        check(t2 && t2->name != tName && t2->inputs.size() == 1 && t2->inputs[0] == hubId &&
                  byName("hub_plates")->inputs[0] == t2->id,
              "a node added from the menu over a wire goes into it");
        history.undo(document);
        frame(false);
    }

    // --- The Prefab node ---------------------------------------------------------------------------------
    {
        // A stand-in for the project's prefab cache: a lamp post, a root with a part.
        int spawned = 0;
        panel.prefabNames = [] { return std::vector<std::string>{"Lamp"}; };
        panel.spawnPrefab = [&](const std::string& name, int& counter) {
            std::vector<Entity> es;
            if (name == "Crate") {           // a mesh in its own material, 2 m off its root
                Entity root;
                root.id = counter++;
                root.name = "Crate";
                root.type = EntityType::Empty;
                Entity part;
                part.id = counter++;
                part.name = "Crate box";
                part.parent = root.id;
                part.localCenter = glm::vec3(2.0f, 0.0f, 0.0f);
                part.half = glm::vec3(0.5f);
                auto mc = std::make_unique<MeshComponent>();
                mc->mesh = EditMesh::box(glm::vec3(0.5f));
                part.components.items.push_back(std::move(mc));
                auto mat = std::make_unique<MaterialComponent>();
                mat->material = fitzel::AssetId{7, 9};
                part.components.items.push_back(std::move(mat));
                es.push_back(std::move(root));
                es.push_back(std::move(part));
                return es;
            }
            if (name != "Lamp") return es;
            ++spawned;
            Entity root;
            root.id = counter++;
            root.name = "Lamp";
            root.type = EntityType::Empty;
            Entity part;
            part.id = counter++;
            part.name = "Lamp post";
            part.parent = root.id;
            part.localCenter = glm::vec3(0.0f, 1.0f, 0.0f);
            es.push_back(root);
            es.push_back(part);
            return es;
        };
        const int owner = entities[0].id;
        auto made = [&] {
            std::vector<const Entity*> out;
            for (const Entity& en : entities)
                if (en.parent == owner && en.components.get<ProcMadeComponent>()) out.push_back(&en);
            return out;
        };
        // The station is the object again (a test above showed the ring alone).
        click("node:station");
        click("show");
        mouse = ImVec2(empty.x - 420.0f, empty.y - 260.0f);
        frame(false);
        key(ImGuiKey_A, ImGuiMod_Shift);
        click("addhere:prefab");
        click("prefab");
        click("prefab:Lamp");
        check(setting("prefab1", "prefab") == "Lamp" && made().empty(),
              "a Prefab node, the prefab picked -- nothing placed while it is not wired in");
        const proc::Node* st = byName("station");
        const std::string freeDot = "in:station:" + std::to_string(st ? st->inputs.size() : 0);
        drag(centreOf("out:prefab1"), centreOf(freeDot));
        frame(false);
        check(made().size() == 1 && entities.size() >= 3,
              "wired into the output: the prefab stands under the object, as objects",
              std::to_string(made().size()) + " placed");
        const glm::vec3 at0 = made().empty() ? glm::vec3(0.0f) : made()[0]->localCenter;
        const int id0 = made().empty() ? -1 : made()[0]->id;
        click("node:prefab1");
        click("move.x+");
        click("move.x+");
        const glm::vec3 at1 = made().empty() ? glm::vec3(0.0f) : made()[0]->localCenter;
        check(made().size() == 1 && std::abs(at1.x - at0.x - 1.0f) < 1e-3f,
              "moving it in the graph puts it down afresh, one metre on");
        const int spawnedBefore = spawned;
        click("node:hub");
        click("radius+");
        check(spawned == spawnedBefore && made().size() == 1,
              "a change to the faces alone leaves the placed prefab alone");
        history.undo(document);   // the radius
        history.undo(document);   // the second metre
        frame(false);
        check(made().size() == 1 && std::abs(made()[0]->localCenter.x - at0.x - 0.5f) < 1e-3f,
              "undo puts the placed prefab back where it was");
        click("node:prefab1");
        key(ImGuiKey_Delete);
        check(made().empty() && !byName("prefab1"), "deleting the Prefab node takes its objects away");
        history.undo(document);
        frame(false);
        check(made().size() == 1, "...and undo brings them back");
        (void)id0;

        // --- The SVG node's picker: the project's drawings, by their path in it -----------
        {
            namespace fs = std::filesystem;
            const fs::path dir = fs::temp_directory_path() / "procpanelcheck_svg";
            fs::create_directories(dir / "logos");
            std::ofstream(dir / "logos" / "plate.svg")
                << "<svg viewBox=\"0 0 100 50\"><path fill-rule=\"evenodd\" "
                   "d=\"M0 0 H100 V50 H0 Z M40 25 A10 10 0 1 0 60 25 A10 10 0 1 0 40 25 Z\"/></svg>";
            proc::projectDir() = [dir] { return dir.generic_string(); };
            mouse = ImVec2(empty.x - 420.0f, empty.y - 140.0f);
            frame(false);
            key(ImGuiKey_A, ImGuiMod_Shift);
            click("addhere:svg");
            click("file");
            click("file:logos/plate.svg");
            check(setting("svg1", "file") == "logos/plate.svg",
                  "the SVG node's File lists the project's drawings and keeps the one picked by its path there",
                  setting("svg1", "file").dump());
            click("node:svg1");
            key(ImGuiKey_Delete);
            check(!byName("svg1"), "...and the node goes again");
            proc::projectDir() = nullptr;
        }

        // --- Realize: the panel's look into a prefab ------------------------------------------
        {
            EditMesh rm;
            const bool ok = panel.realizePrefab("Crate", rm);
            glm::vec3 mn(0.0f), mx(0.0f);
            if (ok) rm.bounds(mn, mx);
            check(ok && rm.faces.size() == 6 && std::abs(mn.x - 1.5f) < 1e-4f && std::abs(mx.x - 2.5f) < 1e-4f,
                  "Realize sees a prefab's mesh where its part sits",
                  std::to_string(rm.faces.size()) + " faces, x " + std::to_string(mn.x) + ".." + std::to_string(mx.x));
            check(ok && rm.faceMaterial(0) == fitzel::AssetId{7, 9}, "...in the part's own material");
            EditMesh lamp;
            check(!panel.realizePrefab("Lamp", lamp) && !panel.realizePrefab("Nothing", lamp),
                  "a prefab that is not plain meshes (or none at all) is not realized");
        }

        // --- Bake to mesh -------------------------------------------------------------------------
        {
            const std::size_t facesNow = meshFaces();
            const unsigned rb = history.revision();
            const auto children = [&] {
                std::size_t n = 0;
                for (const Entity& en : entities) n += en.parent == owner;
                return n;
            };
            const std::size_t kids = children();
            click("bake");
            frame(false);
            check(!graph() && meshFaces() == facesNow && history.revision() == rb + 1,
                  "Bake to mesh: the graph goes, the mesh stays, one undo step",
                  std::to_string(meshFaces()) + " faces (had " + std::to_string(facesNow) + ")");
            check(made().empty() && children() == kids,
                  "...the placed prefab stays as an ordinary object");
            history.undo(document);
            frame(false);
            check(graph() && made().size() == 1 && meshFaces() == facesNow,
                  "undo brings the graph and its placed prefab back");
        }
    }

    // --- Parameters: the object's own controls ------------------------------------------------
    {
        click("node:hub");
        auto parmVal = [&](const char* name) {
            const proc::Graph* gg = graph();
            const proc::Parm* p = gg ? gg->parm(name) : nullptr;
            return p ? p->value.x : -1.0f;
        };
        auto expr = [&](const std::string& node, const std::string& key) -> std::string {
            const proc::Node* n = byName(node);
            if (!n) return "(no node)";
            auto it = n->exprs.find(key);
            return it == n->exprs.end() ? "" : it->second;
        };
        auto shown = [&](const std::string& node, const std::string& key) -> std::string {
            const proc::Node* n = byName(node);
            return n && graph() ? proc::shownValue(*graph(), *n, key) : "(no node)";
        };
        // The hub's radius was typed to 11.5 above: the spokes start there.
        check(graph() && graph()->parms.size() == 8 && shown("spoke", "length") == "43.5",
              "the Ring station comes with its own parameters; the spokes reach hub to ring",
              shown("spoke", "length"));
        click("page:parms");
        check(where.count("parm:ring_radius+") == 1 && where.count("parm:folder:Ring") == 1,
              "the Parameters page shows them as a panel, in folders");
        check(where.count("parm:beacon_share=") == 1, "...the beacon share while beacons are on");
        const std::size_t f0 = meshFaces();
        const unsigned rp = history.revision();
        click("parm:ring_radius+");
        check(parmVal("ring_radius") == 61.0f && history.revision() == rp + 1,
              "a parameter's + moves it one step, as one undo step");
        check(shown("spoke", "length") == "44.5" && shown("truss_frame", "center.x") == "33.75",
              "...and every setting that follows it moves with it", shown("truss_frame", "center.x"));
        (void)f0;
        click("parm:beacons_on");
        check(parmVal("beacons_on") == 0.0f && where.count("parm:beacon_share=") == 0,
              "a toggle off hides what it says to hide (hide when !beacons_on)");
        history.undo(document);
        history.undo(document);
        frame(false);
        check(parmVal("ring_radius") == 60.0f && parmVal("beacons_on") == 1.0f, "undo puts the parameters back");

        // Promote a setting of the hub; follow it elsewhere.
        click("page:node");
        click("node:hub");
        check(where.count("link:radius") == 1, "a setting's name is a button");
        const unsigned rpr = history.revision();
        click("link:radius");
        check(where.count("promote:radius") == 1, "...that opens what it can follow");
        click("promote:radius");
        check(graph() && graph()->parm("radius") && parmVal("radius") == 11.5f && expr("hub", "radius") == "radius" &&
                  history.revision() == rpr + 1,
              "Promote: a parameter with the setting's value, the setting following it, one undo step",
              expr("hub", "radius"));
        frame(false);
        check(where.count("expr:radius") == 1 && where.count("radius+") == 0,
              "the setting shows its expression instead of a stepper");
        // Write an expression: Segments = spokes * 8.
        click("link:segments");
        click("writeexpr:segments");
        frame(false);
        check(expr("hub", "segments") == "32" && ImGui::IsAnyItemActive(),
              "Write an expression starts from the value, the field taking the keyboard", expr("hub", "segments"));
        key(ImGuiKey_A, ImGuiMod_Ctrl);
        io.AddInputCharactersUTF8("spokes * 8");
        frame(false);
        key(ImGuiKey_Enter);
        frame(false);
        check(expr("hub", "segments") == "spokes * 8" && shown("hub", "segments") == "32",
              "a typed expression lands, and gives its value", expr("hub", "segments"));
        // The parameter's panel drives it, and its errors are said.
        click("page:parms");
        click("parm:spokes+");
        check(shown("hub", "segments") == "40", "the hub's segments follow the spokes parameter now");
        // Keep the value, drop the expression.
        click("page:node");
        click("link:segments");
        click("freeze:segments");
        nlohmann::json segs = setting("hub", "segments");
        check(expr("hub", "segments").empty() && segs == 40, "Keep the value: a number again, the one it had",
              segs.dump());

        // Edit interface: rename, and the expressions follow.
        click("page:parms");
        click("parm.iface");
        check(where.count("parm.row:spokes") == 1, "Edit interface lists the parameters");
        click("parm.row:spokes");
        check(where.count("parm.user:four_spokes.count") == 1, "...and says who follows the picked one");
        click("parm.name");
        frame(false);
        key(ImGuiKey_A, ImGuiMod_Ctrl);
        io.AddInputCharactersUTF8("arms");
        frame(false);
        key(ImGuiKey_Enter);
        frame(false);
        check(graph() && graph()->parm("arms") && expr("four_spokes", "count") == "arms",
              "renaming a parameter renames it in the expressions", expr("four_spokes", "count"));
        // Delete one: what followed it keeps its value.
        click("parm.row:radius");
        click("parm.delete");
        check(graph() && !graph()->parm("radius") && expr("hub", "radius").empty() &&
                  setting("hub", "radius") == 11.5,
              "deleting a parameter leaves its followers with the value it gave",
              setting("hub", "radius").dump() + " / " + expr("hub", "radius"));
        click("parm.iface");

        // The Inspector card: the same panel, its own probe names, one undo step.
        show = false;
        cardFor = entities[static_cast<std::size_t>(sel.index())].id;
        frame(false);
        frame(false);
        const unsigned rc = history.revision();
        cardChanged = false;
        click("card:ring_width+");
        check(cardChanged && graph() && graph()->parm("ring_width")->value.x == 10.5f,
              "the Inspector card sets a parameter and says it did");
        frame(false);
        check(history.revision() == rc + 1 && shown("spoke", "length") == "43.25",
              "...cooked, as one undo step of the panel's", shown("spoke", "length"));
        cardFor = -1;
        show = true;
        frame(false);
        frame(false);
    }

    // --- Undo all the way back --------------------------------------------------------------------
    // (revision() counts undos too, so the walk back stops on the preset itself.)
    int undos = 0;
    while (history.canUndo() && !(graph() && proc::hashOf(*graph()) == presetHash)) {
        history.undo(document);
        ++undos;
    }
    frame(false);
    check(graph() && proc::hashOf(*graph()) == presetHash && meshFaces() == presetFaces,
          "undoing every step brings the preset back exactly",
          std::to_string(undos) + " steps, " + std::to_string(meshFaces()) + " faces");
    history.undo(document);
    frame(false);
    check(entities.empty(), "...and one more takes the object away");
    frame(false);
    check(where.count("tile:0") == 1, "with nothing selected, the window offers the presets");

    // --- Rocks: what Rock texture paints becomes a material of the object's own ---------------
    {
        const fs::path proj = dir / "rockproj";
        fs::create_directories(proj, ec);
        assetDb.mountProject(proj);
        assetDb.refresh();
        int boulder = -1;
        for (std::size_t i = 0; i < procpreset::list().size(); ++i)
            if (std::string(procpreset::list()[i].name) == "Boulder") boulder = static_cast<int>(i);
        const std::size_t matsBefore = materials.size();
        click("tile:" + std::to_string(boulder));
        auto entity = [&](int id) -> Entity* {
            for (Entity& e : entities)
                if (e.id == id) return &e;
            return nullptr;
        };
        auto findMat = [&](const fitzel::AssetId& id) -> const MaterialDef* {
            for (const MaterialDef& m : materials)
                if (m.assetId == id) return &m;
            return nullptr;
        };
        auto wears = [&](const Entity* e, const fitzel::AssetId& id) {
            const MeshComponent* mc = e ? e->components.get<MeshComponent>() : nullptr;
            if (!mc || mc->mesh.faces.empty() || mc->mesh.faceMat.size() != mc->mesh.faces.size()) return false;
            return std::all_of(mc->mesh.faceMat.begin(), mc->mesh.faceMat.end(), [&](const fitzel::AssetId& f) { return f == id; });
        };
        auto rec = [&](Entity* e) -> ProcGraphComponent::Baked* {
            ProcGraphComponent* pg = e ? e->components.get<ProcGraphComponent>() : nullptr;
            if (!pg) return nullptr;
            auto it = pg->baked.find("paint");
            return it == pg->baked.end() ? nullptr : &it->second;
        };
        // The stem the files go under, and the note beside them.
        auto stem = [&](const fitzel::AssetId& id) {
            const MaterialDef* md = findMat(id);
            std::string safe;
            for (char c : md ? md->name : std::string()) safe.push_back(std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
            return (proj / "textures" / "procedural" / (safe + "-" + id.toString().substr(0, 8))).string();
        };
        auto note = [&](const fitzel::AssetId& id) -> std::uint64_t {
            std::FILE* f = std::fopen((stem(id) + ".bake").c_str(), "rb");
            if (!f) return 0;
            char buf[64] = {};
            const std::size_t n = std::fread(buf, 1, sizeof buf - 1, f);
            std::fclose(f);
            buf[n] = 0;
            return std::strtoull(buf, nullptr, 16);
        };
        const int rockId = sel.valid() ? entities[static_cast<std::size_t>(sel.index())].id : -1;
        ProcGraphComponent::Baked* r = rec(entity(rockId));
        check(r && materials.size() == matsBefore + 1 && findMat(r->material) && r->hash != 0,
              "the Boulder tile makes a rock with a material of its own", std::to_string(materials.size() - matsBefore));
        if (r) {
            const fitzel::AssetId mat = r->material;
            const std::uint64_t h0 = r->hash;
            check(wears(entity(rockId), mat), "...which every face wears, none the stand-in");
            panel.writeBakes();
            const MaterialDef* md = findMat(mat);
            check(fs::exists(stem(mat) + "_color.png") && fs::exists(stem(mat) + "_normal.png") &&
                      fs::exists(stem(mat) + "_orm.png") && note(mat) == h0,
                  "its maps are written into the project's textures/procedural, with the note", stem(mat));
            check(md && md->texId.valid() && md->normalTexId.valid() && md->ormTexId.valid() &&
                      assetDb.pathForId(md->texId).filename() == fs::path(stem(mat) + "_color.png").filename(),
                  "...and the material takes them by their ids");
            // A change repaints the same material.
            const Entity before = *entity(rockId);
            entity(rockId)->components.get<ProcGraphComponent>()->graph.parm("moss")->value.x = 0.6f;
            panel.cookInto(*entity(rockId));
            r = rec(entity(rockId));
            const std::uint64_t h1 = r ? r->hash : 0;
            panel.writeBakes();
            check(r && r->material == mat && h1 != h0 && note(mat) == h1 && materials.size() == matsBefore + 1,
                  "changing the rock paints its own material again");
            // A copy wears the same; changed, the original gets one of its own.
            Entity copy = *entity(rockId);
            copy.id = nextId++;
            copy.name = "Boulder copy";
            entities.push_back(copy);
            entity(rockId)->components.get<ProcGraphComponent>()->graph.parm("moss")->value.x = 0.05f;
            panel.cookInto(*entity(rockId));
            r = rec(entity(rockId));
            ProcGraphComponent::Baked* rc2 = rec(entity(copy.id));
            check(r && rc2 && r->material != mat && rc2->material == mat && rc2->hash == h1 &&
                      wears(entity(copy.id), mat) && wears(entity(rockId), r->material),
                  "a copy keeps the material; the changed original gets its own");
            // The original taken back to its first state while the copy is on
            // the second (an undo past a prefab of it): the next frames give
            // it a material of its own rather than paint the copy's over.
            const fitzel::AssetId mine = r ? r->material : fitzel::AssetId{};
            {
                Entity* a = entity(rockId);
                a->components = before.components;
            }
            for (int i = 0; i < 4; ++i) frame(false);
            r = rec(entity(rockId));
            rc2 = rec(entity(copy.id));
            panel.writeBakes();
            check(r && rc2 && r->hash == h0 && r->material != mat && rc2->material == mat && wears(entity(rockId), r->material) &&
                      wears(entity(copy.id), mat) && note(mat) == h1 && note(r->material) == h0,
                  "taken back while a copy is not, the rock is painted again on a material of its own");
            const fitzel::AssetId settled = r ? r->material : fitzel::AssetId{};
            const std::size_t matsNow = materials.size();
            for (int i = 0; i < 40; ++i) frame(false);
            panel.writeBakes();
            check(rec(entity(rockId)) && rec(entity(rockId))->material == settled && materials.size() == matsNow &&
                      note(settled) == h0 && note(mat) == h1,
                  "...and it stays settled: nobody paints over anybody");
            (void)mine;
        }
        assetDb.unmountProjects();
    }

    ImGui::DestroyContext();
    std::printf("\nprocpanelcheck: %s (%d failed)\n", failures ? "FAILED" : "all passed", failures);
    return failures ? 1 : 0;
}