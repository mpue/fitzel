#include "CityGameUi.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <imgui.h>

#include "CityGameScene.hpp"
#include "UiStyle.hpp"

namespace citygame {

namespace {

constexpr unsigned rgba(int r, int g, int b, int a = 255) {
    return static_cast<unsigned>(r) | (static_cast<unsigned>(g) << 8) | (static_cast<unsigned>(b) << 16) |
           (static_cast<unsigned>(a) << 24);
}
unsigned withAlpha(unsigned c, float a) {
    return (c & 0x00ffffffU) | (static_cast<unsigned>(glm::clamp(a, 0.0f, 1.0f) * 255.0f) << 24);
}

const unsigned kInk      = rgba(236, 240, 244);
const unsigned kDim      = rgba(150, 160, 172);
const unsigned kPanel    = rgba(16, 20, 27);
const unsigned kEdge     = rgba(255, 255, 255, 30);
const unsigned kGood     = rgba(110, 214, 120);
const unsigned kBad      = rgba(240, 96, 84);
const unsigned kAccent   = rgba(255, 196, 70);

unsigned zoneColor(Zone z) {
    switch (z) {
        case Zone::Low:        return rgba(118, 206, 112);
        case Zone::High:       return rgba(40, 160, 96);
        case Zone::Commercial: return rgba(76, 156, 236);
        case Zone::Industrial: return rgba(236, 176, 66);
        case Zone::Service:    return rgba(184, 142, 236);
        default:               return rgba(200, 200, 200);
    }
}

std::string thousands(long long n) {
    const bool neg = n < 0;
    std::string d = std::to_string(neg ? -n : n), out;
    for (std::size_t i = 0; i < d.size(); ++i) {
        if (i > 0 && (d.size() - i) % 3 == 0) out += '.';
        out += d[i];
    }
    return neg ? "-" + out : out;
}
std::string euro(double v) { return thousands(std::llround(v)) + " \xe2\x82\xac"; }
std::string signedEuro(double v) { return (v >= 0.0 ? "+" : "") + euro(v); }

const char* civicTitle(int k) {
    switch (static_cast<civic::Kind>(k)) {
        case civic::Kind::Church:          return "Kirche";
        case civic::Kind::Police:          return "Polizeiwache";
        case civic::Kind::FireStation:     return "Feuerwache";
        case civic::Kind::Hospital:        return "Krankenhaus";
        case civic::Kind::Industry:        return "Gewerbehalle";
        case civic::Kind::TownHall:        return "Rathaus";
        case civic::Kind::School:          return "Schule";
        case civic::Kind::Kindergarten:    return "Kindergarten";
        case civic::Kind::Library:         return "Bibliothek";
        case civic::Kind::Museum:          return "Museum";
        case civic::Kind::Theatre:         return "Theater";
        case civic::Kind::Pool:            return "Schwimmbad";
        case civic::Kind::PetrolStation:   return "Tankstelle";
        case civic::Kind::PowerPlant:      return "Kraftwerk";
        case civic::Kind::Landfill:        return "Wertstoffhof";
        case civic::Kind::Station:         return "Bahnhof";
        case civic::Kind::Supermarket:     return "Supermarkt";
        case civic::Kind::Cinema:          return "Kino";
        case civic::Kind::DepartmentStore: return "Kaufhaus";
        case civic::Kind::ParkingGarage:   return "Parkhaus";
        case civic::Kind::Hotel:           return "Hotel";
        default:                           return "Geb\xc3\xa4ude";
    }
}

ImFont* fontOf(bool bold) {
    ImFont* b = bold ? ui::boldFont() : nullptr;
    return b ? b : ImGui::GetFont();
}

// The little pictures on the buttons, drawn into a square of side s at p.
void icon(ImDrawList* dl, int which, glm::vec2 p, float s, unsigned col) {
    const ImVec2 o(p.x, p.y);
    auto P = [&](float x, float y) { return ImVec2(o.x + x * s, o.y + y * s); };
    const float th = std::max(1.5f, s * 0.07f);
    switch (which) {
        case 0:   // info
            dl->AddCircle(P(0.5f, 0.5f), 0.42f * s, col, 24, th);
            dl->AddRectFilled(P(0.45f, 0.42f), P(0.55f, 0.75f), col);
            dl->AddCircleFilled(P(0.5f, 0.29f), 0.06f * s, col);
            break;
        case 1:   // street
            dl->AddLine(P(0.25f, 0.95f), P(0.4f, 0.05f), col, th);
            dl->AddLine(P(0.75f, 0.95f), P(0.6f, 0.05f), col, th);
            for (int i = 0; i < 3; ++i)
                dl->AddLine(P(0.5f, 0.12f + 0.3f * i), P(0.5f, 0.27f + 0.3f * i), col, th);
            break;
        case 2:   // a house
            dl->AddTriangleFilled(P(0.1f, 0.5f), P(0.5f, 0.12f), P(0.9f, 0.5f), col);
            dl->AddRectFilled(P(0.2f, 0.5f), P(0.8f, 0.9f), col);
            dl->AddRectFilled(P(0.44f, 0.65f), P(0.56f, 0.9f), rgba(16, 20, 27));
            break;
        case 3:   // a block of flats
            dl->AddRectFilled(P(0.22f, 0.08f), P(0.78f, 0.92f), col);
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 3; ++c)
                    dl->AddRectFilled(P(0.3f + 0.16f * c, 0.15f + 0.18f * r), P(0.38f + 0.16f * c, 0.25f + 0.18f * r),
                                      rgba(16, 20, 27));
            break;
        case 4:   // a shop: awning and window
            dl->AddRectFilled(P(0.12f, 0.45f), P(0.88f, 0.9f), col);
            for (int i = 0; i < 4; ++i)
                dl->AddTriangleFilled(P(0.12f + 0.19f * i, 0.25f), P(0.31f + 0.19f * i, 0.25f), P(0.215f + 0.19f * i, 0.45f), col);
            dl->AddRectFilled(P(0.1f, 0.18f), P(0.9f, 0.27f), col);
            dl->AddRectFilled(P(0.22f, 0.55f), P(0.55f, 0.78f), rgba(16, 20, 27));
            break;
        case 5:   // a works: saw-tooth roof and a chimney
            dl->AddRectFilled(P(0.08f, 0.55f), P(0.92f, 0.92f), col);
            for (int i = 0; i < 3; ++i)
                dl->AddTriangleFilled(P(0.08f + 0.28f * i, 0.55f), P(0.36f + 0.28f * i, 0.55f), P(0.36f + 0.28f * i, 0.32f), col);
            dl->AddRectFilled(P(0.72f, 0.08f), P(0.82f, 0.4f), col);
            break;
        case 6:   // pull down: a wrecking ball
            dl->AddLine(P(0.15f, 0.1f), P(0.62f, 0.52f), col, th);
            dl->AddCircleFilled(P(0.66f, 0.66f), 0.2f * s, col);
            dl->AddLine(P(0.1f, 0.92f), P(0.9f, 0.92f), col, th);
            break;
        case 7:   // the zone view: three layers
            for (int i = 0; i < 3; ++i) {
                const float y = 0.25f + 0.22f * i;
                dl->AddQuad(P(0.5f, y - 0.14f), P(0.92f, y), P(0.5f, y + 0.14f), P(0.08f, y), col, th);
            }
            break;
        case 8:   // un-zone: an eraser
            dl->AddQuadFilled(P(0.15f, 0.62f), P(0.5f, 0.27f), P(0.85f, 0.62f), P(0.5f, 0.97f), col);
            dl->AddLine(P(0.32f, 0.45f), P(0.68f, 0.8f), rgba(16, 20, 27), th);
            break;
        case 9:   // people
            dl->AddCircleFilled(P(0.5f, 0.3f), 0.17f * s, col);
            dl->PathArcTo(P(0.5f, 0.95f), 0.36f * s, 3.14159f, 6.28318f, 16);
            dl->PathFillConvex(col);
            break;
        case 10:  // pause
            dl->AddRectFilled(P(0.25f, 0.2f), P(0.42f, 0.8f), col);
            dl->AddRectFilled(P(0.58f, 0.2f), P(0.75f, 0.8f), col);
            break;
        default: break;
    }
}

// n play triangles side by side.
void playIcon(ImDrawList* dl, int n, glm::vec2 c, float s, unsigned col) {
    const float w = s * 0.42f, gap = s * 0.05f;
    const float total = n * w + (n - 1) * gap;
    for (int i = 0; i < n; ++i) {
        const float x = c.x - 0.5f * total + i * (w + gap);
        dl->AddTriangleFilled(ImVec2(x, c.y - 0.4f * s), ImVec2(x + w, c.y), ImVec2(x, c.y + 0.4f * s), col);
    }
}

} // namespace

// --- Drawing helpers ------------------------------------------------------------------------------

void Ui::panel(ImDrawList* dl, Rect r, float round, float alpha) {
    const ImVec2 a(m_vmin.x + r.a.x, m_vmin.y + r.a.y), b(m_vmin.x + r.b.x, m_vmin.y + r.b.y);
    // A soft shadow, the panel, a hairline round it.
    dl->AddRectFilled(ImVec2(a.x + 2.0f * m_S, a.y + 4.0f * m_S), ImVec2(b.x + 2.0f * m_S, b.y + 4.0f * m_S),
                      rgba(0, 0, 0, 70), round * m_S);
    dl->AddRectFilled(a, b, withAlpha(kPanel, alpha), round * m_S);
    dl->AddRect(a, b, kEdge, round * m_S, 0, 1.0f);
    m_hud.push_back(r);
}

void Ui::text(ImDrawList* dl, glm::vec2 at, float size, unsigned col, const std::string& s, bool bold, float align) {
    ImFont* f = fontOf(bold);
    const float px = size * m_S;
    const float w = f->CalcTextSizeA(px, FLT_MAX, 0.0f, s.c_str()).x;
    const ImVec2 p(m_vmin.x + at.x - w * align, m_vmin.y + at.y);
    dl->AddText(f, px, ImVec2(p.x + 1.0f, p.y + 1.0f), rgba(0, 0, 0, 120), s.c_str());
    dl->AddText(f, px, p, col, s.c_str());
}

float Ui::textW(float size, const std::string& s, bool bold) const {
    return fontOf(bold)->CalcTextSizeA(size * m_S, FLT_MAX, 0.0f, s.c_str()).x;
}

bool Ui::button(ImDrawList* dl, Rect r, const char* label, bool on, unsigned accent, const char* tip) {
    const bool hot = r.in(m_mouse) && m_hover;
    const ImVec2 a(m_vmin.x + r.a.x, m_vmin.y + r.a.y), b(m_vmin.x + r.b.x, m_vmin.y + r.b.y);
    const float round = 9.0f * m_S;
    if (on)       dl->AddRectFilled(a, b, withAlpha(accent, 0.30f), round);
    else if (hot) dl->AddRectFilled(a, b, rgba(255, 255, 255, 22), round);
    if (on) dl->AddRect(a, b, withAlpha(accent, 0.9f), round, 0, 1.5f * m_S);
    if (label && *label) {
        const float size = 15.0f;
        text(dl, {0.5f * (r.a.x + r.b.x), 0.5f * (r.a.y + r.b.y) - 0.62f * size * m_S}, size, on ? kInk : kDim,
             label, on, 0.5f);
    }
    if (hot && tip) {
        const float w = textW(14.0f, tip) + 20.0f * m_S;
        Rect t{{0.5f * (r.a.x + r.b.x) - 0.5f * w, r.a.y - 38.0f * m_S}, {0.5f * (r.a.x + r.b.x) + 0.5f * w, r.a.y - 10.0f * m_S}};
        panel(dl, t, 7.0f, 0.95f);
        text(dl, {0.5f * (t.a.x + t.b.x), t.a.y + 5.0f * m_S}, 14.0f, kInk, tip, false, 0.5f);
    }
    if (hot && m_click) {
        m_hudClaimed = true;
        return true;
    }
    return false;
}

void Ui::groundPoly(ImDrawList* dl, Scene& scene, glm::vec2 c, glm::vec2 u, float hu, float hv, float lift,
                    unsigned fill, unsigned line, float thick, const float* flatY) {
    if (!project) return;
    const glm::vec2 v(-u.y, u.x);
    // Each side in a few pieces, each draped on the ground: a plot on a slope
    // lies on it rather than cutting through.
    const int kN = flatY ? 1 : 4;
    std::vector<ImVec2> pts;
    pts.reserve(4 * kN);
    const glm::vec2 cs[4] = {c - u * hu - v * hv, c + u * hu - v * hv, c + u * hu + v * hv, c - u * hu + v * hv};
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i < kN; ++i) {
            const glm::vec2 q = glm::mix(cs[k], cs[(k + 1) % 4], static_cast<float>(i) / static_cast<float>(kN));
            const float g = flatY ? *flatY : scene.groundAt ? scene.groundAt(q.x, q.y) : 0.0f;
            glm::vec2 s;
            if (!project({q.x, g + lift, q.y}, s)) return;
            pts.push_back(ImVec2(m_vmin.x + s.x, m_vmin.y + s.y));
        }
    if (fill & 0xff000000U) dl->AddConvexPolyFilled(pts.data(), static_cast<int>(pts.size()), fill);
    if (line & 0xff000000U) dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), line, ImDrawFlags_Closed, thick);
}

float Ui::heightOf(Scene& scene, const Plot& p) {
    if (m_heightsRoads != scene.world.roadsRevision) {   // a street graded the ground
        m_heights.clear();
        m_heightsRoads = scene.world.roadsRevision;
    }
    const auto it = m_heights.find(p.id);
    if (it != m_heights.end()) return it->second;
    const float g = scene.groundAt ? scene.groundAt(p.lot.pos.x, p.lot.pos.y) : 0.0f;
    m_heights[p.id] = g;
    return g;
}

void Ui::groundCircle(ImDrawList* dl, Scene& scene, glm::vec2 c, float r, unsigned col) {
    if (!project) return;
    std::vector<ImVec2> pts;
    constexpr int kN = 48;
    for (int i = 0; i < kN; ++i) {
        const float a = 6.2831853f * i / kN;
        const glm::vec2 q = c + r * glm::vec2(std::cos(a), std::sin(a));
        const float g = scene.groundAt ? scene.groundAt(q.x, q.y) : 0.0f;
        glm::vec2 s;
        if (!project({q.x, g + 0.4f, q.y}, s)) return;
        pts.push_back(ImVec2(m_vmin.x + s.x, m_vmin.y + s.y));
    }
    dl->AddPolyline(pts.data(), kN, col, ImDrawFlags_Closed, 2.0f * m_S);
}

// --- The frame ---------------------------------------------------------------------------------------

void Ui::reset() {
    m_tool = Tool::None;
    m_zone = Zone::None;
    m_selected = -1;
    m_budget = false;
    m_confirmRestart = false;
    m_streetPts.clear();
    m_preview.clear();
    m_previewRev = -1;
    m_painting = false;
    m_toast.clear();
}

void Ui::escape() {
    if (m_confirmRestart) { m_confirmRestart = false; return; }
    if (m_tool == Tool::Street && !m_streetPts.empty()) { m_streetPts.clear(); return; }
    if (m_tool != Tool::None) { m_tool = Tool::None; m_preview.clear(); return; }
    if (m_budget) { m_budget = false; return; }
    m_selected = -1;
}

void Ui::frame(ImDrawList* dl, glm::vec2 vmin, glm::vec2 vsize, const Input& in, Scene& scene, double dt) {
    if (!dl || !scene.active()) return;
    m_dl     = dl;
    m_vmin   = vmin;
    m_vsize  = vsize;
    // Sized to the view: by its height, unless it is too narrow for the bars.
    m_S      = glm::clamp(std::min(vsize.y / 1080.0f, vsize.x / 1160.0f), 0.55f, 4.0f);
    m_mouse  = in.mouse;
    m_hover  = in.hover;
    m_typing = in.typing;
    const ImGuiIO& io = ImGui::GetIO();
    m_down     = m_hover && io.MouseDown[0];
    m_rdown    = m_hover && io.MouseDown[1];
    m_click    = m_hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    m_rclick   = m_hover && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    m_released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    // Over last frame's HUD: the click is the HUD's.
    m_overHud = false;
    for (const Rect& r : m_hud) m_overHud |= r.in(m_mouse);
    m_hudClaimed = m_overHud;
    m_hud.clear();
    if (m_toastT > 0.0f) m_toastT -= static_cast<float>(dt);

    // --- Keys ---
    if (!m_typing) {
        auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
        if (key(ImGuiKey_1)) setTool(m_tool == Tool::Street ? Tool::None : Tool::Street);
        if (key(ImGuiKey_2)) setTool(Tool::Zone, Zone::Low);
        if (key(ImGuiKey_3)) setTool(Tool::Zone, Zone::High);
        if (key(ImGuiKey_4)) setTool(Tool::Zone, Zone::Commercial);
        if (key(ImGuiKey_5)) setTool(Tool::Zone, Zone::Industrial);
        if (key(ImGuiKey_6)) setTool(Tool::Unzone);
        if (key(ImGuiKey_7)) setTool(Tool::Demolish);
        if (key(ImGuiKey_I)) setTool(Tool::Info);
        if (key(ImGuiKey_Z)) m_zoneView = !m_zoneView;
        if (key(ImGuiKey_B)) m_budget = !m_budget;
        if (key(ImGuiKey_Space)) scene.city.speed = scene.city.speed == 0 ? 1 : 0;
        if (key(ImGuiKey_KeypadAdd) || key(ImGuiKey_Equal)) scene.city.speed = std::min(scene.city.speed + 1, 3);
        if (key(ImGuiKey_KeypadSubtract) || key(ImGuiKey_Minus)) scene.city.speed = std::max(scene.city.speed - 1, 0);
        if (key(ImGuiKey_LeftBracket))  m_brush = std::max(m_brush - 10.0f, 10.0f);
        if (key(ImGuiKey_RightBracket)) m_brush = std::min(m_brush + 10.0f, 160.0f);
        if (key(ImGuiKey_Delete) && m_selected > 0) {
            if (scene.demolish(m_selected)) m_selected = -1;
            else { m_toast = "Nicht genug Geld zum Abrei\xc3\x9f" "en."; m_toastT = 3.0f; }
        }
    }

    // --- The world: what the pointer is on, and the tool on it ---
    worldInput(scene);
    drawGround(dl, scene);

    // --- The HUD ---
    drawTopBar(dl, scene);
    drawToolbar(dl, scene);
    drawHint(dl, scene);
    drawNews(dl, scene, dt);
    drawCard(dl, scene);
    if (m_budget) drawBudget(dl, scene);
}

// --- The pointer on the ground ----------------------------------------------------------------------

void Ui::worldInput(Scene& scene) {
    City& c = scene.city;
    m_hit = !m_overHud && m_hover && pick && pick(m_mouse, m_ground);
    m_hoverPlot = -1;
    if (!m_hit) {
        if (m_released) m_painting = false;
        return;
    }
    const glm::vec2 g(m_ground.x, m_ground.z);
    m_hoverPlot = plotAt(c, scene.index, g);

    switch (m_tool) {
        case Tool::None:
        case Tool::Info:
            if (m_click) m_selected = m_hoverPlot;
            break;
        case Tool::Demolish:
            if (m_click && m_hoverPlot > 0) {
                const Plot* p = c.plot(m_hoverPlot);
                const double cost = p ? demolishCost(*p, scene.tuning) : 0.0;
                if (scene.demolish(m_hoverPlot)) {
                    if (cost > 0.0) { m_toast = "Abgerissen: -" + euro(cost); m_toastT = 2.5f; }
                    if (m_selected == m_hoverPlot) m_selected = -1;
                } else {
                    m_toast = "Nicht genug Geld zum Abrei\xc3\x9f" "en.";
                    m_toastT = 3.0f;
                }
            }
            break;
        case Tool::Zone: {
            // What the brush would zone here: worked out again when it has
            // moved a few metres, or the town has changed under it.
            if (glm::length(g - m_previewAt) > 3.0f || m_previewRev != c.revision ||
                m_previewRoads != scene.world.roadsRevision || m_previewZone != m_zone) {
                scene.index.sync(c, scene.world);
                m_preview      = candidates(c, scene.world, scene.index, g, m_brush, m_zone);
                m_previewAt    = g;
                m_previewRev   = c.revision;
                m_previewRoads = scene.world.roadsRevision;
                m_previewZone  = m_zone;
            }
            if (m_click) m_painting = true;
            if (m_painting && m_down && !m_preview.empty()) {
                zone(c, scene.world, m_preview, m_zone, scene.tuning);
                m_preview.clear();
                m_previewRev = -1;
            }
            if (m_rdown) unzone(c, g, m_brush);
            break;
        }
        case Tool::Unzone:
            if (m_down || m_rdown) unzone(c, g, m_brush);
            break;
        case Tool::Street: {
            // Snapped to a road's centreline nearby, or to the street's own
            // last point; a click sets a point, a click on the last one (or a
            // right click) lays the street.
            m_streetEnd = g;
            m_streetSnapped = false;
            float best = 9.0f;
            scene.index.roadsNear(g, best, [&](int r, int k) {
                const cityplan::RoadLine& L = scene.world.roads[static_cast<std::size_t>(r)];
                const glm::vec2 a = L.pts[static_cast<std::size_t>(k - 1)], b = L.pts[static_cast<std::size_t>(k)];
                const glm::vec2 ab = b - a;
                const float t = glm::clamp(glm::dot(g - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
                const glm::vec2 q = a + ab * t;
                const float d = glm::length(g - q);
                if (d < best) { best = d; m_streetEnd = q; m_streetSnapped = true; }
            });
            const bool finish = m_rclick ||
                (m_click && m_streetPts.size() >= 2 && glm::length(m_streetEnd - m_streetPts.back()) < 4.0f);
            if (finish && m_streetPts.size() >= 2) {
                std::string why;
                const int sid = scene.layStreet(m_streetPts, &why);
                if (sid < 0) m_toast = why;
                else m_toast = "Neue Stra\xc3\x9f" "e: " + c.streets.back().name;
                m_toastT = 3.0f;
                m_streetPts.clear();
            } else if (m_click) {
                if (m_streetPts.empty() || glm::length(m_streetEnd - m_streetPts.back()) > 4.0f)
                    m_streetPts.push_back(m_streetEnd);
            } else if (m_rclick) {
                m_streetPts.clear();
            }
            break;
        }
    }
    if (m_released) m_painting = false;
}

void Ui::drawGround(ImDrawList* dl, Scene& scene) {
    const City& c = scene.city;
    if (!project) return;
    // Plots near where the camera looks: the brush's ground, else the middle
    // of the view.
    glm::vec3 focus;
    if (!(m_hit ? (focus = m_ground, true) : (pick && pick(0.5f * m_vsize, focus)))) return;
    const glm::vec2 f(focus.x, focus.z);
    const bool zoning = m_tool == Tool::Zone || m_tool == Tool::Unzone;
    const float reach = m_zoneView || zoning ? 650.0f : 400.0f;
    for (const Plot& p : c.plots) {
        if (p.state == State::Gone) continue;
        if (glm::length(p.c - f) > reach) continue;
        const unsigned zc = zoneColor(p.zone);
        if (p.state == State::Zoned) {
            if (m_zoneView || zoning || m_tool == Tool::Street || m_tool == Tool::None || m_tool == Tool::Info)
                groundPoly(dl, scene, p.c, p.u, p.hu - 0.6f, p.hv - 0.6f, 0.3f, withAlpha(zc, zoning ? 0.38f : 0.26f),
                           withAlpha(zc, 0.9f), 1.5f * m_S);
        } else if (p.state == State::Site) {
            groundPoly(dl, scene, p.c, p.u, p.hu - 0.6f, p.hv - 0.6f, 0.3f, withAlpha(kAccent, m_zoneView ? 0.22f : 0.0f),
                       withAlpha(kAccent, 0.75f), 1.5f * m_S);
        } else if (m_zoneView) {
            // The buildings there are, their footprint in the colour of what they
            // are -- flat, at the ground under its middle (a building stands level).
            const float y = heightOf(scene, p);
            groundPoly(dl, scene, p.lot.pos, {-p.lot.front.y, p.lot.front.x}, 0.5f * p.lot.width + 1.0f,
                       0.5f * p.lot.depth + 1.0f, 0.5f, withAlpha(zc, 0.45f), withAlpha(zc, 0.85f), 1.0f * m_S, &y);
        }
    }
    // The plot under the pointer.
    if (m_hoverPlot > 0 && (m_tool == Tool::None || m_tool == Tool::Info || m_tool == Tool::Demolish)) {
        if (const Plot* p = c.plot(m_hoverPlot)) {
            const bool built = p->state == State::Built;
            const glm::vec2 cc = built ? p->lot.pos : p->c;
            const glm::vec2 u  = built ? glm::vec2(-p->lot.front.y, p->lot.front.x) : p->u;
            const float hu = built ? 0.5f * p->lot.width + 1.2f : p->hu;
            const float hv = built ? 0.5f * p->lot.depth + 1.2f : p->hv;
            const unsigned col = m_tool == Tool::Demolish ? kBad : kInk;
            groundPoly(dl, scene, cc, u, hu, hv, 0.6f, withAlpha(col, 0.18f), withAlpha(col, 0.95f), 2.5f * m_S);
        }
    }
    // The selected building.
    if (m_selected > 0)
        if (const Plot* p = c.plot(m_selected))
            groundPoly(dl, scene, p->lot.pos, {-p->lot.front.y, p->lot.front.x}, 0.5f * p->lot.width + 1.5f,
                       0.5f * p->lot.depth + 1.5f, 0.6f, 0, withAlpha(kAccent, 1.0f), 3.0f * m_S);
    // The brush and what it would zone.
    if (m_hit && zoning) {
        const unsigned zc = m_tool == Tool::Unzone ? kBad : zoneColor(m_zone);
        groundCircle(dl, scene, {m_ground.x, m_ground.z}, m_brush, withAlpha(zc, 0.9f));
        if (m_tool == Tool::Zone)
            for (const Candidate& k : m_preview)
                groundPoly(dl, scene, k.c, k.u, k.hu - 0.6f, k.hv - 0.6f, 0.3f, withAlpha(zc, 0.14f),
                           withAlpha(rgba(255, 255, 255), 0.75f), 1.2f * m_S);
    }
    // The street being drawn.
    if (m_tool == Tool::Street && (m_hit || !m_streetPts.empty())) {
        std::vector<glm::vec2> line = m_streetPts;
        if (m_hit) line.push_back(m_streetEnd);
        std::vector<ImVec2> pts;
        for (std::size_t k = 0; k < line.size(); ++k) {
            const glm::vec2 a = k ? line[k - 1] : line[k];
            const int n = k ? std::max(1, static_cast<int>(glm::length(line[k] - a) / 6.0f)) : 0;
            for (int i = k ? 1 : 0; i <= n; ++i) {
                const glm::vec2 q = n ? glm::mix(a, line[k], static_cast<float>(i) / n) : a;
                glm::vec2 s;
                if (project({q.x, scene.groundAt(q.x, q.y) + 0.6f, q.y}, s))
                    pts.push_back(ImVec2(m_vmin.x + s.x, m_vmin.y + s.y));
            }
        }
        if (pts.size() >= 2) {
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), rgba(30, 34, 40, 200), 0, 9.0f * m_S);
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), withAlpha(kAccent, 0.95f), 0, 3.0f * m_S);
        }
        for (const glm::vec2& q : line) {
            glm::vec2 s;
            if (project({q.x, scene.groundAt(q.x, q.y) + 0.6f, q.y}, s))
                dl->AddCircleFilled(ImVec2(m_vmin.x + s.x, m_vmin.y + s.y), 5.0f * m_S, kAccent);
        }
        if (m_hit && m_streetSnapped) {
            glm::vec2 s;
            if (project({m_streetEnd.x, m_ground.y + 0.6f, m_streetEnd.y}, s))
                dl->AddCircle(ImVec2(m_vmin.x + s.x, m_vmin.y + s.y), 10.0f * m_S, kInk, 24, 2.0f * m_S);
        }
        // Length and price beside the pointer.
        if (m_hit && !m_streetPts.empty()) {
            std::vector<glm::vec2> all = m_streetPts;
            all.push_back(m_streetEnd);
            double len = 0.0;
            for (std::size_t k = 1; k < all.size(); ++k) len += glm::length(all[k] - all[k - 1]);
            double cost = streetCost(all, scene.tuning);
            const std::vector<int> way = scene.inTheWay(all);
            for (int id : way)
                if (const Plot* p = c.plot(id)) cost += demolishCost(*p, scene.tuning);
            char buf[160];
            std::snprintf(buf, sizeof buf, "%.0f m  \xc2\xb7  %s%s", len, euro(cost).c_str(),
                          way.empty() ? "" : "  \xc2\xb7  Abriss!");
            const std::string s = buf;
            const glm::vec2 at = m_mouse + glm::vec2(18.0f, 14.0f) * m_S;
            const float w = textW(15.0f, s) + 18.0f * m_S;
            Rect r{at, at + glm::vec2(w, 28.0f * m_S)};
            panel(dl, r, 7.0f, 0.9f);
            text(dl, at + glm::vec2(9.0f, 5.0f) * m_S, 15.0f, cost > c.money ? kBad : kInk, s);
        }
    }
}

// --- The bar along the top ---------------------------------------------------------------------------

void Ui::drawTopBar(ImDrawList* dl, Scene& scene) {
    City& c = scene.city;
    const float S = m_S;
    const float W = 980.0f * S, H = 62.0f * S;
    const float x0 = 0.5f * (m_vsize.x - W), y0 = 14.0f * S;
    panel(dl, {{x0, y0}, {x0 + W, y0 + H}}, 14.0f);
    float x = x0 + 20.0f * S;
    // The town and the day.
    text(dl, {x, y0 + 9.0f * S}, 21.0f, kInk, c.name, true);
    text(dl, {x, y0 + 36.0f * S}, 14.0f, kDim, dateText(c.day, c.startYear));
    x += 210.0f * S;
    auto divider = [&](float at) {
        dl->AddLine(ImVec2(m_vmin.x + at, m_vmin.y + y0 + 12.0f * S), ImVec2(m_vmin.x + at, m_vmin.y + y0 + H - 12.0f * S),
                    kEdge, 1.0f);
    };
    divider(x - 16.0f * S);
    // The people.
    icon(dl, 9, m_vmin + glm::vec2(x, y0 + 16.0f * S), 28.0f * S, zoneColor(Zone::Low));
    text(dl, {x + 38.0f * S, y0 + 9.0f * S}, 21.0f, kInk, thousands(c.stats.residents), true);
    {
        char buf[96];
        std::snprintf(buf, sizeof buf, "%s Arbeitspl\xc3\xa4tze", thousands(c.stats.jobsC + c.stats.jobsI + c.stats.jobsS).c_str());
        text(dl, {x + 38.0f * S, y0 + 36.0f * S}, 14.0f, kDim, buf);
    }
    x += 200.0f * S;
    divider(x - 16.0f * S);
    // The money: what there is, and what the last month left (a click opens the books).
    {
        Rect money{{x - 8.0f * S, y0 + 6.0f * S}, {x + 230.0f * S, y0 + H - 6.0f * S}};
        if (button(dl, money, "", m_budget, kAccent, "Haushalt (B)")) m_budget = !m_budget;
        dl->AddCircleFilled(ImVec2(m_vmin.x + x + 14.0f * S, m_vmin.y + y0 + 31.0f * S), 14.0f * S, kAccent);
        text(dl, {x + 14.0f * S, y0 + 21.0f * S}, 16.0f, rgba(40, 30, 10), "\xe2\x82\xac", true, 0.5f);
        text(dl, {x + 38.0f * S, y0 + 9.0f * S}, 21.0f, c.money < 0.0 ? kBad : kInk, euro(c.money), true);
        const double net = c.lastMonth.income() > 0.0 ? c.lastMonth.net() : c.month.net();
        text(dl, {x + 38.0f * S, y0 + 36.0f * S}, 14.0f, net >= 0.0 ? kGood : kBad, signedEuro(net) + " / Monat");
    }
    x += 250.0f * S;
    divider(x - 16.0f * S);
    // What the town wants: three bars about a middle line.
    {
        const float bw = 14.0f * S, gap = 10.0f * S, mid = y0 + 0.5f * H - 4.0f * S, span = 18.0f * S;
        const float ds[3] = {c.demand.r, c.demand.c, c.demand.i};
        const Zone zs[3] = {Zone::Low, Zone::Commercial, Zone::Industrial};
        const char* names[3] = {"W", "G", "I"};
        for (int i = 0; i < 3; ++i) {
            const float bx = x + i * (bw + gap);
            dl->AddRectFilled(ImVec2(m_vmin.x + bx, m_vmin.y + mid - span), ImVec2(m_vmin.x + bx + bw, m_vmin.y + mid + span),
                              rgba(255, 255, 255, 14), 3.0f * S);
            const float h = glm::clamp(ds[i], -1.0f, 1.0f) * span;
            const float ya = h >= 0.0f ? mid - h : mid, yb = h >= 0.0f ? mid : mid - h;
            dl->AddRectFilled(ImVec2(m_vmin.x + bx, m_vmin.y + ya), ImVec2(m_vmin.x + bx + bw, m_vmin.y + yb),
                              h >= 0.0f ? zoneColor(zs[i]) : withAlpha(kBad, 0.8f), 3.0f * S);
            text(dl, {bx + 0.5f * bw, mid + span + 2.0f * S}, 12.0f, kDim, names[i], true, 0.5f);
        }
        dl->AddLine(ImVec2(m_vmin.x + x - 3.0f * S, m_vmin.y + mid), ImVec2(m_vmin.x + x + 3 * (bw + gap), m_vmin.y + mid),
                    rgba(255, 255, 255, 90), 1.0f);
        const Rect r{{x - 6.0f * S, y0}, {x + 3 * (bw + gap), y0 + H}};
        if (r.in(m_mouse) && m_hover) {
            char buf[160];
            std::snprintf(buf, sizeof buf, "Nachfrage  Wohnen %+.0f%%  Gewerbe %+.0f%%  Industrie %+.0f%%",
                          100.0f * c.demand.r, 100.0f * c.demand.c, 100.0f * c.demand.i);
            const float w = textW(14.0f, buf) + 20.0f * S;
            Rect t{{x - 0.5f * w + 40.0f * S, y0 + H + 8.0f * S}, {x + 0.5f * w + 40.0f * S, y0 + H + 36.0f * S}};
            panel(dl, t, 7.0f, 0.95f);
            text(dl, {t.a.x + 10.0f * S, t.a.y + 5.0f * S}, 14.0f, kInk, buf);
        }
    }
    x += 100.0f * S;
    divider(x - 16.0f * S);
    // The speed.
    {
        const float bw = 40.0f * S, bh = 36.0f * S, by = y0 + 0.5f * (H - bh);
        for (int s = 0; s <= 3; ++s) {
            Rect r{{x + s * (bw + 4.0f * S), by}, {x + s * (bw + 4.0f * S) + bw, by + bh}};
            static const char* tips[4] = {"Pause (Leertaste)", "Normal", "Schnell", "Sehr schnell"};
            if (button(dl, r, "", c.speed == s, kAccent, tips[s])) c.speed = s;
            const glm::vec2 mid = m_vmin + 0.5f * (r.a + r.b);
            const unsigned col = c.speed == s ? kInk : kDim;
            if (s == 0) icon(dl, 10, mid - glm::vec2(10.0f * S), 20.0f * S, col);
            else playIcon(dl, s, mid, 18.0f * S, col);
        }
    }
}

// --- The tools along the bottom ---------------------------------------------------------------------

void Ui::drawToolbar(ImDrawList* dl, Scene& scene) {
    (void)scene;
    const float S = m_S;
    struct T { Tool tool; Zone zone; int icon; const char* label; const char* key; unsigned col; };
    const T tools[] = {
        {Tool::Info,     Zone::None,       0, "Info",      "I", kInk},
        {Tool::Street,   Zone::None,       1, "Stra\xc3\x9f" "e", "1", kAccent},
        {Tool::Zone,     Zone::Low,        2, "Wohnen",    "2", zoneColor(Zone::Low)},
        {Tool::Zone,     Zone::High,       3, "Wohnen+",   "3", zoneColor(Zone::High)},
        {Tool::Zone,     Zone::Commercial, 4, "Gewerbe",   "4", zoneColor(Zone::Commercial)},
        {Tool::Zone,     Zone::Industrial, 5, "Industrie", "5", zoneColor(Zone::Industrial)},
        {Tool::Unzone,   Zone::None,       8, "Entzonen",  "6", kDim},
        {Tool::Demolish, Zone::None,       6, "Abriss",    "7", kBad},
    };
    constexpr int n = static_cast<int>(sizeof(tools) / sizeof(tools[0]));
    const float bw = 84.0f * S, bh = 78.0f * S, gap = 6.0f * S;
    const float W = n * bw + (n - 1) * gap + 24.0f * S + bw + 14.0f * S;
    const float x0 = 0.5f * (m_vsize.x - W), y0 = m_vsize.y - bh - 34.0f * S;
    panel(dl, {{x0, y0 - 12.0f * S}, {x0 + W, y0 + bh + 12.0f * S}}, 16.0f);
    for (int i = 0; i < n; ++i) {
        const T& t = tools[i];
        const Rect r{{x0 + 12.0f * S + i * (bw + gap), y0}, {x0 + 12.0f * S + i * (bw + gap) + bw, y0 + bh}};
        const bool on = m_tool == t.tool && (t.tool != Tool::Zone || m_zone == t.zone);
        const std::string tip = std::string(t.label) + "  (" + t.key + ")";
        if (button(dl, r, "", on, t.col, tip.c_str())) {
            if (on) setTool(Tool::None);
            else setTool(t.tool, t.zone);
        }
        icon(dl, t.icon, m_vmin + glm::vec2(0.5f * (r.a.x + r.b.x) - 17.0f * S, r.a.y + 10.0f * S), 34.0f * S,
             on ? t.col : withAlpha(t.col, 0.8f));
        text(dl, {0.5f * (r.a.x + r.b.x), r.b.y - 26.0f * S}, 14.0f, on ? kInk : kDim, t.label, on, 0.5f);
    }
    // The zone view, apart.
    {
        const float x = x0 + 12.0f * S + n * (bw + gap) + 8.0f * S;
        dl->AddLine(ImVec2(m_vmin.x + x - 7.0f * S, m_vmin.y + y0 + 8.0f * S), ImVec2(m_vmin.x + x - 7.0f * S, m_vmin.y + y0 + bh - 8.0f * S),
                    kEdge, 1.0f);
        const Rect r{{x, y0}, {x + bw, y0 + bh}};
        if (button(dl, r, "", m_zoneView, kInk, "Zonen anzeigen (Z)")) m_zoneView = !m_zoneView;
        icon(dl, 7, m_vmin + glm::vec2(0.5f * (r.a.x + r.b.x) - 17.0f * S, r.a.y + 10.0f * S), 34.0f * S,
             m_zoneView ? kInk : kDim);
        text(dl, {0.5f * (r.a.x + r.b.x), r.b.y - 26.0f * S}, 14.0f, m_zoneView ? kInk : kDim, "Zonen", m_zoneView, 0.5f);
    }
}

void Ui::drawHint(ImDrawList* dl, Scene& scene) {
    std::string s;
    char buf[200];
    switch (m_tool) {
        case Tool::Street:
            s = m_streetPts.empty() ? "Klicken: Stra\xc3\x9f" "e beginnen (rastet an Stra\xc3\x9f" "en ein)"
                                    : "Klicken: n\xc3\xa4" "chster Punkt  \xc2\xb7  Rechtsklick oder letzten Punkt erneut: bauen  \xc2\xb7  Esc: verwerfen";
            break;
        case Tool::Zone:
            std::snprintf(buf, sizeof buf, "%s: ziehen zont Grundst\xc3\xbc" "cke an den Stra\xc3\x9f" "en  \xc2\xb7  rechts: entzonen  \xc2\xb7  Pinsel [ ]  %.0f m",
                          zoneName(m_zone), m_brush);
            s = buf;
            break;
        case Tool::Unzone:
            std::snprintf(buf, sizeof buf, "Ziehen: leere Grundst\xc3\xbc" "cke entzonen  \xc2\xb7  Pinsel [ ]  %.0f m", m_brush);
            s = buf;
            break;
        case Tool::Demolish:
            s = "Klicken: Geb\xc3\xa4ude abrei\xc3\x9f" "en (kostet)  \xc2\xb7  Esc: fertig";
            break;
        case Tool::Info:
            s = "Klicken: Geb\xc3\xa4ude ansehen";
            break;
        default: break;
    }
    if (m_toastT > 0.0f && !m_toast.empty()) s = m_toast;
    if (s.empty()) return;
    (void)scene;
    const float S = m_S;
    const float w = textW(15.0f, s) + 32.0f * S;
    const float y = m_vsize.y - 78.0f * S - 34.0f * S - 12.0f * S - 46.0f * S;
    Rect r{{0.5f * (m_vsize.x - w), y}, {0.5f * (m_vsize.x + w), y + 32.0f * S}};
    panel(dl, r, 10.0f, 0.88f);
    text(dl, {0.5f * m_vsize.x, y + 7.0f * S}, 15.0f, m_toastT > 0.0f ? kAccent : kInk, s, false, 0.5f);
}

// --- A building's card --------------------------------------------------------------------------------

void Ui::drawCard(ImDrawList* dl, Scene& scene) {
    City& c = scene.city;
    const Plot* p = m_selected > 0 ? c.plot(m_selected) : nullptr;
    if (!p) { m_selected = -1; return; }
    const float S = m_S;
    const float W = 330.0f * S, H = 236.0f * S;
    const float x0 = m_vsize.x - W - 18.0f * S, y0 = 96.0f * S;
    panel(dl, {{x0, y0}, {x0 + W, y0 + H}}, 14.0f);
    const unsigned zc = zoneColor(p->zone);
    dl->AddRectFilled(ImVec2(m_vmin.x + x0, m_vmin.y + y0), ImVec2(m_vmin.x + x0 + 6.0f * S, m_vmin.y + y0 + H), zc,
                      14.0f * S, ImDrawFlags_RoundCornersLeft);
    // What it is.
    std::string title;
    if (p->lot.civic >= 0) title = civicTitle(p->lot.civic);
    else switch (p->zone) {
        case Zone::Low:        title = p->level <= 1 ? "Bungalow" : "Wohnhaus"; break;
        case Zone::High:       title = "Wohnblock"; break;
        case Zone::Commercial: title = "Gesch\xc3\xa4" "ftshaus"; break;
        case Zone::Industrial: title = "Gewerbehalle"; break;
        default:               title = "Geb\xc3\xa4ude"; break;
    }
    if (p->state == State::Zoned) title = std::string("Grundst\xc3\xbc" "ck (") + zoneName(p->zone) + ")";
    if (p->state == State::Site)  title = "Baustelle: " + title;
    float y = y0 + 14.0f * S;
    const float x = x0 + 22.0f * S;
    text(dl, {x, y}, 20.0f, kInk, title, true);
    y += 28.0f * S;
    text(dl, {x, y}, 14.0f, kDim, p->address.empty() ? std::string(p->real >= 0 ? "Bestand" : "Neubau") : p->address);
    y += 22.0f * S;
    // The zone chip.
    {
        const std::string z = zoneName(p->zone);
        const float w = textW(13.0f, z, true) + 18.0f * S;
        dl->AddRectFilled(ImVec2(m_vmin.x + x, m_vmin.y + y), ImVec2(m_vmin.x + x + w, m_vmin.y + y + 22.0f * S),
                          withAlpha(zc, 0.85f), 11.0f * S);
        text(dl, {x + 9.0f * S, y + 3.0f * S}, 13.0f, rgba(14, 18, 22), z, true);
        if (p->real >= 0 || p->state == State::Built) {
            char lv[48];
            if (p->zone == Zone::Low)  std::snprintf(lv, sizeof lv, "%d Geschoss%s", p->level, p->level == 1 ? "" : "e");
            else if (p->level > 1)     std::snprintf(lv, sizeof lv, "%d Geschosse", p->level);
            else lv[0] = 0;
            text(dl, {x + w + 10.0f * S, y + 3.0f * S}, 13.0f, kDim, lv);
        }
    }
    y += 34.0f * S;
    // Who lives or works there.
    {
        char buf[128];
        const int now = static_cast<int>(std::lround(p->capacity * p->occupancy));
        if (p->state == State::Site) {
            std::snprintf(buf, sizeof buf, "Fertig in %.0f%%", 100.0f * p->progress);
            text(dl, {x, y}, 15.0f, kInk, buf);
            const float bw = W - 44.0f * S;
            dl->AddRectFilled(ImVec2(m_vmin.x + x, m_vmin.y + y + 24.0f * S), ImVec2(m_vmin.x + x + bw, m_vmin.y + y + 32.0f * S),
                              rgba(255, 255, 255, 24), 4.0f * S);
            dl->AddRectFilled(ImVec2(m_vmin.x + x, m_vmin.y + y + 24.0f * S),
                              ImVec2(m_vmin.x + x + bw * p->progress, m_vmin.y + y + 32.0f * S), kAccent, 4.0f * S);
        } else if (p->state == State::Zoned) {
            text(dl, {x, y}, 15.0f, kDim, "Wartet auf Nachfrage");
        } else if (housing(p->zone)) {
            std::snprintf(buf, sizeof buf, "%d von %d Bewohnern", now, p->capacity);
            text(dl, {x, y}, 15.0f, kInk, buf);
            if (p->jobs > 0) {
                std::snprintf(buf, sizeof buf, "%d Arbeitspl\xc3\xa4tze im Haus", p->jobs);
                text(dl, {x, y + 22.0f * S}, 14.0f, kDim, buf);
            }
        } else {
            std::snprintf(buf, sizeof buf, "%d von %d Arbeitspl\xc3\xa4tzen besetzt", now, p->capacity);
            text(dl, {x, y}, 15.0f, kInk, buf);
        }
    }
    // Pull it down.
    const double cost = demolishCost(*p, scene.tuning);
    const std::string label = p->state == State::Zoned ? "Entzonen" : "Abrei\xc3\x9f" "en  " + euro(cost);
    const Rect r{{x0 + 18.0f * S, y0 + H - 50.0f * S}, {x0 + W - 18.0f * S, y0 + H - 14.0f * S}};
    dl->AddRectFilled(ImVec2(m_vmin.x + r.a.x, m_vmin.y + r.a.y), ImVec2(m_vmin.x + r.b.x, m_vmin.y + r.b.y),
                      withAlpha(kBad, 0.22f), 9.0f * S);
    if (button(dl, r, label.c_str(), false, kBad)) {
        if (scene.demolish(m_selected)) m_selected = -1;
        else { m_toast = "Nicht genug Geld zum Abrei\xc3\x9f" "en."; m_toastT = 3.0f; }
    }
    // Close.
    const Rect x1{{x0 + W - 38.0f * S, y0 + 10.0f * S}, {x0 + W - 12.0f * S, y0 + 36.0f * S}};
    if (button(dl, x1, "\xc3\x97", false, kInk)) m_selected = -1;
}

// --- The books -------------------------------------------------------------------------------------------

void Ui::drawBudget(ImDrawList* dl, Scene& scene) {
    City& c = scene.city;
    const float S = m_S;
    const float W = 420.0f * S, H = 452.0f * S;
    const float x0 = 0.5f * (m_vsize.x - 980.0f * S) + 220.0f * S, y0 = 90.0f * S;
    panel(dl, {{x0, y0}, {x0 + W, y0 + H}}, 14.0f, 0.93f);
    float y = y0 + 16.0f * S;
    const float x = x0 + 22.0f * S, xr = x0 + W - 22.0f * S;
    text(dl, {x, y}, 20.0f, kInk, "Haushalt", true);
    int d, m, yy;
    date(c.day, c.startYear, d, m, yy);
    text(dl, {xr, y + 4.0f * S}, 14.0f, kDim, "letzter Monat", false, 1.0f);
    y += 38.0f * S;
    const Books& b = c.lastMonth.income() > 0.0 ? c.lastMonth : c.month;
    auto row = [&](const char* name, double v, unsigned col) {
        text(dl, {x, y}, 15.0f, kDim, name);
        text(dl, {xr, y}, 15.0f, col, euro(v), false, 1.0f);
        y += 24.0f * S;
    };
    text(dl, {x, y}, 13.0f, kGood, "EINNAHMEN", true);
    y += 22.0f * S;
    row("Steuern Wohnen", b.taxR, kInk);
    row("Steuern Gewerbe", b.taxC, kInk);
    row("Steuern Industrie", b.taxI, kInk);
    y += 6.0f * S;
    text(dl, {x, y}, 13.0f, kBad, "AUSGABEN", true);
    y += 22.0f * S;
    row("Stra\xc3\x9f" "enunterhalt", b.roads, kInk);
    row("\xc3\x96" "ffentliche Geb\xc3\xa4ude", b.services, kInk);
    row("Bauen und Abrei\xc3\x9f" "en", b.works, kInk);
    dl->AddLine(ImVec2(m_vmin.x + x, m_vmin.y + y + 2.0f * S), ImVec2(m_vmin.x + xr, m_vmin.y + y + 2.0f * S), kEdge, 1.0f);
    y += 10.0f * S;
    text(dl, {x, y}, 16.0f, kInk, "Saldo", true);
    text(dl, {xr, y}, 16.0f, b.net() >= 0.0 ? kGood : kBad, signedEuro(b.net()), true, 1.0f);
    y += 38.0f * S;
    // The taxes, a point at a time.
    text(dl, {x, y}, 13.0f, kAccent, "STEUERS\xc3\x84TZE", true);
    y += 24.0f * S;
    float* rates[3] = {&c.taxR, &c.taxC, &c.taxI};
    const char* names[3] = {"Wohnen", "Gewerbe", "Industrie"};
    const Zone zs[3] = {Zone::Low, Zone::Commercial, Zone::Industrial};
    for (int i = 0; i < 3; ++i) {
        dl->AddCircleFilled(ImVec2(m_vmin.x + x + 6.0f * S, m_vmin.y + y + 10.0f * S), 5.0f * S, zoneColor(zs[i]));
        text(dl, {x + 18.0f * S, y}, 15.0f, kInk, names[i]);
        char buf[16];
        std::snprintf(buf, sizeof buf, "%.0f %%", *rates[i]);
        const float bx = xr - 120.0f * S;
        if (button(dl, {{bx, y - 4.0f * S}, {bx + 30.0f * S, y + 24.0f * S}}, "\xe2\x88\x92", false, kInk))
            *rates[i] = std::max(*rates[i] - 1.0f, 0.0f);
        text(dl, {bx + 60.0f * S, y}, 15.0f, kInk, buf, true, 0.5f);
        if (button(dl, {{bx + 90.0f * S, y - 4.0f * S}, {bx + 120.0f * S, y + 24.0f * S}}, "+", false, kInk))
            *rates[i] = std::min(*rates[i] + 1.0f, 25.0f);
        y += 32.0f * S;
    }
    // Start over.
    y += 6.0f * S;
    const Rect again{{x, y}, {xr, y + 32.0f * S}};
    if (!m_confirmRestart) {
        if (button(dl, again, "Neu beginnen", false, kBad)) m_confirmRestart = true;
    } else {
        const Rect yes{{x, y}, {0.5f * (x + xr) - 4.0f * S, y + 32.0f * S}};
        const Rect no{{0.5f * (x + xr) + 4.0f * S, y}, {xr, y + 32.0f * S}};
        dl->AddRectFilled(ImVec2(m_vmin.x + yes.a.x, m_vmin.y + yes.a.y), ImVec2(m_vmin.x + yes.b.x, m_vmin.y + yes.b.y),
                          withAlpha(kBad, 0.35f), 9.0f * S);
        if (button(dl, yes, "Ja, alles verwerfen", false, kBad)) {
            m_confirmRestart = false;
            m_budget = false;
            m_restartRequested = true;
        }
        if (button(dl, no, "Abbrechen", false, kInk)) m_confirmRestart = false;
    }
}

// --- The news -----------------------------------------------------------------------------------------------

void Ui::drawNews(ImDrawList* dl, Scene& scene, double dt) {
    (void)dt;
    const City& c = scene.city;
    if (c.news.empty()) return;
    const float S = m_S;
    // The last few, the newest at the bottom; old ones fade.
    const int show = 4;
    const int first = std::max(0, static_cast<int>(c.news.size()) - show);
    float y = m_vsize.y - 78.0f * S - 34.0f * S - 12.0f * S - 20.0f * S - (static_cast<int>(c.news.size()) - first) * 30.0f * S;
    const float x = 18.0f * S;
    for (int i = first; i < static_cast<int>(c.news.size()); ++i) {
        const News& n = c.news[static_cast<std::size_t>(i)];
        const int age = c.day - n.day;
        const float a = glm::clamp(1.0f - (age - 20) / 25.0f, 0.25f, 1.0f);
        int d, m, yy;
        date(n.day, c.startYear, d, m, yy);
        char when[16];
        std::snprintf(when, sizeof when, "%02d.%02d.", d, m);
        const std::string s = n.text;
        const float w = textW(14.0f, s) + 74.0f * S;
        Rect r{{x, y}, {x + w, y + 26.0f * S}};
        panel(dl, r, 8.0f, 0.72f * a);
        const unsigned dot = n.tone > 0 ? kGood : n.tone < 0 ? kBad : kAccent;
        dl->AddCircleFilled(ImVec2(m_vmin.x + x + 11.0f * S, m_vmin.y + y + 13.0f * S), 4.0f * S, withAlpha(dot, a));
        text(dl, {x + 22.0f * S, y + 5.0f * S}, 13.0f, withAlpha(kDim, a), when);
        text(dl, {x + 66.0f * S, y + 4.0f * S}, 14.0f, withAlpha(kInk, a), s);
        y += 30.0f * S;
    }
}

} // namespace citygame
