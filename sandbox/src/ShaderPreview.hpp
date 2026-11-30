#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <glm/glm.hpp>

#include <fitzel/graphics/EnvironmentIBL.hpp>
#include <fitzel/graphics/Material.hpp>
#include <fitzel/graphics/Mesh.hpp>
#include <fitzel/graphics/RenderTarget.hpp>
#include <fitzel/graphics/Shader.hpp>
#include <fitzel/rhi/Types.hpp>

namespace fitzel { class Renderer; }

// The custom shader editor's picture (ShaderEditor.hpp), and the check harness's.
//
// A material is drawn by the RENDERER, the way a scene draws it -- the lit pass,
// a sun with its cascades, a sky light from a studio dome, a probe to reflect --
// so what the preview shows is what the material will look like in the world,
// not an approximation of it in a shader of the preview's own (which is how
// matpreview.frag had to be kept in step with lit.frag by hand).
//
// A post shader runs over a small studio scene rendered here, linear HDR with
// its depth, at the stage it is written for: before the tonemap, or after it.
class ShaderPreview {
public:
    enum class Shape { Sphere, Cube, Plane, Cylinder };

    ShaderPreview();
    ~ShaderPreview();
    ShaderPreview(const ShaderPreview&)            = delete;
    ShaderPreview& operator=(const ShaderPreview&) = delete;

    // `material` on `shape`, seen from `yaw`/`pitch` degrees around it, into a
    // `w` x `h` picture. `time` is the shader's clock (fz_Time). Its program
    // gets the clock set; the rest of the material is the caller's.
    void renderSurface(const fitzel::Material& material, Shape shape, int w, int h,
                       float yaw, float pitch, float time);

    // A post program over the studio scene: `program` is a compiled post shader,
    // `params` puts its parameters on it (textures from unit 2 on), `display`
    // whether it runs after the tonemap.
    void renderPost(const fitzel::Shader& program,
                    const std::function<void(const fitzel::Shader&)>& params,
                    bool display, int w, int h, float yaw, float time);

    // The finished picture (display values, RGBA8): sample it with
    // ImGui::Image(imTexture(texture()), size, ImVec2(0, 1), ImVec2(1, 0)).
    fitzel::rhi::TextureHandle texture() const;
    int width() const;
    int height() const;
    // The picture read back, bottom row first (the harness's).
    std::vector<unsigned char> read();

private:
    bool init();
    void ensureTargets(int w, int h);
    void drawStudio(const glm::mat4& invViewProj);
    void captureStudio();
    void tonemap(const fitzel::RenderTarget& src, const fitzel::RenderTarget& dst);

    bool m_ready = false;
    bool m_failed = false;
    fitzel::Shader m_studio;      // the backdrop: a soft dome with two light boxes
    fitzel::Shader m_tonemap;     // linear -> display, for the post path
    fitzel::Mesh   m_quad;
    std::unique_ptr<fitzel::Mesh> m_sphere, m_cube, m_plane, m_cylinder;
    fitzel::Shader* m_lit = nullptr;   // the scene materials of the post studio
    std::unique_ptr<fitzel::Shader> m_litOwned;
    std::vector<fitzel::Material>   m_studioMats;
    fitzel::EnvironmentIBL          m_studioIbl;
    std::unique_ptr<fitzel::Renderer> m_renderer;   // small cascades, its own probe
    bool                            m_studioCaptured = false;
    std::unique_ptr<fitzel::RenderTarget> m_hdr;      // linear, depth as a texture
    std::unique_ptr<fitzel::RenderTarget> m_out;      // display
    std::unique_ptr<fitzel::RenderTarget> m_mid;      // the post path's stages
    int m_w = 0, m_h = 0;
};
