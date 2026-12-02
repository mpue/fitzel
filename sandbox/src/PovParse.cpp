// POV-Ray's scene language, read the way POV-Ray reads it (PovImport.hpp).
//
// POV-Ray has no separate macro pass and no runtime: its parser takes tokens
// from a stream on which #declare, #if, #while, #macro and #include are acted
// on as they come past, and whatever is left is parsed into the scene. A macro
// call is its body spliced into the stream (so a macro can stand for an
// object, a texture, a number, or half of a vector); an #include is the file
// spliced in where it stands (even inside object { }); a #while loop seeks
// back to its condition. This file is that machine: next() is the stream with
// the directives acted on, and the rest is an ordinary recursive descent over
// what it hands out -- evaluating expressions as it goes, building the scene.
//
// Values are copied on use as in POV-Ray. Pigments, normals and textures are
// shared nodes that a modification copies (Pig::origin remembers the declared
// node a copy was only moved from, so the script can say T_Copper { scale: 2 }
// instead of spelling the texture out again).

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include <glm/gtc/matrix_transform.hpp>

#include "PovInternal.hpp"
#include "TraceFunc.hpp"

namespace fs = std::filesystem;

namespace strahl::pov {

glm::dmat4 XfOp::matrix() const {
    switch (kind) {
    case Translate: return glm::translate(glm::dmat4(1.0), v);
    case Scale:     return glm::scale(glm::dmat4(1.0), v);
    case Rotate: {
        // x first, then y, then z -- POV-Ray's order, and its matrices are
        // the right-handed formulas number for number.
        const glm::dvec3 r = glm::radians(v);
        return glm::rotate(glm::dmat4(1.0), r.z, glm::dvec3(0, 0, 1)) *
               glm::rotate(glm::dmat4(1.0), r.y, glm::dvec3(0, 1, 0)) *
               glm::rotate(glm::dmat4(1.0), r.x, glm::dvec3(1, 0, 0));
    }
    case Matrix: return m;
    }
    return glm::dmat4(1.0);
}

void Xf::push(const XfOp& op) {
    ops.push_back(op);
    m = op.matrix() * m;
}

namespace {

constexpr double kPi = 3.14159265358979323846;

// --- Tokens --------------------------------------------------------------------

struct Tok {
    enum T : std::uint8_t { End, Num, Str, Word, Punct, Hash } t = End;
    std::string s;        // Word, Punct, Str, Hash (the directive's word)
    double num = 0.0;
    int file = -1, line = 0, col = 0;
};

struct SrcFile {
    std::string path;
    std::vector<Tok> toks;
};

void lex(const std::string& src, int fileIndex, std::vector<Tok>& out) {
    std::size_t i = 0;
    int line = 1, col = 1;
    const auto adv = [&](std::size_t n = 1) {
        for (std::size_t k = 0; k < n && i < src.size(); ++k, ++i) {
            if (src[i] == '\n') { ++line; col = 1; }
            else ++col;
        }
    };
    const auto fail = [&](const std::string& m) { throw PovError(PLoc{fileIndex, line, col}, m); };
    while (i < src.size()) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        if (std::isspace(c) || c == 0x1a) { adv(); continue; }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') {
            while (i < src.size() && src[i] != '\n') adv();
            continue;
        }
        if (c == '/' && i + 1 < src.size() && src[i + 1] == '*') {
            // POV-Ray's block comments nest.
            int depth = 0;
            do {
                if (i + 1 < src.size() && src[i] == '/' && src[i + 1] == '*') { ++depth; adv(2); }
                else if (i + 1 < src.size() && src[i] == '*' && src[i + 1] == '/') { --depth; adv(2); }
                else if (i >= src.size()) fail("this comment is never closed");
                else adv();
            } while (depth > 0 && i < src.size());
            continue;
        }
        Tok t;
        t.file = fileIndex;
        t.line = line;
        t.col = col;
        if (std::isdigit(c) || (c == '.' && i + 1 < src.size() && std::isdigit(static_cast<unsigned char>(src[i + 1])))) {
            std::size_t j = i;
            while (j < src.size() && std::isdigit(static_cast<unsigned char>(src[j]))) ++j;
            if (j < src.size() && src[j] == '.') {
                ++j;
                while (j < src.size() && std::isdigit(static_cast<unsigned char>(src[j]))) ++j;
            }
            if (j < src.size() && (src[j] == 'e' || src[j] == 'E')) {
                std::size_t k = j + 1;
                if (k < src.size() && (src[k] == '+' || src[k] == '-')) ++k;
                if (k < src.size() && std::isdigit(static_cast<unsigned char>(src[k]))) {
                    j = k;
                    while (j < src.size() && std::isdigit(static_cast<unsigned char>(src[j]))) ++j;
                }
            }
            t.t = Tok::Num;
            t.num = std::strtod(src.substr(i, j - i).c_str(), nullptr);
            adv(j - i);
            out.push_back(t);
            continue;
        }
        if (std::isalpha(c) || c == '_') {
            std::size_t j = i;
            while (j < src.size() && (std::isalnum(static_cast<unsigned char>(src[j])) || src[j] == '_')) ++j;
            t.t = Tok::Word;
            t.s = src.substr(i, j - i);
            adv(j - i);
            out.push_back(t);
            continue;
        }
        if (c == '#') {
            adv();
            while (i < src.size() && (src[i] == ' ' || src[i] == '\t')) adv();
            std::size_t j = i;
            while (j < src.size() && (std::isalnum(static_cast<unsigned char>(src[j])) || src[j] == '_')) ++j;
            if (j == i) fail("a # with no directive after it");
            t.t = Tok::Hash;
            t.s = src.substr(i, j - i);
            adv(j - i);
            out.push_back(t);
            continue;
        }
        if ((c == '$' || c == '%') && i + 1 < src.size() &&
            (std::isalpha(static_cast<unsigned char>(src[i + 1])) || src[i + 1] == '_')) {
            // MegaPOV's short for #declare and #local.
            t.t = Tok::Hash;
            t.s = c == '$' ? "declare" : "local";
            adv();
            out.push_back(t);
            continue;
        }
        if (c == '"') {
            adv();
            std::string s;
            while (i < src.size() && src[i] != '"') {
                if (src[i] == '\\' && i + 1 < src.size()) {
                    const char e = src[i + 1];
                    switch (e) {
                    case 'n': s += '\n'; break;
                    case 't': s += '\t'; break;
                    case 'r': s += '\r'; break;
                    case 'a': s += '\a'; break;
                    case 'b': s += '\b'; break;
                    case 'f': s += '\f'; break;
                    case 'v': s += '\v'; break;
                    case '\\': s += '\\'; break;
                    case '"': s += '"'; break;
                    case '\'': s += '\''; break;
                    default: s += '\\'; s += e; break;
                    }
                    adv(2);
                    continue;
                }
                s += src[i];
                adv();
            }
            if (i >= src.size()) fail("this string is never closed");
            adv();
            t.t = Tok::Str;
            t.s = s;
            out.push_back(t);
            continue;
        }
        t.t = Tok::Punct;
        if (i + 1 < src.size()) {
            const std::string two = src.substr(i, 2);
            if (two == "<=" || two == ">=" || two == "!=") {
                t.s = two;
                adv(2);
                out.push_back(t);
                continue;
            }
        }
        if (std::strchr("{}()[]<>,;.+-*/?:=!&|", static_cast<int>(c)) == nullptr)
            fail(std::string("unexpected character '") + static_cast<char>(c) + "'");
        t.s = std::string(1, static_cast<char>(c));
        adv();
        out.push_back(t);
    }
}

// --- Values ----------------------------------------------------------------------

struct Value;
using Slot = std::shared_ptr<Value>;

struct PArray {
    std::vector<int>  dims;
    std::vector<Slot> el;
};

struct PMacro {
    std::string name;
    int file = 0;
    std::size_t bodyStart = 0, bodyEnd = 0;
    std::vector<std::string> params;
    std::vector<bool> optional;
    PLoc loc;
};

struct PSpline {
    std::string type = "linear_spline";
    std::vector<std::pair<double, std::array<double, 5>>> pts;
    int n = 3;
};

struct SkyValue {
    std::vector<PigP> pigments;
    Xf xf;
};

// A file the scene reads (#fopen ... read).
struct PFile {
    std::string path, data;
    std::size_t pos = 0;
    bool write = false;
    // On to the next value; false when there is none.
    bool more() {
        while (pos < data.size() && (std::isspace(static_cast<unsigned char>(data[pos])) || data[pos] == ',' || data[pos] == 0x1a)) ++pos;
        return pos < data.size();
    }
};

struct PMaterial {
    PigP tex;
    std::shared_ptr<const Interior> interior;
};

struct Value {
    enum T : std::uint8_t {
        None, Num, Str, Obj, Pig, Finish, Interior, Material, Map, Func, Array, Xform, Camera, Spline,
        Sky, Macro, File, Other,
    } t = None;
    int  n = 1;                // Num: 1 a float, 2..5 a vector
    bool color = false;
    double v[5] = {0, 0, 0, 0, 0};
    std::string s;
    std::shared_ptr<const void> p;

    static Value num(double x) { Value r; r.t = Num; r.v[0] = x; return r; }
    static Value vec(const glm::dvec3& x) { Value r; r.t = Num; r.n = 3; r.v[0] = x.x; r.v[1] = x.y; r.v[2] = x.z; return r; }
    static Value str(std::string x) { Value r; r.t = Str; r.s = std::move(x); return r; }
    double f() const { return v[0]; }
    glm::dvec3 v3() const {
        if (n == 1) return glm::dvec3(v[0]);
        return glm::dvec3(v[0], v[1], n > 2 ? v[2] : 0.0);
    }
    Colour colour() const {
        Colour c;
        if (n == 1) { for (double& x : c.c) x = v[0]; return c; }
        for (int i = 0; i < 5; ++i) c.c[i] = i < n ? v[i] : 0.0;
        return c;
    }
    template <class X> std::shared_ptr<const X> as() const { return std::static_pointer_cast<const X>(p); }
};

const char* typeWord(const Value& v) {
    switch (v.t) {
    case Value::None: return "nothing";
    case Value::Num: return v.color ? "colour" : v.n == 1 ? "float" : "vector";
    case Value::Str: return "string";
    case Value::Obj: return "object";
    case Value::Pig: {
        const auto p = v.as<Pig>();
        return p->kind == Pig::Pigment ? "pigment" : p->kind == Pig::Normal ? "normal" : "texture";
    }
    case Value::Finish: return "finish";
    case Value::Interior: return "interior";
    case Value::Material: return "material";
    case Value::Map: return "map";
    case Value::Func: return "function";
    case Value::Array: return "array";
    case Value::Xform: return "transform";
    case Value::Camera: return "camera";
    case Value::Spline: return "spline";
    case Value::Sky: return "sky_sphere";
    case Value::Macro: return "macro";
    case Value::File: return "file";
    case Value::Other: return "declared value";
    }
    return "?";
}

const std::unordered_set<std::string>& objectWords() {
    static const std::unordered_set<std::string> w = {
        "sphere", "box", "cylinder", "cone", "torus", "plane", "disc", "union", "merge", "intersection",
        "difference", "object", "light_source", "light_group", "isosurface", "superellipsoid", "blob",
        "lathe", "sor", "prism", "sphere_sweep", "mesh", "mesh2", "triangle", "smooth_triangle", "polygon",
        "height_field", "text", "julia_fractal", "bicubic_patch", "parametric", "poly", "polynomial",
        "cubic", "quartic", "quadric", "ovus", "lemon",
    };
    return w;
}

const std::unordered_set<std::string>& patternWords() {
    static const std::unordered_set<std::string> w = {
        "agate", "aoi", "average", "boxed", "brick", "bozo", "bumps", "cells", "checker", "crackle",
        "cylindrical", "density_file", "dents", "facets", "function", "gradient", "granite", "hexagon",
        "image_map", "image_pattern", "julia", "leopard", "magnet", "mandel", "marble", "object", "onion",
        "pavement", "pigment_pattern", "planar", "quilted", "radial", "ripples", "slope", "spherical",
        "spiral1", "spiral2", "spotted", "square", "tiling", "triangular", "waves", "wood", "wrinkles",
        "bump_map",
    };
    return w;
}

bool isColourWord(const std::string& w) {
    return w == "color" || w == "colour" || w == "rgb" || w == "rgbf" || w == "rgbt" || w == "rgbft" ||
           w == "srgb" || w == "srgbf" || w == "srgbt" || w == "srgbft" || w == "red" || w == "green" ||
           w == "blue" || w == "filter" || w == "transmit";
}

// The random numbers of rand(): POV-Ray's own generator, so a scene that
// scatters things with seed(42) scatters them where POV-Ray does.
double povRand(std::uint32_t& state) {
    state = state * 1812433253u + 12345u;
    return static_cast<double>(state) / 4294967295.0;
}

// --- The parser -------------------------------------------------------------------

class Parser {
public:
    Parser(Scene& sc, const ImportOptions& opt, std::vector<fs::path>& filesRead)
        : m_sc(sc), m_opt(opt), m_read(filesRead) {
        m_scopes.emplace_back();   // the global table
        auto def = std::make_shared<Pig>();
        def->kind = Pig::Texture;
        auto pg = std::make_shared<Pig>();
        pg->kind = Pig::Pigment;   // POV-Ray's default pigment: black
        def->pigment = pg;
        def->finish = std::make_shared<Finish>();
        m_defTex = def;
        m_sc.defaultTexture = m_defTex;
    }

    void run(const std::string& source, const fs::path& file) {
        m_mainDir = file.parent_path();
        const int fi = addFile(file.string(), source);
        pushFile(fi, false);
        for (auto it = m_opt.before.rbegin(); it != m_opt.before.rend(); ++it) {
            Tok at;
            at.file = fi;
            if (!findFile(*it, at).empty() && fs::path(*it).filename() != file.filename()) include(*it, at);
        }
        while (true) {
            Tok t = next();
            if (t.t == Tok::End) break;
            statement(t);
        }
        if (!m_cond.empty()) throw PovError(m_cond.back().loc, "this #" + m_cond.back().word + " has no #end");
        m_sc.defaultTexture = m_defTex;
        if (!m_mainVersionSet) m_sc.version = 3.7;
        else m_sc.version = m_mainVersion;
        m_sc.versionSet = m_mainVersionSet;
    }

private:
    Scene& m_sc;
    const ImportOptions& m_opt;
    std::vector<fs::path>& m_read;
    fs::path m_mainDir;
    std::vector<SrcFile> m_files;
    std::unordered_map<std::string, int> m_fileIndex;

    struct Input {
        int file = 0;
        std::size_t pos = 0, end = 0;
        bool macro = false;
        std::size_t scopes = 0;   // scope stack size to return to
        std::size_t conds = 0;    // cond stack size at entry
        // Tokens put back, last one first. Per input: a token looked at
        // ahead and put back belongs after an include or a macro that
        // starts in the meantime, not before it.
        std::vector<Tok> back;
    };
    std::vector<Input> m_in;

    struct Cond {
        std::string word;         // if, while, for, switch
        PLoc loc;
        std::size_t pos = 0;      // while: the #while token; for: the body's first token
        std::string var;          // for
        double end = 0.0, step = 1.0;
        Value value;              // switch
    };
    std::vector<Cond> m_cond;

    struct Scope { std::unordered_map<std::string, Slot> vars; };
    std::vector<Scope> m_scopes;

    PigP m_defTex;
    double m_version = 3.7, m_mainVersion = 3.7;
    bool m_mainVersionSet = false;
    bool m_opPos = false;         // the next token is looked at only to see whether an expression goes on
    std::vector<std::uint32_t> m_rand;
    std::unordered_set<std::string> m_warned;
    long long m_steps = 0;
    std::unordered_map<const PObj*, std::shared_ptr<Query>> m_queries;   // trace(), inside()
    std::vector<std::shared_ptr<const PObj>> m_asked;                     // kept, so an address stays one object's
    struct Asked { std::vector<double> more; std::unique_ptr<FunctionQuery> q; };
    std::unordered_map<const PFunc*, std::vector<Asked>> m_askedFn;       // functions evaluated while reading
    std::vector<std::shared_ptr<const PFunc>> m_askedKeep;
    std::unordered_map<const Pig*, std::shared_ptr<PFunc>> m_askedPig;    // eval_pigment()
    std::vector<std::string> m_missing;                                   // includes that were not found

    // --- Files --------------------------------------------------------------
    int addFile(const std::string& path, const std::string& source) {
        SrcFile f;
        f.path = path;
        const int idx = static_cast<int>(m_files.size());
        m_sc.files.push_back(path);
        lex(source, idx, f.toks);
        m_files.push_back(std::move(f));
        m_fileIndex[path] = idx;
        m_read.push_back(path);
        return idx;
    }

    void pushFile(int fi, bool include) {
        Input in;
        in.file = fi;
        in.pos = 0;
        in.end = m_files[static_cast<std::size_t>(fi)].toks.size();
        in.scopes = m_scopes.size();
        in.conds = m_cond.size();
        if (include) m_scopes.emplace_back();   // an include file's #local names stay in it
        m_in.push_back(in);
    }

    PLoc locOf(const Tok& t) const { return PLoc{t.file, t.line, t.col}; }
    [[noreturn]] void fail(const Tok& t, const std::string& m) const { throw PovError(locOf(t), m); }

    void warn(const Tok& t, const std::string& key, const std::string& msg) {
        if (!m_warned.insert(key).second) return;
        std::string w = msg;
        if (t.file >= 0 && t.file < static_cast<int>(m_files.size()))
            w = fs::path(m_files[static_cast<std::size_t>(t.file)].path).filename().string() + ":" +
                std::to_string(t.line) + ": " + msg;
        m_sc.warnings.push_back(w);
    }

    // Something the scene names and nothing declared.
    [[noreturn]] void unknown(const Tok& t, const std::string& m) const {
        std::string why;
        for (const std::string& f : m_missing) why += (why.empty() ? "" : ", ") + f;
        fail(t, m + (why.empty() ? "" : " (include files that were not found: " + why + ")"));
    }

    fs::path findFile(const std::string& name, const Tok& at) const {
        std::vector<fs::path> dirs;
        if (at.file >= 0) dirs.push_back(fs::path(m_files[static_cast<std::size_t>(at.file)].path).parent_path());
        dirs.push_back(m_mainDir);
        for (const fs::path& d : m_opt.includeDirs) dirs.push_back(d);
        for (const fs::path& d : standardIncludeDirs()) dirs.push_back(d);
        std::error_code ec;
        const fs::path asked(name);
        if (asked.is_absolute() && fs::is_regular_file(asked, ec)) return asked;
        for (const fs::path& d : dirs) {
            const fs::path p = d / asked;
            if (fs::is_regular_file(p, ec)) return p;
        }
        // Scenes written on Windows name their files in any case.
        std::string lower = asked.filename().string();
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (const fs::path& d : dirs) {
            fs::path dir = (d / asked).parent_path();
            if (dir.empty()) dir = ".";
            if (!fs::is_directory(dir, ec)) continue;
            for (const auto& e : fs::directory_iterator(dir, ec)) {
                std::string n = e.path().filename().string();
                for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (n == lower && e.is_regular_file(ec)) return e.path();
            }
        }
        return {};
    }

    void include(const std::string& name, const Tok& at) {
        const fs::path p = findFile(name, at);
        if (p.empty()) {
            // Not the end of it: what it would have declared may not be needed
            // (a scene without its trees is still a scene). What needs it says
            // so (unknown()).
            m_missing.push_back(name);
            warn(at, "missing " + name, "cannot find the include file \"" + name + "\"" +
                         (standardIncludeDirs().empty() && name.find(".inc") != std::string::npos
                              ? " -- POV-Ray's own include files come with POV-Ray (on Ubuntu: "
                                "sudo apt install povray-includes), or name their folder with -L"
                              : "; what it declares is missing"));
            return;
        }
        if (m_in.size() > 200) fail(at, "#include nested too deep (an include that includes itself?)");
        int fi;
        const std::string key = fs::weakly_canonical(p).string();
        auto it = m_fileIndex.find(key);
        if (it != m_fileIndex.end()) {
            fi = it->second;
        } else {
            std::ifstream f(p, std::ios::binary);
            if (!f) fail(at, "cannot read \"" + p.string() + "\"");
            std::stringstream ss;
            ss << f.rdbuf();
            fi = addFile(key, ss.str());
        }
        pushFile(fi, true);
    }

    // --- The token stream ----------------------------------------------------
    // The next token as the parser sees it: directives acted on, macros
    // expanded, includes read.
    //
    // Except where the parser only looks whether an expression goes on
    // (getOp): a directive there ends the expression and waits. Otherwise
    // `#declare a = ""` followed by `#if (strcmp(a, ""))` would run the #if
    // while still looking for the end of the first line -- before a exists.
    Tok next() {
        const bool op = m_opPos;
        m_opPos = false;
        while (true) {
            Tok t = rawTok();
            if (t.t == Tok::End) return t;
            if (t.t == Tok::Hash) {
                if (op) return t;
                directive(t);
                continue;
            }
            if (t.t == Tok::Word) {
                if (const Slot s = lookup(t.s); s && s->t == Value::Macro) {
                    invoke(*s->as<PMacro>(), t);
                    continue;
                }
            }
            return t;
        }
    }

    void unget(const Tok& t) {
        if (t.t == Tok::End || m_in.empty()) return;
        m_in.back().back.push_back(t);
    }

    // The next token of the inputs (what was put back first), inputs that
    // ran out popped.
    Tok rawTok() {
        while (!m_in.empty()) {
            Input& in = m_in.back();
            if (!in.back.empty()) {
                Tok t = in.back.back();
                in.back.pop_back();
                return t;
            }
            if (in.pos < in.end) {
                if ((++m_steps & 0xffff) == 0 && m_opt.cancelled && m_opt.cancelled())
                    throw PovError(locOf(m_files[static_cast<std::size_t>(in.file)].toks[in.pos]), "cancelled");
                return m_files[static_cast<std::size_t>(in.file)].toks[in.pos++];
            }
            if (m_cond.size() > in.conds) {
                const Cond& c = m_cond.back();
                throw PovError(c.loc, "this #" + c.word + " has no #end in its " +
                                          std::string(in.macro ? "macro" : "file"));
            }
            m_scopes.resize(std::max<std::size_t>(1, in.scopes));
            m_in.pop_back();
        }
        Tok e;
        e.t = Tok::End;
        return e;
    }

    // A raw token that must be a name (after #declare, #ifdef, #macro ...).
    Tok rawName(const char* after) {
        Tok t = rawTok();
        if (t.t != Tok::Word) fail(t, std::string("expected a name after ") + after);
        return t;
    }

    Tok get() { return next(); }
    Tok getOp() { m_opPos = true; return next(); }
    Tok peek() { Tok t = next(); unget(t); return t; }
    bool acceptOp(const char* p) {
        Tok t = getOp();
        if (t.t == Tok::Punct && t.s == p) return true;
        unget(t);
        return false;
    }

    bool isP(const Tok& t, const char* p) const { return t.t == Tok::Punct && t.s == p; }
    bool isW(const Tok& t, const char* w) const { return t.t == Tok::Word && t.s == w; }

    void expect(const char* p) {
        Tok t = get();
        if (!isP(t, p)) fail(t, std::string("expected '") + p + "', found " + describe(t));
    }
    bool accept(const char* p) {
        Tok t = get();
        if (isP(t, p)) return true;
        unget(t);
        return false;
    }
    bool acceptW(const char* w) {
        Tok t = get();
        if (isW(t, w)) return true;
        unget(t);
        return false;
    }
    std::string describe(const Tok& t) const {
        switch (t.t) {
        case Tok::End: return "the end of the file";
        case Tok::Num: { std::ostringstream o; o << t.num; return o.str(); }
        case Tok::Str: return "\"" + t.s + "\"";
        case Tok::Word: return "'" + t.s + "'";
        case Tok::Punct: return "'" + t.s + "'";
        case Tok::Hash: return "#" + t.s;
        }
        return "?";
    }

    // --- Names -----------------------------------------------------------------
    Slot lookup(const std::string& name) const {
        for (auto it = m_scopes.rbegin(); it != m_scopes.rend(); ++it) {
            auto f = it->vars.find(name);
            if (f != it->vars.end()) return f->second;
        }
        return nullptr;
    }

    // --- Directives ------------------------------------------------------------
    static bool opens(const std::string& w) {
        return w == "if" || w == "ifdef" || w == "ifndef" || w == "while" || w == "for" || w == "switch" ||
               w == "macro";
    }

    // Skip tokens to the directive that ends this block: one of `stops` at
    // this depth. Returns it; the stream stands just after it.
    std::string skipTo(std::initializer_list<const char*> stops, const Tok& from) {
        int depth = 0;
        if (m_in.empty()) fail(from, "#" + from.s + " has no #end");
        Input& in = m_in.back();
        in.back.clear();
        const std::vector<Tok>& toks = m_files[static_cast<std::size_t>(in.file)].toks;
        while (in.pos < in.end) {
            const Tok& t = toks[in.pos++];
            if (t.t != Tok::Hash) continue;
            if (opens(t.s)) { ++depth; continue; }
            if (depth > 0) {
                if (t.s == "end") --depth;
                continue;
            }
            for (const char* s : stops)
                if (t.s == s) return t.s;
        }
        fail(from, "#" + from.s + " has no #end");
    }

    // A directive's condition: in parentheses, as POV-Ray has it, so nothing
    // past the ')' is looked at before the directive acts.
    Value condParam() {
        expect("(");
        Value v = full();
        expect(")");
        return v;
    }

    bool truth(const Value& v, const Tok& at) {
        if (v.t != Value::Num) fail(at, std::string("a condition must be a number, not a ") + typeWord(v));
        return std::fabs(v.v[0]) > 1e-10;
    }

    void directive(const Tok& d) {
        const std::string& w = d.s;
        if (w == "declare" || w == "local") { declare(d, w == "local"); return; }
        if (w == "undef") {
            const Tok n = rawName("#undef");
            for (auto it = m_scopes.rbegin(); it != m_scopes.rend(); ++it)
                if (it->vars.erase(n.s)) break;
            return;
        }
        if (w == "if") {
            if (truth(condParam(), d)) { pushCond(d, "if"); return; }
            elseChain(d);
            return;
        }
        if (w == "ifdef" || w == "ifndef") {
            expect("(");
            const bool def = defined();
            expect(")");
            if (def == (w == "ifdef")) { pushCond(d, "if"); return; }
            elseChain(d);
            return;
        }
        if (w == "else" || w == "elseif") {
            // The end of a branch that was taken.
            if (m_cond.empty()) fail(d, "#" + w + " without an #if");
            const Cond c = m_cond.back();
            if (c.word == "switch") return;   // fallen into
            if (c.word != "if") fail(d, "#" + w + " inside a #" + c.word);
            skipTo({"end"}, d);
            m_cond.pop_back();
            return;
        }
        if (w == "end") { end(d); return; }
        if (w == "while") {
            const std::size_t at = m_in.back().pos - 1;
            if (truth(condParam(), d)) {
                Cond c;
                c.word = "while";
                c.loc = locOf(d);
                c.pos = at;
                m_cond.push_back(c);
            } else {
                skipTo({"end"}, d);
            }
            return;
        }
        if (w == "for") {
            expect("(");
            const Tok var = rawName("#for (");
            accept(",");
            const double a = number(expression(), d);
            accept(",");
            const double b = number(expression(), d);
            double step = 1.0;
            if (accept(",")) step = number(expression(), d);
            expect(")");
            if (step == 0.0) fail(d, "#for with a step of 0 never ends");
            setVar(var.s, Value::num(a), true);
            if (step > 0 ? a > b + 1e-12 : a < b - 1e-12) { skipTo({"end"}, d); return; }
            Cond c;
            c.word = "for";
            c.loc = locOf(d);
            c.pos = m_in.back().pos;
            c.var = var.s;
            c.end = b;
            c.step = step;
            m_cond.push_back(c);
            return;
        }
        if (w == "switch") {
            Cond c;
            c.word = "switch";
            c.loc = locOf(d);
            c.value = condParam();
            m_cond.push_back(c);
            switchScan(d);
            return;
        }
        if (w == "case" || w == "range") {
            // Met while running a case: on into the next one, as in C.
            if (m_cond.empty() || m_cond.back().word != "switch") fail(d, "#" + w + " outside a #switch");
            if (w == "case") condParam();
            else { expect("("); full(); accept(","); full(); expect(")"); }
            return;
        }
        if (w == "break") {
            for (std::size_t i = m_cond.size(); i-- > m_in.back().conds;) {
                const std::string k = m_cond[i].word;
                if (k == "switch" || k == "while" || k == "for") {
                    // Leave the inner blocks too.
                    while (m_cond.size() > i + 1) { skipTo({"end"}, d); m_cond.pop_back(); }
                    skipTo({"end"}, d);
                    m_cond.pop_back();
                    return;
                }
            }
            if (m_in.back().macro) {
                // #break in a macro leaves it.
                m_cond.resize(m_in.back().conds);
                m_in.back().pos = m_in.back().end;
                return;
            }
            fail(d, "#break outside a #switch or a loop");
        }
        if (w == "macro") { macro(d); return; }
        if (w == "include") {
            const Value v = expression();
            if (v.t != Value::Str) fail(d, "#include wants a file name in quotes");
            include(v.s, d);
            return;
        }
        if (w == "version") {
            if (Tok u = rawTok(); isW(u, "unofficial")) {
                // MegaPOV, on the language of POV-Ray 3.1.
                rawName("unofficial");
                number(expression(), d);
                acceptOp(";");
                if (d.file == 0 && !m_mainVersionSet) { m_sc.version = m_mainVersion = m_version = 3.1; m_mainVersionSet = true; }
                return;
            } else {
                unget(u);
            }
            m_version = number(expression(), d);
            acceptOp(";");
            if (d.file == 0) { m_sc.version = m_mainVersion = m_version; m_mainVersionSet = true; }
            return;
        }
        if (w == "debug" || w == "warning" || w == "error" || w == "render" || w == "statistics") {
            const Value v = expression();
            if (v.t != Value::Str) fail(d, "#" + w + " wants a string");
            if (w == "error") fail(d, "#error: " + v.s);
            if (w == "warning") {
                std::string m = v.s;
                while (!m.empty() && (m.back() == '\n' || m.back() == '\r')) m.pop_back();
                warn(d, "#warning " + m, "the scene says: " + m);
            }
            return;
        }
        if (w == "default") { defaults(d); return; }
        if (w == "fopen") { openFile(d); return; }
        if (w == "fclose") {
            const Tok n = rawName("#fclose");
            if (const Slot s = lookup(n.s); s && s->t == Value::File) forget(n.s);
            return;
        }
        if (w == "read") { readFile(d); return; }
        if (w == "write") {
            warn(d, "write", "#write: what the scene writes to files is not written");
            skipParens();
            return;
        }
        fail(d, "unknown directive #" + w);
    }

    // --- Files the scene reads -------------------------------------------------
    void forget(const std::string& name) {
        for (auto it = m_scopes.rbegin(); it != m_scopes.rend(); ++it)
            if (it->vars.erase(name)) return;
    }

    void openFile(const Tok& d) {
        const Tok n = rawName("#fopen");
        const Value name = expression();
        if (name.t != Value::Str) fail(d, "#fopen wants a file name in quotes");
        const Tok mode = rawName("#fopen");
        auto f = std::make_shared<PFile>();
        f->path = name.s;
        f->write = mode.s != "read";
        if (!f->write) {
            const fs::path p = findFile(name.s, d);
            if (p.empty()) fail(d, "cannot find the file \"" + name.s + "\"");
            std::ifstream in(p, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            f->data = ss.str();
            f->path = p.string();
            m_read.push_back(p);
        }
        Value v;
        v.t = Value::File;
        v.p = f;
        m_scopes.front().vars[n.s] = std::make_shared<Value>(v);
    }

    // #read (File, A, B, ...): numbers, vectors and strings with commas between.
    // At the end of the file its name is gone: #while (defined(File)).
    void readFile(const Tok& d) {
        expect("(");
        const Tok n = rawName("#read (");
        const Slot s = lookup(n.s);
        if (!s || s->t != Value::File) fail(n, n.s + " is not an open file");
        const auto f = std::const_pointer_cast<PFile>(s->as<PFile>());
        if (f->write) fail(n, n.s + " was opened for writing");
        while (true) {
            Tok t = rawTok();
            if (isP(t, ",")) continue;
            if (isP(t, ")")) break;
            if (t.t != Tok::Word) fail(t, "#read wants names to read into, found " + describe(t));
            Value v;
            if (!readValue(*f, v, d)) continue;
            Slot to = lookup(t.s);
            if (to && to->t == Value::Array) {
                Slot e = to;
                while (e && e->t == Value::Array) {
                    if (!accept("[")) break;
                    const int i = static_cast<int>(number(expression(), t));
                    expect("]");
                    const auto a = std::const_pointer_cast<PArray>(e->as<PArray>());
                    if (i < 0 || i >= static_cast<int>(a->el.size())) fail(t, "index " + std::to_string(i) + " is outside " + t.s);
                    Slot& el = a->el[static_cast<std::size_t>(i)];
                    if (!el) el = std::make_shared<Value>();
                    e = el;
                }
                *e = v;
            } else if (to) {
                *to = v;
            } else {
                m_scopes.back().vars[t.s] = std::make_shared<Value>(v);
            }
        }
        if (!f->more()) forget(n.s);
    }

    bool readValue(PFile& f, Value& v, const Tok& d) {
        if (!f.more()) return false;
        const auto number1 = [&](double& x) {
            f.more();
            char* end = nullptr;
            const char* at = f.data.c_str() + f.pos;
            x = std::strtod(at, &end);
            if (end == at) return false;
            f.pos += static_cast<std::size_t>(end - at);
            return true;
        };
        if (f.data[f.pos] == '"') {
            const std::size_t e = f.data.find('"', f.pos + 1);
            if (e == std::string::npos) fail(d, "a string in " + f.path + " is never closed");
            v = Value::str(f.data.substr(f.pos + 1, e - f.pos - 1));
            f.pos = e + 1;
            return true;
        }
        if (f.data[f.pos] == '<') {
            ++f.pos;
            v.t = Value::Num;
            v.n = 0;
            while (f.more() && f.data[f.pos] != '>')
                if (v.n >= 5 || !number1(v.v[v.n++])) fail(d, "a vector in " + f.path + " cannot be read");
            ++f.pos;
            return true;
        }
        double x = 0.0;
        if (!number1(x)) fail(d, "cannot read \"" + f.data.substr(f.pos, 20) + "\" in " + f.path);
        v = Value::num(x);
        return true;
    }

    void pushCond(const Tok& d, const char* word) {
        Cond c;
        c.word = word;
        c.loc = locOf(d);
        m_cond.push_back(c);
    }

    // An #if that was false: on to its #else, #elseif or #end.
    void elseChain(const Tok& d) {
        while (true) {
            const std::string s = skipTo({"else", "elseif", "end"}, d);
            if (s == "end") return;
            if (s == "else") { pushCond(d, "if"); return; }
            if (truth(condParam(), d)) { pushCond(d, "if"); return; }
        }
    }

    void switchScan(const Tok& d) {
        Cond& sw = m_cond.back();
        const Value v = sw.value;
        while (true) {
            const std::string s = skipTo({"case", "range", "else", "end"}, d);
            if (s == "end") { m_cond.pop_back(); return; }
            if (s == "else") return;
            if (s == "case") {
                const Value c = condParam();
                if (c.t == Value::Num && v.t == Value::Num && std::fabs(c.v[0] - v.v[0]) < 1e-10) return;
                continue;
            }
            expect("(");
            const double lo = number(expression(), d);
            accept(",");
            const double hi = number(expression(), d);
            expect(")");
            if (v.t == Value::Num && v.v[0] >= lo && v.v[0] <= hi) return;
        }
    }

    void end(const Tok& d) {
        if (m_cond.empty() || m_cond.size() <= m_in.back().conds) fail(d, "#end without anything to end");
        Cond& c = m_cond.back();
        if (c.word == "while") {
            m_in.back().pos = c.pos;   // back to the #while, which looks again
            m_in.back().back.clear();
            m_cond.pop_back();
            return;
        }
        if (c.word == "for") {
            Slot s = lookup(c.var);
            if (!s || s->t != Value::Num) fail(d, "the #for variable " + c.var + " is gone");
            s->v[0] += c.step;
            const double x = s->v[0];
            if (c.step > 0 ? x <= c.end + 1e-12 : x >= c.end - 1e-12) {
                m_in.back().pos = c.pos;
                m_in.back().back.clear();
                return;
            }
            m_cond.pop_back();
            return;
        }
        m_cond.pop_back();
    }

    bool defined() {
        const Tok n = rawName("#ifdef (");
        Slot s = lookup(n.s);
        while (accept("[")) {
            const int i = static_cast<int>(number(expression(), n));
            expect("]");
            if (!s || s->t != Value::Array) return false;
            const auto a = std::const_pointer_cast<PArray>(s->as<PArray>());
            if (i < 0 || i >= static_cast<int>(a->el.size())) return false;
            s = a->el[static_cast<std::size_t>(i)];
        }
        return s && s->t != Value::None;
    }

    void skipParens() {
        expect("(");
        int depth = 1;
        while (depth > 0) {
            Tok t = get();
            if (t.t == Tok::End) fail(t, "a ( is never closed");
            if (isP(t, "(")) ++depth;
            if (isP(t, ")")) --depth;
        }
    }

    void setVar(const std::string& name, const Value& v, bool local) {
        if (local) {
            // The innermost scope that has it, else the innermost one.
            for (auto it = m_scopes.rbegin(); it != m_scopes.rend(); ++it) {
                auto f = it->vars.find(name);
                if (f != it->vars.end()) { *f->second = v; return; }
            }
            m_scopes.back().vars[name] = std::make_shared<Value>(v);
            return;
        }
        auto& g = m_scopes.front().vars;
        auto f = g.find(name);
        if (f != g.end()) *f->second = v;
        else g[name] = std::make_shared<Value>(v);
    }

    void declare(const Tok& d, bool local) {
        Tok n = rawName(local ? "#local" : "#declare");
        if (n.s == "deprecated") {
            // #declare deprecated once "use that instead" Name = ...
            Tok t = rawTok();
            if (isW(t, "once")) t = rawTok();
            if (t.t == Tok::Str) t = rawTok();
            if (t.t != Tok::Word) fail(t, "expected a name after deprecated");
            n = t;
        }
        std::vector<int> idx;
        while (accept("[")) {
            idx.push_back(static_cast<int>(number(expression(), n)));
            expect("]");
        }
        expect("=");
        Value v = rvalue(n.s);
        // Not further than a semicolon: a macro called right after it may
        // count on what is declared here.
        if (Tok t = rawTok(); !isP(t, ";")) unget(t);
        if (idx.empty()) {
            if (local) {
                // #local: always in the innermost scope.
                auto& vars = m_scopes.back().vars;
                auto f = vars.find(n.s);
                if (f != vars.end()) *f->second = v;
                else vars[n.s] = std::make_shared<Value>(v);
            } else if (Slot s = lookup(n.s)) {
                // #declare: what there is of that name -- a local, a macro's
                // parameter and through it what the caller passed -- is changed.
                *s = v;
            } else {
                m_scopes.front().vars[n.s] = std::make_shared<Value>(v);
            }
            return;
        }
        Slot s = lookup(n.s);
        if (!s || s->t != Value::Array) fail(n, n.s + " is not an array");
        for (std::size_t k = 0; k < idx.size(); ++k) {
            const auto a = std::const_pointer_cast<PArray>(s->as<PArray>());
            const int i = idx[k];
            if (i < 0 || i >= static_cast<int>(a->el.size()))
                fail(n, "index " + std::to_string(i) + " is outside the array " + n.s);
            Slot& e = a->el[static_cast<std::size_t>(i)];
            if (k + 1 == idx.size()) {
                if (!e) e = std::make_shared<Value>();
                *e = v;
            } else {
                if (!e || e->t != Value::Array) fail(n, n.s + " has fewer dimensions");
                s = e;
            }
        }
        (void)d;
    }

    void macro(const Tok& d) {
        const Tok n = rawName("#macro");
        // functions.inc's: a new function every time it is called. Asked
        // directly (mathFunction()) it is worked out once.
        const bool ours = n.s == "eval_pigment";
        auto m = std::make_shared<PMacro>();
        m->name = n.s;
        m->loc = locOf(n);
        Tok t = rawTok();
        if (!isP(t, "(")) fail(t, "#macro " + n.s + " wants its parameters in ( )");
        t = rawTok();
        while (!isP(t, ")")) {
            bool opt = false;
            if (isW(t, "optional")) { opt = true; t = rawTok(); }
            if (t.t != Tok::Word) fail(t, "a macro parameter must be a name");
            m->params.push_back(t.s);
            m->optional.push_back(opt);
            t = rawTok();
            if (isP(t, ",")) t = rawTok();
        }
        Input& in = m_in.back();
        m->file = in.file;
        m->bodyStart = in.pos;
        skipTo({"end"}, d);
        m->bodyEnd = m_in.back().pos - 1;
        if (ours) return;
        Value v;
        v.t = Value::Macro;
        v.p = m;
        m_scopes.front().vars[n.s] = std::make_shared<Value>(v);
    }

    // POV-Ray stops here. Scenes that were put together from pieces that no
    // longer fit are worth reading without the piece -- or with it, when the
    // names it is not given are declared outside. True: leave it out.
    bool tooFew(const PMacro& m, const Tok& at, std::size_t given) {
        bool out = false;
        for (std::size_t i = given; i < m.params.size(); ++i) out = out || (!m.optional[i] && !lookup(m.params[i]));
        warn(at, "too few " + m.name, "the macro " + m.name + " wants " + std::to_string(m.params.size()) +
                                          " values and is given " + std::to_string(given) +
                                          (out ? ": the call is left out" : ": the rest is taken from names declared outside it"));
        return out;
    }

    void invoke(const PMacro& m, const Tok& at) {
        if (m_in.size() > 400) fail(at, "macros nested too deep (" + m.name + " calls itself without end?)");
        Tok t = get();
        if (!isP(t, "(")) fail(t, "the macro " + m.name + " is called with ( )");
        Scope sc;
        for (std::size_t i = 0; i < m.params.size(); ++i) {
            Tok a = get();
            if (isP(a, ")")) {
                if (!m.optional[i] && tooFew(m, a, i)) return;
                unget(a);
                break;
            }
            // A plain name is passed as itself: the macro can change it.
            bool done = false;
            if (a.t == Tok::Word) {
                if (Slot s = lookup(a.s); s && s->t != Value::Macro) {
                    Tok b = get();
                    if (isP(b, ",") || isP(b, ")")) {
                        sc.vars[m.params[i]] = s;
                        unget(b);
                        done = true;
                    } else {
                        unget(b);
                    }
                }
            }
            if (!done) {
                unget(a);
                sc.vars[m.params[i]] = std::make_shared<Value>(rvalue(""));
            }
            if (i + 1 < m.params.size()) {
                Tok c = get();
                if (isP(c, ")")) {
                    if (!m.optional[i + 1] && tooFew(m, c, i + 1)) return;
                    unget(c);
                    break;
                }
                if (!isP(c, ",")) fail(c, "expected ',' between the values of " + m.name + "( )");
            }
        }
        expect(")");
        Input in;
        in.file = m.file;
        in.pos = m.bodyStart;
        in.end = m.bodyEnd;
        in.macro = true;
        in.scopes = m_scopes.size();
        in.conds = m_cond.size();
        m_scopes.push_back(std::move(sc));
        // The tokens already put back belong after the macro.
        m_in.push_back(in);
    }

    void defaults(const Tok& d) {
        expect("{");
        while (true) {
            Tok t = get();
            if (isP(t, "}")) break;
            auto tex = std::make_shared<Pig>(*m_defTex);
            tex->name.clear();
            tex->origin.reset();
            if (isW(t, "texture")) {
                expect("{");
                m_defTex = textureBody("}");
                expect("}");
                continue;
            }
            if (isW(t, "pigment")) tex->pigment = pigment();
            else if (isW(t, "normal")) tex->normal = normal();
            else if (isW(t, "finish")) tex->finish = finish();
            else if (isW(t, "interior") || isW(t, "media")) { skipBlock(); continue; }
            else fail(t, "#default takes texture, pigment, normal or finish");
            m_defTex = tex;
        }
        (void)d;
    }

    // What a name stands for, an array's element when [ ] follow it (the
    // tokens are taken). Null when the name is not declared.
    Slot resolve(const Tok& t) {
        if (t.t != Tok::Word) return nullptr;
        Slot s = lookup(t.s);
        while (s && s->t == Value::Array) {
            Tok b = getOp();
            if (!isP(b, "[")) { unget(b); break; }
            const int i = static_cast<int>(number(expression(), b));
            expect("]");
            const auto a = s->as<PArray>();
            if (i < 0 || i >= static_cast<int>(a->el.size()))
                fail(b, "index " + std::to_string(i) + " is outside " + t.s + " (" +
                            std::to_string(a->el.size()) + " elements)");
            s = a->el[static_cast<std::size_t>(i)];
        }
        return s;
    }

    // The same without taking anything: what a name's value, or an array of
    // that name's elements, are.
    Slot sample(const Tok& t) const {
        if (t.t != Tok::Word) return nullptr;
        Slot s = lookup(t.s);
        while (s && s->t == Value::Array) {
            Slot first;
            for (const Slot& e : s->as<PArray>()->el) if (e && e->t != Value::None) { first = e; break; }
            s = first;
        }
        return s;
    }
    bool names(const Tok& t, Value::T type) const {
        const Slot s = sample(t);
        return s && s->t == type;
    }
    bool namesPig(const Tok& t, Pig::Kind kind) const {
        const Slot s = sample(t);
        return s && s->t == Value::Pig && s->as<Pig>()->kind == kind;
    }

    // on / off / a number after a keyword that may stand alone.
    bool switchOpt() {
        Tok n = peek();
        if (n.t == Tok::Num || isW(n, "on") || isW(n, "off") || isW(n, "true") || isW(n, "false") ||
            isW(n, "yes") || isW(n, "no") || names(n, Value::Num))
            return floatExpr(n) != 0.0;
        return true;
    }

    // --- Values that #declare takes ---------------------------------------------
    Value rvalue(const std::string& declaring, bool inParens = false) {
        Tok t = get();
        if (t.t == Tok::Word) {
            const std::string& w = t.s;
            Value v;
            if (objectWords().count(w)) {
                PObjP o = object(t);
                v.t = Value::Obj;
                if (o && !declaring.empty() && o->name.empty()) {
                    o->name = declaring;
                    m_sc.decls.push_back({declaring, o, Decl::Object, t.file});
                }
                v.p = o;
                return v;
            }
            if (w == "texture" || w == "pigment" || w == "normal") {
                PigP p = w == "texture" ? layered(texture()) : w == "pigment" ? pigment() : normal();
                return named(p, declaring, t.file);
            }
            if (w == "finish") { v.t = Value::Finish; v.p = finish(); return v; }
            if (w == "interior") { v.t = Value::Interior; v.p = interior(); return v; }
            if (w == "material") {
                v.t = Value::Material;
                auto m = std::make_shared<PMaterial>(material());
                if (m->tex && !declaring.empty() && m->tex->name.empty()) {
                    auto c = std::make_shared<Pig>(*m->tex);
                    c->name = declaring;
                    c->origin.reset();
                    m->tex = c;
                    m_sc.decls.push_back({declaring, m->tex, Decl::Texture, t.file});
                }
                v.p = m;
                return v;
            }
            if (w == "color_map" || w == "colour_map" || w == "pigment_map" || w == "normal_map" ||
                w == "texture_map") {
                v.t = Value::Map;
                auto holder = std::make_shared<Pig>();
                holder->kind = w == "texture_map" ? Pig::Texture : w == "normal_map" ? Pig::Normal : Pig::Pigment;
                holder->map = mapBody(w, holder->kind, (w == "color_map" || w == "colour_map"));
                v.s = w;
                v.p = holder;
                return v;
            }
            if (w == "function") {
                auto f = function();
                if (!declaring.empty()) {
                    auto c = std::make_shared<PFunc>(*f);
                    c->name = declaring;
                    if (c->kind == PFunc::Internal) c->internal = declaring;
                    f = c;
                    m_sc.decls.push_back({declaring, f, Decl::Function, t.file});
                }
                v.t = Value::Func;
                v.p = f;
                return v;
            }
            if (w == "array") return array(t);
            if (w == "camera") { v.t = Value::Camera; v.p = camera(); return v; }
            if (w == "transform") { v.t = Value::Xform; v.p = std::make_shared<Xf>(transformBlock()); return v; }
            if (w == "spline") { v.t = Value::Spline; v.p = spline(); return v; }
            if (w == "sky_sphere") {
                v.t = Value::Sky;
                v.p = std::make_shared<SkyValue>(skySphere());
                return v;
            }
            if (w == "fog" || w == "rainbow" || w == "media" || w == "density" ||
                w == "interior_texture" || w == "slope_map" || w == "density_map") {
                warn(t, "declared " + w, "a declared " + w + " is not carried over");
                skipBlock();
                v.t = Value::Other;
                return v;
            }
            if (Slot s0 = lookup(w); s0 && s0->t == Value::Array) {
                // A whole array (declared again, handed to a macro) or one
                // of its elements, which may be an object or a texture.
                Tok n2 = getOp();
                unget(n2);
                if (!isP(n2, "[")) return *s0;
                if (!names(t, Value::Num) && !names(t, Value::Str) && !names(t, Value::Func)) {
                    Slot e = resolve(t);
                    if (e) return *e;
                }
            }
            if (Slot s = lookup(w); s && s->t != Value::Num && s->t != Value::Str && s->t != Value::Array &&
                                    s->t != Value::Func && s->t != Value::Spline && s->t != Value::None) {
                Value c = *s;
                if (c.t == Value::Pig && !declaring.empty()) {
                    // A second name for the same texture: a moved copy, so
                    // the script refers to the first.
                    auto p = std::make_shared<Pig>(*c.as<Pig>());
                    p->origin = c.as<Pig>();
                    p->name.clear();
                    c.p = p;
                }
                return c;
            }
            if (Slot s = lookup(w); s && (s->t == Value::Array || s->t == Value::Func || s->t == Value::Spline)) {
                // An array or a function as a whole, or an element / a call.
                Tok n2 = getOp();
                unget(n2);
                if (!(isP(n2, "[") || isP(n2, "(") || isP(n2, "."))) return *s;
            }
        }
        unget(t);
        return inParens ? full() : expression();
    }

    // texture { } texture { } ...: layers, the last on top.
    PigP layered(PigP first) {
        std::vector<PigP> layers{first};
        while (true) {
            Tok t = getOp();
            if (!isW(t, "texture")) { unget(t); break; }
            layers.push_back(texture());
        }
        if (layers.size() == 1) return first;
        auto p = std::make_shared<Pig>();
        p->kind = Pig::Texture;
        p->layers = std::move(layers);
        p->loc = first->loc;
        return p;
    }

    Value named(PigP p, const std::string& declaring, int file) {
        Value v;
        v.t = Value::Pig;
        if (!declaring.empty() && p->name.empty() && !p->origin) {
            auto c = std::make_shared<Pig>(*p);
            c->name = declaring;
            p = c;
            m_sc.decls.push_back({declaring, p,
                                  p->kind == Pig::Texture ? Decl::Texture
                                  : p->kind == Pig::Normal ? Decl::Normal : Decl::Pigment, file});
        }
        v.p = p;
        return v;
    }

    Value array(const Tok& at) {
        auto a = std::make_shared<PArray>();
        acceptW("mixed");
        while (true) {
            // Not a step too far: what follows may already fill the array.
            if (Tok b = rawTok(); !isP(b, "[")) { unget(b); break; }
            const int n = static_cast<int>(number(expression(), at));
            if (n < 0 || n > 10000000) fail(at, "an array of " + std::to_string(n) + " elements");
            expect("]");
            a->dims.push_back(n);
        }
        if (a->dims.empty()) fail(at, "array wants its size: array[10]");
        std::function<void(PArray&, std::size_t)> build = [&](PArray& arr, std::size_t dim) {
            arr.el.resize(static_cast<std::size_t>(arr.dims[dim]));
            if (dim + 1 < arr.dims.size())
                for (Slot& e : arr.el) {
                    auto sub = std::make_shared<PArray>();
                    sub->dims.assign(arr.dims.begin() + static_cast<std::ptrdiff_t>(dim) + 1, arr.dims.end());
                    build(*sub, 0);
                    e = std::make_shared<Value>();
                    e->t = Value::Array;
                    e->p = sub;
                }
        };
        build(*a, 0);
        Tok t = rawTok();
        if (isP(t, "{")) {
            std::function<void(PArray&)> init = [&](PArray& arr) {
                for (std::size_t i = 0; i < arr.el.size(); ++i) {
                    if (i > 0) accept(",");
                    if (arr.dims.size() > 1) {
                        expect("{");
                        init(const_cast<PArray&>(*arr.el[i]->as<PArray>()));
                        expect("}");
                    } else {
                        arr.el[i] = std::make_shared<Value>(rvalue(""));
                    }
                }
                accept(",");
            };
            init(*a);
            expect("}");
        } else {
            unget(t);
        }
        Value v;
        v.t = Value::Array;
        v.p = a;
        return v;
    }

    // --- Expressions ---------------------------------------------------------------
    double number(const Value& v, const Tok& at) {
        if (v.t != Value::Num) fail(at, std::string("expected a number, found a ") + typeWord(v));
        return v.v[0];
    }

    // POV-Ray compares, and chooses with ?:, only inside parentheses (and in a
    // directive's condition): outside them a < begins the next vector, as in
    // v_steps 4 <-1, 0, 1>.
    Value expression() { return sum(); }
    Value full() { return ternary(); }

    Value ternary() {
        Value c = logOr();
        Tok t = getOp();
        if (isP(t, "?")) {
            Value a = full();
            expect(":");
            Value b = full();
            return truth(c, t) ? a : b;
        }
        unget(t);
        return c;
    }

    Value logOr() {
        Value a = logAnd();
        while (true) {
            Tok t = getOp();
            if (!isP(t, "|")) { unget(t); return a; }
            Value b = logAnd();
            a = Value::num(truth(a, t) || truth(b, t) ? 1.0 : 0.0);
        }
    }

    Value logAnd() {
        Value a = relation();
        while (true) {
            Tok t = getOp();
            if (!isP(t, "&")) { unget(t); return a; }
            Value b = relation();
            a = Value::num(truth(a, t) && truth(b, t) ? 1.0 : 0.0);
        }
    }

    Value relation() {
        Value a = sum();
        while (true) {
            Tok t = getOp();
            const bool rel = t.t == Tok::Punct &&
                             (t.s == "<" || t.s == "<=" || t.s == "=" || t.s == "!=" || t.s == ">=" ||
                              t.s == ">");
            if (!rel) { unget(t); return a; }
            Value b = sum();
            bool r;
            if (a.t == Value::Str && b.t == Value::Str) {
                const int c = a.s.compare(b.s);
                r = t.s == "<" ? c < 0 : t.s == "<=" ? c <= 0 : t.s == "=" ? c == 0 : t.s == "!=" ? c != 0
                  : t.s == ">=" ? c >= 0 : c > 0;
            } else {
                const double x = number(a, t), y = number(b, t);
                r = t.s == "<" ? x < y : t.s == "<=" ? x <= y : t.s == "=" ? std::fabs(x - y) < 1e-10
                  : t.s == "!=" ? std::fabs(x - y) >= 1e-10 : t.s == ">=" ? x >= y : x > y;
            }
            a = Value::num(r ? 1.0 : 0.0);
        }
    }

    static Value arith(const Value& a, const Value& b, char op) {
        Value r;
        r.t = Value::Num;
        r.n = std::max(a.n, b.n);
        r.color = a.color || b.color;
        for (int i = 0; i < r.n; ++i) {
            const double x = a.n == 1 ? a.v[0] : (i < a.n ? a.v[i] : 0.0);
            const double y = b.n == 1 ? b.v[0] : (i < b.n ? b.v[i] : 0.0);
            switch (op) {
            case '+': r.v[i] = x + y; break;
            case '-': r.v[i] = x - y; break;
            case '*': r.v[i] = x * y; break;
            case '/': r.v[i] = y != 0.0 ? x / y : (x == 0.0 ? 0.0 : std::copysign(1e30, x)); break;
            }
        }
        return r;
    }

    Value sum() {
        Value a = product();
        while (true) {
            Tok t = getOp();
            if (!(isP(t, "+") || isP(t, "-"))) { unget(t); return a; }
            Value b = product();
            if (a.t != Value::Num || b.t != Value::Num)
                fail(t, std::string("cannot ") + (t.s == "+" ? "add" : "subtract") + " a " + typeWord(a) +
                            " and a " + typeWord(b));
            a = arith(a, b, t.s[0]);
        }
    }

    Value product() {
        Value a = unary();
        while (true) {
            Tok t = getOp();
            if (!(isP(t, "*") || isP(t, "/"))) { unget(t); return a; }
            Value b = unary();
            if (a.t != Value::Num || b.t != Value::Num)
                fail(t, std::string("cannot ") + (t.s == "*" ? "multiply" : "divide") + " a " + typeWord(a) +
                            " and a " + typeWord(b));
            a = arith(a, b, t.s[0]);
        }
    }

    Value unary() {
        Tok t = get();
        if (isP(t, "-")) {
            Value v = unary();
            if (v.t != Value::Num) fail(t, std::string("cannot negate a ") + typeWord(v));
            for (int i = 0; i < 5; ++i) v.v[i] = -v.v[i];
            return v;
        }
        if (isP(t, "+")) return unary();
        if (isP(t, "!")) return Value::num(truth(unary(), t) ? 0.0 : 1.0);
        unget(t);
        return postfix();
    }

    static int component(const std::string& m) {
        if (m == "x" || m == "u" || m == "red") return 0;
        if (m == "y" || m == "v" || m == "green") return 1;
        if (m == "z" || m == "blue") return 2;
        if (m == "t" || m == "filter") return 3;
        if (m == "transmit") return 4;
        return -1;
    }

    Value postfix() {
        Value v = primary();
        while (true) {
            Tok t = getOp();
            if (!isP(t, ".")) { unget(t); return v; }
            Tok m = get();
            if (m.t != Tok::Word) fail(m, "expected a component after '.'");
            if (v.t != Value::Num) fail(m, std::string("a ") + typeWord(v) + " has no ." + m.s);
            if (m.s == "gray" || m.s == "grey") { v = Value::num(0.297 * v.v[0] + 0.589 * v.v[1] + 0.114 * v.v[2]); continue; }
            if (m.s == "hf") { v = Value::num(v.v[0] + v.v[1] / 255.0); continue; }
            const int c = component(m.s);
            if (c < 0) fail(m, "unknown component ." + m.s);
            if (v.n == 1) { v = Value::num(v.v[0]); continue; }
            if (c >= v.n) fail(m, "a vector of " + std::to_string(v.n) + " has no ." + m.s);
            v = Value::num(v.v[c]);
        }
    }

    Value colourWord(const Tok& t) {
        // rgb <...>, rgbf ..., red 1 green 0.5, color Ident filter 0.3 ...
        unget(t);
        const Colour c = colour();
        Value v;
        v.t = Value::Num;
        v.n = 5;
        v.color = true;
        for (int i = 0; i < 5; ++i) v.v[i] = c.c[i];
        return v;
    }

    std::vector<Value> args(const Tok& at, std::size_t min, std::size_t max) {
        expect("(");
        std::vector<Value> a;
        Tok t = get();
        if (!isP(t, ")")) {
            unget(t);
            while (true) {
                a.push_back(rvalue("", true));
                Tok s = get();
                if (isP(s, ")")) break;
                if (!isP(s, ",")) fail(s, "expected ',' or ')' in the arguments of " + at.s);
            }
        }
        if (a.size() < min || a.size() > max)
            fail(at, at.s + "() takes " + (min == max ? std::to_string(min)
                                                       : std::to_string(min) + " to " + std::to_string(max)) +
                         " values, not " + std::to_string(a.size()));
        return a;
    }

    double num(const Value& v, const Tok& at) { return number(v, at); }

    Value primary() {
        Tok t = get();
        if (t.t == Tok::Num) return Value::num(t.num);
        if (t.t == Tok::Str) return Value::str(t.s);
        if (isP(t, "(")) {
            Value v = full();
            expect(")");
            return v;
        }
        if (isP(t, "<")) {
            Value r;
            r.t = Value::Num;
            r.n = 0;
            while (true) {
                Value c = expression();
                if (c.t != Value::Num || c.n != 1) {
                    // <a, b> + a vector component is a float only.
                    if (c.t != Value::Num) fail(t, std::string("a vector is made of numbers, not a ") + typeWord(c));
                }
                if (r.n >= 5) fail(t, "a vector has at most 5 components");
                r.v[r.n++] = c.v[0];
                Tok s = get();
                if (isP(s, ">")) break;
                // The commas may be left out, as in old scenes: <1 0 0>.
                if (!isP(s, ",")) {
                    if (s.t != Tok::Num && s.t != Tok::Word && !isP(s, "(") && !isP(s, "-"))
                        fail(s, "expected ',' or '>' in a vector, found " + describe(s));
                    unget(s);
                }
            }
            if (r.n < 2) fail(t, "a vector needs at least two components");
            return r;
        }
        if (t.t != Tok::Word) fail(t, "expected a value, found " + describe(t));
        const std::string& w = t.s;
        if (w == "x") return Value::vec({1, 0, 0});
        if (w == "y") return Value::vec({0, 1, 0});
        if (w == "z") return Value::vec({0, 0, 1});
        if (w == "t") { Value v; v.t = Value::Num; v.n = 4; v.v[3] = 1; return v; }
        if (w == "u") { Value v; v.t = Value::Num; v.n = 2; v.v[0] = 1; return v; }
        if (w == "v") { Value v; v.t = Value::Num; v.n = 2; v.v[1] = 1; return v; }
        if (w == "pi") return Value::num(kPi);
        if (w == "tau") return Value::num(2.0 * kPi);
        if (w == "true" || w == "yes" || w == "on") return Value::num(1.0);
        if (w == "false" || w == "no" || w == "off") return Value::num(0.0);
        if (w == "clock") return Value::num(m_opt.clock);
        if (w == "clock_delta") return Value::num(0.0);
        if (w == "clock_on") return Value::num(0.0);
        if (w == "initial_clock") return Value::num(0.0);
        if (w == "final_clock") return Value::num(1.0);
        if (w == "frame_number" || w == "initial_frame" || w == "final_frame") return Value::num(w == "final_frame" ? 1 : 0);
        if (w == "image_width") return Value::num(m_sc.width);
        if (w == "image_height") return Value::num(m_sc.height);
        if (w == "version") return Value::num(m_version);
        if (w == "now") return Value::num(static_cast<double>(std::time(nullptr)) / 86400.0 - 10957.0);
        if (w == "input_file_name") return Value::str(m_files.empty() ? "" : fs::path(m_files[0].path).filename().string());
        if (w == "max_intersections" || w == "max_trace_level") return Value::num(64);
        if (isColourWord(w)) return colourWord(t);
        if (Value v; mathFunction(t, v)) return v;
        if (w == "function") {
            // An anonymous function called on the spot is rare; a function
            // value where a number is wanted is a mistake.
            fail(t, "a function where a number is wanted");
        }
        Slot s = lookup(w);
        if (!s) unknown(t, "unknown identifier '" + w + "'");
        Value v = *s;
        if (v.t == Value::Array) {
            while (true) {
                Tok b = getOp();
                if (!isP(b, "[")) { unget(b); break; }
                const int i = static_cast<int>(number(expression(), b));
                expect("]");
                if (v.t != Value::Array) fail(b, w + " has fewer dimensions");
                const auto a = v.as<PArray>();
                if (i < 0 || i >= static_cast<int>(a->el.size()))
                    fail(b, "index " + std::to_string(i) + " is outside " + w + " (" +
                                std::to_string(a->el.size()) + " elements)");
                const Slot& e = a->el[static_cast<std::size_t>(i)];
                if (!e || e->t == Value::None) fail(b, w + "[" + std::to_string(i) + "] was never given a value");
                v = *e;
            }
            return v;
        }
        if (v.t == Value::Func) {
            Tok b = getOp();
            unget(b);
            if (!isP(b, "(")) return v;
            const auto f = v.as<PFunc>();
            std::vector<Value> a = args(t, 0, 64);
            return callFunction(f, a, t);
        }
        if (v.t == Value::Spline) {
            std::vector<Value> a = args(t, 1, 2);
            return evalSpline(*v.as<PSpline>(), number(a[0], t));
        }
        if (v.t == Value::None) fail(t, w + " has no value");
        return v;
    }

    // Built-in functions of the parser's arithmetic. False when `t` is not one.
    bool mathFunction(const Tok& t, Value& out) {
        const std::string& w = t.s;
        using F1 = double (*)(double);
        static const std::unordered_map<std::string, F1> one = {
            {"abs", [](double x) { return std::fabs(x); }},
            {"acos", [](double x) { return std::acos(std::clamp(x, -1.0, 1.0)); }},
            {"acosh", [](double x) { return std::acosh(x); }},
            {"asin", [](double x) { return std::asin(std::clamp(x, -1.0, 1.0)); }},
            {"asinh", [](double x) { return std::asinh(x); }},
            {"atan", [](double x) { return std::atan(x); }},
            {"atanh", [](double x) { return std::atanh(x); }},
            {"ceil", [](double x) { return std::ceil(x); }},
            {"cos", [](double x) { return std::cos(x); }},
            {"cosh", [](double x) { return std::cosh(x); }},
            {"degrees", [](double x) { return x * 180.0 / kPi; }},
            {"exp", [](double x) { return std::exp(x); }},
            {"floor", [](double x) { return std::floor(x); }},
            {"int", [](double x) { return std::trunc(x); }},
            {"ln", [](double x) { return std::log(x); }},
            {"log", [](double x) { return std::log10(x); }},
            {"radians", [](double x) { return x * kPi / 180.0; }},
            {"sin", [](double x) { return std::sin(x); }},
            {"sinh", [](double x) { return std::sinh(x); }},
            {"sqrt", [](double x) { return std::sqrt(std::max(0.0, x)); }},
            {"tan", [](double x) { return std::tan(x); }},
            {"tanh", [](double x) { return std::tanh(x); }},
        };
        if (auto it = one.find(w); it != one.end()) {
            std::vector<Value> a = args(t, 1, 1);
            out = Value::num(it->second(num(a[0], t)));
            return true;
        }
        if (w == "atan2" || w == "pow" || w == "mod" || w == "div" || w == "bitwise_and" || w == "bitwise_or" ||
            w == "bitwise_xor") {
            std::vector<Value> a = args(t, 2, 2);
            const double x = num(a[0], t), y = num(a[1], t);
            if (w == "atan2") out = Value::num(std::atan2(x, y));
            else if (w == "pow") out = Value::num(std::pow(x, y));
            else if (w == "mod") out = Value::num(y != 0.0 ? std::fmod(x, y) : 0.0);
            else if (w == "div") out = Value::num(y != 0.0 ? std::trunc(x / y) : 0.0);
            else {
                const long long ix = static_cast<long long>(x), iy = static_cast<long long>(y);
                out = Value::num(static_cast<double>(w == "bitwise_and" ? (ix & iy)
                                                     : w == "bitwise_or" ? (ix | iy) : (ix ^ iy)));
            }
            return true;
        }
        if (w == "min" || w == "max") {
            std::vector<Value> a = args(t, 1, 256);
            double r = num(a[0], t);
            for (std::size_t i = 1; i < a.size(); ++i)
                r = w == "min" ? std::min(r, num(a[i], t)) : std::max(r, num(a[i], t));
            out = Value::num(r);
            return true;
        }
        if (w == "select") {
            std::vector<Value> a = args(t, 3, 4);
            const double c = num(a[0], t);
            if (a.size() == 3) out = c < 0 ? a[1] : a[2];
            else out = c < 0 ? a[1] : c == 0 ? a[2] : a[3];
            return true;
        }
        if (w == "seed") {
            std::vector<Value> a = args(t, 1, 1);
            m_rand.push_back(static_cast<std::uint32_t>(static_cast<long long>(num(a[0], t))));
            out = Value::num(static_cast<double>(m_rand.size() - 1));
            return true;
        }
        if (w == "rand") {
            std::vector<Value> a = args(t, 1, 1);
            const int i = static_cast<int>(num(a[0], t));
            if (i < 0 || i >= static_cast<int>(m_rand.size())) fail(t, "rand() of something seed() did not make");
            out = Value::num(povRand(m_rand[static_cast<std::size_t>(i)]));
            return true;
        }
        if (w == "vlength" || w == "vnormalize") {
            std::vector<Value> a = args(t, 1, 1);
            if (a[0].t != Value::Num) fail(t, w + "() of a " + typeWord(a[0]));
            double l = 0.0;
            const int n = a[0].n == 1 ? 3 : a[0].n;
            for (int i = 0; i < n; ++i) l += (a[0].n == 1 ? a[0].v[0] : a[0].v[i]) * (a[0].n == 1 ? a[0].v[0] : a[0].v[i]);
            l = std::sqrt(l);
            if (w == "vlength") { out = Value::num(l); return true; }
            out = a[0];
            if (out.n == 1) out = Value::vec(glm::dvec3(out.v[0]));
            for (int i = 0; i < out.n; ++i) out.v[i] = l > 0 ? out.v[i] / l : 0.0;
            return true;
        }
        if (w == "vdot" || w == "vcross") {
            std::vector<Value> a = args(t, 2, 2);
            const glm::dvec3 p = vec3(a[0], t), q = vec3(a[1], t);
            out = w == "vdot" ? Value::num(glm::dot(p, q)) : Value::vec(glm::cross(p, q));
            return true;
        }
        if (w == "vrotate") {
            std::vector<Value> a = args(t, 2, 2);
            XfOp op;
            op.kind = XfOp::Rotate;
            op.v = vec3(a[1], t);
            out = Value::vec(glm::dvec3(op.matrix() * glm::dvec4(vec3(a[0], t), 1.0)));
            return true;
        }
        if (w == "vaxis_rotate") {
            std::vector<Value> a = args(t, 3, 3);
            const glm::dvec3 axis = vec3(a[1], t);
            if (glm::length(axis) < 1e-12) fail(t, "vaxis_rotate() about a zero axis");
            const glm::dmat4 m = glm::rotate(glm::dmat4(1.0), glm::radians(num(a[2], t)), glm::normalize(axis));
            out = Value::vec(glm::dvec3(m * glm::dvec4(vec3(a[0], t), 1.0)));
            return true;
        }
        if (w == "vturbulence") {
            std::vector<Value> a = args(t, 4, 4);
            out = Value::vec(glm::dvec3(pathtrace::fn::dturbulence(
                glm::vec3(vec3(a[3], t)), std::clamp(static_cast<int>(num(a[2], t)), 1, 10),
                static_cast<float>(num(a[1], t)), static_cast<float>(num(a[0], t)))));
            return true;
        }
        if (w == "vstr") {
            std::vector<Value> a = args(t, 5, 5);
            const int n = std::clamp(static_cast<int>(num(a[0], t)), 1, 5);
            if (a[1].t != Value::Num) fail(t, std::string("vstr() of a ") + typeWord(a[1]));
            std::string s;
            for (int i = 0; i < n; ++i) {
                if (i) s += a[2].s;
                s += fmtNum(a[1].n == 1 ? a[1].v[0] : i < a[1].n ? a[1].v[i] : 0.0, static_cast<int>(num(a[3], t)),
                            static_cast<int>(num(a[4], t)));
            }
            out = Value::str(s);
            return true;
        }
        if (w == "str") {
            std::vector<Value> a = args(t, 3, 3);
            out = Value::str(fmtNum(num(a[0], t), static_cast<int>(num(a[1], t)), static_cast<int>(num(a[2], t))));
            return true;
        }
        if (w == "concat") {
            std::vector<Value> a = args(t, 1, 256);
            std::string s;
            for (const Value& v : a) {
                if (v.t != Value::Str) fail(t, std::string("concat() of a ") + typeWord(v));
                s += v.s;
            }
            out = Value::str(s);
            return true;
        }
        if (w == "chr") {
            std::vector<Value> a = args(t, 1, 1);
            out = Value::str(std::string(1, static_cast<char>(static_cast<int>(num(a[0], t)))));
            return true;
        }
        if (w == "asc") {
            std::vector<Value> a = args(t, 1, 1);
            out = Value::num(a[0].s.empty() ? 0.0 : static_cast<unsigned char>(a[0].s[0]));
            return true;
        }
        if (w == "strlen") {
            std::vector<Value> a = args(t, 1, 1);
            out = Value::num(static_cast<double>(a[0].s.size()));
            return true;
        }
        if (w == "strcmp") {
            std::vector<Value> a = args(t, 2, 2);
            const int c = a[0].s.compare(a[1].s);
            out = Value::num(c < 0 ? -1.0 : c > 0 ? 1.0 : 0.0);
            return true;
        }
        if (w == "strupr" || w == "strlwr") {
            std::vector<Value> a = args(t, 1, 1);
            std::string s = a[0].s;
            for (char& c : s) c = static_cast<char>(w == "strupr" ? std::toupper(static_cast<unsigned char>(c))
                                                                 : std::tolower(static_cast<unsigned char>(c)));
            out = Value::str(s);
            return true;
        }
        if (w == "substr") {
            std::vector<Value> a = args(t, 3, 3);
            const int from = static_cast<int>(num(a[1], t)) - 1, len = static_cast<int>(num(a[2], t));
            if (from < 0 || len < 0 || from + len > static_cast<int>(a[0].s.size()))
                fail(t, "substr() reaches outside the string");
            out = Value::str(a[0].s.substr(static_cast<std::size_t>(from), static_cast<std::size_t>(len)));
            return true;
        }
        if (w == "val") {
            std::vector<Value> a = args(t, 1, 1);
            out = Value::num(std::strtod(a[0].s.c_str(), nullptr));
            return true;
        }
        if (w == "file_exists") {
            std::vector<Value> a = args(t, 1, 1);
            out = Value::num(findFile(a[0].s, t).empty() ? 0.0 : 1.0);
            return true;
        }
        if (w == "datetime") {
            args(t, 0, 2);
            out = Value::str("");
            return true;
        }
        if (w == "eval_pigment") {
            expect("(");
            const Tok n = get();
            PigP pg;
            if (isW(n, "pigment")) {
                pg = pigment();
            } else {
                const Slot s = resolve(n);
                if (!s || s->t != Value::Pig) fail(n, "eval_pigment() wants a pigment, found " + describe(n));
                pg = std::const_pointer_cast<Pig>(s->as<Pig>());
            }
            accept(",");
            const glm::dvec3 at = vecExpr(t);
            expect(")");
            auto& f = m_askedPig[pg.get()];
            if (!f) {
                f = std::make_shared<PFunc>();
                f->kind = PFunc::Pigment;
                f->pigment = pg;
                f->name = pg->name;
            }
            out = callFunction(f, {Value::num(at.x), Value::num(at.y), Value::num(at.z)}, t);
            return true;
        }
        if (w == "defined") {
            expect("(");
            const bool d = defined();
            expect(")");
            out = Value::num(d ? 1.0 : 0.0);
            return true;
        }
        if (w == "dimensions" || w == "dimension_size") {
            expect("(");
            const Tok n = rawName(w.c_str());
            Slot s = lookup(n.s);
            if (!s || s->t != Value::Array) fail(n, n.s + " is not an array");
            int k = 1;
            if (w == "dimension_size") { accept(","); k = static_cast<int>(number(expression(), t)); }
            expect(")");
            const auto a = s->as<PArray>();
            if (w == "dimensions") out = Value::num(static_cast<double>(a->dims.size()));
            else out = Value::num(k >= 1 && k <= static_cast<int>(a->dims.size()) ? a->dims[static_cast<std::size_t>(k - 1)] : 0);
            return true;
        }
        if (w == "min_extent" || w == "max_extent") {
            std::vector<Value> a = args(t, 1, 1);
            glm::dvec3 lo(0.0), hi(0.0);
            if (a[0].t != Value::Obj || !a[0].p) fail(t, w + "() of a " + typeWord(a[0]));
            if (!bounds(*a[0].as<PObj>(), lo, hi)) { lo = glm::dvec3(-1e7); hi = glm::dvec3(1e7); }
            out = Value::vec(w == "min_extent" ? lo : hi);
            return true;
        }
        if (w == "inside" || w == "trace") {
            expect("(");
            const Tok n = get();
            if (!names(n, Value::Obj)) fail(n, w + "() wants a declared object, found " + describe(n));
            const Slot s = resolve(n);
            const std::shared_ptr<const PObj> o = s && s->t == Value::Obj ? s->as<PObj>() : nullptr;
            accept(",");
            const glm::dvec3 a = vecExpr(t);
            glm::dvec3 b(0.0);
            Slot normal;
            if (w == "trace") {
                accept(",");
                b = vecExpr(t);
                if (accept(",")) normal = lookup(rawName("trace( , , ").s);
            }
            expect(")");
            out = w == "inside" ? Value::num(0.0) : Value::vec(glm::dvec3(0.0));
            if (normal) *normal = Value::vec(glm::dvec3(0.0));
            if (!o) return true;
            auto& q = m_queries[o.get()];
            if (!q) {
                q = std::make_shared<Query>(o, m_sc, m_opt);
                m_asked.push_back(o);
                if (!q->error.empty())
                    warn(t, w, w + "() cannot ask " + n.s + " (" + q->error + "): it gives 0");
            }
            if (w == "inside") { out = Value::num(q->inside(a) ? 1.0 : 0.0); return true; }
            glm::dvec3 at, nn;
            if (q->trace(a, b, at, nn)) {
                out = Value::vec(at);
                if (normal) *normal = Value::vec(nn);
            }
            return true;
        }
        return false;
    }

    static std::string fmtNum(double x, int width, int prec) {
        char b[64];
        if (prec < 0) std::snprintf(b, sizeof b, "%*g", std::max(0, width), x);
        else std::snprintf(b, sizeof b, "%*.*f", std::max(0, width), std::min(prec, 20), x);
        return b;
    }

    glm::dvec3 vec3(const Value& v, const Tok& at) {
        if (v.t != Value::Num) fail(at, std::string("expected a vector, found a ") + typeWord(v));
        return v.v3();
    }
    glm::dvec3 vecExpr(const Tok& at) { return vec3(expression(), at); }
    double floatExpr(const Tok& at) { return number(expression(), at); }

    // --- Colours ---------------------------------------------------------------------
    Colour colour() {
        Colour c;
        bool any = false;
        Tok t = get();
        if (isW(t, "color") || isW(t, "colour")) t = get();
        while (true) {
            if (t.t == Tok::Word && isColourWord(t.s) && t.s != "color" && t.s != "colour") {
                const std::string w = t.s;
                if (w.rfind("rgb", 0) == 0 || w.rfind("srgb", 0) == 0) {
                    if (any) break;   // the next colour: checker rgb 1 rgb 0
                    const bool s = w[0] == 's';
                    const std::string kind = s ? w.substr(1) : w;
                    const Value v = expression();
                    if (v.t != Value::Num) fail(t, w + " wants a vector");
                    const int want = kind == "rgb" ? 3 : kind == "rgbft" ? 5 : 4;
                    double comp[5] = {0, 0, 0, 0, 0};
                    for (int i = 0; i < want; ++i) comp[i] = v.n == 1 ? v.v[0] : (i < v.n ? v.v[i] : 0.0);
                    if (s) for (int i = 0; i < 3; ++i) comp[i] = std::pow(std::max(0.0, comp[i]), 2.2);
                    c.c[0] = comp[0]; c.c[1] = comp[1]; c.c[2] = comp[2];
                    if (kind == "rgbf") c.c[3] = comp[3];
                    else if (kind == "rgbt") c.c[4] = comp[3];
                    else if (kind == "rgbft") { c.c[3] = comp[3]; c.c[4] = comp[4]; }
                } else {
                    const double x = floatExpr(t);
                    if (w == "red") c.c[0] = x;
                    else if (w == "green") c.c[1] = x;
                    else if (w == "blue") c.c[2] = x;
                    else if (w == "filter") c.c[3] = x;
                    else c.c[4] = x;
                }
                any = true;
                t = getOp();
                continue;
            }
            if (!any && (t.t == Tok::Num || isP(t, "<") || isP(t, "(") || isP(t, "-") ||
                         (t.t == Tok::Word && !objectWords().count(t.s)))) {
                unget(t);
                const Value v = expression();
                if (v.t != Value::Num) fail(t, std::string("expected a colour, found a ") + typeWord(v));
                c = v.colour();
                any = true;
                t = getOp();
                continue;
            }
            break;
        }
        unget(t);
        if (!any) fail(t, "expected a colour, found " + describe(t));
        return c;
    }

    // --- Blocks --------------------------------------------------------------------------
    void skipBlock() {
        expect("{");
        int depth = 1;
        while (depth > 0) {
            Tok t = get();
            if (t.t == Tok::End) fail(t, "a { is never closed");
            if (isP(t, "{")) ++depth;
            if (isP(t, "}")) --depth;
        }
    }

    // A transform step, if `t` starts one: true and pushed onto `xf`.
    bool transformStep(const Tok& t, Xf& xf) {
        if (t.t != Tok::Word) return false;
        XfOp op;
        if (t.s == "translate") { op.kind = XfOp::Translate; op.v = vecExpr(t); }
        else if (t.s == "rotate") { op.kind = XfOp::Rotate; op.v = vecExpr(t); }
        else if (t.s == "scale") {
            op.kind = XfOp::Scale;
            op.v = vecExpr(t);
            for (int i = 0; i < 3; ++i)
                if (op.v[i] == 0.0) {
                    warn(t, "scale0", "scale by 0 taken as 1 (as POV-Ray does)");
                    op.v[i] = 1.0;
                }
        } else if (t.s == "transform") {
            const Xf x = transformValue();
            xf.then(x);
            return true;
        } else {
            return false;
        }
        xf.push(op);
        return true;
    }

    // matrix <a, b, ... l>: twelve numbers in angle brackets.
    XfOp matrixOp() {
        expect("<");
        double m[12];
        for (int i = 0; i < 12; ++i) {
            if (i) accept(",");
            Tok at = peek();
            m[i] = floatExpr(at);
        }
        expect(">");
        XfOp op;
        op.kind = XfOp::Matrix;
        // POV-Ray multiplies row vectors: its rows are glm's columns.
        op.m = glm::dmat4(glm::dvec4(m[0], m[1], m[2], 0), glm::dvec4(m[3], m[4], m[5], 0),
                          glm::dvec4(m[6], m[7], m[8], 0), glm::dvec4(m[9], m[10], m[11], 1));
        return op;
    }

    bool transform(const Tok& t, Xf& xf) {
        if (isW(t, "matrix")) { xf.push(matrixOp()); return true; }
        return transformStep(t, xf);
    }

    Xf transformValue() {
        Tok t = get();
        if (isP(t, "{")) {
            unget(t);
            return transformBlock();
        }
        if (t.t == Tok::Word) {
            Slot s = lookup(t.s);
            if (s && s->t == Value::Xform) return *s->as<Xf>();
        }
        fail(t, "transform wants { ... } or a declared transform");
    }

    Xf transformBlock() {
        expect("{");
        Xf xf;
        bool inv = false;
        while (true) {
            Tok t = get();
            if (isP(t, "}")) break;
            if (isW(t, "inverse")) { inv = true; continue; }
            if (t.t == Tok::Word) {
                if (Slot s = lookup(t.s); s && s->t == Value::Xform) { xf.then(*s->as<Xf>()); continue; }
            }
            if (!transform(t, xf)) fail(t, "a transform holds translate, rotate, scale, matrix and transform");
        }
        if (inv) {
            XfOp op;
            op.kind = XfOp::Matrix;
            op.m = glm::inverse(xf.m);
            Xf r;
            r.push(op);
            return r;
        }
        return xf;
    }

    // --- Functions ----------------------------------------------------------------------
    std::shared_ptr<PFunc> function() {
        auto f = std::make_shared<PFunc>();
        Tok t = get();
        f->loc = locOf(t);
        if (isP(t, "(")) {
            f->params.clear();
            Tok p = get();
            while (!isP(p, ")")) {
                if (p.t != Tok::Word) fail(p, "a function's parameters are names");
                f->params.push_back(p.s);
                p = get();
                if (isP(p, ",")) p = get();
            }
            t = get();
        }
        if (!isP(t, "{")) fail(t, "function wants { ... }");
        Tok b = get();
        if (isW(b, "internal")) {
            expect("(");
            floatExpr(b);
            expect(")");
            f->kind = PFunc::Internal;
            expect("}");
            return f;
        }
        if (isW(b, "pigment")) {
            f->kind = PFunc::Pigment;
            f->pigment = pigment();
            expect("}");
            return f;
        }
        if (isW(b, "pattern")) {
            f->kind = PFunc::Pattern;
            expect("{");
            auto pg = pigmentBody("}", Pig::Pigment);
            expect("}");
            f->pigment = pg;
            expect("}");
            return f;
        }
        if (isW(b, "transform") || isW(b, "spline")) {
            warn(b, "fn" + b.s, "function { " + b.s + " } is not carried over");
            unget(b);
            int depth = 1;
            while (depth > 0) {
                Tok x = get();
                if (x.t == Tok::End) fail(t, "function { is never closed");
                if (isP(x, "{")) ++depth;
                if (isP(x, "}")) --depth;
            }
            f->body = fnum(0.0);
            return f;
        }
        unget(b);
        m_fn = f.get();
        f->body = fexpr();
        m_fn = nullptr;
        expect("}");
        return f;
    }

    PFunc* m_fn = nullptr;   // the function being parsed: its parameters

    static FNodeP fnum(double x) {
        auto n = std::make_shared<FNode>();
        n->k = FNode::Num;
        n->num = x;
        return n;
    }
    static FNodeP fbin(const std::string& op, FNodeP a, FNodeP b) {
        if (a->k == FNode::Num && b->k == FNode::Num) {
            const double x = a->num, y = b->num;
            if (op == "+") return fnum(x + y);
            if (op == "-") return fnum(x - y);
            if (op == "*") return fnum(x * y);
            if (op == "/" && y != 0.0) return fnum(x / y);
        }
        auto n = std::make_shared<FNode>();
        n->k = FNode::Binary;
        n->op = op;
        n->args = {std::move(a), std::move(b)};
        return n;
    }

    FNodeP fexpr() {
        FNodeP c = fOr();
        Tok t = get();
        if (isP(t, "?")) {
            FNodeP a = fexpr();
            expect(":");
            FNodeP b = fexpr();
            auto n = std::make_shared<FNode>();
            n->k = FNode::Ternary;
            n->args = {c, a, b};
            return n;
        }
        unget(t);
        return c;
    }
    FNodeP fOr() {
        FNodeP a = fAnd();
        while (accept("|")) a = fbin("|", a, fAnd());
        return a;
    }
    FNodeP fAnd() {
        FNodeP a = fRel();
        while (accept("&")) a = fbin("&", a, fRel());
        return a;
    }
    FNodeP fRel() {
        FNodeP a = fSum();
        while (true) {
            Tok t = get();
            if (t.t == Tok::Punct && (t.s == "<" || t.s == "<=" || t.s == "=" || t.s == "!=" || t.s == ">=" ||
                                      t.s == ">")) {
                a = fbin(t.s, a, fSum());
                continue;
            }
            unget(t);
            return a;
        }
    }
    FNodeP fSum() {
        FNodeP a = fProd();
        while (true) {
            Tok t = get();
            if (isP(t, "+") || isP(t, "-")) { a = fbin(t.s, a, fProd()); continue; }
            unget(t);
            return a;
        }
    }
    FNodeP fProd() {
        FNodeP a = fUnary();
        while (true) {
            Tok t = get();
            if (isP(t, "*") || isP(t, "/")) { a = fbin(t.s, a, fUnary()); continue; }
            unget(t);
            return a;
        }
    }
    FNodeP fUnary() {
        Tok t = get();
        if (isP(t, "-")) {
            FNodeP a = fUnary();
            if (a->k == FNode::Num) return fnum(-a->num);
            auto n = std::make_shared<FNode>();
            n->k = FNode::Unary;
            n->op = "-";
            n->args = {a};
            return n;
        }
        if (isP(t, "+")) return fUnary();
        if (isP(t, "!")) {
            auto n = std::make_shared<FNode>();
            n->k = FNode::Unary;
            n->op = "!";
            n->args = {fUnary()};
            return n;
        }
        unget(t);
        FNodeP v = fPrimary();
        while (true) {
            Tok d = get();
            if (!isP(d, ".")) { unget(d); return v; }
            Tok m = get();
            if (m.t != Tok::Word) fail(m, "expected a component after '.'");
            auto n = std::make_shared<FNode>();
            n->k = FNode::Member;
            n->op = m.s;
            n->args = {v};
            v = n;
        }
    }

    std::vector<FNodeP> fargs() {
        expect("(");
        std::vector<FNodeP> a;
        if (accept(")")) return a;
        while (true) {
            a.push_back(fexpr());
            if (accept(")")) return a;
            accept(",");
        }
    }

    FNodeP fPrimary() {
        Tok t = get();
        if (t.t == Tok::Num) return fnum(t.num);
        if (isP(t, "(")) {
            FNodeP e = fexpr();
            expect(")");
            return e;
        }
        if (t.t != Tok::Word) fail(t, "expected a value in the function, found " + describe(t));
        const std::string& w = t.s;
        if (m_fn)
            for (std::size_t i = 0; i < m_fn->params.size(); ++i)
                if (m_fn->params[i] == w) {
                    auto n = std::make_shared<FNode>();
                    n->k = FNode::Param;
                    n->index = static_cast<int>(i);
                    return n;
                }
        if (m_fn && (w == "u" || w == "v")) {   // a parametric's two, the first two of any function
            auto n = std::make_shared<FNode>();
            n->k = FNode::Param;
            n->index = w == "u" ? 0 : 1;
            return n;
        }
        if (w == "pi") return fnum(kPi);
        if (w == "tau") return fnum(2 * kPi);
        if (w == "true" || w == "yes" || w == "on") return fnum(1);
        if (w == "false" || w == "no" || w == "off") return fnum(0);
        if (w == "clock") return fnum(m_opt.clock);
        static const std::unordered_set<std::string> builtins = {
            "abs", "acos", "acosh", "asin", "asinh", "atan", "atanh", "atan2", "ceil", "cos", "cosh",
            "degrees", "exp", "floor", "int", "ln", "log", "max", "min", "mod", "pow", "radians", "sin",
            "sinh", "sqrt", "tan", "tanh", "select", "div",
        };
        if (builtins.count(w)) {
            auto n = std::make_shared<FNode>();
            n->k = FNode::Call;
            n->op = w;
            n->args = fargs();
            return n;
        }
        if (w == "sum" || w == "prod") {
            warn(t, "fsum", "sum() and prod() in functions are not carried over (they give 0)");
            int depth = 0;
            do {
                Tok x = get();
                if (isP(x, "(")) ++depth;
                if (isP(x, ")")) --depth;
                if (x.t == Tok::End) fail(t, "sum( is never closed");
            } while (depth > 0);
            return fnum(0.0);
        }
        Slot s = lookup(w);
        if (!s) unknown(t, "unknown identifier '" + w + "' in the function");
        if (s->t == Value::Num) {
            Tok d = get();
            if (isP(d, ".")) {
                Tok m = get();
                const int c = component(m.s);
                if (c < 0) fail(m, "unknown component ." + m.s);
                return fnum(s->n == 1 ? s->v[0] : s->v[c]);
            }
            unget(d);
            if (s->n != 1) fail(t, w + " is a vector; a function computes with numbers (" + w + ".x)");
            return fnum(s->v[0]);
        }
        if (s->t == Value::Func) {
            auto n = std::make_shared<FNode>();
            n->k = FNode::Call;
            n->fn = s->as<PFunc>();
            n->args = fargs();
            return n;
        }
        fail(t, w + " is a " + typeWord(*s) + ", which a function cannot use");
    }

    // A function called while parsing (#declare v = f(1, 2, 3)).
    Value callFunction(const std::shared_ptr<const PFunc>& f, const std::vector<Value>& a, const Tok& at) {
        std::vector<double> x;
        for (const Value& v : a) x.push_back(number(v, at));
        while (x.size() < 3) x.push_back(0.0);
        if (f->kind == PFunc::Pigment) {
            const glm::dvec3 c = askFunction(f, x, at);
            Value v;
            v.t = Value::Num;
            v.n = 5;
            v.color = true;
            for (int i = 0; i < 3; ++i) v.v[i] = c[i];
            return v;
        }
        return Value::num(evalF(f, x, at));
    }

    // Worked out by Strahl, as the picture will.
    glm::dvec3 askFunction(const std::shared_ptr<const PFunc>& f, const std::vector<double>& x, const Tok& at) {
        std::vector<double> more;
        if (f->kind == PFunc::Internal) more.assign(x.begin() + 3, x.end());
        std::vector<Asked>& list = m_askedFn[f.get()];
        const Asked* a = nullptr;
        for (const Asked& k : list) if (k.more == more) a = &k;
        if (!a) {
            if (list.empty()) m_askedKeep.push_back(f);
            list.push_back({more, std::make_unique<FunctionQuery>(f, more, m_sc, m_opt)});
            a = &list.back();
            if (!a->q->error.empty())
                warn(at, "ask " + f->name, "the function " + (f->name.empty() ? f->internal : f->name) +
                                               " cannot be worked out while reading (" + a->q->error + "): it gives 0");
        }
        return a->q->eval({x[0], x[1], x[2]});
    }

    double evalF(const std::shared_ptr<const PFunc>& fp, const std::vector<double>& x, const Tok& at) {
        const PFunc& f = *fp;
        if (f.kind == PFunc::Internal) {
            const std::string& n = f.internal;
            const double X = x[0], Y = x[1], Z = x[2];
            const auto P = [&](std::size_t i) { return i < x.size() ? x[i] : 0.0; };
            if (n == "f_sphere") return std::sqrt(X * X + Y * Y + Z * Z) - P(3);
            if (n == "f_r") return std::sqrt(X * X + Y * Y + Z * Z);
            if (n == "f_th") return std::atan2(Z, X);
            if (n == "f_ph") return std::atan2(std::sqrt(X * X + Z * Z), Y);
            if (n == "f_torus") return std::sqrt(std::pow(std::sqrt(X * X + Z * Z) - P(3), 2) + Y * Y) - P(4);
            return askFunction(fp, x, at).x;
        }
        if (f.kind != PFunc::Expr) return askFunction(fp, x, at).x;
        if (!f.body) return 0.0;
        return evalNode(*f.body, x, at);
    }

    double evalNode(const FNode& n, const std::vector<double>& x, const Tok& at) {
        switch (n.k) {
        case FNode::Num: return n.num;
        case FNode::Param: return n.index < static_cast<int>(x.size()) ? x[static_cast<std::size_t>(n.index)] : 0.0;
        case FNode::Unary: {
            const double a = evalNode(*n.args[0], x, at);
            return n.op == "-" ? -a : (a == 0.0 ? 1.0 : 0.0);
        }
        case FNode::Binary: {
            const double a = evalNode(*n.args[0], x, at), b = evalNode(*n.args[1], x, at);
            const std::string& o = n.op;
            if (o == "+") return a + b;
            if (o == "-") return a - b;
            if (o == "*") return a * b;
            if (o == "/") return b != 0 ? a / b : 0.0;
            if (o == "<") return a < b;
            if (o == "<=") return a <= b;
            if (o == "=") return a == b;
            if (o == "!=") return a != b;
            if (o == ">=") return a >= b;
            if (o == ">") return a > b;
            if (o == "&") return a != 0 && b != 0;
            if (o == "|") return a != 0 || b != 0;
            return 0.0;
        }
        case FNode::Ternary:
            return evalNode(*n.args[0], x, at) != 0 ? evalNode(*n.args[1], x, at) : evalNode(*n.args[2], x, at);
        case FNode::Call: {
            std::vector<double> a;
            for (const FNodeP& c : n.args) a.push_back(evalNode(*c, x, at));
            if (n.fn) {
                while (a.size() < 3) a.push_back(0.0);
                return evalF(n.fn, a, at);
            }
            const std::string& f = n.op;
            const auto A = [&](std::size_t i) { return i < a.size() ? a[i] : 0.0; };
            if (f == "abs") return std::fabs(A(0));
            if (f == "sqrt") return std::sqrt(std::max(0.0, A(0)));
            if (f == "sin") return std::sin(A(0));
            if (f == "cos") return std::cos(A(0));
            if (f == "tan") return std::tan(A(0));
            if (f == "asin") return std::asin(std::clamp(A(0), -1.0, 1.0));
            if (f == "acos") return std::acos(std::clamp(A(0), -1.0, 1.0));
            if (f == "atan") return std::atan(A(0));
            if (f == "atan2") return std::atan2(A(0), A(1));
            if (f == "pow") return std::pow(A(0), A(1));
            if (f == "exp") return std::exp(A(0));
            if (f == "ln") return std::log(A(0));
            if (f == "log") return std::log10(A(0));
            if (f == "floor") return std::floor(A(0));
            if (f == "ceil") return std::ceil(A(0));
            if (f == "int") return std::trunc(A(0));
            if (f == "mod") return A(1) != 0 ? std::fmod(A(0), A(1)) : 0.0;
            if (f == "min") { double r = A(0); for (double v : a) r = std::min(r, v); return r; }
            if (f == "max") { double r = A(0); for (double v : a) r = std::max(r, v); return r; }
            if (f == "degrees") return A(0) * 180.0 / kPi;
            if (f == "radians") return A(0) * kPi / 180.0;
            if (f == "select") return a.size() == 3 ? (A(0) < 0 ? A(1) : A(2)) : (A(0) < 0 ? A(1) : A(0) == 0 ? A(2) : A(3));
            if (f == "sinh") return std::sinh(A(0));
            if (f == "cosh") return std::cosh(A(0));
            if (f == "tanh") return std::tanh(A(0));
            return 0.0;
        }
        case FNode::Member: return evalNode(*n.args[0], x, at);
        }
        return 0.0;
    }

    // --- Splines -------------------------------------------------------------------------
    std::shared_ptr<PSpline> spline() {
        auto s = std::make_shared<PSpline>();
        expect("{");
        while (true) {
            Tok t = get();
            if (isP(t, "}")) break;
            if (t.t == Tok::Word && (t.s == "linear_spline" || t.s == "quadratic_spline" || t.s == "cubic_spline" ||
                                     t.s == "natural_spline")) { s->type = t.s; continue; }
            if (t.t == Tok::Word) {
                if (Slot sl = lookup(t.s); sl && sl->t == Value::Spline) { *s = *sl->as<PSpline>(); continue; }
            }
            unget(t);
            const double k = floatExpr(t);
            accept(",");
            const Value v = expression();
            std::array<double, 5> p{};
            for (int i = 0; i < 5; ++i) p[static_cast<std::size_t>(i)] = v.n == 1 ? v.v[0] : (i < v.n ? v.v[i] : 0.0);
            s->n = std::max(s->n, v.n);
            s->pts.emplace_back(k, p);
            accept(",");
        }
        std::sort(s->pts.begin(), s->pts.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        return s;
    }

    Value evalSpline(const PSpline& s, double t) {
        Value r;
        r.t = Value::Num;
        r.n = s.n;
        if (s.pts.empty()) return r;
        const auto& P = s.pts;
        if (t <= P.front().first) { for (int i = 0; i < 5; ++i) r.v[i] = P.front().second[static_cast<std::size_t>(i)]; return r; }
        if (t >= P.back().first) { for (int i = 0; i < 5; ++i) r.v[i] = P.back().second[static_cast<std::size_t>(i)]; return r; }
        std::size_t k = 0;
        while (k + 1 < P.size() && P[k + 1].first < t) ++k;
        const double t0 = P[k].first, t1 = P[k + 1].first;
        const double u = t1 > t0 ? (t - t0) / (t1 - t0) : 0.0;
        const bool cubic = s.type != "linear_spline" && P.size() >= 4;
        for (int i = 0; i < 5; ++i) {
            const std::size_t ii = static_cast<std::size_t>(i);
            const double a = P[k].second[ii], b = P[k + 1].second[ii];
            if (!cubic) { r.v[i] = a + (b - a) * u; continue; }
            // Catmull-Rom through the neighbours.
            const double p0 = k > 0 ? P[k - 1].second[ii] : 2 * a - b;
            const double p3 = k + 2 < P.size() ? P[k + 2].second[ii] : 2 * b - a;
            const double u2 = u * u, u3 = u2 * u;
            r.v[i] = 0.5 * ((2 * a) + (-p0 + b) * u + (2 * p0 - 5 * a + 4 * b - p3) * u2 + (-p0 + 3 * a - 3 * b + p3) * u3);
        }
        return r;
    }

    // --- Patterns ---------------------------------------------------------------------
    // After a pattern's keyword: the values it takes there.
    void patternParams(const Tok& t, Pig& pg) {
        Pattern& p = pg.pat;
        p.type = t.s;
        const std::string& w = t.s;
        if (w == "gradient") p.vec = vecExpr(t);
        else if (w == "spiral1" || w == "spiral2") p.f[0] = floatExpr(t);
        else if (w == "slope") {
            Tok b = get();
            if (isP(b, "{")) {
                p.vec = vecExpr(t);
                if (accept(",")) { floatExpr(t); accept(","); floatExpr(t); }
                if (acceptW("altitude")) { vecExpr(t); if (accept(",")) { floatExpr(t); accept(","); floatExpr(t); } }
                expect("}");
            } else {
                unget(b);
                p.vec = vecExpr(t);
            }
        } else if (w == "function") {
            Tok b = peek();
            if (b.t == Tok::Word) {
                Slot s = lookup(b.s);
                if (s && s->t == Value::Func) {
                    get();
                    p.function = s->as<PFunc>();
                    return;
                }
            }
            p.function = function();
        } else if (w == "pigment_pattern") {
            expect("{");
            p.pigment = pigmentBody("}", Pig::Pigment);
            expect("}");
        } else if (w == "image_map" || w == "bump_map" || w == "image_pattern") {
            imageMap(t, p);
        } else if (w == "julia") {
            vecExpr(t); accept(","); floatExpr(t);
        } else if (w == "mandel") {
            floatExpr(t);
        } else if (w == "magnet") {
            floatExpr(t); get(); floatExpr(t);
        } else if (w == "object") {
            skipBlock();
        } else if (w == "density_file") {
            get(); expression();
        } else if (w == "tiling") {
            floatExpr(t);
        } else if (w == "pavement") {
            if (peek().t == Tok::Punct && peek().s == "{") skipBlock();
        } else if (w == "facets") {
            if (acceptW("coords")) floatExpr(t);
            if (acceptW("size")) floatExpr(t);
        }
        // checker/hexagon/brick/square/triangular: the things they alternate.
        if (w == "checker" || w == "hexagon" || w == "brick" || w == "square" || w == "triangular") {
            const int most = w == "checker" ? 2 : w == "hexagon" ? 3 : w == "brick" ? 2 : w == "square" ? 4 : 6;
            while (static_cast<int>(pg.list.size()) < most) {
                Tok x = get();
                if (isP(x, ",")) continue;
                PigP item = listItem(x, pg.kind);
                if (!item) { unget(x); break; }
                pg.list.push_back(item);
            }
        }
    }

    // One of the things a checker or a brick alternates: a colour, or a
    // pigment / normal / texture.
    PigP listItem(const Tok& x, Pig::Kind kind) {
        const char* word = kind == Pig::Texture ? "texture" : kind == Pig::Normal ? "normal" : "pigment";
        if (isW(x, word)) return kind == Pig::Texture ? texture() : kind == Pig::Normal ? normal() : pigment();
        if (kind != Pig::Pigment) return nullptr;
        if (x.t == Tok::Word && (isColourWord(x.s))) {
            unget(x);
            auto p = std::make_shared<Pig>();
            p->color = colour();
            return p;
        }
        if (x.t == Tok::Word) {
            if (Slot s = lookup(x.s); s && s->t == Value::Num) {
                unget(x);
                auto p = std::make_shared<Pig>();
                p->color = colour();
                return p;
            }
        }
        if (isP(x, "<")) {
            unget(x);
            auto p = std::make_shared<Pig>();
            p->color = colour();
            return p;
        }
        return nullptr;
    }

    void imageMap(const Tok& t, Pattern& p) {
        expect("{");
        Tok k = get();
        static const std::unordered_set<std::string> types = {"gif", "tga", "iff", "ppm", "pgm", "png", "jpeg",
                                                              "tiff", "sys", "exr", "hdr", "bmp", "function"};
        if (k.t == Tok::Word && types.count(k.s)) k = get();
        unget(k);
        const Value file = expression();
        if (file.t != Value::Str) fail(t, t.s + " wants a file name");
        const fs::path found = findFile(file.s, t);
        if (found.empty()) warn(t, "img " + file.s, "cannot find the image \"" + file.s + "\"");
        p.image = found.empty() ? file.s : found.string();
        while (true) {
            Tok m = get();
            if (isP(m, "}")) break;
            if (isW(m, "map_type")) p.mapType = static_cast<int>(floatExpr(m));
            else if (isW(m, "interpolate")) p.interpolate = floatExpr(m) != 0.0;
            else if (isW(m, "once")) p.once = true;
            else if (isW(m, "filter") || isW(m, "transmit")) {
                if (acceptW("all")) (isW(m, "filter") ? p.filterAll : p.transmitAll) = floatExpr(m);
                else { floatExpr(m); accept(","); floatExpr(m); }
            } else if (isW(m, "use_color") || isW(m, "use_colour") || isW(m, "use_index") || isW(m, "use_alpha")) {
            } else if (isW(m, "gamma")) {
                Tok g = peek();
                if (isW(g, "srgb") || isW(g, "bt709") || isW(g, "bt2020")) get();
                else floatExpr(m);
            } else if (isW(m, "premultiplied")) switchOpt();
            else if (isW(m, "bump_size")) p.bumpSize = floatExpr(m);
            else fail(m, "unknown in " + t.s + ": " + describe(m));
        }
    }

    // A pattern modifier, if `t` is one (shared by pigments, normals and textures).
    bool patternModifier(const Tok& t, Pig& pg) {
        if (t.t != Tok::Word) return false;
        Pattern& p = pg.pat;
        const std::string& w = t.s;
        if (w == "turbulence") { p.turb = vecExpr(t); return true; }
        if (w == "octaves") { p.octaves = std::clamp(static_cast<int>(floatExpr(t)), 1, 10); return true; }
        if (w == "omega") { p.omega = floatExpr(t); return true; }
        if (w == "lambda") { p.lambda = floatExpr(t); return true; }
        if (w == "frequency") { p.frequency = floatExpr(t); return true; }
        if (w == "phase") { p.phase = floatExpr(t); return true; }
        if (w == "ramp_wave") { p.wave = WaveRamp; return true; }
        if (w == "triangle_wave") { p.wave = WaveTriangle; return true; }
        if (w == "sine_wave") { p.wave = WaveSine; return true; }
        if (w == "scallop_wave") { p.wave = WaveScallop; return true; }
        if (w == "cubic_wave") { p.wave = WaveCubic; return true; }
        if (w == "poly_wave") {
            p.wave = WavePoly;
            Tok n = peek();
            if (n.t == Tok::Num || isP(n, "(") || isP(n, "-") ||
                (n.t == Tok::Word && lookup(n.s) && lookup(n.s)->t == Value::Num))
                p.exponent = floatExpr(t);
            return true;
        }
        if (w == "agate_turb") { p.f[0] = floatExpr(t); return true; }
        if (w == "form") { p.v2 = vecExpr(t); return true; }
        if (w == "metric") { p.f[1] = floatExpr(t); return true; }
        if (w == "offset") { p.f[2] = floatExpr(t); return true; }
        if (w == "solid") { p.solid = true; return true; }
        if (w == "brick_size") { p.v2 = vecExpr(t); return true; }
        if (w == "mortar") { p.f[1] = floatExpr(t); return true; }
        if (w == "control0" || w == "control1") { floatExpr(t); return true; }
        if (w == "noise_generator") { floatExpr(t); return true; }
        if (w == "uv_mapping") { p.uvMapping = true; return true; }
        if (w == "accuracy") { floatExpr(t); return true; }
        if (w == "no_bump_scale") { return true; }
        if (w == "orientation" || w == "dist_exp" || w == "max_iteration" || w == "exponent" ||
            w == "interior" || w == "exterior" || w == "coords" || w == "size") {
            if (w == "orientation") vecExpr(t); else floatExpr(t);
            return true;
        }
        if (w == "warp") {
            expect("{");
            Tok k = get();
            if (isW(k, "turbulence")) {
                Warp wp;
                wp.turb = vecExpr(k);
                wp.at = pg.xf.ops.size();
                while (true) {
                    Tok m = get();
                    if (isP(m, "}")) break;
                    if (isW(m, "octaves")) wp.octaves = std::clamp(static_cast<int>(floatExpr(m)), 1, 10);
                    else if (isW(m, "omega")) wp.omega = floatExpr(m);
                    else if (isW(m, "lambda")) wp.lambda = floatExpr(m);
                    else if (isW(m, "turbulence")) wp.turb = vecExpr(m);
                    else fail(m, "unknown in warp { turbulence }: " + describe(m));
                }
                p.warps.push_back(wp);
                return true;
            }
            if (isW(k, "repeat")) {
                Warp wp;
                wp.kind = Warp::Repeat;
                wp.at = pg.xf.ops.size();
                const glm::dvec3 v = vecExpr(k);
                wp.axis = std::fabs(v.x) > 0.0 ? 0 : std::fabs(v.y) > 0.0 ? 1 : 2;
                wp.width = std::fabs(v[wp.axis]);
                while (true) {
                    Tok m = get();
                    if (isP(m, "}")) break;
                    if (isW(m, "offset")) wp.offset = vecExpr(m);
                    else if (isW(m, "flip")) wp.flip = vecExpr(m);
                    else fail(m, "unknown in warp { repeat }: " + describe(m));
                }
                if (wp.width > 0.0) p.warps.push_back(wp);
                return true;
            }
            if (!isW(k, "reset_children"))
                warn(k, "warp " + k.s, "warp { " + k.s + " } is not carried over");
            int depth = 1;
            while (depth > 0) {
                Tok x = get();
                if (x.t == Tok::End) fail(t, "warp { is never closed");
                if (isP(x, "{")) ++depth;
                if (isP(x, "}")) --depth;
            }
            return true;
        }
        return false;
    }

    std::vector<Pig::Entry> mapBody(const std::string& word, Pig::Kind kind, bool colours) {
        expect("{");
        std::vector<Pig::Entry> e;
        Tok first = get();
        if (first.t == Tok::Word) {
            if (Slot s = lookup(first.s); s && s->t == Value::Map) {
                e = s->as<Pig>()->map;
                expect("}");
                return e;
            }
        }
        unget(first);
        while (true) {
            Tok t = get();
            if (isP(t, "}")) break;
            if (!isP(t, "[")) fail(t, "a " + word + " holds entries in [ ]");
            // average's entries may come without a weight.
            const Tok n0 = peek();
            const bool bare = !colours && n0.t == Tok::Word && (patternWords().count(n0.s) || names(n0, Value::Pig));
            const double v = bare ? 1.0 : floatExpr(t);
            Tok c = get();
            if (isP(c, ",")) c = get();
            unget(c);
            Pig::Entry en;
            en.v = v;
            if (colours) {
                // [v colour] -- or the old [v1 v2 colour c1 colour c2].
                Tok n = peek();
                if (n.t == Tok::Num) {
                    const double v2 = floatExpr(t);
                    accept(",");
                    en.c = colour();
                    accept(",");
                    Pig::Entry en2;
                    en2.v = v2;
                    en2.c = colour();
                    e.push_back(en);
                    e.push_back(en2);
                    expect("]");
                    continue;
                }
                en.c = colour();
            } else {
                en.node = kind == Pig::Texture ? textureBody("]") : kind == Pig::Normal ? normalBody("]") : pigmentBody("]", Pig::Pigment);
            }
            expect("]");
            e.push_back(en);
        }
        std::stable_sort(e.begin(), e.end(), [](const Pig::Entry& a, const Pig::Entry& b) { return a.v < b.v; });
        return e;
    }

    // --- Pigments ----------------------------------------------------------------------
    PigP pigment() {
        expect("{");
        PigP p = pigmentBody("}", Pig::Pigment);
        expect("}");
        return p;
    }

    // A copy of a declared node to change; moved-only copies remember it.
    std::shared_ptr<Pig> copyOf(const PigP& base) {
        auto c = std::make_shared<Pig>(*base);
        c->origin = base->origin ? base->origin : base;
        c->name.clear();
        return c;
    }
    static void changed(Pig& p) { p.origin.reset(); }

    PigP pigOf(const Tok& t, Pig::Kind kind) {
        const Slot s = resolve(t);
        if (!s || s->t != Value::Pig || s->as<Pig>()->kind != kind)
            fail(t, t.s + " holds no " + std::string(kind == Pig::Pigment ? "pigment"
                                                     : kind == Pig::Normal ? "normal" : "texture") + " here");
        return s->as<Pig>();
    }

    std::shared_ptr<Pig> pigmentBody(const char* close, Pig::Kind kind) {
        std::shared_ptr<Pig> pg = std::make_shared<Pig>();
        pg->kind = kind;
        Tok t = get();
        pg->loc = locOf(t);
        if (t.t == Tok::Word) {
            Slot s = lookup(t.s);
            if (namesPig(t, Pig::Pigment)) {
                pg = copyOf(pigOf(t, Pig::Pigment));
            } else if (s && s->t == Value::Map) {
                unget(t);
            } else if (patternWords().count(t.s)) {
                patternParams(t, *pg);
            } else if (isColourWord(t.s) || names(t, Value::Num) || (s && s->t == Value::Spline) ||
                       t.s == "x" || t.s == "y" || t.s == "z") {
                unget(t);
                pg->color = colour();
            } else {
                unget(t);
            }
        } else if (isP(t, "<") || t.t == Tok::Num || isP(t, "(") || isP(t, "-")) {
            unget(t);
            pg->color = colour();
        } else {
            unget(t);
        }
        while (true) {
            Tok m = get();
            if (isP(m, close)) { unget(m); break; }
            if (transform(m, pg->xf)) continue;
            if (m.t != Tok::Word) fail(m, "unexpected " + describe(m) + " in a pigment");
            if (patternWords().count(m.s)) { changed(*pg); pg->map.clear(); pg->list.clear(); patternParams(m, *pg); continue; }
            if (patternModifier(m, *pg)) { changed(*pg); continue; }
            if (m.s == "color_map" || m.s == "colour_map") { changed(*pg); pg->map = mapBody(m.s, Pig::Pigment, true); continue; }
            if (m.s == "pigment_map") { changed(*pg); pg->map = mapBody(m.s, Pig::Pigment, false); continue; }
            if (m.s == "quick_color" || m.s == "quick_colour") { colour(); continue; }
            if (isColourWord(m.s)) {
                unget(m);
                changed(*pg);
                pg->color = colour();
                pg->pat = Pattern{};
                continue;
            }
            if (Slot s = lookup(m.s); s && s->t == Value::Map) {
                changed(*pg);
                pg->map = s->as<Pig>()->map;
                continue;
            }
            fail(m, "unknown in a pigment: " + describe(m));
        }
        return pg;
    }

    // --- Normals ------------------------------------------------------------------------
    PigP normal() {
        expect("{");
        PigP p = normalBody("}");
        expect("}");
        return p;
    }

    bool numberNext() {
        Tok n = peek();
        if (n.t == Tok::Num || isP(n, "(") || isP(n, "-") || isP(n, "+")) return true;
        if (n.t == Tok::Word) {
            Slot s = lookup(n.s);
            return s && s->t == Value::Num;
        }
        return false;
    }

    std::shared_ptr<Pig> normalBody(const char* close) {
        std::shared_ptr<Pig> pg = std::make_shared<Pig>();
        pg->kind = Pig::Normal;
        Tok t = get();
        pg->loc = locOf(t);
        if (t.t == Tok::Word) {
            if (namesPig(t, Pig::Normal)) {
                pg = copyOf(pigOf(t, Pig::Normal));
                if (numberNext()) { changed(*pg); pg->amount = floatExpr(t); }
            } else if (patternWords().count(t.s)) {
                patternParams(t, *pg);
                if (pg->pat.bumpSize >= 0.0) pg->amount = pg->pat.bumpSize;
                accept(",");
                if (numberNext()) pg->amount = floatExpr(t);
            } else {
                unget(t);
            }
        } else {
            unget(t);
        }
        while (true) {
            Tok m = get();
            if (isP(m, close)) { unget(m); break; }
            if (transform(m, pg->xf)) continue;
            if (m.t != Tok::Word) fail(m, "unexpected " + describe(m) + " in a normal");
            if (patternWords().count(m.s)) {
                changed(*pg);
                pg->map.clear();
                patternParams(m, *pg);
                if (pg->pat.bumpSize >= 0.0) pg->amount = pg->pat.bumpSize;
                accept(",");
                if (numberNext()) pg->amount = floatExpr(m);
                continue;
            }
            if (patternModifier(m, *pg)) { changed(*pg); continue; }
            if (m.s == "bump_size") { changed(*pg); pg->amount = floatExpr(m); continue; }
            if (m.s == "normal_map") { changed(*pg); pg->map = mapBody(m.s, Pig::Normal, false); continue; }
            if (m.s == "slope_map") {
                changed(*pg);
                warn(m, "slope_map", "slope_map is approximated by the plain pattern");
                skipBlock();
                continue;
            }
            fail(m, "unknown in a normal: " + describe(m));
        }
        return pg;
    }

    // --- Finishes ------------------------------------------------------------------------
    // How strong a reflection of this colour is; its colour apart.
    static double reflected(const Colour& c, Finish& f) {
        const double hi = std::max({c.c[0], c.c[1], c.c[2]});
        if (hi > 0.0) f.reflTint = c.rgb() / hi;
        return hi;
    }

    std::shared_ptr<Finish> finish() {
        expect("{");
        auto f = std::make_shared<Finish>();
        Tok t = get();
        if (t.t == Tok::Word) {
            Slot s = lookup(t.s);
            if (s && s->t == Value::Finish) *f = *s->as<Finish>();
            else unget(t);
        } else {
            unget(t);
        }
        while (true) {
            Tok m = get();
            if (isP(m, "}")) break;
            if (m.t != Tok::Word) fail(m, "unexpected " + describe(m) + " in a finish");
            const std::string& w = m.s;
            if (w == "ambient") {
                const Colour c = colour();
                f->ambientColor = c.rgb();
                f->ambient = (c.c[0] + c.c[1] + c.c[2]) / 3.0;
                f->ambientSet = true;
            } else if (w == "emission") {
                f->emission = colour().rgb();
            } else if (w == "diffuse") {
                acceptW("albedo");
                f->diffuse = floatExpr(m);
                if (accept(",")) floatExpr(m);
            } else if (w == "brilliance") f->brilliance = floatExpr(m);
            else if (w == "phong") { acceptW("albedo"); f->phong = floatExpr(m); }
            else if (w == "phong_size") f->phongSize = floatExpr(m);
            else if (w == "specular") { acceptW("albedo"); f->specular = floatExpr(m); }
            else if (w == "roughness") f->roughness = floatExpr(m);
            else if (w == "metallic") {
                f->metallic = switchOpt();
            } else if (w == "reflection") {
                Tok b = get();
                if (isP(b, "{")) {
                    bool first = true;
                    while (true) {
                        Tok r = get();
                        if (isP(r, "}")) break;
                        if (isW(r, "fresnel")) { f->reflFresnel = switchOpt(); continue; }
                        if (isW(r, "metallic")) { f->reflMetallic = switchOpt() ? 1.0 : 0.0; continue; }
                        if (isW(r, "falloff")) { f->reflFalloff = floatExpr(r); continue; }
                        if (isW(r, "exponent")) { floatExpr(r); continue; }
                        unget(r);
                        const double av = reflected(colour(), *f);
                        if (first) { f->reflMin = f->reflMax = av; first = false; }
                        else f->reflMax = av;
                        accept(",");
                    }
                } else {
                    unget(b);
                    f->reflMin = f->reflMax = reflected(colour(), *f);
                }
            } else if (w == "reflection_exponent") floatExpr(m);
            else if (w == "crand") f->crand = floatExpr(m);
            else if (w == "conserve_energy") f->conserve = switchOpt();
            else if (w == "reflection_min" || w == "reflection_max") {
                const double v = floatExpr(m);
                (w == "reflection_min" ? f->reflMin : f->reflMax) = v;
            } else if (w == "reflection_type") {
                // MegaPOV: 1 is Fresnel's, all of it unless told otherwise.
                if (floatExpr(m) > 0.5) {
                    f->reflFresnel = true;
                    if (f->reflMax <= 0.0) f->reflMax = 1.0;
                }
            } else if (w == "reflection_falloff" || w == "ior" || w == "caustics" ||
                       w == "fade_distance" || w == "fade_power" || w == "refraction") {
                // Old scenes kept these in the finish.
                const double v = floatExpr(m);
                if (w == "ior") f->oldIor = v;
            }
            else if (w == "irid" || w == "subsurface") skipBlock();
            else fail(m, "unknown in a finish: " + describe(m));
        }
        return f;
    }

    std::shared_ptr<Interior> interior() {
        expect("{");
        auto in = std::make_shared<Interior>();
        Tok t = get();
        if (t.t == Tok::Word) {
            Slot s = lookup(t.s);
            if (s && s->t == Value::Interior) *in = *s->as<Interior>();
            else unget(t);
        } else {
            unget(t);
        }
        while (true) {
            Tok m = get();
            if (isP(m, "}")) break;
            if (isW(m, "ior")) in->ior = floatExpr(m);
            else if (isW(m, "caustics") || isW(m, "dispersion_samples")) floatExpr(m);
            else if (isW(m, "dispersion")) in->dispersion = floatExpr(m);
            else if (isW(m, "fade_distance")) in->fadeDistance = floatExpr(m);
            else if (isW(m, "fade_power")) in->fadePower = floatExpr(m);
            else if (isW(m, "fade_color") || isW(m, "fade_colour")) in->fadeColor = colour().rgb();
            else if (isW(m, "media")) {
                in->media = true;
                warn(m, "media", "media (fog, fire and smoke inside objects) are not carried over");
                skipBlock();
            } else fail(m, "unknown in an interior: " + describe(m));
        }
        return in;
    }

    PMaterial material() {
        expect("{");
        PMaterial mat;
        Tok t = get();
        if (t.t == Tok::Word) {
            Slot s = lookup(t.s);
            if (s && s->t == Value::Material) mat = *s->as<PMaterial>();
            else unget(t);
        } else {
            unget(t);
        }
        Xf xf;
        while (true) {
            Tok m = get();
            if (isP(m, "}")) break;
            if (isW(m, "texture")) { mat.tex = texture(); continue; }
            if (isW(m, "interior")) { mat.interior = interior(); continue; }
            if (isW(m, "interior_texture")) { skipBlock(); continue; }
            if (transform(m, xf)) continue;
            fail(m, "unknown in a material: " + describe(m));
        }
        if (mat.tex && !xf.empty()) {
            auto c = copyOf(mat.tex);
            c->xf.then(xf);
            mat.tex = c;
        }
        return mat;
    }

    // --- Textures ------------------------------------------------------------------------
    PigP texture() {
        expect("{");
        PigP p = textureBody("}");
        expect("}");
        return p;
    }

    std::shared_ptr<Pig> textureBody(const char* close) {
        std::shared_ptr<Pig> tx = std::make_shared<Pig>(*m_defTex);
        tx->name.clear();
        tx->origin.reset();
        tx->kind = Pig::Texture;
        tx->xf = Xf{};
        Tok t = get();
        tx->loc = locOf(t);
        if (t.t == Tok::Word) {
            Slot s = lookup(t.s);
            if (namesPig(t, Pig::Texture)) tx = copyOf(pigOf(t, Pig::Texture));
            else if (s && s->t == Value::Material) tx = copyOf(s->as<PMaterial>()->tex ? s->as<PMaterial>()->tex : m_defTex);
            else if (patternWords().count(t.s)) {
                tx->pigment.reset();
                tx->normal.reset();
                patternParams(t, *tx);
            } else {
                unget(t);
            }
        } else {
            unget(t);
        }
        while (true) {
            Tok m = get();
            if (isP(m, close)) { unget(m); break; }
            if (transform(m, tx->xf)) continue;
            if (m.t != Tok::Word) fail(m, "unexpected " + describe(m) + " in a texture");
            if (m.s == "pigment") {
                changed(*tx);
                // A pigment inside a texture that already has one replaces
                // it -- unless it names no pattern of its own, then it
                // changes it (texture { T pigment { scale 2 } }).
                tx->pigment = pigment();
                continue;
            }
            if (m.s == "normal") { changed(*tx); tx->normal = normal(); continue; }
            if (m.s == "finish") { changed(*tx); tx->finish = finish(); continue; }
            if (patternWords().count(m.s)) {
                changed(*tx);
                tx->pigment.reset();
                tx->normal.reset();
                tx->map.clear();
                patternParams(m, *tx);
                continue;
            }
            if (patternModifier(m, *tx)) { changed(*tx); continue; }
            if (m.s == "texture_map") { changed(*tx); tx->map = mapBody(m.s, Pig::Texture, false); continue; }
            if (m.s == "material_map") {
                warn(m, "material_map", "material_map is taken as its first texture");
                skipBlock();
                continue;
            }
            if (m.s == "quick_color" || m.s == "quick_colour") { colour(); continue; }
            if (Slot s = lookup(m.s); s && s->t == Value::Map) { changed(*tx); tx->map = s->as<Pig>()->map; continue; }
            fail(m, "unknown in a texture: " + describe(m));
        }
        return tx;
    }

    // --- Camera ----------------------------------------------------------------------------
    std::shared_ptr<PCamera> camera() {
        expect("{");
        auto c = std::make_shared<PCamera>();
        Tok first = get();
        c->loc = locOf(first);
        if (first.t == Tok::Word) {
            Slot s = lookup(first.s);
            if (s && s->t == Value::Camera) *c = *s->as<PCamera>();
            else unget(first);
        } else {
            unget(first);
        }
        while (true) {
            Tok m = get();
            if (isP(m, "}")) break;
            if (m.t != Tok::Word) fail(m, "unexpected " + describe(m) + " in the camera");
            const std::string& w = m.s;
            if (w == "location") c->location = vecExpr(m);
            else if (w == "look_at") { c->lookAt = vecExpr(m); c->lookAtSet = true; }
            else if (w == "right") { c->right = vecExpr(m); c->sized = true; }
            else if (w == "up") { c->up = vecExpr(m); c->sized = true; }
            else if (w == "direction") c->direction = vecExpr(m);
            else if (w == "sky") c->sky = vecExpr(m);
            else if (w == "angle") {
                c->angle = floatExpr(m);
                c->angleSet = true;
                if (numberNext()) floatExpr(m);
            } else if (w == "aperture") c->aperture = floatExpr(m);
            else if (w == "focal_point") { c->focalPoint = vecExpr(m); c->focalSet = true; }
            else if (w == "blur_samples") { floatExpr(m); if (accept(",")) floatExpr(m); }
            else if (w == "confidence" || w == "variance") floatExpr(m);
            else if (w == "perspective" || w == "orthographic" || w == "fisheye" || w == "ultra_wide_angle" ||
                     w == "omnimax" || w == "panoramic" || w == "spherical" || w == "cylinder" ||
                     w == "mesh_camera" || w == "stereo") {
                c->type = w;
                if (w == "cylinder") floatExpr(m);
                if (w != "perspective" && w != "orthographic")
                    warn(m, "camera " + w, "a " + w + " camera is taken as a perspective one");
            } else if (w == "normal") { normal(); }
            else if (transform(m, c->xf)) {}
            else fail(m, "unknown in the camera: " + describe(m));
        }
        return c;
    }

    // --- Objects ----------------------------------------------------------------------------
    // Everything after an object's keyword: its block. Null for an object
    // that is left out (and said so).
    PObjP object(const Tok& kw) {
        const std::string& k = kw.s;
        if (k == "object") return objectBlock(kw);
        if (k == "light_source") return lightSource(kw);
        auto o = std::make_shared<PObj>();
        o->kind = k;
        o->loc = locOf(kw);
        expect("{");
        if (k == "union" || k == "merge" || k == "intersection" || k == "difference" || k == "light_group") {
            if (k == "light_group") o->kind = "union";
            csgBody(*o);
            return o;
        }
        if (k == "sphere") {
            o->v = {vecExpr(kw)};
            accept(",");
            o->f = {floatExpr(kw)};
            if (accept(",")) { acceptW("strength"); floatExpr(kw); }
        } else if (k == "box") {
            o->v = {vecExpr(kw)};
            accept(",");
            o->v.push_back(vecExpr(kw));
        } else if (k == "cylinder") {
            o->v = {vecExpr(kw)};
            accept(",");
            o->v.push_back(vecExpr(kw));
            accept(",");
            o->f = {floatExpr(kw)};
            if (accept(",")) { acceptW("strength"); floatExpr(kw); }
        } else if (k == "cone") {
            o->v = {vecExpr(kw)};
            accept(",");
            o->f = {floatExpr(kw)};
            accept(",");
            o->v.push_back(vecExpr(kw));
            accept(",");
            o->f.push_back(floatExpr(kw));
        } else if (k == "torus") {
            o->f = {floatExpr(kw)};
            accept(",");
            o->f.push_back(floatExpr(kw));
        } else if (k == "plane") {
            o->v = {vecExpr(kw)};
            accept(",");
            o->f = {floatExpr(kw)};
        } else if (k == "disc") {
            o->v = {vecExpr(kw)};
            accept(",");
            o->v.push_back(vecExpr(kw));
            accept(",");
            o->f = {floatExpr(kw), 0.0};
            if (accept(",")) o->f[1] = floatExpr(kw);
        } else if (k == "isosurface") {
            isosurface(*o);
        } else if (k == "superellipsoid") {
            const glm::dvec3 en = vecExpr(kw);
            o->f = {en.x, en.y};
        } else if (k == "blob") {
            blob(*o);
        } else if (k == "lathe" || k == "sor" || k == "prism") {
            sweep(*o, kw);
        } else if (k == "sphere_sweep") {
            sphereSweep(*o, kw);
        } else if (k == "mesh" || k == "mesh2") {
            if (k == "mesh") meshBody(*o);
            else mesh2Body(*o, kw);
            o->kind = "mesh";
        } else if (k == "triangle" || k == "smooth_triangle") {
            const bool smooth = k == "smooth_triangle";
            if (triangle(*o, smooth, kw)) o->triNormals = o->tris;
            else o->normals.clear();
            o->triTex.push_back(-1);
            o->kind = "mesh";
        } else if (k == "polygon") {
            polygon(*o, kw);
            o->kind = "mesh";
        } else if (k == "height_field") {
            heightField(*o, kw);
        } else if (k == "bicubic_patch") {
            bicubic(*o, kw);
            o->kind = "mesh";
        } else if (k == "quadric") {
            const glm::dvec3 a = vecExpr(kw);
            accept(",");
            const glm::dvec3 b = vecExpr(kw);
            accept(",");
            const glm::dvec3 c = vecExpr(kw);
            accept(",");
            const double j = floatExpr(kw);
            o->f = {a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z, j};
        } else if (k == "poly" || k == "cubic" || k == "quartic") {
            int order = k == "cubic" ? 3 : 4;
            if (k == "poly") { order = static_cast<int>(floatExpr(kw)); accept(","); }
            if (order < 2 || order > 15) fail(kw, "a poly of order " + std::to_string(order));
            const int n = (order + 1) * (order + 2) * (order + 3) / 6;
            o->f = numbers(n);
            o->kind = "poly";
            o->order = order;
        } else if (k == "text") {
            Tok type = get();
            if (isW(type, "ttf") || isW(type, "internal")) {
                const Value font = expression();
                if (font.t == Value::Str) {
                    const fs::path found = findFile(font.s, kw);
                    if (found.empty()) warn(kw, "font " + font.s, "cannot find the font \"" + font.s + "\"");
                    o->file = found.string();
                }
            } else unget(type);
            const Value str = expression();
            if (str.t != Value::Str) fail(kw, "text wants its words in quotes");
            o->text = str.s;
            o->f = {floatExpr(kw)};
            accept(",");
            o->v = {vecExpr(kw)};
        } else if (k == "parametric") {
            for (int i = 0; i < 3; ++i) {
                Tok t = get();
                if (isP(t, ",")) t = get();
                if (!isW(t, "function")) fail(t, "parametric wants three functions");
                Tok n = peek();
                if (names(n, Value::Func)) { get(); o->functions.push_back(lookup(n.s)->as<PFunc>()); }
                else o->functions.push_back(function());
            }
            accept(",");
            const Value a = expression();
            accept(",");
            const Value b = expression();
            o->f = {a.v[0], a.v[1], b.v[0], b.v[1]};
            while (true) {
                Tok t = get();
                if (isW(t, "contained_by")) { skipBlock(); continue; }
                if (isW(t, "max_gradient") || isW(t, "accuracy")) { floatExpr(t); continue; }
                if (isW(t, "precompute")) {
                    floatExpr(t);
                    while (acceptOp(",")) if (!(acceptW("x") || acceptW("y") || acceptW("z"))) floatExpr(t);
                    continue;
                }
                unget(t);
                break;
            }
            tessellate(*o, kw);
            o->kind = "mesh";
        } else {
            // julia_fractal, ovus, lemon, polynomial
            warn(kw, "obj " + k, "a " + k + " is left out: Strahl has no " + k + " yet");
            int depth = 1;
            while (depth > 0) {
                Tok x = get();
                if (x.t == Tok::End) fail(kw, k + " { is never closed");
                if (isP(x, "{")) ++depth;
                if (isP(x, "}")) --depth;
            }
            return nullptr;
        }
        modifiers(*o, "}");
        expect("}");
        return o;
    }

    // <a, b, ...>: more numbers than a vector may have.
    std::vector<double> numbers(int n) {
        expect("<");
        std::vector<double> v;
        for (int i = 0; i < n; ++i) {
            if (i) accept(",");
            Tok at = peek();
            v.push_back(floatExpr(at));
        }
        expect(">");
        return v;
    }

    // A parametric surface as a mesh: its functions are worked out here.
    void tessellate(PObj& o, const Tok& kw) {
        constexpr int n = 96;
        for (int j = 0; j <= n; ++j)
            for (int i = 0; i <= n; ++i) {
                const double u = o.f[0] + (o.f[2] - o.f[0]) * i / n, v = o.f[1] + (o.f[3] - o.f[1]) * j / n;
                const std::vector<double> at{u, v, 0.0};
                glm::dvec3 p(0.0);
                for (int k = 0; k < 3; ++k) p[k] = evalF(o.functions[static_cast<std::size_t>(k)], at, kw);
                o.verts.push_back(p);
                o.uvs.emplace_back(static_cast<double>(i) / n, static_cast<double>(j) / n);
            }
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                const int a = j * (n + 1) + i;
                o.tris.emplace_back(a, a + 1, a + n + 2);
                o.tris.emplace_back(a, a + n + 2, a + n + 1);
                o.triTex.push_back(-1);
                o.triTex.push_back(-1);
            }
        o.smooth = true;
    }

    // A call of a macro that an include file that was not found would have
    // declared: where an object may stand, it stands for nothing.
    bool callOfMissing(const Tok& t) {
        if (m_missing.empty() || t.t != Tok::Word || lookup(t.s)) return false;
        const Tok p = get();
        unget(p);
        if (!isP(p, "(")) return false;
        warn(t, "missing macro " + t.s, "nothing declares the macro " + t.s + "( ) (an include file is missing): left out");
        skipParens();
        return true;
    }

    void csgBody(PObj& o) {
        while (true) {
            Tok t = get();
            if (isP(t, "}")) break;
            if (t.t == Tok::Word && objectWords().count(t.s)) {
                if (PObjP c = object(t)) o.children.push_back(c);
                continue;
            }
            if (callOfMissing(t)) continue;
            unget(t);
            if (!modifier(o, t)) fail(t, "unexpected " + describe(t) + " in a " + o.kind);
        }
    }

    PObjP objectBlock(const Tok& kw) {
        expect("{");
        PObjP o;
        Tok t = get();
        if (t.t == Tok::Word) {
            if (names(t, Value::Obj)) {
                const Slot s = resolve(t);
                if (!s || s->t != Value::Obj) fail(t, t.s + " holds no object here");
                o = std::make_shared<PObj>();
                o->kind = "ref";
                o->base = s->as<PObj>();
                o->loc = locOf(kw);
                if (!o->base) o.reset();
            } else if (objectWords().count(t.s)) {
                o = object(t);
            } else {
                static const std::unordered_set<std::string> mods = {
                    "translate", "rotate", "scale", "matrix", "transform", "texture", "pigment", "normal", "finish",
                    "interior", "material", "no_shadow", "no_image", "no_reflection", "inverse", "hollow",
                    "bounded_by", "clipped_by", "photons", "double_illuminate", "sturm", "open"};
                if (!lookup(t.s) && !mods.count(t.s)) {
                    if (m_missing.empty()) fail(t, "unknown identifier '" + t.s + "'");
                    warn(t, "missing object " + t.s, "nothing declares '" + t.s + "' (an include file is missing): it is left out");
                } else if (lookup(t.s) && !mods.count(t.s))
                    fail(t, t.s + " is a " + std::string(typeWord(*lookup(t.s))) + ", not an object");
                if (lookup(t.s) || mods.count(t.s)) unget(t);
            }
        } else {
            unget(t);
        }
        if (!o) {
            // object { } around nothing (a left-out object): its modifiers
            // still have to be read.
            PObj dummy;
            dummy.kind = "union";
            modifiers(dummy, "}");
            expect("}");
            return nullptr;
        }
        modifiers(*o, "}");
        expect("}");
        return o;
    }

    void modifiers(PObj& o, const char* close) {
        while (true) {
            Tok t = get();
            if (isP(t, close)) { unget(t); return; }
            unget(t);
            if (!modifier(o, t)) fail(t, "unexpected " + describe(t) + " in a " + (o.kind == "ref" ? "object" : o.kind));
        }
    }

    // The texture an object's pigment { } / finish { } / normal { } change.
    std::shared_ptr<Pig> currentTexture(PObj& o) {
        if (o.textures.empty()) {
            auto t = std::make_shared<Pig>(*m_defTex);
            t->name.clear();
            t->origin.reset();
            t->xf = Xf{};
            o.textures.push_back({t, o.xf.m});
            return t;
        }
        auto t = std::make_shared<Pig>(*o.textures.back().tex);
        t->name.clear();
        t->origin.reset();
        o.textures.back().tex = t;
        // Of a layered one, the top layer.
        while (!t->layers.empty()) {
            auto top = std::make_shared<Pig>(*t->layers.back());
            top->name.clear();
            top->origin.reset();
            t->layers.back() = top;
            t = top;
        }
        return t;
    }

    bool modifier(PObj& o, const Tok& peeked) {
        (void)peeked;
        Tok t = get();
        if (t.t != Tok::Word) { unget(t); return false; }
        const std::string& w = t.s;
        if (transform(t, o.xf)) return true;
        if (w == "texture") {
            PigP tx = texture();
            o.textures.push_back({tx, o.xf.m});
            return true;
        }
        if (w == "pigment") { auto tx = currentTexture(o); tx->pigment = pigment(); return true; }
        if (w == "normal") { auto tx = currentTexture(o); tx->normal = normal(); return true; }
        if (w == "finish") { auto tx = currentTexture(o); tx->finish = finish(); return true; }
        if (w == "interior") { o.interior = interior(); return true; }
        if (w == "material") {
            const PMaterial m = material();
            if (m.tex) o.textures.push_back({m.tex, o.xf.m});
            if (m.interior) o.interior = m.interior;
            return true;
        }
        if (w == "inverse") { o.inverse = !o.inverse; return true; }
        if (w == "no_shadow") { o.noShadow = true; return true; }
        if (w == "no_image") { o.noImage = true; return true; }
        if (w == "no_reflection") { o.noReflection = true; return true; }
        if (w == "open") { o.open = true; return true; }
        if (w == "hollow" || w == "sturm" || w == "double_illuminate" || w == "no_radiosity" ||
            w == "split_union" || w == "cutaway_textures" || w == "uv_mapping" || w == "hierarchy" ||
            w == "smooth") {
            Tok n = peek();
            if (n.t == Tok::Num || isW(n, "on") || isW(n, "off") || isW(n, "true") || isW(n, "false") ||
                isW(n, "yes") || isW(n, "no")) get();
            if (w == "smooth") o.smooth = true;
            return true;
        }
        if (w == "bounded_by") {
            expect("{");
            while (true) {
                Tok x = get();
                if (isP(x, "}")) break;
                if (isW(x, "clipped_by")) continue;
                if (x.t == Tok::Word && objectWords().count(x.s)) {
                    if (PObjP c = object(x)) o.bound.push_back(c);
                    continue;
                }
                fail(x, "bounded_by holds objects");
            }
            return true;
        }
        if (w == "clipped_by") {
            expect("{");
            while (true) {
                Tok x = get();
                if (isP(x, "}")) break;
                if (isW(x, "bounded_by")) {
                    for (const PObjP& c : o.bound) { o.clip.push_back(c); o.clipBefore.push_back(o.xf.m); }
                    continue;
                }
                if (x.t == Tok::Word && objectWords().count(x.s)) {
                    if (PObjP c = object(x)) { o.clip.push_back(c); o.clipBefore.push_back(o.xf.m); }
                    continue;
                }
                fail(x, "clipped_by holds objects");
            }
            return true;
        }
        if (w == "photons" || w == "radiosity" || w == "interior_texture" || w == "subsurface") {
            if (w == "interior_texture") warn(t, "interior_texture", "interior_texture is left out");
            skipBlock();
            return true;
        }
        if (w == "inside_vector") { vecExpr(t); return true; }
        unget(t);
        return false;
    }

    void isosurface(PObj& o) {
        o.v = {glm::dvec3(-1.0), glm::dvec3(1.0)};
        o.f = {0.0, 1.1, 0.001};   // threshold, max_gradient, accuracy
        while (true) {
            Tok t = get();
            if (isP(t, "}")) { unget(t); return; }
            if (isW(t, "function")) {
                Tok n = peek();
                if (n.t == Tok::Word) {
                    Slot s = lookup(n.s);
                    if (s && s->t == Value::Func) { get(); o.function = s->as<PFunc>(); continue; }
                }
                o.function = function();
                continue;
            }
            if (isW(t, "contained_by")) {
                expect("{");
                Tok k = get();
                if (isW(k, "box")) {
                    expect("{");
                    const glm::dvec3 a = vecExpr(k);
                    accept(",");
                    const glm::dvec3 b = vecExpr(k);
                    expect("}");
                    o.v = {glm::min(a, b), glm::max(a, b)};
                } else if (isW(k, "sphere")) {
                    expect("{");
                    const glm::dvec3 c = vecExpr(k);
                    accept(",");
                    const double r = floatExpr(k);
                    expect("}");
                    o.v = {c - glm::dvec3(r), c + glm::dvec3(r)};
                    o.sphereBound = true;
                } else fail(k, "contained_by holds a box or a sphere");
                expect("}");
                continue;
            }
            if (isW(t, "threshold")) { o.f[0] = floatExpr(t); continue; }
            if (isW(t, "max_gradient")) { o.f[1] = floatExpr(t); o.maxGradientSet = true; continue; }
            if (isW(t, "accuracy")) { o.f[2] = floatExpr(t); o.accuracySet = true; continue; }
            if (isW(t, "evaluate")) { floatExpr(t); accept(","); floatExpr(t); accept(","); floatExpr(t); continue; }
            if (isW(t, "max_trace")) { floatExpr(t); continue; }
            if (isW(t, "all_intersections")) continue;
            if (isW(t, "open")) { o.open = true; continue; }
            unget(t);
            if (!modifier(o, t)) fail(t, "unexpected " + describe(t) + " in an isosurface");
        }
    }

    void blob(PObj& o) {
        o.f = {1.0};   // threshold
        while (true) {
            Tok t = get();
            if (isP(t, "}")) { unget(t); return; }
            if (isW(t, "threshold")) { o.f[0] = floatExpr(t); continue; }
            if (isW(t, "sphere") || isW(t, "cylinder") || isW(t, "component")) {
                BlobPart b;
                if (isW(t, "component")) {
                    b.strength = floatExpr(t);
                    accept(",");
                    b.radius = floatExpr(t);
                    accept(",");
                    b.a = vecExpr(t);
                    o.blob.push_back(b);
                    continue;
                }
                expect("{");
                b.cylinder = isW(t, "cylinder");
                b.a = vecExpr(t);
                accept(",");
                if (b.cylinder) { b.b = vecExpr(t); accept(","); }
                b.radius = floatExpr(t);
                accept(",");
                acceptW("strength");
                b.strength = floatExpr(t);
                PObj mods;
                mods.kind = "blob component";
                modifiers(mods, "}");
                expect("}");
                b.xf = mods.xf;
                if (!mods.textures.empty()) b.texture = mods.textures.back().tex;
                o.blob.push_back(b);
                continue;
            }
            if (isW(t, "hierarchy") || isW(t, "sturm")) {
                Tok n = peek();
                if (n.t == Tok::Num || isW(n, "on") || isW(n, "off")) get();
                continue;
            }
            unget(t);
            if (!modifier(o, t)) fail(t, "unexpected " + describe(t) + " in a blob");
        }
    }

    void sweep(PObj& o, const Tok& kw) {
        o.spline = "linear_spline";
        o.sweep = "linear_sweep";
        while (true) {
            Tok t = get();
            if (t.t == Tok::Word && (t.s == "linear_spline" || t.s == "quadratic_spline" || t.s == "cubic_spline" ||
                                     t.s == "bezier_spline")) { o.spline = t.s; continue; }
            if (t.t == Tok::Word && (t.s == "linear_sweep" || t.s == "conic_sweep")) { o.sweep = t.s; continue; }
            unget(t);
            break;
        }
        if (o.kind == "prism") {
            const double h1 = floatExpr(kw);
            accept(",");
            const double h2 = floatExpr(kw);
            accept(",");
            o.f = {h1, h2};
        }
        const int n = static_cast<int>(floatExpr(kw));
        if (n < 2 || n > 100000) fail(kw, "a " + o.kind + " of " + std::to_string(n) + " points");
        for (int i = 0; i < n; ++i) {
            accept(",");
            const glm::dvec3 p = vecExpr(kw);
            o.pts.push_back(p);
        }
    }

    void sphereSweep(PObj& o, const Tok& kw) {
        Tok t = get();
        if (t.t != Tok::Word) fail(t, "sphere_sweep wants linear_spline, b_spline or cubic_spline");
        o.spline = t.s;
        const int n = static_cast<int>(floatExpr(kw));
        for (int i = 0; i < n; ++i) {
            accept(",");
            const glm::dvec3 c = vecExpr(kw);
            accept(",");
            const double r = floatExpr(kw);
            o.pts.push_back(c);
            o.radii.push_back(r);
        }
        if (acceptW("tolerance")) floatExpr(kw);
    }

    // One triangle into o: three vertices of its own and their normals (the
    // face's for a flat one). Returns whether it was smooth.
    bool triangle(PObj& o, bool smooth, const Tok& kw) {
        const int base = static_cast<int>(o.verts.size());
        glm::dvec3 n[3];
        for (int i = 0; i < 3; ++i) {
            if (i) accept(",");
            o.verts.push_back(vecExpr(kw));
            if (smooth) { accept(","); n[i] = vecExpr(kw); }
        }
        if (!smooth) {
            const glm::dvec3* v = &o.verts[static_cast<std::size_t>(base)];
            n[0] = n[1] = n[2] = glm::cross(v[1] - v[0], v[2] - v[0]);
        }
        for (const glm::dvec3& x : n) o.normals.push_back(x);
        o.tris.emplace_back(base, base + 1, base + 2);
        if (acceptW("uv_vectors")) {
            for (int i = 0; i < 3; ++i) { if (i) accept(","); const Value v = expression(); o.uvs.emplace_back(v.v[0], v.v[1]); }
        }
        return smooth;
    }

    void meshBody(PObj& o) {
        bool anySmooth = false;
        while (true) {
            Tok t = get();
            if (isW(t, "triangle") || isW(t, "smooth_triangle")) {
                expect("{");
                anySmooth = triangle(o, isW(t, "smooth_triangle"), t) || anySmooth;
                int tex = -1;
                while (true) {
                    Tok m = get();
                    if (isP(m, "}")) break;
                    if (isW(m, "texture")) {
                        o.texList.push_back(texture());
                        tex = static_cast<int>(o.texList.size() - 1);
                        continue;
                    }
                    fail(m, "unexpected " + describe(m) + " in a triangle");
                }
                o.triTex.push_back(tex);
                continue;
            }
            unget(t);
            break;
        }
        if (anySmooth) o.triNormals = o.tris;
        else o.normals.clear();
    }

    void mesh2Body(PObj& o, const Tok& kw) {
        std::vector<glm::dvec3> uvs;
        while (true) {
            Tok t = get();
            if (t.t != Tok::Word) { unget(t); break; }
            const std::string w = t.s;
            if (w == "vertex_vectors" || w == "normal_vectors" || w == "uv_vectors") {
                expect("{");
                const int n = static_cast<int>(floatExpr(t));
                for (int i = 0; i < n; ++i) {
                    accept(",");
                    const Value v = expression();
                    if (w == "vertex_vectors") o.verts.push_back(v.v3());
                    else if (w == "normal_vectors") o.normals.push_back(v.v3());
                    else o.uvs.emplace_back(v.v[0], v.v[1]);
                }
                accept(",");
                expect("}");
                continue;
            }
            if (w == "texture_list") {
                expect("{");
                const int n = static_cast<int>(floatExpr(t));
                for (int i = 0; i < n; ++i) {
                    accept(",");
                    Tok x = get();
                    if (!isW(x, "texture")) fail(x, "texture_list holds textures");
                    o.texList.push_back(texture());
                }
                expect("}");
                continue;
            }
            if (w == "face_indices" || w == "normal_indices" || w == "uv_indices") {
                expect("{");
                const int n = static_cast<int>(floatExpr(t));
                for (int i = 0; i < n; ++i) {
                    accept(",");
                    const glm::dvec3 v = vecExpr(t);
                    const glm::ivec3 f(static_cast<int>(v.x), static_cast<int>(v.y), static_cast<int>(v.z));
                    if (w == "face_indices") {
                        o.tris.push_back(f);
                        int tex = -1;
                        Tok c = get();
                        if (isP(c, ",")) {
                            Tok n2 = peek();
                            if (n2.t == Tok::Num || (n2.t == Tok::Word && lookup(n2.s) && lookup(n2.s)->t == Value::Num)) {
                                tex = static_cast<int>(floatExpr(t));
                                Tok c2 = get();
                                if (isP(c2, ",")) {
                                    Tok n3 = peek();
                                    if (n3.t == Tok::Num) { floatExpr(t); accept(","); floatExpr(t); }
                                    else unget(c2);
                                } else unget(c2);
                            } else {
                                unget(c);
                            }
                        } else {
                            unget(c);
                        }
                        o.triTex.push_back(tex);
                    } else if (w == "normal_indices") o.triNormals.push_back(f);
                    else o.triUvs.push_back(f);
                }
                accept(",");
                expect("}");
                continue;
            }
            unget(t);
            break;
        }
        if (o.verts.empty()) fail(kw, "a mesh2 without vertex_vectors");
        if (o.triNormals.empty() && !o.normals.empty() && o.normals.size() == o.verts.size()) o.triNormals = o.tris;
        (void)uvs;
    }

    void polygon(PObj& o, const Tok& kw) {
        const int n = static_cast<int>(floatExpr(kw));
        std::vector<glm::dvec3> pts;
        for (int i = 0; i < n; ++i) {
            accept(",");
            const Value v = expression();
            pts.push_back(v.n == 2 ? glm::dvec3(v.v[0], v.v[1], 0.0) : v.v3());
        }
        // Sub-polygons close when a point repeats their first.
        std::size_t start = 0;
        while (start + 2 < pts.size()) {
            std::size_t j = start + 3;
            while (j < pts.size() && glm::length(pts[j] - pts[start]) > 1e-9) ++j;
            std::vector<glm::dvec3> ring(pts.begin() + static_cast<std::ptrdiff_t>(start),
                                         pts.begin() + static_cast<std::ptrdiff_t>(std::min(j, pts.size())));
            triangulate(ring, o);
            start = j + 1;
        }
    }

    // Ear clipping of a planar ring into o's triangles.
    static void triangulate(const std::vector<glm::dvec3>& ring, PObj& o) {
        if (ring.size() < 3) return;
        glm::dvec3 nrm(0.0);
        for (std::size_t i = 0; i < ring.size(); ++i)
            nrm += glm::cross(ring[i], ring[(i + 1) % ring.size()]);
        if (glm::length(nrm) < 1e-15) return;
        nrm = glm::normalize(nrm);
        const int base = static_cast<int>(o.verts.size());
        for (const glm::dvec3& p : ring) o.verts.push_back(p);
        std::vector<int> idx(ring.size());
        for (std::size_t i = 0; i < ring.size(); ++i) idx[i] = static_cast<int>(i);
        int guard = 0;
        while (idx.size() > 3 && guard++ < 100000) {
            bool cut = false;
            for (std::size_t i = 0; i < idx.size(); ++i) {
                const std::size_t a = (i + idx.size() - 1) % idx.size(), c = (i + 1) % idx.size();
                const glm::dvec3 A = ring[static_cast<std::size_t>(idx[a])], B = ring[static_cast<std::size_t>(idx[i])],
                                 C = ring[static_cast<std::size_t>(idx[c])];
                if (glm::dot(glm::cross(B - A, C - B), nrm) <= 0) continue;
                bool inside = false;
                for (std::size_t j = 0; j < idx.size() && !inside; ++j) {
                    if (j == a || j == i || j == c) continue;
                    const glm::dvec3 P = ring[static_cast<std::size_t>(idx[j])];
                    const double s1 = glm::dot(glm::cross(B - A, P - A), nrm), s2 = glm::dot(glm::cross(C - B, P - B), nrm),
                                 s3 = glm::dot(glm::cross(A - C, P - C), nrm);
                    inside = s1 > 0 && s2 > 0 && s3 > 0;
                }
                if (inside) continue;
                o.tris.emplace_back(base + idx[a], base + idx[i], base + idx[c]);
                o.triTex.push_back(-1);
                idx.erase(idx.begin() + static_cast<std::ptrdiff_t>(i));
                cut = true;
                break;
            }
            if (!cut) break;
        }
        if (idx.size() >= 3) {
            for (std::size_t i = 1; i + 1 < idx.size(); ++i) {
                o.tris.emplace_back(base + idx[0], base + idx[i], base + idx[i + 1]);
                o.triTex.push_back(-1);
            }
        }
    }

    void heightField(PObj& o, const Tok& kw) {
        Tok k = get();
        static const std::unordered_set<std::string> types = {"gif", "tga", "iff", "ppm", "pgm", "png", "jpeg",
                                                              "tiff", "sys", "exr", "hdr", "bmp", "pot"};
        if (isW(k, "function")) {
            o.resX = std::max(2, static_cast<int>(floatExpr(k)));
            accept(",");
            o.resY = std::max(2, static_cast<int>(floatExpr(k)));
            o.function = function();
        } else {
            if (!(k.t == Tok::Word && types.count(k.s))) unget(k);
            const Value file = expression();
            if (file.t != Value::Str) fail(kw, "height_field wants a file name");
            const fs::path p = findFile(file.s, kw);
            if (p.empty()) fail(kw, "cannot find the height field \"" + file.s + "\"");
            o.file = p.string();
        }
        o.f = {0.0, 0.0};   // water_level, smooth
        while (true) {
            Tok t = get();
            if (isW(t, "water_level")) { o.f[0] = floatExpr(t); continue; }
            if (isW(t, "smooth")) { o.f[1] = 1.0; continue; }
            if (isW(t, "hierarchy")) { Tok n = peek(); if (n.t == Tok::Num || isW(n, "on") || isW(n, "off")) get(); continue; }
            if (isW(t, "gamma") || isW(t, "premultiplied")) { floatExpr(t); continue; }
            unget(t);
            break;
        }
    }

    void bicubic(PObj& o, const Tok& kw) {
        int usteps = 3, vsteps = 3;
        std::vector<glm::dvec3> cp;
        while (true) {
            Tok t = get();
            if (isW(t, "type")) { floatExpr(t); continue; }
            if (isW(t, "flatness")) { floatExpr(t); continue; }
            if (isW(t, "u_steps")) { usteps = static_cast<int>(floatExpr(t)); continue; }
            if (isW(t, "v_steps")) { vsteps = static_cast<int>(floatExpr(t)); continue; }
            if (isW(t, "accuracy")) { floatExpr(t); continue; }
            unget(t);
            break;
        }
        for (int i = 0; i < 16; ++i) {
            accept(",");
            cp.push_back(vecExpr(kw));
        }
        const int nu = 1 << std::clamp(usteps, 1, 6), nv = 1 << std::clamp(vsteps, 1, 6);
        const auto bern = [](int i, double t) {
            const double s = 1 - t;
            return i == 0 ? s * s * s : i == 1 ? 3 * t * s * s : i == 2 ? 3 * t * t * s : t * t * t;
        };
        const int base = static_cast<int>(o.verts.size());
        for (int j = 0; j <= nv; ++j)
            for (int i = 0; i <= nu; ++i) {
                const double u = static_cast<double>(i) / nu, v = static_cast<double>(j) / nv;
                glm::dvec3 p(0.0);
                for (int a = 0; a < 4; ++a)
                    for (int b = 0; b < 4; ++b) p += cp[static_cast<std::size_t>(a * 4 + b)] * bern(a, v) * bern(b, u);
                o.verts.push_back(p);
                o.uvs.emplace_back(u, v);
            }
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i) {
                const int a = base + j * (nu + 1) + i;
                o.tris.emplace_back(a, a + 1, a + nu + 2);
                o.tris.emplace_back(a, a + nu + 2, a + nu + 1);
                o.triTex.push_back(-1);
                o.triTex.push_back(-1);
            }
        o.smooth = true;
    }

    PObjP lightSource(const Tok& kw) {
        expect("{");
        auto o = std::make_shared<PObj>();
        o->kind = "light_source";
        o->loc = locOf(kw);
        PObjP looks;
        Tok first = get();
        if (first.t == Tok::Word) {
            Slot s = lookup(first.s);
            if (s && s->t == Value::Obj && s->as<PObj>() && s->as<PObj>()->kind == "light_source") {
                *o = *s->as<PObj>();
                o->name.clear();
            } else {
                unget(first);
                o->v = {vecExpr(kw)};
                accept(",");
                o->color = colour().rgb();
            }
        } else {
            unget(first);
            o->v = {vecExpr(kw)};
            accept(",");
            o->color = colour().rgb();
        }
        while (true) {
            Tok t = get();
            if (isP(t, "}")) break;
            if (t.t != Tok::Word) fail(t, "unexpected " + describe(t) + " in a light_source");
            const std::string& w = t.s;
            if (w == "spotlight") o->spot = true;
            else if (w == "cylinder") { o->spot = true; o->cylinderLight = true; }
            else if (w == "parallel") o->parallel = true;
            else if (w == "point_at") o->pointAt = vecExpr(t);
            else if (w == "radius") o->spotRadius = floatExpr(t);
            else if (w == "falloff") o->falloff = floatExpr(t);
            else if (w == "tightness") o->tightness = floatExpr(t);
            else if (w == "area_light") {
                o->area = true;
                o->area1 = vecExpr(t);
                accept(",");
                o->area2 = vecExpr(t);
                accept(",");
                floatExpr(t);
                accept(",");
                floatExpr(t);
            } else if (w == "adaptive" || w == "jitter" || w == "circular" || w == "orient" ||
                       w == "area_illumination" || w == "media_interaction" || w == "media_attenuation") {
                if (w == "adaptive") floatExpr(t);
                else if (numberNext()) floatExpr(t);
            } else if (w == "fade_distance") o->fadeDistance = floatExpr(t);
            else if (w == "fade_power") o->fadePower = floatExpr(t);
            else if (w == "shadowless") o->shadowless = true;
            else if (w == "looks_like") {
                expect("{");
                const Tok k = get();
                looks = k.t == Tok::Word && objectWords().count(k.s) ? object(k) : nullptr;
                if (!looks) {
                    unget(k);
                    looks = std::make_shared<PObj>();
                    looks->kind = "union";
                    csgBody(*looks);
                } else {
                    expect("}");
                }
            } else if (w == "projected_through") {
                warn(t, w, w + " { } is left out");
                skipBlock();
            } else if (w == "photons") skipBlock();
            else if (w == "color" || w == "colour" || isColourWord(w)) { unget(t); o->color = colour().rgb(); }
            else if (transform(t, o->xf)) {}
            else fail(t, "unknown in a light_source: " + describe(t));
        }
        if (looks) {
            // What the lamp looks like: stands where it does, and is no
            // obstacle to its light.
            auto at = std::make_shared<PObj>();
            at->kind = "ref";
            at->base = looks;
            at->noShadow = true;
            at->loc = o->loc;
            XfOp move;
            move.kind = XfOp::Translate;
            move.v = o->v[0];
            at->xf.push(move);
            for (const XfOp& op : o->xf.ops) at->xf.push(op);
            auto both = std::make_shared<PObj>();
            both->kind = "union";
            both->loc = o->loc;
            both->children = {o, at};
            return both;
        }
        return o;
    }

    // --- Top-level statements --------------------------------------------------------------
    void statement(const Tok& t) {
        if (isP(t, ";")) return;
        if (t.t != Tok::Word) fail(t, "unexpected " + describe(t));
        const std::string& w = t.s;
        if (objectWords().count(w)) {
            if (PObjP o = object(t)) m_sc.items.push_back(o);
            return;
        }
        if (w == "camera") {
            m_sc.camera = camera();
            return;
        }
        if (w == "global_settings") { globalSettings(); return; }
        if (w == "background") {
            expect("{");
            m_sc.background = colour();
            m_sc.backgroundSet = true;
            expect("}");
            return;
        }
        if (w == "sky_sphere") {
            const SkyValue sky = skySphere();
            m_sc.skySphere = sky.pigments;
            m_sc.skyXf = sky.xf;
            return;
        }
        if (w == "fog") { fog(); return; }
        if (w == "rainbow" || w == "media" || w == "photons" || w == "radiosity") {
            warn(t, w, w + " { } is left out");
            skipBlock();
            return;
        }
        if (w == "post_process") {
            warn(t, w, w + " { } (MegaPOV) is left out");
            skipBlock();
            return;
        }
        if (Slot s = lookup(w)) fail(t, "a " + std::string(typeWord(*s)) + " (" + w + ") on its own: put it in object { }");
        if (callOfMissing(t)) return;
        unknown(t, "unknown word '" + w + "'");
    }

    SkyValue skySphere() {
        expect("{");
        SkyValue sky;
        while (true) {
            Tok m = get();
            if (isP(m, "}")) break;
            if (names(m, Value::Sky)) {
                sky = *resolve(m)->as<SkyValue>();
                continue;
            }
            if (isW(m, "pigment")) { sky.pigments.push_back(pigment()); continue; }
            if (isW(m, "emission")) { colour(); continue; }
            if (transform(m, sky.xf)) continue;
            if (names(m, Value::Other)) continue;
            fail(m, "unknown in sky_sphere: " + describe(m));
        }
        return sky;
    }

    void globalSettings() {
        expect("{");
        while (true) {
            Tok t = get();
            if (isP(t, "}")) break;
            if (t.t != Tok::Word) fail(t, "unexpected " + describe(t) + " in global_settings");
            const std::string& w = t.s;
            if (w == "assumed_gamma") m_sc.assumedGamma = floatExpr(t);
            else if (w == "max_trace_level") m_sc.maxTraceLevel = static_cast<int>(floatExpr(t));
            else if (w == "ambient_light") m_sc.ambientLight = colour().rgb();
            else if (w == "radiosity") { m_sc.radiosity = true; skipBlock(); }
            else if (w == "photons" || w == "subsurface" || w == "mm_per_unit") {
                if (w == "mm_per_unit") floatExpr(t); else skipBlock();
            } else if (w == "charset") get();
            else if (w == "adc_bailout" || w == "irid_wavelength" || w == "max_intersections" ||
                     w == "number_of_waves" || w == "noise_generator" || w == "hf_gray_16") {
                if (w == "irid_wavelength") colour();
                else if (w == "hf_gray_16") { if (numberNext()) floatExpr(t); }
                else floatExpr(t);
            } else fail(t, "unknown in global_settings: " + describe(t));
        }
    }

    void fog() {
        expect("{");
        m_sc.fog = true;
        while (true) {
            Tok t = get();
            if (isP(t, "}")) break;
            if (names(t, Value::Other)) continue;
            if (isW(t, "distance")) m_sc.fogDistance = floatExpr(t);
            else if (isW(t, "fog_type")) m_sc.fogType = static_cast<int>(floatExpr(t));
            else if (isW(t, "fog_offset")) m_sc.fogOffset = floatExpr(t);
            else if (isW(t, "fog_alt")) m_sc.fogAlt = floatExpr(t);
            else if (isW(t, "turbulence")) vecExpr(t);
            else if (isW(t, "turb_depth") || isW(t, "omega") || isW(t, "lambda") || isW(t, "octaves")) floatExpr(t);
            else if (isW(t, "up")) vecExpr(t);
            else if (isColourWord(t.s)) { unget(t); m_sc.fogColor = colour(); }
            else {
                Xf x;
                if (transform(t, x)) continue;
                unget(t);
                m_sc.fogColor = colour();
            }
        }
    }
};

} // namespace

// --- How big an object is --------------------------------------------------------

bool bounds(const PObj& o, glm::dvec3& lo, glm::dvec3& hi) {
    lo = glm::dvec3(1e30);
    hi = glm::dvec3(-1e30);
    const auto add = [&](const glm::dvec3& p) { lo = glm::min(lo, p); hi = glm::max(hi, p); };
    const auto ball = [&](const glm::dvec3& c, double r) { add(c - glm::dvec3(std::fabs(r))); add(c + glm::dvec3(std::fabs(r))); };
    bool ok = true;
    const std::string& k = o.kind;
    if (k == "sphere") ball(o.v[0], o.f[0]);
    else if (k == "box" || k == "isosurface") { add(o.v[0]); add(o.v[1]); }
    else if (k == "cylinder") { ball(o.v[0], o.f[0]); ball(o.v[1], o.f[0]); }
    else if (k == "cone") { ball(o.v[0], o.f[0]); ball(o.v[1], o.f[1]); }
    else if (k == "torus") {
        add(glm::dvec3(-o.f[0] - o.f[1], -o.f[1], -o.f[0] - o.f[1]));
        add(glm::dvec3(o.f[0] + o.f[1], o.f[1], o.f[0] + o.f[1]));
    }
    else if (k == "disc") ball(o.v[0], o.f[0]);
    else if (k == "superellipsoid") ball(glm::dvec3(0.0), 1.0);
    else if (k == "blob") {
        for (const BlobPart& b : o.blob) {
            glm::dvec3 l = b.a - glm::dvec3(b.radius), h = b.a + glm::dvec3(b.radius);
            if (b.cylinder) { l = glm::min(l, b.b - glm::dvec3(b.radius)); h = glm::max(h, b.b + glm::dvec3(b.radius)); }
            for (int c = 0; c < 8; ++c)
                add(glm::dvec3(b.xf.m * glm::dvec4((c & 1) ? h.x : l.x, (c & 2) ? h.y : l.y, (c & 4) ? h.z : l.z, 1.0)));
        }
    }
    else if (k == "lathe" || k == "sor") {
        for (const glm::dvec3& p : o.pts) { add(glm::dvec3(-p.x, p.y, -p.x)); add(glm::dvec3(p.x, p.y, p.x)); }
    }
    else if (k == "prism") {
        for (const glm::dvec3& p : o.pts) { add(glm::dvec3(p.x, o.f[0], p.y)); add(glm::dvec3(p.x, o.f[1], p.y)); }
    }
    else if (k == "sphere_sweep") for (std::size_t i = 0; i < o.pts.size(); ++i) ball(o.pts[i], o.radii[i]);
    else if (k == "mesh") for (const glm::dvec3& p : o.verts) add(p);
    else if (k == "height_field") { add(glm::dvec3(0.0)); add(glm::dvec3(1.0)); }
    else if (k == "text") { add(glm::dvec3(0.0, -0.25, 0.0)); add(glm::dvec3(0.55 * static_cast<double>(o.text.size()), 0.75, o.f[0])); }
    else if (k == "ref") ok = o.base && bounds(*o.base, lo, hi);
    else if (k == "union" || k == "merge") {
        for (const PObjP& c : o.children) {
            glm::dvec3 l, h;
            if (c->kind == "light_source") continue;
            if (!bounds(*c, l, h)) { ok = false; break; }
            add(l);
            add(h);
        }
    } else if (k == "intersection") {
        glm::dvec3 a(-1e30), b(1e30);
        bool any = false;
        for (const PObjP& c : o.children) {
            glm::dvec3 l, h;
            if (c->inverse || !bounds(*c, l, h)) continue;
            a = glm::max(a, l);
            b = glm::min(b, h);
            any = true;
        }
        ok = any;
        lo = a;
        hi = glm::max(a, b);
    } else if (k == "difference") ok = !o.children.empty() && bounds(*o.children[0], lo, hi);
    else ok = false;   // plane, quadric, poly, light
    // What it is clipped or bounded by limits it too.
    for (const std::vector<PObjP>* list : {&o.clip, &o.bound})
        for (const PObjP& c : *list) {
            glm::dvec3 l, h;
            if (!bounds(*c, l, h)) continue;
            if (!ok) { lo = l; hi = h; ok = true; }
            else { lo = glm::max(lo, l); hi = glm::min(hi, h); }
        }
    if (!ok || lo.x > hi.x) return false;
    if (o.xf.empty()) return true;
    const glm::dvec3 l = lo, h = hi;
    lo = glm::dvec3(1e30);
    hi = glm::dvec3(-1e30);
    for (int c = 0; c < 8; ++c)
        add(glm::dvec3(o.xf.m * glm::dvec4((c & 1) ? h.x : l.x, (c & 2) ? h.y : l.y, (c & 4) ? h.z : l.z, 1.0)));
    return true;
}

void parse(Scene& scene, const std::string& source, const fs::path& file, const ImportOptions& options,
           std::vector<fs::path>& filesRead) {
    Parser p(scene, options, filesRead);
    p.run(source, file);
}

std::vector<fs::path> standardIncludeDirs() {
    std::vector<fs::path> out;
    std::vector<fs::path> cand;
    if (const char* h = std::getenv("HOME")) {
        cand.push_back(fs::path(h) / ".povray" / "3.7" / "include");
        cand.push_back(fs::path(h) / ".povray" / "3.8" / "include");
        cand.push_back(fs::path(h) / "Documents" / "POV-Ray" / "v3.7" / "include");
        cand.push_back(fs::path(h) / "Documents" / "POV-Ray" / "v3.8" / "include");
    }
    if (const char* up = std::getenv("USERPROFILE")) {
        cand.push_back(fs::path(up) / "Documents" / "POV-Ray" / "v3.7" / "include");
        cand.push_back(fs::path(up) / "Documents" / "POV-Ray" / "v3.8" / "include");
    }
    for (const char* p : {"/usr/share/povray-3.7/include", "/usr/local/share/povray-3.7/include",
                          "/usr/share/povray-3.8/include", "/usr/local/share/povray-3.8/include",
                          "/usr/share/povray/include", "/opt/homebrew/share/povray-3.7/include",
                          "C:/Program Files/POV-Ray/v3.7/include", "C:/Program Files/POV-Ray/v3.8/include"})
        cand.emplace_back(p);
    std::error_code ec;
    for (const fs::path& c : cand)
        if (fs::is_directory(c, ec) && std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
    return out;
}

bool isPovFile(const fs::path& file) {
    std::string e = file.extension().string();
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ".pov" || e == ".inc";
}

} // namespace strahl::pov
