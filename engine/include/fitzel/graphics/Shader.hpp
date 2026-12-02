#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

#include <glm/glm.hpp>

#include "fitzel/rhi/Types.hpp"

namespace fitzel {

// A compiled and linked shader program on the current rhi::Device. Move-only
// RAII owner of the program.
class Shader {
public:
    Shader() = default;
    ~Shader();

    Shader(const Shader&)            = delete;
    Shader& operator=(const Shader&) = delete;
    Shader(Shader&& other) noexcept;
    Shader& operator=(Shader&& other) noexcept;

    // Build from GLSL source strings. Returns an invalid Shader on failure
    // (check with isValid()); compile/link errors are logged to stderr, and
    // handed back in `log` as well when one is given ("<stage>: <driver text>",
    // the wording the backend's compiler has -- a custom shader's editor reads
    // its line numbers out of it).
    static Shader fromSource(std::string_view vertexSrc, std::string_view fragmentSrc,
                             std::string* log = nullptr);

    // Build from files on disk.
    static Shader fromFiles(const std::string& vertexPath, const std::string& fragmentPath);

    // A shader file's source as the driver will see it: read through the VFS,
    // with every `#include "file"` (relative to the including file) expanded.
    // Public so a harness that compiles shaders itself compiles the same text.
    static std::string readSource(const std::string& path);

    // A compute program (GLSL 430). Invalid where the device has no compute
    // (Caps::compute) or on a compile error.
    static Shader computeFromSource(std::string_view computeSrc);

    bool isValid() const { return m_program.valid(); }

    // Make this program current (the device skips it when it already is).
    void bind() const;
    static void unbind();

    // Uniform setters (program is bound automatically).
    void setBool(std::string_view name, bool value) const;
    void setInt(std::string_view name, int value) const;
    void setFloat(std::string_view name, float value) const;
    void setVec2(std::string_view name, const glm::vec2& value) const;
    void setVec3(std::string_view name, const glm::vec3& value) const;
    void setVec4(std::string_view name, const glm::vec4& value) const;
    void setMat4(std::string_view name, const glm::mat4& value) const;

    // A uniform the setters do not cover (an array, an int vector): its
    // location, cached like theirs, for rhi::Device::setUniform.
    int location(std::string_view name) const { return uniformLocation(name); }

    rhi::ProgramHandle id() const { return m_program; }

private:
    // A uniform's location, and the last value this object uploaded there, so
    // a setter can skip the upload when nothing changed. The renderer sets
    // ~200 uniforms per draw (audit REN-01), most of them the frame's -- the
    // sun, the fog, the camera -- identical from one draw to the next.
    struct Slot {
        int   loc   = -1;
        bool  known = false;   // `last` holds what is in the program
        float last[16] = {};
    };
    Slot& slot(std::string_view name) const;
    // True when `n` floats at `v` differ from what the slot last uploaded
    // (and records them). Integers are compared by their bits.
    static bool changed(Slot& s, const void* v, std::size_t bytes);
    int uniformLocation(std::string_view name) const;

    // Transparent hash/compare, so looking a name up from a string_view does
    // not have to build a std::string first. Without these the cache would
    // trade the driver call for a heap allocation, which is most of what made
    // the uncached version expensive in the first place.
    struct NameHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view s) const noexcept {
            return std::hash<std::string_view>{}(s);
        }
    };
    struct NameEq {
        using is_transparent = void;
        bool operator()(std::string_view a, std::string_view b) const noexcept {
            return a == b;
        }
    };

    rhi::ProgramHandle m_program;
    // Uniform name -> location. Looking a location up is a string hash inside
    // the driver, and the renderer asks for upwards of a hundred uniforms per
    // draw call, so this is the difference between a CPU-bound and a GPU-bound
    // frame. Mutable because the setters are const and this is pure memoization.
    mutable std::unordered_map<std::string, Slot, NameHash, NameEq> m_uniforms;
};

} // namespace fitzel
