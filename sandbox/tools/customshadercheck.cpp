// customshadercheck -- custom shaders (CustomShader.hpp, ShaderGraph.hpp) against
// a real device: every template compiles, every node of the graph catalogue
// compiles in a graph of each kind it is meant for, a compiler message lands on
// the user's own line, parameters are read from their annotations, files and
// graphs survive a round trip, and a material and a post pass actually draw.
//
// Run it under both backends -- the same GLSL goes to NVIDIA's GL compiler and
// to glslang, and they disagree about more than one would hope:
//
//   cd build/linux/bin && ./customshadercheck [outDir]
//   cd build/linux/bin && FITZEL_RHI=vulkan ./customshadercheck [outDir]
//
// Pictures (a lava sphere, a graph material, a post pass, every node graph
// example) go to outDir if given, the examples as .fshader files to outDir/examples.
// Exits non-zero on the first kind of failure it counts.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include <fitzel/core/Window.hpp>
#include <fitzel/graphics/Material.hpp>
#include <fitzel/graphics/Shader.hpp>
#include <fitzel/rhi/Device.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "../src/CustomShader.hpp"
#include "../src/ShaderGraph.hpp"
#include "../src/ShaderPreview.hpp"

namespace cs = customshader;
namespace sg = shadergraph;

namespace {

int g_fail = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "[ ok ]" : "[FAIL]", what.c_str());
    if (!ok) ++g_fail;
}

void dumpDiags(const std::vector<cs::Diagnostic>& d) {
    for (const cs::Diagnostic& x : d)
        std::printf("         line %d: %s%s\n", x.line, x.error ? "" : "(warning) ", x.text.c_str());
}

// The standard values a material puts on its program (SceneSubmit's).
void standardMaterial(fitzel::Material& m, glm::vec3 albedo, float rough, float metal) {
    m.set("uColorMode", 0).set("uAlbedo", albedo).set("uRoughness", rough)
     .set("uReflectivity", metal).set("uHasNormalMap", 0).set("uHasOrmMap", 0)
     .set("uWaterLevel", -1.0e4f).set("uWetness", 0.0f).set("uMeshPaint", 0)
     .set("uAlphaCutout", 0).set("uWindowGrid", 0).set("uHasEmissionMap", 0)
     .set("uGlass", 0).set("uDoubleSided", 0);
}

bool writePng(const std::string& dir, const char* name, ShaderPreview& p) {
    if (dir.empty()) return true;
    std::vector<unsigned char> px = p.read();
    stbi_flip_vertically_on_write(1);
    const std::string file = dir + "/" + name;
    return stbi_write_png(file.c_str(), p.width(), p.height(), 4, px.data(), p.width() * 4) != 0;
}

// Mean of a channel over the picture, 0..1.
float meanChannel(const std::vector<unsigned char>& px, int c) {
    double s = 0.0;
    for (std::size_t i = static_cast<std::size_t>(c); i < px.size(); i += 4) s += px[i];
    return static_cast<float>(s / (px.size() / 4) / 255.0);
}

} // namespace

int main(int argc, char** argv) {
    const std::string outDir = argc > 1 ? argv[1] : "";
    std::unique_ptr<fitzel::Window> window;
    try {
        fitzel::WindowConfig cfg;
        cfg.width = 64; cfg.height = 64; cfg.title = "customshadercheck";
        cfg.vsync = false; cfg.visible = false;
        window = std::make_unique<fitzel::Window>(cfg);
    } catch (const std::exception& e) {
        std::printf("no device: %s\n", e.what());
        return 2;
    }
    std::printf("backend: %s\n",
                fitzel::rhi::device().caps().backend == fitzel::rhi::Backend::Vulkan ? "Vulkan" : "OpenGL");

    // --- Parameters from annotations ---------------------------------------------------
    {
        const std::string code =
            "uniform vec3  uGlowColour;  // @color @default(1, 0.5, 0.25) @label(Glow)\n"
            "uniform float uSpeed;       // @range(0, 5) @default(9)\n"
            "uniform sampler2D uMask;\n"
            "uniform float fz_Time;\n"
            "/* uniform float uHidden; */\n"
            "uniform vec2 uOffset; // nothing said\n";
        const auto p = cs::parseParams(code);
        check(p.size() == 4, "parseParams finds 4 parameters (" + std::to_string(p.size()) + ")");
        if (p.size() == 4) {
            check(p[0].type == cs::Param::Type::Color && p[0].label == "Glow" &&
                  std::abs(p[0].def.y - 0.5f) < 1e-6f, "colour parameter, label and default");
            check(p[1].hasRange && p[1].hi == 5.0f && p[1].def.x == 5.0f,
                  "range read, default clamped into it");
            check(p[2].type == cs::Param::Type::Texture && p[2].line == 3, "texture parameter at line 3");
            check(p[3].label == "Offset", "label made from the name");
        }
        check(cs::labelFor("uGlowColour") == "Glow colour", "labelFor(uGlowColour)");
    }

    // --- Several on one line: every one a parameter, every one renamed -------------------
    // Only the first used to count: the others compiled under their own names while
    // the material set the prefixed ones, so nothing ever reached them.
    {
        const std::string code =
            "uniform vec4 uB0; uniform vec4 uB1;  uniform vec4 uB2; // @default(0, 0, 0, 1)\n"
            "uniform float uX, uY; // @range(0, 2) @default(5) @label(Both)\n"
            "float notOne; uniform vec3 uTint; // @color\n"
            "uniform float uA; /* uniform float uNot; */ uniform float uC; // @label(Shared)\n"
            "uniform float uLone; // @label(Lone one)\n"
            "\n"
            "void surface(inout Surface s) {\n"
            "    s.albedo = uTint * (uB0.w + uB1.w + uB2.w) * (uX + uY + uA + uC + uLone);\n"
            "}\n";
        const auto p = cs::parseParams(code);
        std::string names;
        for (const auto& x : p) names += (names.empty() ? "" : " ") + x.name;
        check(names == "uB0 uB1 uB2 uX uY uTint uA uC uLone",
              "every declaration on a line is a parameter (" + names + ")");
        if (p.size() == 9) {
            check(p[2].line == 1 && p[4].line == 2 && p[8].line == 5, "each keeps its line");
            check(p[1].def.w == 1.0f && p[2].def.w == 1.0f, "the line's @default reaches all of them");
            check(p[3].hasRange && p[4].hasRange && p[4].def.x == 2.0f, "the line's @range reaches all of them");
            check(p[3].label == "X" && p[4].label == "Y", "a shared line's @label names none of them");
            check(p[5].type == cs::Param::Type::Color, "a declaration after another statement counts");
            check(p[6].label == "A" && p[7].name == "uC", "a /* */ in between hides only what it holds");
            check(p[8].label == "Lone one", "a line's own @label still names its parameter");
        }
        const std::string src = cs::surfaceFragment(code);
        check(src.find("fzu_uB1") != std::string::npos && src.find("fzu_uY") != std::string::npos &&
              src.find("fzu_uC") != std::string::npos,
              "all of them renamed in the program");
        cs::Program prog = cs::compile(cs::Kind::Surface, code);
        check(prog.ok(), "a surface shader with several parameters to a line compiles");
        if (!prog.ok()) dumpDiags(prog.diags);
    }

    // --- Every template compiles ---------------------------------------------------
    for (cs::Kind kind : {cs::Kind::Surface, cs::Kind::Post}) {
        for (const cs::Template& t : cs::templates(kind)) {
            cs::Program p = cs::compile(kind, t.code);
            check(p.ok(), std::string(cs::kindName(kind)) + " template '" + t.name + "' compiles");
            if (!p.ok()) dumpDiags(p.diags);
        }
    }

    // --- Messages land on the user's line --------------------------------------------
    {
        const std::string bad =
            "uniform float uA; // @range(0, 1)\n"
            "\n"
            "void surface(inout Surface s) {\n"
            "    s.albedo = vec3(uA);\n"
            "    s.roughness = notDeclared * 2.0;\n"
            "}\n";
        cs::Program p = cs::compile(cs::Kind::Surface, bad);
        bool onLine5 = false;
        for (const cs::Diagnostic& d : p.diags) if (d.error && d.line == 5) onLine5 = true;
        check(!p.ok() && onLine5, "an undeclared name is reported at line 5");
        if (!onLine5) dumpDiags(p.diags);
        cs::Program q = cs::compile(cs::Kind::Post, "vec3 effect(vec2 uv) { return vec3(0); }\n");
        check(!q.ok() && !q.diags.empty() && q.diags[0].line == 0,
              "a post shader without vec4 effect(vec2) says so");
    }

    // --- Every node of the catalogue compiles, in each kind it is meant for -----------
    int nodesTried = 0;
    for (const sg::NodeDef& d : sg::catalogue()) {
        if (d.isOutput || std::string(d.type) == "comment") continue;
        for (cs::Kind kind : {cs::Kind::Surface, cs::Kind::Post}) {
            if ((kind == cs::Kind::Surface && !d.forSurface) || (kind == cs::Kind::Post && !d.forPost))
                continue;
            sg::Graph g;
            const int n   = g.add(d.type, {200, 0});
            const int out = g.add(kind == cs::Kind::Surface ? "surface_output" : "post_output", {500, 0});
            // Texture inputs get a texture parameter.
            for (std::size_t i = 0; i < d.ins.size(); ++i)
                if (d.ins[i].type == sg::Type::Texture) {
                    const int t = g.add("param_texture", {0, static_cast<float>(i) * 80});
                    g.connect(t, 0, n, static_cast<int>(i));
                }
            // Each output in turn into a colour input (any number type converts).
            bool allOk = true;
            for (std::size_t o = 0; o < d.outs.size(); ++o) {
                if (d.outs[o].type == sg::Type::Texture) {
                    // A texture is read through a sampler node.
                    const int s = g.add("sample", {350, 100});
                    g.connect(n, static_cast<int>(o), s, 0);
                    g.connect(s, 0, out, kind == cs::Kind::Surface ? 6 : 0);
                } else {
                    g.connect(n, static_cast<int>(o), out, kind == cs::Kind::Surface ? 6 : 0);
                }
                const sg::CompileResult r = sg::compile(g, kind);
                cs::Program p = r.ok ? cs::compile(kind, r.code) : cs::Program{};
                if (!r.ok || !p.ok()) {
                    allOk = false;
                    std::printf("         node '%s' output %zu (%s): %s\n", d.type, o,
                                cs::kindName(kind), r.ok ? "" : r.error.c_str());
                    if (r.ok) { dumpDiags(p.diags); std::printf("%s\n", r.code.c_str()); }
                }
            }
            check(allOk, std::string("graph node '") + d.type + "' in a " + cs::kindName(kind));
            ++nodesTried;
        }
    }
    std::printf("         (%d node/kind pairs)\n", nodesTried);

    // --- Graphs: starters, wiring rules, round trip ------------------------------------
    for (cs::Kind kind : {cs::Kind::Surface, cs::Kind::Post}) {
        sg::Graph g = sg::starter(kind);
        const sg::CompileResult r = sg::compile(g, kind);
        cs::Program p = r.ok ? cs::compile(kind, r.code) : cs::Program{};
        check(r.ok && p.ok(), std::string(cs::kindName(kind)) + " starter graph compiles");
        sg::Graph back;
        check(sg::fromJson(sg::toJson(g), back) && sg::compile(back, kind).code == r.code,
              std::string(cs::kindName(kind)) + " graph survives JSON unchanged");
    }
    {
        sg::Graph g;
        const int a = g.add("add", {0, 0});
        const int b = g.add("multiply", {200, 0});
        check(g.connect(a, 0, b, 0), "add -> multiply connects");
        check(!g.connect(b, 0, a, 0), "multiply -> add refused (a loop)");
        const int t = g.add("param_texture", {0, 200});
        std::string why;
        const bool refused = !g.connect(t, 0, a, 1, &why);
        check(refused && !why.empty(), "a texture into a number input is refused: " + why);
        // Widest input decides an Any output: float * vec3 is a vec3.
        const int c = g.add("colour", {0, 300});
        g.connect(c, 0, b, 1);
        check(sg::outputType(g, *g.node(b), 0) == sg::Type::Vec3, "float x colour resolves to vec3");
    }

    // --- Files ---------------------------------------------------------------------------
    {
        cs::Asset a;
        a.id = fitzel::AssetId::generate();
        a.name = "Test";
        a.kind = cs::Kind::Post;
        a.mode = cs::Mode::Graph;
        a.stage = cs::PostStage::Display;
        a.graph = sg::toJson(sg::starter(cs::Kind::Post));
        a.code = "old code from an older catalogue";
        cs::Asset b;
        check(cs::fromJson(cs::toJson(a), b) && b.kind == a.kind && b.mode == a.mode &&
              b.stage == a.stage && b.id == a.id,
              "asset JSON round trip");
        check(b.code.find("vec4 effect(vec2 uv)") != std::string::npos,
              "a graph asset's code is made again from its graph on load");
        cs::Values v;
        v.num["uA"] = glm::vec4(1, 2, 3, 4);
        v.tex["uT"] = a.id;
        const cs::Values w = cs::valuesFromJson(cs::valuesJson(v));
        check(w.num.at("uA") == v.num.at("uA") && w.tex.at("uT") == a.id, "values JSON round trip");
    }

    // --- Drawing -------------------------------------------------------------------------
    ShaderPreview preview;
    {
        // The plain lit program, for a reference picture.
        fitzel::Shader lit = fitzel::Shader::fromFiles("assets/shaders/lit.vert", "assets/shaders/lit.frag");
        fitzel::Material plain(lit);
        standardMaterial(plain, glm::vec3(0.6f), 0.5f, 0.0f);
        preview.renderSurface(plain, ShaderPreview::Shape::Sphere, 256, 256, 30.0f, 20.0f, 0.0f);
        const std::vector<unsigned char> ref = preview.read();
        check(writePng(outDir, "plain.png", preview), "plain sphere written");

        cs::Program lava = cs::compile(cs::Kind::Surface, cs::templates(cs::Kind::Surface)[1].code);
        if (lava.ok()) {
            fitzel::Material m(*lava.shader);
            standardMaterial(m, glm::vec3(0.6f), 0.5f, 0.0f);
            cs::Library::Entry e;
            e.asset.kind = cs::Kind::Surface;
            e.params = cs::parseParams(cs::templates(cs::Kind::Surface)[1].code);
            std::vector<std::shared_ptr<fitzel::Texture>> keep;
            cs::Library::applyToMaterial(e, cs::Values{}, m, nullptr, keep);
            preview.renderSurface(m, ShaderPreview::Shape::Sphere, 256, 256, 30.0f, 20.0f, 3.0f);
            const std::vector<unsigned char> px = preview.read();
            // Glowing cracks: the red channel well above green and blue somewhere.
            int hot = 0;
            for (std::size_t i = 0; i + 3 < px.size(); i += 4)
                if (px[i] > 200 && px[i] > px[i + 2] + 80) ++hot;
            check(hot > 50, "the lava sphere glows (" + std::to_string(hot) + " hot pixels)");
            check(px != ref, "the lava sphere differs from the plain one");
            check(writePng(outDir, "lava.png", preview), "lava sphere written");
        }

        // A graph-made material: fractal noise between two colours.
        sg::Graph g;
        const int noise = g.add("fbm", {0, 0});
        const int c1 = g.add("colour", {0, 150});
        const int c2 = g.add("colour", {0, 250});
        g.node(c1)->values[0] = glm::vec4(0.1f, 0.3f, 0.9f, 1.0f);
        g.node(c2)->values[0] = glm::vec4(1.0f, 0.8f, 0.1f, 1.0f);
        g.node(noise)->values[1] = glm::vec4(4.0f);
        const int mix = g.add("mix", {250, 100});
        const int out = g.add("surface_output", {500, 0});
        g.connect(c1, 0, mix, 0);
        g.connect(c2, 0, mix, 1);
        g.connect(noise, 0, mix, 2);
        g.connect(mix, 0, out, 0);
        const sg::CompileResult r = sg::compile(g, cs::Kind::Surface);
        cs::Program p = r.ok ? cs::compile(cs::Kind::Surface, r.code) : cs::Program{};
        check(p.ok(), "graph material compiles");
        if (p.ok()) {
            fitzel::Material m(*p.shader);
            standardMaterial(m, glm::vec3(0.6f), 0.4f, 0.0f);
            preview.renderSurface(m, ShaderPreview::Shape::Cube, 256, 256, 35.0f, 25.0f, 0.0f);
            const std::vector<unsigned char> px = preview.read();
            check(meanChannel(px, 2) > 0.05f && meanChannel(px, 0) > 0.05f,
                  "graph material draws both its colours");
            check(writePng(outDir, "graph.png", preview), "graph cube written");
        }

        // A post pass: the tint template, tinted pure red, after the tonemap.
        const cs::Template& tint = cs::templates(cs::Kind::Post)[1];
        cs::Program post = cs::compile(cs::Kind::Post, tint.code);
        if (post.ok()) {
            cs::Library::Entry e;
            e.asset.kind = cs::Kind::Post;
            e.params = cs::parseParams(tint.code);
            cs::Values v;
            v.num["uTint"] = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
            v.num["uVignette"] = glm::vec4(0.0f);
            std::vector<std::shared_ptr<fitzel::Texture>> keep;
            preview.renderPost(*post.shader, [&](const fitzel::Shader& s) {
                cs::Library::applyToProgram(e, v, s, cs::kPostFirstTextureUnit, nullptr, keep);
            }, /*display=*/true, 320, 200, 20.0f, 0.0f);
            const std::vector<unsigned char> px = preview.read();
            check(meanChannel(px, 0) > 0.15f && meanChannel(px, 1) < 0.01f && meanChannel(px, 2) < 0.01f,
                  "the red tint leaves only red");
            check(writePng(outDir, "post_tint.png", preview), "post picture written");
        }
        const cs::Template& outline = cs::templates(cs::Kind::Post)[3];
        cs::Program ink = cs::compile(cs::Kind::Post, outline.code);
        if (ink.ok()) {
            cs::Library::Entry e;
            e.asset.kind = cs::Kind::Post;
            e.params = cs::parseParams(outline.code);
            std::vector<std::shared_ptr<fitzel::Texture>> keep;
            preview.renderPost(*ink.shader, [&](const fitzel::Shader& s) {
                cs::Library::applyToProgram(e, cs::Values{}, s, cs::kPostFirstTextureUnit, nullptr, keep);
            }, true, 320, 200, 20.0f, 0.0f);
            check(writePng(outDir, "post_outline.png", preview), "outline picture written");
        }

        // A float declared right after a vec3 shares the vec3's 16 bytes in a
        // uniform block (std140): it must still arrive as set, on both backends,
        // in a post pass and inside lit.frag.
        {
            const std::string post =
                "uniform vec3  uA;  // @default(0.25, 0.5, 0.75)\n"
                "uniform float uB;  // @default(0.125)\n"
                "uniform float uC;  // @default(0.625)\n"
                "vec4 effect(vec2 uv) { return vec4(uv.x < 0.5 ? vec3(uB, uC, 0.0) : uA, 1.0); }\n";
            cs::Program p = cs::compile(cs::Kind::Post, post);
            if (p.ok()) {
                cs::Library::Entry e;
                e.asset.kind = cs::Kind::Post;
                e.params = cs::parseParams(post);
                std::vector<std::shared_ptr<fitzel::Texture>> keep;
                preview.renderPost(*p.shader, [&](const fitzel::Shader& sh) {
                    cs::Library::applyToProgram(e, cs::Values{}, sh, cs::kPostFirstTextureUnit, nullptr, keep);
                }, true, 64, 16, 20.0f, 0.0f);
                const std::vector<unsigned char> px = preview.read();
                const auto at = [&](int x, int c) { return px[static_cast<std::size_t>((8 * 64 + x) * 4 + c)]; };
                std::printf("         left %d %d %d, right %d %d %d\n", at(10, 0), at(10, 1), at(10, 2),
                            at(50, 0), at(50, 1), at(50, 2));
                check(std::abs(at(10, 0) - 32) <= 2 && std::abs(at(10, 1) - 159) <= 2 &&
                      std::abs(at(50, 0) - 64) <= 2 && std::abs(at(50, 1) - 128) <= 2 &&
                      std::abs(at(50, 2) - 191) <= 2,
                      "floats after a vec3 parameter keep their values (post)");
            }
        }

        // The same right after a smaller program was drawn and destroyed: the
        // new one gets its slot, and the Vulkan backend once bound it through
        // the old one's cached descriptor set, whose uniform range ended before
        // uC -- which then read as zero (a shader recompiled in the editor).
        {
            cs::Program small = cs::compile(cs::Kind::Surface,
                                            "uniform vec3 uA;  // @default(0.5, 0.5, 0.5)\n"
                                            "void surface(inout Surface s) { s.emission = uA; }\n");
            if (small.ok()) {
                fitzel::Material m(*small.shader);
                standardMaterial(m, glm::vec3(0.6f), 0.5f, 0.0f);
                m.set(cs::uniformName(cs::Kind::Surface, "uA"), glm::vec3(0.5f));
                preview.renderSurface(m, ShaderPreview::Shape::Sphere, 64, 64, 30.0f, 20.0f, 0.0f);
            }
        }
        {
            const std::string surf =
                "uniform vec3  uA;  // @default(0.0, 0.0, 0.0)\n"
                "uniform float uB;  // @default(1.0)\n"
                "uniform float uC;  // @default(1.0)\n"
                "void surface(inout Surface s) {\n"
                "    s.albedo = vec3(0.0); s.roughness = 1.0;\n"
                "    s.emission = vec3(uB, uC, 0.0) * 2.0 + uA;\n"
                "}\n";
            cs::Program p = cs::compile(cs::Kind::Surface, surf);
            if (p.ok()) {
                fitzel::Material m(*p.shader);
                standardMaterial(m, glm::vec3(0.6f), 0.5f, 0.0f);
                cs::Library::Entry e;
                e.asset.kind = cs::Kind::Surface;
                e.params = cs::parseParams(surf);
                std::vector<std::shared_ptr<fitzel::Texture>> keep;
                cs::Library::applyToMaterial(e, cs::Values{}, m, nullptr, keep);
                preview.renderSurface(m, ShaderPreview::Shape::Sphere, 64, 64, 30.0f, 20.0f, 0.0f);
                const std::vector<unsigned char> px = preview.read();
                const std::size_t c = (32 * 64 + 32) * 4;
                std::printf("         centre %d %d %d\n", px[c], px[c + 1], px[c + 2]);
                check(px[c] > 150 && px[c + 1] > 150 && px[c + 2] < 100,
                      "floats after a vec3 parameter keep their values (material)");
            }
        }

        // --- The node graph examples ---------------------------------------------------
        // Each one as File > New makes it: built, compiled from its graph, written
        // as a .fshader and read back, and drawn with its parameters' defaults --
        // a material on a sphere (the tiles on a cube), a post pass over the
        // studio scene, against the plain sphere and the untouched scene.
        const std::vector<std::string> problems = sg::exampleProblems();
        for (const std::string& p : problems) std::printf("         %s\n", p.c_str());
        check(problems.empty(), "every example is wired as written");
        std::vector<unsigned char> untouched;
        if (cs::Program pass = cs::compile(cs::Kind::Post, cs::templates(cs::Kind::Post)[0].code); pass.ok()) {
            cs::Library::Entry e;
            e.asset.kind = cs::Kind::Post;
            e.params = cs::parseParams(cs::templates(cs::Kind::Post)[0].code);
            std::vector<std::shared_ptr<fitzel::Texture>> keep;
            preview.renderPost(*pass.shader, [&](const fitzel::Shader& s) {
                cs::Library::applyToProgram(e, cs::Values{}, s, cs::kPostFirstTextureUnit, nullptr, keep);
            }, false, 320, 200, 20.0f, 3.0f);
            untouched = preview.read();
        }
        const std::string exampleDir = outDir.empty() ? std::string() : outDir + "/examples";
        if (!exampleDir.empty()) std::filesystem::create_directories(exampleDir);
        for (const sg::Example& ex : sg::examples()) {
            const std::string name = ex.name;
            std::string file;
            for (char ch : name) file += ch == ' ' ? '_' : ch;
            const sg::Graph g = ex.build();
            const sg::CompileResult r = sg::compile(g, ex.kind, ex.stage);
            check(r.ok, name + ": the graph compiles to GLSL" + (r.ok ? "" : " (" + r.error + ")"));
            if (!r.ok) continue;
            cs::Program prog = cs::compile(ex.kind, r.code);
            check(prog.ok(), name + ": the GLSL compiles");
            if (!prog.ok()) {
                dumpDiags(prog.diags);
                std::printf("%s\n", r.code.c_str());
                continue;
            }
            const std::vector<cs::Param> params = cs::parseParams(r.code);
            check(!params.empty(), name + ": " + std::to_string(params.size()) + " parameters");
            // In a file and back, as the editor's File > New writes it.
            if (!exampleDir.empty()) {
                cs::Asset a;
                a.id    = fitzel::AssetId::generate();
                a.name  = name;
                a.kind  = ex.kind;
                a.mode  = cs::Mode::Graph;
                a.stage = ex.stage;
                a.graph = sg::toJson(g);
                a.code  = r.code;
                a.path  = exampleDir + "/" + file + ".fshader";
                std::filesystem::remove(a.path + ".meta");
                cs::Asset back;
                check(cs::save(a) && cs::load(a.path, back) && back.code == r.code && back.stage == ex.stage,
                      name + ": file round trip");
            }
            std::vector<std::shared_ptr<fitzel::Texture>> keep;
            cs::Library::Entry e;
            e.asset.kind = ex.kind;
            e.params = params;
            if (ex.kind == cs::Kind::Surface) {
                fitzel::Material m(*prog.shader);
                standardMaterial(m, glm::vec3(0.6f), 0.5f, 0.0f);
                cs::Library::applyToMaterial(e, cs::Values{}, m, nullptr, keep);
                const bool cube = name == "Tiles";
                preview.renderSurface(m, cube ? ShaderPreview::Shape::Cube : ShaderPreview::Shape::Sphere,
                                      256, 256, cube ? 35.0f : 30.0f, cube ? 25.0f : 20.0f, 3.0f);
                check(preview.read() != ref, name + ": draws differently from the plain sphere");
            } else {
                preview.renderPost(*prog.shader, [&](const fitzel::Shader& s) {
                    cs::Library::applyToProgram(e, cs::Values{}, s, cs::kPostFirstTextureUnit, nullptr, keep);
                }, ex.stage == cs::PostStage::Display, 320, 200, 20.0f, 3.0f);
                check(preview.read() != untouched, name + ": changes the picture");
            }
            check(writePng(outDir, ("example_" + file + ".png").c_str(), preview), name + ": picture written");
        }
    }

    std::printf(g_fail ? "FAILED: %d check(s)\n" : "all checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
