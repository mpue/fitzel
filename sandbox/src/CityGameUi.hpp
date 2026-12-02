#pragma once

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "CityGame.hpp"

struct ImDrawList;

// The city game's HUD and tools, drawn over the view in Play (citygame::Scene
// is the game in the world): the bar along the top -- the date, the people,
// the money, what the town wants, the speed -- the tools along the bottom, the
// plot under the pointer, a building's card, the books, the news, and the
// plots themselves on the ground in their zone's colour.
//
// Drawn with an ImDrawList like the other HUDs (RaceHud, UiOverlay), its own
// buttons hit-tested here: the pointer is the game's (the RTS camera leaves it
// free), and a click on the HUD never reaches the ground under it.
namespace citygame {

class Scene;

class Ui {
public:
    enum class Tool { None, Info, Street, Zone, Unzone, Demolish };

    // --- Set by main --------------------------------------------------------------
    // The ground under a point of the view (pixels from the view's corner).
    std::function<bool(glm::vec2, glm::vec3&)> pick;
    // A world point onto the view (pixels from its corner); false behind the eye.
    std::function<bool(const glm::vec3&, glm::vec2&)> project;

    struct Input {
        glm::vec2 mouse{0.0f};   // pixels from the view's corner
        bool hover  = false;     // the pointer is over the view
        bool typing = false;     // a text field has the keys
    };
    // One frame: input, then the overlay on the ground, then the HUD on top.
    void frame(ImDrawList* dl, glm::vec2 vmin, glm::vec2 vsize, const Input& in, Scene& scene, double dt);

    // Esc belongs to the game while a tool or a card is open (it closes that);
    // otherwise it leaves Play as ever.
    bool wantsEscape() const { return m_tool != Tool::None || m_selected > 0 || m_budget || m_confirmRestart; }
    void escape();
    void reset();
    // The pointer is over the HUD: the camera keeps its wheel.
    bool overHud() const { return m_overHud; }

    // "Neu beginnen" was confirmed: main starts the game afresh (Scene::restart).
    bool takeRestart() { const bool r = m_restartRequested; m_restartRequested = false; return r; }

    // Tests drive the tools (FITZEL_CITY): pick one as the player would.
    void setTool(Tool t, Zone z = Zone::None) { m_tool = t; m_zone = z; m_streetPts.clear(); }
    Tool tool() const { return m_tool; }
    void select(int plotId)      { m_selected = plotId; }
    void setZoneView(bool on)    { m_zoneView = on; }
    void setBudget(bool on)      { m_budget = on; }
    void setBrush(float metres)  { m_brush = glm::clamp(metres, 10.0f, 160.0f); }
    // A street being drawn, its points so far (the test hook shows one).
    void setStreetPoints(std::vector<glm::vec2> pts) { m_streetPts = std::move(pts); }

private:
    struct Rect { glm::vec2 a, b; bool in(glm::vec2 p) const { return p.x >= a.x && p.y >= a.y && p.x <= b.x && p.y <= b.y; } };
    // An immediate-mode button: drawn, hit-tested, true on the click.
    bool button(ImDrawList* dl, Rect r, const char* label, bool on, unsigned accent, const char* tip = nullptr);
    void drawGround(ImDrawList* dl, Scene& scene);
    void drawTopBar(ImDrawList* dl, Scene& scene);
    void drawToolbar(ImDrawList* dl, Scene& scene);
    void drawCard(ImDrawList* dl, Scene& scene);
    void drawBudget(ImDrawList* dl, Scene& scene);
    void drawNews(ImDrawList* dl, Scene& scene, double dt);
    void drawHint(ImDrawList* dl, Scene& scene);
    void worldInput(Scene& scene);
    void panel(ImDrawList* dl, Rect r, float round = 12.0f, float alpha = 0.84f);
    void text(ImDrawList* dl, glm::vec2 at, float size, unsigned col, const std::string& s, bool bold = false,
              float align = 0.0f);
    float textW(float size, const std::string& s, bool bold = false) const;
    // A rectangle on the ground: draped over it piece by piece, or (with
    // `flatY`) a flat quad at that height -- a building's footprint, which
    // stands level.
    void groundPoly(ImDrawList* dl, Scene& scene, glm::vec2 c, glm::vec2 u, float hu, float hv, float lift,
                    unsigned fill, unsigned line, float thick, const float* flatY = nullptr);
    float heightOf(Scene& scene, const Plot& p);   // cached ground under a plot
    void groundCircle(ImDrawList* dl, Scene& scene, glm::vec2 c, float r, unsigned col);

    Tool  m_tool = Tool::None;
    Zone  m_zone = Zone::None;
    float m_brush = 40.0f;
    bool  m_zoneView = false;
    bool  m_budget = false;
    bool  m_confirmRestart = false;
    bool  m_restartRequested = false;
    int   m_selected = -1;            // plot id of the card
    int   m_hoverPlot = -1;
    bool  m_hit = false;              // the pointer is on the ground
    glm::vec3 m_ground{0.0f};
    std::vector<glm::vec2> m_streetPts;
    glm::vec2 m_streetEnd{0.0f};      // the cursor's point, snapped
    bool  m_streetSnapped = false;
    std::vector<Candidate> m_preview; // what the brush would zone
    glm::vec2 m_previewAt{1e9f};
    int   m_previewRev = -1, m_previewRoads = -1;
    Zone  m_previewZone = Zone::None;
    bool  m_painting = false;
    std::string m_toast;
    float m_toastT = 0.0f;

    // This frame's.
    ImDrawList* m_dl = nullptr;
    glm::vec2 m_vmin{0.0f}, m_vsize{1.0f}, m_mouse{0.0f};
    float m_S = 1.0f;
    bool  m_hover = false, m_typing = false;
    bool  m_overHud = false, m_hudClaimed = false;
    bool  m_click = false, m_rclick = false, m_down = false, m_rdown = false, m_released = false;
    std::vector<Rect> m_hud;          // where the HUD is this frame
    std::unordered_map<int, float> m_heights;   // plot id -> ground (heightOf)
    int m_heightsRoads = -1;
};

} // namespace citygame
