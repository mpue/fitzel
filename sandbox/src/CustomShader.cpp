#include "CustomShader.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

#include <fitzel/asset/AssetDatabase.hpp>
#include <fitzel/asset/Vfs.hpp>
#include <fitzel/graphics/Material.hpp>
#include <fitzel/graphics/Shader.hpp>
#include <fitzel/graphics/Texture.hpp>
#include <fitzel/rhi/Device.hpp>

#include "ShaderGraph.hpp"

namespace customshader {

namespace {

constexpr const char* kSurfaceMarker = "// @@FITZEL_CUSTOM_SURFACE_CODE@@";
constexpr const char* kPostMarker    = "// @@FITZEL_CUSTOM_POST_CODE@@";
constexpr const char* kLitVert   = "assets/shaders/lit.vert";
constexpr const char* kLitFrag   = "assets/shaders/lit.frag";
constexpr const char* kPostVert  = "assets/shaders/sky.vert";
constexpr const char* kPostFrag  = "assets/shaders/custom/post.frag";

std::string trim(std::string s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// The 1-based line `marker` stands on in `path` as it is on disk (before the
// includes are expanded): the line numbering the compiler goes back to after
// the user's code.
int markerLine(const char* path, const char* marker) {
    const std::string raw = fitzel::vfs::readText(path);
    const std::size_t at = raw.find(marker);
    if (at == std::string::npos) return 0;
    return 1 + static_cast<int>(std::count(raw.begin(), raw.begin() + static_cast<long>(at), '\n'));
}

// `src` with `code` in place of the marker line, framed by #line directives:
// source string kUserSourceString from line 1 for the code, the file's own
// numbering after it.
std::string insertCode(std::string src, const char* marker, int markerAt,
                       const std::string& code) {
    const std::size_t at = src.find(marker);
    if (at == std::string::npos) return src;
    std::string block = "#line 1 " + std::to_string(kUserSourceString) + "\n" + code;
    if (block.empty() || block.back() != '\n') block += '\n';
    block += "#line " + std::to_string(markerAt + 1) + " 0\n";
    src.replace(at, std::char_traits<char>::length(marker), block);
    return src;
}

// A uniform's GLSL type as a parameter type.
bool paramType(const std::string& glsl, bool colour, Param::Type& out) {
    if (glsl == "float")     { out = Param::Type::Float; return true; }
    if (glsl == "int")       { out = Param::Type::Int; return true; }
    if (glsl == "bool")      { out = Param::Type::Bool; return true; }
    if (glsl == "vec2")      { out = Param::Type::Vec2; return true; }
    if (glsl == "vec3")      { out = colour ? Param::Type::Color : Param::Type::Vec3; return true; }
    if (glsl == "vec4")      { out = Param::Type::Vec4; return true; }
    if (glsl == "sampler2D") { out = Param::Type::Texture; return true; }
    return false;
}

std::vector<float> numbers(const std::string& s) {
    std::vector<float> out;
    std::string cur;
    std::istringstream in(s);
    while (std::getline(in, cur, ',')) {
        try { out.push_back(std::stof(trim(cur))); } catch (...) {}
    }
    return out;
}

// The text inside @name( ... ) in `comment`, or nothing.
bool annotation(const std::string& comment, const char* name, std::string& out) {
    const std::string key = std::string("@") + name;
    std::size_t at = comment.find(key);
    while (at != std::string::npos) {
        std::size_t p = at + key.size();
        while (p < comment.size() && comment[p] == ' ') ++p;
        if (p < comment.size() && comment[p] == '(') {
            const std::size_t close = comment.find(')', p);
            if (close == std::string::npos) return false;
            out = comment.substr(p + 1, close - p - 1);
            return true;
        }
        if (p >= comment.size() || !std::isalnum(static_cast<unsigned char>(comment[p]))) {
            out.clear();   // a bare flag (@color)
            return true;
        }
        at = comment.find(key, at + 1);
    }
    return false;
}

std::shared_ptr<fitzel::Texture> whiteTexture() {
    static std::shared_ptr<fitzel::Texture> white;
    if (!white || !white->isValid()) {
        const unsigned char px[4] = {255, 255, 255, 255};
        white = std::make_shared<fitzel::Texture>(fitzel::Texture::fromPixels(px, 1, 1, 4));
    }
    return white;
}

// One parameter's value: the material's own, or the default.
glm::vec4 valueOf(const Param& p, const Values& v) {
    const auto it = v.num.find(p.name);
    return it != v.num.end() ? it->second : p.def;
}

// Set every parameter on `set`'s target. `tex` binds texture i (in declaration
// order) and points the sampler at its unit.
template <class SetF, class SetI, class SetV2, class SetV3, class SetV4, class TexF>
void applyParams(const std::vector<Param>& params, const Values& v, SetF setF, SetI setI,
                 SetV2 setV2, SetV3 setV3, SetV4 setV4, TexF tex) {
    int texIndex = 0;
    for (const Param& p : params) {
        const glm::vec4 x = valueOf(p, v);
        switch (p.type) {
            case Param::Type::Float: setF(p.name, x.x); break;
            case Param::Type::Int:   setI(p.name, static_cast<int>(std::lround(x.x))); break;
            case Param::Type::Bool:  setI(p.name, x.x > 0.5f ? 1 : 0); break;
            case Param::Type::Vec2:  setV2(p.name, glm::vec2(x)); break;
            case Param::Type::Vec3:
            case Param::Type::Color: setV3(p.name, glm::vec3(x)); break;
            case Param::Type::Vec4:  setV4(p.name, x); break;
            case Param::Type::Texture:
                if (texIndex < kMaxTextures) {
                    const auto it = v.tex.find(p.name);
                    tex(texIndex, p.name, it != v.tex.end() ? it->second : fitzel::AssetId{});
                }
                ++texIndex;
                break;
        }
    }
}

} // namespace

const char* kindName(Kind k) { return k == Kind::Surface ? "Material" : "Post effect"; }
const char* stageName(PostStage s) {
    return s == PostStage::Hdr ? "Before tonemap (HDR)" : "After tonemap (display)";
}
const char* typeName(Param::Type t) {
    switch (t) {
        case Param::Type::Float:   return "float";
        case Param::Type::Int:     return "int";
        case Param::Type::Bool:    return "bool";
        case Param::Type::Vec2:    return "vec2";
        case Param::Type::Vec3:    return "vec3";
        case Param::Type::Vec4:    return "vec4";
        case Param::Type::Color:   return "colour";
        case Param::Type::Texture: return "texture";
    }
    return "?";
}

std::string labelFor(const std::string& n) {
    std::string s = n;
    // uGlow / u_glow: the u is GLSL habit, not part of the name.
    if (s.size() > 1 && s[0] == 'u' && (std::isupper(static_cast<unsigned char>(s[1])) || s[1] == '_'))
        s.erase(0, 1);
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '_') { if (!out.empty() && out.back() != ' ') out += ' '; continue; }
        if (std::isupper(static_cast<unsigned char>(c)) && !out.empty() && out.back() != ' ' &&
            !std::isupper(static_cast<unsigned char>(s[i - 1])))
            out += ' ';
        out += static_cast<char>(out.empty() ? std::toupper(static_cast<unsigned char>(c))
                                             : std::tolower(static_cast<unsigned char>(c)));
    }
    return out.empty() ? n : out;
}

std::vector<Param> parseParams(const std::string& code) {
    std::vector<Param> out;
    // One statement: `uniform [precision] type name[, name ...]`.
    static const std::regex decl(
        R"(^\s*uniform\s+(?:(?:lowp|mediump|highp)\s+)?(\w+)\s+(\w+(?:\s*,\s*\w+)*)\s*$)");
    std::istringstream in(code);
    std::string line;
    int lineNo = 0;
    bool inBlockComment = false;
    while (std::getline(in, line)) {
        ++lineNo;
        // A declaration commented out with /* */ is no parameter.
        if (inBlockComment) {
            const auto e = line.find("*/");
            if (e == std::string::npos) continue;
            line = line.substr(e + 2);
            inBlockComment = false;
        }
        for (auto b = line.find("/*"); b != std::string::npos; b = line.find("/*", b)) {
            const auto e = line.find("*/", b + 2);
            if (e == std::string::npos) break;
            line.erase(b, e + 2 - b);
        }
        if (const auto b = line.find("/*"); b != std::string::npos && line.find("//") > b) {
            inBlockComment = true;
            line = line.substr(0, b);
        }
        const auto slash = line.find("//");
        const std::string body = line.substr(0, slash);
        const std::string comment = slash == std::string::npos ? std::string() : line.substr(slash + 2);
        // Every declaration on the line is a parameter -- `uniform vec4 uA; uniform
        // vec4 uB;` and `uniform float uA, uB;` alike. Reading only the first made
        // the others plain uniforms the program kept under their own names while
        // the material set them under the prefixed one: they compiled, and nothing
        // ever reached them. The line's comment describes all of them; its @label
        // names only a parameter that has the line to itself.
        std::vector<std::pair<std::string, std::string>> found;   // type, name
        for (std::size_t start = 0, semi; (semi = body.find(';', start)) != std::string::npos;
             start = semi + 1) {
            const std::string stmt = body.substr(start, semi - start);
            std::smatch m;
            if (!std::regex_match(stmt, m, decl)) continue;
            const std::string list = m[2];
            std::size_t from = 0;
            while (from <= list.size()) {
                const std::size_t comma = std::min(list.find(',', from), list.size());
                const std::string name = trim(list.substr(from, comma - from));
                if (!name.empty() && name.rfind("fz_", 0) != 0)   // fz_: the engine's own
                    found.emplace_back(m[1], name);
                from = comma + 1;
            }
        }
        std::string arg;
        const bool colour = annotation(comment, "color", arg) || annotation(comment, "colour", arg);
        const bool ownLabel = found.size() == 1 && annotation(comment, "label", arg) && !trim(arg).empty();
        const std::string label = ownLabel ? trim(arg) : std::string();
        for (const auto& [type, name] : found) {
            Param p;
            if (!paramType(type, colour, p.type)) continue;
            p.name = name;
            p.line = lineNo;
            p.label = ownLabel ? label : labelFor(name);
            if (p.type == Param::Type::Color) p.def = glm::vec4(1.0f);
            if (annotation(comment, "range", arg)) {
                const std::vector<float> r = numbers(arg);
                if (r.size() >= 2 && r[1] > r[0]) { p.hasRange = true; p.lo = r[0]; p.hi = r[1]; }
            }
            if (annotation(comment, "default", arg)) {
                const std::vector<float> d = numbers(arg);
                for (std::size_t i = 0; i < d.size() && i < 4; ++i) p.def[static_cast<int>(i)] = d[i];
                // One number for a vector fills it (default(1) is white).
                if (d.size() == 1) p.def = glm::vec4(d[0]);
            }
            if (p.hasRange && p.type == Param::Type::Float)
                p.def.x = std::clamp(p.def.x, p.lo, p.hi);
            out.push_back(std::move(p));
        }
    }
    return out;
}

// --- Files ----------------------------------------------------------------------

nlohmann::json toJson(const Asset& a) {
    nlohmann::json j;
    j["id"]    = a.id.toString();
    j["name"]  = a.name;
    j["kind"]  = a.kind == Kind::Surface ? "surface" : "post";
    j["mode"]  = a.mode == Mode::Code ? "code" : "graph";
    if (a.kind == Kind::Post) j["stage"] = a.stage == PostStage::Hdr ? "hdr" : "display";
    j["code"]  = a.code;
    if (a.mode == Mode::Graph && !a.graph.is_null()) j["graph"] = a.graph;
    return j;
}

bool fromJson(const nlohmann::json& j, Asset& a) {
    if (!j.is_object()) return false;
    a.name  = j.value("name", a.name);
    a.kind  = j.value("kind", std::string("surface")) == "post" ? Kind::Post : Kind::Surface;
    a.mode  = j.value("mode", std::string("code")) == "graph" ? Mode::Graph : Mode::Code;
    a.stage = j.value("stage", std::string("hdr")) == "display" ? PostStage::Display : PostStage::Hdr;
    a.code  = j.value("code", std::string());
    a.graph = j.contains("graph") ? j["graph"] : nlohmann::json();
    if (a.id == fitzel::AssetId{} && j.contains("id") && j["id"].is_string())
        a.id = fitzel::AssetId::fromString(j["id"].get<std::string>());
    // A graph is the truth in graph mode: its code is compiled again from it,
    // so a file written by an older node catalogue picks up today's GLSL.
    if (a.mode == Mode::Graph && a.graph.is_object()) {
        shadergraph::Graph g;
        if (shadergraph::fromJson(a.graph, g)) {
            const shadergraph::CompileResult r = shadergraph::compile(g, a.kind);
            if (r.ok) a.code = r.code;
        }
    }
    return true;
}

bool load(const std::string& path, Asset& out, std::string* err) {
    const std::string body = fitzel::vfs::readText(path);
    if (body.empty()) { if (err) *err = "cannot read " + path; return false; }
    nlohmann::json j;
    try { j = nlohmann::json::parse(body); }
    catch (const nlohmann::json::exception& e) {
        if (err) *err = std::string("not a shader file: ") + e.what();
        return false;
    }
    out.path = path;
    if (out.name.empty()) out.name = std::filesystem::path(path).stem().string();
    return fromJson(j, out);
}

bool save(const Asset& a, std::string* err) {
    if (a.path.empty()) { if (err) *err = "no file"; return false; }
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(a.path).parent_path(), ec);
    {
        std::ofstream f(a.path, std::ios::binary);
        if (!f) { if (err) *err = "cannot write " + a.path; return false; }
        f << toJson(a).dump(2) << '\n';
    }
    // The .meta the asset database keys the GUID on: written here so a new
    // file arrives with the id the materials already point at.
    const std::string meta = a.path + ".meta";
    if (!std::filesystem::exists(meta, ec)) {
        nlohmann::json m;
        m["guid"] = a.id.toString();
        m["type"] = "Shader";
        std::ofstream(meta) << m.dump(2) << '\n';
    }
    return true;
}

// --- Compiling -----------------------------------------------------------------------

std::string uniformName(Kind kind, const std::string& param) {
    return kind == Kind::Surface ? kParamPrefix + param : param;
}

namespace {

// `code` with every whole-word `name` of its parameters prefixed (kParamPrefix).
std::string prefixParams(const std::string& code) {
    std::set<std::string> names;
    for (const Param& p : parseParams(code)) names.insert(p.name);
    if (names.empty()) return code;
    std::string out;
    out.reserve(code.size() + names.size() * 16);
    std::size_t i = 0;
    while (i < code.size()) {
        const unsigned char c = static_cast<unsigned char>(code[i]);
        if (std::isalpha(c) || c == '_') {
            std::size_t j = i;
            while (j < code.size() &&
                   (std::isalnum(static_cast<unsigned char>(code[j])) || code[j] == '_'))
                ++j;
            const std::string word = code.substr(i, j - i);
            if (names.count(word)) out += kParamPrefix;
            out += word;
            i = j;
        } else {
            out += code[i++];
        }
    }
    return out;
}

} // namespace

std::string surfaceFragment(const std::string& code) {
    std::string src = fitzel::Shader::readSource(kLitFrag);
    if (src.empty()) return src;
    // The define goes straight under #version, where every variant's does.
    const std::size_t eol = src.find('\n');
    src.insert(eol == std::string::npos ? src.size() : eol + 1, "#define FITZEL_CUSTOM_SURFACE 1\n");
    static const int at = markerLine(kLitFrag, kSurfaceMarker);
    return insertCode(std::move(src), kSurfaceMarker, at, prefixParams(code));
}

std::string postFragment(const std::string& code) {
    std::string src = fitzel::Shader::readSource(kPostFrag);
    static const int at = markerLine(kPostFrag, kPostMarker);
    return insertCode(std::move(src), kPostMarker, at, code);
}

std::vector<Diagnostic> parseLog(const std::string& log) {
    std::vector<Diagnostic> out;
    // NVIDIA:  7(12) : error C1008: undefined variable "x"
    // glslang: ERROR: 7:12: 'x' : undeclared identifier
    // Mesa:    7:12(5): error: `x' undeclared
    static const std::regex nv(R"(^\s*(\d+)\((\d+)\)\s*:\s*(error|warning)\s*\w*\s*:?\s*(.*)$)",
                               std::regex::icase);
    static const std::regex gl(R"(^\s*(ERROR|WARNING):\s*(\d+):(\d+):\s*(.*)$)");
    static const std::regex mesa(R"(^\s*(\d+):(\d+)\(\d+\):\s*(error|warning):\s*(.*)$)",
                                 std::regex::icase);
    std::istringstream in(log);
    std::string line;
    while (std::getline(in, line)) {
        // The backends prefix each stage's log with its name.
        for (const char* stage : {"vertex: ", "fragment: ", "compute: "})
            if (line.rfind(stage, 0) == 0) line.erase(0, std::strlen(stage));
        line = trim(line);
        if (line.empty()) continue;
        std::smatch m;
        Diagnostic d;
        int source = -1;
        if (std::regex_match(line, m, nv)) {
            source = std::stoi(m[1]); d.line = std::stoi(m[2]);
            d.error = m[3].str()[0] == 'e' || m[3].str()[0] == 'E'; d.text = m[4];
        } else if (std::regex_match(line, m, gl)) {
            source = std::stoi(m[2]); d.line = std::stoi(m[3]);
            d.error = m[1] == "ERROR"; d.text = m[4];
        } else if (std::regex_match(line, m, mesa)) {
            source = std::stoi(m[1]); d.line = std::stoi(m[2]);
            d.error = m[3].str()[0] == 'e' || m[3].str()[0] == 'E'; d.text = m[4];
        } else {
            // A summary ("1 compilation errors.  No code generated.") is no news.
            if (line.find("compilation error") != std::string::npos ||
                line.find("No code generated") != std::string::npos)
                continue;
            d.line = 0; d.text = line;
            out.push_back(std::move(d));
            continue;
        }
        if (source != kUserSourceString) {
            // In the engine's part: what the user's code did not provide
            // (surface() missing, a name taken twice) usually lands there.
            d.text = "(engine shader, line " + std::to_string(d.line) + ") " + d.text;
            d.line = 0;
        }
        out.push_back(std::move(d));
    }
    // The user's own lines first, in order: that is where the fix is.
    std::stable_sort(out.begin(), out.end(), [](const Diagnostic& a, const Diagnostic& b) {
        if ((a.line > 0) != (b.line > 0)) return a.line > 0;
        return a.line < b.line;
    });
    return out;
}

bool Program::ok() const { return shader && shader->isValid(); }

Program compile(Kind kind, const std::string& code) {
    Program out;
    // The entry point, looked for before the compiler is: its own message for
    // a missing one points at a line of lit.frag nobody has open.
    static const std::regex surfaceFn(R"(\bvoid\s+surface\s*\(\s*inout\s+Surface\b)");
    static const std::regex effectFn(R"(\bvec4\s+effect\s*\(\s*vec2\b)");
    if (kind == Kind::Surface && !std::regex_search(code, surfaceFn)) {
        out.diags.push_back({0, true, "A material shader needs   void surface(inout Surface s) { ... }"});
        return out;
    }
    if (kind == Kind::Post && !std::regex_search(code, effectFn)) {
        out.diags.push_back({0, true, "A post shader needs   vec4 effect(vec2 uv) { ... }"});
        return out;
    }
    const std::string vs = fitzel::Shader::readSource(kind == Kind::Surface ? kLitVert : kPostVert);
    const std::string fs = kind == Kind::Surface ? surfaceFragment(code) : postFragment(code);
    if (vs.empty() || fs.empty()) {
        out.diags.push_back({0, true, "the engine's shader files are missing (assets/shaders)"});
        return out;
    }
    std::string log;
    auto shader = std::make_unique<fitzel::Shader>(fitzel::Shader::fromSource(vs, fs, &log));
    out.diags = parseLog(log);
    // The messages in the user's own names (see kParamPrefix).
    for (Diagnostic& d : out.diags)
        for (std::size_t at = d.text.find(kParamPrefix); at != std::string::npos;
             at = d.text.find(kParamPrefix, at))
            d.text.erase(at, std::char_traits<char>::length(kParamPrefix));
    if (shader->isValid()) {
        out.shader = std::move(shader);
        // What the driver passes with warnings stays, but not as errors.
        for (Diagnostic& d : out.diags) d.error = false;
    } else if (out.diags.empty()) {
        out.diags.push_back({0, true, "the shader did not compile (no message from the driver)"});
    }
    // More textures than there are units for: compiled, but say so.
    int textures = 0;
    for (const Param& p : parseParams(code)) {
        if (p.type != Param::Type::Texture) continue;
        if (++textures > kMaxTextures)
            out.diags.push_back({p.line, false, "only " + std::to_string(kMaxTextures) +
                                 " textures are bound; '" + p.name + "' stays empty"});
    }
    return out;
}

// --- Templates ------------------------------------------------------------------

const std::vector<Template>& templates(Kind kind) {
    static const std::vector<Template> surface = {
        {"Plain", "A starting point: the material, tinted, at a roughness of its own.",
R"(// A material shader. surface() receives the material as the Materials panel
// set it up -- base colour, normal, roughness, metal -- and decides what it
// becomes. Whatever it leaves alone keeps the material's value; the lighting,
// shadows, reflections and fog are the renderer's and still apply.
//
// Parameters are uniforms. The comment after each says how the material shows
// it: @color, @range(lo, hi), @default(...), @label(Name).
uniform vec3  uTint;       // @color @default(1, 1, 1)
uniform float uRoughness;  // @range(0, 1) @default(0.5)

void surface(inout Surface s) {
    s.albedo   *= fz_srgbToLinear(uTint);
    s.roughness = uRoughness;
}
)"},
        {"Lava", "Glowing cracks in a dark crust, flowing slowly.",
R"(// Lava: a dark crust broken by glowing cracks that drift with time. The glow
// is emission, so it lights the bloom and stays bright in the dark.
uniform vec3  uHot;    // @color @default(1.0, 0.45, 0.1) @label(Glow colour)
uniform float uGlow;   // @range(0, 20) @default(6)
uniform float uScale;  // @range(0.1, 10) @default(1.5)
uniform float uSpeed;  // @range(0, 2) @default(0.15)

void surface(inout Surface s) {
    vec3  p      = s.position * uScale;
    float flow   = fz_fbm(p + vec3(s.time * uSpeed, s.time * uSpeed * 0.4, s.time * uSpeed * 0.6), 5);
    float cracks = smoothstep(0.55, 0.75, fz_fbm(p * 2.0 - flow * 1.5, 4));
    s.albedo     = mix(vec3(0.04, 0.035, 0.03), vec3(0.02), cracks);
    s.roughness  = mix(0.85, 0.4, cracks);
    s.metallic   = 0.0;
    s.emission   = fz_srgbToLinear(uHot) * uGlow * cracks * (0.6 + 0.4 * flow);
}
)"},
        {"Hologram", "Rim glow and scan lines; set the material to Blend to see through it.",
R"(// A hologram: bright along its rim, scan lines running up through it. Its
// alpha only shows with the material's alpha mode set to Blend.
uniform vec3  uColour;   // @color @default(0.2, 0.8, 1.0)
uniform float uPower;    // @range(0.5, 8) @default(3) @label(Rim sharpness)
uniform float uLines;    // @range(0, 200) @default(60) @label(Scan lines)
uniform float uOpacity;  // @range(0, 1) @default(0.6)

void surface(inout Surface s) {
    float rim   = fz_fresnel(s, uPower);
    float lines = 0.5 + 0.5 * sin((s.position.y - s.time * 0.5) * uLines);
    vec3  c     = fz_srgbToLinear(uColour);
    s.albedo    = c * 0.05;
    s.emission  = c * (rim * 4.0 + lines * 0.6);
    s.alpha     = uOpacity * (0.3 + 0.7 * max(rim, lines * 0.5));
}
)"},
        {"Mossy rock", "A texture projected from three sides, moss on what faces up.",
R"(// Rock with moss on top. The texture is projected along the world axes
// (triplanar), so it needs no UVs: a boulder, a cliff, a wall.
uniform sampler2D uRock;      // @label(Rock texture)
uniform float uScale;         // @range(0.05, 4) @default(0.5) @label(Repeats per metre)
uniform vec3  uMoss;          // @color @default(0.25, 0.35, 0.1)
uniform float uMossAmount;    // @range(0, 1) @default(0.4)

void surface(inout Surface s) {
    vec3  rock = fz_srgbToLinear(fz_triplanar(uRock, s.position, s.geometryNormal, uScale));
    float up   = smoothstep(0.4, 0.9, s.normal.y);
    float n    = fz_fbm(s.position * 1.7, 4);
    float moss = clamp(up * uMossAmount * 1.6 - (1.0 - n) * 0.6, 0.0, 1.0);
    s.albedo    = mix(rock, fz_srgbToLinear(uMoss), moss);
    s.roughness = mix(0.9, 0.75, moss);
}
)"},
        {"Burn away", "Holes eaten into the surface with a glowing edge (alpha mode Cutout).",
R"(// Burning away: noise decides where the surface is gone, and the edge glows.
// The holes need the material's alpha mode set to Cutout.
uniform float uAmount;    // @range(0, 1) @default(0.4)
uniform float uScale;     // @range(0.5, 20) @default(4)
uniform vec3  uEdge;      // @color @default(1.0, 0.5, 0.1) @label(Edge colour)
uniform float uEdgeGlow;  // @range(0, 30) @default(12)

void surface(inout Surface s) {
    float n    = fz_fbm(s.position * uScale, 4);
    float cut  = n - uAmount;
    s.alpha    = step(0.0, cut);
    float edge = 1.0 - smoothstep(0.0, 0.06, cut);
    s.albedo  *= 1.0 - 0.8 * edge;
    s.emission += fz_srgbToLinear(uEdge) * uEdgeGlow * edge;
}
)"},
    };
    static const std::vector<Template> post = {
        {"Pass-through", "A starting point: the picture as it is, at a strength.",
R"(// A post shader. effect() runs for every pixel of the frame (uv 0..1 from
// the bottom left) and returns the new colour -- and, in alpha, how much of it
// replaces the picture underneath (1 all of it, 0 none).
//
// fz_scene(uv) is the picture, fz_linearDepth(uv) its depth in metres,
// fz_worldPos(uv) the world position drawn there. Parameters are uniforms;
// the comment after each says how the post stack shows it.
uniform float uStrength;  // @range(0, 1) @default(1)

vec4 effect(vec2 uv) {
    vec3 c = fz_scene(uv);
    return vec4(c, uStrength);
}
)"},
        {"Tint and vignette", "A colour cast and darker corners (after the tonemap).",
R"(// A colour cast and darkened corners -- a look, so it runs after the tonemap,
// on display values.
uniform vec3  uTint;      // @color @default(1.0, 0.92, 0.82)
uniform float uVignette;  // @range(0, 2) @default(0.8)

vec4 effect(vec2 uv) {
    vec3 c = fz_scene(uv) * uTint;
    vec2 d = uv - 0.5;
    c *= 1.0 - uVignette * dot(d, d) * 1.6;
    return vec4(c, 1.0);
}
)"},
        {"Ground fog", "Fog that thickens with distance and lies low (before the tonemap).",
R"(// Fog lying on the ground: thicker with distance, thinning out above a
// height. It works on light, so it runs before the tonemap (HDR).
uniform vec3  uFogColour;  // @color @default(0.62, 0.66, 0.72)
uniform float uBrightness; // @range(0, 10) @default(1.5)
uniform float uDensity;    // @range(0, 0.2) @default(0.03)
uniform float uHeight;     // @range(-50, 200) @default(2) @label(Fog top)

vec4 effect(vec2 uv) {
    vec3 c = fz_scene(uv);
    if (fz_isSky(uv)) return vec4(c, 1.0);
    vec3  p = fz_worldPos(uv);
    float d = fz_linearDepth(uv);
    float h = exp(-max(p.y - uHeight, 0.0) * 0.15);
    float f = 1.0 - exp(-d * uDensity * h);
    return vec4(mix(c, fz_srgbToLinear(uFogColour) * uBrightness, f), 1.0);
}
)"},
        {"Ink outline", "Dark lines where the depth jumps (after the tonemap).",
R"(// Ink outlines along every silhouette: where the depth BENDS between
// neighbouring pixels -- its second difference, which a flat floor or wall has
// none of however steeply it is seen -- relative to how far away it is.
uniform vec3  uInk;        // @color @default(0.05, 0.04, 0.06)
uniform float uThickness;  // @range(0.5, 4) @default(1.5)
uniform float uThreshold;  // @range(0.001, 0.2) @default(0.02) @label(Sensitivity)

vec4 effect(vec2 uv) {
    vec2  o  = fz_Texel * uThickness;
    float d  = fz_linearDepth(uv);
    float dx = abs(fz_linearDepth(uv + vec2(o.x, 0.0)) + fz_linearDepth(uv - vec2(o.x, 0.0)) - 2.0 * d);
    float dy = abs(fz_linearDepth(uv + vec2(0.0, o.y)) + fz_linearDepth(uv - vec2(0.0, o.y)) - 2.0 * d);
    float edge = smoothstep(uThreshold, uThreshold * 2.0, (dx + dy) / max(d, 0.001));
    return vec4(uInk, edge);
}
)"},
        {"Pixel art", "Big pixels and few colours (after the tonemap).",
R"(// Big pixels and a short palette.
uniform float uPixel;   // @range(1, 32) @default(6) @label(Pixel size)
uniform float uLevels;  // @range(2, 32) @default(8) @label(Colour levels)

vec4 effect(vec2 uv) {
    vec2 px = fz_Resolution / uPixel;
    vec2 q  = (floor(uv * px) + 0.5) / px;
    vec3 c  = fz_scene(q);
    c = floor(c * uLevels + 0.5) / uLevels;
    return vec4(c, 1.0);
}
)"},
        {"Chromatic aberration", "Colour fringes towards the edges (after the tonemap).",
R"(// The lens splitting colours towards the edge of the picture.
uniform float uAmount;  // @range(0, 0.02) @default(0.004)

vec4 effect(vec2 uv) {
    vec2 d = uv - 0.5;
    return vec4(fz_scene(uv + d * uAmount).r, fz_scene(uv).g,
                fz_scene(uv - d * uAmount).b, 1.0);
}
)"},
    };
    return kind == Kind::Surface ? surface : post;
}

// --- Values ---------------------------------------------------------------------------

nlohmann::json valuesJson(const Values& v) {
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [name, x] : v.num) j[name] = {x.x, x.y, x.z, x.w};
    for (const auto& [name, id] : v.tex) j[name] = id.toString();
    return j;
}

Values valuesFromJson(const nlohmann::json& j) {
    Values v;
    if (!j.is_object()) return v;
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (it->is_string()) {
            const fitzel::AssetId id = fitzel::AssetId::fromString(it->get<std::string>());
            if (id.valid()) v.tex[it.key()] = id;
        } else if (it->is_array()) {
            glm::vec4 x(0.0f);
            for (std::size_t i = 0; i < it->size() && i < 4; ++i)
                if ((*it)[i].is_number()) x[static_cast<int>(i)] = (*it)[i].get<float>();
            v.num[it.key()] = x;
        } else if (it->is_number()) {
            v.num[it.key()] = glm::vec4(it->get<float>());
        }
    }
    return v;
}

// --- Library ---------------------------------------------------------------------------

void Library::compileEntry(Entry& e) {
    e.params = parseParams(e.asset.code);
    Program p = compile(e.asset.kind, e.asset.code);
    e.diags = std::move(p.diags);
    // A program that no longer compiles keeps the last one that did: a typo in
    // the editor must not turn every material wearing the shader grey.
    if (p.shader) e.program = std::move(p.shader);
    ++e.version;
    ++m_generation;
}

void Library::scan(fitzel::AssetDatabase& db) {
    std::map<fitzel::AssetId, bool> seen;
    for (const fitzel::AssetId id : db.allAssets()) {
        if (db.typeForId(id) != fitzel::AssetType::Shader) continue;
        seen[id] = true;
        if (m_entries.count(id)) continue;
        reload(db, id);
    }
    for (auto it = m_entries.begin(); it != m_entries.end();)
        it = seen.count(it->first) ? std::next(it) : m_entries.erase(it);
    ++m_generation;
}

void Library::reload(fitzel::AssetDatabase& db, fitzel::AssetId id) {
    Asset a;
    a.id = id;
    std::string err;
    if (!load(db.pathForId(id).string(), a, &err)) {
        std::fprintf(stderr, "[Fitzel] custom shader: %s\n", err.c_str());
        return;
    }
    a.id = id;   // the database's id wins over a copied file's own
    auto& slot = m_entries[id];
    if (!slot) slot = std::make_unique<Entry>();
    slot->asset = std::move(a);
    compileEntry(*slot);
}

void Library::remove(fitzel::AssetId id) {
    if (m_entries.erase(id)) ++m_generation;
}

Library::Entry& Library::set(const Asset& a) {
    auto& slot = m_entries[a.id];
    if (!slot) slot = std::make_unique<Entry>();
    slot->asset = a;
    compileEntry(*slot);
    return *slot;
}

const Library::Entry* Library::find(fitzel::AssetId id) const {
    const auto it = m_entries.find(id);
    return it == m_entries.end() ? nullptr : it->second.get();
}

std::vector<const Library::Entry*> Library::list(Kind kind) const {
    std::vector<const Entry*> out;
    for (const auto& [id, e] : m_entries)
        if (e->asset.kind == kind) out.push_back(e.get());
    std::sort(out.begin(), out.end(), [](const Entry* a, const Entry* b) {
        return a->asset.name < b->asset.name;
    });
    return out;
}

void Library::forEachProgram(Kind kind, const std::function<void(fitzel::Shader&)>& fn) {
    for (auto& [id, e] : m_entries)
        if (e->asset.kind == kind && e->program) fn(*e->program);
}

fitzel::Shader* Library::surfaceProgram(fitzel::AssetId id) const {
    const Entry* e = id.valid() ? find(id) : nullptr;
    return (e && e->asset.kind == Kind::Surface && e->program) ? e->program.get() : nullptr;
}

void Library::applyToMaterial(const Entry& e, const Values& v, fitzel::Material& m,
                              const TextureLoader& load,
                              std::vector<std::shared_ptr<fitzel::Texture>>& keep) {
    const Kind k = e.asset.kind;
    applyParams(e.params, v,
        [&](const std::string& n, float x) { m.set(uniformName(k, n), x); },
        [&](const std::string& n, int x) { m.set(uniformName(k, n), x); },
        [&](const std::string& n, glm::vec2 x) { m.set(uniformName(k, n), x); },
        [&](const std::string& n, glm::vec3 x) { m.set(uniformName(k, n), x); },
        [&](const std::string& n, glm::vec4 x) { m.set(uniformName(k, n), x); },
        [&](int i, const std::string& n, fitzel::AssetId id) {
            std::shared_ptr<fitzel::Texture> t = (id.valid() && load) ? load(id) : nullptr;
            if (!t || !t->isValid()) t = whiteTexture();
            keep.push_back(t);
            m.setTexture(uniformName(k, n), *t, static_cast<std::uint32_t>(kSurfaceTextureUnits[i]));
        });
}

void Library::applyToProgram(const Entry& e, const Values& v, const fitzel::Shader& s,
                             int firstUnit, const TextureLoader& load,
                             std::vector<std::shared_ptr<fitzel::Texture>>& keep) {
    const Kind k = e.asset.kind;
    applyParams(e.params, v,
        [&](const std::string& n, float x) { s.setFloat(uniformName(k, n), x); },
        [&](const std::string& n, int x) { s.setInt(uniformName(k, n), x); },
        [&](const std::string& n, glm::vec2 x) { s.setVec2(uniformName(k, n), x); },
        [&](const std::string& n, glm::vec3 x) { s.setVec3(uniformName(k, n), x); },
        [&](const std::string& n, glm::vec4 x) { s.setVec4(uniformName(k, n), x); },
        [&](int i, const std::string& n, fitzel::AssetId id) {
            std::shared_ptr<fitzel::Texture> t = (id.valid() && load) ? load(id) : nullptr;
            if (!t || !t->isValid()) t = whiteTexture();
            keep.push_back(t);
            t->bind(static_cast<std::uint32_t>(firstUnit + i));
            s.setInt(uniformName(k, n), firstUnit + i);
        });
}

} // namespace customshader
