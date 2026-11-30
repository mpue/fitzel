#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "CodeEditor.hpp"
#include "CustomShader.hpp"
#include "GlslLanguage.hpp"
#include "ShaderGraph.hpp"
#include "ShaderGraphCanvas.hpp"
#include "ShaderPreview.hpp"

namespace fitzel { class AssetDatabase; }
struct ImFont;

// The "Shader Editor" window: one custom shader (CustomShader.hpp) at a time,
// written as GLSL or drawn as a node graph, with its picture beside it.
//
// Every change compiles while you work -- a pause in the typing, a wire made --
// and goes straight into the library, so every material wearing the shader (and
// the scene's post stack) shows it at once in the viewport. A change that does
// not compile shows where (squiggles in the code, a red node in the graph, the
// list under the picture, each entry a click away from its line) and leaves the
// last good version drawing. Save writes the file; until then the scene shows
// the edit but the project does not have it.
//
// The preview is the renderer's own (ShaderPreview): a material on a sphere,
// cube, plane or cylinder under a studio sky, a post effect over a small studio
// scene with real depth. It turns with a drag, or the arrows beside it.
class ShaderEditor {
public:
    struct Host {
        customshader::Library&       lib;
        fitzel::AssetDatabase&       assetDb;
        std::function<std::string()> projectFolder;   // "" with no project open
        customshader::TextureLoader  loadTexture;
        std::function<ImFont*()>     monoFont;        // the code font, or null
        // A material shader onto the selected objects (through the material
        // shaderui::materialFor finds or makes); how many it went onto.
        std::function<int(fitzel::AssetId)> useOnSelection = {};
    };
    explicit ShaderEditor(Host h);

    void draw(bool& show);
    // Show this shader (asks first when the open one has unsaved changes).
    void open(fitzel::AssetId id);
    // A new shader file in the project's shaders/ folder, from template
    // `templateIndex` of `kind` (or, `graph`, the starter graph or `example`);
    // registered with the asset database and compiled. Invalid id without a project.
    fitzel::AssetId create(customshader::Kind kind, const std::string& name, int templateIndex,
                           bool graph, const shadergraph::Example* example = nullptr);
    // The open shader, if any, as it stands in the editor (saved or not).
    fitzel::AssetId current() const { return m_asset.id; }
    const customshader::Asset& asset() const { return m_asset; }
    bool completionOpen() const { return m_comp.open && !m_comp.items.empty(); }
    // The keyboard is ours (text typed, the canvas's keys): the editor's
    // global shortcuts must keep out.
    bool ownsKeys() const { return m_focused; }
    // A graph shader's generated code instead of its canvas (the View hook).
    void showCode(bool on) { m_showGenerated = on; }
    // The open material shader onto the selected objects ("Use on selection");
    // how many it went onto.
    int useOnSelection() {
        return (m_host.useOnSelection && m_asset.id.valid()) ? m_host.useOnSelection(m_asset.id) : 0;
    }

private:
    void load(const customshader::Asset& a);
    void edited();            // something changed: compile soon, mark dirty
    void compileNow();
    void save();
    void drawMenu();
    void drawToolbar();
    void drawCode();
    void drawGraph();
    void drawSide();
    void drawPreview();
    void drawProblems();
    void drawReference();
    void drawCompletion();
    void updateSquiggles();
    void pushUndo();
    void undo();
    void redo();
    void jumpTo(int line);
    std::string uniqueFile(const std::string& name) const;

    Host m_host;
    customshader::Asset m_asset;      // what is being edited (m_asset.id invalid: nothing)
    bool   m_dirty = false;
    bool   m_needsCompile = false;
    double m_lastEdit = 0.0;
    bool   m_focused = false;
    bool   m_showGenerated = false;   // graph mode: the code it makes, instead of the canvas
    fitzel::AssetId m_pendingOpen;    // waiting for "save changes?"
    bool   m_askSave = false;

    CodeEditor m_code;
    CodeEditor m_generated;           // read-only: the graph's GLSL
    shadergraph::Graph m_graph;
    ShaderGraphCanvas  m_canvas;
    int         m_graphErrorNode = 0;
    std::string m_graphError;
    std::vector<nlohmann::json> m_undo, m_redo;
    nlohmann::json m_snapshot;

    // Completion.
    struct Completion {
        bool open = false;
        int  sel = 0;
        std::string prefix;
        std::vector<int> items;        // into m_words
        bool dismissed = false;
        std::string dismissedPrefix;
    } m_comp;
    std::vector<glsl::Word> m_words;

    // Preview.
    ShaderPreview m_preview;
    ShaderPreview::Shape m_shape = ShaderPreview::Shape::Sphere;
    float  m_yaw = 30.0f, m_pitch = 18.0f;
    bool   m_animate = true;
    double m_startTime = 0.0;
    customshader::Values m_values;    // the preview's parameter values
    std::vector<std::shared_ptr<fitzel::Texture>> m_keep;
    int    m_jumpLine = 0;
    std::string m_note;            // what the last toolbar action did, for a moment
    double      m_noteUntil = 0.0;
};
