// A parsed POV-Ray scene (PovInternal.hpp) written as a Strahl script.
//
// THE WORLD IS MIRRORED ONCE. POV-Ray's axes are left-handed, Strahl's
// right-handed; the whole scene goes into one group with scale: [1, 1, -1], so
// every number in it is the number the .pov file had, and the picture comes
// out the same way round. (Its rotations are the same formulas either way.)
//
// WHAT THE SCENE NAMED KEEPS ITS NAME. A declared object, texture, pigment,
// normal or function the scene uses becomes a let or a fn of that name, once,
// before its first use; using it with transforms is a copy with transforms.
//
// A TEXTURE IS A FEW FUNCTIONS OF THE POINT -- colour, roughness, how metallic,
// how shiny, the height its normal comes from. POV-Ray's texture trees
// (patterns choosing between textures choosing between pigments) are walked
// once per channel and written as functions that call each other, each in the
// space of the node it stands for; a channel that does not vary is a number.
//
// LIGHT AND FINISH. POV-Ray shades additively, with no 1/pi: a surface facing
// a light of colour c shows pigment * diffuse * c. The tracer's lamps are
// irradiance, so a light is written pi times as bright and the two agree. A
// finish's highlight answers the lamps alone (highlight:), as it does there,
// and its reflection is a sharp specular lobe of that strength.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include <glm/gtc/matrix_transform.hpp>

#include <stb_image.h>
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_truetype.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "PovInternal.hpp"

namespace fs = std::filesystem;

namespace strahl::pov {
namespace {

constexpr double kPi = 3.14159265358979323846;
// How steep POV-Ray makes a pattern used as a normal, measured: the slope is
// this times the amount times the pattern's gradient. The patterns made for
// normals have their own (nrmScale).
constexpr double kSlope = 2.0 / 15.0;

std::string num(double x, int digits = 7) {
    if (!std::isfinite(x)) x = x > 0 ? 1e30 : x < 0 ? -1e30 : 0.0;
    if (std::fabs(x) < 1e-12) return "0";
    const double r = std::round(x);
    if (std::fabs(x - r) < 1e-9 * std::max(1.0, std::fabs(x)) && std::fabs(r) < 1e9) {
        char b[32];
        std::snprintf(b, sizeof b, "%.0f", r);
        return std::strcmp(b, "-0") == 0 ? "0" : b;
    }
    char b[48];
    std::snprintf(b, sizeof b, "%.*g", digits, x);
    return b;
}

std::string vec(const glm::dvec3& v, int digits = 7) {
    return "[" + num(v.x, digits) + ", " + num(v.y, digits) + ", " + num(v.z, digits) + "]";
}

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps * std::max({1.0, std::fabs(a), std::fabs(b)}); }
bool nearV(const glm::dvec3& a, const glm::dvec3& b) { return near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z); }

bool isIdentity(const glm::dmat4& m) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (std::fabs(m[c][r] - (c == r ? 1.0 : 0.0)) > 1e-9) return false;
    return true;
}

// How much a transform scales, taken over all directions.
double scaleOf(const glm::dmat4& m) { return std::cbrt(std::fabs(glm::determinant(glm::dmat3(m)))); }

std::string indentBy(const std::string& s, int n) {
    const std::string pad(static_cast<std::size_t>(n), ' ');
    std::string out;
    std::size_t at = 0;
    while (at <= s.size()) {
        const std::size_t e = s.find('\n', at);
        const std::string line = s.substr(at, e == std::string::npos ? std::string::npos : e - at);
        out += (line.empty() ? "" : pad) + line;
        if (e == std::string::npos) break;
        out += "\n";
        at = e + 1;
    }
    return out;
}

// name { children; values and properties }, on one line when it fits.
struct Block {
    std::string head;
    std::vector<std::string> kids;
    std::vector<std::string> items;

    static bool named(const std::string& i) {
        std::size_t n = 0;
        while (n < i.size() && (std::isalnum(static_cast<unsigned char>(i[n])) || i[n] == '_')) ++n;
        return n > 0 && n < i.size() && i[n] == ':';
    }
    std::string str() const {
        std::string flat = head + " {";
        bool multi = !kids.empty();
        for (std::size_t i = 0; i < items.size(); ++i) {
            flat += (i ? ", " : " ") + items[i];
            multi = multi || items[i].find('\n') != std::string::npos;
        }
        flat += " }";
        if (!multi && flat.size() <= 108) return items.empty() ? head + " {}" : flat;
        std::string s = head + " {\n";
        for (const std::string& k : kids) s += indentBy(k, 4) + "\n";
        // Values without a name in one line: a -1 on a line of its own would be
        // taken off the line before.
        std::string plain;
        for (const std::string& i : items) if (!named(i)) plain += (plain.empty() ? "" : ", ") + i;
        if (!plain.empty()) s += indentBy(plain, 4) + ",\n";
        for (const std::string& i : items) if (named(i)) s += indentBy(i, 4) + "\n";
        return s + "}";
    }
};

// What the channels of a surface are.
// Raw is the pigment itself, what a transparent layer tints by; Color is what
// the finish makes of it.
enum Ch { Color, Raw, Filt, Trans, Metal, Spec, Tint, High, Bril, Glow, Bump, kChannels };
int width(Ch c) { return c == Color || c == Raw || c == Glow || c == High || c == Spec || c == Tint ? 3 : 1; }

// A value of a channel at a point: known now, or an expression.
struct Ex {
    bool known = true;
    glm::dvec3 c{0.0};
    std::string code;
    static Ex of(double x) { Ex e; e.c = glm::dvec3(x); return e; }
    static Ex of(const glm::dvec3& x) { Ex e; e.c = x; return e; }
    static Ex expr(std::string s) { Ex e; e.known = false; e.code = std::move(s); return e; }
    bool zero() const { return known && nearV(c, glm::dvec3(0.0)); }
};

bool same(const Ex& a, const Ex& b) {
    return a.known == b.known && (a.known ? nearV(a.c, b.c) : a.code == b.code);
}

std::string text(const Ex& e, Ch ch) {
    if (!e.known) return e.code;
    return width(ch) == 3 ? vec(e.c, 5) : num(e.c.x, 5);
}

// The functions of povray.strahl that stand for functions.inc's internals.
struct LibFn { const char* name; int args; };
constexpr LibFn kLib[] = {
    {"f_sphere", 4}, {"f_r", 3}, {"f_th", 3}, {"f_ph", 3}, {"f_torus", 5}, {"f_ellipsoid", 6},
    {"f_rounded_box", 7}, {"f_superellipsoid", 5}, {"f_paraboloid", 4}, {"f_noise3d", 3},
    {"f_noise_generator", 4}, {"f_helix1", 10}, {"f_ridged_mf", 9}, {"f_hetero_mf", 9},
};

// A function's body as it is written: lets, then the value.
struct Code {
    std::vector<std::string> lines;
    bool ext = false;   // uses n or uv: the function takes (p, n, uv)
    std::map<std::string, int> count;
    std::string let(const std::string& stem, const std::string& expr) {
        const int n = ++count[stem];
        const std::string name = n == 1 ? stem : stem + std::to_string(n);
        lines.push_back("let " + name + " = " + expr);
        return name;
    }
};

// A channel of one texture node: known, or a function of the point in the
// node's own space.
struct Chan {
    bool known = true;
    glm::dvec3 c{0.0};
    std::string fn;
    bool ext = false;
};

bool simple(const std::string& s) {
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.')) return false;
    return !s.empty();
}

class Writer {
public:
    Writer(Scene& sc, const fs::path& file, const ImportOptions& opt) : m_sc(sc), m_file(file), m_opt(opt) {
        m_linear = sc.linearColours();
        const Vocabulary& v = vocabulary();
        for (const auto* list : {&v.keywords, &v.objects, &v.functions})
            for (const std::string& s : *list) m_used.insert(s);
        for (const char* s : {"white", "black", "red", "green", "blue", "yellow", "orange", "cyan", "magenta", "purple",
                              "brown", "pink", "ivory", "chrome", "mirror", "silver", "gold", "copper", "brass",
                              "steel", "aluminium", "water", "crystal", "diamond", "pi", "tau", "e", "inf", "x", "y",
                              "z", "time", "frame", "frames", "p", "n", "uv", "v", "q", "srgb", "main"})
            m_used.insert(s);
        // The library's own names.
        for (const char* s : {"pov_albedo", "pov_gray", "pov_int", "pov_fmod", "pov_noise", "pov_turbulence",
                              "pov_warp", "pov_wrap", "pov_triangle_wave", "pov_sine_wave", "pov_scallop_wave",
                              "pov_cubic_wave", "pov_marble", "pov_wood", "pov_agate", "pov_granite", "pov_leopard",
                              "pov_spherical", "pov_cylindrical", "pov_planar", "pov_boxed", "pov_radial",
                              "pov_cells", "pov_crackle", "pov_crackle_solid", "pov_wrinkles", "pov_dents",
                              "pov_ripples", "pov_waves", "pov_quilted", "pov_spiral", "pov_hexagon", "pov_brick",
                              "pov_prism", "pov_cone_prism", "pov_repeat", "pov_through", "pov_texel", "pov_lathe", "pov_superellipsoid", "pov_height_field"})
            m_used.insert(s);
        for (const LibFn& f : kLib) m_used.insert(f.name);
    }

    std::string run(int& objects, int& lights, int& textures, std::string* data) {
        // Which declared objects are used as CSG operands: those must be
        // written as solids, not as meshes.
        for (const PObjP& o : m_sc.items) markCsg(*o, false);

        m_mirror = true;
        if (m_sc.camera) {
            const PCamera& c = *m_sc.camera;
            const glm::dvec3 d = c.lookAtSet ? glm::dvec3(0, 0, 1) : c.direction;
            // right, up and direction the other way round: the author made
            // the axes right-handed, as they are here.
            const glm::dvec3 up = c.lookAtSet ? glm::dvec3(0, 1, 0) : c.up;
            m_mirror = glm::dot(glm::cross(c.right, up), d) > 0.0;
        }
        const bool scene = !m_sc.items.empty() || m_sc.camera;
        sceneScale();
        ambientFill();

        std::vector<std::string> body;
        if (scene) {
            body.push_back(camera());
            std::vector<PObjP> items = m_sc.items;
            for (const std::string& s : places(items, false)) body.push_back(s);
            for (const PObjP& o : items) {
                const std::string s = object(*o, false, false);
                if (!s.empty()) body.push_back(s);
            }
        } else {
            // An include file of its own: everything it declares.
            for (const Decl& d : m_sc.decls) {
                if (d.file != 0) continue;
                switch (d.kind) {
                case Decl::Object: {
                    const auto* o = static_cast<const PObj*>(d.what.get());
                    if (o->kind != "light_source") declareObject(*o);
                    break;
                }
                case Decl::Texture: declareMaterial(*static_cast<const Pig*>(d.what.get())); break;
                case Decl::Pigment: chan(*static_cast<const Pig*>(d.what.get()), Color, d.name); break;
                case Decl::Normal:  chan(*static_cast<const Pig*>(d.what.get()), Bump, d.name); break;
                case Decl::Function: function(*std::static_pointer_cast<const PFunc>(d.what)); break;
                }
            }
        }

        std::string setting;
        if (scene) {
            setting = render() + "\n" + sky() + "\n";
            if (m_sc.fog && m_sc.fogDistance > 0.0) setting += fog() + "\n";
            setting += "\n";
        }
        std::string group;
        if (scene) {
            Block g;
            g.head = "group";
            g.kids = body;
            if (m_needDefault) g.items.push_back("material: " + defaultMaterial());
            if (m_mirror) g.items.push_back("scale: [1, 1, -1]");
            group = g.str();
        }
        std::string out = header(scene) + "import \"povray\"\n";
        if (data && !m_opt.dataName.empty() && m_bulk.size() > 100000) {
            *data = "// The long lists of " + m_file.filename().string() + ", imported from POV-Ray: meshes, and where copies stand.\n\n" + m_bulk;
            out += "import \"" + m_opt.dataName + "\"\n\n" + setting;
        } else {
            out += "\n" + setting;
            if (!m_bulk.empty())
                out += "// --- Meshes, and where copies stand --------------------------------------------------\n" + m_bulk + "\n";
        }
        if (!m_decls.empty()) {
            out += scene ? "// --- What the scene declares -------------------------------------------------------\n" : "";
            out += m_decls + "\n";
        }
        if (scene) {
            out += "// --- The scene -----------------------------------------------------------------------\n";
            if (m_mirror)
                out += "// POV-Ray's axes are left-handed: the group mirrors z, so the numbers in it are the .pov's.\n";
            out += group + "\n";
        }
        objects = m_objects;
        lights = m_lights;
        textures = m_materials;
        return out;
    }

private:
    Scene& m_sc;
    fs::path m_file;
    const ImportOptions& m_opt;
    bool m_linear = true, m_mirror = true, m_needDefault = false, m_sunTaken = false;
    double m_sceneRadius = 10.0, m_fill = 0.0;
    glm::dvec3 m_target{0.0};
    int m_objects = 0, m_lights = 0, m_materials = 0;
    std::string m_decls;
    std::string m_bulk;                                       // long lists, declared by name
    std::unordered_set<std::string> m_used;
    std::unordered_map<const void*, std::string> m_names;     // declared things already written
    std::unordered_map<const Pig*, std::string> m_base;       // the stem of a node's functions
    std::map<std::pair<const Pig*, int>, Chan> m_chans;
    std::set<const PObj*> m_inCsg;
    std::unordered_set<std::string> m_warned;
    std::vector<std::shared_ptr<const void>> m_keep;          // nodes made here
    int m_anon = 0, m_meshes = 0;

    void warn(const std::string& key, const std::string& msg) {
        if (m_warned.insert(key).second) m_sc.warnings.push_back(msg);
    }

    // --- Names ---------------------------------------------------------------
    std::string unique(const std::string& want) {
        std::string s;
        for (char c : want) s += std::isalnum(static_cast<unsigned char>(c)) || c == '_' ? c : '_';
        if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0]))) s = "_" + s;
        if (m_used.insert(s).second) return s;
        for (int i = 2;; ++i) {
            const std::string t = s + "_" + std::to_string(i);
            if (m_used.insert(t).second) return t;
        }
    }

    void declare(const std::string& s) { m_decls += s + "\n"; }

    // A list, by name when it is long.
    std::string list(const std::string& hint, const std::string& body) {
        if (body.size() < 1500) return "[\n    " + body + "\n]";
        const std::string name = unique(hint);
        m_bulk += "let " + name + " = [\n    " + body + "\n]\n";
        return name;
    }

    // --- Copies ------------------------------------------------------------------
    static bool moves(const PObj& o) {   // nothing of its own but transforms
        return o.textures.empty() && o.clip.empty() && !o.interior && !o.noShadow && !o.noImage && !o.inverse;
    }
    static bool copy(const PObj& o) {
        return o.kind == "ref" && o.base && o.base->kind != "light_source" && o.base->kind != "skip" && moves(o);
    }
    using Placed = std::vector<std::pair<const PObj*, glm::dmat4>>;
    static bool gather(const PObj& o, const glm::dmat4& outer, Placed& out) {
        if (copy(o)) {
            out.emplace_back(o.base.get(), outer * o.xf.m);
            return true;
        }
        if (o.kind != "union" || !moves(o) || o.children.empty()) return false;
        for (const PObjP& c : o.children)
            if (!gather(*c, outer * o.xf.m, out)) return false;
        return true;
    }

    // Things a union holds again and again -- grass, leaves, a forest -- as a
    // table of where they stand instead of one by one. Takes them out of
    // `kids`; what it returns stands for them.
    std::vector<std::string> places(std::vector<PObjP>& kids, bool nested) {
        constexpr std::size_t kMany = 12;
        if (kids.size() < kMany) return {};
        std::unordered_map<const PObj*, std::size_t> count;
        std::vector<Placed> of(kids.size());
        for (std::size_t i = 0; i < kids.size(); ++i) {
            if (!gather(*kids[i], glm::dmat4(1.0), of[i])) of[i].clear();
            for (const auto& [base, m] : of[i]) ++count[base];
        }
        std::vector<const PObj*> order;
        std::unordered_map<const PObj*, std::vector<glm::dmat4>> at;
        std::vector<PObjP> rest;
        for (std::size_t i = 0; i < kids.size(); ++i) {
            bool all = !of[i].empty();
            for (const auto& [base, m] : of[i]) all = all && count[base] >= kMany;
            if (!all) { rest.push_back(kids[i]); continue; }
            for (const auto& [base, m] : of[i]) {
                if (at[base].empty()) order.push_back(base);
                at[base].push_back(m);
            }
            if (!nested) ++m_objects;
        }
        std::vector<std::string> out;
        for (const PObj* base : order) {
            if (!nested && bare(*base)) m_needDefault = true;
            const std::string name = declareObject(*base);
            std::string rows;
            const std::vector<glm::dmat4>& all = at[base];
            for (std::size_t i = 0; i < all.size(); ++i)
                rows += (i == 0 ? "" : ",\n    ") + matrix(all[i], 6);
            out.push_back("for m in " + list(name + "_places", rows) + " { " + name + " { matrix: m } }");
        }
        kids = std::move(rest);
        return out;
    }

    // --- Points and transforms -------------------------------------------------
    // A point expression put through a transform, as plainly as it can be said.
    static std::string affine(const glm::dmat4& m, const std::string& p) {
        if (isIdentity(m)) return p;
        const glm::dmat3 l(m);
        const glm::dvec3 t(m[3]);
        bool diagonal = true;
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r)
                if (c != r && std::fabs(l[c][r]) > 1e-9) diagonal = false;
        const bool moved = !nearV(t, glm::dvec3(0.0));
        const std::string shift = moved ? " + " + vec(t) : "";
        const std::string q = simple(p) || p[0] == '[' || p.back() == ')' ? p : "(" + p + ")";
        if (diagonal) {
            const glm::dvec3 s(l[0][0], l[1][1], l[2][2]);
            if (nearV(s, glm::dvec3(1.0))) return q + shift;
            if (near(s.x, s.y) && near(s.x, s.z)) return q + " * " + num(s.x) + shift;
            return q + " * " + vec(s) + shift;
        }
        std::string r = "[";
        for (int row = 0; row < 3; ++row)
            r += std::string(row ? ", " : "") + "dot(" + p + ", " + vec({l[0][row], l[1][row], l[2][row]}) + ")";
        return r + "]" + shift;
    }

    static void ops(const std::vector<XfOp>& list, std::vector<std::string>& items, std::size_t from = 0) {
        for (std::size_t i = from; i < list.size(); ++i) {
            const XfOp& op = list[i];
            switch (op.kind) {
            case XfOp::Translate:
                if (!nearV(op.v, glm::dvec3(0.0))) items.push_back("translate: " + vec(op.v));
                break;
            case XfOp::Rotate:
                if (!nearV(op.v, glm::dvec3(0.0))) items.push_back("rotate: " + vec(op.v));
                break;
            case XfOp::Scale:
                if (nearV(op.v, glm::dvec3(1.0))) break;
                items.push_back("scale: " + (near(op.v.x, op.v.y) && near(op.v.x, op.v.z) ? num(op.v.x) : vec(op.v)));
                break;
            case XfOp::Matrix:
                if (!isIdentity(op.m)) items.push_back("matrix: " + matrix(op.m));
                break;
            }
        }
    }

    static std::string matrix(const glm::dmat4& m, int digits = 8) {
        std::string s = "[";
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 3; ++r) s += (c || r ? ", " : "") + num(m[c][r], digits);
        return s + "]";
    }

    // The steps that undo `m`, of which `steps` are the steps when there are any.
    static std::vector<XfOp> undo(const glm::dmat4& m, const std::vector<XfOp>& steps) {
        std::vector<XfOp> out;
        // The first steps of the object's whose product is m.
        glm::dmat4 acc(1.0);
        std::size_t n = 0;
        bool found = isIdentity(m);
        for (; !found && n < steps.size(); ) {
            acc = steps[n].matrix() * acc;
            ++n;
            bool eq = true;
            for (int c = 0; c < 4 && eq; ++c)
                for (int r = 0; r < 4 && eq; ++r) eq = near(acc[c][r], m[c][r]);
            found = eq;
        }
        if (!found) {
            XfOp op;
            op.kind = XfOp::Matrix;
            op.m = glm::inverse(m);
            out.push_back(op);
            return out;
        }
        for (std::size_t i = n; i-- > 0;) {
            XfOp op = steps[i];
            switch (op.kind) {
            case XfOp::Translate: op.v = -op.v; out.push_back(op); break;
            case XfOp::Scale: op.v = glm::dvec3(1.0) / op.v; out.push_back(op); break;
            case XfOp::Matrix: op.m = glm::inverse(op.m); out.push_back(op); break;
            case XfOp::Rotate:
                // Undone an axis at a time, the last first.
                for (int a = 2; a >= 0; --a)
                    if (op.v[a] != 0.0) {
                        XfOp r;
                        r.kind = XfOp::Rotate;
                        r.v[a] = -op.v[a];
                        out.push_back(r);
                    }
                break;
            }
        }
        return out;
    }

    std::string colour(const glm::dvec3& c) const {   // for lights and skies
        return m_linear ? "srgb(" + vec(c, 5) + ")" : vec(c, 5);
    }

    // --- Functions -----------------------------------------------------------------
    // One of the scene's functions as a Strahl fn; its name.
    std::string function(const PFunc& f) {
        auto it = m_names.find(&f);
        if (it != m_names.end()) return it->second;
        if (f.kind == PFunc::Internal)   // the library has it under the same name
            for (const LibFn& l : kLib) if (f.internal == l.name) return f.internal;
        const std::string name = unique(f.name.empty() ? "function" + std::to_string(++m_anon) : f.name);
        m_names[&f] = name;
        std::vector<std::string> params = paramNames(f);
        std::string list;
        for (const std::string& p : params) list += (list.empty() ? "" : ", ") + p;
        const std::string body = functionBody(f, params);
        declare("fn " + name + "(" + list + (body[0] == '{' ? ") " : ") = ") + body);
        return name;
    }

    static std::vector<std::string> paramNames(const PFunc& f) {
        static const std::unordered_set<std::string> words = {
            "let", "fn", "if", "else", "for", "in", "while", "return", "break", "continue", "import",
            "true", "false", "nil", "and", "or", "not"};
        std::vector<std::string> out;
        for (const std::string& p : f.params) out.push_back(words.count(p) ? p + "_" : p);
        while (out.size() < 3 && f.kind != PFunc::Expr) out.push_back(std::string(1, static_cast<char>('x' + out.size())));
        return out;
    }

    std::string functionBody(const PFunc& f, const std::vector<std::string>& params) {
        switch (f.kind) {
        case PFunc::Expr: return f.body ? fcode(*f.body, params).first : "0";
        case PFunc::Internal: {
            std::vector<std::string> a = params;
            return internal(f, a);
        }
        case PFunc::Pigment: {
            const Ex e = use(*f.pigment, Color, point(params), f.name.empty() ? "pigment" : f.name);
            return text(e, Color);
        }
        case PFunc::Pattern: {
            Code c;
            const std::string v = patternValue(f.pigment->pat, affine(glm::inverse(f.pigment->xf.m), point(params)), c, f.name);
            if (c.lines.empty()) return v;
            std::string s = "{\n";
            for (const std::string& l : c.lines) s += "    " + l + "\n";
            return s + "    " + v + "\n}";
        }
        }
        return "0";
    }

    static std::string point(const std::vector<std::string>& a) {
        return "[" + a[0] + ", " + a[1] + ", " + a[2] + "]";
    }

    std::string internal(const PFunc& f, const std::vector<std::string>& a) {
        for (const LibFn& l : kLib)
            if (f.internal == l.name) {
                std::string s = f.internal + "(";
                for (int i = 0; i < l.args; ++i)
                    s += (i ? ", " : "") + (i < static_cast<int>(a.size()) ? a[static_cast<std::size_t>(i)] : std::string("0"));
                return s + ")";
            }
        warn("fn " + f.internal, "the function " + (f.internal.empty() ? std::string("internal()") : f.internal) +
                                     "() of functions.inc has no counterpart yet and is taken as 0");
        return "0";
    }

    // A function's expression. The second is how tightly it binds: 1 sum,
    // 2 product, 3 unary, 4 a word or a call.
    using Bound = std::pair<std::string, int>;
    static std::string wrap(const Bound& b, int at) { return b.second < at ? "(" + b.first + ")" : b.first; }

    Bound fcode(const FNode& n, const std::vector<std::string>& params) {
        const auto arg = [&](std::size_t i, int at = 0) { return wrap(fcode(*n.args[i], params), at); };
        switch (n.k) {
        case FNode::Num: return {num(n.num), n.num < 0 ? 3 : 4};
        case FNode::Param:
            return {n.index < static_cast<int>(params.size()) ? params[static_cast<std::size_t>(n.index)] : "0", 4};
        case FNode::Unary:
            if (n.op == "-") return {"-" + arg(0, 3), 3};
            return {"(1 - abs(sign(" + arg(0) + ")))", 4};
        case FNode::Binary: {
            const std::string& o = n.op;
            if (o == "+" || o == "-") return {arg(0, 1) + " " + o + " " + arg(1, 2), 1};
            if (o == "*" || o == "/") return {arg(0, 2) + " " + o + " " + arg(1, 3), 2};
            if (o == "&") return {"min(abs(sign(" + arg(0) + ")), abs(sign(" + arg(1) + ")))", 4};
            if (o == "|") return {"max(abs(sign(" + arg(0) + ")), abs(sign(" + arg(1) + ")))", 4};
            const std::string op = o == "=" ? "==" : o;
            return {"(if " + arg(0, 1) + " " + op + " " + arg(1, 1) + " { 1 } else { 0 })", 4};
        }
        case FNode::Ternary:
            return {"(if " + arg(0, 1) + " != 0 { " + arg(1) + " } else { " + arg(2) + " })", 4};
        case FNode::Member: {
            const FNode& in = *n.args[0];
            const std::string v = arg(0, 4);
            if (n.op == "gray" || n.op == "grey") return {"pov_gray(" + v + ")", 4};
            if (n.op == "red" || n.op == "x" || n.op == "u") return {v + ".x", 4};
            if (n.op == "green" || n.op == "y" || n.op == "v") return {v + ".y", 4};
            if (n.op == "blue" || n.op == "z") return {v + ".z", 4};
            if (n.op == "hf") return {"pov_gray(" + v + ")", 4};
            (void)in;
            return {"0", 4};   // filter, transmit
        }
        case FNode::Call: break;
        }
        std::vector<std::string> a;
        for (std::size_t i = 0; i < n.args.size(); ++i) a.push_back(arg(i));
        const auto A = [&](std::size_t i) { return i < a.size() ? a[i] : std::string("0"); };
        const auto call = [&](const std::string& f) {
            std::string s = f + "(";
            for (std::size_t i = 0; i < a.size(); ++i) s += (i ? ", " : "") + a[i];
            return s + ")";
        };
        if (n.fn) {
            if (n.fn->kind == PFunc::Internal) return {internal(*n.fn, a), 4};
            return {call(function(*n.fn)), 4};
        }
        const std::string& f = n.op;
        if (f == "sin" || f == "cos" || f == "tan") return {f + "(degrees(" + A(0) + "))", 4};
        if (f == "asin" || f == "acos" || f == "atan") return {"radians(" + f + "(" + A(0) + "))", 4};
        if (f == "atan2") return {"radians(atan2(" + A(0) + ", " + A(1) + "))", 4};
        if (f == "ln") return {"log(" + A(0) + ")", 4};
        if (f == "log") return {"log10(" + A(0) + ")", 4};
        if (f == "int") return {"pov_int(" + A(0) + ")", 4};
        if (f == "mod") return {"pov_fmod(" + A(0) + ", " + A(1) + ")", 4};
        if (f == "div") return {"pov_int(" + arg(0, 2) + " / " + arg(1, 3) + ")", 4};
        if (f == "pow") {
            // Small whole powers of something short are cheaper multiplied out.
            const FNode& e = *n.args[1];
            if (e.k == FNode::Num && simple(A(0))) {
                if (e.num == 2) return {A(0) + " * " + A(0), 2};
                if (e.num == 3) return {A(0) + " * " + A(0) + " * " + A(0), 2};
                if (e.num == 4) return {A(0) + " * " + A(0) + " * " + A(0) + " * " + A(0), 2};
            }
            return {call("pow"), 4};
        }
        if (f == "sinh") return {"((exp(" + A(0) + ") - exp(-(" + A(0) + "))) / 2)", 4};
        if (f == "cosh") return {"((exp(" + A(0) + ") + exp(-(" + A(0) + "))) / 2)", 4};
        if (f == "tanh") return {"(1 - 2 / (exp(2 * (" + A(0) + ")) + 1))", 4};
        if (f == "asinh") return {"log(" + A(0) + " + sqrt((" + A(0) + ") ^ 2 + 1))", 4};
        if (f == "acosh") return {"log(" + A(0) + " + sqrt((" + A(0) + ") ^ 2 - 1))", 4};
        if (f == "atanh") return {"(0.5 * log((1 + " + A(0) + ") / (1 - " + arg(0, 2) + ")))", 4};
        if (f == "select") {
            if (a.size() < 4) return {"(if " + A(0) + " < 0 { " + A(1) + " } else { " + A(2) + " })", 4};
            return {"(if " + A(0) + " < 0 { " + A(1) + " } else if " + A(0) + " == 0 { " + A(2) + " } else { " + A(3) + " })", 4};
        }
        return {call(f), 4};   // abs, ceil, floor, sqrt, exp, min, max, degrees, radians
    }

    // --- Patterns -----------------------------------------------------------------
    // A pattern's value (0..1) at the point `p`, its turbulence and wave done.
    std::string patternValue(const Pattern& pt, std::string p, Code& c, const std::string& hint) {
        const std::string& t = pt.type;
        const bool bends = t == "marble" || t == "wood" || t == "agate";
        const bool turb = !nearV(pt.turb, glm::dvec3(0.0));
        std::string detail;   // octaves, omega, lambda, as far as they are not the defaults
        if (pt.octaves != 6 || !near(pt.omega, 0.5) || !near(pt.lambda, 2.0)) {
            detail = ", " + std::to_string(pt.octaves);
            if (!near(pt.omega, 0.5) || !near(pt.lambda, 2.0)) detail += ", " + num(pt.omega);
            if (!near(pt.lambda, 2.0)) detail += ", " + num(pt.lambda);
        }
        if (turb && !bends && t != "image_map") {
            const bool uni = near(pt.turb.x, pt.turb.y) && near(pt.turb.x, pt.turb.z);
            p = c.let("q", "pov_warp(" + p + ", " + (uni ? num(pt.turb.x) : vec(pt.turb)) + detail + ")");
        } else if (!simple(p)) {
            p = c.let("q", p);
        }
        std::string v;
        bool wraps = false;     // goes past 0..1 by itself
        Wave wave = pt.wave;
        if (t == "gradient") {
            glm::dvec3 d = pt.vec;
            const double l = glm::length(d);
            if (l > 0.0) d /= l;
            if (nearV(d, {1, 0, 0})) v = p + ".x";
            else if (nearV(d, {0, 1, 0})) v = p + ".y";
            else if (nearV(d, {0, 0, 1})) v = p + ".z";
            else v = "dot(" + p + ", " + vec(d) + ")";
            wraps = true;
        } else if (t == "marble") {
            v = turb ? "pov_marble(" + p + ", " + num(pt.turb.x) + detail + ")" : p + ".x";
            wraps = true;
            if (wave == WaveDefault) wave = WaveTriangle;
        } else if (t == "wood") {
            v = turb ? "pov_wood(" + p + ", " + vec(pt.turb) + detail + ")" : "length(" + p + ".xy)";
            wraps = true;
            if (wave == WaveDefault) wave = WaveTriangle;
        } else if (t == "agate") {
            v = pt.f[0] != 0.0 && !near(pt.f[0], 1.0) ? "pov_agate(" + p + ", " + num(pt.f[0]) + ")" : "pov_agate(" + p + ")";
        } else if (t == "spiral1" || t == "spiral2") {
            v = "pov_spiral(" + p + ", " + num(t == "spiral2" ? -pt.f[0] : pt.f[0]) + ")";
            wraps = true;
            if (wave == WaveDefault) wave = WaveTriangle;
        } else if (t == "onion") {
            v = "length(" + p + ")";
            wraps = true;
        } else if (t == "bozo" || t == "spotted" || t == "bumps") v = "pov_noise(" + p + ")";
        else if (t == "crackle") {
            const bool def = nearV(pt.v2, glm::dvec3(0.0)) || nearV(pt.v2, {-1, 1, 0});
            v = pt.solid ? "pov_crackle_solid(" + p + ")" : def ? "crackle(" + p + ")"
                         : "pov_crackle(" + p + ", " + vec(pt.v2) + ")";
        } else if (t == "granite" || t == "leopard" || t == "spherical" || t == "cylindrical" || t == "planar" ||
                   t == "boxed" || t == "radial" || t == "cells" || t == "wrinkles" || t == "dents" ||
                   t == "ripples" || t == "waves" || t == "quilted")
            v = "pov_" + t + "(" + p + ")";
        else if (t == "checker") v = "parity(" + p + ")";
        else if (t == "hexagon") v = "pov_hexagon(" + p + ") / 2";
        else if (t == "brick") v = brick(pt, p);
        else if (t == "slope") {
            c.ext = true;
            glm::dvec3 d = glm::length(pt.vec) > 0.0 ? glm::normalize(pt.vec) : glm::dvec3(0, 1, 0);
            if (m_mirror) d.z = -d.z;   // the tracer's normal is the world's, not the group's
            v = "0.5 + asin(dot(n, " + vec(d) + ")) / 180";
        } else if (t == "function" && pt.function) {
            const PFunc& f = *pt.function;
            const std::vector<std::string> a{p + ".x", p + ".y", p + ".z"};
            if (f.name.empty() && f.kind == PFunc::Expr) v = fcode(*f.body, a).first;
            else if (f.kind == PFunc::Internal) v = internal(f, a);
            else v = function(f) + "(" + a[0] + ", " + a[1] + ", " + a[2] + ")";
            if (f.kind == PFunc::Pigment) v = "pov_gray(" + v + ")";
            wraps = true;
        } else if (t == "pigment_pattern" && pt.pigment) {
            v = "pov_gray(" + text(use(*pt.pigment, Color, p, hint + "_pattern"), Color) + ")";
        } else if (t == "image_map" || t == "image_pattern" || t == "bump_map") {
            v = "pov_gray(" + image(pt, p, c) + ")";
            if (t == "bump_map") {
                // There a slope is so much from one pixel to the next, whatever
                // their size: kSlope counts in pictures.
                int w = 1, h = 1, n = 0;
                if (stbi_info(pt.image.c_str(), &w, &h, &n)) v = num(1.0 / (kSlope * std::max(w, h)), 5) + " * " + v;
            }
        } else if (t == "julia" || t == "mandel" || t == "magnet" || t == "density_file" || t == "object" ||
                   t == "aoi" || t == "facets" || t == "pavement" || t == "tiling" || t == "square" ||
                   t == "triangular" || t == "average") {
            if (t != "average")
                warn("pattern " + t, "the pattern " + t + " has no counterpart and is taken as its middle value");
            v = "0.5";
        } else {
            v = "0.5";
        }
        const bool phased = !near(pt.frequency, 1.0) || !near(pt.phase, 0.0);
        if (phased) {
            if (pt.frequency != 0.0) {
                v = "(" + v + ")" + (near(pt.frequency, 1.0) ? "" : " * " + num(pt.frequency)) +
                    (near(pt.phase, 0.0) ? "" : " + " + num(pt.phase));
                wraps = true;
            }
        }
        if (wraps) v = "pov_wrap(" + v + ")";
        switch (wave) {
        case WaveTriangle: v = "pov_triangle_wave(" + v + ")"; break;
        case WaveSine:     v = "pov_sine_wave(" + v + ")"; break;
        case WaveScallop:  v = "pov_scallop_wave(" + v + ")"; break;
        case WaveCubic: {
            const std::string w = simple(v) ? v : c.let("w", v);
            v = "pov_cubic_wave(" + w + ")";
            break;
        }
        case WavePoly:     if (!near(pt.exponent, 1.0)) v = "pow(" + v + ", " + num(pt.exponent) + ")"; break;
        default: break;
        }
        return v;
    }

    static std::string brick(const Pattern& pt, const std::string& p) {
        const bool size = !nearV(pt.v2, glm::dvec3(0.0)), mortar = pt.f[1] != 0.0;
        if (!size && !mortar) return "pov_brick(" + p + ")";
        return "pov_brick(" + p + ", " + vec(size ? pt.v2 : glm::dvec3(8, 3, 4.5)) +
               (mortar ? ", " + num(pt.f[1]) : "") + ")";
    }

    // A file the scene names, as the script should name it.
    std::string fileName(const std::string& path) const {
        std::error_code ec;
        fs::path p = fs::absolute(path, ec);
        if (!m_opt.outputDir.empty()) {
            const fs::path rel = fs::relative(p, m_opt.outputDir, ec);
            if (!ec && !rel.empty() && rel.native().size() < p.native().size() + 8) p = rel;
        }
        return p.generic_string();
    }

    bool readable(const std::string& path) {
        int w, h, n;
        if (stbi_info(path.c_str(), &w, &h, &n)) return true;
        warn("image " + path, "the image " + path + " cannot be read; it is taken as a mid grey");
        return false;
    }

    // An image's colour at a point, as the file has it (sRGB).
    std::string image(const Pattern& pt, const std::string& p, Code& c, bool alpha = false) {
        if (pt.image.empty() || !readable(pt.image)) return "gray(0.5)";
        std::string uv;
        if (pt.uvMapping) {
            c.ext = true;
            uv = "uv";
        } else if (pt.mapType == 1) {
            uv = "[mod(atan2(" + p + ".z, " + p + ".x), 360) / 360, 0.5 + asin(normalize(" + p + ").y) / 180]";
        } else if (pt.mapType == 2) {
            uv = "[mod(atan2(" + p + ".z, " + p + ".x), 360) / 360, " + p + ".y]";
        } else {
            uv = p + ".xy";
        }
        // Without interpolate POV-Ray shows the picture's own pixels, hard.
        if (!pt.interpolate) {
            int w = 1, h = 1, n = 0;
            stbi_info(pt.image.c_str(), &w, &h, &n);
            uv = "pov_texel(" + uv + ", [" + std::to_string(w) + ", " + std::to_string(h) + "])";
        }
        return (alpha ? "texture_alpha" : "texture") + std::string("(load_image(\"") + fileName(pt.image) + "\"), " + uv + ")";
    }

    // Values at positions along a pattern's value, blended as POV-Ray's maps do.
    std::string blend(const std::string& value, const std::vector<double>& at, const std::vector<Ex>& ex, Ch ch, Code& c) {
        bool allKnown = true, allSame = true;
        for (std::size_t i = 0; i < ex.size(); ++i) {
            allKnown = allKnown && ex[i].known;
            allSame = allSame && same(ex[i], ex[0]);
        }
        if (allSame) return text(ex[0], ch);
        if (allKnown) {
            if (ex.size() == 2 && near(at[0], 0.0) && near(at[1], 1.0))
                return "mix(" + text(ex[0], ch) + ", " + text(ex[1], ch) + ", " + value + ")";
            std::string s = "ramp(" + value + ", [";
            for (std::size_t i = 0; i < ex.size(); ++i)
                s += (i ? ", " : "") + std::string("[") + num(at[i], 6) + ", " + vec(ex[i].c, 5) + "]";
            return s + "])" + (width(ch) == 3 ? "" : ".x");
        }
        const std::string v = simple(value) ? value : c.let("v", value);
        struct Part { double to; std::string code; };
        std::vector<Part> parts;
        const auto add = [&](double to, const std::string& code) {
            if (!parts.empty() && parts.back().code == code) parts.back().to = to;
            else parts.push_back({to, code});
        };
        if (at[0] > 0.0) add(at[0], text(ex[0], ch));
        for (std::size_t i = 0; i + 1 < ex.size(); ++i) {
            const double a = at[i], b = at[i + 1];
            if (b - a < 1e-9) continue;
            if (same(ex[i], ex[i + 1])) { add(b, text(ex[i], ch)); continue; }
            std::string f = near(a, 0.0) ? v : "(" + v + " - " + num(a) + ")";
            if (!near(b - a, 1.0)) f += " / " + num(b - a);
            add(b, "mix(" + text(ex[i], ch) + ", " + text(ex[i + 1], ch) + ", " + f + ")");
        }
        if (at.back() < 1.0) add(2.0, text(ex.back(), ch));
        if (parts.empty()) return text(ex.back(), ch);
        std::string s;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            if (i + 1 == parts.size()) {
                s += parts.size() == 1 ? parts[i].code : "{ " + parts[i].code + " }";
            } else {
                s += "if " + v + " < " + num(parts[i].to) + " { " + parts[i].code + " } else ";
            }
        }
        return s;
    }

    // --- Channels of pigments, normals and textures ----------------------------------
    static const Pig& content(const Pig& n) { return n.origin ? *n.origin : n; }

    // A node's channel at a point of the space the node is used in.
    Ex use(const Pig& node, Ch ch, const std::string& p, const std::string& hint) {
        const Pig& c = content(node);
        const Chan& k = chan(c, ch, hint);
        // Reached the same content through a chain: its own steps are part of
        // the node's.
        if (k.known) {
            Ex e = Ex::of(k.c);
            if (ch == Bump) e.c *= scaleOf(node.xf.m);
            return e;
        }
        std::string call = k.fn + "(" + place(node, p) + (k.ext ? ", n, uv" : "") + ")";
        if (ch == Bump) {
            const double s = scaleOf(node.xf.m);
            if (!near(s, 1.0, 1e-6)) call = num(s, 5) + " * " + call;
        }
        return Ex::expr(call);
    }

    // A point of the space a node is used in, in the node's own: its
    // transforms undone, its warps on the way.
    static std::string place(const Pig& node, const std::string& p) {
        const std::vector<Warp>& warps = content(node).pat.warps;
        if (warps.empty()) return affine(glm::inverse(node.xf.m), p);
        std::string q = p;
        std::size_t done = node.xf.ops.size();   // the steps from here on are undone
        const auto back = [&](std::size_t to) {
            glm::dmat4 m(1.0);
            for (std::size_t i = to; i < done; ++i) m = node.xf.ops[i].matrix() * m;
            q = affine(glm::inverse(m), q);
            done = to;
        };
        for (std::size_t i = warps.size(); i-- > 0;) {
            const Warp& w = warps[i];
            back(std::min(w.at, done));
            if (w.kind == Warp::Turbulence) {
                const bool uni = near(w.turb.x, w.turb.y) && near(w.turb.x, w.turb.z);
                q = "pov_warp(" + q + ", " + (uni ? num(w.turb.x) : vec(w.turb)) + ", " + std::to_string(w.octaves) + ", " +
                    num(w.omega) + ", " + num(w.lambda) + ")";
            } else {
                q = "pov_repeat(" + q + ", " + vec({w.axis == 0, w.axis == 1, w.axis == 2}) + ", " + num(w.width) + ", " +
                    vec(w.offset) + ", " + vec(w.flip) + ")";
            }
        }
        back(0);
        return q;
    }

    static const char* suffix(const Pig& c, Ch ch) {
        switch (ch) {
        case Color: return c.kind == Pig::Texture ? "_color" : "";
        case Raw:   return c.kind == Pig::Texture ? "_pigment" : "";
        case Filt:  return "_filter";
        case Trans: return "_transmit";
        case Metal: return "_metallic";
        case Spec:  return "_specular";
        case Tint:  return "_film";
        case High:  return "_highlight";
        case Bril:  return "_brilliance";
        case Glow:  return "_glow";
        case Bump:  return c.kind == Pig::Texture ? "_bump" : "";
        default:    return "";
        }
    }

    const Chan& chan(const Pig& c, Ch ch, const std::string& hint) {
        if (ch == Raw && c.kind == Pig::Pigment) ch = Color;
        const auto key = std::make_pair(&c, static_cast<int>(ch));
        auto it = m_chans.find(key);
        if (it != m_chans.end()) return it->second;
        std::string& base = m_base[&c];
        if (base.empty()) base = c.name.empty() ? hint : c.name;
        const std::string stem = base;

        Code code;
        Ex e;
        bool alias = false;
        std::string aliasFn;
        bool aliasExt = false;
        switch (c.kind) {
        case Pig::Pigment: e = pigmentChannel(c, ch, code, stem); break;
        case Pig::Normal:  e = ch == Bump ? normalChannel(c, code, stem) : Ex::of(0.0); break;
        case Pig::Texture: e = textureChannel(c, ch, code, stem, alias, aliasFn, aliasExt); break;
        }
        Chan k;
        if (alias) {
            k.known = false;
            k.fn = aliasFn;
            k.ext = aliasExt;
        } else if (e.known) {
            k.c = e.c;
        } else {
            k.known = false;
            for (const std::string& l : code.lines) if (l.find(", n, uv)") != std::string::npos) code.ext = true;
            if (e.code.find(", n, uv)") != std::string::npos) code.ext = true;
            k.ext = code.ext;
            k.fn = unique(stem + suffix(c, ch));
            const std::string sig = "fn " + k.fn + (k.ext ? "(p, n, uv)" : "(p)");
            if (code.lines.empty() && e.code.rfind("if ", 0) != 0 && e.code.size() < 100) {
                declare(sig + " = " + e.code);
            } else {
                std::string s = sig + " {\n";
                for (const std::string& l : code.lines) s += "    " + l + "\n";
                std::string body = e.code;
                // A chain of ifs, a line each.
                if (body.rfind("if ", 0) == 0) {
                    std::string nl;
                    std::size_t at = 0, f;
                    while ((f = body.find(" } else ", at)) != std::string::npos) {
                        nl += body.substr(at, f - at) + " }\n    else ";
                        at = f + 8;
                    }
                    body = nl + body.substr(at);
                }
                declare(s + "    " + body + "\n}");
            }
        }
        return m_chans[key] = k;
    }

    // The colour maps POV-Ray's patterns have when they are given none.
    static std::vector<Pig::Entry> defaultMap(const std::string& t) {
        const auto e = [](double v, double r, double g, double b) {
            Pig::Entry x;
            x.v = v;
            x.c.c[0] = r; x.c.c[1] = g; x.c.c[2] = b;
            return x;
        };
        if (t == "bozo") return {e(.4, 1, 1, 1), e(.4, 0, 1, 0), e(.6, 0, 1, 0), e(.6, 0, 0, 1), e(.8, 0, 0, 1), e(.8, 1, 0, 0)};
        if (t == "marble") return {e(0, .9, .8, .8), e(.9, .9, .08, .08), e(.9, 0, 0, 0)};
        if (t == "wood") return {e(.6, .666, .312, .2), e(.6, .4, .133, .066)};
        if (t == "agate") return {e(0, 1, 1, 1), e(.5, .95, .75, .5), e(.5, .9, .7, .5), e(.6, .9, .7, .4), e(.6, 1, .7, .4), e(1, .6, .3, 0)};
        if (t == "radial") return {e(0, 0, 1, 1), e(1.0 / 3, 1, 1, 0), e(2.0 / 3, 1, 0, 1), e(1, 0, 1, 1)};
        return {e(0, 0, 0, 0), e(1, 1, 1, 1)};
    }

    static glm::dvec3 pick(const Colour& c, Ch ch) {
        return ch == Color ? c.rgb() : glm::dvec3(ch == Filt ? c.c[3] : ch == Trans ? c.c[4] : 0.0);
    }

    Ex pigmentChannel(const Pig& c, Ch ch, Code& code, const std::string& stem) {
        if (ch == Raw) ch = Color;
        if (ch != Color && ch != Filt && ch != Trans) return Ex::of(0.0);
        if (c.plain()) return Ex::of(pick(c.color, ch));
        const std::string& t = c.pat.type;
        if (t == "checker" || t == "hexagon" || t == "brick" || t == "square" || t == "triangular")
            return listChannel(c, ch, code, stem);
        if (t == "image_map") {
            if (ch == Filt) return Ex::of(c.pat.filterAll);
            std::string p = "p";
            if (!nearV(c.pat.turb, glm::dvec3(0.0))) p = code.let("q", "pov_warp(p, " + vec(c.pat.turb) + ")");
            if (ch == Trans) {
                int w = 0, h = 0, n = 0;
                const bool alpha = stbi_info(c.pat.image.c_str(), &w, &h, &n) && (n == 2 || n == 4);
                if (!alpha && !c.pat.once) return Ex::of(c.pat.transmitAll);
                std::string solid;   // how much of it is there: its alpha, and inside the picture when it is there once
                if (alpha) solid = image(c.pat, p, code, true);
                if (c.pat.transmitAll != 0.0) solid = (solid.empty() ? "" : solid + " * ") + num(1.0 - c.pat.transmitAll);
                if (c.pat.once) {
                    const std::string u = p + ".x", v = p + ".y";
                    solid += (solid.empty() ? "" : " * ") + std::string("step(0, ") + u + ") * step(" + u + ", 1) * step(0, " + v +
                             ") * step(" + v + ", 1)";
                }
                return Ex::expr("1 - " + solid);
            }
            const std::string s = image(c.pat, p, code);
            return Ex::expr(m_linear && s.rfind("texture(", 0) == 0 ? "pow(" + s + ", 2.2)" : s);
        }
        std::vector<Pig::Entry> map = c.map.empty() ? defaultMap(t) : c.map;
        if (t == "average") {
            std::string s;
            double w = 0.0;
            for (std::size_t i = 0; i < map.size(); ++i) {
                const Ex e = map[i].node ? use(*map[i].node, ch, "p", stem + "_" + std::to_string(i + 1)) : Ex::of(pick(map[i].c, ch));
                s += (i ? " + " : "") + num(map[i].v) + " * " + text(e, ch);
                w += map[i].v;
            }
            return Ex::expr("(" + s + ") / " + num(w != 0.0 ? w : 1.0));
        }
        std::vector<double> at;
        std::vector<Ex> ex;
        for (std::size_t i = 0; i < map.size(); ++i) {
            at.push_back(map[i].v);
            ex.push_back(map[i].node ? use(*map[i].node, ch, "p", stem + "_" + std::to_string(i + 1))
                                     : Ex::of(pick(map[i].c, ch)));
        }
        return mapped(c.pat, at, ex, ch, code, stem);
    }

    Ex mapped(const Pattern& pat, const std::vector<double>& at, const std::vector<Ex>& ex, Ch ch, Code& code,
              const std::string& stem) {
        bool allSame = true;
        for (const Ex& e : ex) allSame = allSame && same(e, ex[0]);
        if (allSame && ex[0].known) return ex[0];
        const std::string v = allSame ? "0" : patternValue(pat, "p", code, stem);
        return Ex::expr(blend(v, at, ex, ch, code));
    }

    // checker, hexagon, brick, square, triangular: the things they alternate.
    Ex listChannel(const Pig& c, Ch ch, Code& code, const std::string& stem) {
        const std::string& t = c.pat.type;
        static const glm::dvec3 kChecker[2] = {{0, 0, 1}, {0, 1, 0}};
        static const glm::dvec3 kHexagon[3] = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
        static const glm::dvec3 kBrick[2] = {{0.5, 0.5, 0.5}, {0.6, 0.15, 0.15}};
        const std::size_t n = t == "hexagon" ? 3 : t == "square" ? 4 : t == "triangular" ? 6 : 2;
        std::vector<Ex> ex;
        for (std::size_t i = 0; i < n; ++i) {
            if (i < c.list.size()) {
                ex.push_back(use(*c.list[i], ch, "p", stem + "_" + std::to_string(i + 1)));
            } else if (c.kind == Pig::Pigment && ch == Color) {
                ex.push_back(Ex::of(t == "brick" ? kBrick[i] : t == "checker" ? kChecker[i] : kHexagon[i % 3]));
            } else {
                ex.push_back(ex.empty() ? Ex::of(0.0) : ex.back());
            }
        }
        bool allSame = true;
        for (const Ex& e : ex) allSame = allSame && same(e, ex[0]);
        if (allSame && ex[0].known) return ex[0];
        std::string p = "p";
        if (!nearV(c.pat.turb, glm::dvec3(0.0)))
            p = code.let("q", "pov_warp(p, " + vec(c.pat.turb) + ")");
        // A hair above the cells' borders, as POV-Ray looks: a floor whose top
        // lies exactly on one must not flicker between two colours.
        const std::string at = t == "checker" ? "parity(" + p + " + 0.000001)"
                             : t == "brick" ? brick(c.pat, p) : "pov_" + t + "(" + p + ")";
        if (n == 2) return Ex::expr("if " + at + " < 0.5 { " + text(ex[0], ch) + " } else { " + text(ex[1], ch) + " }");
        const std::string v = code.let("v", at);
        std::string pickOne;
        for (std::size_t i = 0; i + 1 < n; ++i)
            pickOne += "if " + v + " < " + std::to_string(i) + ".5 { " + text(ex[i], ch) + " } else ";
        return Ex::expr(pickOne + "{ " + text(ex[n - 1], ch) + " }");
    }

    Ex normalChannel(const Pig& c, Code& code, const std::string& stem) {
        const std::string& t = c.pat.type;
        if (c.plain() && c.map.empty()) return Ex::of(0.0);
        if (!c.list.empty()) return listChannel(c, Bump, code, stem);
        if (!c.map.empty()) {
            std::vector<double> at;
            std::vector<Ex> ex;
            for (std::size_t i = 0; i < c.map.size(); ++i) {
                at.push_back(c.map[i].v);
                ex.push_back(c.map[i].node ? use(*c.map[i].node, Bump, "p", stem + "_" + std::to_string(i + 1)) : Ex::of(0.0));
            }
            if (t == "average") {
                std::string s;
                for (std::size_t i = 0; i < ex.size(); ++i) s += (i ? " + " : "") + num(at[i]) + " * " + text(ex[i], Bump);
                return Ex::expr(s);
            }
            return mapped(c.pat, at, ex, Bump, code, stem);
        }
        if (t == "facets") {
            warn("facets", "facets normals are left out");
            return Ex::of(0.0);
        }
        // The slopes POV-Ray gives each, measured (see kSlope).
        double k = kSlope;
        Pattern pat = c.pat;
        std::string v;
        if (t == "bumps" || t == "dents" || t == "wrinkles" || t == "ripples" || t == "waves" || t == "quilted") {
            const bool plainWave = pat.wave == WaveDefault && near(pat.frequency, 1.0) && near(pat.phase, 0.0);
            if (t == "bumps" && plainWave) {
                std::string p = "p";
                if (!nearV(pat.turb, glm::dvec3(0.0))) p = code.let("q", "pov_warp(p, " + vec(pat.turb) + ")");
                return Ex::expr(num(0.485 * c.amount, 4) + " * noise(" + p + " * 0.8)");
            }
            if (t == "wrinkles" && plainWave) {
                std::string p = "p";
                if (!nearV(pat.turb, glm::dvec3(0.0))) p = code.let("q", "pov_warp(p, " + vec(pat.turb) + ")");
                return Ex::expr(num(0.17 * c.amount, 4) + " * turbulence(" + p + " * 0.6, 4)");
            }
            k = t == "bumps" ? 1.03 : t == "dents" ? 0.22 : t == "wrinkles" ? 0.17 : t == "ripples" ? 0.44
              : t == "waves" ? 2.16 : 0.83;
            if ((t == "ripples" || t == "waves") && !near(pat.frequency, 1.0)) {
                // There a frequency makes the rings closer, not the value wrap.
                const double f = std::max(1e-6, std::fabs(pat.frequency));
                pat.frequency = 1.0;
                pat.phase = 0.0;
                const std::string q = code.let("q", "p * " + num(f));
                v = patternValue(pat, q, code, stem);
                return Ex::expr(num(k * c.amount / f, 4) + " * " + v);
            }
        }
        v = patternValue(pat, "p", code, stem);
        if (t == "crackle" && pat.solid) {
            // Flat cells with a groove between them: what POV-Ray's sampled
            // slopes come to at a step.
            const std::string q = code.lines.empty() ? "p" : "q";
            v += " * smoothstep(0, 0.03, crackle(" + q + "))";
            k *= 0.35;
        }
        if (v == "0.5") return Ex::of(0.0);
        return Ex::expr(num(k * c.amount, 4) + " * " + v);
    }

    // What a finish comes to.
    struct Surf {
        double diffuse = 0.6;             // of the pigment, as diffuse colour
        double f0 = 0.0, f90 = 0.0;       // what it reflects, head on and at a grazing angle
        double power = 5.0;               // and how it rises from one to the other
        bool   tinted = false;            // ... in the pigment's colour
        glm::dvec3 high{0.0};             // Material::highlight
        double brilliance = 1.0;
        glm::dvec3 glow{0.0}, tint{1.0};
        double k() const { return tinted ? diffuse + f0 : diffuse; }   // the colour, of the pigment
    };

    Surf surface(const Finish& f) const {
        Surf s;
        s.diffuse = std::max(0.0, f.diffuse);
        // crand takes up to so much off what a lamp leaves on a surface, at
        // random: half of it, on one lit at three quarters.
        if (f.crand > 0.0) s.diffuse = std::max(0.15 * s.diffuse, s.diffuse - 0.5 * f.crand / 0.75);
        s.f0 = std::clamp(f.reflMin, 0.0, 1.0);
        s.f90 = std::clamp(f.reflMax, 0.0, 1.0);
        s.power = f.reflFresnel ? 5.0 : std::max(0.05, f.reflFalloff);
        if (f.reflFresnel) s.f0 = f.reflMin + 0.04 * (f.reflMax - f.reflMin);
        if (f.conserve) s.diffuse *= 1.0 - s.f0;
        s.tinted = s.f0 > 0.0 && f.reflMetallic > 0.0;
        s.tint = f.reflMax > 0.0 ? f.reflTint : glm::dvec3(1.0);
        if (f.specular > 0.0 || f.phong > 0.0) {
            const bool spec = f.specular >= f.phong;
            // Phong's cosine is of twice the angle Blinn's is of.
            const double n = spec ? 1.0 / std::max(f.roughness, 2e-4) : 4.0 * std::max(1.0, f.phongSize);
            double h = spec ? f.specular : f.phong;
            const bool tint = f.metallic && s.k() > 0.05;
            if (tint) h /= s.k();         // the tint is the surface's colour, which is the pigment's k-fold
            s.high = glm::dvec3(h, std::min(n, 5000.0), tint ? 1.0 : 0.0);
        }
        s.brilliance = f.brilliance;
        const glm::dvec3 amb = f.ambientColor * m_sc.ambientLight;
        const double a = (amb.x + amb.y + amb.z) / 3.0;
        // ambient stands in for bounced light, which is traced here; only a
        // surface made to shine by it glows. With radiosity it is a glow on top
        // of that light -- until 3.7, which leaves it out.
        s.glow = f.emission;
        if (m_sc.radiosity) {
            if (!m_sc.versionSet || m_sc.version < 3.7) s.glow += amb;
        } else {
            // Past what the sky's own fill makes up for (ambientFill).
            const glm::dvec3 rest = glm::max(amb - glm::dvec3(m_fill * s.diffuse), glm::dvec3(0.0));
            if (rest.x + rest.y + rest.z > 0.12) s.glow += rest;
        }
        return s;
    }

    Ex textureChannel(const Pig& c, Ch ch, Code& code, const std::string& stem, bool& alias, std::string& aliasFn,
                      bool& aliasExt) {
        if (!c.layers.empty()) return layeredChannel(c, ch, code, stem);
        if (!c.pat.type.empty()) {
            if (!c.list.empty()) return listChannel(c, ch, code, stem);
            if (!c.map.empty()) {
                std::vector<double> at;
                std::vector<Ex> ex;
                for (std::size_t i = 0; i < c.map.size(); ++i) {
                    at.push_back(c.map[i].v);
                    ex.push_back(c.map[i].node ? use(*c.map[i].node, ch, "p", stem + "_" + std::to_string(i + 1)) : Ex::of(0.0));
                }
                return mapped(c.pat, at, ex, ch, code, stem);
            }
        }
        const Surf s = c.finish ? surface(*c.finish) : Surf{};
        switch (ch) {
        case Metal: return Ex::of(s.tinted && s.k() > 0.0 ? s.f0 / s.k() : 0.0);
        case Spec:  return Ex::of(glm::dvec3(s.tinted ? 0.0 : s.f0, s.f90, s.f90 > 0.0 ? s.power : 1.0));
        case Tint:  return Ex::of(s.tint);
        case High:  return Ex::of(s.high);
        case Bril:  return Ex::of(s.brilliance);
        case Bump:
            if (!c.normal) return Ex::of(0.0);
            return plainAlias(use(*c.normal, Bump, "p", stem + "_normal"), 1.0, ch, alias, aliasFn, aliasExt);
        case Filt:
        case Trans:
            if (!c.pigment) return Ex::of(0.0);
            return plainAlias(use(*c.pigment, ch, "p", stem + "_pigment"), 1.0, ch, alias, aliasFn, aliasExt);
        case Glow: {
            if (nearV(s.glow, glm::dvec3(0.0)) || !c.pigment) return Ex::of(0.0);
            return plainAlias(use(*c.pigment, Color, "p", stem + "_pigment"), s.glow, ch, alias, aliasFn, aliasExt);
        }
        case Raw:
            if (!c.pigment) return Ex::of(0.0);
            return plainAlias(use(*c.pigment, Color, "p", stem + "_pigment"), 1.0, ch, alias, aliasFn, aliasExt);
        case Color: {
            if (!c.pigment) return Ex::of(0.0);
            return plainAlias(use(*c.pigment, Color, "p", stem + "_pigment"), s.k(), ch, alias, aliasFn, aliasExt);
        }
        default: return Ex::of(0.0);
        }
    }

    // A channel that is another node's, times a number: that node's function
    // itself when nothing is left to do.
    Ex plainAlias(const Ex& e, const glm::dvec3& k, Ch ch, bool& alias, std::string& aliasFn, bool& aliasExt) {
        if (e.known) return Ex::of(e.c * k);
        if (!near(k.x, k.y) || !near(k.x, k.z)) return Ex::expr(vec(k, 5) + " * " + e.code);
        return plainAlias(e, k.x, ch, alias, aliasFn, aliasExt);
    }
    Ex plainAlias(const Ex& e, double k, Ch ch, bool& alias, std::string& aliasFn, bool& aliasExt) {
        if (e.known) return Ex::of(e.c * k);
        if (near(k, 1.0)) {
            const std::size_t b = e.code.find('(');
            const std::string inner = b == std::string::npos ? "" : e.code.substr(b);
            if (inner == "(p)" || inner == "(p, n, uv)") {
                alias = true;
                aliasFn = e.code.substr(0, b);
                aliasExt = inner != "(p)";
            }
            return e;
        }
        (void)ch;
        return Ex::expr(num(k, 5) + " * " + e.code);
    }

    // Layers: each covers what is below it as far as it is not transparent.
    Ex layeredChannel(const Pig& c, Ch ch, Code& code, const std::string& stem) {
        Ex acc;
        for (std::size_t i = 0; i < c.layers.size(); ++i) {
            const std::string hint = stem + "_" + std::to_string(i + 1);
            const Pig& l = *c.layers[i];
            const Ex e = use(l, ch, "p", hint);
            if (i == 0) { acc = e; continue; }
            const Ex f = use(l, Filt, "p", hint), t = use(l, Trans, "p", hint);
            if (f.zero() && t.zero()) { acc = e; continue; }   // opaque: hides the rest
            if (ch == Filt || ch == Trans) {
                // What gets through all of them, all of it as transmitted.
                if (ch == Filt) { acc = Ex::of(0.0); continue; }
                if (i == 1) acc = sum(acc, use(*c.layers[0], Filt, "p", stem + "_1"));
                acc = product(sum(f, t), acc, code);
                continue;
            }
            const Ex through = sum(f, t);
            if (ch == Color || ch == Raw) {
                // out = layer * (1 - f - t) + below * (layer * f + t)
                // -- the tint by the pigment, not by what the finish makes of it.
                const std::string tf = text(f, Filt), tt = text(t, Trans), raw = f.zero() ? "" : text(use(l, Raw, "p", hint), Raw);
                std::string below = par(text(acc, ch));
                if (f.zero()) below += " * " + par(tt);
                else if (t.zero()) below += " * " + par(raw) + " * " + par(tf);
                else below += " * (" + par(raw) + " * " + par(tf) + " + " + par(tt) + ")";
                acc = Ex::expr(par(text(e, ch)) + " * (1 - " + par(text(through, Trans)) + ") + " + below);
                continue;
            }
            if (same(acc, e)) continue;
            if (ch == Tint) {
                const Ex sp = use(l, Spec, "p", hint);
                if (!sp.known || sp.c.x > 0.0 || sp.c.y > 0.0) acc = e;
                continue;
            }
            if (ch == High || ch == Spec) {
                // A layer shines and mirrors however clear it is; what is
                // below shines through as far as it is.
                if (!e.known || e.c.x > 0.0 || (ch == Spec && e.c.y > 0.0)) { acc = e; continue; }
                if (acc.zero()) continue;
                acc = Ex::expr(text(acc, ch) + " * vec(" + (ch == High ? text(through, Trans) + ", 1, 1" : text(through, Trans) + ", " + text(through, Trans) + ", 1") + ")");
                continue;
            }
            acc = Ex::expr("mix(" + text(e, ch) + ", " + text(acc, ch) + ", " + text(through, Trans) + ")");
        }
        return acc;
    }

    static std::string par(const std::string& s) {
        return simple(s) || (s.back() == ')' && s.find(' ') == std::string::npos) ? s : "(" + s + ")";
    }
    static Ex sum(const Ex& a, const Ex& b) {
        if (a.known && b.known) return Ex::of(a.c + b.c);
        if (a.zero()) return b;
        if (b.zero()) return a;
        return Ex::expr(text(a, Trans) + " + " + text(b, Trans));
    }
    static Ex product(const Ex& a, const Ex& b, Code&) {
        if (a.known && b.known) return Ex::of(a.c * b.c);
        if (a.zero() || b.zero()) return Ex::of(0.0);
        return Ex::expr(par(text(a, Trans)) + " * " + par(text(b, Trans)));
    }

    // --- Materials ---------------------------------------------------------------------
    std::string channelProp(const char* name, const Chan& k, Ch ch, bool wrapColour) {
        if (k.known) {
            if (ch == Color || ch == Tint) return std::string(name) + ": " + (m_linear ? "pov_albedo(" + vec(k.c, 5) + ")"
                                                                         : vec(glm::clamp(k.c, 0.0, 1.0), 5));
            if (ch == Glow) return std::string(name) + ": " + colour(k.c);
            if (ch == High) return std::string(name) + ": " + (k.c.z > 0.0 ? vec(k.c, 4) : "[" + num(k.c.x, 4) + ", " + num(k.c.y, 4) + "]");
            if (ch == Spec) {
                if (near(k.c.x, 0.0) && near(k.c.y, 0.0)) return std::string(name) + ": 0";
                if (near(k.c.x, k.c.y) || near(k.c.z, 5.0)) return std::string(name) + ": [" + num(k.c.x, 4) + ", " + num(k.c.y, 4) + "]";
                return std::string(name) + ": " + vec(k.c, 4);
            }
            return std::string(name) + ": " + num(k.c.x, 4);
        }
        const std::string params = k.ext ? "fn(p, n, uv) => " : "fn(p) => ", args = k.ext ? "(p, n, uv)" : "(p)";
        if (ch == Color && wrapColour) {
            if (m_linear) return std::string(name) + ": " + params + "pov_albedo(" + k.fn + args + ")";
            return std::string(name) + ": " + params + "clamp(" + k.fn + args + ", 0, 1)";
        }
        if (ch == Glow && m_linear) return std::string(name) + ": " + params + "srgb(" + k.fn + args + ")";
        return std::string(name) + ": " + k.fn;
    }

    // The finest scale a texture's normals come at, its own transforms aside:
    // POV-Ray looks a fiftieth of that to either side for a slope, and in a
    // picture a pixel.
    static double finest(const Pig& c) {
        double least = 1e9;
        const auto scale = [](const Xf& x) { return std::cbrt(std::fabs(glm::determinant(glm::dmat3(x.m)))); };
        const auto take = [&](const Pig* n) { if (n) least = std::min(least, scale(n->xf) * finest(*n)); };
        if (c.kind == Pig::Texture) take(c.normal.get());
        for (const PigP& l : c.layers) take(l.get());
        for (const PigP& l : c.list) take(l.get());
        for (const Pig::Entry& e : c.map) take(e.node.get());
        if (c.kind == Pig::Normal && !c.pat.type.empty() && c.pat.type != "average") {
            double own = 1.0;
            if (c.pat.type == "bump_map") {
                int w = 1, h = 1, n = 0;
                if (stbi_info(c.pat.image.c_str(), &w, &h, &n)) own = 50.0 / std::max(w, h);
            }
            least = std::min(least, own);
        }
        return least;
    }

    // The properties of a texture's material, in its own space.
    std::vector<std::string> materialProps(const Pig& c, const std::string& hint) {
        std::vector<std::string> p;
        const Chan color = chan(c, Color, hint), metal = chan(c, Metal, hint), spec = chan(c, Spec, hint),
                   high = chan(c, High, hint), film = chan(c, Tint, hint), bril = chan(c, Bril, hint), glow = chan(c, Glow, hint),
                   bump = chan(c, Bump, hint), filt = chan(c, Filt, hint), trans = chan(c, Trans, hint);
        p.push_back(channelProp("color", color, Color, true));
        // POV-Ray reflects sharply or not at all: a film over the colour.
        p.push_back("film: true");
        if (!metal.known || metal.c.x > 1e-6) p.push_back(channelProp("metallic", metal, Metal, false));
        p.push_back(channelProp("specular", spec, Spec, false));
        const bool mirrors = !spec.known || spec.c.x > 0.0 || spec.c.y > 0.0 || !metal.known || metal.c.x > 0.0;
        if (mirrors && (!film.known || !nearV(film.c, glm::dvec3(1.0)))) p.push_back(channelProp("film_color", film, Color, true));
        if (!high.known || high.c.x > 0.0) p.push_back(channelProp("highlight", high, High, false));
        if (!bril.known || !near(bril.c.x, 1.0)) p.push_back(channelProp("brilliance", bril, Bril, false));
        if (!glow.known || !nearV(glow.c, glm::dvec3(0.0))) p.push_back(channelProp("emission", glow, Glow, false));
        if (!bump.known) {
            p.push_back(channelProp("bump", bump, Bump, false));
            p.push_back("bump_scales: true");
            if (const double fine = finest(c); fine < 0.3) p.push_back("bump_step: " + num(0.02 * fine, 2));
        }
        if (filt.known && trans.known) {
            const double through = std::clamp(filt.c.x + trans.c.x, 0.0, 1.0);
            if (through > 1e-4) {
                p.push_back("opacity: " + num(1.0 - through, 4));
                // filter tints what it lets through by the pigment, transmit does not.
                if (filt.c.x > 0.0) {
                    const Chan raw = chan(c, Raw, hint);
                    const double f = filt.c.x / (filt.c.x + trans.c.x), t = 1.0 - f;
                    if (raw.known) {
                        const glm::dvec3 tint = glm::clamp(raw.c * f + glm::dvec3(t), 0.0, 1.0);
                        if (!nearV(tint, glm::dvec3(1.0))) p.push_back("through: " + (m_linear ? "pov_albedo(" + vec(tint, 5) + ")" : vec(tint, 5)));
                    } else {
                        const std::string args = raw.ext ? "(p, n, uv)" : "(p)";
                        const std::string tint = raw.fn + args + (near(f, 1.0) ? "" : " * " + num(f, 4) + " + " + num(t, 4));
                        p.push_back("through: " + std::string(raw.ext ? "fn(p, n, uv) => " : "fn(p) => ") +
                                    (m_linear ? "pov_albedo(" + tint + ")" : "clamp(" + tint + ", 0, 1)"));
                    }
                }
            }
        } else {
            const auto term = [&](const Chan& k) {
                return k.known ? num(k.c.x, 4) : k.fn + (k.ext ? "(p, n, uv)" : "(p)");
            };
            const bool ext = filt.ext || trans.ext;
            std::string sumText = filt.known && filt.c.x == 0.0 ? term(trans) : trans.known && trans.c.x == 0.0 ? term(filt)
                                : term(filt) + " - " + term(trans);
            p.push_back(std::string("opacity: ") + (ext ? "fn(p, n, uv) => " : "fn(p) => ") + "1 - " + sumText);
            if (!filt.known || filt.c.x > 0.0) {
                const Chan raw = chan(c, Raw, hint);
                const std::string col = raw.known ? vec(raw.c, 5) : raw.fn + (raw.ext ? "(p, n, uv)" : "(p)");
                p.push_back(std::string("through: ") + (raw.ext || ext ? "fn(p, n, uv) => " : "fn(p) => ") +
                            (m_linear ? "pov_albedo(" : "clamp(") + "pov_through(" + col + ", " + term(filt) + ", " + term(trans) + ")" +
                            (m_linear ? ")" : ", 0, 1)"));
            }
        }
        ops(c.xf.ops, p);
        return p;
    }

    // A declared texture as a let; its name.
    std::string declareMaterial(const Pig& c) {
        auto it = m_names.find(&c);
        if (it != m_names.end()) return it->second;
        Block b;
        b.head = "material";
        m_base[&c] = c.name;
        b.items = materialProps(c, c.name);
        const std::string name = unique(c.name);
        m_names[&c] = name;
        ++m_materials;
        declare("let " + name + " = " + b.str());
        return name;
    }

    // Glass: transparent, and something that bends light.
    void interiorProps(const Pig& c, const Interior* in, const std::string& hint, std::vector<std::string>& p) {
        const Chan filt = chan(c, Filt, hint), trans = chan(c, Trans, hint);
        if (!filt.known || !trans.known) return;
        const double through = filt.c.x + trans.c.x;
        double ior = in ? in->ior : 1.0;
        if (c.finish && c.finish->oldIor > 1.0 && ior <= 1.0) ior = c.finish->oldIor;
        if (through < 0.25 || ior < 1.0005) return;
        p.push_back("glass: true");
        p.push_back("ior: " + num(ior, 5));
        if (in && in->fadeDistance > 0.0 && in->fadePower > 0.0) {
            glm::dvec3 a;
            for (int i = 0; i < 3; ++i) {
                const double fc = std::clamp(in->fadeColor[i], 0.0, 1.0);
                a[i] = in->fadePower >= 1000.0 ? (1.0 - fc) / in->fadeDistance
                                               : -std::log(0.5 * (1.0 + fc)) / in->fadeDistance;
            }
            if (!nearV(a, glm::dvec3(0.0))) p.push_back("absorption: " + vec(a, 5));
        }
    }

    // The material an object is given, or "" for none of its own.
    std::string materialOf(const PObj& o) {
        if (o.textures.empty()) {
            return {};
        }
        PigP node = o.textures[0].tex;
        glm::dmat4 before = o.textures[0].before;
        if (o.textures.size() > 1) {
            // Layers, each where it was given.
            auto lay = std::make_shared<Pig>();
            lay->kind = Pig::Texture;
            for (const TexUse& t : o.textures) {
                auto l = std::make_shared<Pig>(*t.tex);
                if (!l->origin) l->origin = t.tex;
                for (const XfOp& op : undo(t.before, o.xf.ops)) l->xf.push(op);
                lay->layers.push_back(l);
            }
            node = lay;
            before = glm::dmat4(1.0);
        }
        m_keep.push_back(node);
        const Pig& c = content(*node);
        if (&c != node.get()) m_keep.push_back(node->origin);
        Block b;
        std::vector<std::string> own;
        if (!c.name.empty()) {
            b.head = declareMaterial(c);
            ops(node->xf.ops, own, c.xf.ops.size());
        } else {
            std::string& base = m_base[&c];
            if (base.empty()) base = "texture" + std::to_string(++m_anon);
            b.head = "material";
            b.items = materialProps(c, base);
            ops(node->xf.ops, own, c.xf.ops.size());
            ++m_materials;
        }
        interiorProps(c, o.interior.get(), m_base[&c], own);
        ops(undo(before, o.xf.ops), own);
        b.items.insert(b.items.end(), own.begin(), own.end());
        if (b.items.empty() && b.head != "material") return b.head;
        return b.str();
    }

    std::string defaultMaterial() {
        Block b;
        b.head = "material";
        b.items = materialProps(*m_sc.defaultTexture, "default");
        return b.str();
    }

    // --- Objects -----------------------------------------------------------------------
    void markCsg(const PObj& o, bool csg) {
        if (o.kind == "ref" && o.base) {
            if (csg) { if (!m_inCsg.insert(o.base.get()).second) return; }
            markCsg(*o.base, csg || !o.clip.empty());
        }
        const bool inside = csg || o.kind == "intersection" || o.kind == "difference" || o.kind == "merge" || !o.clip.empty();
        for (const PObjP& c : o.children) markCsg(*c, inside);
        for (const PObjP& c : o.clip) markCsg(*c, true);
    }

    static bool hasMesh(const PObj& o) {
        if (o.kind == "mesh" || o.kind == "height_field") return true;
        if (o.kind == "ref" && o.base) return hasMesh(*o.base);
        for (const PObjP& c : o.children) if (hasMesh(*c)) return true;
        return false;
    }

    // Does anything in it show the default texture, none being given?
    static bool bare(const PObj& o) {
        if (!o.textures.empty() || o.kind == "light_source") return false;
        if (o.kind == "ref" && o.base) return bare(*o.base);
        if (o.kind == "union" || o.kind == "merge" || o.kind == "intersection" || o.kind == "difference") {
            for (const PObjP& c : o.children) if (bare(*c)) return true;
            return false;
        }
        return true;
    }

    std::string declareObject(const PObj& o) {
        auto it = m_names.find(&o);
        if (it != m_names.end()) return it->second;
        const std::string s = object(o, m_inCsg.count(&o) > 0, true);
        const std::string name = unique(o.name.empty() ? "object" + std::to_string(++m_anon) : o.name);
        m_names[&o] = name;
        declare("let " + name + " = " + (s.empty() ? "group {}" : s));
        return name;
    }

    // A copy with an interior given to everything textured in it that has none.
    static PObjP filled(const PObj& o, const std::shared_ptr<const Interior>& in) {
        auto c = std::make_shared<PObj>(o);
        c->name.clear();
        if (!c->textures.empty()) {
            if (!c->interior) c->interior = in;
            return c;
        }
        if (c->base) c->base = filled(*c->base, c->base->interior ? c->base->interior : in);
        for (PObjP& k : c->children) k = filled(*k, k->interior ? k->interior : in);
        return c;
    }

    // An object as a Strahl expression; "" when nothing of it is left. `csg`:
    // it is (part of) a solid operand. `nested`: not at the top of the scene.
    std::string object(const PObj& o, bool csg, bool nested) {
        if (o.kind == "skip") return {};
        if (o.noImage) {
            warn("no_image", "objects with no_image (seen only in reflections and shadows) are left out");
            return {};
        }
        if (o.kind == "light_source") return light(o, nested);
        if (o.interior && o.interior->ior > 1.0005 && o.textures.empty() && (o.base || !o.children.empty())) {
            // An interior for what is textured further in: a copy that has it there.
            const PObjP c = filled(o, o.interior);
            m_keep.push_back(c);
            c->interior = nullptr;
            return object(*c, csg, nested);
        }
        if (!nested) {
            ++m_objects;
            if (bare(o)) m_needDefault = true;
        }
        if (csg && hasMesh(o) && (o.kind == "mesh" || o.kind == "height_field")) {
            warn("mesh csg", "meshes inside a difference, an intersection or a merge are left out: they have no inside");
            return {};
        }

        std::string mat = materialOf(o);
        std::vector<std::string> tail;
        if (!mat.empty()) tail.push_back("material: " + mat);
        if (o.noShadow) tail.push_back("shadow: false");

        Block b;
        if (!shape(o, csg || !o.clip.empty(), b)) return {};
        if (!o.clip.empty() && !hasMesh(o)) {
            // clipped_by: what lies in all of them, left open where it is cut.
            Block cl;
            cl.head = "clip";
            cl.kids.push_back(b.str());
            for (std::size_t i = 0; i < o.clip.size(); ++i) {
                std::string s = object(*o.clip[i], true, true);
                if (s.empty()) continue;
                std::vector<std::string> back;
                ops(undo(i < o.clipBefore.size() ? o.clipBefore[i] : glm::dmat4(1.0), o.xf.ops), back);
                if (!back.empty()) {
                    Block w;
                    w.head = "group";
                    w.kids = {s};
                    w.items = back;
                    s = w.str();
                }
                cl.kids.push_back(s);
            }
            b = cl;
        } else if (!o.clip.empty()) {
            warn("mesh clip", "clipped_by on meshes is left out");
        }
        b.items.insert(b.items.end(), tail.begin(), tail.end());
        ops(o.xf.ops, b.items);
        if (b.items.empty() && b.kids.empty() && b.head.find('\n') == std::string::npos && o.kind == "ref") return b.head;
        return b.str();
    }

    // The object itself, without its material and transforms.
    bool shape(const PObj& o, bool csg, Block& b) {
        const std::string& k = o.kind;
        b.head = k;
        if (k == "ref") {
            if (!o.base || o.base->kind == "skip") return false;
            if (o.base->kind == "light_source") { b.head = declareObject(*o.base); return true; }
            b.head = declareObject(*o.base);
            return true;
        }
        if (k == "sphere") {
            if (std::fabs(o.f[0]) < 1e-12) return false;
            if (!nearV(o.v[0], glm::dvec3(0.0))) b.items = {vec(o.v[0]), num(std::fabs(o.f[0]))};
            else b.items = {"radius: " + num(std::fabs(o.f[0]))};
            return true;
        }
        if (k == "box") {
            glm::dvec3 lo = glm::min(o.v[0], o.v[1]), hi = glm::max(o.v[0], o.v[1]);
            for (int i = 0; i < 3; ++i)
                if (hi[i] - lo[i] < 1e-9) { lo[i] -= 1e-6; hi[i] += 1e-6; }   // a flat box is still a face
            b.items = {vec(lo, 9), vec(hi, 9)};
            return true;
        }
        if (k == "cylinder") {
            if (glm::length(o.v[1] - o.v[0]) < 1e-10 || std::fabs(o.f[0]) < 1e-12) return false;
            b.items = {vec(o.v[0]), vec(o.v[1]), num(std::fabs(o.f[0]))};
            if (o.open) b.items.push_back("open: true");
            return true;
        }
        if (k == "cone") {
            if (glm::length(o.v[1] - o.v[0]) < 1e-10 || std::max(std::fabs(o.f[0]), std::fabs(o.f[1])) < 1e-12) return false;
            b.items = {vec(o.v[0]), vec(o.v[1]), num(std::fabs(o.f[0])), num(std::fabs(o.f[1]))};
            if (o.open) b.items.push_back("open: true");
            return true;
        }
        if (k == "torus") {
            if (o.f[0] <= 0.0 || o.f[1] <= 0.0) return false;
            b.items = {num(o.f[0]), num(o.f[1])};
            return true;
        }
        if (k == "plane") {
            if (glm::length(o.v[0]) < 1e-12) return false;
            b.items = {vec(o.v[0]), num(o.f[0] )};
            return true;
        }
        if (k == "disc") {
            if (o.f[0] <= 0.0 || glm::length(o.v[1]) < 1e-12) return false;
            b.items = {vec(o.v[0]), vec(o.v[1]), num(o.f[0])};
            if (o.f[1] > 0.0) b.items.push_back("hole: " + num(o.f[1]));
            return true;
        }
        if (k == "isosurface") return isosurface(o, b);
        if (k == "superellipsoid") {
            b.head = "isosurface";
            b.items = {"function: fn(p) => pov_superellipsoid(p, " + num(std::max(0.02, o.f[0])) + ", " +
                           num(std::max(0.02, o.f[1])) + ")", "bound: 1.0001"};
            if (o.f[0] <= 1.2 && o.f[1] <= 1.2) b.items.push_back("max_gradient: 1.6");
            return true;
        }
        if (k == "blob") return blob(o, b);
        if (k == "lathe" || k == "sor") return lathe(o, csg, b);
        if (k == "prism") return prism(o, b);
        if (k == "text") return lettering(o, b);
        if (k == "sphere_sweep") return sphereSweep(o, csg, b);
        if (k == "quadric" || k == "poly") return polynomial(o, b);
        if (k == "mesh") return mesh(o, b);
        if (k == "height_field") return heightField(o, b);
        if (k == "union" || k == "merge" || k == "intersection" || k == "difference") return combination(o, csg, b);
        return false;
    }

    bool combination(const PObj& o, bool csg, Block& b) {
        const std::string& k = o.kind;
        b.head = k;
        if (k == "merge" && !csg && hasMesh(o)) b.head = "union";
        const bool inside = csg || b.head != "union";
        // Triangles standing next to each other become one mesh.
        std::vector<PObjP> kids;
        for (const PObjP& c : o.children) {
            const auto plain = [](const PObj& m) {
                return m.kind == "mesh" && m.textures.empty() && m.xf.empty() && m.texList.empty() && m.clip.empty() &&
                       !m.interior && !m.noShadow && !m.noImage && m.uvs.empty();
            };
            if (!inside && !kids.empty() && plain(*c) && plain(*kids.back()) &&
                kids.back()->normals.empty() == c->normals.empty() && kids.back()->smooth == c->smooth &&
                kids.back()->verts.size() < 400000) {
                auto m = std::make_shared<PObj>(*kids.back());
                const int base = static_cast<int>(m->verts.size()), nb = static_cast<int>(m->normals.size());
                m->verts.insert(m->verts.end(), c->verts.begin(), c->verts.end());
                m->normals.insert(m->normals.end(), c->normals.begin(), c->normals.end());
                for (const glm::ivec3& t : c->tris) m->tris.push_back(t + base);
                for (const glm::ivec3& t : c->triNormals) m->triNormals.push_back(t + nb);
                m->triTex.resize(m->tris.size(), -1);
                kids.back() = m;
                continue;
            }
            kids.push_back(c);
        }
        // inverse turns an operand inside out: an intersection with the
        // outside of something is that something cut away, and the other way.
        std::vector<std::string> solid, hollow;
        if (!inside) solid = places(kids, true);
        for (std::size_t i = 0; i < kids.size(); ++i) {
            const std::string s = object(*kids[i], inside, true);
            if (s.empty()) continue;
            const bool inv = kids[i]->inverse && (k == "intersection" || (k == "difference" && i > 0));
            (inv ? hollow : solid).push_back(s);
        }
        if (k == "intersection" && !hollow.empty()) {
            if (solid.empty()) return false;
            Block in;
            in.head = "intersection";
            in.kids = solid;
            b.head = "difference";
            b.kids = {solid.size() == 1 ? solid[0] : in.str()};
            b.kids.insert(b.kids.end(), hollow.begin(), hollow.end());
            return true;
        }
        if (k == "difference" && !hollow.empty() && !solid.empty()) {
            Block in;
            in.head = "intersection";
            in.kids = {solid[0]};
            in.kids.insert(in.kids.end(), hollow.begin(), hollow.end());
            if (solid.size() == 1) { b = in; return true; }
            b.kids = {in.str()};
            b.kids.insert(b.kids.end(), solid.begin() + 1, solid.end());
            return true;
        }
        b.kids = solid;
        return !b.kids.empty();
    }

    bool isosurface(const PObj& o, Block& b) {
        if (!o.function) return false;
        const PFunc& f = *o.function;
        std::string body;
        if (f.kind == PFunc::Expr && f.name.empty()) {
            std::vector<std::string> a{"x", "y", "z"};
            const std::string code = f.body ? fcode(*f.body, a).first : "0";
            body = "fn(p) {\n    let x = p.x\n    let y = p.y\n    let z = p.z\n    " + code + "\n}";
        } else if (f.kind == PFunc::Internal) {
            body = "fn(p) => " + internal(f, {"p.x", "p.y", "p.z"});
        } else {
            body = "fn(p) => " + std::string(f.kind == PFunc::Pigment ? "pov_gray(" : "") + function(f) + "(p.x, p.y, p.z)" +
                   (f.kind == PFunc::Pigment ? ")" : "");
        }
        Block iso;
        iso.head = "isosurface";
        iso.items = {"function: " + body, "min: " + vec(o.v[0]), "max: " + vec(o.v[1])};
        if (!near(o.f[0], 0.0)) iso.items.push_back("threshold: " + num(o.f[0]));
        // POV-Ray's own default (1.1) is a guess the scene never made; there
        // the function is measured.
        if (o.maxGradientSet) iso.items.push_back("max_gradient: " + num(std::max(0.05, o.f[1])));
        if (o.open) iso.items.push_back("open: true");
        if (!o.sphereBound || o.open) { b = iso; return true; }
        Block s;
        s.head = "sphere";
        s.items = {vec(0.5 * (o.v[0] + o.v[1])), num(0.5 * (o.v[1].x - o.v[0].x))};
        b.head = "intersection";
        b.kids = {iso.str(), s.str()};
        return true;
    }

    bool blob(const PObj& o, Block& b) {
        if (o.blob.empty()) return false;
        std::string parts;
        glm::dvec3 lo(1e30), hi(-1e30);
        for (const BlobPart& p : o.blob) {
            if (p.radius <= 0.0) continue;
            std::string s = "[" + vec(p.a);
            if (p.cylinder) s += ", " + vec(p.b);
            s += ", " + num(p.radius) + ", " + num(p.strength);
            if (!p.xf.empty()) s += ", " + matrixExpr(p.xf);
            parts += (parts.empty() ? "" : ",\n    ") + s + "]";
            if (p.strength < 0.0) continue;
            glm::dvec3 l = p.a - glm::dvec3(p.radius), h = p.a + glm::dvec3(p.radius);
            if (p.cylinder) { l = glm::min(l, p.b - glm::dvec3(p.radius)); h = glm::max(h, p.b + glm::dvec3(p.radius)); }
            for (int c = 0; c < 8; ++c) {
                const glm::dvec3 w(p.xf.m * glm::dvec4((c & 1) ? h.x : l.x, (c & 2) ? h.y : l.y, (c & 4) ? h.z : l.z, 1.0));
                lo = glm::min(lo, w);
                hi = glm::max(hi, w);
            }
        }
        if (lo.x > hi.x) return false;
        const std::string name = unique(o.name.empty() ? "blob" + std::to_string(++m_anon) + "_parts" : o.name + "_parts");
        declare("let " + name + " = [\n    " + parts + "\n]");
        b.head = "isosurface";
        b.items = {"function: fn(p) => " + num(o.f[0]) + " - metaballs(p, " + name + ")", "min: " + vec(lo), "max: " + vec(hi)};
        return true;
    }

    // Transform steps as a Strahl matrix expression (last step first).
    static std::string matrixExpr(const Xf& xf) {
        std::string s;
        for (std::size_t i = xf.ops.size(); i-- > 0;) {
            const XfOp& op = xf.ops[i];
            std::string m;
            switch (op.kind) {
            case XfOp::Translate: m = "translation(" + vec(op.v) + ")"; break;
            case XfOp::Rotate:    m = "rotation(" + vec(op.v) + ")"; break;
            case XfOp::Scale:     m = "scaling(" + vec(op.v) + ")"; break;
            case XfOp::Matrix:    continue;   // not said by a matrix expression; rare in a blob
            }
            s += (s.empty() ? "" : " * ") + m;
        }
        return s.empty() ? "identity()" : s;
    }

    // --- Splines and sweeps -----------------------------------------------------------
    using Ring = std::vector<glm::dvec2>;

    // The rings a list of control points describes, as POV-Ray reads them:
    // one ring after another, each closed by coming back to its first point.
    static std::vector<Ring> rings(const std::vector<glm::dvec3>& pts, const std::string& spline, bool closed, int steps) {
        std::vector<Ring> out;
        const std::size_t n = pts.size();
        const auto P = [&](std::size_t i) { return glm::dvec2(pts[i]); };
        const auto equal = [](const glm::dvec2& a, const glm::dvec2& b) { return glm::length(a - b) < 1e-9; };
        if (spline == "bezier_spline") {
            Ring r;
            for (std::size_t i = 0; i + 3 < n; i += 4) {
                if (!r.empty() && !equal(r.back(), P(i))) { out.push_back(r); r.clear(); }
                if (r.empty()) r.push_back(P(i));
                for (int s = 1; s <= steps; ++s) {
                    const double t = static_cast<double>(s) / steps, u = 1 - t;
                    r.push_back(P(i) * (u * u * u) + P(i + 1) * (3 * u * u * t) + P(i + 2) * (3 * u * t * t) + P(i + 3) * (t * t * t));
                }
            }
            if (!r.empty()) out.push_back(r);
            return out;
        }
        const bool linear = spline == "linear_spline" || spline.empty();
        const bool quadratic = spline == "quadratic_spline";
        std::size_t at = 0;
        while (at < n) {
            const std::size_t start = linear ? at : at + 1;   // a control point first
            if (start >= n) break;
            std::size_t end = start + 1;                        // the last point on the curve
            if (closed) {
                while (end < n && !equal(P(end), P(start))) ++end;
                if (end >= n) end = linear || quadratic ? n - 1 : n - 2;
            } else {
                end = linear || quadratic ? n - 1 : n - 2;
            }
            if (end <= start || end >= n) break;
            Ring r{P(start)};
            for (std::size_t i = start; i < end; ++i) {
                if (linear) { r.push_back(P(i + 1)); continue; }
                const glm::dvec2 a = P(i - 1), p = P(i), q = P(i + 1);
                const glm::dvec2 z = !quadratic && i + 2 < n ? P(i + 2) : q * 2.0 - p;
                for (int s = 1; s <= steps; ++s) {
                    const double t = static_cast<double>(s) / steps, t2 = t * t, t3 = t2 * t;
                    if (quadratic) r.push_back(p + (q - a) * (0.5 * t) + (a - p * 2.0 + q) * (0.5 * t2));
                    else r.push_back(0.5 * (p * 2.0 + (q - a) * t + (a * 2.0 - p * 5.0 + q * 4.0 - z) * t2 +
                                            (p * 3.0 - a - q * 3.0 + z) * t3));
                }
            }
            out.push_back(r);
            if (!closed) break;
            at = end + (linear || quadratic ? 1 : 2);
        }
        return out;
    }

    std::string ringList(const std::vector<Ring>& rs, const std::string& stem) {
        std::string s = rs.size() > 1 ? "[" : "";
        for (std::size_t k = 0; k < rs.size(); ++k) {
            Ring r = rs[k];
            if (r.size() > 1 && glm::length(r.front() - r.back()) < 1e-9) r.pop_back();
            s += k ? ",\n     [" : "[";
            for (std::size_t i = 0; i < r.size(); ++i)
                s += (i == 0 ? "" : i % 8 == 0 ? ",\n     " : ", ") + std::string("[") + num(r[i].x, 6) + ", " + num(r[i].y, 6) + "]";
            s += "]";
        }
        if (rs.size() > 1) s += "]";
        const std::string name = unique(stem);
        declare("let " + name + " = " + s);
        return name;
    }

    std::string stem(const PObj& o, const char* what) {
        return o.name.empty() ? std::string(what) + std::to_string(++m_anon) : o.name + "_" + what;
    }

    bool lathe(const PObj& o, bool csg, Block& b) {
        std::vector<Ring> rs;
        if (o.kind == "sor") {
            // Cubic in the radius' square, through the inner points.
            Ring r;
            const auto& p = o.pts;
            for (std::size_t i = 1; i + 2 < p.size(); ++i) {
                const double h0 = p[i - 1].y, h1 = p[i].y, h2 = p[i + 1].y, h3 = p[i + 2].y;
                const double r1 = p[i].x, r2 = p[i + 1].x, d = h2 - h1;
                if (std::fabs(d) < 1e-12) continue;
                const double m1 = h2 != h0 ? 2 * r1 * (r2 - p[i - 1].x) / (h2 - h0) : 0.0;
                const double m2 = h3 != h1 ? 2 * r2 * (p[i + 2].x - r1) / (h3 - h1) : 0.0;
                for (int s = i == 1 ? 0 : 1; s <= 12; ++s) {
                    const double t = s / 12.0, t2 = t * t, t3 = t2 * t;
                    const double q = (2 * t3 - 3 * t2 + 1) * r1 * r1 + (t3 - 2 * t2 + t) * d * m1 +
                                     (-2 * t3 + 3 * t2) * r2 * r2 + (t3 - t2) * d * m2;
                    r.emplace_back(std::sqrt(std::max(0.0, q)), h1 + d * t);
                }
            }
            if (r.size() < 2) return false;
            if (!o.open || csg) {
                r.insert(r.begin(), glm::dvec2(0.0, r.front().y));
                r.emplace_back(0.0, r.back().y);
            }
            rs = {r};
        } else {
            rs = rings(o.pts, o.spline, false, 12);
        }
        if (rs.empty() || rs[0].size() < 2) return false;
        Ring& r = rs[0];
        const bool linear = o.kind == "lathe" && o.spline == "linear_spline";
        const bool closed = glm::length(r.front() - r.back()) < 1e-9 ||
                            (std::fabs(r.front().x) < 1e-9 && std::fabs(r.back().x) < 1e-9);
        if (csg || closed) {
            if (!closed) {   // a solid needs an inside: up to the axis
                r.insert(r.begin(), glm::dvec2(0.0, r.front().y));
                r.emplace_back(0.0, r.back().y);
            }
            double rad = 0.0, y0 = 1e30, y1 = -1e30;
            for (const glm::dvec2& p : r) { rad = std::max(rad, std::fabs(p.x)); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); }
            for (glm::dvec2& p : r) p.x = std::fabs(p.x);
            const double pad = 1e-3 * std::max(rad, y1 - y0);
            b.head = "isosurface";
            b.items = {"function: fn(p) => pov_lathe(p, " + ringList(rs, stem(o, "profile")) + ")",
                       "min: " + vec({-rad - pad, y0 - pad, -rad - pad}), "max: " + vec({rad + pad, y1 + pad, rad + pad}),
                       "max_gradient: 1"};
            return true;
        }
        if (linear) {
            b.head = "union";
            for (std::size_t i = 0; i + 1 < r.size(); ++i) {
                const glm::dvec2 a = r[i], c = r[i + 1];
                Block s;
                if (std::fabs(a.y - c.y) < 1e-9) {
                    const double in = std::min(std::fabs(a.x), std::fabs(c.x)), out = std::max(std::fabs(a.x), std::fabs(c.x));
                    if (out - in < 1e-9) continue;
                    s.head = "disc";
                    s.items = {vec({0, a.y, 0}), "[0, 1, 0]", num(out)};
                    if (in > 0.0) s.items.push_back("hole: " + num(in));
                } else {
                    if (std::max(std::fabs(a.x), std::fabs(c.x)) < 1e-9) continue;
                    s.head = "cone";
                    s.items = {vec({0, a.y, 0}), vec({0, c.y, 0}), num(std::fabs(a.x)), num(std::fabs(c.x)), "open: true"};
                }
                b.kids.push_back(s.str());
            }
            return !b.kids.empty();
        }
        b.head = "lathe(" + ringList(rs, stem(o, "profile")) + ", 128)";
        return true;
    }

    bool prism(const PObj& o, Block& b) {
        const std::vector<Ring> rs = rings(o.pts, o.spline, true, 10);
        if (rs.empty()) return false;
        glm::dvec2 lo(1e30), hi(-1e30);
        for (const Ring& r : rs) for (const glm::dvec2& p : r) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
        const double y0 = std::min(o.f[0], o.f[1]), y1 = std::max(o.f[0], o.f[1]);
        if (y1 - y0 < 1e-9 || lo.x > hi.x) return false;
        const bool conic = o.sweep == "conic_sweep";
        const double grow = conic ? std::max({std::fabs(y0), std::fabs(y1), 1e-6}) : 1.0;
        if (conic) { lo = glm::min(lo * grow, glm::dvec2(0.0)); hi = glm::max(hi * grow, glm::dvec2(0.0)); }
        const double pad = 1e-3 * std::max({hi.x - lo.x, hi.y - lo.y, y1 - y0});
        b.head = "isosurface";
        b.items = {"function: fn(p) => " + std::string(conic ? "pov_cone_prism" : "pov_prism") + "(p, " +
                       ringList(rs, stem(o, "outline")) + ", " + num(y0) + ", " + num(y1) + ")",
                   "min: " + vec({lo.x - pad, y0 - pad, lo.y - pad}), "max: " + vec({hi.x + pad, y1 + pad, hi.y + pad})};
        if (!conic) b.items.push_back("max_gradient: 1");
        return true;
    }

    bool lettering(const PObj& o, Block& b) {
        if (o.file.empty() || o.text.empty()) {
            warn("text", "a text object whose font could not be found is left out");
            return false;
        }
        std::ifstream f(o.file, std::ios::binary);
        std::vector<unsigned char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        stbtt_fontinfo font;
        if (data.empty() || !stbtt_InitFont(&font, data.data(), stbtt_GetFontOffsetForIndex(data.data(), 0))) {
            warn("text " + o.file, "the font " + o.file + " cannot be read; its text is left out");
            return false;
        }
        const double scale = stbtt_ScaleForMappingEmToPixels(&font, 1.0f);
        b.head = "union";
        double pen = 0.0, penY = 0.0;
        for (std::size_t i = 0; i < o.text.size(); ++i) {
            const int ch = static_cast<unsigned char>(o.text[i]);
            const int glyph = stbtt_FindGlyphIndex(&font, ch);
            int adv = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(&font, glyph, &adv, &lsb);
            stbtt_vertex* v = nullptr;
            const int n = stbtt_GetGlyphShape(&font, glyph, &v);
            std::vector<Ring> rs;
            for (int k = 0; k < n; ++k) {
                const glm::dvec2 to(pen + v[k].x * scale, penY + v[k].y * scale);
                if (v[k].type == STBTT_vmove) { rs.push_back({to}); continue; }
                if (rs.empty()) continue;
                const glm::dvec2 from = rs.back().back(), c1(pen + v[k].cx * scale, penY + v[k].cy * scale),
                                 c2(pen + v[k].cx1 * scale, penY + v[k].cy1 * scale);
                if (v[k].type == STBTT_vline) { rs.back().push_back(to); continue; }
                for (int s = 1; s <= 6; ++s) {
                    const double t = s / 6.0, u = 1 - t;
                    rs.back().push_back(v[k].type == STBTT_vcurve
                                            ? from * (u * u) + c1 * (2 * u * t) + to * (t * t)
                                            : from * (u * u * u) + c1 * (3 * u * u * t) + c2 * (3 * u * t * t) + to * (t * t * t));
                }
            }
            stbtt_FreeShape(&font, v);
            if (!rs.empty()) {
                glm::dvec2 lo(1e30), hi(-1e30);
                for (const Ring& r : rs) for (const glm::dvec2& p : r) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
                Block g;
                g.head = "isosurface";
                // Swept along z: the prism's y is the letter's depth.
                g.items = {"function: fn(p) => pov_prism(p.xzy, " + ringList(rs, stem(o, "letter")) + ", 0, " + num(o.f[0]) + ")",
                           "min: " + vec({lo.x - 1e-3, lo.y - 1e-3, -1e-3}), "max: " + vec({hi.x + 1e-3, hi.y + 1e-3, o.f[0] + 1e-3}),
                           "max_gradient: 1"};
                b.kids.push_back(g.str());
            }
            pen += adv * scale + o.v[0].x;
            penY += o.v[0].y;
        }
        return !b.kids.empty();
    }

    bool sphereSweep(const PObj& o, bool csg, Block& b) {
        std::vector<std::pair<glm::dvec3, double>> pts;
        const std::size_t n = o.pts.size();
        if (o.spline == "linear_spline" || n < 4) {
            for (std::size_t i = 0; i < n; ++i) pts.emplace_back(o.pts[i], o.radii[i]);
        } else {
            const bool bs = o.spline == "b_spline";
            for (std::size_t i = 1; i + 2 < n; ++i) {
                for (int s = i == 1 ? 0 : 1; s <= 10; ++s) {
                    const double t = s / 10.0, t2 = t * t, t3 = t2 * t;
                    double w[4];
                    if (bs) {
                        w[0] = (1 - 3 * t + 3 * t2 - t3) / 6; w[1] = (4 - 6 * t2 + 3 * t3) / 6;
                        w[2] = (1 + 3 * t + 3 * t2 - 3 * t3) / 6; w[3] = t3 / 6;
                    } else {
                        w[0] = 0.5 * (-t + 2 * t2 - t3); w[1] = 0.5 * (2 - 5 * t2 + 3 * t3);
                        w[2] = 0.5 * (t + 4 * t2 - 3 * t3); w[3] = 0.5 * (-t2 + t3);
                    }
                    glm::dvec3 p(0.0);
                    double r = 0.0;
                    for (int k = 0; k < 4; ++k) {
                        p += o.pts[i - 1 + static_cast<std::size_t>(k)] * w[k];
                        r += o.radii[i - 1 + static_cast<std::size_t>(k)] * w[k];
                    }
                    pts.emplace_back(p, std::max(r, 1e-6));
                }
            }
        }
        b.head = csg || o.interior ? "merge" : "union";
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const auto& [c, r] = pts[i];
            if (r > 0.0) b.kids.push_back("sphere { " + vec(c) + ", " + num(r) + " }");
            if (i + 1 == pts.size()) break;
            const auto& [d, s] = pts[i + 1];
            const double l = glm::length(d - c);
            if (l <= std::fabs(r - s) + 1e-9) continue;   // one inside the other
            // The cone that touches both balls.
            const double sa = (r - s) / l, ca = std::sqrt(std::max(0.0, 1.0 - sa * sa));
            const glm::dvec3 ax = (d - c) / l;
            b.kids.push_back("cone { " + vec(c + ax * (r * sa)) + ", " + vec(d + ax * (s * sa)) + ", " + num(r * ca) + ", " +
                             num(s * ca) + " }");
        }
        return !b.kids.empty();
    }

    bool polynomial(const PObj& o, Block& b) {
        struct Term { int i, j, k; double c; };
        std::vector<Term> terms;
        if (o.kind == "quadric") {
            static const int e[10][3] = {{2, 0, 0}, {0, 2, 0}, {0, 0, 2}, {1, 1, 0}, {1, 0, 1}, {0, 1, 1},
                                         {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};
            for (int t = 0; t < 10; ++t) terms.push_back({e[t][0], e[t][1], e[t][2], o.f[static_cast<std::size_t>(t)]});
        } else {
            std::size_t t = 0;
            for (int i = o.order; i >= 0; --i)
                for (int j = o.order - i; j >= 0; --j)
                    for (int k = o.order - i - j; k >= 0; --k, ++t)
                        terms.push_back({i, j, k, t < o.f.size() ? o.f[t] : 0.0});
        }
        std::string s;
        for (const Term& t : terms) {
            if (t.c == 0.0) continue;
            std::string m;
            const int e[3] = {t.i, t.j, t.k};
            for (int a = 0; a < 3; ++a)
                for (int r = 0; r < e[a]; ++r) m += (m.empty() ? "" : " * ") + std::string(1, static_cast<char>('x' + a));
            const double c = std::fabs(t.c);
            std::string term = m.empty() ? num(c) : near(c, 1.0) ? m : num(c) + " * " + m;
            s += s.empty() ? (t.c < 0 ? "-" : "") + term : (t.c < 0 ? " - " : " + ") + term;
        }
        if (s.empty()) return false;
        // How far it goes: what it is clipped or bounded by.
        PObj box = o;
        box.xf = Xf{};
        glm::dvec3 lo, hi;
        if (!bounds(box, lo, hi)) {
            const double r = 10.0;
            lo = glm::dvec3(-r);
            hi = glm::dvec3(r);
            warn("endless " + o.kind, "a " + o.kind + " that goes on for ever is cut off 10 units from its origin");
        }
        const glm::dvec3 pad = (hi - lo) * 1e-3 + 1e-6;
        b.head = "isosurface";
        b.items = {"function: fn(p) {\n    let x = p.x\n    let y = p.y\n    let z = p.z\n    " + s + "\n}",
                   "min: " + vec(lo - pad), "max: " + vec(hi + pad), "open: true"};
        return true;
    }

    // --- Meshes ---------------------------------------------------------------------------
    bool mesh(const PObj& o, Block& b) {
        if (o.tris.empty()) return false;
        // Triangles with textures of their own are meshes of their own.
        std::vector<int> used;
        for (std::size_t t = 0; t < o.tris.size(); ++t) {
            const int tex = t < o.triTex.size() ? o.triTex[t] : -1;
            if (std::find(used.begin(), used.end(), tex) == used.end()) used.push_back(tex);
            if (used.size() > 256) break;
        }
        if (used.size() == 1 && used[0] < 0) {
            meshPart(o, -1, b);
            return true;
        }
        b.head = "group";
        for (int tex : used) {
            Block m;
            meshPart(o, tex, m);
            if (tex >= 0 && tex < static_cast<int>(o.texList.size())) {
                PObj t;
                t.kind = "mesh";
                t.textures.push_back({o.texList[static_cast<std::size_t>(tex)], glm::dmat4(1.0)});
                t.interior = o.interior;
                m.items.push_back("material: " + materialOf(t));
            }
            b.kids.push_back(m.str());
        }
        return true;
    }

    void meshPart(const PObj& o, int tex, Block& b) {
        struct Key {
            float p[3], n[3], t[2];
            bool operator==(const Key& k) const { return std::memcmp(this, &k, sizeof(Key)) == 0; }
        };
        struct Hash {
            std::size_t operator()(const Key& k) const {
                std::size_t h = 1469598103934665603ull;
                const auto* c = reinterpret_cast<const unsigned char*>(&k);
                for (std::size_t i = 0; i < sizeof(Key); ++i) h = (h ^ c[i]) * 1099511628211ull;
                return h;
            }
        };
        const bool nrm = !o.triNormals.empty() && !o.normals.empty();
        const bool uv = !o.uvs.empty() && (!o.triUvs.empty() || o.uvs.size() == o.verts.size());
        std::unordered_map<Key, int, Hash> index;
        std::vector<Key> verts;
        std::string faces;
        int nf = 0;
        for (std::size_t t = 0; t < o.tris.size(); ++t) {
            if ((t < o.triTex.size() ? o.triTex[t] : -1) != tex) continue;
            int id[3];
            for (int k = 0; k < 3; ++k) {
                Key key{};
                const int vi = o.tris[t][k];
                if (vi < 0 || vi >= static_cast<int>(o.verts.size())) { id[0] = id[1] = id[2] = 0; break; }
                const glm::dvec3& p = o.verts[static_cast<std::size_t>(vi)];
                for (int a = 0; a < 3; ++a) key.p[a] = static_cast<float>(p[a]) + 0.0f;
                if (nrm) {
                    const int ni = t < o.triNormals.size() ? o.triNormals[t][k] : vi;
                    glm::dvec3 n = ni >= 0 && ni < static_cast<int>(o.normals.size()) ? o.normals[static_cast<std::size_t>(ni)] : glm::dvec3(0, 1, 0);
                    const double l = glm::length(n);
                    n = l > 0.0 ? n / l : glm::dvec3(0, 1, 0);
                    for (int a = 0; a < 3; ++a) key.n[a] = static_cast<float>(n[a]) + 0.0f;
                }
                if (uv) {
                    const int ui = !o.triUvs.empty() && t < o.triUvs.size() ? o.triUvs[t][k] : vi;
                    const glm::dvec2 q = ui >= 0 && ui < static_cast<int>(o.uvs.size()) ? o.uvs[static_cast<std::size_t>(ui)] : glm::dvec2(0.0);
                    key.t[0] = static_cast<float>(q.x) + 0.0f;
                    key.t[1] = static_cast<float>(q.y) + 0.0f;
                }
                auto [it, fresh] = index.emplace(key, static_cast<int>(verts.size()));
                if (fresh) verts.push_back(key);
                id[k] = it->second;
            }
            if (id[0] == id[1] || id[1] == id[2] || id[0] == id[2]) continue;
            faces += (nf == 0 ? "" : nf % 10 == 0 ? ",\n    " : ", ") + std::string("[") + std::to_string(id[0]) + ", " +
                     std::to_string(id[1]) + ", " + std::to_string(id[2]) + "]";
            ++nf;
        }
        const auto rows = [&](auto get, int per) {
            std::string s;
            for (std::size_t i = 0; i < verts.size(); ++i)
                s += (i == 0 ? "" : static_cast<int>(i) % per == 0 ? ",\n    " : ", ") + get(verts[i]);
            return s;
        };
        const auto f3 = [](const float* v) { return "[" + num(v[0], 6) + ", " + num(v[1], 6) + ", " + num(v[2], 6) + "]"; };
        b.head = "mesh";
        const std::string name = o.name.empty() ? "mesh" + std::to_string(++m_meshes) : o.name;
        b.items = {"vertices: " + list(name + "_vertices", rows([&](const Key& k) { return f3(k.p); }, 5))};
        if (nrm) b.items.push_back("normals: " + list(name + "_normals", rows([&](const Key& k) { return f3(k.n); }, 5)));
        if (uv) b.items.push_back("uvs: " + list(name + "_uvs", rows([&](const Key& k) { return "[" + num(k.t[0], 6) + ", " + num(k.t[1], 6) + "]"; }, 8)));
        b.items.push_back("faces: " + list(name + "_faces", faces));
        if (o.smooth && !nrm) b.items.push_back("smooth: true");
    }

    // A function as a closure of three numbers.
    std::string closure(const PFunc& f) {
        if (f.kind == PFunc::Expr && f.name.empty()) {
            std::vector<std::string> a = paramNames(f);
            while (a.size() < 3) a.push_back("_" + std::to_string(a.size()));
            return "fn(" + a[0] + ", " + a[1] + ", " + a[2] + ") => " + (f.body ? fcode(*f.body, a).first : std::string("0"));
        }
        const std::string call = f.kind == PFunc::Internal ? internal(f, {"x", "y", "z"}) : function(f) + "(x, y, z)";
        return "fn(x, y, z) => " + (f.kind == PFunc::Pigment ? "pov_gray(" + call + ")" : call);
    }

    bool heightField(const PObj& o, Block& b) {
        if (o.function) {
            const auto cells = [](int n) { return std::clamp(n - 1, 4, 400); };
            b.head = "pov_height_function(" + closure(*o.function) + ", " + std::to_string(cells(o.resX)) + ", " +
                     std::to_string(cells(o.resY)) + ", " + num(o.f[0]) + ", " +
                     (o.f[1] != 0.0 || o.smooth ? "true" : "false") + ")";
            return true;
        }
        int w = 0, h = 0, n = 0;
        if (o.file.empty() || !stbi_info(o.file.c_str(), &w, &h, &n)) {
            warn("hf " + o.file, "the height field " + o.file + " cannot be read; it is left out");
            return false;
        }
        const int res = std::clamp(std::max(w, h) - 1, 8, 400);
        b.head = "pov_height_field(\"" + fileName(o.file) + "\", " + std::to_string(res) + ", " + num(o.f[0]) + ", " +
                 (o.f[1] != 0.0 || o.smooth ? "true" : "false") + ")";
        return true;
    }

    // --- Lights, the camera, the sky --------------------------------------------------------
    // Without radiosity a POV-Ray scene's shadows are filled by the finishes'
    // ambient. Here a dim even sky does that -- as bright as gives a surface in
    // the open what its ambient did -- and light that really bounces.
    void ambientFill() {
        if (m_sc.radiosity) return;
        double sum = 0.0;
        int n = 0;
        std::set<const Finish*> seen;
        const std::function<void(const Pig&)> tex = [&](const Pig& p) {
            const Pig& c = content(p);
            if (c.kind == Pig::Texture && c.layers.empty() && c.map.empty() && c.finish && seen.insert(c.finish.get()).second) {
                const glm::dvec3 amb = c.finish->ambientColor * m_sc.ambientLight;
                const double a = (amb.x + amb.y + amb.z) / 3.0;
                if (c.finish->diffuse > 0.15 && a < 0.7) { sum += std::min(1.0, a / c.finish->diffuse); ++n; }
            }
            for (const Pig::Entry& e : c.map) if (e.node) tex(*e.node);
            for (const PigP& l : c.layers) tex(*l);
            for (const PigP& l : c.list) tex(*l);
        };
        std::set<const PObj*> done;
        const std::function<void(const PObj&)> obj = [&](const PObj& o) {
            if (!done.insert(&o).second) return;
            for (const TexUse& t : o.textures) tex(*t.tex);
            if (o.base) obj(*o.base);
            for (const PObjP& c : o.children) obj(*c);
        };
        for (const PObjP& o : m_sc.items) obj(*o);
        // Bounced light does part of it.
        m_fill = n > 0 ? 0.8 * sum / n : 0.13;
    }

    void sceneScale() {
        glm::dvec3 from(0.0);
        if (m_sc.camera) {
            const PCamera& c = *m_sc.camera;
            from = glm::dvec3(c.xf.m * glm::dvec4(c.location, 1.0));
            m_target = c.lookAtSet ? glm::dvec3(c.xf.m * glm::dvec4(c.lookAt, 1.0))
                                   : from + glm::dvec3(c.xf.m * glm::dvec4(c.direction, 0.0)) * 5.0;
        }
        m_sceneRadius = std::max(1e-3, glm::length(from - m_target));
    }

    std::string light(const PObj& o, bool nested) {
        ++m_lights;
        const double peak = std::max({o.color.x, o.color.y, o.color.z, 0.0});
        if (peak <= 0.0) return {};
        const glm::dvec3 pos(o.xf.m * glm::dvec4(o.v[0], 1.0));
        const double dist = glm::length(pos - m_target);
        // How wide an area light is, as the ball it stands for.
        double radius = 0.0;
        if (o.area) radius = std::sqrt(std::max(glm::length(o.area1), glm::length(o.area2)) *
                                       std::max(std::min(glm::length(o.area1), glm::length(o.area2)),
                                                0.25 * std::max(glm::length(o.area1), glm::length(o.area2))) / kPi);
        Block b;
        // Colours past 1 are brightness.
        const glm::dvec3 tint = o.color / peak;
        const std::string col = "color: " + colour(tint);
        const double level = m_linear ? peak : std::pow(peak, 2.2);
        const std::string bright = near(level, 1.0) ? "pi" : num(kPi * level, 5);
        if (!nested && !o.spot && !m_sunTaken && o.fadeDistance <= 0.0 && !o.shadowless &&
            (o.parallel || dist > 25.0 * m_sceneRadius)) {
            m_sunTaken = true;
            b.head = "sun";
            const glm::dvec3 to = o.parallel ? glm::dvec3(o.xf.m * glm::dvec4(o.pointAt, 1.0)) : m_target;
            glm::dvec3 d = pos - to;
            d = glm::length(d) > 0.0 ? glm::normalize(d) : glm::dvec3(0, 1, 0);
            b.items = {"direction: " + vec(d, 5), col, "intensity: " + bright,
                       "angle: " + num(radius > 0.0 ? glm::degrees(2.0 * std::atan(radius / std::max(dist, 1e-6))) : 0.0, 4)};
            return b.str();
        }
        b.head = o.spot ? "spot" : "light";
        b.items = {"position: " + vec(o.v[0])};
        if (o.spot) {
            b.items.push_back("look_at: " + vec(o.pointAt));
            const double d = std::max(1e-6, glm::length(o.pointAt - o.v[0]));
            double outer = o.falloff, inner = o.spotRadius;
            if (o.cylinderLight) {   // there they are widths, not angles
                outer = glm::degrees(std::atan(o.falloff / d));
                inner = glm::degrees(std::atan(o.spotRadius / d));
            }
            outer = std::clamp(outer, 0.5, 89.0);
            b.items.push_back("angle: " + num(outer, 5));
            b.items.push_back("inner: " + num(std::clamp(inner, 0.0, outer - 0.1), 5));
        }
        b.items.push_back(col);
        b.items.push_back("intensity: " + bright);
        b.items.push_back("radius: " + num(radius, 4));
        if (o.fadeDistance > 0.0 && o.fadePower > 0.0) {
            b.items.push_back("falloff: " + num(o.fadePower, 4));
            b.items.push_back("fade: " + num(o.fadeDistance));
        } else {
            b.items.push_back("falloff: 0");
        }
        if (dist * 4.0 > 1e5) b.items.push_back("range: " + num(dist * 100.0, 3));
        if (o.shadowless) b.items.push_back("shadow: false");
        ops(o.xf.ops, b.items);
        return b.str();
    }

    std::string camera() {
        Block b;
        b.head = "camera";
        PCamera def;
        const PCamera& c = m_sc.camera ? *m_sc.camera : def;
        b.items = {"position: " + vec(c.location)};
        if (c.lookAtSet) b.items.push_back("look_at: " + vec(c.lookAt));
        else b.items.push_back("direction: " + vec(glm::length(c.direction) > 0.0 ? c.direction : glm::dvec3(0, 0, 1)));
        const glm::dvec3 up = c.lookAtSet ? c.sky : c.up;
        if (!nearV(glm::normalize(glm::length(up) > 0.0 ? up : glm::dvec3(0, 1, 0)), {0, 1, 0})) b.items.push_back("up: " + vec(up));
        const double r = std::max(1e-9, glm::length(c.right)), u = std::max(1e-9, glm::length(c.up));
        double fov;
        if (c.angleSet && c.angle > 0.0 && c.angle < 179.0)
            fov = 2.0 * glm::degrees(std::atan(std::tan(glm::radians(c.angle) / 2.0) * u / r));
        else
            fov = 2.0 * glm::degrees(std::atan(0.5 * u / std::max(1e-9, glm::length(c.direction))));
        if (c.type == "orthographic") {
            // As high as up says; as high as the perspective picture is where
            // it looks, when the size comes from its angle.
            double high = u;
            if (c.angleSet || !c.sized)
                high = 2.0 * std::tan(glm::radians(fov) / 2.0) * (c.lookAtSet ? glm::length(c.lookAt - c.location) : 1.0);
            b.items.push_back("ortho: " + num(std::max(1e-6, high), 6));
        } else {
            b.items.push_back("fov: " + num(std::clamp(fov, 1.0, 170.0), 6));
        }
        if (c.aperture > 0.0 && c.focalSet) {
            // POV-Ray's aperture is how wide the lens is at the focal plane's
            // distance scale: the radius is half of it.
            b.items.push_back("aperture: " + num(0.5 * c.aperture * 0.1, 4));
            b.items.push_back("focus: " + num(std::max(1e-6, glm::length(c.focalPoint - c.location))));
        }
        ops(c.xf.ops, b.items);
        return b.str();
    }

    std::string render() {
        int w = m_opt.width, h = m_opt.height;
        if (m_sc.camera) {
            const double aspect = std::max(1e-6, glm::length(m_sc.camera->right)) / std::max(1e-6, glm::length(m_sc.camera->up));
            if (w <= 0 && h <= 0) { w = m_sc.width; h = static_cast<int>(std::lround(w / aspect)); }
            else if (w <= 0) w = static_cast<int>(std::lround(h * aspect));
            else if (h <= 0) h = static_cast<int>(std::lround(w / aspect));
        }
        if (w <= 0) w = m_sc.width;
        if (h <= 0) h = m_sc.height;
        return "render { width: " + std::to_string(std::clamp(w, 8, 16384)) + ", height: " + std::to_string(std::clamp(h, 8, 16384)) +
               ", samples: 256, bounces: " + std::to_string(std::clamp(m_sc.maxTraceLevel + 2, 6, 24)) + ", tonemap: \"linear\" }";
    }

    std::string sky() {
        const glm::dvec3 fill(m_fill);
        const glm::dvec3 bg = m_sc.backgroundSet ? m_sc.background.rgb() : glm::dvec3(0.0);
        // What a sky_sphere shows, as a function of the direction.
        std::string look;
        glm::dvec3 plain = bg;
        if (!m_sc.skySphere.empty()) {
            auto all = std::make_shared<Pig>();
            all->kind = Pig::Texture;
            auto finish = std::make_shared<Finish>();
            finish->diffuse = 1.0;
            finish->ambientColor = glm::dvec3(0.0);
            auto base = std::make_shared<Pig>();
            base->color.c[0] = bg.x; base->color.c[1] = bg.y; base->color.c[2] = bg.z;
            for (std::size_t i = 0; i <= m_sc.skySphere.size(); ++i) {
                auto t = std::make_shared<Pig>();
                t->kind = Pig::Texture;
                t->pigment = i == 0 ? PigP(base) : m_sc.skySphere[i - 1];
                t->finish = finish;
                all->layers.push_back(t);
            }
            all->xf = m_sc.skyXf;
            m_keep.push_back(all);
            const Ex e = use(*all, Color, m_mirror ? "[d.x, d.y, -d.z]" : "d", "sky");
            if (e.known) plain = e.c;
            else look = m_linear ? "fn(d) => srgb(" + e.code + ")" : "fn(d) => " + e.code;
        }
        Block b;
        b.head = "sky";
        if (m_sc.radiosity) {
            // There the sky lights the scene, as it does here.
            if (!look.empty()) b.items = {"color: " + look};
            else b.items = {"zenith: " + colour(plain), "horizon: " + colour(plain), "ground: " + colour(plain)};
            return b.str();
        }
        // Without radiosity it lit nothing: the light is what stood in for
        // light from all around (ambientFill), the sky only what is seen.
        b.items = {"zenith: " + colour(fill), "horizon: " + colour(fill), "ground: " + colour(fill),
                   "background: " + (look.empty() ? colour(plain) : look)};
        return b.str();
    }

    std::string fog() {
        Block b;
        b.head = "fog";
        b.items = {"density: " + num(1.0 / m_sc.fogDistance, 4), "color: " + colour(m_sc.fogColor.rgb()),
                   "sun_color: " + colour(m_sc.fogColor.rgb())};
        if (m_sc.fogType == 2) {
            b.items.push_back("height: " + num(m_sc.fogOffset));
            if (m_sc.fogAlt > 0.0) b.items.push_back("falloff: " + num(1.0 / m_sc.fogAlt, 4));
        }
        return b.str();
    }

    std::string header(bool scene) {
        std::string s = "// " + m_file.filename().string() + (scene ? "" : " (an include file: what it declares)") +
                        ", imported from POV-Ray.\n";
        std::string list;
        for (std::size_t i = 1; i < m_sc.files.size(); ++i)
            list += (list.empty() ? "" : ", ") + fs::path(m_sc.files[i]).filename().string();
        if (!list.empty()) s += "// Includes read: " + list + ".\n";
        s += "// Declarations the scene does not use, loops and macros are not in here: POV-Ray works them\n"
             "// out while it reads a scene, and so did the import.\n";
        if (!m_sc.warnings.empty()) {
            s += "//\n// What did not come over as it was:\n";
            for (const std::string& w : m_sc.warnings) {
                std::string line = w;
                for (char& c : line) if (c == '\n' || c == '\r') c = ' ';
                s += "//   - " + line + "\n";
            }
        }
        return s + "\n";
    }
};

} // namespace

std::string emit(Scene& scene, const fs::path& file, const ImportOptions& options, int& objects, int& lights,
                 int& textures, std::string* data) {
    Writer w(scene, file, options);
    return w.run(objects, lights, textures, data);
}

// --- The import ----------------------------------------------------------------------

ImportResult importSource(const std::string& source, const fs::path& file, const ImportOptions& options) {
    ImportResult r;
    const auto fresh = [&] {
        Scene sc;
        if (options.width > 0) sc.width = options.width;
        if (options.height > 0) sc.height = options.height;
        else if (options.width > 0) sc.height = std::max(1, options.width * 3 / 4);
        return sc;
    };
    Scene sc = fresh();
    std::string ext = file.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    try {
        try {
            parse(sc, source, file, options, r.files);
        } catch (const PovError& e) {
            // An include file on its own counts on what the scenes it is made
            // for include before it.
            if (ext != ".inc" || std::string(e.what()).rfind("unknown ", 0) == std::string::npos) throw;
            sc = fresh();
            r.files.clear();
            ImportOptions o = options;
            o.before = {"colors.inc", "shapes.inc", "shapes_old.inc", "consts.inc", "textures.inc", "finish.inc",
                        "metals.inc", "golds.inc", "woods.inc"};
            parse(sc, source, file, o, r.files);
        }
        r.strahl = emit(sc, file, options, r.objects, r.lights, r.textures, &r.data);
        r.ok = true;
    } catch (const PovError& e) {
        Diagnostic d;
        d.file = e.loc.file >= 0 && e.loc.file < static_cast<int>(sc.files.size())
               ? sc.files[static_cast<std::size_t>(e.loc.file)] : file.string();
        d.line = e.loc.line;
        d.col = e.loc.col;
        d.message = e.what();
        r.errors.push_back(d);
    } catch (const std::exception& e) {
        Diagnostic d;
        d.file = file.string();
        d.message = e.what();
        r.errors.push_back(d);
    }
    r.warnings = sc.warnings;
    return r;
}

ImportResult importFile(const fs::path& file, const ImportOptions& options) {
    std::ifstream f(file, std::ios::binary);
    if (!f) {
        ImportResult r;
        Diagnostic d;
        d.file = file.string();
        d.message = "cannot open the file";
        r.errors.push_back(d);
        return r;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    return importSource(ss.str(), file, options);
}

} // namespace strahl::pov
