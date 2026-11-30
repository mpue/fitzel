#include "ShaderGraph.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <set>

namespace shadergraph {

using customshader::Kind;
using customshader::PostStage;

namespace {

constexpr Type F  = Type::Float;
constexpr Type V2 = Type::Vec2;
constexpr Type V3 = Type::Vec3;
constexpr Type V4 = Type::Vec4;
constexpr Type TX = Type::Texture;
constexpr Type A  = Type::Any;

PinDef pin(const char* name, Type t, glm::vec4 def = glm::vec4(0.0f),
           const char* defSurface = nullptr, const char* defPost = nullptr) {
    PinDef p{name, t, def};
    p.defSurface = defSurface;
    p.defPost    = defPost;
    return p;
}
PinDef pin(const char* name, Type t, float def) { return pin(name, t, glm::vec4(def)); }
// An input that reads the mesh's UVs (or the screen's) while unwired.
PinDef uvIn(const char* name = "UV") { return pin(name, V2, glm::vec4(0.0f), "s.uv", "uv"); }
// ...the world position (or, in a post pass, the screen as a plane).
PinDef posIn(const char* name = "Position") {
    return pin(name, V3, glm::vec4(0.0f), "s.position", "vec3(uv * vec2(fz_Resolution.x / fz_Resolution.y, 1.0), 0.0)");
}

// "$0 + $1" with the inputs' expressions put in. $t is the node's temporary.
std::string fill(Gen& g, const Node& n, std::string tpl, const std::vector<Type>& as = {}) {
    std::string out;
    for (std::size_t i = 0; i < tpl.size(); ++i) {
        if (tpl[i] == '$' && i + 1 < tpl.size() && std::isdigit(static_cast<unsigned char>(tpl[i + 1]))) {
            const int k = tpl[i + 1] - '0';
            out += (static_cast<std::size_t>(k) < as.size() && as[k] != Type::Any)
                       ? g.in(n, k, as[k]) : g.in(n, k);
            ++i;
        } else if (tpl[i] == '$' && i + 1 < tpl.size() && tpl[i + 1] == 't') {
            out += "n" + std::to_string(n.id) + "_t";
            ++i;
        } else {
            out += tpl[i];
        }
    }
    return out;
}

// A node whose every output is one template.
NodeDef node(const char* type, const char* title, const char* cat, const char* help,
             std::vector<PinDef> ins, std::vector<PinDef> outs, std::vector<std::string> tpl) {
    NodeDef d{type, title, cat, help, std::move(ins), std::move(outs)};
    d.emit = [tpl](Gen& g, const Node& n) {
        std::vector<std::string> r;
        for (const std::string& t : tpl) r.push_back(fill(g, n, t));
        return r;
    };
    return d;
}
// The same, with a different template per kind (an input read differently in a
// surface and a post pass).
NodeDef node2(const char* type, const char* title, const char* cat, const char* help,
              std::vector<PinDef> ins, std::vector<PinDef> outs,
              std::vector<std::string> surf, std::vector<std::string> post) {
    NodeDef d{type, title, cat, help, std::move(ins), std::move(outs)};
    d.emit = [surf, post](Gen& g, const Node& n) {
        std::vector<std::string> r;
        for (const std::string& t : g.kind() == Kind::Surface ? surf : post) r.push_back(fill(g, n, t));
        return r;
    };
    return d;
}
NodeDef surfaceOnly(NodeDef d) { d.forPost = false; return d; }
NodeDef postOnly(NodeDef d) { d.forSurface = false; return d; }

// A picked colour as the shader computes with it: linear for a material and
// before the tonemap, as picked after it (display values).
std::string colourExpr(Gen& g, const std::string& e) {
    if (g.kind() == Kind::Post && g.stage() == PostStage::Display) return e;
    return "fz_srgbToLinear(" + e + ")";
}

std::string number(float v) {
    char b[48];
    std::snprintf(b, sizeof(b), "%.7g", static_cast<double>(v));
    std::string s = b;
    if (s.find_first_of(".eEn") == std::string::npos) s += ".0";
    return s;
}

std::vector<NodeDef> buildCatalogue() {
    std::vector<NodeDef> c;
    // --- Inputs -----------------------------------------------------------------
    c.push_back(node2("uv", "UV", "Input", "The mesh's texture coordinates (the screen's, 0..1, in a post pass).",
                      {}, {pin("UV", V2)}, {"s.uv"}, {"uv"}));
    c.push_back(node2("position", "World position", "Input",
                      "Where this pixel is in the world, in metres.",
                      {}, {pin("Position", V3)}, {"s.position"}, {"fz_worldPos(uv)"}));
    c.push_back(surfaceOnly(node("object_position", "Object position", "Input",
                      "The origin of the object being drawn.", {}, {pin("Position", V3)},
                      {"s.objectPosition"})));
    c.push_back(surfaceOnly(node("normal", "Normal", "Input",
                      "The shading normal (with the material's normal map) and the mesh's own.",
                      {}, {pin("Normal", V3), pin("Geometry", V3)}, {"s.normal", "s.geometryNormal"})));
    c.push_back(surfaceOnly(node("view_dir", "View direction", "Input",
                      "From the surface towards the eye.", {}, {pin("Direction", V3)}, {"s.viewDir"})));
    c.push_back(surfaceOnly(node("material", "Material", "Input",
                      "The material's own values, as the Materials panel set them up.",
                      {}, {pin("Colour", V3), pin("Alpha", F), pin("Roughness", F), pin("Metallic", F),
                           pin("Occlusion", F)},
                      {"s.albedo", "s.alpha", "s.roughness", "s.metallic", "s.occlusion"})));
    c.push_back(node("time", "Time", "Input", "Seconds, and a slow wave over them.",
                     {}, {pin("Seconds", F), pin("Sine", F)}, {"fz_Time", "sin(fz_Time)"}));
    c.push_back(node2("camera", "Camera", "Input", "Where the eye is.",
                      {}, {pin("Position", V3)}, {"uViewPos"}, {"fz_CameraPos"}));
    c.push_back(postOnly(node("scene", "Scene colour", "Input",
                      "The picture so far, at a UV (this pixel's if nothing is wired in).",
                      {uvIn()}, {pin("Colour", V3)}, {"fz_scene($0)"})));
    c.push_back(postOnly(node("depth", "Scene depth", "Input",
                      "How far away what is drawn at a UV is: metres, the raw depth value, and 1 where only sky is.",
                      {uvIn()}, {pin("Metres", F), pin("Raw", F), pin("Sky", F)},
                      {"fz_linearDepth($0)", "fz_depth($0)", "(fz_isSky($0) ? 1.0 : 0.0)"})));
    c.push_back(postOnly(node("screen", "Screen", "Input", "The picture's size.",
                      {}, {pin("Resolution", V2), pin("Texel", V2), pin("Aspect", F)},
                      {"fz_Resolution", "fz_Texel", "(fz_Resolution.x / fz_Resolution.y)"})));

    // --- Constants and parameters ---------------------------------------------------
    {
        NodeDef d{"number", "Number", "Value", "A fixed number.", {}, {pin("Value", F)}};
        d.emit = [](Gen&, const Node& n) {
            return std::vector<std::string>{number(n.values.empty() ? 0.0f : n.values[0].x)};
        };
        c.push_back(d);
    }
    for (int k = 2; k <= 4; ++k) {
        static const char* ids[]    = {"", "", "vec2", "vec3", "vec4"};
        static const char* titles[] = {"", "", "Vector 2", "Vector 3", "Vector 4"};
        const Type t = static_cast<Type>(k);
        NodeDef d{ids[k], titles[k], "Value", "A fixed vector.", {}, {pin("Value", t)}};
        d.emit = [t](Gen&, const Node& n) {
            return std::vector<std::string>{Gen::literal(t, n.values.empty() ? glm::vec4(0.0f) : n.values[0])};
        };
        c.push_back(d);
    }
    {
        NodeDef d{"colour", "Colour", "Value", "A fixed colour, picked as you see it.", {}, {pin("Colour", V3)}};
        d.isColour = true;
        d.emit = [](Gen& g, const Node& n) {
            return std::vector<std::string>{colourExpr(g, Gen::literal(V3, n.values.empty() ? glm::vec4(1.0f) : n.values[0]))};
        };
        c.push_back(d);
    }
    {
        NodeDef d{"param_number", "Number parameter", "Parameter",
                  "A number each material (or post stack entry) sets for itself.", {}, {pin("Value", F)}};
        d.isParameter = true;
        d.emit = [](Gen& g, const Node& n) { return std::vector<std::string>{g.paramName(n)}; };
        c.push_back(d);
    }
    {
        NodeDef d{"param_colour", "Colour parameter", "Parameter",
                  "A colour each material (or post stack entry) picks for itself.", {}, {pin("Colour", V3)}};
        d.isParameter = true;
        d.isColour = true;
        d.emit = [](Gen& g, const Node& n) { return std::vector<std::string>{colourExpr(g, g.paramName(n))}; };
        c.push_back(d);
    }
    {
        NodeDef d{"param_vector", "Vector parameter", "Parameter",
                  "Four numbers each material sets for itself.", {}, {pin("Value", V4)}};
        d.isParameter = true;
        d.emit = [](Gen& g, const Node& n) { return std::vector<std::string>{g.paramName(n)}; };
        c.push_back(d);
    }
    {
        NodeDef d{"param_texture", "Texture parameter", "Parameter",
                  "A texture slot each material fills for itself.", {}, {pin("Texture", TX)}};
        d.isParameter = true;
        d.emit = [](Gen& g, const Node& n) { return std::vector<std::string>{g.paramName(n)}; };
        c.push_back(d);
    }

    // --- Math -------------------------------------------------------------------------
    auto binary = [&](const char* id, const char* title, const char* help, const char* tpl,
                      float defB) {
        c.push_back(node(id, title, "Math", help, {pin("A", A), pin("B", A, defB)}, {pin("Result", A)}, {tpl}));
    };
    binary("add", "Add", "A + B", "($0 + $1)", 0.0f);
    binary("subtract", "Subtract", "A - B", "($0 - $1)", 0.0f);
    binary("multiply", "Multiply", "A x B", "($0 * $1)", 1.0f);
    binary("divide", "Divide", "A / B", "($0 / $1)", 1.0f);
    binary("power", "Power", "A to the power B (A below 0 counts as 0).", "pow(max($0, 0.0), $1)", 2.0f);
    binary("minimum", "Minimum", "The smaller of A and B.", "min($0, $1)", 0.0f);
    binary("maximum", "Maximum", "The larger of A and B.", "max($0, $1)", 0.0f);
    binary("modulo", "Modulo", "What is left of A after taking B as often as it fits.", "mod($0, $1)", 1.0f);
    binary("step", "Step", "0 where B is below A, 1 from A on.", "step($0, $1)", 0.0f);
    auto unary = [&](const char* id, const char* title, const char* help, const char* tpl) {
        c.push_back(node(id, title, "Math", help, {pin("In", A)}, {pin("Result", A)}, {tpl}));
    };
    unary("one_minus", "One minus", "1 - In: black to white, near to far.", "(1.0 - $0)");
    unary("negate", "Negate", "-In", "(-$0)");
    unary("absolute", "Absolute", "In without its sign.", "abs($0)");
    unary("floor", "Floor", "In rounded down.", "floor($0)");
    unary("fraction", "Fraction", "What is after the point: 0..1, repeating.", "fract($0)");
    unary("square_root", "Square root", "", "sqrt(max($0, 0.0))");
    unary("sine", "Sine", "sin(In), In in radians.", "sin($0)");
    unary("cosine", "Cosine", "cos(In), In in radians.", "cos($0)");
    unary("saturate", "Saturate", "In held between 0 and 1.", "clamp($0, 0.0, 1.0)");
    unary("normalize", "Normalize", "The vector at length 1.", "normalize($0)");
    c.push_back(node("clamp", "Clamp", "Math", "In held between Min and Max.",
                     {pin("In", A), pin("Min", A, 0.0f), pin("Max", A, 1.0f)}, {pin("Result", A)},
                     {"clamp($0, $1, $2)"}));
    c.push_back(node("mix", "Mix", "Math", "From A (T = 0) to B (T = 1).",
                     {pin("A", A), pin("B", A, 1.0f), pin("T", A, 0.5f)}, {pin("Result", A)},
                     {"mix($0, $1, $2)"}));
    c.push_back(node("smoothstep", "Smooth step", "Math", "0 below Edge 1, 1 above Edge 2, a soft S between.",
                     {pin("Edge 1", A, 0.0f), pin("Edge 2", A, 1.0f), pin("In", A)}, {pin("Result", A)},
                     {"smoothstep($0, $1, $2)"}));
    c.push_back(node("remap", "Remap", "Math", "In from one range to another.",
                     {pin("In", A), pin("From low", F, 0.0f), pin("From high", F, 1.0f),
                      pin("To low", F, 0.0f), pin("To high", F, 1.0f)},
                     {pin("Result", A)},
                     {"($3 + ($0 - $1) * ($4 - $3) / max($2 - $1, 1e-6))"}));
    c.push_back(node("length", "Length", "Math", "How long the vector is.", {pin("In", A)}, {pin("Length", F)},
                     {"length($0)"}));
    c.push_back(node("distance", "Distance", "Math", "How far A is from B.", {pin("A", A), pin("B", A)},
                     {pin("Distance", F)}, {"distance($0, $1)"}));
    c.push_back(node("dot", "Dot product", "Math", "How much A points along B.", {pin("A", A), pin("B", A)},
                     {pin("Dot", F)}, {"dot($0, $1)"}));
    c.push_back(node("cross", "Cross product", "Math", "The direction square to both.",
                     {pin("A", V3), pin("B", V3)}, {pin("Cross", V3)}, {"cross($0, $1)"}));
    c.push_back(node("reflect", "Reflect", "Math", "A direction mirrored on a surface's normal.",
                     {pin("Direction", V3), pin("Normal", V3, glm::vec4(0, 1, 0, 0))}, {pin("Reflected", V3)},
                     {"reflect($0, normalize($1))"}));

    // --- Vectors -----------------------------------------------------------------
    c.push_back(node("split", "Split", "Vector", "A vector's components one by one.",
                     {pin("In", V4)}, {pin("X", F), pin("Y", F), pin("Z", F), pin("W", F)},
                     {"$0.x", "$0.y", "$0.z", "$0.w"}));
    c.push_back(node("combine", "Combine", "Vector", "Numbers into a vector.",
                     {pin("X", F), pin("Y", F), pin("Z", F), pin("W", F, 1.0f)},
                     {pin("XYZW", V4), pin("XYZ", V3), pin("XY", V2)},
                     {"vec4($0, $1, $2, $3)", "vec3($0, $1, $2)", "vec2($0, $1)"}));

    // --- Textures ---------------------------------------------------------------------
    {
        NodeDef d{"sample", "Sample texture", "Texture",
                  "A texture read at a UV. Colour is the picture as light (for a base colour); Raw and Alpha are its numbers (for masks).",
                  {pin("Texture", TX), uvIn()}, {pin("Colour", V3), pin("Raw", V3), pin("Alpha", F)}};
        d.temp = [](Gen& g, const Node& n) {
            return std::make_pair(V4, "texture(" + g.in(n, 0) + ", " + g.in(n, 1) + ")");
        };
        d.emit = [](Gen& g, const Node& n) {
            const std::string t = "n" + std::to_string(n.id) + "_t";
            return std::vector<std::string>{colourExpr(g, t + ".rgb"), t + ".rgb", t + ".a"};
        };
        c.push_back(d);
    }
    c.push_back(surfaceOnly(node("normal_map", "Normal map", "Texture",
                      "A tangent-space normal map as the surface's normal. Strength 0 is flat.",
                      {pin("Texture", TX), uvIn(), pin("Strength", F, 1.0f)}, {pin("Normal", V3)},
                      {"fz_normalMap($0, $1, $2, s)"})));
    c.push_back(surfaceOnly(node("triplanar", "Triplanar", "Texture",
                      "A texture projected from the three world axes: no UVs needed.",
                      {pin("Texture", TX), pin("Scale", F, 0.5f)}, {pin("Colour", V3)},
                      {"fz_srgbToLinear(fz_triplanar($0, s.position, s.geometryNormal, $1))"})));

    // --- Procedural -------------------------------------------------------------------
    c.push_back(node("noise", "Noise", "Procedural", "Smooth random values, 0..1.",
                     {posIn(), pin("Scale", F, 1.0f)}, {pin("Value", F)}, {"fz_noise($0 * $1)"}));
    c.push_back(node("fbm", "Fractal noise", "Procedural",
                     "Noise of several sizes laid over each other: clouds, rust, rock.",
                     {posIn(), pin("Scale", F, 1.0f), pin("Octaves", F, 4.0f)}, {pin("Value", F)},
                     {"fz_fbm($0 * $1, int($2))"}));
    {
        NodeDef d{"voronoi", "Cells", "Procedural",
                  "Cellular noise: the distance to the nearest cell's centre, and a random value per cell.",
                  {uvIn(), pin("Scale", F, 6.0f)}, {pin("Distance", F), pin("Cell", F)}};
        d.temp = [](Gen& g, const Node& n) {
            return std::make_pair(V2, "fz_voronoi(" + g.in(n, 0) + " * " + g.in(n, 1) + ")");
        };
        d.emit = [](Gen&, const Node& n) {
            const std::string t = "n" + std::to_string(n.id) + "_t";
            return std::vector<std::string>{t + ".x", t + ".y"};
        };
        c.push_back(d);
    }
    c.push_back(node("checker", "Checker", "Procedural", "Alternating squares, 0 and 1.",
                     {uvIn(), pin("Scale", F, 8.0f)}, {pin("Value", F)},
                     {"mod(floor($0.x * $1) + floor($0.y * $1), 2.0)"}));
    c.push_back(node("gradient", "Gradient", "Procedural", "Ramps across the UV: left to right, bottom to top, out from the middle.",
                     {uvIn()}, {pin("Horizontal", F), pin("Vertical", F), pin("Radial", F)},
                     {"$0.x", "$0.y", "(length($0 - 0.5) * 2.0)"}));
    c.push_back(node("random", "Random", "Procedural", "A random value per whole-number cell of the input.",
                     {posIn("In"), pin("Scale", F, 1.0f)}, {pin("Value", F)}, {"fz_hash($0 * $1)"}));

    // --- UV ---------------------------------------------------------------------------
    c.push_back(node("tiling", "Tiling and offset", "UV", "Repeat the UVs and slide them.",
                     {uvIn(), pin("Tiling", V2, glm::vec4(1.0f)), pin("Offset", V2)}, {pin("UV", V2)},
                     {"($0 * $1 + $2)"}));
    c.push_back(node("panner", "Panner", "UV", "UVs sliding with time: running water, conveyor belts.",
                     {uvIn(), pin("Speed", V2, glm::vec4(0.1f, 0.0f, 0.0f, 0.0f))}, {pin("UV", V2)},
                     {"($0 + $1 * fz_Time)"}));
    c.push_back(node("rotate_uv", "Rotate", "UV", "UVs turned about a centre, by degrees.",
                     {uvIn(), pin("Degrees", F, 0.0f), pin("Centre", V2, glm::vec4(0.5f))}, {pin("UV", V2)},
                     {"fz_rotate($0, radians($1), $2)"}));
    c.push_back(node("polar", "Polar", "UV", "Round the centre (0..1) and out from it.",
                     {uvIn(), pin("Centre", V2, glm::vec4(0.5f))}, {pin("UV", V2)},
                     {"vec2(atan($0.y - $1.y, $0.x - $1.x) / (2.0 * fz_PI) + 0.5, length($0 - $1) * 2.0)"}));

    // --- Colour -------------------------------------------------------------------------
    {
        NodeDef d{"hsv", "Hue, saturation, value", "Colour",
                  "Turn the hue (in turns), scale the saturation and the brightness.",
                  {pin("Colour", V3, glm::vec4(1.0f)), pin("Hue", F, 0.0f), pin("Saturation", F, 1.0f),
                   pin("Value", F, 1.0f)},
                  {pin("Colour", V3)}};
        d.temp = [](Gen& g, const Node& n) { return std::make_pair(V3, "fz_rgbToHsv(" + g.in(n, 0) + ")"); };
        d.emit = [](Gen& g, const Node& n) {
            const std::string t = "n" + std::to_string(n.id) + "_t";
            return std::vector<std::string>{"fz_hsvToRgb(vec3(fract(" + t + ".x + " + g.in(n, 1) +
                                            "), clamp(" + t + ".y * " + g.in(n, 2) + ", 0.0, 1.0), " +
                                            t + ".z * " + g.in(n, 3) + "))"};
        };
        c.push_back(d);
    }
    c.push_back(node("luminance", "Luminance", "Colour", "How bright a colour is, as one number.",
                     {pin("Colour", V3)}, {pin("Luminance", F)}, {"fz_luminance($0)"}));
    c.push_back(node("contrast", "Contrast", "Colour", "Pull colours away from (or towards) a pivot.",
                     {pin("Colour", V3), pin("Contrast", F, 1.0f), pin("Pivot", F, 0.18f)}, {pin("Colour", V3)},
                     {"max(($0 - $2) * $1 + $2, 0.0)"}));
    c.push_back(node("srgb_to_linear", "sRGB to linear", "Colour",
                     "A colour as stored in a picture, as light.", {pin("Colour", V3)}, {pin("Linear", V3)},
                     {"fz_srgbToLinear($0)"}));
    c.push_back(node("linear_to_srgb", "Linear to sRGB", "Colour",
                     "Light as a picture would store it.", {pin("Colour", V3)}, {pin("sRGB", V3)},
                     {"fz_linearToSrgb($0)"}));

    // --- Effects --------------------------------------------------------------------------
    c.push_back(surfaceOnly(node("fresnel", "Fresnel", "Effect",
                      "0 where the surface faces the eye, 1 along its rim. Power sharpens the rim.",
                      {pin("Power", F, 3.0f)}, {pin("Rim", F)}, {"fz_fresnel(s, $0)"})));

    // --- Outputs ------------------------------------------------------------------------
    {
        NodeDef d{"surface_output", "Surface output", "Output",
                  "What the surface becomes. An input left unwired keeps the material's value.",
                  {pin("Colour", V3, glm::vec4(0.8f)), pin("Alpha", F, 1.0f), pin("Normal", V3),
                   pin("Roughness", F, 0.5f), pin("Metallic", F, 0.0f), pin("Occlusion", F, 1.0f),
                   pin("Emission", V3)},
                  {}};
        d.forPost = false;
        d.isOutput = true;
        c.push_back(d);
    }
    {
        NodeDef d{"post_output", "Post output", "Output",
                  "The pixel's new colour, and how much of it replaces the picture (1 = all).",
                  {pin("Colour", V3), pin("Opacity", F, 1.0f)}, {}};
        d.forSurface = false;
        d.isOutput = true;
        c.push_back(d);
    }
    {
        NodeDef d{"comment", "Comment", "Other", "A note on the graph. It does nothing.", {}, {}};
        d.emit = [](Gen&, const Node&) { return std::vector<std::string>{}; };
        c.push_back(d);
    }
    return c;
}

long long key(int node, int pin) { return (static_cast<long long>(node) << 8) | pin; }

} // namespace

const char* typeName(Type t) {
    switch (t) {
        case Type::Float:   return "float";
        case Type::Vec2:    return "vec2";
        case Type::Vec3:    return "vec3";
        case Type::Vec4:    return "vec4";
        case Type::Texture: return "texture";
        case Type::Any:     return "any";
    }
    return "?";
}
int components(Type t) {
    switch (t) {
        case Type::Float: return 1;
        case Type::Vec2:  return 2;
        case Type::Vec3:  return 3;
        case Type::Vec4:  return 4;
        default:          return 0;
    }
}

const std::vector<NodeDef>& catalogue() {
    static const std::vector<NodeDef> c = buildCatalogue();
    return c;
}

const NodeDef* find(const std::string& type) {
    for (const NodeDef& d : catalogue())
        if (type == d.type) return &d;
    return nullptr;
}

// --- Graph ------------------------------------------------------------------------------

Node* Graph::node(int id) {
    for (Node& n : nodes) if (n.id == id) return &n;
    return nullptr;
}
const Node* Graph::node(int id) const {
    for (const Node& n : nodes) if (n.id == id) return &n;
    return nullptr;
}
const Link* Graph::linkInto(int nodeId, int pin) const {
    for (const Link& l : links) if (l.toNode == nodeId && l.toPin == pin) return &l;
    return nullptr;
}

int Graph::add(const std::string& type, glm::vec2 pos) {
    const NodeDef* d = find(type);
    if (!d) return 0;
    Node n;
    n.id   = nextId++;
    n.type = type;
    n.pos  = pos;
    for (const PinDef& p : d->ins) n.values.push_back(p.def);
    if (d->ins.empty() && !d->outs.empty()) {
        // A constant or a parameter keeps its own value in values[0].
        glm::vec4 v(0.0f);
        if (d->isColour) v = glm::vec4(1.0f);
        n.values.push_back(v);
    }
    if (d->isParameter) {
        // A fresh name nobody else in the graph uses.
        std::set<std::string> taken;
        for (const Node& o : nodes) if (!o.name.empty()) taken.insert(o.name);
        const char* base = type == "param_colour" ? "uColour" : type == "param_texture" ? "uTexture"
                         : type == "param_vector" ? "uVector" : "uValue";
        std::string name = base;
        for (int i = 2; taken.count(name); ++i) name = base + std::to_string(i);
        n.name  = name;
        n.label = customshader::labelFor(name);
        if (type == "param_number") { n.hasRange = true; n.range = {0.0f, 1.0f}; n.values[0] = glm::vec4(0.5f); }
    }
    if (type == "comment") n.note = "Note";
    nodes.push_back(std::move(n));
    return nodes.back().id;
}

void Graph::remove(int nodeId) {
    links.erase(std::remove_if(links.begin(), links.end(), [&](const Link& l) {
        return l.fromNode == nodeId || l.toNode == nodeId;
    }), links.end());
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
                               [&](const Node& n) { return n.id == nodeId; }), nodes.end());
}

bool Graph::wouldLoop(int from, int to) const {
    // A wire from -> to closes a loop if `from` already depends on `to`.
    std::vector<int> stack{from};
    std::set<int> seen;
    while (!stack.empty()) {
        const int n = stack.back();
        stack.pop_back();
        if (n == to) return true;
        if (!seen.insert(n).second) continue;
        for (const Link& l : links) if (l.toNode == n) stack.push_back(l.fromNode);
    }
    return false;
}

bool compatible(Type from, Type to) {
    if (from == Type::Texture || to == Type::Texture) return from == to;
    return true;   // every number type converts (Gen::convert)
}

bool Graph::connect(int from, int fromPin, int to, int toPin, std::string* why) {
    const Node* a = node(from);
    const Node* b = node(to);
    const NodeDef* da = a ? find(a->type) : nullptr;
    const NodeDef* db = b ? find(b->type) : nullptr;
    if (!da || !db || fromPin < 0 || toPin < 0 ||
        fromPin >= static_cast<int>(da->outs.size()) || toPin >= static_cast<int>(db->ins.size())) {
        if (why) *why = "no such pin";
        return false;
    }
    if (from == to || wouldLoop(from, to)) {
        if (why) *why = "that would make a loop";
        return false;
    }
    const Type ot = outputType(*this, *a, fromPin);
    if (!compatible(ot, db->ins[static_cast<std::size_t>(toPin)].type)) {
        const Type it = db->ins[static_cast<std::size_t>(toPin)].type;
        if (why) *why = std::string("a ") + typeName(ot) + " cannot go into a " +
                        (it == Type::Any ? "number" : typeName(it)) + " input";
        return false;
    }
    disconnect(to, toPin);
    links.push_back({from, fromPin, to, toPin});
    return true;
}

void Graph::disconnect(int nodeId, int pin) {
    links.erase(std::remove_if(links.begin(), links.end(), [&](const Link& l) {
        return l.toNode == nodeId && l.toPin == pin;
    }), links.end());
}

const Node* Graph::output(Kind kind) const {
    const char* t = kind == Kind::Surface ? "surface_output" : "post_output";
    for (const Node& n : nodes) if (n.type == t) return &n;
    return nullptr;
}

namespace {

Type resolveOut(const Graph& g, const Node& n, int pin, int depth);

Type resolveIn(const Graph& g, const Node& n, int pin, int depth) {
    const NodeDef* d = find(n.type);
    if (!d || pin >= static_cast<int>(d->ins.size())) return Type::Float;
    const Type t = d->ins[static_cast<std::size_t>(pin)].type;
    if (t != Type::Any) return t;
    // Any: the widest Any input decides (resolved below by the caller).
    if (const Link* l = g.linkInto(n.id, pin)) {
        const Node* src = g.node(l->fromNode);
        return src ? resolveOut(g, *src, l->fromPin, depth + 1) : Type::Float;
    }
    return Type::Float;
}

Type widestAny(const Graph& g, const Node& n, int depth) {
    const NodeDef* d = find(n.type);
    if (!d || depth > 64) return Type::Float;
    int widest = 1;
    for (std::size_t i = 0; i < d->ins.size(); ++i) {
        if (d->ins[i].type != Type::Any) continue;
        widest = std::max(widest, components(resolveIn(g, n, static_cast<int>(i), depth)));
    }
    return static_cast<Type>(std::clamp(widest, 1, 4));
}

Type resolveOut(const Graph& g, const Node& n, int pin, int depth) {
    const NodeDef* d = find(n.type);
    if (!d || pin >= static_cast<int>(d->outs.size()) || depth > 64) return Type::Float;
    const Type t = d->outs[static_cast<std::size_t>(pin)].type;
    return t == Type::Any ? widestAny(g, n, depth) : t;
}

} // namespace

Type outputType(const Graph& g, const Node& n, int pin) { return resolveOut(g, n, pin, 0); }

// --- JSON ---------------------------------------------------------------------------------

nlohmann::json toJson(const Graph& g) {
    nlohmann::json j;
    j["nextId"] = g.nextId;
    nlohmann::json nodes = nlohmann::json::array();
    for (const Node& n : g.nodes) {
        nlohmann::json o;
        o["id"]   = n.id;
        o["type"] = n.type;
        o["pos"]  = {n.pos.x, n.pos.y};
        nlohmann::json vals = nlohmann::json::array();
        for (const glm::vec4& v : n.values) vals.push_back({v.x, v.y, v.z, v.w});
        o["values"] = vals;
        if (!n.name.empty())  o["name"]  = n.name;
        if (!n.label.empty()) o["label"] = n.label;
        if (n.hasRange)       o["range"] = {n.range.x, n.range.y};
        if (!n.note.empty())  o["note"]  = n.note;
        nodes.push_back(o);
    }
    j["nodes"] = nodes;
    nlohmann::json links = nlohmann::json::array();
    for (const Link& l : g.links) links.push_back({l.fromNode, l.fromPin, l.toNode, l.toPin});
    j["links"] = links;
    return j;
}

bool fromJson(const nlohmann::json& j, Graph& g) {
    if (!j.is_object()) return false;
    g = Graph{};
    try {
        g.nextId = j.value("nextId", 1);
        for (const auto& o : j.value("nodes", nlohmann::json::array())) {
            Node n;
            n.id   = o.value("id", 0);
            n.type = o.value("type", std::string());
            const NodeDef* d = find(n.type);
            if (!d || n.id <= 0) continue;   // a node type that is gone: dropped
            if (o.contains("pos") && o["pos"].size() >= 2)
                n.pos = {o["pos"][0].get<float>(), o["pos"][1].get<float>()};
            for (const auto& v : o.value("values", nlohmann::json::array())) {
                glm::vec4 x(0.0f);
                for (std::size_t i = 0; i < v.size() && i < 4; ++i) x[static_cast<int>(i)] = v[i].get<float>();
                n.values.push_back(x);
            }
            // Inputs a node type gained since the file was written take their defaults.
            const std::size_t want = std::max<std::size_t>(d->ins.size(),
                                                           d->ins.empty() && !d->outs.empty() ? 1 : 0);
            for (std::size_t i = n.values.size(); i < want; ++i)
                n.values.push_back(i < d->ins.size() ? d->ins[i].def : glm::vec4(0.0f));
            n.name  = o.value("name", std::string());
            n.label = o.value("label", std::string());
            if (o.contains("range") && o["range"].size() >= 2) {
                n.hasRange = true;
                n.range = {o["range"][0].get<float>(), o["range"][1].get<float>()};
            }
            n.note = o.value("note", std::string());
            g.nextId = std::max(g.nextId, n.id + 1);
            g.nodes.push_back(std::move(n));
        }
        for (const auto& l : j.value("links", nlohmann::json::array())) {
            if (l.size() < 4) continue;
            Link k{l[0].get<int>(), l[1].get<int>(), l[2].get<int>(), l[3].get<int>()};
            const Node* a = g.node(k.fromNode);
            const Node* b = g.node(k.toNode);
            const NodeDef* da = a ? find(a->type) : nullptr;
            const NodeDef* db = b ? find(b->type) : nullptr;
            if (!da || !db || k.fromPin >= static_cast<int>(da->outs.size()) ||
                k.toPin >= static_cast<int>(db->ins.size()))
                continue;
            g.links.push_back(k);
        }
    } catch (const nlohmann::json::exception&) {
        return false;
    }
    return true;
}

Graph starter(Kind kind) {
    Graph g;
    if (kind == Kind::Surface) {
        const int mat = g.add("material", {40.0f, 60.0f});
        const int tint = g.add("param_colour", {40.0f, 250.0f});
        if (Node* t = g.node(tint)) { t->name = "uTint"; t->label = "Tint"; }
        const int mul = g.add("multiply", {300.0f, 120.0f});
        const int out = g.add("surface_output", {540.0f, 60.0f});
        g.connect(mat, 0, mul, 0);
        g.connect(tint, 0, mul, 1);
        g.connect(mul, 0, out, 0);
    } else {
        const int scene = g.add("scene", {40.0f, 80.0f});
        const int str = g.add("param_number", {40.0f, 240.0f});
        if (Node* t = g.node(str)) {
            t->name = "uStrength"; t->label = "Strength"; t->values[0] = glm::vec4(1.0f);
        }
        const int out = g.add("post_output", {360.0f, 80.0f});
        g.connect(scene, 0, out, 0);
        g.connect(str, 0, out, 1);
    }
    return g;
}

glm::vec2 nodeSize(const Node& n) {
    const NodeDef* d = find(n.type);
    if (n.type == "comment") {
        // As wide as its longest line, at about 7 units a character (the canvas
        // measures the real text).
        int lines = 1, longest = 0, run = 0;
        for (char c : n.note) {
            if (c == '\n') { ++lines; run = 0; continue; }
            longest = std::max(longest, ++run);
        }
        return {std::max(220.0f, static_cast<float>(longest) * 7.0f + 20.0f),
                kNodeHeader + 8.0f + static_cast<float>(lines) * kNodeRow};
    }
    // Outputs on the top rows, inputs under them; a constant or a parameter shows
    // its value on a row of its own.
    int rows = d ? static_cast<int>(d->ins.size() + d->outs.size()) : 0;
    if (d && d->ins.empty() && !d->outs.empty() && !d->isOutput) rows += 1;
    return {kNodeWidth, kNodeHeader + static_cast<float>(rows) * kNodeRow + 8.0f};
}

void layout(Graph& g, Kind kind) {
    // Columns by the longest path to the output.
    std::map<int, int> depth;
    const Node* out = g.output(kind);
    std::function<void(int, int)> walk = [&](int id, int d) {
        if (d > 64) return;
        if (depth.count(id) && depth[id] >= d) return;
        depth[id] = d;
        for (const Link& l : g.links) if (l.toNode == id) walk(l.fromNode, d + 1);
    };
    if (out) walk(out->id, 0);
    int maxDepth = 0;
    for (auto& [id, d] : depth) maxDepth = std::max(maxDepth, d);
    const auto column = [&](const Node& n) { return depth.count(n.id) ? depth[n.id] : maxDepth + 1; };
    std::map<int, float> columnY;
    for (Node& n : g.nodes) {
        if (n.type == "comment") continue;
        const int d = column(n);
        float& y = columnY[d];
        n.pos = glm::vec2(static_cast<float>(maxDepth + 1 - d) * (kNodeWidth + 70.0f), y);
        y += nodeSize(n).y + 26.0f;
    }
    float tallest = 0.0f;
    for (auto& [d, y] : columnY) tallest = std::max(tallest, y);
    for (Node& n : g.nodes)
        if (n.type != "comment") n.pos.y += (tallest - columnY[column(n)]) * 0.5f;
    // The comments in a row above, the first at the left edge.
    float x = 0.0f, top = 0.0f;
    for (const Node& n : g.nodes) if (n.type == "comment") top = std::max(top, nodeSize(n).y);
    for (Node& n : g.nodes) {
        if (n.type != "comment") continue;
        n.pos = glm::vec2(x, -top - 40.0f);
        x += nodeSize(n).x + 40.0f;
    }
}

// --- Generating -------------------------------------------------------------------------

const char* Gen::glslType(Type t) {
    switch (t) {
        case Type::Float:   return "float";
        case Type::Vec2:    return "vec2";
        case Type::Vec3:    return "vec3";
        case Type::Vec4:    return "vec4";
        case Type::Texture: return "sampler2D";
        case Type::Any:     return "float";
    }
    return "float";
}

std::string Gen::literal(Type t, const glm::vec4& v) {
    switch (t) {
        case Type::Vec2: return "vec2(" + number(v.x) + ", " + number(v.y) + ")";
        case Type::Vec3: return "vec3(" + number(v.x) + ", " + number(v.y) + ", " + number(v.z) + ")";
        case Type::Vec4: return "vec4(" + number(v.x) + ", " + number(v.y) + ", " + number(v.z) + ", " +
                                number(v.w) + ")";
        default:         return number(v.x);
    }
}

std::string Gen::convert(const std::string& e, Type from, Type to) {
    if (from == Type::Any) from = Type::Float;
    if (to == Type::Any || from == to) return e;
    const int a = components(from), b = components(to);
    if (a == 0 || b == 0) return e;   // textures only ever meet textures
    if (a == 1) return std::string(glslType(to)) + "(" + e + ")";
    if (b == 1) return "(" + e + ").x";
    if (b < a) return "(" + e + ")." + std::string("xyzw").substr(0, static_cast<std::size_t>(b));
    // Padded: zeros, and a w of 1 (a colour's alpha, a point's w).
    if (a == 2 && b == 3) return "vec3(" + e + ", 0.0)";
    if (a == 2 && b == 4) return "vec4(" + e + ", 0.0, 1.0)";
    return "vec4(" + e + ", 1.0)";   // 3 -> 4
}

Type Gen::inType(const Node& n, int pin) const {
    const NodeDef* d = find(n.type);
    if (!d || pin >= static_cast<int>(d->ins.size())) return Type::Float;
    const Type t = d->ins[static_cast<std::size_t>(pin)].type;
    return t == Type::Any ? anyType(n) : t;
}

Type Gen::anyType(const Node& n) const { return widestAny(m_g, n, 0); }

std::string Gen::in(const Node& n, int pin) { return in(n, pin, inType(n, pin)); }

std::string Gen::in(const Node& n, int pin, Type as) {
    if (const Link* l = m_g.linkInto(n.id, pin)) {
        const Node* src = m_g.node(l->fromNode);
        const auto it = exprOf.find(key(l->fromNode, l->fromPin));
        if (src && it != exprOf.end())
            return convert(it->second, outputType(m_g, *src, l->fromPin), as);
    }
    const NodeDef* d = find(n.type);
    if (d && pin < static_cast<int>(d->ins.size())) {
        const PinDef& p = d->ins[static_cast<std::size_t>(pin)];
        const char* e = m_kind == Kind::Surface ? p.defSurface : p.defPost;
        if (e) return convert(e, p.type, as);
    }
    const glm::vec4 v = pin < static_cast<int>(n.values.size()) ? n.values[static_cast<std::size_t>(pin)]
                                                               : glm::vec4(0.0f);
    return literal(as, v);
}

std::string Gen::paramName(const Node& n) const {
    // A GLSL identifier: letters, digits, underscores, not starting with a digit
    // and never one of the engine's own (fz_, gl_).
    std::string s;
    for (char c : n.name)
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') s += c;
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0])) || s.rfind("fz_", 0) == 0 ||
        s.rfind("gl_", 0) == 0)
        s = "uParam" + std::to_string(n.id);
    return s;
}

CompileResult compile(const Graph& g, Kind kind, PostStage stage) {
    CompileResult r;
    const Node* out = g.output(kind);
    if (!out) {
        r.error = kind == Kind::Surface ? "The graph has no Surface output node."
                                        : "The graph has no Post output node.";
        return r;
    }
    // The nodes the output depends on, each after everything it reads.
    std::vector<const Node*> order;
    std::map<int, int> state;   // 1 visiting, 2 done
    bool loop = false;
    std::function<void(const Node&)> visit = [&](const Node& n) {
        int& s = state[n.id];
        if (s == 2) return;
        if (s == 1) { loop = true; r.errorNode = n.id; return; }
        s = 1;
        for (const Link& l : g.links)
            if (l.toNode == n.id)
                if (const Node* src = g.node(l.fromNode)) visit(*src);
        s = 2;
        order.push_back(&n);
    };
    visit(*out);
    if (loop) { r.error = "The graph runs in a circle."; return r; }

    Gen gen(g, kind, stage);
    std::string decls, body;
    std::map<std::string, std::string> declared;   // uniform name -> its declaration's type
    for (const Node* n : order) {
        const NodeDef* d = find(n->type);
        if (!d) continue;
        if ((kind == Kind::Surface && !d->forSurface) || (kind == Kind::Post && !d->forPost)) {
            r.error = std::string("'") + d->title + "' cannot be used in a " +
                      (kind == Kind::Surface ? "material." : "post effect.");
            r.errorNode = n->id;
            return r;
        }
        if (d->isOutput) continue;
        // Every texture input has to be wired: a sampler has no value to type in.
        for (std::size_t i = 0; i < d->ins.size(); ++i)
            if (d->ins[i].type == Type::Texture && !g.linkInto(n->id, static_cast<int>(i))) {
                r.error = std::string("'") + d->title + "' needs a Texture parameter wired into it.";
                r.errorNode = n->id;
                return r;
            }
        if (d->isParameter) {
            const std::string name = gen.paramName(*n);
            const Type t = d->outs[0].type;
            const std::string glsl = Gen::glslType(t);
            const auto it = declared.find(name);
            if (it != declared.end()) {
                if (it->second != glsl) {
                    r.error = "Two parameters are called '" + name + "' but are of different types.";
                    r.errorNode = n->id;
                    return r;
                }
            } else {
                declared[name] = glsl;
                std::string ann;
                if (d->isColour) ann += " @color";
                if (n->hasRange && t == Type::Float)
                    ann += " @range(" + number(n->range.x) + ", " + number(n->range.y) + ")";
                if (t != Type::Texture) {
                    const glm::vec4 v = n->values.empty() ? glm::vec4(0.0f) : n->values[0];
                    const int k = d->isColour ? 3 : components(t);
                    ann += " @default(";
                    for (int i = 0; i < k; ++i) ann += (i ? ", " : "") + number(v[i]);
                    ann += ")";
                }
                if (!n->label.empty()) ann += " @label(" + n->label + ")";
                decls += "uniform " + glsl + " " + name + ";" + (ann.empty() ? "" : "  //" + ann) + "\n";
            }
        }
        if (d->temp) {
            const auto [tt, te] = d->temp(gen, *n);
            body += "    " + std::string(Gen::glslType(tt)) + " n" + std::to_string(n->id) + "_t = " + te + ";\n";
        }
        if (!d->emit) continue;
        const std::vector<std::string> ex = d->emit(gen, *n);
        for (std::size_t p = 0; p < ex.size() && p < d->outs.size(); ++p) {
            const Type t = outputType(g, *n, static_cast<int>(p));
            if (t == Type::Texture) {
                // A sampler cannot be copied into a variable: it is used by name.
                gen.exprOf[key(n->id, static_cast<int>(p))] = ex[p];
                continue;
            }
            const std::string var = "n" + std::to_string(n->id) + "_" + std::to_string(p);
            body += "    " + std::string(Gen::glslType(t)) + " " + var + " = " + ex[p] + ";\n";
            gen.exprOf[key(n->id, static_cast<int>(p))] = var;
        }
    }

    std::string code = "// Written from a node graph. Edit the graph -- this text is made again from it.\n";
    if (!decls.empty()) code += "\n" + decls;
    if (kind == Kind::Surface) {
        static const char* fields[] = {"albedo", "alpha", "normal", "roughness", "metallic",
                                       "occlusion", "emission"};
        code += "\nvoid surface(inout Surface s) {\n" + body;
        for (int i = 0; i < 7; ++i) {
            if (!g.linkInto(out->id, i)) continue;
            std::string e = gen.in(*out, i);
            if (i == 2) e = "normalize(" + e + ")";
            code += "    s." + std::string(fields[i]) + " = " + e + ";\n";
        }
        code += "}\n";
    } else {
        code += "\nvec4 effect(vec2 uv) {\n" + body;
        const std::string col = g.linkInto(out->id, 0) ? gen.in(*out, 0) : "fz_scene(uv)";
        const std::string op  = gen.in(*out, 1);
        code += "    return vec4(" + col + ", " + op + ");\n}\n";
    }
    r.ok = true;
    r.code = code;
    return r;
}

} // namespace shadergraph
