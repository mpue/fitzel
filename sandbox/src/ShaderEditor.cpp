#include "ShaderEditor.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include <imgui.h>

#include <fitzel/asset/AssetDatabase.hpp>
#include <fitzel/graphics/Material.hpp>
#include <fitzel/graphics/Shader.hpp>
#include <fitzel/ui/ImGuiTexture.hpp>

#include "ShaderParamsUi.hpp"
#include "UiStyle.hpp"

namespace cs = customshader;
namespace sg = shadergraph;

namespace {

std::string safeFileName(const std::string& name) {
    std::string s;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') s += c;
        else if (c == ' ') s += '_';
    }
    return s.empty() ? "Shader" : s;
}

bool identChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

} // namespace

ShaderEditor::ShaderEditor(Host h) : m_host(std::move(h)) {
    for (CodeEditor* e : {&m_code, &m_generated}) {
        e->SetLanguageDefinition(glsl::language());
        e->SetPalette(CodeEditor::GetDarkPalette());
        e->SetTabSize(4);
        e->SetInsertSpaces(true);
        e->SetShowWhitespaces(false);
    }
    m_generated.SetReadOnly(true);
}

// --- Files ---------------------------------------------------------------------------

std::string ShaderEditor::uniqueFile(const std::string& name) const {
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(m_host.projectFolder()) / "shaders";
    const std::string base = safeFileName(name);
    fs::path p = dir / (base + ".fshader");
    std::error_code ec;
    for (int i = 2; fs::exists(p, ec); ++i) p = dir / (base + "_" + std::to_string(i) + ".fshader");
    return p.generic_string();
}

fitzel::AssetId ShaderEditor::create(cs::Kind kind, const std::string& name, int templateIndex, bool graph,
                                     const sg::Example* example) {
    if (!m_host.projectFolder || m_host.projectFolder().empty()) return {};
    cs::Asset a;
    a.id   = fitzel::AssetId::generate();
    a.name = name.empty() ? (kind == cs::Kind::Surface ? "Material shader" : "Effect") : name;
    a.kind = kind;
    a.path = uniqueFile(a.name);
    if (graph) {
        const sg::Graph g = example ? example->build() : sg::starter(kind);
        if (example && kind == cs::Kind::Post) a.stage = example->stage;
        a.mode  = cs::Mode::Graph;
        a.graph = sg::toJson(g);
        a.code  = sg::compile(g, kind, a.stage).code;
    } else {
        const auto& t = cs::templates(kind);
        const int i = std::clamp(templateIndex, 0, static_cast<int>(t.size()) - 1);
        a.code = t[static_cast<std::size_t>(i)].code;
        // A look runs after the tonemap; the templates say which they are.
        if (kind == cs::Kind::Post &&
            std::string(t[static_cast<std::size_t>(i)].help).find("after the tonemap") != std::string::npos)
            a.stage = cs::PostStage::Display;
    }
    std::string err;
    if (!cs::save(a, &err)) {
        std::fprintf(stderr, "[Fitzel] new shader: %s\n", err.c_str());
        return {};
    }
    // Registered under the id its .meta carries (the one minted above).
    const fitzel::AssetId id = m_host.assetDb.idForPath(a.path);
    if (id.valid()) a.id = id;
    m_host.lib.set(a);
    return a.id;
}

void ShaderEditor::open(fitzel::AssetId id) {
    if (!id.valid() || id == m_asset.id) return;
    if (m_dirty) {
        m_pendingOpen = id;
        m_askSave = true;
        return;
    }
    if (const cs::Library::Entry* e = m_host.lib.find(id)) load(e->asset);
}

void ShaderEditor::load(const cs::Asset& a) {
    m_asset = a;
    m_dirty = false;
    m_needsCompile = false;
    m_values = {};
    m_undo.clear();
    m_redo.clear();
    m_comp = {};
    m_showGenerated = false;
    m_startTime = ImGui::GetTime();
    m_code.SetText(a.code);
    if (a.mode == cs::Mode::Graph) {
        m_graph = sg::Graph{};
        if (!a.graph.is_object() || !sg::fromJson(a.graph, m_graph)) m_graph = sg::starter(a.kind);
        m_snapshot = sg::toJson(m_graph);
        m_canvas.clearSelection();
        m_canvas.frameAll();
        m_generated.SetText(a.code);
    }
    if (const cs::Library::Entry* e = m_host.lib.find(a.id)) (void)e;
    updateSquiggles();
}

void ShaderEditor::save() {
    if (!m_asset.id.valid()) return;
    if (m_needsCompile) compileNow();
    std::string err;
    if (cs::save(m_asset, &err)) m_dirty = false;
    else std::fprintf(stderr, "[Fitzel] shader save: %s\n", err.c_str());
}

// --- Compiling ----------------------------------------------------------------------

void ShaderEditor::edited() {
    m_dirty = true;
    m_needsCompile = true;
    m_lastEdit = ImGui::GetTime();
}

void ShaderEditor::compileNow() {
    m_needsCompile = false;
    if (m_asset.mode == cs::Mode::Graph) {
        m_asset.graph = sg::toJson(m_graph);
        const sg::CompileResult r = sg::compile(m_graph, m_asset.kind, m_asset.stage);
        m_graphErrorNode = r.ok ? 0 : r.errorNode;
        m_graphError = r.ok ? std::string() : r.error;
        if (!r.ok) return;   // the library keeps the last good program
        m_asset.code = r.code;
        m_generated.SetText(r.code);
    }
    m_host.lib.set(m_asset);
    updateSquiggles();
}

void ShaderEditor::updateSquiggles() {
    const cs::Library::Entry* e = m_host.lib.find(m_asset.id);
    std::vector<CodeEditor::Squiggle> sq;
    if (e) {
        CodeEditor& ed = m_asset.mode == cs::Mode::Code ? m_code : m_generated;
        for (const cs::Diagnostic& d : e->diags) {
            if (d.line <= 0 || d.line > ed.GetTotalLines()) continue;
            const std::string line = ed.GetLineText(d.line - 1);
            const int first = static_cast<int>(line.find_first_not_of(" \t"));
            sq.push_back({{d.line - 1, std::max(first, 0)},
                          {d.line - 1, static_cast<int>(line.size())}, d.error ? 3 : 2});
        }
        ed.SetSquiggles(sq);
    }
}

// --- Undo (the graph; the code editor keeps its own) --------------------------------

void ShaderEditor::pushUndo() {
    const nlohmann::json now = sg::toJson(m_graph);
    if (now == m_snapshot) return;
    m_undo.push_back(m_snapshot);
    if (m_undo.size() > 200) m_undo.erase(m_undo.begin());
    m_redo.clear();
    m_snapshot = now;
}
void ShaderEditor::undo() {
    if (m_asset.mode == cs::Mode::Code) { m_code.Undo(); return; }
    if (m_undo.empty()) return;
    m_redo.push_back(sg::toJson(m_graph));
    sg::fromJson(m_undo.back(), m_graph);
    m_snapshot = m_undo.back();
    m_undo.pop_back();
    edited();
}
void ShaderEditor::redo() {
    if (m_asset.mode == cs::Mode::Code) { m_code.Redo(); return; }
    if (m_redo.empty()) return;
    m_undo.push_back(sg::toJson(m_graph));
    sg::fromJson(m_redo.back(), m_graph);
    m_snapshot = m_redo.back();
    m_redo.pop_back();
    edited();
}

void ShaderEditor::jumpTo(int line) {
    if (line <= 0) return;
    if (m_asset.mode == cs::Mode::Graph) m_showGenerated = true;
    CodeEditor& ed = m_asset.mode == cs::Mode::Code ? m_code : m_generated;
    ed.JumpTo(CodeEditor::Coordinates(line - 1, 0));
    ed.SetCursorPosition(CodeEditor::Coordinates(line - 1, 0));
}

// --- The window ---------------------------------------------------------------------

void ShaderEditor::drawMenu() {
    if (!ImGui::BeginMenuBar()) return;
    const bool haveProject = m_host.projectFolder && !m_host.projectFolder().empty();
    if (ImGui::BeginMenu("File")) {
        for (cs::Kind kind : {cs::Kind::Surface, cs::Kind::Post}) {
            const char* label = kind == cs::Kind::Surface ? "New material shader" : "New post shader";
            if (ImGui::BeginMenu(label, haveProject)) {
                if (ImGui::MenuItem("Node graph")) {
                    const fitzel::AssetId id = create(kind, "", 0, true);
                    if (id.valid()) open(id);
                }
                ImGui::Separator();
                ImGui::TextDisabled("Node graph, from an example");
                for (const sg::Example& ex : sg::examples()) {
                    if (ex.kind != kind) continue;
                    if (ImGui::MenuItem(ex.name)) {
                        const fitzel::AssetId id = create(kind, ex.name, 0, true, &ex);
                        if (id.valid()) open(id);
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", ex.help);
                }
                ImGui::Separator();
                ImGui::TextDisabled("Code, from a template");
                const auto& t = cs::templates(kind);
                for (std::size_t i = 0; i < t.size(); ++i) {
                    if (ImGui::MenuItem(t[i].name)) {
                        const fitzel::AssetId id = create(kind, t[i].name, static_cast<int>(i), false);
                        if (id.valid()) open(id);
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", t[i].help);
                }
                ImGui::EndMenu();
            }
        }
        if (!haveProject && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Open or save a project first: shaders live in its shaders/ folder.");
        if (ImGui::BeginMenu("Open")) {
            for (cs::Kind kind : {cs::Kind::Surface, cs::Kind::Post}) {
                ImGui::TextDisabled(kind == cs::Kind::Surface ? "Material shaders" : "Post shaders");
                const auto list = m_host.lib.list(kind);
                if (list.empty()) ImGui::TextDisabled("   (none yet)");
                for (const cs::Library::Entry* e : list) {
                    ImGui::PushID(e->asset.id.toString().c_str());
                    if (ImGui::MenuItem(e->asset.name.c_str(), nullptr, e->asset.id == m_asset.id))
                        open(e->asset.id);
                    ImGui::PopID();
                }
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save", "Ctrl+S", false, m_asset.id.valid())) save();
        if (ImGui::MenuItem("Revert to saved", nullptr, false, m_asset.id.valid() && m_dirty)) {
            m_host.lib.reload(m_host.assetDb, m_asset.id);
            if (const cs::Library::Entry* e = m_host.lib.find(m_asset.id)) load(e->asset);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit", m_asset.id.valid())) {
        if (ImGui::MenuItem("Undo", "Ctrl+Z")) undo();
        if (ImGui::MenuItem("Redo", "Ctrl+Y")) redo();
        if (m_asset.mode == cs::Mode::Graph) {
            ImGui::Separator();
            if (ImGui::MenuItem("Add node", "Tab")) m_canvas.openAddMenu();
            if (ImGui::MenuItem("Arrange")) {
                m_canvas.arrange(m_graph, m_asset.kind);
                pushUndo();
            }
            if (ImGui::MenuItem("Frame all", "Home")) m_canvas.frameAll();
            ImGui::Separator();
            if (ImGui::MenuItem("Turn into code")) {
                // The graph's GLSL becomes the shader; the graph is let go.
                compileNow();
                m_asset.mode  = cs::Mode::Code;
                m_asset.graph = nlohmann::json();
                m_code.SetText(m_asset.code);
                m_showGenerated = false;
                edited();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Keep the code the graph makes and edit that from now on.\n"
                                  "(A code shader cannot be turned back into a graph.)");
        } else {
            ImGui::Separator();
            if (ImGui::MenuItem("Start over as a node graph")) {
                m_asset.mode = cs::Mode::Graph;
                m_graph = sg::starter(m_asset.kind);
                m_snapshot = sg::toJson(m_graph);
                m_canvas.frameAll();
                edited();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Replace the code with a fresh graph (Undo in the file\n"
                                  "menu's Revert, if it was not wanted).");
        }
        ImGui::EndMenu();
    }
    ImGui::EndMenuBar();
}

void ShaderEditor::drawToolbar() {
    char name[128];
    std::snprintf(name, sizeof(name), "%s", m_asset.name.c_str());
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::InputText("##shadername", name, sizeof(name))) {
        m_asset.name = name;
        m_dirty = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The shader's name, as materials list it.\nFile: %s",
                                                   m_asset.path.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s, %s", cs::kindName(m_asset.kind), m_asset.mode == cs::Mode::Code ? "code" : "node graph");
    if (m_asset.kind == cs::Kind::Post) {
        ImGui::SameLine();
        const char* stages[] = {"Before tonemap (HDR)", "After tonemap (display)"};
        ImGui::SetNextItemWidth(ImGui::CalcTextSize(stages[1]).x + ImGui::GetFrameHeight() +
                                ImGui::GetStyle().FramePadding.x * 2.0f);
        int stage = m_asset.stage == cs::PostStage::Hdr ? 0 : 1;
        if (ImGui::Combo("##stage", &stage, stages, 2)) {
            m_asset.stage = stage == 0 ? cs::PostStage::Hdr : cs::PostStage::Display;
            edited();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Before the tonemap the picture is light (HDR, linear):\n"
                              "for fog, haze, anything physical. After it, it is the\n"
                              "finished picture (0..1): for a look, a grade, a frame.");
    }
    if (m_asset.mode == cs::Mode::Graph) {
        ImGui::SameLine();
        if (ImGui::Button("Add node")) m_canvas.openAddMenu();
        ImGui::SameLine();
        if (ImGui::Button("Arrange")) {
            m_canvas.arrange(m_graph, m_asset.kind);
            pushUndo();
        }
        ImGui::SameLine();
        ImGui::Checkbox("Show code", &m_showGenerated);
    }
    if (m_asset.kind == cs::Kind::Surface && m_host.useOnSelection) {
        ImGui::SameLine();
        if (ImGui::Button("Use on selection")) {
            const int n = useOnSelection();
            m_note = n > 0 ? "on " + std::to_string(n) + (n == 1 ? " object" : " objects")
                           : "select an object (one with a material) first";
            m_noteUntil = ImGui::GetTime() + 3.0;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Give the selected objects this shader: through the material\n"
                              "named after it (made if there is none yet). The same is in\n"
                              "every object's Material list in the Inspector, under Shaders.");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_dirty);
    if (ImGui::Button(m_dirty ? "Save*" : "Save")) save();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (!m_note.empty() && ImGui::GetTime() < m_noteUntil) {
        ImGui::TextColored(ImVec4(0.55f, 0.8f, 1.0f, 1.0f), "%s", m_note.c_str());
        ImGui::SameLine();
    }
    // Where the shader stands.
    const cs::Library::Entry* e = m_host.lib.find(m_asset.id);
    if (!m_graphError.empty() && m_asset.mode == cs::Mode::Graph) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", m_graphError.c_str());
    } else if (m_needsCompile) {
        ImGui::TextDisabled("compiling...");
    } else {
        shaderui::status(e);
    }
}

void ShaderEditor::drawCode() {
    ImFont* mono = m_host.monoFont ? m_host.monoFont() : nullptr;
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    // Completion keys, taken before the editor sees them.
    bool accept = false, suppress = false;
    if (m_comp.open && focused && !m_comp.items.empty()) {
        const int n = static_cast<int>(m_comp.items.size());
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) { m_comp.sel = (m_comp.sel + 1) % n; suppress = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) { m_comp.sel = (m_comp.sel - 1 + n) % n; suppress = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_Tab) || ImGui::IsKeyPressed(ImGuiKey_Enter)) { accept = true; suppress = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_comp.open = false; suppress = true;
            m_comp.dismissed = true; m_comp.dismissedPrefix = m_comp.prefix;
        }
    }
    const bool manual = focused && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Space);
    if (mono) ImGui::PushFont(mono, 0.0f);
    if (suppress) m_code.SetHandleKeyboardInputs(false);
    m_code.Render("##glsl", ImVec2(0, 0), false);
    if (suppress) m_code.SetHandleKeyboardInputs(true);
    if (mono) ImGui::PopFont();
    if (m_jumpLine > 0) { jumpTo(m_jumpLine); m_jumpLine = 0; }

    if (m_code.IsTextChanged()) {
        m_asset.code = m_code.GetText();
        edited();
    }
    if (accept && m_comp.sel >= 0 && m_comp.sel < static_cast<int>(m_comp.items.size())) {
        const std::string& full = m_words[static_cast<std::size_t>(m_comp.items[static_cast<std::size_t>(m_comp.sel)])].name;
        if (full.size() > m_comp.prefix.size()) m_code.InsertText(full.substr(m_comp.prefix.size()));
        m_comp.open = false;
        m_asset.code = m_code.GetText();
        edited();
    }
    // The word being typed, and what could finish it.
    if (!focused) {
        m_comp.open = false;
    } else if (!suppress) {
        const CodeEditor::Coordinates c = m_code.GetCursorPosition();
        const std::string line = m_code.GetLineText(c.mLine);
        const CodeEditor::TextPos tp = m_code.ToTextPos(c);
        std::size_t end = std::min<std::size_t>(static_cast<std::size_t>(std::max(tp.ch, 0)), line.size());
        std::size_t start = end;
        while (start > 0 && identChar(line[start - 1])) --start;
        const std::string prefix = line.substr(start, end - start);
        const bool afterDot = start > 0 && line[start - 1] == '.';
        const bool typed = !m_code.GetTypedChars().empty() || m_code.WasDeleting();
        if (m_comp.dismissed && prefix != m_comp.dismissedPrefix) m_comp.dismissed = false;
        if ((typed || manual || m_comp.open) && !m_comp.dismissed &&
            (prefix.size() >= 2 || manual || (afterDot && typed))) {
            m_words = glsl::words(m_asset.kind, afterDot, cs::parseParams(m_asset.code));
            m_comp.items.clear();
            for (std::size_t i = 0; i < m_words.size(); ++i) {
                const std::string& w = m_words[i].name;
                if (w.size() > prefix.size() && w.compare(0, prefix.size(), prefix) == 0)
                    m_comp.items.push_back(static_cast<int>(i));
            }
            std::stable_sort(m_comp.items.begin(), m_comp.items.end(), [&](int a, int b) {
                return m_words[static_cast<std::size_t>(a)].name.size() < m_words[static_cast<std::size_t>(b)].name.size();
            });
            if (m_comp.items.size() > 40) m_comp.items.resize(40);
            if (m_comp.prefix != prefix) m_comp.sel = 0;
            m_comp.prefix = prefix;
            m_comp.open = !m_comp.items.empty();
        } else if (prefix.empty() && !afterDot) {
            m_comp.open = false;
        }
    }
    drawCompletion();
}

void ShaderEditor::drawCompletion() {
    if (!m_comp.open || m_comp.items.empty()) return;
    const float lineH = m_code.GetLineHeight();
    ImVec2 at = m_code.CoordinatesToScreen(m_code.GetCursorPosition());
    at.y += lineH;
    ImGui::SetNextWindowPos(at);
    ImGui::SetNextWindowSizeConstraints(ImVec2(300.0f, 0.0f), ImVec2(640.0f, lineH * 10.0f + 40.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 6.0f));
    if (ImGui::Begin("##glslcomplete", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavInputs |
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImFont* mono = m_host.monoFont ? m_host.monoFont() : nullptr;
        for (int i = 0; i < static_cast<int>(m_comp.items.size()); ++i) {
            const glsl::Word& w = m_words[static_cast<std::size_t>(m_comp.items[static_cast<std::size_t>(i)])];
            const bool sel = i == m_comp.sel;
            if (mono) ImGui::PushFont(mono, 0.0f);
            if (ImGui::Selectable(w.name.c_str(), sel)) {
                if (w.name.size() > m_comp.prefix.size()) m_code.InsertText(w.name.substr(m_comp.prefix.size()));
                m_comp.open = false;
                m_asset.code = m_code.GetText();
                edited();
            }
            if (mono) ImGui::PopFont();
            ImGui::SameLine();
            ImGui::TextDisabled("%s", w.signature.c_str());
            if (sel) ImGui::SetScrollHereY();
        }
        // The highlighted word's help underneath.
        if (m_comp.sel >= 0 && m_comp.sel < static_cast<int>(m_comp.items.size())) {
            const glsl::Word& w = m_words[static_cast<std::size_t>(m_comp.items[static_cast<std::size_t>(m_comp.sel)])];
            if (!w.help.empty()) {
                ImGui::Separator();
                ImGui::TextWrapped("%s", w.help.c_str());
            }
        }
        ImGui::TextDisabled("Tab / Enter takes it, Esc closes, Ctrl+Space asks.");
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void ShaderEditor::drawGraph() {
    if (m_showGenerated) {
        ImFont* mono = m_host.monoFont ? m_host.monoFont() : nullptr;
        if (mono) ImGui::PushFont(mono, 0.0f);
        m_generated.Render("##generated", ImVec2(0, 0), false);
        if (mono) ImGui::PopFont();
        if (m_jumpLine > 0) { jumpTo(m_jumpLine); m_jumpLine = 0; }
        return;
    }
    const ShaderGraphCanvas::Result r = m_canvas.draw(m_graph, m_asset.kind, m_graphErrorNode, m_graphError);
    if (r.changed) edited();
    if (r.committed) pushUndo();
}

void ShaderEditor::drawPreview() {
    const float w = ImGui::GetContentRegionAvail().x;
    const int size = std::max(64, static_cast<int>(w));
    const int ph = m_asset.kind == cs::Kind::Surface ? size : static_cast<int>(size * 0.62f);
    const cs::Library::Entry* e = m_host.lib.find(m_asset.id);
    const float t = m_animate ? static_cast<float>(ImGui::GetTime() - m_startTime) : 0.0f;
    m_keep.clear();
    if (e && e->ok()) {
        if (e->asset.kind == cs::Kind::Surface) {
            fitzel::Material m(*e->program);
            m.set("uColorMode", 0).set("uAlbedo", glm::vec3(0.75f)).set("uRoughness", 0.5f)
             .set("uReflectivity", 0.0f).set("uHasNormalMap", 0).set("uHasOrmMap", 0)
             .set("uWaterLevel", -1.0e4f).set("uWetness", 0.0f).set("uMeshPaint", 0)
             .set("uAlphaCutout", 1).set("uAlphaCutoff", 0.5f).set("uWindowGrid", 0)
             .set("uHasEmissionMap", 0).set("uGlass", 0).set("uDoubleSided", 0);
            cs::Library::applyToMaterial(*e, m_values, m, m_host.loadTexture, m_keep);
            m_preview.renderSurface(m, m_shape, size, ph, m_yaw, m_pitch, t);
        } else {
            m_preview.renderPost(*e->program, [&](const fitzel::Shader& s) {
                cs::Library::applyToProgram(*e, m_values, s, cs::kPostFirstTextureUnit, m_host.loadTexture, m_keep);
            }, e->asset.stage == cs::PostStage::Display, size, ph, m_yaw, t);
        }
        ImGui::Image(fitzel::imTexture(m_preview.texture()), ImVec2(static_cast<float>(size), static_cast<float>(ph)),
                     ImVec2(0, 1), ImVec2(1, 0));
        // Turn it with a drag over the picture.
        if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f)) {
            m_yaw   -= ImGui::GetIO().MouseDelta.x * 0.5f;
            m_pitch = std::clamp(m_pitch + ImGui::GetIO().MouseDelta.y * 0.4f, -80.0f, 80.0f);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drag to turn it, or use the arrows below.");
    } else {
        ImGui::Dummy(ImVec2(static_cast<float>(size), static_cast<float>(ph) * 0.4f));
        ui::hint(e ? "Nothing to show until the shader compiles." : "No shader open.");
    }
    // The shape and the turn, by click.
    if (m_asset.kind == cs::Kind::Surface) {
        const char* shapes[] = {"Sphere", "Cube", "Plane", "Cylinder"};
        for (int i = 0; i < 4; ++i) {
            if (i) ImGui::SameLine();
            const bool on = static_cast<int>(m_shape) == i;
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(shapes[i])) m_shape = static_cast<ShaderPreview::Shape>(i);
            if (on) ImGui::PopStyleColor();
        }
    }
    if (ImGui::ArrowButton("##turnl", ImGuiDir_Left)) m_yaw -= 30.0f;
    ImGui::SameLine();
    if (ImGui::ArrowButton("##turnr", ImGuiDir_Right)) m_yaw += 30.0f;
    if (m_asset.kind == cs::Kind::Surface) {
        ImGui::SameLine();
        if (ImGui::ArrowButton("##turnu", ImGuiDir_Up)) m_pitch = std::min(m_pitch + 15.0f, 80.0f);
        ImGui::SameLine();
        if (ImGui::ArrowButton("##turnd", ImGuiDir_Down)) m_pitch = std::max(m_pitch - 15.0f, -80.0f);
    }
    ImGui::SameLine();
    ImGui::Checkbox("Animate", &m_animate);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Run the shader's clock (fz_Time) in the preview.");
}

void ShaderEditor::drawProblems() {
    const cs::Library::Entry* e = m_host.lib.find(m_asset.id);
    const bool graphErr = m_asset.mode == cs::Mode::Graph && !m_graphError.empty();
    if (!e && !graphErr) return;
    int count = graphErr ? 1 : 0;
    if (e) count += static_cast<int>(e->diags.size());
    char head[64];
    std::snprintf(head, sizeof(head), count ? "Problems (%d)###problems" : "Problems###problems", count);
    if (!ui::header(head, ImGuiTreeNodeFlags_DefaultOpen)) return;
    if (count == 0) { ui::hint("None: it compiles."); return; }
    if (graphErr) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", m_graphError.c_str());
    if (!e) return;
    for (std::size_t i = 0; i < e->diags.size(); ++i) {
        const cs::Diagnostic& d = e->diags[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::PushStyleColor(ImGuiCol_Text, d.error ? ImVec4(1.0f, 0.55f, 0.5f, 1.0f) : ImVec4(1.0f, 0.8f, 0.4f, 1.0f));
        char label[48];
        std::snprintf(label, sizeof(label), d.line > 0 ? "line %d" : "--", d.line);
        if (ImGui::Selectable(label, false, 0, ImVec2(60.0f, 0.0f)) && d.line > 0) m_jumpLine = d.line;
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", d.text.c_str());
        ImGui::PopID();
    }
}

void ShaderEditor::drawReference() {
    if (!ui::header("Reference")) return;
    ui::hint(m_asset.kind == cs::Kind::Surface
                 ? "Click a name to put it in at the cursor. The surface()\nfunction's s holds the fields below."
                 : "Click a name to put it in at the cursor.");
    const std::vector<glsl::Word> all = glsl::words(m_asset.kind, false, {});
    auto list = [&](const char* title, const std::vector<glsl::Word>& ws, bool fieldsOf) {
        ImGui::TextDisabled("%s", title);
        for (const glsl::Word& w : ws) {
            if (fieldsOf ? w.kind != glsl::Word::Kind::Field
                         : (w.name.rfind("fz_", 0) != 0 && w.name != "surface" && w.name != "effect"))
                continue;
            ImGui::PushID(w.name.c_str());
            if (ImGui::Selectable(w.signature.c_str()) && m_asset.mode == cs::Mode::Code) {
                m_code.InsertText(fieldsOf ? "s." + w.name : w.name);
                m_asset.code = m_code.GetText();
                edited();
            }
            if (ImGui::IsItemHovered() && !w.help.empty()) ImGui::SetTooltip("%s", w.help.c_str());
            ImGui::PopID();
        }
    };
    if (m_asset.kind == cs::Kind::Surface) list("Surface s", glsl::words(m_asset.kind, true, {}), true);
    list("Functions", all, false);
}

void ShaderEditor::drawSide() {
    drawPreview();
    if (const cs::Library::Entry* e = m_host.lib.find(m_asset.id)) {
        if (ui::header("Preview values", ImGuiTreeNodeFlags_DefaultOpen)) {
            ui::hint("What the preview sets the parameters to. Each material\nsets its own in the Materials panel.");
            shaderui::params(e->params, m_values, m_host.assetDb, "previewvalues");
        }
    }
    if (m_asset.mode == cs::Mode::Graph && ui::header("Node", ImGuiTreeNodeFlags_DefaultOpen)) {
        const ShaderGraphCanvas::Result r = m_canvas.inspector(m_graph, m_asset.kind);
        if (r.changed) edited();
        if (r.committed) pushUndo();
    }
    drawProblems();
    drawReference();
}

void ShaderEditor::draw(bool& show) {
    // "Save changes?" before another shader replaces this one.
    if (m_askSave) { ImGui::OpenPopup("Unsaved shader"); m_askSave = false; }
    if (ImGui::BeginPopupModal("Unsaved shader", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("'%s' has changes that are not saved.", m_asset.name.c_str());
        auto proceed = [&] {
            const fitzel::AssetId id = m_pendingOpen;
            m_pendingOpen = {};
            if (const cs::Library::Entry* e = m_host.lib.find(id)) load(e->asset);
            ImGui::CloseCurrentPopup();
        };
        if (ImGui::Button("Save")) { save(); proceed(); }
        ImGui::SameLine();
        if (ImGui::Button("Discard")) {
            m_host.lib.reload(m_host.assetDb, m_asset.id);   // the file's version back in the scene
            m_dirty = false;
            proceed();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) { m_pendingOpen = {}; ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    if (!show) { m_focused = false; return; }
    ImGui::SetNextWindowSize(ImVec2(1280.0f, 760.0f), ImGuiCond_FirstUseEver);
    std::string title = "Shader Editor";
    if (m_asset.id.valid()) title += " - " + m_asset.name + (m_dirty ? " *" : "");
    title += "###ShaderEditor";
    if (!ImGui::Begin(title.c_str(), &show, ImGuiWindowFlags_MenuBar)) {
        m_focused = false;
        ImGui::End();
        return;
    }
    m_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    drawMenu();
    if (!m_asset.id.valid()) {
        ui::title("No shader open");
        ImGui::TextWrapped("A shader of your own for a material -- what the surface is, pixel by pixel -- "
                           "or for the picture as a whole (a post effect). Write it as code, or wire it up "
                           "as nodes. Start one from the File menu, from a material's Shader section in the "
                           "Materials panel, or from Custom effects in the Post panel.");
        ImGui::Spacing();
        const bool haveProject = m_host.projectFolder && !m_host.projectFolder().empty();
        ImGui::BeginDisabled(!haveProject);
        if (ImGui::Button("New material shader (graph)")) { const auto id = create(cs::Kind::Surface, "", 0, true); if (id.valid()) open(id); }
        ImGui::SameLine();
        if (ImGui::Button("New material shader (code)")) { const auto id = create(cs::Kind::Surface, "", 0, false); if (id.valid()) open(id); }
        if (ImGui::Button("New post effect (graph)")) { const auto id = create(cs::Kind::Post, "", 0, true); if (id.valid()) open(id); }
        ImGui::SameLine();
        if (ImGui::Button("New post effect (code)")) { const auto id = create(cs::Kind::Post, "", 0, false); if (id.valid()) open(id); }
        ImGui::EndDisabled();
        if (!haveProject) ui::hint("Open or save a project first: shaders live in its shaders/ folder.");
        ImGui::End();
        return;
    }
    // Keys of the whole window.
    if (m_focused) {
        ImGuiIO& io = ImGui::GetIO();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S)) save();
        if (m_asset.mode == cs::Mode::Graph && !io.WantTextInput) {
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z)) { if (io.KeyShift) redo(); else undo(); }
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y)) redo();
        }
    }
    drawToolbar();
    if (ImGui::BeginTable("##shaderedsplit", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("main", ImGuiTableColumnFlags_WidthStretch, 0.68f);
        ImGui::TableSetupColumn("side", ImGuiTableColumnFlags_WidthStretch, 0.32f);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::BeginChild("##shadermain", ImVec2(0, ImGui::GetContentRegionAvail().y));
        if (m_asset.mode == cs::Mode::Code) drawCode();
        else drawGraph();
        ImGui::EndChild();
        ImGui::TableSetColumnIndex(1);
        ImGui::BeginChild("##shaderside", ImVec2(0, ImGui::GetContentRegionAvail().y));
        drawSide();
        ImGui::EndChild();
        ImGui::EndTable();
    }
    ImGui::End();

    // Compile once the typing (or the wiring) has paused.
    if (m_needsCompile && ImGui::GetTime() - m_lastEdit > (m_asset.mode == cs::Mode::Code ? 0.45 : 0.1))
        compileNow();
}
