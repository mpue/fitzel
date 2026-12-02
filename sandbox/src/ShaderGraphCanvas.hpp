#pragma once

#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <imgui.h>

#include "ShaderGraph.hpp"

// The node canvas of the shader editor (ShaderEditor.hpp): a shadergraph::Graph
// drawn as nodes and wires, and edited.
//
// Everything has a way that needs no steady hand (the editor's rule, see
// ModelingPanel.hpp): a wire is drawn by dragging from pin to pin OR by clicking
// one pin and then the other; a node is added from the right-click menu (or Tab)
// with a search, and one dragged off a pin arrives already wired; values are set
// by clicking them, on the node or in the inspector; "Arrange" lays the graph out
// when moving nodes by hand is not what anyone wants to do.
//
// Keys while the canvas has the mouse: Delete / X removes the selection, Ctrl+D
// duplicates it, Ctrl+C / Ctrl+V copy and paste, F frames the selection, Home
// frames everything, Tab opens the add menu at the pointer. Wheel zooms, the
// middle or right button (or Space and the left) pans, the left button on empty
// canvas draws a selection box.
class ShaderGraphCanvas {
public:
    struct Result {
        bool changed   = false;   // the graph is different: compile it again
        bool committed = false;   // an edit finished: an undo step
    };

    // Draw and run the canvas in the space left in the current window.
    // `errorNode` (0: none) is outlined in red with `errorText` on hover.
    Result draw(shadergraph::Graph& g, customshader::Kind kind, int errorNode,
                const std::string& errorText);

    // The selected node's settings (values of its unwired inputs, a parameter's
    // name, label and range, a comment's text); for a side panel.
    Result inspector(shadergraph::Graph& g, customshader::Kind kind);

    // Lay the graph out in columns from the output back (and frame it).
    void arrange(shadergraph::Graph& g, customshader::Kind kind);
    void frameAll() { m_frameRequest = 2; }
    void clearSelection() { m_sel.clear(); }
    const std::vector<int>& selection() const { return m_sel; }
    // Open the add menu as if Tab had been pressed over the canvas's middle.
    void openAddMenu() { m_addRequest = true; }
    // Where a pin was drawn last frame, on screen (the harness's way to aim).
    ImVec2 pinPos(const shadergraph::Graph& g, int node, int pin, bool output) const;
    // The middle of a node's title bar, on screen.
    ImVec2 headerPos(const shadergraph::Graph& g, int node) const;

private:
    struct Layout {
        ImVec2 min, max;          // screen rect
        std::vector<ImVec2> in, out;   // pin centres
        float row = 0.0f;
    };
    Layout layoutOf(const shadergraph::Graph& g, const shadergraph::Node& n) const;
    ImVec2 toScreen(glm::vec2 p) const;
    glm::vec2 toGraph(ImVec2 p) const;
    void addMenu(shadergraph::Graph& g, customshader::Kind kind, Result& r);
    void nodeMenu(shadergraph::Graph& g, Result& r);
    void valuePopup(shadergraph::Graph& g, Result& r);
    void deleteSelection(shadergraph::Graph& g);
    void duplicateSelection(shadergraph::Graph& g, glm::vec2 offset);
    void copySelection(const shadergraph::Graph& g);
    void paste(shadergraph::Graph& g, glm::vec2 at);
    void frame(const shadergraph::Graph& g, bool selectedOnly);
    bool selected(int id) const;
    bool valueEditor(shadergraph::Graph& g, shadergraph::Node& n, int pin, customshader::Kind kind);

    // View.
    glm::vec2 m_pan{0.0f};
    float     m_zoom = 1.0f;
    ImVec2    m_origin{0.0f, 0.0f};   // the canvas's top left on screen
    ImVec2    m_size{1.0f, 1.0f};
    int       m_frameRequest = 2;     // frame everything on the next draw(s)
    bool      m_addRequest = false;

    // Interaction.
    enum class Drag { None, Pan, Move, Box, Wire };
    Drag      m_drag = Drag::None;
    ImVec2    m_dragStart{0.0f, 0.0f};
    bool      m_dragMoved = false;
    std::vector<int> m_sel;
    std::vector<glm::vec2> m_moveFrom;   // the selection's positions when a move began
    // A wire being drawn: from an output (fromOutput) or back from an input.
    int       m_wireNode = 0, m_wirePin = 0;
    bool      m_wireFromOutput = true;
    bool      m_wireClickMode = false;   // started by a click, finished by a click
    // The add menu: where it was opened (graph space) and the wire it completes.
    glm::vec2 m_addAt{0.0f};
    int       m_addWireNode = 0, m_addWirePin = 0;
    bool      m_addWireFromOutput = true;
    char      m_search[64] = "";
    bool      m_searchFocus = false;
    int       m_menuNode = 0;            // right-clicked node
    int       m_valueNode = 0, m_valuePin = 0;   // value popup target
    std::string m_status;                // why a wire was refused, for a moment
    double    m_statusUntil = 0.0;
};
