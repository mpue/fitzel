// shadergraphcanvascheck -- the shader editor's node canvas (ShaderGraphCanvas)
// driven by the mouse and the keyboard the way a person drives it, with no GPU:
// a headless ImGui context, the pointer moved and pressed frame by frame, the
// graph looked at after every gesture.
//
//   - a wire dragged from an output onto an input connects them;
//   - a click on an output and then a click on an input connects them too
//     (no steady hand needed);
//   - a wire pulled off an input and dropped on empty canvas opens the add
//     menu, and the node picked there (typed, Enter) arrives wired;
//   - a node clicked and Delete pressed is gone;
//   - a box dragged over empty canvas selects what it touches; Ctrl+D
//     duplicates the selection;
//   - a wire into a texture input from a number is refused, and the graph
//     unchanged.
//
// And the Shader Editor's code mode, the same way: a new shader made from a
// template, the code clicked into and typed in, the completion offering the
// fz_ library and Tab taking its word into the shader's text.
//
//   cd build/linux/bin && ./shadergraphcanvascheck

#include <cmath>
#include <cstdio>
#include <string>

#include <imgui.h>

#include <filesystem>

#include <fitzel/asset/AssetDatabase.hpp>

#include "../src/CustomShader.hpp"
#include "../src/Document.hpp"
#include "../src/ShaderEditor.hpp"
#include "../src/ShaderParamsUi.hpp"
#include "../src/ShaderGraph.hpp"
#include "../src/ShaderGraphCanvas.hpp"

namespace sg = shadergraph;

namespace {

int g_fail = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "[ ok ]" : "[FAIL]", what.c_str());
    if (!ok) ++g_fail;
}

bool linked(const sg::Graph& g, int from, int fromPin, int to, int toPin) {
    for (const sg::Link& l : g.links)
        if (l.fromNode == from && l.fromPin == fromPin && l.toNode == to && l.toPin == toPin) return true;
    return false;
}

int countType(const sg::Graph& g, const char* type) {
    int n = 0;
    for (const sg::Node& x : g.nodes) n += x.type == type;
    return n;
}

} // namespace

int main() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1600.0f, 1000.0f);
    io.DeltaTime   = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.ConfigInputTrickleEventQueue = false;

    sg::Graph g;
    const int fbm = g.add("fbm", {0.0f, 0.0f});
    const int mul = g.add("multiply", {320.0f, 0.0f});
    const int out = g.add("surface_output", {640.0f, 0.0f});
    const int tex = g.add("sample", {320.0f, 260.0f});
    ShaderGraphCanvas canvas;
    const customshader::Kind kind = customshader::Kind::Surface;

    ImVec2 mouse(5.0f, 5.0f);
    bool lmb = false, rmb = false;
    auto frame = [&]() {
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, lmb);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, rmb);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(1500.0f, 950.0f));
        ImGui::Begin("canvas", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
        canvas.draw(g, kind, 0, "");
        ImGui::End();
        ImGui::Render();
    };
    auto settle = [&](int n = 3) { for (int i = 0; i < n; ++i) frame(); };
    // Move there in steps (a drag the canvas can follow).
    auto moveTo = [&](ImVec2 to) {
        const ImVec2 from = mouse;
        for (int i = 1; i <= 8; ++i) {
            mouse = ImVec2(from.x + (to.x - from.x) * i / 8.0f, from.y + (to.y - from.y) * i / 8.0f);
            frame();
        }
    };
    auto drag = [&](ImVec2 a, ImVec2 b) {
        moveTo(a); settle(2);
        lmb = true; frame();
        moveTo(b);
        lmb = false; frame(); settle(2);
    };
    auto click = [&](ImVec2 at) {
        moveTo(at); settle(2);
        lmb = true; frame();
        lmb = false; frame(); settle(2);
    };
    auto key = [&](ImGuiKey k, bool ctrl = false) {
        if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame(); settle(2);
    };

    settle(4);   // the first frames frame the graph

    // 1) Drag a wire from the noise's output onto the multiply's A.
    drag(canvas.pinPos(g, fbm, 0, true), canvas.pinPos(g, mul, 0, false));
    check(linked(g, fbm, 0, mul, 0), "a dragged wire connects Fractal noise -> Multiply.A");

    // 2) Click the multiply's output, then the output node's Colour.
    click(canvas.pinPos(g, mul, 0, true));
    click(canvas.pinPos(g, out, 0, false));
    check(linked(g, mul, 0, out, 0), "two clicks connect Multiply -> Surface output.Colour");

    // 3) A number into a texture input is refused.
    const std::size_t before = g.links.size();
    drag(canvas.pinPos(g, fbm, 0, true), canvas.pinPos(g, tex, 0, false));
    check(g.links.size() == before && !linked(g, fbm, 0, tex, 0), "a number into a texture input is refused");

    // 4) Pull the wire off Multiply.A, drop it on empty canvas: the add menu,
    //    "noise" typed, Enter -- a Noise node, wired from the fractal noise.
    const ImVec2 empty(60.0f, 900.0f);   // the canvas's bottom left: nothing there
    drag(canvas.pinPos(g, mul, 0, false), empty);
    check(!linked(g, fbm, 0, mul, 0), "the wire came off Multiply.A");
    check(ImGui::IsPopupOpen("##sgadd", ImGuiPopupFlags_AnyPopupId), "dropped on empty canvas, the add menu opened");
    io.AddInputCharactersUTF8("noise");
    frame();
    key(ImGuiKey_Enter);
    int noise = 0;
    for (const sg::Node& n : g.nodes) if (n.type == "noise") noise = n.id;
    check(noise != 0, "Enter in the add menu placed a Noise node");
    bool wired = false;
    for (const sg::Link& l : g.links) if (l.fromNode == fbm && l.toNode == noise) wired = true;
    check(wired, "...wired from the fractal noise");

    // 5) Click it, press Delete: gone, with its wire.
    settle(2);
    click(canvas.headerPos(g, noise));
    check(canvas.selection().size() == 1 && canvas.selection()[0] == noise, "a click on its title selects it");
    key(ImGuiKey_Delete);
    check(g.node(noise) == nullptr, "Delete takes it out");
    bool dangling = false;
    for (const sg::Link& l : g.links) if (l.fromNode == noise || l.toNode == noise) dangling = true;
    check(!dangling, "...and its wires");

    // 6) A box over the fractal noise and the multiply selects both; Ctrl+D
    //    duplicates them, with the wire between them.
    drag(canvas.pinPos(g, fbm, 0, true), canvas.pinPos(g, mul, 0, true));   // re-wire first
    const ImVec2 a = canvas.headerPos(g, fbm), b = canvas.headerPos(g, mul);
    drag(ImVec2(a.x - 120.0f, a.y - 60.0f), ImVec2(b.x + 20.0f, b.y + 10.0f));
    check(canvas.selection().size() == 2, "a box selects the two nodes it touches (" +
                                              std::to_string(canvas.selection().size()) + ")");
    const int fbms = countType(g, "fbm"), muls = countType(g, "multiply");
    moveTo(ImVec2(700.0f, 700.0f));
    key(ImGuiKey_D, true);
    check(countType(g, "fbm") == fbms + 1 && countType(g, "multiply") == muls + 1,
          "Ctrl+D duplicates the selection");

    // 7) And the graph still compiles to a shader (the texture sampler, which
    //    never got a texture, out of it first).
    g.remove(tex);
    const sg::CompileResult r = sg::compile(g, kind);
    check(r.ok, "the edited graph compiles" + (r.ok ? std::string() : ": " + r.error));

    // --- The code editor ------------------------------------------------------------------
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() / "fitzel_shadereditorcheck";
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        fitzel::AssetDatabase db;
        db.mountProject(dir);
        db.refresh();
        customshader::Library lib;
        ShaderEditor editor({lib, db, [&] { return dir.generic_string(); }, nullptr, nullptr});
        const fitzel::AssetId id = editor.create(customshader::Kind::Surface, "Typed", 0, false);
        check(id.valid() && fs::exists(dir / "shaders" / "Typed.fshader"), "a new shader file from the template");
        editor.open(id);
        bool show = true;
        auto edFrame = [&]() {
            io.AddMousePosEvent(mouse.x, mouse.y);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, lmb);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(1500.0f, 950.0f));
            editor.draw(show);
            ImGui::Render();
        };
        for (int i = 0; i < 4; ++i) edFrame();
        check(editor.asset().code.find("void surface") != std::string::npos, "the editor holds the template's code");
        // Into the code, at its end.
        mouse = ImVec2(400.0f, 400.0f);
        edFrame(); lmb = true; edFrame(); lmb = false; edFrame();
        io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_End, true); edFrame();
        io.AddKeyEvent(ImGuiKey_End, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); edFrame();
        io.AddKeyEvent(ImGuiKey_Enter, true); edFrame(); io.AddKeyEvent(ImGuiKey_Enter, false); edFrame();
        for (const char* c : {"f", "l", "o", "a", "t", " ", "q", " ", "=", " ", "f", "z", "_", "n", "o"}) {
            io.AddInputCharactersUTF8(c);
            edFrame();
        }
        check(editor.completionOpen(), "typing fz_no opens the completion");
        io.AddKeyEvent(ImGuiKey_Tab, true); edFrame(); io.AddKeyEvent(ImGuiKey_Tab, false); edFrame();
        const std::string code = editor.asset().code;
        check(code.find("float q = fz_noise") != std::string::npos,
              "Tab takes fz_noise into the shader's text");

        // A shader picked at an object arrives through a material: made once,
        // found again after that.
        Document doc;
        doc.addMaterial("Default", glm::vec3(0.7f), 0.0f, 0.5f);
        const customshader::Library::Entry* entry = lib.find(id);
        check(entry != nullptr, "the new shader is in the library");
        if (entry) {
            const int a = shaderui::materialFor(doc, *entry);
            const int b = shaderui::materialFor(doc, *entry);
            check(a == 1 && b == 1 && doc.materials().size() == 2 &&
                      doc.materials()[1].shaderId == id && doc.materials()[1].name == "Typed",
                  "materialFor makes the shader's material once and finds it again");
        }
        fs::remove_all(dir, ec);
    }

    ImGui::DestroyContext();
    std::printf(g_fail ? "FAILED: %d check(s)\n" : "all checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
