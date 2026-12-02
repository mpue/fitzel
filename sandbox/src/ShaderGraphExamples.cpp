// The node graph examples (ShaderGraph.hpp, File > New ... in the Shader Editor):
// each one wired here the way a person would wire it on the canvas, laid out by
// the same Arrange, with a comment node that says how it works.
#include "ShaderGraph.hpp"

#include <initializer_list>
#include <utility>

namespace shadergraph {

namespace {

using customshader::Kind;
using customshader::PostStage;

std::vector<std::string> g_problems;

// A node's output.
struct Out {
    int node = 0;
    int pin  = 0;
};

// An input as it is given: wired from an output, a value typed on the node, or
// (kDefault) left as the node type has it -- for a UV that is the mesh's UVs.
struct In {
    In(Out o) : out(o), wired(true) {}
    In(float f) : value(f) {}
    In(glm::vec2 v) : value(v, 0.0f, 0.0f) {}
    In(glm::vec3 v) : value(v, 0.0f) {}
    Out       out;
    glm::vec4 value{0.0f};
    bool      wired = false;
    bool      keep  = false;
};
In defaultIn() {
    In i(0.0f);
    i.keep = true;
    return i;
}
const In kDefault = defaultIn();

class Build {
public:
    Build(const char* name, Kind kind) : m_name(name), m_kind(kind) {}

    // A node of `type` with its inputs given in order; returns its id.
    int make(const char* type, std::initializer_list<In> ins = {}) {
        const int id = m_g.add(type, {0.0f, 0.0f});
        if (!id) {
            problem(std::string("no node type '") + type + "'");
            return 0;
        }
        int pin = 0;
        for (const In& in : ins) give(id, pin++, in);
        return id;
    }
    // The same, for a node whose first output is the one wanted.
    Out op(const char* type, std::initializer_list<In> ins = {}) { return {make(type, ins), 0}; }

    Out number(float v) {
        const int id = make("number");
        if (Node* n = m_g.node(id)) n->values[0] = glm::vec4(v);
        return {id, 0};
    }
    // Vector constants are nodes of their own: a value typed into a math node's
    // input takes the node's type, which only wires decide.
    Out vec2(float x, float y) { return constant("vec2", glm::vec4(x, y, 0.0f, 0.0f)); }
    Out vec3(float x, float y, float z) { return constant("vec3", glm::vec4(x, y, z, 0.0f)); }
    // A colour as picked (sRGB).
    Out colour(float r, float g, float b) { return constant("colour", glm::vec4(r, g, b, 1.0f)); }

    // A parameter: the uniform's name, the label a material shows, its default
    // and (numbers) its range.
    Out param(const char* type, const char* name, const char* label, glm::vec4 def,
              glm::vec2 range = glm::vec2(0.0f), bool ranged = false) {
        const int id = make(type);
        if (Node* n = m_g.node(id)) {
            n->name     = name;
            n->label    = label;
            n->values[0] = def;
            n->hasRange = ranged;
            n->range    = range;
        }
        return {id, 0};
    }
    Out number(const char* name, const char* label, float def, float lo, float hi) {
        return param("param_number", name, label, glm::vec4(def), {lo, hi}, true);
    }
    Out colour(const char* name, const char* label, float r, float g, float b) {
        return param("param_colour", name, label, glm::vec4(r, g, b, 1.0f));
    }

    // The graph's end, its inputs given by pin. A number given there becomes a
    // Number node: an output's own fields are not written unless wired.
    void output(std::initializer_list<std::pair<int, In>> pins) {
        const int id = make(m_kind == Kind::Surface ? "surface_output" : "post_output");
        for (const auto& [pin, in] : pins) {
            if (in.wired) wire(in.out, id, pin);
            else if (!in.keep) wire(number(in.value.x), id, pin);
        }
    }

    void note(const char* text) {
        const int id = make("comment");
        if (Node* n = m_g.node(id)) n->note = text;
    }

    Graph done() {
        layout(m_g, m_kind);
        return m_g;
    }

private:
    Out constant(const char* type, glm::vec4 v) {
        const int id = make(type);
        if (Node* n = m_g.node(id)) n->values[0] = v;
        return {id, 0};
    }
    void give(int node, int pin, const In& in) {
        if (in.keep) return;
        if (in.wired) {
            wire(in.out, node, pin);
            return;
        }
        Node* n = m_g.node(node);
        if (!n || pin >= static_cast<int>(n->values.size())) {
            problem("a value for an input the node does not have");
            return;
        }
        n->values[static_cast<std::size_t>(pin)] = in.value;
    }
    void wire(Out from, int to, int toPin) {
        std::string why;
        if (!m_g.connect(from.node, from.pin, to, toPin, &why)) problem("a wire would not connect: " + why);
    }
    void problem(const std::string& what) { g_problems.push_back(std::string(m_name) + ": " + what); }

    const char* m_name;
    Kind        m_kind;
    Graph       m_g;
};

// --- Materials -----------------------------------------------------------------------

Graph lavaFlow() {
    Build b("Lava flow", Kind::Surface);
    b.note("Lava flow\n"
           "Fractal noise over the world position, drifting\n"
           "with time. Where a finer noise rises through\n"
           "0.55..0.75 the crust cracks open and glows.\n"
           "Emission is light of its own: the bloom picks\n"
           "it up and it stays bright in the dark.");
    const Out scale = b.number("uScale", "Scale", 1.5f, 0.1f, 10.0f);
    const Out speed = b.number("uSpeed", "Flow speed", 0.15f, 0.0f, 2.0f);
    const Out hot   = b.colour("uHot", "Glow colour", 1.0f, 0.45f, 0.1f);
    const Out glow  = b.number("uGlow", "Glow", 6.0f, 0.0f, 20.0f);
    const Out drift = b.op("multiply", {b.vec3(0.4f, 1.0f, 0.6f), b.op("multiply", {b.op("time"), speed})});
    const Out p     = b.op("add", {b.op("multiply", {b.op("position"), scale}), drift});
    const Out flow  = b.op("fbm", {p, 1.0f, 5.0f});
    const Out fine  = b.op("fbm", {b.op("add", {b.op("multiply", {p, 2.0f}), flow}), 1.0f, 4.0f});
    const Out cracks = b.op("smoothstep", {0.55f, 0.75f, fine});
    const Out heat  = b.op("multiply", {b.op("multiply", {hot, glow}),
                                        b.op("multiply", {cracks, b.op("remap", {flow, 0.0f, 1.0f, 0.6f, 1.0f})})});
    b.output({{0, b.colour(0.08f, 0.07f, 0.06f)},
              {3, b.op("mix", {0.85f, 0.4f, cracks})},
              {6, heat}});
    return b.done();
}

Graph snowCover() {
    Build b("Snow cover", Kind::Surface);
    b.note("Snow cover\n"
           "What faces up turns white: the normal's Y (1 is\n"
           "straight up), wobbled by fractal noise, through a\n"
           "smooth step that Amount slides down. Under the\n"
           "snow the material stays as the Materials panel\n"
           "made it, texture and all; the snow smooths its\n"
           "normal map out and is never metal.");
    const Out amount = b.number("uAmount", "Amount", 0.5f, 0.0f, 1.0f);
    const Out snow   = b.colour("uSnow", "Snow colour", 0.92f, 0.95f, 1.0f);
    const int mat    = b.make("material");
    const int nrm    = b.make("normal");
    const Out up     = {b.make("split", {Out{nrm, 0}}), 1};
    const Out wobble = b.op("multiply", {b.op("subtract", {b.op("fbm", {kDefault, 3.0f, 4.0f}), 0.5f}), 0.9f});
    const Out edge   = b.op("remap", {amount, 0.0f, 1.0f, 1.0f, -0.4f});
    const Out cover  = b.op("smoothstep", {edge, b.op("add", {edge, 0.12f}), b.op("add", {up, wobble})});
    b.output({{0, b.op("mix", {Out{mat, 0}, snow, cover})},
              {2, b.op("mix", {Out{nrm, 0}, Out{nrm, 1}, cover})},
              {3, b.op("mix", {Out{mat, 2}, 0.6f, cover})},
              {4, b.op("multiply", {Out{mat, 3}, b.op("one_minus", {cover})})}});
    return b.done();
}

Graph rust() {
    Build b("Rust", Kind::Surface);
    b.note("Rust\n"
           "Large patches of fractal noise with fine pitting\n"
           "laid on top. One mask -- the smooth step -- drives\n"
           "three outputs at once: bare metal is shiny and\n"
           "metallic, rust is a rough brown dielectric.\n"
           "Rust slides how far it has eaten in.");
    const Out scale  = b.number("uScale", "Scale", 1.2f, 0.1f, 10.0f);
    const Out amount = b.number("uRust", "Rust", 0.5f, 0.0f, 1.0f);
    const Out metal  = b.colour("uMetal", "Metal colour", 0.72f, 0.72f, 0.74f);
    const Out patches = b.op("fbm", {kDefault, scale, 5.0f});
    const Out pits    = b.op("noise", {kDefault, 25.0f});
    const Out edge    = b.op("remap", {amount, 0.0f, 1.0f, 0.75f, 0.25f});
    const Out rusty   = b.op("smoothstep", {edge, b.op("add", {edge, 0.1f}),
                                            b.op("add", {patches, b.op("multiply", {pits, 0.15f})})});
    const Out brown   = b.op("mix", {b.colour(0.42f, 0.17f, 0.07f), b.colour(0.22f, 0.08f, 0.035f), pits});
    b.output({{0, b.op("mix", {metal, brown, rusty})},
              {3, b.op("mix", {0.28f, 0.92f, rusty})},
              {4, b.op("one_minus", {rusty})}});
    return b.done();
}

Graph tiles() {
    Build b("Tiles", Kind::Surface);
    b.note("Tiles\n"
           "The UVs times Tiles: Floor numbers each tile,\n"
           "Fraction is where in its tile a pixel is. The\n"
           "nearer of the four edges decides tile or grout,\n"
           "a random value per tile number shifts its hue\n"
           "and brightness. The grout is rough and takes\n"
           "less of the sky's light (Occlusion).");
    const Out count = b.number("uTiles", "Tiles", 4.0f, 1.0f, 24.0f);
    const Out grout = b.number("uGrout", "Grout width", 0.04f, 0.0f, 0.2f);
    const Out glaze = b.colour("uTile", "Tile colour", 0.66f, 0.34f, 0.22f);
    const Out t     = b.op("multiply", {b.op("uv"), count});
    const Out f     = b.op("fraction", {t});
    const int sides = b.make("split", {b.op("minimum", {f, b.op("one_minus", {f})})});
    const Out edge  = b.op("minimum", {Out{sides, 0}, Out{sides, 1}});
    const Out tile  = b.op("smoothstep", {grout, b.op("add", {grout, 0.015f}), edge});
    const Out r     = b.op("random", {b.op("floor", {t}), 1.0f});
    const Out varied = b.op("hsv", {glaze, b.op("remap", {r, 0.0f, 1.0f, -0.012f, 0.012f}), 1.0f,
                                    b.op("remap", {r, 0.0f, 1.0f, 0.8f, 1.1f})});
    b.output({{0, b.op("mix", {b.colour(0.5f, 0.48f, 0.45f), varied, tile})},
              {3, b.op("mix", {0.9f, 0.3f, tile})},
              {5, b.op("mix", {0.45f, 1.0f, tile})}});
    return b.done();
}

Graph forceField() {
    Build b("Force field", Kind::Surface);
    b.note("Force field\n"
           "Light of its own from three things added up: the\n"
           "rim (Fresnel), the edges of drifting cells, and a\n"
           "wave that runs up the object (a sine of height\n"
           "minus time, sharpened by a power). Opaque it is a\n"
           "glowing shell; set the material's Alpha mode to\n"
           "Blend and only the light stays.");
    const Out tint   = b.colour("uColour", "Colour", 0.25f, 0.75f, 1.0f);
    const Out bright = b.number("uIntensity", "Brightness", 4.0f, 0.0f, 20.0f);
    const Out sharp  = b.number("uPower", "Rim sharpness", 2.5f, 0.5f, 8.0f);
    const Out size   = b.number("uCells", "Cells", 10.0f, 2.0f, 40.0f);
    const Out rim    = b.op("fresnel", {sharp});
    const int cells  = b.make("voronoi", {b.op("panner", {kDefault, glm::vec2(0.0f, 0.04f)}), size});
    const Out lines  = b.op("smoothstep", {0.45f, 0.62f, Out{cells, 0}});
    const Out height = {b.make("split", {b.op("position")}), 1};
    const Out wave   = b.op("power", {b.op("remap", {b.op("sine", {b.op("subtract", {b.op("multiply", {height, 3.0f}),
                                                                                    b.op("multiply", {b.op("time"), 2.0f})})}),
                                                     -1.0f, 1.0f, 0.0f, 1.0f}),
                                      8.0f});
    const Out energy = b.op("add", {b.op("add", {rim, b.op("multiply", {lines, 0.5f})}),
                                    b.op("multiply", {wave, 0.6f})});
    b.output({{0, b.colour(0.02f, 0.03f, 0.05f)},
              {1, b.op("saturate", {b.op("add", {energy, 0.1f})})},
              {3, 0.2f},
              {4, 0.0f},
              {6, b.op("multiply", {b.op("multiply", {tint, bright}), energy})}});
    return b.done();
}

// --- Post ------------------------------------------------------------------------------

Graph vignetteGrain() {
    Build b("Vignette and grain", Kind::Post);
    b.note("Vignette and grain (after the tonemap)\n"
           "Radial is 0 in the middle and grows to the\n"
           "corners: through a smooth step it darkens them.\n"
           "The grain is a random value per pixel and per\n"
           "frame (24 a second): pixel coordinates are the\n"
           "UV times the resolution, the frame its Z.");
    const Out vig   = b.number("uVignette", "Vignette", 0.45f, 0.0f, 1.0f);
    const Out grain = b.number("uGrain", "Grain", 0.04f, 0.0f, 0.3f);
    const int ramp  = b.make("gradient");
    const Out dark  = b.op("multiply", {b.op("smoothstep", {0.5f, 1.5f, Out{ramp, 2}}), vig});
    const Out pic   = b.op("multiply", {b.op("scene"), b.op("one_minus", {dark})});
    const int px    = b.make("split", {b.op("multiply", {b.op("uv"), b.op("screen")})});
    const Out frame = b.op("floor", {b.op("multiply", {b.op("time"), 24.0f})});
    const int cell  = b.make("combine", {Out{px, 0}, Out{px, 1}, frame, 1.0f});
    const Out noise = b.op("random", {Out{cell, 1}, 1.0f});
    b.output({{0, b.op("add", {pic, b.op("multiply", {b.op("subtract", {noise, 0.5f}), grain})})}});
    return b.done();
}

Graph depthHaze() {
    Build b("Depth haze", Kind::Post);
    b.note("Depth haze (before the tonemap)\n"
           "Scene depth gives each pixel's distance in\n"
           "metres. Past Starts at, the haze closes in as\n"
           "1 - 0.5^(distance x density): halfway every\n"
           "1/density metres (20 m as it comes; a wide\n"
           "landscape wants less). The sky is left as it\n"
           "is (Sky is 1 there).");
    const Out start   = b.number("uStart", "Starts at (m)", 2.0f, 0.0f, 300.0f);
    const Out density = b.number("uDensity", "Density", 0.05f, 0.0f, 0.2f);
    const Out haze    = b.colour("uHaze", "Haze colour", 0.65f, 0.72f, 0.82f);
    const Out bright  = b.number("uBrightness", "Brightness", 1.0f, 0.0f, 10.0f);
    const int depth   = b.make("depth");
    const Out beyond  = b.op("maximum", {b.op("subtract", {Out{depth, 0}, start}), 0.0f});
    const Out thick   = b.op("one_minus", {b.op("power", {0.5f, b.op("multiply", {beyond, density})})});
    const Out amount  = b.op("multiply", {thick, b.op("one_minus", {Out{depth, 2}})});
    b.output({{0, b.op("mix", {b.op("scene"), b.op("multiply", {haze, bright}), amount})}});
    return b.done();
}

Graph posterize() {
    Build b("Posterize", Kind::Post);
    b.note("Posterize (after the tonemap)\n"
           "The brightness rounded to a few steps, and the\n"
           "colour scaled by how much the rounding moved it:\n"
           "flat bands of light like a print, the hues kept.\n"
           "Saturation turns the colour up afterwards.");
    const Out steps = b.number("uSteps", "Steps", 4.0f, 2.0f, 12.0f);
    const Out sat   = b.number("uSaturation", "Saturation", 1.2f, 0.0f, 2.0f);
    const Out pic   = b.op("scene");
    const Out lum   = b.op("luminance", {pic});
    const Out level = b.op("divide", {b.op("floor", {b.op("add", {b.op("multiply", {lum, steps}), 0.5f})}), steps});
    const Out flat  = b.op("multiply", {pic, b.op("divide", {level, b.op("maximum", {lum, 0.001f})})});
    b.output({{0, b.op("hsv", {flat, 0.0f, sat, 1.0f})}});
    return b.done();
}

Graph heatShimmer() {
    Build b("Heat shimmer", Kind::Post);
    b.note("Heat shimmer (before the tonemap)\n"
           "The picture read at a UV pushed about by two\n"
           "noises sliding upwards, like air over hot ground.\n"
           "A vertical gradient keeps it to the lower part of\n"
           "the screen (Reaches up to). Scene colour takes any\n"
           "UV wired into it.");
    const Out strength = b.number("uStrength", "Strength", 0.008f, 0.0f, 0.03f);
    const Out reach    = b.number("uHeight", "Reaches up to", 0.6f, 0.05f, 1.0f);
    const Out pan      = b.op("panner", {kDefault, glm::vec2(0.0f, -0.12f)});
    const Out a        = b.op("noise", {pan, 30.0f});
    const Out c        = b.op("noise", {b.op("add", {pan, b.vec2(3.7f, 1.9f)}), 30.0f});
    const int push     = b.make("combine", {b.op("subtract", {a, 0.5f}), b.op("subtract", {c, 0.5f}), 0.0f, 1.0f});
    const int ramp     = b.make("gradient");
    const Out low      = b.op("one_minus", {b.op("smoothstep", {0.0f, reach, Out{ramp, 1}})});
    const Out uv       = b.op("add", {b.op("uv"), b.op("multiply", {Out{push, 2}, b.op("multiply", {strength, low})})});
    b.output({{0, b.op("scene", {uv})}});
    return b.done();
}

} // namespace

const std::vector<Example>& examples() {
    static const std::vector<Example> list = {
        {"Lava flow", "Glowing cracks drifting through a dark crust (noise, time, emission).",
         Kind::Surface, PostStage::Hdr, lavaFlow},
        {"Snow cover", "Snow on whatever faces up, over the material's own look (normal, material input).",
         Kind::Surface, PostStage::Hdr, snowCover},
        {"Rust", "Rust patches eating into bare metal: one mask, three outputs.",
         Kind::Surface, PostStage::Hdr, rust},
        {"Tiles", "Glazed tiles in grout, each a little different (UV, floor, fraction, random).",
         Kind::Surface, PostStage::Hdr, tiles},
        {"Force field", "A glowing shell: rim light, drifting cells, a wave running up.",
         Kind::Surface, PostStage::Hdr, forceField},
        {"Vignette and grain", "Darker corners and film grain, after the tonemap.",
         Kind::Post, PostStage::Display, vignetteGrain},
        {"Depth haze", "Haze that closes in with distance, sky untouched (scene depth).",
         Kind::Post, PostStage::Hdr, depthHaze},
        {"Posterize", "Flat bands of light, the hues kept, after the tonemap.",
         Kind::Post, PostStage::Display, posterize},
        {"Heat shimmer", "The lower picture wavering like air over hot ground (UV into Scene colour).",
         Kind::Post, PostStage::Hdr, heatShimmer},
    };
    return list;
}

std::vector<std::string> exampleProblems() {
    g_problems.clear();
    for (const Example& e : examples()) e.build();
    return g_problems;
}

} // namespace shadergraph
