#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <fitzel/asset/AssetId.hpp>

#include "ShaderValues.hpp"

namespace fitzel {
class AssetDatabase;
class Material;
class Shader;
class Texture;
}

// --- Custom shaders ------------------------------------------------------------
//
// Shaders the user writes, kept as `.fshader` assets in the project: a
// MATERIAL's surface, or a POST-PROCESS pass. Either is written as GLSL or built
// as a node graph (ShaderGraph.hpp) that compiles to the same GLSL, so one set of
// rules, one compiler and one error report serve both.
//
// A surface shader is one function, `void surface(inout Surface s)`, compiled
// INTO lit.frag (FITZEL_CUSTOM_SURFACE, assets/shaders/custom/surface.glsl).
// It decides what the surface is -- base colour, normal, roughness, metal,
// occlusion, emission, opacity -- and everything the renderer does with a
// surface still happens to it: the sun's cascades, the lamps and their shadows,
// the sky light, probe and screen reflections, fog, rain, wounds. Nothing of
// that has to be written twice, and nothing of it is lost by going custom.
//
// A post shader is one function, `vec4 effect(vec2 uv)`, run as a full-screen
// pass in the post chain (assets/shaders/custom/post.frag), either on the
// linear HDR picture before the tonemap or on the display picture after it.
//
// Parameters are plain uniforms with an annotation in their comment,
//
//     uniform vec3  uTint;   // @color @default(1, 0.5, 0.2) @label(Glow colour)
//     uniform float uSpeed;  // @range(0, 5) @default(1)
//     uniform sampler2D uMask;
//
// which the material (or the post stack's entry) shows as a colour picker, a
// slider and a texture slot, and stores its own values for. One shader, many
// materials: a lava shader is one file, and each material wearing it picks its
// own colour and speed.
//
// Both kinds compile through the rhi device, so OpenGL and Vulkan take the same
// text (Vulkan through glslang); `#line` markers put every compiler message at
// the user's own line, whichever compiler wrote it.
namespace customshader {

enum class Kind { Surface, Post };
enum class Mode { Code, Graph };
// Where a post pass runs: on the linear HDR frame before the tonemap, or on the
// display picture after the composite.
enum class PostStage { Hdr, Display };

const char* kindName(Kind k);
const char* stageName(PostStage s);

struct Param {
    enum class Type { Float, Int, Bool, Vec2, Vec3, Vec4, Color, Texture };
    std::string name;            // the uniform's name
    std::string label;           // shown name: @label, or the name made readable
    Type        type = Type::Float;
    glm::vec4   def{0.0f};       // @default, else a sensible one per type
    bool        hasRange = false;
    float       lo = 0.0f, hi = 1.0f;   // @range
    int         line = 0;        // where it is declared (1-based, user code)
};
const char* typeName(Param::Type t);

// The parameters a piece of code declares: every `uniform` that is not one of
// the engine's own (fz_*), with its annotation read.
std::vector<Param> parseParams(const std::string& code);

// One compiler message, at a line of the user's code (0: somewhere outside it).
struct Diagnostic {
    int         line = 0;
    bool        error = true;
    std::string text;
};

// A .fshader file. `code` is what compiles: the text itself in code mode, what
// the graph compiled to in graph mode (kept in the file too, so a game that
// ships it needs no graph compiler to read it).
struct Asset {
    fitzel::AssetId id;
    std::string     path;        // absolute, the file
    std::string     name;
    Kind            kind  = Kind::Surface;
    Mode            mode  = Mode::Code;
    PostStage       stage = PostStage::Hdr;
    std::string     code;
    nlohmann::json  graph;       // the node graph (ShaderGraph), when mode == Graph
};
nlohmann::json toJson(const Asset& a);
bool fromJson(const nlohmann::json& j, Asset& a);
bool load(const std::string& path, Asset& out, std::string* err = nullptr);
bool save(const Asset& a, std::string* err = nullptr);   // the file and its .meta

// --- Compiling ----------------------------------------------------------------
// The user's code is source string 7 to the compiler (`#line 1 7`); the driver's
// messages about it are read back into Diagnostics at its own line numbers.
constexpr int kUserSourceString = 7;

// The full fragment source a piece of user code compiles as.
//
// A surface shader shares lit.frag's global names, and lit.frag already
// declares uTint, uTexture, uTime and a hundred more: a user's own `uTint`
// would be a redeclaration. So a surface shader's parameters are renamed on
// the way in -- every whole-word use of each declared uniform gets the prefix
// below -- and the compiler's messages are read back without it. The user's
// names stay theirs; only the program knows the prefix.
constexpr const char* kParamPrefix = "fzu_";
std::string surfaceFragment(const std::string& code);
std::string postFragment(const std::string& code);
// The uniform a parameter is set through, in a program of `kind`.
std::string uniformName(Kind kind, const std::string& param);

struct Program {
    std::unique_ptr<fitzel::Shader> shader;   // null when it did not compile
    std::vector<Diagnostic>         diags;
    bool ok() const;
};
// Compile on the current device. Never throws; a failure is a Program with
// diagnostics and no shader.
Program compile(Kind kind, const std::string& code);
// The compiler's log turned into messages (exposed for the check harness).
std::vector<Diagnostic> parseLog(const std::string& log);

// --- Starting points ------------------------------------------------------------
struct Template {
    const char* name;
    const char* help;
    const char* code;
};
const std::vector<Template>& templates(Kind kind);

// --- Values (ShaderValues.hpp) ----------------------------------------------------
nlohmann::json valuesJson(const Values& v);
Values valuesFromJson(const nlohmann::json& j);

// The texture units a surface shader's own textures are bound to, in the order
// its sampler uniforms are declared: units no lit.frag material path claims on an
// object draw (docs/invariants.md). Eight at most; further samplers are left
// unbound and reported.
constexpr int kSurfaceTextureUnits[] = {14, 15, 5, 6, 8, 9, 10, 11};
// A post pass binds the frame on 0 and its depth on 1; its own textures from 2.
constexpr int kPostFirstTextureUnit = 2;
constexpr int kMaxTextures = 8;

using TextureLoader = std::function<std::shared_ptr<fitzel::Texture>(fitzel::AssetId)>;

// --- The library ---------------------------------------------------------------
// Every shader asset of the open project, compiled, by id: what materials and the
// post stack look their programs up in. Owned by main for the editor and the
// player alike (a shipped game draws its custom materials too).
class Library {
public:
    struct Entry {
        Asset                   asset;
        std::vector<Param>      params;
        std::unique_ptr<fitzel::Shader> program;   // null: did not compile
        std::vector<Diagnostic> diags;
        std::uint64_t           version = 0;       // bumped on every recompile
        bool ok() const { return program != nullptr; }
    };

    // Load and compile every Shader asset the database knows (the project's and
    // the engine's). Entries for files that are gone are dropped.
    void scan(fitzel::AssetDatabase& db);
    // One file changed on disk (or was added): read it again and recompile.
    void reload(fitzel::AssetDatabase& db, fitzel::AssetId id);
    void remove(fitzel::AssetId id);
    // The editor's live edit: compile this asset as it stands, without saving.
    // Returns the entry (its program replaced only when the new code compiled,
    // so a typo never blanks out the materials using it).
    Entry& set(const Asset& a);

    const Entry* find(fitzel::AssetId id) const;
    // All entries of a kind, by name.
    std::vector<const Entry*> list(Kind kind) const;
    // Every compiled program of a kind: for frame state set on programs rather
    // than through materials (the cloud shadow's uniforms, the clock).
    void forEachProgram(Kind kind, const std::function<void(fitzel::Shader&)>& fn);
    // Bumped whenever any entry recompiles: materials compare it to rebuild.
    std::uint64_t generation() const { return m_generation; }

    // The program a material with this shader draws with, or null (none set, not
    // a surface shader, or it does not compile): the caller falls back on lit.
    fitzel::Shader* surfaceProgram(fitzel::AssetId id) const;

    // Put a material's values on a fitzel::Material built on this entry's
    // program: every parameter, its own value or its default, and its textures
    // on kSurfaceTextureUnits. `keep` receives the textures, which the Material
    // only points at.
    static void applyToMaterial(const Entry& e, const Values& v, fitzel::Material& m,
                                const TextureLoader& load,
                                std::vector<std::shared_ptr<fitzel::Texture>>& keep);
    // The same straight onto a bound program (the post chain's passes, the
    // editor's preview): uniforms set, textures bound from `firstUnit` on.
    // (Uniform names are the program's: uniformName(kind, param).)
    static void applyToProgram(const Entry& e, const Values& v, const fitzel::Shader& s,
                               int firstUnit, const TextureLoader& load,
                               std::vector<std::shared_ptr<fitzel::Texture>>& keep);

private:
    void compileEntry(Entry& e);
    std::map<fitzel::AssetId, std::unique_ptr<Entry>> m_entries;
    std::uint64_t m_generation = 1;
};

// A readable label from a uniform name: uGlowColour -> "Glow colour".
std::string labelFor(const std::string& uniformName);

} // namespace customshader
