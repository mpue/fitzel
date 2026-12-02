#include "GlslLanguage.hpp"

#include <cctype>

namespace glsl {

namespace {

bool identChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

bool tokenize(const char* b, const char* e, const char*& ob, const char*& oe,
              CodeEditor::PaletteIndex& pi) {
    while (b < e && (*b == ' ' || *b == '\t')) ++b;
    if (b == e) {
        ob = oe = e;
        pi = CodeEditor::PaletteIndex::Default;
        return true;
    }
    const char c = *b;
    if (std::isdigit(static_cast<unsigned char>(c)) ||
        (c == '.' && b + 1 < e && std::isdigit(static_cast<unsigned char>(b[1])))) {
        const char* p = b;
        if (c == '0' && p + 1 < e && (p[1] == 'x' || p[1] == 'X')) {
            p += 2;
            while (p < e && std::isxdigit(static_cast<unsigned char>(*p))) ++p;
        } else {
            while (p < e && (std::isdigit(static_cast<unsigned char>(*p)) || *p == '.')) ++p;
            if (p < e && (*p == 'e' || *p == 'E')) {
                const char* q = p + 1;
                if (q < e && (*q == '+' || *q == '-')) ++q;
                if (q < e && std::isdigit(static_cast<unsigned char>(*q))) {
                    p = q;
                    while (p < e && std::isdigit(static_cast<unsigned char>(*p))) ++p;
                }
            }
        }
        while (p < e && (*p == 'u' || *p == 'U' || *p == 'f' || *p == 'F')) ++p;
        ob = b;
        oe = p;
        pi = CodeEditor::PaletteIndex::Number;
        return true;
    }
    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
        const char* p = b + 1;
        while (p < e && identChar(*p)) ++p;
        ob = b;
        oe = p;
        pi = CodeEditor::PaletteIndex::Identifier;
        return true;
    }
    ob = b;
    oe = b + 1;
    pi = CodeEditor::PaletteIndex::Punctuation;
    return true;
}

using K = Word::Kind;

const std::vector<Word>& types() {
    static const std::vector<Word> w = {
        {"float", "float", "A number", K::Type},       {"int", "int", "A whole number", K::Type},
        {"uint", "uint", "A whole number, never negative", K::Type},
        {"bool", "bool", "true or false", K::Type},
        {"vec2", "vec2(x, y)", "Two numbers: a UV, a 2D point", K::Type},
        {"vec3", "vec3(x, y, z)", "Three numbers: a colour, a position, a direction", K::Type},
        {"vec4", "vec4(x, y, z, w)", "Four numbers: a colour with alpha", K::Type},
        {"ivec2", "ivec2", "", K::Type}, {"ivec3", "ivec3", "", K::Type},
        {"ivec4", "ivec4", "", K::Type}, {"uvec2", "uvec2", "", K::Type},
        {"uvec3", "uvec3", "", K::Type}, {"bvec2", "bvec2", "", K::Type},
        {"bvec3", "bvec3", "", K::Type}, {"mat2", "mat2", "A 2x2 matrix", K::Type},
        {"mat3", "mat3", "A 3x3 matrix", K::Type},     {"mat4", "mat4", "A 4x4 matrix", K::Type},
        {"sampler2D", "sampler2D", "A texture (as a uniform: a texture slot)", K::Type},
        {"void", "void", "", K::Type},
        {"Surface", "struct Surface", "What a material shader reads and writes (surface())", K::Type},
    };
    return w;
}

const std::vector<Word>& keywords() {
    static const std::vector<Word> w = {
        {"uniform", "uniform", "A parameter: // @color @range(lo, hi) @default(..) @label(..)", K::Keyword},
        {"const", "const", "", K::Keyword},     {"in", "in", "", K::Keyword},
        {"out", "out", "", K::Keyword},         {"inout", "inout", "", K::Keyword},
        {"struct", "struct", "", K::Keyword},   {"true", "true", "", K::Keyword},
        {"false", "false", "", K::Keyword},     {"if", "if", "", K::Keyword},
        {"else", "else", "", K::Keyword},       {"for", "for", "", K::Keyword},
        {"while", "while", "", K::Keyword},     {"do", "do", "", K::Keyword},
        {"return", "return", "", K::Keyword},   {"break", "break", "", K::Keyword},
        {"continue", "continue", "", K::Keyword}, {"discard", "discard", "Drop this pixel (use alpha + Cutout instead in a material)", K::Keyword},
        {"switch", "switch", "", K::Keyword},   {"case", "case", "", K::Keyword},
        {"default", "default", "", K::Keyword}, {"highp", "highp", "", K::Keyword},
    };
    return w;
}

const std::vector<Word>& builtins() {
    static const std::vector<Word> w = {
        {"abs", "abs(x)", "x without its sign", K::Function},
        {"sign", "sign(x)", "-1, 0 or 1", K::Function},
        {"floor", "floor(x)", "Rounded down", K::Function},
        {"ceil", "ceil(x)", "Rounded up", K::Function},
        {"round", "round(x)", "Rounded to the nearest whole number", K::Function},
        {"fract", "fract(x)", "What is after the point, 0..1", K::Function},
        {"mod", "mod(x, y)", "x modulo y", K::Function},
        {"min", "min(a, b)", "The smaller", K::Function},
        {"max", "max(a, b)", "The larger", K::Function},
        {"clamp", "clamp(x, lo, hi)", "x held between lo and hi", K::Function},
        {"mix", "mix(a, b, t)", "From a (t = 0) to b (t = 1)", K::Function},
        {"step", "step(edge, x)", "0 below edge, 1 from it on", K::Function},
        {"smoothstep", "smoothstep(e0, e1, x)", "0 below e0, 1 above e1, a soft S between", K::Function},
        {"sqrt", "sqrt(x)", "Square root", K::Function},
        {"inversesqrt", "inversesqrt(x)", "1 / sqrt(x)", K::Function},
        {"pow", "pow(x, y)", "x to the power y (x >= 0)", K::Function},
        {"exp", "exp(x)", "e to the power x", K::Function},
        {"exp2", "exp2(x)", "2 to the power x", K::Function},
        {"log", "log(x)", "Natural logarithm", K::Function},
        {"log2", "log2(x)", "Base-2 logarithm", K::Function},
        {"sin", "sin(a)", "Sine, a in radians", K::Function},
        {"cos", "cos(a)", "Cosine, a in radians", K::Function},
        {"tan", "tan(a)", "Tangent", K::Function},
        {"asin", "asin(x)", "", K::Function}, {"acos", "acos(x)", "", K::Function},
        {"atan", "atan(y, x)", "The angle of (x, y), -pi..pi", K::Function},
        {"radians", "radians(deg)", "Degrees to radians", K::Function},
        {"degrees", "degrees(rad)", "Radians to degrees", K::Function},
        {"length", "length(v)", "How long a vector is", K::Function},
        {"distance", "distance(a, b)", "How far a is from b", K::Function},
        {"dot", "dot(a, b)", "How much a points along b", K::Function},
        {"cross", "cross(a, b)", "The direction square to both (vec3)", K::Function},
        {"normalize", "normalize(v)", "The vector at length 1", K::Function},
        {"reflect", "reflect(i, n)", "i mirrored on the surface with normal n", K::Function},
        {"refract", "refract(i, n, eta)", "i bent through a surface", K::Function},
        {"texture", "texture(sampler2D t, vec2 uv)", "A texture read at uv (vec4)", K::Function},
        {"textureLod", "textureLod(t, uv, lod)", "A texture read at a mip level", K::Function},
        {"textureSize", "textureSize(t, lod)", "A texture's size in texels (ivec2)", K::Function},
        {"dFdx", "dFdx(v)", "How v changes to the next pixel across", K::Function},
        {"dFdy", "dFdy(v)", "How v changes to the next pixel up", K::Function},
        {"fwidth", "fwidth(v)", "How much v changes over one pixel", K::Function},
        {"any", "any(bvec)", "", K::Function}, {"all", "all(bvec)", "", K::Function},
        {"isnan", "isnan(x)", "", K::Function}, {"isinf", "isinf(x)", "", K::Function},
    };
    return w;
}

const std::vector<Word>& common() {
    static const std::vector<Word> w = {
        {"fz_Time", "float fz_Time", "Seconds", K::Variable},
        {"fz_PI", "const float fz_PI", "3.14159...", K::Variable},
        {"fz_hash", "float fz_hash(float|vec2|vec3 p)", "A random value 0..1 per whole-number cell of p", K::Function},
        {"fz_hash2", "vec2 fz_hash2(vec2 p)", "Two random values per cell", K::Function},
        {"fz_noise", "float fz_noise(vec2|vec3 p)", "Smooth value noise, 0..1", K::Function},
        {"fz_fbm", "float fz_fbm(vec2|vec3 p, int octaves)", "Noise of several sizes laid over each other, 0..1", K::Function},
        {"fz_voronoi", "vec2 fz_voronoi(vec2 p)", "Cells: x distance to the nearest centre, y the cell's random value", K::Function},
        {"fz_luminance", "float fz_luminance(vec3 c)", "How bright a colour is", K::Function},
        {"fz_srgbToLinear", "vec3 fz_srgbToLinear(vec3 c)", "A picked colour as light (do this to @color parameters)", K::Function},
        {"fz_linearToSrgb", "vec3 fz_linearToSrgb(vec3 c)", "Light as a picture stores it", K::Function},
        {"fz_rgbToHsv", "vec3 fz_rgbToHsv(vec3 c)", "Hue, saturation, value", K::Function},
        {"fz_hsvToRgb", "vec3 fz_hsvToRgb(vec3 hsv)", "Back to a colour", K::Function},
        {"fz_remap", "float fz_remap(v, inLo, inHi, outLo, outHi)", "v from one range into another", K::Function},
        {"fz_rotate", "vec2 fz_rotate(vec2 p, float angle, vec2 centre)", "p turned about centre (radians)", K::Function},
    };
    return w;
}

const std::vector<Word>& surfaceOnly() {
    static const std::vector<Word> w = {
        {"surface", "void surface(inout Surface s)", "The material shader's function", K::Function},
        {"fz_tangentToWorld", "vec3 fz_tangentToWorld(vec3 t, Surface s)", "A tangent-space vector in the world", K::Function},
        {"fz_normalMap", "vec3 fz_normalMap(sampler2D map, vec2 uv, float strength, Surface s)", "A normal map as the world normal", K::Function},
        {"fz_triplanar", "vec3 fz_triplanar(sampler2D t, vec3 pos, vec3 normal, float scale)", "A texture projected from three sides", K::Function},
        {"fz_fresnel", "float fz_fresnel(Surface s, float power)", "0 facing the eye, 1 along the rim", K::Function},
    };
    return w;
}

const std::vector<Word>& postOnly() {
    static const std::vector<Word> w = {
        {"effect", "vec4 effect(vec2 uv)", "The post shader's function: rgb new colour, a how much of it", K::Function},
        {"fz_scene", "vec3 fz_scene(vec2 uv)", "The picture at uv", K::Function},
        {"fz_depth", "float fz_depth(vec2 uv)", "The depth buffer's value (0 near .. 1 far)", K::Function},
        {"fz_linearDepth", "float fz_linearDepth(vec2 uv)", "Metres from the eye", K::Function},
        {"fz_worldPos", "vec3 fz_worldPos(vec2 uv)", "The world position drawn at uv", K::Function},
        {"fz_isSky", "bool fz_isSky(vec2 uv)", "Only sky drawn there", K::Function},
        {"fz_Resolution", "vec2 fz_Resolution", "The picture's size in pixels", K::Variable},
        {"fz_Texel", "vec2 fz_Texel", "One pixel in uv", K::Variable},
        {"fz_CameraPos", "vec3 fz_CameraPos", "Where the eye is", K::Variable},
        {"fz_Display", "int fz_Display", "1 after the tonemap, 0 before", K::Variable},
        {"fz_Scene", "sampler2D fz_Scene", "The picture as a texture", K::Variable},
        {"fz_Depth", "sampler2D fz_Depth", "The depth as a texture", K::Variable},
    };
    return w;
}

const std::vector<Word>& fields() {
    static const std::vector<Word> w = {
        {"position", "vec3 position", "World position (in)", K::Field},
        {"objectPosition", "vec3 objectPosition", "The object's origin (in)", K::Field},
        {"viewDir", "vec3 viewDir", "Towards the eye (in)", K::Field},
        {"geometryNormal", "vec3 geometryNormal", "The mesh's own normal (in)", K::Field},
        {"uv", "vec2 uv", "The mesh's UVs (in)", K::Field},
        {"time", "float time", "Seconds (in)", K::Field},
        {"albedo", "vec3 albedo", "Base colour, linear", K::Field},
        {"alpha", "float alpha", "Opacity 0..1", K::Field},
        {"normal", "vec3 normal", "Shading normal, world", K::Field},
        {"roughness", "float roughness", "0 mirror .. 1 chalk", K::Field},
        {"metallic", "float metallic", "0 dielectric .. 1 metal", K::Field},
        {"occlusion", "float occlusion", "Ambient darkening 0..1", K::Field},
        {"emission", "vec3 emission", "Light of its own, linear", K::Field},
    };
    return w;
}

} // namespace

const CodeEditor::LanguageDefinition& language() {
    static CodeEditor::LanguageDefinition def;
    static bool inited = false;
    if (!inited) {
        for (const Word& w : types())    def.mKeywords.insert(w.name);
        for (const Word& w : keywords()) {
            const bool control = w.name == "if" || w.name == "else" || w.name == "for" ||
                                 w.name == "while" || w.name == "do" || w.name == "return" ||
                                 w.name == "break" || w.name == "continue" || w.name == "discard" ||
                                 w.name == "switch" || w.name == "case" || w.name == "default";
            (control ? def.mControlKeywords : def.mKeywords).insert(w.name);
        }
        auto ident = [&](const std::vector<Word>& ws) {
            for (const Word& w : ws) {
                CodeEditor::Identifier id;
                id.mDeclaration = w.signature + (w.help.empty() ? "" : "  -- " + w.help);
                def.mIdentifiers.insert({w.name, id});
            }
        };
        ident(builtins());
        ident(common());
        ident(surfaceOnly());
        ident(postOnly());
        for (const char* p : {"define", "if", "ifdef", "ifndef", "else", "endif", "elif", "undef",
                              "line", "pragma"}) {
            CodeEditor::Identifier id;
            id.mDeclaration = "preprocessor";
            def.mPreprocIdentifiers.insert({p, id});
        }
        def.mTokenize = &tokenize;
        def.mCommentStart = "/*";
        def.mCommentEnd = "*/";
        def.mSingleLineComment = "//";
        def.mPreprocChar = '#';
        def.mCaseSensitive = true;
        def.mAutoIndentation = true;
        def.mName = "GLSL";
        inited = true;
    }
    return def;
}

std::vector<Word> words(customshader::Kind kind, bool afterDot,
                        const std::vector<customshader::Param>& params) {
    std::vector<Word> out;
    if (afterDot) {
        if (kind == customshader::Kind::Surface) out = fields();
        for (const char* sw : {"x", "y", "z", "w", "xy", "xyz", "rgb", "r", "g", "b", "a"})
            out.push_back({sw, sw, "components", K::Field});
        return out;
    }
    for (const auto* list : {&types(), &keywords(), &builtins(), &common()})
        out.insert(out.end(), list->begin(), list->end());
    const auto& own = kind == customshader::Kind::Surface ? surfaceOnly() : postOnly();
    out.insert(out.end(), own.begin(), own.end());
    for (const customshader::Param& p : params)
        out.push_back({p.name, std::string(customshader::typeName(p.type)) + " " + p.name,
                       "Parameter: " + p.label, K::Parameter});
    return out;
}

} // namespace glsl
