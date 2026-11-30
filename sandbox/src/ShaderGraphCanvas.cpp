#include "ShaderGraphCanvas.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>

#include "UiStyle.hpp"

namespace sg = shadergraph;
using customshader::Kind;

namespace {

// Metrics in graph units (pixels at zoom 1).
constexpr float kNodeW   = 176.0f;
constexpr float kHeaderH = 24.0f;
constexpr float kRowH    = 21.0f;
constexpr float kPinR    = 5.0f;
constexpr float kGrid    = 24.0f;

// The graph JSON last copied, for paste (shared by every canvas: copy in one
// shader, paste into another).
std::string g_clipboard;

ImU32 typeColour(sg::Type t, int alpha = 255) {
    switch (t) {
        case sg::Type::Float:   return IM_COL32(168, 168, 172, alpha);
        case sg::Type::Vec2:    return IM_COL32(110, 205, 125, alpha);
        case sg::Type::Vec3:    return IM_COL32(238, 205, 80, alpha);
        case sg::Type::Vec4:    return IM_COL32(205, 125, 235, alpha);
        case sg::Type::Texture: return IM_COL32(235, 105, 95, alpha);
        case sg::Type::Any:     return IM_COL32(220, 220, 225, alpha);
    }
    return IM_COL32(200, 200, 200, alpha);
}

ImU32 categoryColour(const char* cat) {
    static const std::map<std::string, ImU32> c = {
        {"Input", IM_COL32(52, 98, 150, 255)},     {"Value", IM_COL32(78, 80, 92, 255)},
        {"Parameter", IM_COL32(150, 92, 38, 255)}, {"Math", IM_COL32(58, 112, 84, 255)},
        {"Vector", IM_COL32(70, 92, 128, 255)},    {"Texture", IM_COL32(146, 56, 56, 255)},
        {"Procedural", IM_COL32(104, 74, 146, 255)}, {"UV", IM_COL32(48, 124, 126, 255)},
        {"Colour", IM_COL32(150, 108, 36, 255)},   {"Effect", IM_COL32(136, 64, 108, 255)},
        {"Output", IM_COL32(32, 34, 40, 255)},     {"Other", IM_COL32(86, 84, 54, 255)},
    };
    const auto it = c.find(cat);
    return it == c.end() ? IM_COL32(80, 80, 80, 255) : it->second;
}

float dist2(ImVec2 a, ImVec2 b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); }

std::string fmtNumber(float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.3g", static_cast<double>(v));
    return b;
}

// How an unwired input's value reads on the node.
std::string valueText(const sg::PinDef& p, const glm::vec4& v, Kind kind, sg::Type resolved) {
    const char* e = kind == Kind::Surface ? p.defSurface : p.defPost;
    if (e) {
        const std::string x = e;
        if (x.find("uv") != std::string::npos) return kind == Kind::Surface ? "mesh UV" : "screen UV";
        if (x.find("position") != std::string::npos) return "world";
        return "screen";
    }
    switch (resolved) {
        case sg::Type::Float: return fmtNumber(v.x);
        case sg::Type::Vec2:  return fmtNumber(v.x) + ", " + fmtNumber(v.y);
        case sg::Type::Vec3:  return fmtNumber(v.x) + ", " + fmtNumber(v.y) + ", " + fmtNumber(v.z);
        case sg::Type::Vec4:  return fmtNumber(v.x) + ", " + fmtNumber(v.y) + ", " + fmtNumber(v.z) + ", " + fmtNumber(v.w);
        default:              return "";
    }
}

bool forKind(const sg::NodeDef& d, Kind k) { return k == Kind::Surface ? d.forSurface : d.forPost; }

} // namespace

ImVec2 ShaderGraphCanvas::toScreen(glm::vec2 p) const {
    return ImVec2(m_origin.x + (p.x + m_pan.x) * m_zoom, m_origin.y + (p.y + m_pan.y) * m_zoom);
}
glm::vec2 ShaderGraphCanvas::toGraph(ImVec2 p) const {
    return glm::vec2((p.x - m_origin.x) / m_zoom - m_pan.x, (p.y - m_origin.y) / m_zoom - m_pan.y);
}

bool ShaderGraphCanvas::selected(int id) const {
    return std::find(m_sel.begin(), m_sel.end(), id) != m_sel.end();
}

ShaderGraphCanvas::Layout ShaderGraphCanvas::layoutOf(const sg::Graph& g, const sg::Node& n) const {
    Layout l;
    const sg::NodeDef* d = sg::find(n.type);
    const int ins  = d ? static_cast<int>(d->ins.size()) : 0;
    const int outs = d ? static_cast<int>(d->outs.size()) : 0;
    // Outputs on the top rows, inputs under them (Blender's order): an input's
    // value and an output's name never share a row.
    int rows = ins + outs;
    // A constant or a parameter shows its value on a row of its own.
    if (d && d->ins.empty() && !d->outs.empty() && !d->isOutput) rows += 1;
    float h = kHeaderH + rows * kRowH + 8.0f;
    float w = kNodeW;
    if (n.type == "comment") {
        int lines = 1;
        for (char c : n.note) lines += c == '\n';
        h = kHeaderH + 8.0f + lines * kRowH;
        w = 220.0f;
    }
    l.min = toScreen(n.pos);
    l.max = ImVec2(l.min.x + w * m_zoom, l.min.y + h * m_zoom);
    l.row = kRowH * m_zoom;
    for (int o = 0; o < outs; ++o)
        l.out.push_back(ImVec2(l.max.x, l.min.y + (kHeaderH + (o + 0.5f) * kRowH) * m_zoom));
    for (int i = 0; i < ins; ++i)
        l.in.push_back(ImVec2(l.min.x, l.min.y + (kHeaderH + (outs + i + 0.5f) * kRowH) * m_zoom));
    (void)g;
    return l;
}

ImVec2 ShaderGraphCanvas::pinPos(const sg::Graph& g, int node, int pin, bool output) const {
    const sg::Node* n = g.node(node);
    if (!n) return ImVec2(0, 0);
    const Layout l = layoutOf(g, *n);
    const std::vector<ImVec2>& pins = output ? l.out : l.in;
    return pin >= 0 && pin < static_cast<int>(pins.size()) ? pins[static_cast<std::size_t>(pin)] : ImVec2(0, 0);
}

ImVec2 ShaderGraphCanvas::headerPos(const sg::Graph& g, int node) const {
    const sg::Node* n = g.node(node);
    if (!n) return ImVec2(0, 0);
    const Layout l = layoutOf(g, *n);
    return ImVec2((l.min.x + l.max.x) * 0.5f, l.min.y + kHeaderH * 0.5f * m_zoom);
}

void ShaderGraphCanvas::frame(const sg::Graph& g, bool selectedOnly) {
    glm::vec2 lo(1e9f), hi(-1e9f);
    bool any = false;
    for (const sg::Node& n : g.nodes) {
        if (selectedOnly && !selected(n.id)) continue;
        lo = glm::min(lo, n.pos);
        hi = glm::max(hi, n.pos + glm::vec2(kNodeW, kHeaderH + 6 * kRowH));
        any = true;
    }
    if (!any) { m_pan = glm::vec2(40.0f); m_zoom = 1.0f; return; }
    const glm::vec2 size = hi - lo + glm::vec2(80.0f);
    m_zoom = std::clamp(std::min(m_size.x / size.x, m_size.y / size.y), 0.3f, 1.25f);
    const glm::vec2 centre = (lo + hi) * 0.5f;
    m_pan = glm::vec2(m_size.x, m_size.y) * 0.5f / m_zoom - centre;
}

void ShaderGraphCanvas::arrange(sg::Graph& g, Kind kind) {
    // Columns by the longest path to the output; what reaches nothing at the far left.
    std::map<int, int> depth;
    const sg::Node* out = g.output(kind);
    std::function<void(int, int)> walk = [&](int id, int d) {
        if (d > 64) return;
        if (depth.count(id) && depth[id] >= d) return;
        depth[id] = d;
        for (const sg::Link& l : g.links) if (l.toNode == id) walk(l.fromNode, d + 1);
    };
    if (out) walk(out->id, 0);
    int maxDepth = 0;
    for (auto& [id, d] : depth) maxDepth = std::max(maxDepth, d);
    std::map<int, float> columnY;
    for (sg::Node& n : g.nodes) {
        const int d = depth.count(n.id) ? depth[n.id] : maxDepth + 1;
        const float x = static_cast<float>(maxDepth + 1 - d) * (kNodeW + 70.0f);
        float& y = columnY[d];
        n.pos = glm::vec2(x, y);
        const Layout l = layoutOf(g, n);
        y += (l.max.y - l.min.y) / m_zoom + 26.0f;
    }
    // Each column centred on the tallest.
    float tallest = 0.0f;
    for (auto& [d, y] : columnY) tallest = std::max(tallest, y);
    for (sg::Node& n : g.nodes) {
        const int d = depth.count(n.id) ? depth[n.id] : maxDepth + 1;
        n.pos.y += (tallest - columnY[d]) * 0.5f;
    }
    m_frameRequest = 1;
}

void ShaderGraphCanvas::deleteSelection(sg::Graph& g) {
    for (int id : m_sel) g.remove(id);
    m_sel.clear();
}

void ShaderGraphCanvas::copySelection(const sg::Graph& g) {
    sg::Graph part;
    for (const sg::Node& n : g.nodes) if (selected(n.id)) part.nodes.push_back(n);
    for (const sg::Link& l : g.links)
        if (selected(l.fromNode) && selected(l.toNode)) part.links.push_back(l);
    part.nextId = g.nextId;
    g_clipboard = sg::toJson(part).dump();
}

void ShaderGraphCanvas::paste(sg::Graph& g, glm::vec2 at) {
    if (g_clipboard.empty()) return;
    sg::Graph part;
    try {
        if (!sg::fromJson(nlohmann::json::parse(g_clipboard), part)) return;
    } catch (...) { return; }
    if (part.nodes.empty()) return;
    glm::vec2 lo(1e9f);
    for (const sg::Node& n : part.nodes) lo = glm::min(lo, n.pos);
    std::map<int, int> remap;
    m_sel.clear();
    for (sg::Node n : part.nodes) {
        // Outputs are one per graph: a pasted one is left behind.
        if (const sg::NodeDef* d = sg::find(n.type); d && d->isOutput && g.output(
                n.type == "surface_output" ? Kind::Surface : Kind::Post))
            continue;
        const int id = g.nextId++;
        remap[n.id] = id;
        n.id  = id;
        n.pos = n.pos - lo + at;
        g.nodes.push_back(n);
        m_sel.push_back(id);
    }
    for (sg::Link l : part.links) {
        if (!remap.count(l.fromNode) || !remap.count(l.toNode)) continue;
        g.connect(remap[l.fromNode], l.fromPin, remap[l.toNode], l.toPin);
    }
}

void ShaderGraphCanvas::duplicateSelection(sg::Graph& g, glm::vec2 offset) {
    if (m_sel.empty()) return;
    glm::vec2 lo(1e9f);
    for (const sg::Node& n : g.nodes) if (selected(n.id)) lo = glm::min(lo, n.pos);
    copySelection(g);
    paste(g, lo + offset);
}

ShaderGraphCanvas::Result ShaderGraphCanvas::draw(sg::Graph& g, Kind kind, int errorNode,
                                                  const std::string& errorText) {
    Result r;
    ImGuiIO& io = ImGui::GetIO();
    ImGui::BeginChild("##sgcanvas", ImVec2(0, 0), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                          ImGuiWindowFlags_NoMove);
    m_origin = ImGui::GetCursorScreenPos();
    m_size   = ImGui::GetContentRegionAvail();
    if (m_size.x < 50.0f || m_size.y < 50.0f) { ImGui::EndChild(); return r; }
    if (m_frameRequest > 0) { frame(g, false); --m_frameRequest; }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 cmax(m_origin.x + m_size.x, m_origin.y + m_size.y);
    dl->AddRectFilled(m_origin, cmax, IM_COL32(24, 25, 29, 255));
    // The grid, fainter every fourth line apart.
    {
        const float step = kGrid * m_zoom;
        if (step > 6.0f) {
            const float ox = std::fmod(m_pan.x * m_zoom, step), oy = std::fmod(m_pan.y * m_zoom, step);
            int i = static_cast<int>(std::floor(-m_pan.x / kGrid));
            for (float x = m_origin.x + ox; x < cmax.x; x += step, ++i)
                dl->AddLine(ImVec2(x, m_origin.y), ImVec2(x, cmax.y),
                            (i % 4 == 0) ? IM_COL32(48, 50, 58, 255) : IM_COL32(34, 35, 41, 255));
            int j = static_cast<int>(std::floor(-m_pan.y / kGrid));
            for (float y = m_origin.y + oy; y < cmax.y; y += step, ++j)
                dl->AddLine(ImVec2(m_origin.x, y), ImVec2(cmax.x, y),
                            (j % 4 == 0) ? IM_COL32(48, 50, 58, 255) : IM_COL32(34, 35, 41, 255));
        }
    }

    // The whole canvas is one button underneath the nodes, so clicks on empty
    // space have somewhere to go.
    ImGui::SetCursorScreenPos(m_origin);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##canvasbg", m_size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool bgHovered = ImGui::IsItemHovered();
    // Allowed while an item is active: the background button above becomes the
    // active item the moment it is pressed, and without the flag the very
    // press that starts every gesture would not count as over the canvas.
    const bool canvasHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                                                      ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                               io.MousePos.x >= m_origin.x && io.MousePos.y >= m_origin.y &&
                               io.MousePos.x < cmax.x && io.MousePos.y < cmax.y;
    const ImVec2 mouse = io.MousePos;

    // Zoom about the pointer.
    if (canvasHovered && io.MouseWheel != 0.0f && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        const glm::vec2 before = toGraph(mouse);
        m_zoom = std::clamp(m_zoom * std::pow(1.15f, io.MouseWheel), 0.25f, 2.5f);
        const glm::vec2 after = toGraph(mouse);
        m_pan += after - before;
    }

    dl->PushClipRect(m_origin, cmax, true);
    ImFont* font = ImGui::GetFont();
    const float fs = ImGui::GetFontSize() * m_zoom;

    // Layouts, and what the pointer is over.
    std::map<int, Layout> lay;
    for (const sg::Node& n : g.nodes) lay[n.id] = layoutOf(g, n);
    int hoverNode = 0, hoverIn = -1, hoverOut = -1, hoverInNode = 0, hoverOutNode = 0;
    const float pinHit = std::max(9.0f * m_zoom, 6.0f);
    for (auto it = g.nodes.rbegin(); it != g.nodes.rend(); ++it) {
        const Layout& l = lay[it->id];
        for (std::size_t i = 0; i < l.in.size(); ++i)
            if (dist2(mouse, l.in[i]) < pinHit * pinHit) { hoverIn = static_cast<int>(i); hoverInNode = it->id; }
        for (std::size_t o = 0; o < l.out.size(); ++o)
            if (dist2(mouse, l.out[o]) < pinHit * pinHit) { hoverOut = static_cast<int>(o); hoverOutNode = it->id; }
        if (!hoverNode && mouse.x >= l.min.x && mouse.x <= l.max.x && mouse.y >= l.min.y && mouse.y <= l.max.y)
            hoverNode = it->id;
        if (hoverInNode || hoverOutNode) break;
    }
    if (!canvasHovered) { hoverNode = 0; hoverInNode = hoverOutNode = 0; hoverIn = hoverOut = -1; }

    // --- Wires ------------------------------------------------------------------------
    auto wire = [&](ImVec2 a, ImVec2 b, ImU32 col, float thick) {
        const float dx = std::max(std::abs(b.x - a.x) * 0.5f, 40.0f * m_zoom);
        dl->AddBezierCubic(a, ImVec2(a.x + dx, a.y), ImVec2(b.x - dx, b.y), b, col, thick);
    };
    for (const sg::Link& l : g.links) {
        const sg::Node* a = g.node(l.fromNode);
        const sg::Node* b = g.node(l.toNode);
        if (!a || !b) continue;
        const Layout& la = lay[a->id];
        const Layout& lb = lay[b->id];
        if (l.fromPin >= static_cast<int>(la.out.size()) || l.toPin >= static_cast<int>(lb.in.size())) continue;
        const bool hot = selected(a->id) || selected(b->id);
        wire(la.out[static_cast<std::size_t>(l.fromPin)], lb.in[static_cast<std::size_t>(l.toPin)],
             typeColour(sg::outputType(g, *a, l.fromPin), hot ? 255 : 170), (hot ? 3.0f : 2.2f) * std::max(m_zoom, 0.6f));
    }

    // --- Nodes ------------------------------------------------------------------------
    const ImVec2 pad(6.0f * m_zoom, 3.0f * m_zoom);
    for (const sg::Node& n : g.nodes) {
        const sg::NodeDef* d = sg::find(n.type);
        if (!d) continue;
        const Layout& l = lay[n.id];
        const float rnd = 6.0f * m_zoom;
        const bool usable = forKind(*d, kind);
        dl->AddRectFilled(ImVec2(l.min.x + 3, l.min.y + 4), ImVec2(l.max.x + 3, l.max.y + 4),
                          IM_COL32(0, 0, 0, 90), rnd);
        dl->AddRectFilled(l.min, l.max, n.type == "comment" ? IM_COL32(58, 56, 40, 235) : IM_COL32(40, 42, 50, 245), rnd);
        dl->AddRectFilled(l.min, ImVec2(l.max.x, l.min.y + kHeaderH * m_zoom),
                          usable ? categoryColour(d->category) : IM_COL32(90, 40, 40, 255), rnd,
                          ImDrawFlags_RoundCornersTop);
        std::string title = d->title;
        if (d->isParameter && !n.name.empty()) title = n.label.empty() ? n.name : n.label;
        dl->AddText(font, fs, ImVec2(l.min.x + pad.x * 1.5f, l.min.y + (kHeaderH * m_zoom - fs) * 0.5f),
                    IM_COL32(240, 240, 245, 255), title.c_str());
        if (d->isParameter) {
            const char* tag = "param";
            const ImVec2 ts = font->CalcTextSizeA(fs * 0.8f, FLT_MAX, 0.0f, tag);
            dl->AddText(font, fs * 0.8f, ImVec2(l.max.x - ts.x - pad.x * 1.5f, l.min.y + (kHeaderH * m_zoom - fs * 0.8f) * 0.5f),
                        IM_COL32(255, 220, 170, 200), tag);
        }
        // Inputs: pin, name, and the value while unwired.
        for (std::size_t i = 0; i < l.in.size(); ++i) {
            const sg::PinDef& p = d->ins[i];
            const bool wired = g.linkInto(n.id, static_cast<int>(i)) != nullptr;
            sg::Gen gen(g, kind, customshader::PostStage::Hdr);
            const sg::Type t = gen.inType(n, static_cast<int>(i));
            const ImVec2 c = l.in[i];
            const bool hot = hoverInNode == n.id && hoverIn == static_cast<int>(i);
            if (wired) dl->AddCircleFilled(c, kPinR * m_zoom * (hot ? 1.35f : 1.0f), typeColour(t));
            else dl->AddCircle(c, kPinR * m_zoom * (hot ? 1.35f : 1.0f), typeColour(t), 0, 2.0f * m_zoom);
            dl->AddText(font, fs, ImVec2(c.x + 10.0f * m_zoom, c.y - fs * 0.5f), IM_COL32(210, 212, 220, 255), p.name);
            if (!wired && t != sg::Type::Texture && !(d->isOutput)) {
                const std::string v = valueText(p, i < n.values.size() ? n.values[i] : glm::vec4(0), kind, t);
                const ImVec2 ts = font->CalcTextSizeA(fs * 0.9f, FLT_MAX, 0.0f, v.c_str());
                const ImVec2 v0(l.max.x - ts.x - 10.0f * m_zoom, c.y - fs * 0.45f);
                const bool fixedDefault = (kind == Kind::Surface ? p.defSurface : p.defPost) != nullptr;
                const bool isColour = std::strcmp(p.name, "Colour") == 0 && t == sg::Type::Vec3;
                if (isColour) {
                    const glm::vec4 cv = i < n.values.size() ? n.values[i] : glm::vec4(1);
                    dl->AddRectFilled(ImVec2(l.max.x - 34.0f * m_zoom, c.y - 6.0f * m_zoom),
                                      ImVec2(l.max.x - 10.0f * m_zoom, c.y + 6.0f * m_zoom),
                                      ImGui::ColorConvertFloat4ToU32(ImVec4(cv.x, cv.y, cv.z, 1.0f)), 2.0f);
                } else {
                    dl->AddText(font, fs * 0.9f, v0, fixedDefault ? IM_COL32(120, 124, 136, 255)
                                                                   : IM_COL32(150, 190, 235, 255), v.c_str());
                }
            }
        }
        // Outputs.
        for (std::size_t o = 0; o < l.out.size(); ++o) {
            const sg::Type t = sg::outputType(g, n, static_cast<int>(o));
            const ImVec2 c = l.out[o];
            const bool hot = hoverOutNode == n.id && hoverOut == static_cast<int>(o);
            bool used = false;
            for (const sg::Link& k : g.links) if (k.fromNode == n.id && k.fromPin == static_cast<int>(o)) used = true;
            if (used) dl->AddCircleFilled(c, kPinR * m_zoom * (hot ? 1.35f : 1.0f), typeColour(t));
            else dl->AddCircle(c, kPinR * m_zoom * (hot ? 1.35f : 1.0f), typeColour(t), 0, 2.0f * m_zoom);
            const char* name = d->outs[o].name;
            const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, name);
            dl->AddText(font, fs, ImVec2(c.x - ts.x - 10.0f * m_zoom, c.y - fs * 0.5f), IM_COL32(210, 212, 220, 255), name);
        }
        // A constant's or a parameter's own value.
        if (d->ins.empty() && !d->outs.empty() && !n.values.empty() && n.type != "comment") {
            const float y = l.min.y + (kHeaderH + (static_cast<float>(l.out.size() + l.in.size()) + 0.15f) * kRowH) * m_zoom;
            if (d->isColour) {
                dl->AddRectFilled(ImVec2(l.min.x + 10 * m_zoom, y), ImVec2(l.max.x - 10 * m_zoom, y + 14 * m_zoom),
                                  ImGui::ColorConvertFloat4ToU32(ImVec4(n.values[0].x, n.values[0].y, n.values[0].z, 1.0f)),
                                  3.0f * m_zoom);
            } else if (d->outs[0].type != sg::Type::Texture) {
                const std::string v = d->isParameter ? (n.name + " = " + valueText({"", d->outs[0].type}, n.values[0], kind, d->outs[0].type))
                                                     : valueText({"", d->outs[0].type}, n.values[0], kind, d->outs[0].type);
                dl->AddText(font, fs * 0.9f, ImVec2(l.min.x + 10 * m_zoom, y), IM_COL32(150, 190, 235, 255), v.c_str());
            } else {
                dl->AddText(font, fs * 0.9f, ImVec2(l.min.x + 10 * m_zoom, y), IM_COL32(150, 190, 235, 255), n.name.c_str());
            }
        }
        if (n.type == "comment")
            dl->AddText(font, fs, ImVec2(l.min.x + pad.x * 1.5f, l.min.y + (kHeaderH + 4.0f) * m_zoom),
                        IM_COL32(235, 230, 190, 255), n.note.c_str());
        // Outline: selected, in error, or not for this kind.
        if (n.id == errorNode)
            dl->AddRect(ImVec2(l.min.x - 2, l.min.y - 2), ImVec2(l.max.x + 2, l.max.y + 2), IM_COL32(255, 80, 70, 255), rnd, 0, 2.5f);
        else if (selected(n.id))
            dl->AddRect(ImVec2(l.min.x - 1, l.min.y - 1), ImVec2(l.max.x + 1, l.max.y + 1), IM_COL32(255, 200, 90, 255), rnd, 0, 2.0f);
        else if (hoverNode == n.id)
            dl->AddRect(l.min, l.max, IM_COL32(120, 125, 140, 255), rnd, 0, 1.0f);
    }

    // The wire being drawn.
    if (m_drag == Drag::Wire || m_wireClickMode) {
        if (const sg::Node* wn = g.node(m_wireNode)) {
            const Layout& l = lay[wn->id];
            const bool okPin = m_wireFromOutput ? m_wirePin < static_cast<int>(l.out.size())
                                                : m_wirePin < static_cast<int>(l.in.size());
            if (okPin) {
                const ImVec2 a = m_wireFromOutput ? l.out[static_cast<std::size_t>(m_wirePin)] : mouse;
                const ImVec2 b = m_wireFromOutput ? mouse : l.in[static_cast<std::size_t>(m_wirePin)];
                const sg::Type t = m_wireFromOutput ? sg::outputType(g, *wn, m_wirePin)
                                                    : sg::Gen(g, kind, customshader::PostStage::Hdr).inType(*wn, m_wirePin);
                wire(a, b, typeColour(t), 2.5f * std::max(m_zoom, 0.6f));
            }
        } else {
            m_drag = Drag::None;
            m_wireClickMode = false;
        }
    }
    // The selection box.
    if (m_drag == Drag::Box) {
        dl->AddRectFilled(m_dragStart, mouse, IM_COL32(255, 200, 90, 30));
        dl->AddRect(m_dragStart, mouse, IM_COL32(255, 200, 90, 160));
    }
    dl->PopClipRect();

    // --- Input -----------------------------------------------------------------------------
    const bool noPopup = !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    auto tryConnect = [&](int outNode, int outPin, int inNode, int inPin) {
        std::string why;
        if (g.connect(outNode, outPin, inNode, inPin, &why)) {
            r.changed = r.committed = true;
        } else {
            m_status = why;
            m_statusUntil = ImGui::GetTime() + 2.5;
        }
    };
    if (canvasHovered && noPopup) {
        // Press on a pin: a wire starts (from an input with a wire in it, that
        // wire comes off it and is carried).
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (m_wireClickMode) {
                // The second click of a two-click wire.
                if (m_wireFromOutput && hoverInNode) tryConnect(m_wireNode, m_wirePin, hoverInNode, hoverIn);
                else if (!m_wireFromOutput && hoverOutNode) tryConnect(hoverOutNode, hoverOut, m_wireNode, m_wirePin);
                else if (!hoverNode) {
                    // Into empty space: the add menu, the new node wired up.
                    m_addAt = toGraph(mouse);
                    m_addWireNode = m_wireNode; m_addWirePin = m_wirePin; m_addWireFromOutput = m_wireFromOutput;
                    m_search[0] = '\0'; m_searchFocus = true;
                    ImGui::OpenPopup("##sgadd");
                }
                m_wireClickMode = false;
            } else if (hoverOutNode) {
                m_drag = Drag::Wire;
                m_wireNode = hoverOutNode; m_wirePin = hoverOut; m_wireFromOutput = true;
                m_dragStart = mouse;
            } else if (hoverInNode) {
                if (const sg::Link* l = g.linkInto(hoverInNode, hoverIn)) {
                    // Pick the wire up by its end.
                    m_drag = Drag::Wire;
                    m_wireNode = l->fromNode; m_wirePin = l->fromPin; m_wireFromOutput = true;
                    g.disconnect(hoverInNode, hoverIn);
                    r.changed = true;
                } else {
                    m_drag = Drag::Wire;
                    m_wireNode = hoverInNode; m_wirePin = hoverIn; m_wireFromOutput = false;
                }
                m_dragStart = mouse;
            } else if (hoverNode) {
                if (io.KeyShift || io.KeyCtrl) {
                    if (selected(hoverNode)) m_sel.erase(std::find(m_sel.begin(), m_sel.end(), hoverNode));
                    else m_sel.push_back(hoverNode);
                } else if (!selected(hoverNode)) {
                    m_sel = {hoverNode};
                }
                m_drag = Drag::Move;
                m_dragStart = mouse;
                m_dragMoved = false;
                m_moveFrom.clear();
                for (int id : m_sel)
                    if (const sg::Node* n = g.node(id)) m_moveFrom.push_back(n->pos);
                // Click a value on a node: edit it in a small popup.
                const Layout& l = lay[hoverNode];
                if (sg::Node* n = g.node(hoverNode)) {
                    const sg::NodeDef* d = sg::find(n->type);
                    for (std::size_t i = 0; d && i < l.in.size(); ++i) {
                        if (std::abs(mouse.y - l.in[i].y) < l.row * 0.5f && mouse.x > (l.min.x + l.max.x) * 0.5f &&
                            !g.linkInto(n->id, static_cast<int>(i)) && d->ins[i].type != sg::Type::Texture &&
                            !(kind == Kind::Surface ? d->ins[i].defSurface : d->ins[i].defPost) && !d->isOutput) {
                            m_valueNode = n->id; m_valuePin = static_cast<int>(i);
                            ImGui::OpenPopup("##sgvalue");
                            m_drag = Drag::None;
                        }
                    }
                    if (d && d->ins.empty() && !d->outs.empty() && n->type != "comment" &&
                        d->outs[0].type != sg::Type::Texture &&
                        mouse.y > l.min.y + (kHeaderH + static_cast<float>(l.out.size() + l.in.size()) * kRowH) * m_zoom) {
                        m_valueNode = n->id; m_valuePin = 0;
                        ImGui::OpenPopup("##sgvalue");
                        m_drag = Drag::None;
                    }
                }
            } else if (bgHovered) {
                if (!io.KeyShift && !io.KeyCtrl) m_sel.clear();
                m_drag = ImGui::IsKeyDown(ImGuiKey_Space) ? Drag::Pan : Drag::Box;
                m_dragStart = mouse;
            }
        }
        if ((ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) && m_drag == Drag::None) {
            m_drag = Drag::Pan;
            m_dragStart = mouse;
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && m_drag == Drag::None) {
            m_dragStart = mouse;
            m_dragMoved = false;
            m_drag = Drag::Pan;   // a drag pans; a click (below) opens a menu
        }
    }
    // Drags in progress.
    const ImVec2 delta = io.MouseDelta;
    if (m_drag == Drag::Pan) {
        m_pan += glm::vec2(delta.x, delta.y) / m_zoom;
        if (dist2(mouse, m_dragStart) > 16.0f) m_dragMoved = true;
        const bool released = !ImGui::IsMouseDown(ImGuiMouseButton_Middle) &&
                              !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
                              !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (released) {
            // A right click that did not pan: the menu of what it was on.
            if (!m_dragMoved && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                if (hoverNode) {
                    m_menuNode = hoverNode;
                    if (!selected(hoverNode)) m_sel = {hoverNode};
                    ImGui::OpenPopup("##sgnode");
                } else {
                    m_addAt = toGraph(mouse);
                    m_addWireNode = 0;
                    m_search[0] = '\0'; m_searchFocus = true;
                    ImGui::OpenPopup("##sgadd");
                }
            }
            m_drag = Drag::None;
        }
    } else if (m_drag == Drag::Move) {
        const glm::vec2 d = glm::vec2(mouse.x - m_dragStart.x, mouse.y - m_dragStart.y) / m_zoom;
        if (glm::length(d) > 2.0f) m_dragMoved = true;
        if (m_dragMoved)
            for (std::size_t k = 0; k < m_sel.size() && k < m_moveFrom.size(); ++k)
                if (sg::Node* n = g.node(m_sel[k])) n->pos = m_moveFrom[k] + d;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (m_dragMoved) {
                // Onto the grid on release: tidy without asking for a steady hand.
                for (int id : m_sel)
                    if (sg::Node* n = g.node(id)) n->pos = glm::round(n->pos / (kGrid * 0.5f)) * (kGrid * 0.5f);
                r.committed = true;
            }
            m_drag = Drag::None;
        }
    } else if (m_drag == Drag::Box) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const ImVec2 a(std::min(m_dragStart.x, mouse.x), std::min(m_dragStart.y, mouse.y));
            const ImVec2 b(std::max(m_dragStart.x, mouse.x), std::max(m_dragStart.y, mouse.y));
            if (dist2(a, b) > 9.0f)
                for (const sg::Node& n : g.nodes) {
                    const Layout& l = lay[n.id];
                    if (l.max.x >= a.x && l.min.x <= b.x && l.max.y >= a.y && l.min.y <= b.y && !selected(n.id))
                        m_sel.push_back(n.id);
                }
            m_drag = Drag::None;
        }
    } else if (m_drag == Drag::Wire) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const bool moved = dist2(mouse, m_dragStart) > 36.0f;
            if (!moved) {
                // A click on a pin: the wire waits for a click on another.
                m_wireClickMode = true;
            } else if (m_wireFromOutput && hoverInNode) {
                tryConnect(m_wireNode, m_wirePin, hoverInNode, hoverIn);
            } else if (!m_wireFromOutput && hoverOutNode) {
                tryConnect(hoverOutNode, hoverOut, m_wireNode, m_wirePin);
            } else if (!hoverNode && canvasHovered) {
                m_addAt = toGraph(mouse);
                m_addWireNode = m_wireNode; m_addWirePin = m_wirePin; m_addWireFromOutput = m_wireFromOutput;
                m_search[0] = '\0'; m_searchFocus = true;
                ImGui::OpenPopup("##sgadd");
                r.committed = r.committed || r.changed;
            } else {
                r.committed = r.committed || r.changed;
            }
            m_drag = Drag::None;
        }
    }
    if (m_wireClickMode && ImGui::IsKeyPressed(ImGuiKey_Escape)) m_wireClickMode = false;

    // Keys, while the pointer is over the canvas.
    if (canvasHovered && noPopup && !io.WantTextInput) {
        if ((ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_X) ||
             ImGui::IsKeyPressed(ImGuiKey_Backspace)) && !m_sel.empty() && !io.KeyCtrl) {
            deleteSelection(g);
            r.changed = r.committed = true;
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D)) {
            duplicateSelection(g, glm::vec2(30.0f));
            r.changed = r.committed = true;
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C)) copySelection(g);
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V)) {
            paste(g, toGraph(mouse));
            r.changed = r.committed = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F) && !io.KeyCtrl) frame(g, !m_sel.empty());
        if (ImGui::IsKeyPressed(ImGuiKey_Home)) frame(g, false);
        if (ImGui::IsKeyPressed(ImGuiKey_Tab)) m_addRequest = true;
    }
    if (m_addRequest) {
        m_addRequest = false;
        m_addAt = canvasHovered ? toGraph(mouse) : toGraph(ImVec2(m_origin.x + m_size.x * 0.4f, m_origin.y + m_size.y * 0.4f));
        m_addWireNode = 0;
        m_search[0] = '\0'; m_searchFocus = true;
        ImGui::OpenPopup("##sgadd");
    }

    // Hover help: a node's purpose, a pin's type, an error.
    if (canvasHovered && noPopup && m_drag == Drag::None) {
        if (hoverInNode || hoverOutNode) {
            const sg::Node* n = g.node(hoverInNode ? hoverInNode : hoverOutNode);
            const sg::NodeDef* d = n ? sg::find(n->type) : nullptr;
            if (d) {
                const sg::Type t = hoverInNode ? sg::Gen(g, kind, customshader::PostStage::Hdr).inType(*n, hoverIn)
                                               : sg::outputType(g, *n, hoverOut);
                ImGui::SetTooltip("%s  (%s)%s", hoverInNode ? d->ins[static_cast<std::size_t>(hoverIn)].name
                                                            : d->outs[static_cast<std::size_t>(hoverOut)].name,
                                  sg::typeName(t),
                                  hoverInNode ? "\nDrag a wire into it, or click it and then an output.\nA wired input: drag its wire off."
                                              : "\nDrag it onto an input -- or into empty space for a node\nthat takes it. Or click it, then click an input.");
            }
        } else if (hoverNode == errorNode && errorNode && !errorText.empty()) {
            ImGui::SetTooltip("%s", errorText.c_str());
        } else if (hoverNode) {
            const sg::Node* n = g.node(hoverNode);
            if (const sg::NodeDef* d = n ? sg::find(n->type) : nullptr) {
                if (!forKind(*d, kind))
                    ImGui::SetTooltip("%s\n(not available in a %s)", d->help, customshader::kindName(kind));
                else if (d->help && d->help[0] && ImGui::GetIO().MouseDelta.x == 0.0f)
                    ImGui::SetTooltip("%s", d->help);
            }
        }
    }

    addMenu(g, kind, r);
    nodeMenu(g, r);
    valuePopup(g, r);

    // A refused wire says why, for a moment, in the canvas's corner.
    if (!m_status.empty() && ImGui::GetTime() < m_statusUntil) {
        ImGui::SetCursorScreenPos(ImVec2(m_origin.x + 10.0f, cmax.y - ImGui::GetFrameHeight() - 6.0f));
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1.0f), "%s", m_status.c_str());
    } else if (m_wireClickMode) {
        ImGui::SetCursorScreenPos(ImVec2(m_origin.x + 10.0f, cmax.y - ImGui::GetFrameHeight() - 6.0f));
        ImGui::TextDisabled("Click the pin to wire it to (Esc: cancel).");
    }
    ImGui::EndChild();
    return r;
}

void ShaderGraphCanvas::addMenu(sg::Graph& g, Kind kind, Result& r) {
    ImGui::SetNextWindowSize(ImVec2(300.0f, 0.0f));
    if (!ImGui::BeginPopup("##sgadd")) return;
    if (m_searchFocus) { ImGui::SetKeyboardFocusHere(); m_searchFocus = false; }
    ImGui::SetNextItemWidth(-1.0f);
    const bool enter = ImGui::InputTextWithHint("##sgsearch", "search nodes", m_search, sizeof(m_search),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    // What the pending wire carries decides which nodes fit.
    const sg::Node* wn = m_addWireNode ? g.node(m_addWireNode) : nullptr;
    sg::Type wireType = sg::Type::Any;
    if (wn) wireType = m_addWireFromOutput ? sg::outputType(g, *wn, m_addWirePin)
                                           : sg::Gen(g, kind, customshader::PostStage::Hdr).inType(*wn, m_addWirePin);
    auto fits = [&](const sg::NodeDef& d, int& pin) {
        pin = -1;
        if (!wn) return true;
        const auto& pins = m_addWireFromOutput ? d.ins : d.outs;
        for (std::size_t i = 0; i < pins.size(); ++i)
            if (m_addWireFromOutput ? sg::compatible(wireType, pins[i].type) : sg::compatible(pins[i].type, wireType)) {
                pin = static_cast<int>(i);
                return true;
            }
        return false;
    };
    auto place = [&](const sg::NodeDef& d, int pin) {
        if (d.isOutput && g.output(kind)) return;   // one output per graph
        const int id = g.add(d.type, m_addAt - glm::vec2(m_addWireFromOutput ? 0.0f : kNodeW, kHeaderH));
        if (id && wn && pin >= 0) {
            if (m_addWireFromOutput) g.connect(m_addWireNode, m_addWirePin, id, pin);
            else g.connect(id, pin, m_addWireNode, m_addWirePin);
        }
        if (id) {
            m_sel = {id};
            r.changed = r.committed = true;
        }
        ImGui::CloseCurrentPopup();
    };
    ImGui::BeginChild("##sgaddlist", ImVec2(0.0f, 340.0f));
    const sg::NodeDef* first = nullptr;
    int firstPin = -1;
    if (m_search[0]) {
        for (const sg::NodeDef& d : sg::catalogue()) {
            int pin;
            if (!forKind(d, kind) || !fits(d, pin)) continue;
            if (!ui::icontains(d.title, m_search) && !ui::icontains(d.category, m_search) &&
                !ui::icontains(d.type, m_search))
                continue;
            if (!first) { first = &d; firstPin = pin; }
            if (ImGui::Selectable((std::string(d.title) + "##" + d.type).c_str())) place(d, pin);
            if (ImGui::IsItemHovered() && d.help[0]) ImGui::SetTooltip("%s", d.help);
            ImGui::SameLine(200.0f);
            ImGui::TextDisabled("%s", d.category);
        }
    } else {
        std::vector<std::string> cats;
        for (const sg::NodeDef& d : sg::catalogue())
            if (std::find(cats.begin(), cats.end(), d.category) == cats.end()) cats.push_back(d.category);
        for (const std::string& c : cats) {
            bool any = false;
            for (const sg::NodeDef& d : sg::catalogue()) {
                int pin;
                if (d.category == c && forKind(d, kind) && fits(d, pin)) any = true;
            }
            if (!any) continue;
            if (ImGui::TreeNodeEx(c.c_str(), wn ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
                for (const sg::NodeDef& d : sg::catalogue()) {
                    int pin;
                    if (d.category != c || !forKind(d, kind) || !fits(d, pin)) continue;
                    if (d.isOutput && g.output(kind)) continue;
                    if (ImGui::Selectable((std::string(d.title) + "##" + d.type).c_str())) place(d, pin);
                    if (ImGui::IsItemHovered() && d.help[0]) ImGui::SetTooltip("%s", d.help);
                }
                ImGui::TreePop();
            }
        }
    }
    ImGui::EndChild();
    if (enter && first) place(*first, firstPin);
    ImGui::EndPopup();
}

void ShaderGraphCanvas::nodeMenu(sg::Graph& g, Result& r) {
    if (!ImGui::BeginPopup("##sgnode")) return;
    const sg::Node* n = g.node(m_menuNode);
    const sg::NodeDef* d = n ? sg::find(n->type) : nullptr;
    if (d) ImGui::TextDisabled("%s", d->title);
    if (ImGui::MenuItem("Duplicate", "Ctrl+D")) {
        duplicateSelection(g, glm::vec2(30.0f));
        r.changed = r.committed = true;
    }
    if (ImGui::MenuItem("Copy", "Ctrl+C")) copySelection(g);
    if (ImGui::MenuItem("Take its wires out")) {
        for (int id : m_sel)
            g.links.erase(std::remove_if(g.links.begin(), g.links.end(), [&](const sg::Link& l) {
                return l.fromNode == id || l.toNode == id;
            }), g.links.end());
        r.changed = r.committed = true;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Delete", "Del")) {
        deleteSelection(g);
        r.changed = r.committed = true;
    }
    ImGui::EndPopup();
}

bool ShaderGraphCanvas::valueEditor(sg::Graph& g, sg::Node& n, int pin, Kind kind) {
    const sg::NodeDef* d = sg::find(n.type);
    if (!d || pin < 0 || pin >= static_cast<int>(n.values.size())) return false;
    glm::vec4& v = n.values[static_cast<std::size_t>(pin)];
    sg::Type t;
    bool colour = false;
    if (d->ins.empty()) {
        t = d->outs.empty() ? sg::Type::Float : d->outs[0].type;
        colour = d->isColour;
    } else {
        t = sg::Gen(g, kind, customshader::PostStage::Hdr).inType(n, pin);
        colour = t == sg::Type::Vec3 && std::strcmp(d->ins[static_cast<std::size_t>(pin)].name, "Colour") == 0;
    }
    ImGui::SetNextItemWidth(220.0f);
    if (colour) return ImGui::ColorEdit3("##val", &v.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_PickerHueWheel);
    // A parameter number with a range: a slider over it.
    if (t == sg::Type::Float && d->isParameter && n.hasRange)
        return ImGui::SliderFloat("##val", &v.x, n.range.x, n.range.y, "%.3g");
    switch (t) {
        case sg::Type::Float: return ImGui::InputFloat("##val", &v.x, 0.1f, 1.0f, "%.4g");
        case sg::Type::Vec2:  return ImGui::InputFloat2("##val", &v.x, "%.3g");
        case sg::Type::Vec3:  return ImGui::InputFloat3("##val", &v.x, "%.3g");
        case sg::Type::Vec4:  return ImGui::InputFloat4("##val", &v.x, "%.3g");
        default:              return false;
    }
}

void ShaderGraphCanvas::valuePopup(sg::Graph& g, Result& r) {
    if (!ImGui::BeginPopup("##sgvalue")) return;
    sg::Node* n = g.node(m_valueNode);
    const sg::NodeDef* d = n ? sg::find(n->type) : nullptr;
    if (d) {
        ImGui::TextDisabled("%s: %s", d->title, d->ins.empty() ? "value" : d->ins[static_cast<std::size_t>(m_valuePin)].name);
        if (valueEditor(g, *n, m_valuePin, Kind::Surface)) r.changed = true;
        if (ImGui::IsItemDeactivatedAfterEdit()) r.committed = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

ShaderGraphCanvas::Result ShaderGraphCanvas::inspector(sg::Graph& g, Kind kind) {
    Result r;
    if (m_sel.size() != 1) {
        ui::hint(m_sel.empty() ? "Select a node to set it up here." : "Several nodes are selected.");
        return r;
    }
    sg::Node* n = g.node(m_sel[0]);
    const sg::NodeDef* d = n ? sg::find(n->type) : nullptr;
    if (!d) return r;
    ui::title("%s", d->title);
    if (d->help && d->help[0]) ImGui::TextWrapped("%s", d->help);
    auto done = [&] { if (ImGui::IsItemDeactivatedAfterEdit()) r.committed = true; };
    if (d->isParameter) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s", n->name.c_str());
        ImGui::SetNextItemWidth(-90.0f);
        if (ImGui::InputText("Uniform", buf, sizeof(buf))) { n->name = buf; r.changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The name in the code (letters, digits, _).");
        done();
        std::snprintf(buf, sizeof(buf), "%s", n->label.c_str());
        ImGui::SetNextItemWidth(-90.0f);
        if (ImGui::InputText("Label", buf, sizeof(buf))) { n->label = buf; r.changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("What the material shows it as.");
        done();
        if (d->outs[0].type == sg::Type::Float) {
            if (ImGui::Checkbox("Range", &n->hasRange)) r.changed = r.committed = true;
            if (n->hasRange) {
                ImGui::SetNextItemWidth(-90.0f);
                if (ImGui::InputFloat2("Low, high", &n->range.x, "%.3g")) r.changed = true;
                done();
            }
        }
        if (d->outs[0].type != sg::Type::Texture) {
            ImGui::TextDisabled("Default");
            if (valueEditor(g, *n, 0, kind)) r.changed = true;
            done();
        } else {
            ui::hint("Each material picks the texture for this slot.");
        }
        return r;
    }
    if (n->type == "comment") {
        char buf[512];
        std::snprintf(buf, sizeof(buf), "%s", n->note.c_str());
        if (ImGui::InputTextMultiline("##note", buf, sizeof(buf), ImVec2(-1.0f, 90.0f))) {
            n->note = buf;
            r.changed = true;
        }
        done();
        return r;
    }
    if (d->ins.empty() && !d->outs.empty()) {
        ImGui::TextDisabled("Value");
        if (valueEditor(g, *n, 0, kind)) r.changed = true;
        done();
        return r;
    }
    bool any = false;
    for (std::size_t i = 0; i < d->ins.size(); ++i) {
        const sg::PinDef& p = d->ins[i];
        if (g.linkInto(n->id, static_cast<int>(i)) || p.type == sg::Type::Texture) continue;
        if (kind == Kind::Surface ? p.defSurface : p.defPost) continue;
        if (d->isOutput) continue;
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextDisabled("%s", p.name);
        if (valueEditor(g, *n, static_cast<int>(i), kind)) r.changed = true;
        done();
        ImGui::PopID();
        any = true;
    }
    if (!any)
        ui::hint(d->isOutput ? "Wire what the surface becomes into its inputs. An input\nleft open keeps the material's own value."
                             : "Every input is wired.");
    return r;
}
