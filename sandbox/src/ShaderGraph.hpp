#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "CustomShader.hpp"

// --- Shader graphs ----------------------------------------------------------------
//
// A custom shader (CustomShader.hpp) drawn as nodes and wires instead of typed.
// The graph is a COMPILER FRONT END, nothing more: it turns into exactly the
// GLSL a person would have written -- `void surface(inout Surface s)` for a
// material, `vec4 effect(vec2 uv)` for a post pass, parameters as annotated
// uniforms -- and that text goes through the same compiler, the same error
// report and the same library as typed code. So a graph can be shown as code at
// any time, turned into code for good, and nothing a graph does is out of reach
// of someone typing.
//
// Values have types: float, vec2, vec3, vec4, and textures. A wire between two
// different vector types converts the way GLSL people convert by hand -- a
// float fills every component, a longer vector is cut, a shorter one is padded
// (with 0, and with 1 for the w of a colour) -- so any output can be wired into
// any input except a texture. Math nodes take whatever they are given: their
// result is the widest of their inputs (a float times a colour is a colour).
namespace shadergraph {

enum class Type { Float = 1, Vec2 = 2, Vec3 = 3, Vec4 = 4, Texture = 10, Any = 0 };
const char* typeName(Type t);
int components(Type t);   // 1..4, 0 for a texture

// One input or output of a node type. An input's default is what it takes while
// nothing is wired into it (edited on the node).
struct PinDef {
    const char* name;
    Type        type;
    glm::vec4   def{0.0f};
    // Unwired, the input reads this instead of a value of its own: a UV input
    // takes the mesh's UVs (s.uv), not (0, 0). Per kind, as the two functions
    // name their inputs differently.
    const char* defSurface = nullptr;
    const char* defPost    = nullptr;
};

struct Node;
class Gen;

// What a node type is: its pins, where it may be used, and how it compiles.
struct NodeDef {
    const char*         type;      // stable id, written to the file
    const char*         title;
    const char*         category;
    const char*         help;
    std::vector<PinDef> ins;
    std::vector<PinDef> outs;
    // Which shader kinds may use it (a Fresnel means nothing to a post pass).
    bool forSurface = true;
    bool forPost    = true;
    // Per output: the GLSL expression it stands for, given the generator (for its
    // inputs' expressions and resolved types).
    std::function<std::vector<std::string>(Gen&, const Node&)> emit;
    // A value several outputs share (a texture read, a cell lookup): computed
    // once into a temporary, which the outputs' expressions name as $t.
    std::function<std::pair<Type, std::string>(Gen&, const Node&)> temp;
    // Kinds of node with settings of their own beyond pin defaults.
    bool isParameter = false;   // declares a uniform (its name, label, range)
    bool isOutput    = false;   // the graph's end
    bool isColour    = false;   // its value is picked as a colour (sRGB)
};
const std::vector<NodeDef>& catalogue();
const NodeDef* find(const std::string& type);

// A placed node. `values` hold the unwired inputs' values (and a constant's or a
// parameter's own value, in values[0] when it has no inputs).
struct Node {
    int                    id = 0;
    std::string            type;
    glm::vec2              pos{0.0f};
    std::vector<glm::vec4> values;
    // Parameters: the uniform's name, its label, its range.
    std::string            name;
    std::string            label;
    bool                   hasRange = false;
    glm::vec2              range{0.0f, 1.0f};
    // A small free-text note shown on the node (a comment node's text).
    std::string            note;
};

struct Link {
    int fromNode = 0, fromPin = 0;
    int toNode = 0, toPin = 0;
};

struct Graph {
    std::vector<Node> nodes;
    std::vector<Link> links;
    int               nextId = 1;

    Node*       node(int id);
    const Node* node(int id) const;
    // The wire into an input, or null.
    const Link* linkInto(int nodeId, int pin) const;
    // A new node of `type` at `pos` with its defaults; returns its id.
    int  add(const std::string& type, glm::vec2 pos);
    void remove(int nodeId);
    // Wire output (from, fromPin) into input (to, toPin), replacing what was in
    // it. False (and nothing changed) if the types cannot meet or it would close
    // a loop.
    bool connect(int from, int fromPin, int to, int toPin, std::string* why = nullptr);
    void disconnect(int nodeId, int pin);   // the wire into that input
    bool wouldLoop(int from, int to) const;
    // The output node of the graph's kind, or null.
    const Node* output(customshader::Kind kind) const;
};

nlohmann::json toJson(const Graph& g);
bool fromJson(const nlohmann::json& j, Graph& g);

// A new graph that does what a template of its kind would start with: the
// material passed through (surface) or the picture passed through (post).
Graph starter(customshader::Kind kind);

// The size a node is drawn at on the canvas, unzoomed: the grid Arrange and the
// examples lay graphs out on (ShaderGraphCanvas draws with the same numbers).
constexpr float kNodeWidth  = 176.0f;
constexpr float kNodeHeader = 24.0f;
constexpr float kNodeRow    = 21.0f;
glm::vec2 nodeSize(const Node& n);
// Lay the graph out in columns by how far each node is from the output, the
// output on the right, each column centred on the tallest; comment nodes go in
// a row above it all. What reaches nothing stands in a column on the far left.
void layout(Graph& g, customshader::Kind kind);

// --- Examples -------------------------------------------------------------------
// Finished graphs to start from and to learn by (File > New ... > the examples):
// each one a working shader of a few nodes with a comment saying how it works,
// parameters named and labelled the way a person would. Built in code, so a
// change to a node type that breaks one breaks customshadercheck, not a file
// nobody opens.
struct Example {
    const char*             name;
    const char*             help;
    customshader::Kind      kind;
    customshader::PostStage stage = customshader::PostStage::Hdr;   // post only
    Graph (*build)();
};
const std::vector<Example>& examples();
// Every example built once more, and the problems met (a wire that would not
// connect, a node type that is gone); empty when each is as written. For the
// check harness.
std::vector<std::string> exampleProblems();

// Can a wire carry a value of type `from` into an input of type `to`?
bool compatible(Type from, Type to);
// The type a node's output resolves to (Any outputs: the widest input).
Type outputType(const Graph& g, const Node& n, int pin);

struct CompileResult {
    bool        ok = false;
    std::string code;              // the GLSL
    std::string error;             // why not
    int         errorNode = 0;     // the node it is about (0: the graph)
};
// `stage` matters to colours only: before the tonemap a picked colour is made
// linear, after it the picture is display values and it is used as picked.
CompileResult compile(const Graph& g, customshader::Kind kind,
                      customshader::PostStage stage = customshader::PostStage::Hdr);

// The generator, as node types see it while they emit.
class Gen {
public:
    Gen(const Graph& g, customshader::Kind kind, customshader::PostStage stage)
        : m_g(g), m_kind(kind), m_stage(stage) {}
    // Input `pin` of `n` as an expression of the pin's own type (or of `as`).
    std::string in(const Node& n, int pin);
    std::string in(const Node& n, int pin, Type as);
    // The resolved type of input `pin` (for Any inputs: what is wired in).
    Type        inType(const Node& n, int pin) const;
    // The widest type over a node's Any inputs (Float if none is wired).
    Type        anyType(const Node& n) const;
    customshader::Kind      kind() const { return m_kind; }
    customshader::PostStage stage() const { return m_stage; }
    // GLSL for a literal of `t` from a vec4.
    static std::string literal(Type t, const glm::vec4& v);
    static std::string convert(const std::string& expr, Type from, Type to);
    static const char* glslType(Type t);
    // The uniform name a parameter node declares.
    std::string paramName(const Node& n) const;

    // Filled while compiling.
    std::vector<std::string> vars;   // "n12_0" per (node, output)
    std::map<long long, std::string> exprOf;   // (node << 8 | pin) -> variable

private:
    const Graph& m_g;
    customshader::Kind      m_kind;
    customshader::PostStage m_stage;
};

} // namespace shadergraph
