// cadpanelcheck -- the Parametric design window (CadPanel.hpp), driven the way
// a hand drives it, and a picture of it.
//
// uvpanelcheck's trick applied to the parametric designer: the window drawn
// through the editor's own Gui and theme, over a Document, a CommandStack and
// a Selection held here. Mouse and key events go into ImGui's queue frame by
// frame and the design is checked afterwards: a face picked with the mouse in
// the 3D view, a sketch opened on it, a rectangle drawn with two clicks (and
// its right angles inferred), a dimension typed as "Slot = 14" (the parameter
// made on the spot), a line drawn a little off level made horizontal, a circle
// on the origin, a corner filleted, a point dragged, a curve deleted, then
// the sketch cut through the block -- its volume against the region's area --
// and the scene's undo followed by the window. Then the part as a scene
// object: a click in the viewport lands on the part before its body, a
// parameter change rebuilds it IN PLACE (the same objects, the material and
// collider given to the body in the scene kept, a lamp hung on the part still
// on it, the design's origin where it stood), the window follows the scene's
// selection, and the Inspector's card switches to the part it is shown for.
// Pictures: the sketch (out.png), the part with the Inspector card beside it
// (out-part.png) and the window docked narrow (out-narrow.png). Run from the
// directory the shaders were copied to (build/linux/bin).
//
//   cadpanelcheck [out.png] [--size WxH]

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>

#include <fitzel/core/Window.hpp>
#include <fitzel/rhi/Device.hpp>
#include <fitzel/ui/Gui.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "../src/CadPanel.hpp"
#include "../src/Command.hpp"
#include "../src/Document.hpp"
#include "../src/SandboxMath.hpp"
#include "../src/Selection.hpp"
#include "../src/UiStyle.hpp"

using namespace cad;

static int g_fail = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) { ++g_fail; std::printf("  FAIL %s:%d  ", __FILE__, __LINE__); \
                       std::printf(__VA_ARGS__); std::printf("\n"); }      \
        else { std::printf("  ok   "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    } while (0)

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::string out = "cadpanel.png";
    int w = 1400, h = 950;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--size" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &w, &h);
        else if (!a.empty() && a[0] != '-') out = a;
    }
    fitzel::Window window(fitzel::WindowConfig{
        .width = w, .height = h, .title = "cadpanelcheck", .vsync = false, .maximized = false});
    fitzel::Gui gui(window);
    fitzel::rhi::Device& gpu = window.device();
    ui::setBoldFont(gui.boldFont());
    ImGui::GetIO().IniFilename = nullptr;
    // Only the events this check puts in: the window sits on a real desktop,
    // where the real pointer passing over it (or the focus going elsewhere)
    // would otherwise move ImGui's mouse between a click's two frames.
    GLFWwindow* native = window.nativeHandle();
    glfwSetCursorPosCallback(native, nullptr);
    glfwSetCursorEnterCallback(native, nullptr);
    glfwSetMouseButtonCallback(native, nullptr);
    glfwSetScrollCallback(native, nullptr);
    glfwSetKeyCallback(native, nullptr);
    glfwSetCharCallback(native, nullptr);
    glfwSetWindowFocusCallback(native, nullptr);
    ImGui_ImplGlfw_CursorEnterCallback(native, 1);

    Document doc;
    CommandStack history;
    Selection sel(doc.entities());
    int counter = 1;
    std::string status;
    cadui::CadTool tool({doc, history, sel, counter, [](float) { return glm::vec3(0.0f); }, status});
    bool show = true;
    glm::vec3 framedAt(-1.0f);
    tool.setFrame([&](const glm::vec3& c, float) { framedAt = c; });
    // The window's size when set (else as it opens), and the Inspector card
    // drawn beside it for `cardFor` (-1: none).
    ImVec2 panelSize(0.0f, 0.0f);
    int cardFor = -1;

    const auto frame = [&] {
        window.pollEvents();
        int fw = 0, fh = 0;
        window.framebufferSize(fw, fh);
        gpu.setViewport(0, 0, fw, fh);
        gpu.setClearColor(glm::vec4(0.10f, 0.11f, 0.13f, 1.0f));
        gpu.clear(fitzel::rhi::ClearColor);
        gui.beginFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        if (panelSize.x > 0.0f) ImGui::SetWindowSize("Parametric design", panelSize, ImGuiCond_Always);
        tool.update();
        if (show) tool.panel(show);
        if (cardFor >= 0) {
            const ImVec2 ws = ImGui::GetIO().DisplaySize;
            ImGui::SetNextWindowPos(ImVec2(ws.x - 380.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(380.0f, ws.y), ImGuiCond_Always);
            ImGui::Begin("Inspector");
            ui::header("Parametric design", ImGuiTreeNodeFlags_DefaultOpen);
            tool.card(cardFor, show);
            ImGui::End();
        }
        gui.endFrame();
        window.swapBuffers();
    };
    ImGuiIO& io = ImGui::GetIO();
    const auto at = [&](ImVec2 p) { io.AddMousePosEvent(p.x, p.y); frame(); frame(); };
    const auto click = [&](int b) { io.AddMouseButtonEvent(b, true); frame(); io.AddMouseButtonEvent(b, false); frame(); };
    const auto key = [&](ImGuiKey k) { io.AddKeyEvent(k, true); frame(); io.AddKeyEvent(k, false); frame(); };
    // Until the window has built and pushed what it has (a minute at most).
    const auto settle = [&] {
        for (int k = 0; k < 4; ++k) frame();
        const auto t0 = std::chrono::steady_clock::now();
        while (!tool.idle() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(60)) frame();
        for (int k = 0; k < 4; ++k) frame();
    };
    const auto sketchOf = [&]() -> Sketch* {
        Feature* f = tool.editDesign().feature(tool.editingSketch());
        return f ? &f->sketch : nullptr;
    };
    const auto volume = [&] {
        double v = 0.0;
        for (const SolidMesh& m : tool.meshes()) v += m.volume();
        return v;
    };

    // --- A part placed ---------------------------------------------------------------
    std::printf("[cadpanelcheck] placing\n");
    for (int i = 0; i < 4; ++i) frame();
    tool.placeAt(glm::vec3(0.0f));
    settle();
    CHECK(doc.entities().size() == 2 && doc.entities()[0].components.get<CadComponent>(),
          "placed: a root with the design and one body (%zu entities)", doc.entities().size());
    CHECK(std::abs(volume() - 12000.0) < 12.0, "the starter block is 40 x 30 x 10 (%.1f mm3)", volume());
    const int extrudeId = tool.design().features[1].id;
    {
        const Entity& root = doc.entities()[0];
        const Entity& body = doc.entities()[1];
        const auto* bc = body.components.get<CadBodyComponent>();
        CHECK(bc && bc->index == 0 && body.parent == root.id, "the body is marked as the design's body 0, under the root");
        CHECK(glm::length(root.center - body.center) < 1e-4f && glm::all(glm::greaterThanEqual(root.half, body.half - 1e-5f)),
              "the root stands in the middle of the part, as big as it (half %.4f %.4f %.4f)", root.half.x, root.half.y, root.half.z);
        // The viewport's pick (ViewportPick.cpp): every box the ray enters, nearest first, ties by id.
        const glm::vec3 ro = root.center + glm::vec3(0.3f, 1.0f, 0.2f), rd = glm::normalize(root.center - ro);
        std::vector<std::pair<float, int>> hits;
        for (const Entity& e : doc.entities()) {
            const float t = rayAABB(ro, rd, e.center - e.half, e.center + e.half);
            if (t >= 0.0f) hits.emplace_back(t, e.id);
        }
        std::sort(hits.begin(), hits.end());
        CHECK(hits.size() == 2 && hits[0].second == root.id, "a click on the part picks the part first, its body on the second click");
        CHECK(glm::length(framedAt - root.center) < 1e-5f, "placing it frames it in the viewport");
    }

    // --- A face picked in the view ----------------------------------------------------------
    std::printf("[cadpanelcheck] picking\n");
    at(tool.previewToScreen(glm::dvec3(5.0, 3.0, 10.0)));
    const Tag top = makeTag(extrudeId, 0, kRoleEnd);
    CHECK(tool.hovered() == top, "the mouse over the top shows the end face (%s)", faceName(tool.design(), tool.hovered()).c_str());
    click(0);
    CHECK(tool.picked() == top, "a click picks it");

    // --- A sketch on it ---------------------------------------------------------------------
    std::printf("[cadpanelcheck] sketching\n");
    tool.addForTest(FeatureKind::Sketch);
    for (int i = 0; i < 4; ++i) frame();
    Sketch* sk = sketchOf();
    CHECK(sk && tool.design().feature(tool.editingSketch())->plane.base == 3 &&
              tool.design().feature(tool.editingSketch())->plane.face == top,
          "a new sketch opens on the picked face");
    if (!sk) return 1;
    const int sketchId = tool.editingSketch();

    // Rectangle: R, two clicks.
    at(tool.sketchToScreen({0.0, 0.0}));
    key(ImGuiKey_R);
    at(tool.sketchToScreen({-8.0, -4.0}));
    click(0);
    at(tool.sketchToScreen({8.0, 4.0}));
    click(0);
    sk = sketchOf();
    int lines = 0, hv = 0;
    for (const SkCurve& c : sk->curves) lines += !c.fixed && c.type == CurveType::Line;
    for (const SkConstraint& c : sk->cons) hv += c.type == ConType::Horizontal || c.type == ConType::Vertical;
    CHECK(lines == 4 && hv == 4, "a rectangle: four lines, two horizontal and two vertical (%d, %d)", lines, hv);
    // Its bottom line: the one with both ends at the lowest y.
    int bottom = -1;
    double lowest = 1e9;
    for (const SkCurve& c : sk->curves) {
        if (c.fixed || c.type != CurveType::Line) continue;
        const double y = sk->point(c.p0)->p.y + sk->point(c.p1)->p.y;
        if (y < lowest) { lowest = y; bottom = c.id; }
    }

    // A dimension typed as a new parameter.
    key(ImGuiKey_D);
    at(tool.sketchToScreen({0.0, -4.0}));
    click(0);
    at(tool.sketchToScreen({0.0, -9.0}));
    click(0);
    for (int i = 0; i < 3; ++i) frame();
    io.AddInputCharactersUTF8("Slot = 14");
    frame();
    key(ImGuiKey_Enter);
    settle();
    sk = sketchOf();
    const Param* slot = nullptr;
    for (const Param& p : tool.design().params)
        if (p.name == "Slot") slot = &p;
    const SkConstraint* dim = nullptr;
    for (const SkConstraint& c : sk->cons)
        if (c.type == ConType::Distance && c.a == bottom) dim = &c;
    const SkCurve* bl = sk->curve(bottom);
    const double len = bl ? glm::length(sk->point(bl->p1)->p - sk->point(bl->p0)->p) : 0.0;
    CHECK(slot && slot->expr == "14" && dim && dim->expr == "Slot" && std::abs(len - 14.0) < 1e-6,
          "\"Slot = 14\" typed into a new dimension: the parameter, the dimension reading it, the line 14 long (%.4f)", len);

    // A line a little off level: made horizontal.
    key(ImGuiKey_L);
    at(tool.sketchToScreen({-8.0, 9.0}));
    click(0);
    at(tool.sketchToScreen({8.0, 9.3}));
    click(0);
    key(ImGuiKey_Escape);
    sk = sketchOf();
    int newLine = -1;
    for (const SkCurve& c : sk->curves)
        if (!c.fixed && c.type == CurveType::Line && std::abs(sk->point(c.p0)->p.y - 9.0) < 0.5) newLine = c.id;
    bool level = false;
    for (const SkConstraint& c : sk->cons) level |= c.type == ConType::Horizontal && c.a == newLine;
    CHECK(newLine >= 0 && level && std::abs(sk->point(sk->curve(newLine)->p0)->p.y - sk->point(sk->curve(newLine)->p1)->p.y) < 1e-9,
          "a line drawn 1 degree off level comes out horizontal, the constraint added");

    // A circle on the origin.
    key(ImGuiKey_C);
    at(tool.sketchToScreen({0.0, 0.0}));
    click(0);
    at(tool.sketchToScreen({2.5, 0.0}));
    click(0);
    sk = sketchOf();
    int circle = -1;
    for (const SkCurve& c : sk->curves)
        if (c.type == CurveType::Circle) circle = c.id;
    CHECK(circle >= 0 && sk->curve(circle)->c == kOrigin && std::abs(sk->curve(circle)->r - 2.5) < 0.05,
          "a circle centred on the origin (snapped), radius 2.5");

    // A fillet at the rectangle's top right corner.
    int corner = -1;
    double best = -1e9;
    for (const SkCurve& c : sk->curves) {
        if (c.fixed || c.type != CurveType::Line || c.id == newLine) continue;
        for (int p : {c.p0, c.p1}) {
            const DV2 q = sk->point(p)->p;
            if (q.x + q.y > best) { best = q.x + q.y; corner = p; }
        }
    }
    if (corner < 0) {
        CHECK(false, "no rectangle corner to fillet");
        return 1;
    }
    key(ImGuiKey_F);
    at(tool.sketchToScreen(sk->point(corner)->p));
    click(0);
    sk = sketchOf();
    int arcs = 0, construction = 0, tangents = 0;
    for (const SkCurve& c : sk->curves) {
        arcs += c.type == CurveType::Arc;
        construction += !c.fixed && c.construction;
    }
    for (const SkConstraint& c : sk->cons) tangents += c.type == ConType::Tangent;
    CHECK(arcs == 1 && construction == 2 && tangents == 2, "a fillet: an arc tangent to two lines, the corner kept as construction");
    CHECK(std::abs(sk->point(sk->curve(bottom)->p1)->p.x - sk->point(sk->curve(bottom)->p0)->p.x) > 13.9,
          "and the width dimension still measures the sharp corner");

    // Drag the loose line's end: its other end follows (it is horizontal).
    key(ImGuiKey_S);
    const SkCurve* nl = sk->curve(newLine);
    const int dragged = nl->p0, other = nl->p1;
    at(tool.sketchToScreen(sk->point(dragged)->p));
    io.AddMouseButtonEvent(0, true);
    frame();
    for (int k = 1; k <= 6; ++k) at(tool.sketchToScreen(sk->point(dragged)->p + DV2(-0.4 * k, 0.6 * k)));
    io.AddMouseButtonEvent(0, false);
    frame();
    settle();
    sk = sketchOf();
    CHECK(std::abs(sk->point(other)->p.y - sk->point(dragged)->p.y) < 1e-9 && sk->point(dragged)->p.y > 9.5,
          "a dragged end moves, the line stays level (y %.3f)", sk->point(dragged)->p.y);

    // Select the circle by its rim and delete it.
    at(tool.sketchToScreen({0.0, 2.5}));
    click(0);
    key(ImGuiKey_Delete);
    sk = sketchOf();
    bool gone = true;
    for (const SkCurve& c : sk->curves) gone &= c.type != CurveType::Circle;
    CHECK(gone, "the circle clicked on its rim and deleted");

    // --- Cut through the block -----------------------------------------------------------------
    std::printf("[cadpanelcheck] cutting\n");
    tool.finishSketch();
    settle();
    tool.addForTest(FeatureKind::Extrude);
    settle();
    Feature& ex = tool.editDesign().features.back();
    CHECK(ex.kind == FeatureKind::Extrude && ex.sketchId == sketchId && ex.op == Op::Join,
          "an extrusion of the new sketch, joined (there is a body)");
    const double joined = volume();
    ex.op = Op::Cut;
    ex.flip = true;
    tool.edited();
    settle();
    double area = 0.0;
    {
        const auto it = tool.build().sketchRegions.find(sketchId);
        if (it != tool.build().sketchRegions.end())
            for (int i : defaultRegions(it->second)) area += it->second[static_cast<std::size_t>(i)].area;
    }
    const double expect = 12000.0 - 10.0 * area;
    CHECK(area > 100.0 && std::abs(volume() - expect) < 0.004 * expect,
          "cut through: %.1f mm3, the block less the region's %.2f mm2 x 10 (%.1f)", volume(), area, expect);
    CHECK(joined > 12000.0 - 1.0, "joined it had added material (%.1f)", joined);

    // --- Undo in the scene, the window follows ----------------------------------------------------
    std::printf("[cadpanelcheck] undo\n");
    history.undo(doc);
    settle();
    CHECK(tool.design().features.back().op == Op::Join, "undo: the window shows the extrusion joined again");
    history.redo(doc);
    settle();
    CHECK(tool.design().features.back().op == Op::Cut, "redo: cut again");

    // --- The part in the scene: rebuilt in place -------------------------------------------------
    std::printf("[cadpanelcheck] in the scene\n");
    const int rootId = tool.liveId();
    int bodyId = -1;
    for (const Entity& e : doc.entities())
        if (e.parent == rootId && e.components.get<CadBodyComponent>()) bodyId = e.id;
    // What the scene gives it: a material from the library on the body, its
    // collider made dynamic, a lamp hung on the part; and where its origin is.
    MaterialDef steel;
    steel.assetId = fitzel::AssetId::generate();
    steel.name = "Brushed steel";
    doc.materials().push_back(steel);
    {
        Entity* body = doc.find(bodyId);
        body->components.get<MaterialComponent>()->material = steel.assetId;
        body->components.get<PhysicsComponent>()->dynamic = true;
        Entity lamp;
        lamp.type = EntityType::Empty;
        lamp.name = "Lamp";
        lamp.id = counter++;
        lamp.parent = rootId;
        lamp.localCenter = glm::vec3(0.0f, 0.05f, 0.0f);
        doc.entities().push_back(lamp);
    }
    const auto originOf = [&] {
        const Entity* r = doc.find(rootId);
        return r->center - r->components.get<CadComponent>()->centre;
    };
    const glm::vec3 origin0 = originOf();
    const float half0 = doc.find(rootId)->half.x;
    const std::size_t count0 = doc.entities().size();
    for (Param& p : tool.editDesign().params)
        if (p.name == "Width") p.expr = "60 mm";
    tool.edited();
    settle();
    {
        const Entity* root = doc.find(rootId);
        const Entity* body = doc.find(bodyId);
        const Entity* lamp = nullptr;
        for (const Entity& e : doc.entities())
            if (e.name == "Lamp") lamp = &e;
        CHECK(root && body && doc.entities().size() == count0, "Width 40 -> 60: the same root and body (%zu entities)", doc.entities().size());
        CHECK(root && std::abs(root->half.x - half0 - 0.01f) < 2e-4f, "the part 20 mm wider (half %.4f -> %.4f m)", half0, root ? root->half.x : 0.0f);
        CHECK(body && body->components.get<MaterialComponent>()->material == steel.assetId, "the body keeps the material given to it in the scene");
        CHECK(body && body->components.get<PhysicsComponent>()->dynamic, "and its collider made dynamic");
        CHECK(lamp && lamp->parent == rootId, "the lamp hung on the part is still on it");
        CHECK(root && glm::length(originOf() - origin0) < 1e-5f, "the design's origin stays where it stood (moved %.6f m)",
              root ? glm::length(originOf() - origin0) : -1.0f);
        CHECK(sel.valid() && sel.activeId() == rootId, "the part is still the selection");
    }
    history.undo(doc);
    settle();
    {
        const Entity* lamp = nullptr;
        for (const Entity& e : doc.entities())
            if (e.name == "Lamp") lamp = &e;
        bool w40 = false;
        for (const Param& p : tool.design().params) w40 |= p.name == "Width" && p.expr == "40 mm";
        CHECK(w40 && doc.find(rootId) && std::abs(doc.find(rootId)->half.x - half0) < 1e-5f && lamp && lamp->parent == rootId,
              "undo: 40 wide again, the window with it, the lamp still on the part");
    }

    // --- The window and the Inspector follow the selection -------------------------------------------
    std::printf("[cadpanelcheck] selection\n");
    tool.placeAt(glm::vec3(0.3f, 0.0f, 0.0f), -1, true);
    settle();
    const int bracketId = tool.liveId();
    CHECK(bracketId != rootId && tool.design().name == "Bracket", "a second part, the example bracket, placed and edited");
    sel.select(bodyId);
    for (int i = 0; i < 4; ++i) frame();
    CHECK(tool.liveId() == rootId, "selecting the block's body in the scene: the window edits the block");
    // The window closed, the bracket's body selected: the Inspector shows
    // its card, which edits the bracket.
    int bracketBody = -1;
    for (const Entity& e : doc.entities())
        if (e.parent == bracketId && e.components.get<CadBodyComponent>()) bracketBody = e.id;
    show = false;
    sel.select(bracketBody);
    cardFor = bracketBody;
    for (int i = 0; i < 4; ++i) frame();
    CHECK(tool.liveId() == bracketId, "the Inspector's card for the bracket's body switches to the bracket");
    for (Param& p : tool.editDesign().params)
        if (p.name == "Width") p.expr = "70 mm";
    tool.edited();
    settle();
    CHECK(doc.find(bracketId) && std::abs(doc.find(bracketId)->half.x - 0.035f) < 5e-4f,
          "a parameter set from the card rebuilds the bracket with the window closed (70 mm wide: half %.4f m)",
          doc.find(bracketId) ? doc.find(bracketId)->half.x : 0.0f);
    show = true;
    sel.select(bracketId);
    settle();

    // --- The pictures --------------------------------------------------------------------------------
    const auto shoot = [&](const std::string& path) {
        for (int i = 0; i < 6; ++i) frame();
        int fw = 0, fh = 0;
        window.pollEvents();
        window.framebufferSize(fw, fh);
        gpu.setViewport(0, 0, fw, fh);
        gpu.clear(fitzel::rhi::ClearColor);
        gui.beginFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        if (panelSize.x > 0.0f) ImGui::SetWindowSize("Parametric design", panelSize, ImGuiCond_Always);
        tool.panel(show);
        if (cardFor >= 0) {
            const ImVec2 ws = ImGui::GetIO().DisplaySize;
            ImGui::SetNextWindowPos(ImVec2(ws.x - 380.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(380.0f, ws.y), ImGuiCond_Always);
            ImGui::Begin("Inspector");
            ui::header("Parametric design", ImGuiTreeNodeFlags_DefaultOpen);
            tool.card(cardFor, show);
            ImGui::End();
        }
        gui.endFrame();
        std::vector<unsigned char> pixels(static_cast<std::size_t>(fw) * fh * 4);
        gpu.readPixels({}, 0, fitzel::rhi::Rect{0, 0, fw, fh}, fitzel::rhi::Format::RGBA8, pixels.data());
        stbi_flip_vertically_on_write(1);
        const bool ok = stbi_write_png(path.c_str(), fw, fh, 4, pixels.data(), fw * 4) != 0;
        std::printf(ok ? "[cadpanelcheck] wrote %s (%dx%d)\n" : "[cadpanelcheck] could not write %s\n", path.c_str(), fw, fh);
        return ok;
    };
    const std::string stem = out.size() > 4 && out.substr(out.size() - 4) == ".png" ? out.substr(0, out.size() - 4) : out;
    // The bracket, the Inspector card for it beside the window.
    cardFor = bracketId;
    panelSize = ImVec2(static_cast<float>(w) - 390.0f, static_cast<float>(h));
    bool wrote = shoot(stem + "-part.png");
    // Docked narrow: the view over the properties.
    cardFor = -1;
    panelSize = ImVec2(560.0f, static_cast<float>(h));
    for (int i = 0; i < 3; ++i) frame();
    CHECK(tool.narrow(), "560 px wide: the view laid over the properties");
    wrote &= shoot(stem + "-narrow.png");
    // The sketch open on the block.
    sel.select(rootId);
    panelSize = ImVec2(static_cast<float>(w), static_cast<float>(h));
    settle();
    tool.openSketch(sketchId);
    wrote &= shoot(out);
    std::printf("[cadpanelcheck] %s\n", g_fail ? "FAILED" : "all passed");
    return wrote && !g_fail ? 0 : 1;
}
