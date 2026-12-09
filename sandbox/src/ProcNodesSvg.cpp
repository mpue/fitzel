#include "ProcGraph.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "PolyFill.hpp"
#include "ProcNodeKit.hpp"
#include "Svg.hpp"

// The SVG node (ProcGraph.hpp): a vector drawing's outlines as curves -- or
// filled, faces with their holes, which Extrude makes a solid of. A logo, a
// lettering, a sign, a picture the Image editor traced (Image > Trace to SVG).
//
// The drawing is scaled to a width in metres and centred on the origin, lying
// flat (seen from above it reads as it does on paper, top towards -Z) or
// standing up facing X or Z. Shapes that are only stroked stay lines whatever
// Filled says; a filled shape's outlines become faces by its own fill rule.

namespace {

namespace fs = std::filesystem;

using proc::Curve;
using proc::Geo;
using DV2 = glm::dvec2;

using namespace proc::kit;

// What shows while no file is picked: a star with a round hole.
const char* const kExample =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">"
    "<path fill-rule=\"evenodd\" d=\"M50 4 L61.8 35.5 L95.6 37.1 L69.1 58.1 L78.2 90.6 L50 72 L21.8 90.6"
    " L30.9 58.1 L4.4 37.1 L38.2 35.5 Z M50 40 A12 12 0 1 0 50 64 A12 12 0 1 0 50 40 Z\"/></svg>";

// A file is read once per version of it: a graph cooks on every change.
struct Cached {
    fs::file_time_type time;
    std::uintmax_t     size = 0;
    bool               ok = false;
    svg::Drawing       drawing;
    std::string        err;
};
std::mutex                              g_lock;
std::unordered_map<std::string, Cached> g_cache;

bool drawingOf(const std::string& path, svg::Drawing& out, std::string& err) {
    std::error_code ec;
    const fs::file_time_type t = fs::last_write_time(path, ec);
    if (ec) { err = "Cannot find " + path; return false; }
    const std::uintmax_t size = fs::file_size(path, ec);
    std::lock_guard<std::mutex> lock(g_lock);
    Cached& c = g_cache[path];
    if (c.time != t || c.size != size || (!c.ok && c.err.empty())) {
        c.time = t;
        c.size = size;
        c.err.clear();
        c.ok = svg::load(path, c.drawing, c.err);
    }
    if (!c.ok) { err = c.err; return false; }
    out = c.drawing;
    return true;
}

// How often a closed loop of points winds round `q` (the sign says which way).
int winding(const std::vector<DV2>& loop, DV2 q) {
    int w = 0;
    for (std::size_t i = 0, n = loop.size(); i < n; ++i) {
        const DV2 a = loop[i], b = loop[(i + 1) % n];
        const double side = (b.x - a.x) * (q.y - a.y) - (q.x - a.x) * (b.y - a.y);
        if (a.y <= q.y) {
            if (b.y > q.y && side > 0.0) ++w;
        } else if (b.y <= q.y && side < 0.0) {
            --w;
        }
    }
    return w;
}

// Under nonzero, a loop inside another wound the same way fills nothing new:
// the outlines that bound the filled area are those with filled on one side
// and empty on the other. What fill() then reads even-odd comes out the same.
std::vector<std::vector<DV2>> boundaries(const std::vector<std::vector<DV2>>& loops) {
    if (loops.size() < 2) return loops;
    std::vector<std::vector<DV2>> keep;
    for (const std::vector<DV2>& l : loops) {
        std::size_t e = 0;
        while (e < l.size() && glm::length(l[(e + 1) % l.size()] - l[e]) < 1e-12) ++e;
        if (e == l.size()) continue;
        const DV2 a = l[e], b = l[(e + 1) % l.size()], d = b - a;
        const DV2 n = DV2(-d.y, d.x) / glm::length(d) * (1e-4 * glm::length(d));
        const DV2 m = 0.5 * (a + b);
        int wl = 0, wr = 0;
        for (const std::vector<DV2>& o : loops) { wl += winding(o, m + n); wr += winding(o, m - n); }
        if ((wl != 0) != (wr != 0)) keep.push_back(l);
    }
    return keep;
}

class SvgNode : public proc::NodeOf<SvgNode> {
public:
    std::string file;              // the project's folder first (proc::resolveFile)
    float       width  = 10.0f;    // metres across
    int         detail = 4;        // how closely the curves are followed
    bool        filled = false;
    int         axis   = 1;        // Y lies flat
    glm::vec3   center{0.0f};

    const char* typeId() const override { return "svg"; }
    const char* displayName() const override { return "SVG"; }
    const std::vector<Property>& props() const override {
        static const std::vector<Property> p = [] {
            std::vector<Property> v;
            // Drawn as a picker over the project's .svg files (the editor knows the key).
            v.push_back(field("File", "file", PropKind::Text, &SvgNode::file));
            v.push_back(number("Width", "width", &SvgNode::width, 0.5f, 0.001f, 100000.0f));
            Property d = whole("Detail", "detail", &SvgNode::detail, 1, 10);
            d.tip = "How closely the lines follow the drawing's curves: more points at higher detail.";
            v.push_back(std::move(d));
            Property f = flag("Filled", "filled", &SvgNode::filled);
            f.tip = "Faces where the drawing is filled, with its holes -- Extrude makes a solid of them.\n"
                    "Off: every outline a line (Sweep runs along them, Extrude stands them up as walls).";
            v.push_back(std::move(f));
            v.push_back(choice("Facing axis", "axis", &SvgNode::axis, axisLabels()));
            v.push_back(vector3("Center", "center", &SvgNode::center, 0.5f));
            return v;
        }();
        return p;
    }

    std::string cook(const std::vector<const Geo*>&, Geo& out) const override {
        svg::Drawing d;
        std::string err;
        if (file.empty()) {
            svg::parse(kExample, d, err);   // the File row says "(pick an .svg)"
        } else if (!drawingOf(proc::resolveFile(file), d, err)) {
            return err;
        }
        // The control points bound the drawing well enough to size the steps by.
        DV2 mn(std::numeric_limits<double>::max()), mx(-std::numeric_limits<double>::max());
        auto grow = [&](DV2 p) { mn = glm::min(mn, p); mx = glm::max(mx, p); };
        for (const svg::Shape& sh : d.shapes)
            for (const svg::Subpath& sp : sh.subs) {
                grow(sp.from);
                for (const svg::Seg& g : sp.segs) { grow(g.to); if (g.cubic) { grow(g.c1); grow(g.c2); } }
            }
        if (mx.x < mn.x) return "Nothing drawn in it";
        const double wide = std::max(0.001, double(width));
        // How wide the drawing is -- or, a single upright line, how tall.
        auto across = [](DV2 a, DV2 b) { return b.x - a.x > 1e-9 ? b.x - a.x : std::max(b.y - a.y, 1e-9); };
        // Steps a 250th of the width at detail 1, finer from there.
        const double tol = across(mn, mx) / (250.0 * std::clamp(detail, 1, 10));

        struct Flat { std::vector<std::vector<DV2>> subs; std::vector<bool> closed; };
        std::vector<Flat> flats(d.shapes.size());
        std::size_t points = 0;
        mn = DV2(std::numeric_limits<double>::max());
        mx = -mn;
        for (std::size_t i = 0; i < d.shapes.size(); ++i)
            for (const svg::Subpath& sp : d.shapes[i].subs) {
                std::vector<DV2> pts = svg::flatten(sp, tol);
                if (pts.size() < 2) continue;
                for (const DV2& p : pts) grow(p);
                points += pts.size();
                flats[i].subs.push_back(std::move(pts));
                flats[i].closed.push_back(sp.closed);
            }
        if (points == 0) return "Nothing drawn in it";
        if (points > 2000000) return "Too many points (over two million): lower Detail";
        const DV2 mid = 0.5 * (mn + mx);
        const double s = wide / across(mn, mx);
        // Paper (x right, y down) into the node's own plane: x along X, the
        // drawing's top towards -Z -- and for X, turned so it stands upright.
        auto local = [&](double u, double v) {
            return axis == 0 ? glm::vec3(float(v), 0.0f, float(-u)) : glm::vec3(float(u), 0.0f, float(v));
        };
        auto place = [&](DV2 p) { return local((p.x - mid.x) * s, (p.y - mid.y) * s); };

        int crossed = 0;
        for (std::size_t i = 0; i < d.shapes.size(); ++i) {
            const svg::Shape& sh = d.shapes[i];
            const Flat& fl = flats[i];
            bool asLines = !(filled && sh.fill);
            if (!asLines) {
                // Every subpath of a filled shape is filled, closed or not (SVG's rule).
                std::vector<std::vector<DV2>> loops;
                for (const std::vector<DV2>& sp : fl.subs) {
                    if (sp.size() < 3) continue;
                    std::vector<DV2> l;
                    l.reserve(sp.size());
                    for (const DV2& p : sp) l.emplace_back((p.x - mid.x) * s, -(p.y - mid.y) * s);   // y up
                    loops.push_back(std::move(l));
                }
                if (!sh.evenOdd) loops = boundaries(loops);
                polyfill::Fill f;
                if (!loops.empty() && polyfill::fill(loops, f, true)) {
                    std::vector<int> corner(f.points.size());
                    for (std::size_t k = 0; k < f.points.size(); ++k)
                        corner[k] = addCorner(out.mesh, local(f.points[k].x, -f.points[k].y));
                    for (const glm::ivec3& t : f.tris)
                        out.mesh.faces.push_back({corner[std::size_t(t.x)], corner[std::size_t(t.y)], corner[std::size_t(t.z)]});
                } else if (!loops.empty()) {
                    ++crossed;
                    asLines = true;
                }
            }
            if (!asLines) continue;
            for (std::size_t k = 0; k < fl.subs.size(); ++k) {
                Curve c;
                for (const DV2& p : fl.subs[k]) c.pts.push_back(place(p));
                c.closed = (fl.closed[k] || sh.fill) && c.pts.size() >= 3;
                out.curves.push_back(std::move(c));
            }
        }
        transformGeo(out, glm::translate(glm::mat4(1.0f), center) * axisFrame(axis));
        if (crossed)
            return std::to_string(crossed) + (crossed == 1 ? " shape crosses itself" : " shapes cross themselves") +
                   " and could not be filled: left as lines";
        return "";
    }
};

struct RegisterSvgNodes {
    template <class T>
    static void add(const char* category, const char* tip) {
        const T t;
        proc::registerType({t.typeId(), t.displayName(), category, tip,
                            [] { return std::unique_ptr<proc::Node>(std::make_unique<T>()); }});
    }
    RegisterSvgNodes() {
        add<SvgNode>("Curves", "A vector drawing (.svg) as lines -- or filled, with its holes, ready for\n"
                               "Extrude: a logo, a lettering, a picture traced in the Image editor\n"
                               "(Image > Trace to SVG).");
    }
} g_registerSvgNodes;

} // namespace
