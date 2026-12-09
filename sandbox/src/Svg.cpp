// SVG drawings as outlines (Svg.hpp): a small XML reader, the styles that
// decide what is filled, transforms, path data, the basic shapes -- and the
// writer.
#include "Svg.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace svg {

namespace {

constexpr double kPi = 3.14159265358979323846;
// A quarter circle as one cubic: the handles' length over the radius.
constexpr double kKappa = 0.5522847498307936;

bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
bool digit(char c) { return c >= '0' && c <= '9'; }

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && space(s[a])) ++a;
    while (b > a && space(s[b - 1])) --b;
    return s.substr(a, b - a);
}

// --- XML --------------------------------------------------------------------------------
// Elements, attributes and character data; comments, processing instructions and
// the doctype skipped. Enough for what drawing programs write, and forgiving:
// a stray end tag or an unclosed element ends where the text does.

struct Elem {
    std::string name;   // without a namespace prefix ("svg:path" -> "path")
    std::vector<std::pair<std::string, std::string>> attrs;
    std::vector<int> kids;
    std::string text;   // character data: a <style> sheet
    const std::string* attr(const char* k) const {
        for (const auto& a : attrs)
            if (a.first == k) return &a.second;
        return nullptr;
    }
};

std::string entities(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    std::string o;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { o += s[i]; continue; }
        const std::size_t semi = s.find(';', i);
        if (semi == std::string::npos || semi - i > 10) { o += s[i]; continue; }
        const std::string e = s.substr(i + 1, semi - i - 1);
        unsigned long cp = 0;
        if (e == "amp") o += '&';
        else if (e == "lt") o += '<';
        else if (e == "gt") o += '>';
        else if (e == "quot") o += '"';
        else if (e == "apos") o += '\'';
        else if (!e.empty() && e[0] == '#') {
            cp = (e.size() > 1 && (e[1] == 'x' || e[1] == 'X')) ? std::strtoul(e.c_str() + 2, nullptr, 16)
                                                               : std::strtoul(e.c_str() + 1, nullptr, 10);
            // UTF-8; what ends up here is a class name or a font family at most.
            if (cp < 0x80) o += char(cp);
            else if (cp < 0x800) { o += char(0xC0 | (cp >> 6)); o += char(0x80 | (cp & 63)); }
            else { o += char(0xE0 | ((cp >> 12) & 15)); o += char(0x80 | ((cp >> 6) & 63)); o += char(0x80 | (cp & 63)); }
        } else { o += s.substr(i, semi - i + 1); }
        i = semi;
    }
    return o;
}

std::string localName(const std::string& n) {
    const std::size_t c = n.find(':');
    return c == std::string::npos ? n : n.substr(c + 1);
}

void parseXml(const std::string& t, std::vector<Elem>& out) {
    out.clear();
    out.push_back(Elem{"#document", {}, {}, {}});
    std::vector<int> open{0};
    const std::size_t n = t.size();
    auto nameChar = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':' || c == '-' || c == '.';
    };
    std::size_t i = 0;
    while (i < n) {
        if (t[i] != '<') {
            std::size_t j = t.find('<', i);
            if (j == std::string::npos) j = n;
            out[std::size_t(open.back())].text += entities(t.substr(i, j - i));
            i = j;
            continue;
        }
        auto skipTo = [&](const char* end, std::size_t from) {
            const std::size_t j = t.find(end, from);
            i = j == std::string::npos ? n : j + std::strlen(end);
        };
        if (t.compare(i, 4, "<!--") == 0) { skipTo("-->", i + 4); continue; }
        if (t.compare(i, 9, "<![CDATA[") == 0) {
            const std::size_t j = t.find("]]>", i + 9);
            out[std::size_t(open.back())].text += t.substr(i + 9, (j == std::string::npos ? n : j) - (i + 9));
            i = j == std::string::npos ? n : j + 3;
            continue;
        }
        if (t.compare(i, 2, "<?") == 0) { skipTo("?>", i + 2); continue; }
        if (t.compare(i, 2, "<!") == 0) {   // the doctype, an internal subset in [ ] perhaps
            int depth = 0;
            std::size_t j = i + 2;
            for (; j < n; ++j) {
                if (t[j] == '[') ++depth;
                else if (t[j] == ']') --depth;
                else if (t[j] == '>' && depth <= 0) break;
            }
            i = j + 1;
            continue;
        }
        if (t.compare(i, 2, "</") == 0) {
            if (open.size() > 1) open.pop_back();
            skipTo(">", i + 2);
            continue;
        }
        std::size_t j = i + 1;
        while (j < n && nameChar(t[j])) ++j;
        Elem e;
        e.name = localName(t.substr(i + 1, j - i - 1));
        bool selfClosing = false;
        while (j < n) {
            while (j < n && space(t[j])) ++j;
            if (j >= n) break;
            if (t[j] == '/') { selfClosing = true; ++j; continue; }
            if (t[j] == '>') { ++j; break; }
            std::size_t k = j;
            while (k < n && nameChar(t[k])) ++k;
            if (k == j) { ++j; continue; }
            std::string an = t.substr(j, k - j), av;
            j = k;
            while (j < n && space(t[j])) ++j;
            if (j < n && t[j] == '=') {
                ++j;
                while (j < n && space(t[j])) ++j;
                if (j < n && (t[j] == '"' || t[j] == '\'')) {
                    const char q = t[j];
                    std::size_t e2 = t.find(q, j + 1);
                    if (e2 == std::string::npos) e2 = n;
                    av = t.substr(j + 1, e2 - j - 1);
                    j = e2 + 1;
                } else {
                    std::size_t k2 = j;
                    while (k2 < n && !space(t[k2]) && t[k2] != '>') ++k2;
                    av = t.substr(j, k2 - j);
                    j = k2;
                }
            }
            e.attrs.emplace_back(std::move(an), entities(av));
        }
        const int id = int(out.size());
        out[std::size_t(open.back())].kids.push_back(id);
        out.push_back(std::move(e));
        if (!selfClosing) open.push_back(id);
        i = j;
    }
}

// --- Numbers ----------------------------------------------------------------------------
// Read by hand: strtod and printf follow the program's locale, and a German one
// takes "1.5" for 1.

void skipSep(const std::string& s, std::size_t& i) {
    while (i < s.size() && space(s[i])) ++i;
    if (i < s.size() && s[i] == ',') ++i;
    while (i < s.size() && space(s[i])) ++i;
}

bool number(const std::string& s, std::size_t& i, double& v) {
    skipSep(s, i);
    const std::size_t n = s.size();
    std::size_t j = i;
    bool neg = false;
    if (j < n && (s[j] == '+' || s[j] == '-')) { neg = s[j] == '-'; ++j; }
    double m = 0.0;
    int digits = 0, exp10 = 0;
    while (j < n && digit(s[j])) { m = m * 10.0 + (s[j] - '0'); ++j; ++digits; }
    if (j < n && s[j] == '.') {
        ++j;
        while (j < n && digit(s[j])) { m = m * 10.0 + (s[j] - '0'); --exp10; ++j; ++digits; }
    }
    if (!digits) return false;
    if (j < n && (s[j] == 'e' || s[j] == 'E')) {
        std::size_t k = j + 1;
        bool eneg = false;
        if (k < n && (s[k] == '+' || s[k] == '-')) { eneg = s[k] == '-'; ++k; }
        if (k < n && digit(s[k])) {
            int e = 0;
            while (k < n && digit(s[k])) { e = std::min(e * 10 + (s[k] - '0'), 400); ++k; }
            exp10 += eneg ? -e : e;
            j = k;
        }
    }
    v = exp10 ? m * std::pow(10.0, exp10) : m;
    if (neg) v = -v;
    i = j;
    return true;
}

bool flag(const std::string& s, std::size_t& i, bool& f) {
    skipSep(s, i);
    if (i < s.size() && (s[i] == '0' || s[i] == '1')) { f = s[i] == '1'; ++i; return true; }
    return false;
}

std::vector<double> numbers(const std::string& s) {
    std::vector<double> v;
    std::size_t i = 0;
    double x;
    while (number(s, i, x)) v.push_back(x);
    return v;
}

// A length in user units: px as they are, the physical units at 96 per inch, a
// percentage of `ref`.
double length(const std::string* s, double ref, double def = 0.0) {
    if (!s) return def;
    std::size_t i = 0;
    double v;
    if (!number(*s, i, v)) return def;
    const std::string u = lower(trim(s->substr(i)));
    if (u == "%")  return v * ref / 100.0;
    if (u == "mm") return v * 96.0 / 25.4;
    if (u == "cm") return v * 96.0 / 2.54;
    if (u == "in") return v * 96.0;
    if (u == "pt") return v * 96.0 / 72.0;
    if (u == "pc") return v * 16.0;
    if (u == "em") return v * 16.0;
    if (u == "ex") return v * 8.0;
    return v;
}

// --- Colours ----------------------------------------------------------------------------

struct Named { const char* name; unsigned rgb; };
const Named kNamed[] = {
    {"black", 0x000000}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000}, {"lime", 0x00ff00},
    {"blue", 0x0000ff}, {"yellow", 0xffff00}, {"cyan", 0x00ffff}, {"aqua", 0x00ffff}, {"magenta", 0xff00ff},
    {"fuchsia", 0xff00ff}, {"gray", 0x808080}, {"grey", 0x808080}, {"silver", 0xc0c0c0}, {"maroon", 0x800000},
    {"olive", 0x808000}, {"navy", 0x000080}, {"purple", 0x800080}, {"teal", 0x008080}, {"orange", 0xffa500},
    {"brown", 0xa52a2a}, {"pink", 0xffc0cb}, {"gold", 0xffd700}, {"darkgray", 0xa9a9a9}, {"darkgrey", 0xa9a9a9},
    {"lightgray", 0xd3d3d3}, {"lightgrey", 0xd3d3d3}, {"dimgray", 0x696969}, {"darkred", 0x8b0000},
    {"darkgreen", 0x006400}, {"darkblue", 0x00008b}, {"skyblue", 0x87ceeb}, {"crimson", 0xdc143c},
};

glm::vec3 rgbOf(unsigned v) {
    return {float((v >> 16) & 255) / 255.0f, float((v >> 8) & 255) / 255.0f, float(v & 255) / 255.0f};
}

// A fill or stroke value: `on` false for "none". A gradient or pattern counts as
// a mid grey; an unknown word as black (what most viewers do with currentColor).
void paint(const std::string& raw, bool& on, glm::vec3& c) {
    const std::string v = lower(trim(raw));
    if (v.empty() || v == "inherit") return;
    if (v == "none" || v == "transparent") { on = false; return; }
    on = true;
    if (v.rfind("url(", 0) == 0) { c = glm::vec3(0.5f); return; }
    if (v[0] == '#') {
        std::string h = v.substr(1);
        if (h.size() == 3 || h.size() == 4) h = {h[0], h[0], h[1], h[1], h[2], h[2]};
        if (h.size() >= 6) c = rgbOf(unsigned(std::strtoul(h.substr(0, 6).c_str(), nullptr, 16)));
        return;
    }
    if (v.rfind("rgb", 0) == 0) {
        const std::size_t open = v.find('(');
        if (open == std::string::npos) return;
        const std::string inner = v.substr(open + 1);
        std::size_t i = 0;
        for (int k = 0; k < 3; ++k) {
            double x = 0.0;
            if (!number(inner, i, x)) break;
            while (i < inner.size() && space(inner[i])) ++i;
            const bool pct = i < inner.size() && inner[i] == '%';
            if (pct) ++i;
            c[k] = float(std::clamp(pct ? x / 100.0 : x / 255.0, 0.0, 1.0));
        }
        return;
    }
    c = glm::vec3(0.0f);
    for (const Named& nm : kNamed)
        if (v == nm.name) { c = rgbOf(nm.rgb); return; }
}

// --- Styles -----------------------------------------------------------------------------

using Decls = std::vector<std::pair<std::string, std::string>>;

Decls declarations(const std::string& s) {
    Decls d;
    std::size_t i = 0;
    while (i < s.size()) {
        std::size_t semi = s.find(';', i);
        if (semi == std::string::npos) semi = s.size();
        const std::string part = s.substr(i, semi - i);
        const std::size_t colon = part.find(':');
        if (colon != std::string::npos) {
            std::string val = trim(part.substr(colon + 1));
            const std::size_t imp = val.find("!important");
            if (imp != std::string::npos) val = trim(val.substr(0, imp));
            d.emplace_back(lower(trim(part.substr(0, colon))), val);
        }
        i = semi + 1;
    }
    return d;
}

// One selector of a sheet, reduced to the element it ends on: "g .a > path.b"
// matches every path of class b. Specificity decides the order they apply in.
struct Rule {
    std::string tag, cls, id;
    int   spec = 0, order = 0;
    Decls decls;
};

std::vector<Rule> styleSheet(const std::string& text, int& order) {
    std::string s;
    for (std::size_t i = 0; i < text.size(); ++i) {   // comments out
        if (text.compare(i, 2, "/*") == 0) {
            const std::size_t e = text.find("*/", i + 2);
            if (e == std::string::npos) break;
            i = e + 1;
            continue;
        }
        s += text[i];
    }
    std::vector<Rule> rules;
    std::size_t i = 0;
    while (i < s.size()) {
        const std::size_t open = s.find('{', i);
        if (open == std::string::npos) break;
        const std::size_t close = s.find('}', open);
        if (close == std::string::npos) break;
        const std::string sel = s.substr(i, open - i);
        const Decls decls = declarations(s.substr(open + 1, close - open - 1));
        i = close + 1;
        if (sel.find('@') != std::string::npos) continue;   // @media, @font-face
        std::size_t a = 0;
        while (a <= sel.size()) {
            std::size_t comma = sel.find(',', a);
            if (comma == std::string::npos) comma = sel.size();
            std::string one = trim(sel.substr(a, comma - a));
            a = comma + 1;
            if (one.empty() || one.find(':') != std::string::npos || one.find('[') != std::string::npos) continue;
            const std::size_t last = one.find_last_of(" >+~");
            if (last != std::string::npos) one = one.substr(last + 1);
            Rule r;
            std::size_t k = 0;
            auto word = [&] {
                const std::size_t b = k;
                while (k < one.size() && one[k] != '.' && one[k] != '#') ++k;
                return one.substr(b, k - b);
            };
            r.tag = word();
            if (r.tag == "*") r.tag.clear();
            while (k < one.size()) {
                const char c = one[k++];
                const std::string w = word();
                if (c == '.') r.cls = w; else r.id = w;
            }
            r.spec = (r.id.empty() ? 0 : 100) + (r.cls.empty() ? 0 : 10) + (r.tag.empty() ? 0 : 1);
            r.order = order++;
            r.decls = decls;
            rules.push_back(std::move(r));
        }
    }
    return rules;
}

bool hasClass(const std::string* list, const std::string& c) {
    if (!list) return false;
    std::istringstream in(*list);
    std::string w;
    while (in >> w)
        if (w == c) return true;
    return false;
}

struct Style {
    bool      fill = true, stroke = false, evenOdd = false, visible = true;
    glm::vec3 fillColor{0.0f}, strokeColor{0.0f};
    bool      display = true;   // not inherited: false hides this element and all in it
};

void apply(Style& s, const std::string& key, const std::string& val) {
    if (key == "fill") paint(val, s.fill, s.fillColor);
    else if (key == "stroke") paint(val, s.stroke, s.strokeColor);
    else if (key == "fill-rule") { const std::string v = lower(trim(val)); if (v != "inherit") s.evenOdd = v == "evenodd"; }
    else if (key == "display") s.display = lower(trim(val)) != "none";
    else if (key == "visibility") { const std::string v = lower(trim(val)); if (v != "inherit") s.visible = v == "visible"; }
    else if (key == "opacity" || key == "fill-opacity") {
        std::size_t i = 0;
        double o = 1.0;
        if (number(val, i, o) && o <= 0.0) {
            if (key == "opacity") s.visible = false; else s.fill = false;
        }
    }
}

// --- Transforms -------------------------------------------------------------------------

struct Aff {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    DV2 operator()(DV2 p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
};

Aff operator*(const Aff& m, const Aff& n) {   // n first, then m
    return {m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b, m.a * n.c + m.c * n.d, m.b * n.c + m.d * n.d,
            m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}

Aff translate(double x, double y) { return {1, 0, 0, 1, x, y}; }

Aff transformOf(const std::string& s) {
    Aff m;
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (space(s[i]) || s[i] == ',')) ++i;
        std::size_t j = i;
        while (j < s.size() && std::isalpha(static_cast<unsigned char>(s[j]))) ++j;
        const std::string fn = s.substr(i, j - i);
        const std::size_t open = s.find('(', j), close = s.find(')', j);
        if (fn.empty() || open == std::string::npos || close == std::string::npos) break;
        const std::vector<double> v = numbers(s.substr(open + 1, close - open - 1));
        i = close + 1;
        auto at = [&](std::size_t k, double def) { return k < v.size() ? v[k] : def; };
        Aff t;
        if (fn == "matrix" && v.size() >= 6) t = {v[0], v[1], v[2], v[3], v[4], v[5]};
        else if (fn == "translate") t = translate(at(0, 0), at(1, 0));
        else if (fn == "scale") t = {at(0, 1), 0, 0, at(1, at(0, 1)), 0, 0};
        else if (fn == "rotate") {
            const double r = at(0, 0) * kPi / 180.0, cs = std::cos(r), sn = std::sin(r);
            t = Aff{cs, sn, -sn, cs, 0, 0};
            if (v.size() >= 3) t = translate(v[1], v[2]) * t * translate(-v[1], -v[2]);
        } else if (fn == "skewX") t = {1, 0, std::tan(at(0, 0) * kPi / 180.0), 1, 0, 0};
        else if (fn == "skewY") t = {1, std::tan(at(0, 0) * kPi / 180.0), 0, 1, 0, 0};
        m = m * t;
    }
    return m;
}

// --- Path data --------------------------------------------------------------------------

DV2 arcPoint(DV2 c, double rx, double ry, double cphi, double sphi, double t) {
    return {c.x + rx * std::cos(t) * cphi - ry * std::sin(t) * sphi, c.y + rx * std::cos(t) * sphi + ry * std::sin(t) * cphi};
}
DV2 arcSlope(double rx, double ry, double cphi, double sphi, double t) {
    return {-rx * std::sin(t) * cphi - ry * std::cos(t) * sphi, -rx * std::sin(t) * sphi + ry * std::cos(t) * cphi};
}

// SVG's endpoint arc as cubics, a quarter turn at most each (the
// implementation notes' F.6.5 conversion to centre form).
void arcTo(DV2 p0, double rx, double ry, double phiDeg, bool large, bool sweep, DV2 p1, std::vector<Seg>& out) {
    if (p0 == p1) return;
    rx = std::fabs(rx);
    ry = std::fabs(ry);
    if (rx < 1e-12 || ry < 1e-12) { out.push_back({p0, p1, p1, false}); return; }
    const double phi = phiDeg * kPi / 180.0, cphi = std::cos(phi), sphi = std::sin(phi);
    const DV2 h = 0.5 * (p0 - p1);
    const double x1 = cphi * h.x + sphi * h.y, y1 = -sphi * h.x + cphi * h.y;
    const double lam = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
    if (lam > 1.0) { rx *= std::sqrt(lam); ry *= std::sqrt(lam); }
    const double num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
    const double den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
    double k = den > 0.0 ? std::sqrt(std::max(0.0, num / den)) : 0.0;
    if (large == sweep) k = -k;
    const double cxp = k * rx * y1 / ry, cyp = -k * ry * x1 / rx;
    const DV2 c(cphi * cxp - sphi * cyp + 0.5 * (p0.x + p1.x), sphi * cxp + cphi * cyp + 0.5 * (p0.y + p1.y));
    auto angle = [](DV2 u, DV2 v) { return std::atan2(u.x * v.y - u.y * v.x, u.x * v.x + u.y * v.y); };
    const DV2 u((x1 - cxp) / rx, (y1 - cyp) / ry), v((-x1 - cxp) / rx, (-y1 - cyp) / ry);
    const double t0 = angle(DV2(1.0, 0.0), u);
    double dt = angle(u, v);
    if (!sweep && dt > 0.0) dt -= 2.0 * kPi;
    else if (sweep && dt < 0.0) dt += 2.0 * kPi;
    const int n = std::max(1, int(std::ceil(std::fabs(dt) / (0.5 * kPi) - 1e-9)));
    const double step = dt / n, kk = 4.0 / 3.0 * std::tan(step / 4.0);
    for (int s = 0; s < n; ++s) {
        const double a = t0 + step * s, b = a + step;
        const DV2 pa = s == 0 ? p0 : arcPoint(c, rx, ry, cphi, sphi, a);
        const DV2 pb = s == n - 1 ? p1 : arcPoint(c, rx, ry, cphi, sphi, b);
        out.push_back({pa + kk * arcSlope(rx, ry, cphi, sphi, a), pb - kk * arcSlope(rx, ry, cphi, sphi, b), pb, true});
    }
}

// The path's subpaths. A number that does not parse ends the path where it is,
// as browsers do with a broken one.
std::vector<Subpath> pathData(const std::string& d) {
    std::vector<Subpath> subs;
    DV2 cur(0.0), start(0.0), lastC2(0.0), lastQ(0.0);
    char cmd = 0, prev = 0;
    bool fresh = true;   // the next drawing command starts a subpath (after Z, at the start)
    auto begin = [&](DV2 p) {
        subs.push_back({p, {}, false});
        start = cur = p;
        fresh = false;
    };
    auto add = [&](const Seg& s) {
        if (fresh) begin(cur);
        subs.back().segs.push_back(s);
        cur = s.to;
    };
    std::size_t i = 0;
    while (true) {
        skipSep(d, i);
        if (i >= d.size()) break;
        if (std::isalpha(static_cast<unsigned char>(d[i]))) {
            cmd = d[i++];
        } else if (!cmd) {
            break;
        }
        const bool rel = std::islower(static_cast<unsigned char>(cmd)) != 0;
        const char up = char(std::toupper(static_cast<unsigned char>(cmd)));
        const DV2 o = rel ? cur : DV2(0.0);
        double x, y;
        if (up == 'Z') {
            if (!subs.empty() && !fresh) {
                if (glm::length(cur - start) > 1e-12) subs.back().segs.push_back({cur, start, start, false});
                subs.back().closed = true;
            }
            cur = start;
            fresh = true;
            prev = 'Z';
            cmd = 0;   // nothing repeats a Z
            continue;
        }
        if (up == 'M') {
            if (!number(d, i, x) || !number(d, i, y)) break;
            begin(o + DV2(x, y));
            cmd = rel ? 'l' : 'L';   // more pairs after a moveto draw lines
            prev = 'M';
            continue;
        }
        if (up == 'L') {
            if (!number(d, i, x) || !number(d, i, y)) break;
            add({cur, o + DV2(x, y), o + DV2(x, y), false});
        } else if (up == 'H') {
            if (!number(d, i, x)) break;
            const DV2 p(rel ? cur.x + x : x, cur.y);
            add({cur, p, p, false});
        } else if (up == 'V') {
            if (!number(d, i, y)) break;
            const DV2 p(cur.x, rel ? cur.y + y : y);
            add({cur, p, p, false});
        } else if (up == 'C' || up == 'S') {
            DV2 c1, c2, p;
            if (up == 'C') {
                if (!number(d, i, x) || !number(d, i, y)) break;
                c1 = o + DV2(x, y);
            } else {
                c1 = (prev == 'C' || prev == 'S') ? 2.0 * cur - lastC2 : cur;
            }
            if (!number(d, i, x) || !number(d, i, y)) break;
            c2 = o + DV2(x, y);
            if (!number(d, i, x) || !number(d, i, y)) break;
            p = o + DV2(x, y);
            add({c1, c2, p, true});
            lastC2 = c2;
        } else if (up == 'Q' || up == 'T') {
            DV2 q;
            if (up == 'Q') {
                if (!number(d, i, x) || !number(d, i, y)) break;
                q = o + DV2(x, y);
            } else {
                q = (prev == 'Q' || prev == 'T') ? 2.0 * cur - lastQ : cur;
            }
            if (!number(d, i, x) || !number(d, i, y)) break;
            const DV2 p = o + DV2(x, y);
            add({cur + 2.0 / 3.0 * (q - cur), p + 2.0 / 3.0 * (q - p), p, true});
            lastQ = q;
        } else if (up == 'A') {
            double rx, ry, rot;
            bool large, sweep;
            if (!number(d, i, rx) || !number(d, i, ry) || !number(d, i, rot) || !flag(d, i, large) ||
                !flag(d, i, sweep) || !number(d, i, x) || !number(d, i, y))
                break;
            if (fresh) begin(cur);
            std::vector<Seg> segs;
            arcTo(cur, rx, ry, rot, large, sweep, o + DV2(x, y), segs);
            for (const Seg& s : segs) add(s);
            cur = o + DV2(x, y);
        } else {
            break;   // not a command SVG has
        }
        prev = up;
    }
    // A lone moveto draws nothing.
    subs.erase(std::remove_if(subs.begin(), subs.end(), [](const Subpath& s) { return s.segs.empty(); }), subs.end());
    return subs;
}

// --- Shapes -----------------------------------------------------------------------------

Subpath ellipse(double cx, double cy, double rx, double ry) {
    const double kx = kKappa * rx, ky = kKappa * ry;
    Subpath s;
    s.from = {cx + rx, cy};
    s.segs = {{{cx + rx, cy + ky}, {cx + kx, cy + ry}, {cx, cy + ry}, true},
              {{cx - kx, cy + ry}, {cx - rx, cy + ky}, {cx - rx, cy}, true},
              {{cx - rx, cy - ky}, {cx - kx, cy - ry}, {cx, cy - ry}, true},
              {{cx + kx, cy - ry}, {cx + rx, cy - ky}, {cx + rx, cy}, true}};
    s.closed = true;
    return s;
}

Subpath rect(double x, double y, double w, double h, double rx, double ry) {
    Subpath s;
    s.closed = true;
    auto line = [&](DV2 p) { s.segs.push_back({p, p, p, false}); };
    if (rx <= 0.0 || ry <= 0.0) {
        s.from = {x, y};
        line({x + w, y});
        line({x + w, y + h});
        line({x, y + h});
        line({x, y});
        return s;
    }
    const double kx = kKappa * rx, ky = kKappa * ry;
    auto corner = [&](DV2 c1, DV2 c2, DV2 p) { s.segs.push_back({c1, c2, p, true}); };
    s.from = {x + rx, y};
    line({x + w - rx, y});
    corner({x + w - rx + kx, y}, {x + w, y + ry - ky}, {x + w, y + ry});
    line({x + w, y + h - ry});
    corner({x + w, y + h - ry + ky}, {x + w - rx + kx, y + h}, {x + w - rx, y + h});
    line({x + rx, y + h});
    corner({x + rx - kx, y + h}, {x, y + h - ry + ky}, {x, y + h - ry});
    line({x, y + ry});
    corner({x, y + ry - ky}, {x + rx - kx, y}, {x + rx, y});
    return s;
}

Subpath points(const std::string* list, bool closed) {
    Subpath s;
    if (!list) return s;
    const std::vector<double> v = numbers(*list);
    for (std::size_t k = 0; k + 1 < v.size(); k += 2) {
        const DV2 p(v[k], v[k + 1]);
        if (k == 0) s.from = p; else s.segs.push_back({p, p, p, false});
    }
    s.closed = closed && !s.segs.empty();
    if (s.closed && glm::length(s.segs.back().to - s.from) > 1e-12) s.segs.push_back({s.from, s.from, s.from, false});
    return s;
}

// --- The walk ---------------------------------------------------------------------------

struct Walker {
    const std::vector<Elem>&             el;
    std::vector<Rule>                    rules;
    std::unordered_map<std::string, int> byId;
    DV2                                  view{0.0};   // for percentages
    Drawing&                             out;

    Style styleOf(const Elem& e, const Style& parent) const {
        Style s = parent;
        s.display = true;
        static const char* const kPresentation[] = {"fill", "stroke", "fill-rule", "display", "visibility",
                                                    "opacity", "fill-opacity"};
        for (const char* k : kPresentation)
            if (const std::string* v = e.attr(k)) apply(s, k, *v);
        if (!rules.empty()) {
            const std::string* cls = e.attr("class");
            const std::string* id = e.attr("id");
            std::vector<const Rule*> hit;
            for (const Rule& r : rules)
                if ((r.tag.empty() || r.tag == e.name) && (r.cls.empty() || hasClass(cls, r.cls)) &&
                    (r.id.empty() || (id && *id == r.id)))
                    hit.push_back(&r);
            std::stable_sort(hit.begin(), hit.end(), [](const Rule* a, const Rule* b) {
                return a->spec != b->spec ? a->spec < b->spec : a->order < b->order;
            });
            for (const Rule* r : hit)
                for (const auto& kv : r->decls) apply(s, kv.first, kv.second);
        }
        if (const std::string* st = e.attr("style"))
            for (const auto& kv : declarations(*st)) apply(s, kv.first, kv.second);
        return s;
    }

    void shape(const Elem& e, std::vector<Subpath> subs, const Aff& m, const Style& s) {
        subs.erase(std::remove_if(subs.begin(), subs.end(), [](const Subpath& p) { return p.segs.empty(); }), subs.end());
        if (subs.empty() || !s.visible || (!s.fill && !s.stroke)) return;
        for (Subpath& p : subs) {
            p.from = m(p.from);
            for (Seg& g : p.segs) { g.c1 = m(g.c1); g.c2 = m(g.c2); g.to = m(g.to); }
        }
        Shape sh;
        sh.subs    = std::move(subs);
        sh.fill    = s.fill;
        sh.stroke  = s.stroke;
        sh.evenOdd = s.evenOdd;
        sh.color   = s.fill ? s.fillColor : s.strokeColor;
        if (const std::string* id = e.attr("id")) sh.id = *id;
        out.shapes.push_back(std::move(sh));
    }

    void walk(int idx, const Aff& ctm, const Style& parent, int depth) {
        if (depth > 64) return;
        const Elem& e = el[std::size_t(idx)];
        const Style s = styleOf(e, parent);
        if (!s.display) return;
        Aff m = ctm;
        if (const std::string* t = e.attr("transform")) m = m * transformOf(*t);
        const std::string& n = e.name;
        auto L = [&](const char* k, double ref, double def = 0.0) { return length(e.attr(k), ref, def); };
        if (n == "g" || n == "a" || n == "switch") {
            for (int k : e.kids) walk(k, m, s, depth + 1);
        } else if (n == "svg") {   // nested: a box of its own at x, y
            const Aff inner = m * translate(L("x", view.x), L("y", view.y));
            for (int k : e.kids) walk(k, inner, s, depth + 1);
        } else if (n == "use") {
            const std::string* href = e.attr("href");
            if (!href) href = e.attr("xlink:href");
            if (!href || href->size() < 2 || (*href)[0] != '#') return;
            const auto it = byId.find(href->substr(1));
            if (it == byId.end()) return;
            const Aff at = m * translate(L("x", view.x), L("y", view.y));
            const Elem& target = el[std::size_t(it->second)];
            if (target.name == "symbol") {
                const Style ts = styleOf(target, s);
                for (int k : target.kids) walk(k, at, ts, depth + 8);
            } else {
                walk(it->second, at, s, depth + 8);
            }
        } else if (n == "path") {
            if (const std::string* d = e.attr("d")) shape(e, pathData(*d), m, s);
        } else if (n == "rect") {
            const double w = L("width", view.x), h = L("height", view.y);
            if (w <= 0.0 || h <= 0.0) return;
            const std::string* rxs = e.attr("rx");
            const std::string* rys = e.attr("ry");
            double rx = length(rxs, view.x, -1.0), ry = length(rys, view.y, -1.0);
            if (rx < 0.0) rx = ry;
            if (ry < 0.0) ry = rx;
            rx = std::clamp(rx, 0.0, 0.5 * w);
            ry = std::clamp(ry, 0.0, 0.5 * h);
            shape(e, {rect(L("x", view.x), L("y", view.y), w, h, rx, ry)}, m, s);
        } else if (n == "circle") {
            const double r = L("r", std::hypot(view.x, view.y) / std::sqrt(2.0));
            if (r > 0.0) shape(e, {ellipse(L("cx", view.x), L("cy", view.y), r, r)}, m, s);
        } else if (n == "ellipse") {
            const double rx = L("rx", view.x), ry = L("ry", view.y);
            if (rx > 0.0 && ry > 0.0) shape(e, {ellipse(L("cx", view.x), L("cy", view.y), rx, ry)}, m, s);
        } else if (n == "line") {
            Subpath p;
            p.from = {L("x1", view.x), L("y1", view.y)};
            const DV2 to(L("x2", view.x), L("y2", view.y));
            p.segs.push_back({to, to, to, false});
            Style ls = s;
            ls.fill = false;   // a line has no inside
            shape(e, {p}, m, ls);
        } else if (n == "polyline") {
            shape(e, {points(e.attr("points"), false)}, m, s);
        } else if (n == "polygon") {
            shape(e, {points(e.attr("points"), true)}, m, s);
        }
        // Everything else draws nothing of its own: defs, symbol (only through
        // use), clipPath, mask, marker, pattern, gradients, text, image, metadata,
        // the editors' own elements.
    }
};

void collect(const std::vector<Elem>& el, int idx, std::string& sheet, std::unordered_map<std::string, int>& byId) {
    const Elem& e = el[std::size_t(idx)];
    if (e.name == "style") sheet += e.text + "\n";
    if (const std::string* id = e.attr("id")) byId.emplace(*id, idx);
    for (int k : e.kids) collect(el, k, sheet, byId);
}

std::string num(double v, int decimals) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", std::clamp(decimals, 0, 9), v);
    std::string s = buf;
    for (char& c : s) if (c == ',') c = '.';   // a locale's decimal comma
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string hex(const glm::vec3& c) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "#%02x%02x%02x", int(std::lround(std::clamp(c.r, 0.0f, 1.0f) * 255.0f)),
                  int(std::lround(std::clamp(c.g, 0.0f, 1.0f) * 255.0f)),
                  int(std::lround(std::clamp(c.b, 0.0f, 1.0f) * 255.0f)));
    return buf;
}

std::string attrText(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

// Points along a cubic until every piece is flat within `tol`: the control
// points' distance from the chord bounds the curve's.
void flattenCubic(DV2 p0, DV2 c1, DV2 c2, DV2 p3, double tol, int depth, std::vector<DV2>& out) {
    const DV2 d = p3 - p0;
    const double len = glm::length(d);
    double dev;
    if (len < 1e-12) {
        dev = std::max(glm::length(c1 - p0), glm::length(c2 - p0));
    } else {
        const DV2 nrm(-d.y / len, d.x / len);
        dev = std::max(std::fabs(glm::dot(c1 - p0, nrm)), std::fabs(glm::dot(c2 - p0, nrm)));
    }
    if (dev <= tol || depth >= 18) {
        out.push_back(p3);
        return;
    }
    const DV2 a = 0.5 * (p0 + c1), b = 0.5 * (c1 + c2), c = 0.5 * (c2 + p3);
    const DV2 ab = 0.5 * (a + b), bc = 0.5 * (b + c), m = 0.5 * (ab + bc);
    flattenCubic(p0, a, ab, m, tol, depth + 1, out);
    flattenCubic(m, bc, c, p3, tol, depth + 1, out);
}

} // namespace

bool parse(const std::string& text, Drawing& out, std::string& err) {
    out = Drawing{};
    std::vector<Elem> el;
    parseXml(text, el);
    int root = -1;
    for (int k : el[0].kids)
        if (el[std::size_t(k)].name == "svg") { root = k; break; }
    if (root < 0) { err = "No <svg> element in it"; return false; }
    const Elem& r = el[std::size_t(root)];
    if (const std::string* vb = r.attr("viewBox")) {
        const std::vector<double> v = numbers(*vb);
        if (v.size() >= 4 && v[2] > 0.0 && v[3] > 0.0) { out.origin = {v[0], v[1]}; out.size = {v[2], v[3]}; }
    }
    if (out.size.x <= 0.0) {
        out.size = {length(r.attr("width"), 0.0), length(r.attr("height"), 0.0)};
        if (out.size.x <= 0.0 || out.size.y <= 0.0) out.size = DV2(0.0);
    }

    std::string sheet;
    Walker w{el, {}, {}, out.size.x > 0.0 ? out.size : DV2(100.0), out};
    collect(el, root, sheet, w.byId);
    int order = 0;
    if (!sheet.empty()) w.rules = styleSheet(sheet, order);
    const Style none;
    for (int k : r.kids) w.walk(k, Aff{}, w.styleOf(r, none), 1);
    if (out.shapes.empty()) { err = "Nothing in it is drawn as a shape (text and pictures are not read)"; return false; }
    return true;
}

bool load(const std::string& path, Drawing& out, std::string& err) {
    std::string ext = fs::path(path).extension().string();
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".svgz") { err = "A compressed .svgz is not read: save it as plain SVG"; return false; }
    std::ifstream f(fs::path(path), std::ios::binary);
    if (!f) { err = "Cannot read " + path; return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    return parse(ss.str(), out, err);
}

std::vector<DV2> flatten(const Subpath& s, double tol) {
    std::vector<DV2> pts{s.from};
    tol = std::max(tol, 1e-9);
    DV2 cur = s.from;
    for (const Seg& g : s.segs) {
        if (g.cubic) flattenCubic(cur, g.c1, g.c2, g.to, tol, 0, pts);
        else pts.push_back(g.to);
        cur = g.to;
    }
    // Repeats out, and the closing point when it is the first again.
    std::vector<DV2> o;
    o.reserve(pts.size());
    for (const DV2& p : pts)
        if (o.empty() || glm::length(p - o.back()) > 1e-9) o.push_back(p);
    if (o.size() > 1 && glm::length(o.back() - o.front()) <= 1e-9) o.pop_back();
    return o;
}

std::string write(const Drawing& d, int decimals) {
    std::string s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    const std::string w = num(d.size.x, decimals), h = num(d.size.y, decimals);
    s += "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"" + num(d.origin.x, decimals) + " " +
         num(d.origin.y, decimals) + " " + w + " " + h + "\" width=\"" + w + "\" height=\"" + h + "\">\n";
    for (const Shape& sh : d.shapes) {
        std::string path;
        auto pt = [&](DV2 p) { return num(p.x, decimals) + " " + num(p.y, decimals); };
        for (const Subpath& sp : sh.subs) {
            path += (path.empty() ? "M" : " M") + pt(sp.from);
            for (const Seg& g : sp.segs)
                path += g.cubic ? " C" + pt(g.c1) + " " + pt(g.c2) + " " + pt(g.to) : " L" + pt(g.to);
            if (sp.closed) path += " Z";
        }
        s += "  <path";
        if (!sh.id.empty()) s += " id=\"" + attrText(sh.id) + "\"";
        s += " d=\"" + path + "\"";
        s += sh.fill ? " fill=\"" + hex(sh.color) + "\"" : std::string(" fill=\"none\"");
        if (sh.fill && sh.evenOdd) s += " fill-rule=\"evenodd\"";
        if (sh.stroke) s += " stroke=\"" + hex(sh.color) + "\"";
        s += "/>\n";
    }
    s += "</svg>\n";
    return s;
}

bool save(const std::string& path, const Drawing& d, std::string& err) {
    const std::string text = write(d);
    const fs::path target(path), tmp(path + ".saving");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { err = "Could not write " + path; return false; }
        f.write(text.data(), std::streamsize(text.size()));
        if (!f) { err = "Could not write " + path; return false; }
    }
    std::error_code ec;
    fs::rename(tmp, target, ec);
    if (ec) {
        fs::remove(tmp, ec);
        err = "Could not replace " + path;
        return false;
    }
    return true;
}

} // namespace svg
