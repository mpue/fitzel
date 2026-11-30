#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "fitzel/graphics/Shader.hpp"
#include "fitzel/rhi/Types.hpp"

namespace fitzel {

// Image-based lighting from an equirectangular HDR environment (.hdr / .exr):
// loads the panorama into a radiance cubemap, then precomputes a diffuse
// irradiance cubemap and a roughness-mipped specular prefilter cubemap. The lit
// shader samples the irradiance (diffuse ambient) and the prefilter (specular),
// and the sky pass can draw the environment cubemap as the background.
//
// Owns GPU resources -- create after the window (and its device) exists.
// Non-copyable.
class EnvironmentIBL {
public:
    EnvironmentIBL();
    ~EnvironmentIBL();
    EnvironmentIBL(const EnvironmentIBL&)            = delete;
    EnvironmentIBL& operator=(const EnvironmentIBL&) = delete;

    // The panorama on the CPU, decoded and rescaled exactly as load() does it.
    //
    // Exposed because a second consumer exists -- the offline path tracer lights
    // from the same sky the raster path does -- and the one thing that must not
    // be duplicated is the NORMALISATION. It is not a plain decode: the mean
    // luminance is measured and the whole image rescaled to a common brightness
    // (see normalizeEquirect), so a renderer that merely re-read the file would
    // light its scene at a different exposure than the viewport and there would
    // be nothing in either to say which was right.
    //
    // No GPU work, so this is safe off the render thread. Empty pixels = load
    // failed.
    struct Panorama {
        std::vector<float> pixels;  // equirectangular RGB, row 0 = up
        int   width = 0, height = 0;
        float exposureScale = 1.0f; // the factor the rescale applied
        bool  valid() const { return !pixels.empty() && width > 0 && height > 0; }
    };
    static Panorama loadPanorama(const std::string& path);

    // Load an equirectangular HDR file and build the env / irradiance /
    // prefilter cubemaps. Returns false (and leaves valid() false) on failure.
    bool load(const std::string& equirectPath);
    bool valid() const { return m_valid; }
    // Drop the maps: valid() is false until the next load().
    void unload() { deleteMaps(); m_exposureScale = 1.0f; }

    // --- The sky light ------------------------------------------------------
    // The same three maps built from a LIVE sky instead of a file: `drawSky`
    // draws the sky into whatever target is bound, through the camera
    // `invViewProj` from `eye` (the signature of Renderer::SkyDrawer), and is
    // called once per cube face. Below the horizon the sky has nothing real to
    // show (haze, or black), and a surface facing down sees the GROUND: that half
    // is replaced by a lambertian ground of `groundAlbedo`, lit by the sky above
    // it and by `sunIrradiance` (the sun's colour times the cosine it falls on
    // flat ground at, in the units the sky is drawn in).
    //
    // Small on purpose -- a 64-texel radiance cube, 16-texel irradiance, a
    // 64-texel prefilter -- because a sky light is what every surface is lit
    // with, not something to be looked at: a fraction of a millisecond, cheap
    // enough to redo whenever the sun or the clouds have moved. Leaves the
    // caller's framebuffer, viewport, program and render state as it found them.
    using SkyDrawer = std::function<void(const glm::mat4& invViewProj, const glm::vec3& eye)>;
    bool captureSky(const SkyDrawer& drawSky, const glm::vec3& eye,
                    const glm::vec3& sunIrradiance, float groundAlbedo = 0.2f);
    // What the captured sky sends onto a surface facing straight up (its
    // irradiance, in the units the sky is drawn in), as of a capture or two ago:
    // read back without stalling, so the CPU can light what does not go through
    // the lit shader (grass, trees, water) as brightly as the sky does. False
    // until the first read-back has landed.
    bool skyUpIrradiance(glm::vec3& out);

    void bindIrradiance(std::uint32_t unit) const; // diffuse ambient
    void bindPrefilter(std::uint32_t unit) const;  // specular (mipped by roughness)
    void bindEnvCube(std::uint32_t unit) const;    // raw radiance, for the skybox

    int prefilterMipLevels() const { return m_prefilterMips; }

    // Factor the loaded panorama was rescaled by to reach a common brightness
    // (see normalizeEquirect). 1.0 when nothing is loaded.
    float exposureScale() const { return m_exposureScale; }

private:
    void buildCubeMesh();
    void renderCube() const;      // draws the unit cube (36 verts)
    void deleteMaps();

    Shader m_toCube;      // equirectangular -> cubemap
    Shader m_irradiance;  // diffuse convolution
    Shader m_prefilterSh; // GGX specular prefilter
    Shader m_ground;      // the sky light's ground, over the lower half (captureSky)

    // One radiance/irradiance/prefilter pass over all six faces of `cube` at
    // `mip`, with `sh` bound; false if the capture framebuffer is incomplete.
    bool renderFaces(const Shader& sh, rhi::TextureHandle cube, int size, int mip);
    // The convolutions of m_envCube into m_irradMap and m_prefilter.
    bool convolve(int envSize, int prefilterSize, float irradianceLod, float irradianceStep);
    // Whether the maps were made by captureSky (sizes differ from load()'s).
    bool m_skyMaps = false;
    // The sky's straight-up irradiance, read back through a small ring.
    static constexpr int kUpRing = 3;
    rhi::BufferHandle m_upBuf[kUpRing];
    rhi::FenceHandle  m_upFence[kUpRing];
    int       m_upWrite = 0;
    bool      m_upKnown = false;
    glm::vec3 m_upIrr{0.0f};

    rhi::VertexArrayHandle m_cubeVao;
    rhi::BufferHandle      m_cubeVbo;
    rhi::FramebufferHandle m_captureFbo;

    rhi::TextureHandle m_envCube;    // radiance
    rhi::TextureHandle m_irradMap;   // diffuse
    rhi::TextureHandle m_prefilter;  // specular
    int           m_prefilterMips = 5;
    float         m_exposureScale = 1.0f;
    bool          m_valid = false;
};

} // namespace fitzel
