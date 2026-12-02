#include "fitzel/graphics/CascadedShadowMap.hpp"

#include "fitzel/scene/Camera.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>

#include "fitzel/rhi/Device.hpp"

namespace fitzel {

namespace {

// The depth array at `res` for `layers` cascades. The border is white on
// purpose: outside a cascade means "nothing in the way", so a sample that falls
// off the edge reads as lit rather than as shadowed. (WebGL2 has no border
// colour: the device clamps to the edge there, and a sample past it reads the
// outermost texel instead of "lit" -- the cascade pick keeps lookups inside, so
// that costs at most a shadow smeared along the far rim.)
//
// Read through a shadow sampler (sampler2DArrayShadow), compared and filtered
// by the hardware: one tap is a bilinear 2x2 of comparisons, which is what lets
// lit.frag build a smooth penumbra out of sixteen taps where twenty-five point
// reads only gave a dither for TAA to blur. Every shader that reads the
// cascades declares them so (lit.frag, sunshadow.glsl, volfog.frag).
rhi::TextureHandle allocCascadeArray(int res, int layers) {
    rhi::TextureDesc d;
    d.type   = rhi::TextureType::Tex2DArray;
    d.format = rhi::Format::Depth24;
    d.width  = res;
    d.height = res;
    d.depth  = layers;
    d.sampler = rhi::SamplerDesc::linearClamp();
    d.sampler.compare   = true;
    d.sampler.compareOp = rhi::CompareOp::LessEqual;   // 1 = lit
    d.sampler.wrapU = d.sampler.wrapV = rhi::Wrap::ClampToBorder;
    d.sampler.borderColor = glm::vec4(1.0f);
    return rhi::device().createTexture(d);
}

} // namespace

CascadedShadowMap::CascadedShadowMap(int resolution, int cascades)
    : m_resolution(std::max(64, resolution)), m_cascades(std::clamp(cascades, 1, kMaxCascades)) {
    m_depthTex = allocCascadeArray(m_resolution, m_cascades);
    // Depth only; the layer drawn into is attached per cascade (beginCascade).
    m_fbo = rhi::device().createFramebuffer(rhi::FramebufferDesc{});

    m_lightMatrices.resize(m_cascades, glm::mat4(1.0f));
    m_splitDistances.resize(m_cascades, 0.0f);
}

CascadedShadowMap::~CascadedShadowMap() {
    if (m_fbo)      rhi::device().destroy(m_fbo);
    if (m_depthTex) rhi::device().destroy(m_depthTex);
}

CascadedShadowMap::CascadedShadowMap(CascadedShadowMap&& o) noexcept
    : m_resolution(std::exchange(o.m_resolution, 0)),
      m_cascades(std::exchange(o.m_cascades, 0)),
      m_fbo(std::exchange(o.m_fbo, rhi::FramebufferHandle{})),
      m_depthTex(std::exchange(o.m_depthTex, rhi::TextureHandle{})),
      m_lightMatrices(std::move(o.m_lightMatrices)),
      m_splitDistances(std::move(o.m_splitDistances)) {}

CascadedShadowMap& CascadedShadowMap::operator=(CascadedShadowMap&& o) noexcept {
    if (this != &o) {
        if (m_fbo)      rhi::device().destroy(m_fbo);
        if (m_depthTex) rhi::device().destroy(m_depthTex);
        m_resolution     = std::exchange(o.m_resolution, 0);
        m_cascades       = std::exchange(o.m_cascades, 0);
        m_fbo            = std::exchange(o.m_fbo, rhi::FramebufferHandle{});
        m_depthTex       = std::exchange(o.m_depthTex, rhi::TextureHandle{});
        m_lightMatrices  = std::move(o.m_lightMatrices);
        m_splitDistances = std::move(o.m_splitDistances);
    }
    return *this;
}

void CascadedShadowMap::update(const Camera& camera, float aspect,
                               const glm::vec3& lightDir) {
    const float nearC = camera.nearPlane();
    // The cascades cover the shadowed range, which is the camera's far plane only
    // while nobody has said otherwise (see shadowDistance).
    const float farC  = (shadowDistance > 0.0f)
                            ? std::min(camera.farPlane(), shadowDistance)
                            : camera.farPlane();

    // Practical split scheme: blend logarithmic and uniform distributions.
    float prev = nearC;
    for (int i = 0; i < m_cascades; ++i) {
        const float p   = static_cast<float>(i + 1) / static_cast<float>(m_cascades);
        const float log = nearC * std::pow(farC / nearC, p);
        const float uni = nearC + (farC - nearC) * p;
        const float d   = splitLambda * log + (1.0f - splitLambda) * uni;

        m_splitDistances[i] = d;
        m_lightMatrices[i]  = fitCascade(camera, aspect, prev, d, lightDir);
        prev = d;
    }
}

glm::mat4 CascadedShadowMap::fitCascade(const Camera& camera, float aspect,
                                        float nearDist, float farDist,
                                        const glm::vec3& lightDir) const {
    // The camera's own lens over this slice -- a box when the view is
    // orthographic, where a perspective cone would fit the cascades to a
    // frustum nobody is looking through.
    const glm::mat4 proj = camera.projectionMatrix(aspect, nearDist, farDist);
    const glm::mat4 inv = glm::inverse(proj * camera.viewMatrix());

    // Eight world-space corners of this sub-frustum.
    std::array<glm::vec3, 8> corners;
    int c = 0;
    for (int x = 0; x < 2; ++x)
        for (int y = 0; y < 2; ++y)
            for (int z = 0; z < 2; ++z) {
                const glm::vec4 pt =
                    inv * glm::vec4(2.0f * x - 1.0f, 2.0f * y - 1.0f,
                                    2.0f * z - 1.0f, 1.0f);
                corners[c++] = glm::vec3(pt) / pt.w;
            }

    glm::vec3 center(0.0f);
    for (const auto& p : corners) center += p;
    center /= static_cast<float>(corners.size());

    // A stable cascade. The box used to be fitted tightly around the slice in
    // light space, so every step and every turn of the camera changed its size
    // and slid it by a fraction of a texel: each frame rasterised the casters
    // onto a slightly different grid, shadow edges crawled, and a wall in
    // shadow flickered as its texels flipped between lit and shadowed -- only
    // ever while moving. Two things hold it still:
    //  - the box is the slice's bounding SPHERE, whose size depends on the
    //    lens and the split distances only, never on where the camera looks
    //    (so the texel size -- and with it the normal offset and the bias the
    //    lit shader derives from it -- stays constant);
    //  - its centre is snapped to whole texels in a light space whose origin
    //    is fixed in the world, so the texel grid stays nailed to the world
    //    and the camera merely moves across it.
    // The sphere is larger than the tight box, which costs some resolution;
    // that is the usual price for shadows that hold still.
    float radius = 0.0f;
    for (const auto& p : corners) radius = std::max(radius, glm::length(p - center));
    radius = std::ceil(radius * 16.0f) / 16.0f;

    const glm::vec3 dir = glm::normalize(lightDir);
    const glm::vec3 up  = (std::abs(dir.y) > 0.99f) ? glm::vec3(0, 0, 1)
                                                     : glm::vec3(0, 1, 0);
    // The light's rotation about the world origin; the view below is this
    // plus a translation, built directly from the snapped centre so no
    // round trip through an inverse can nudge the grid off its texels.
    const glm::mat4 lightRot = glm::lookAt(glm::vec3(0.0f), -dir, up);
    const float texel = 2.0f * radius / static_cast<float>(m_resolution);
    glm::vec3 lc = glm::vec3(lightRot * glm::vec4(center, 1.0f));
    lc.x = std::floor(lc.x / texel) * texel;
    lc.y = std::floor(lc.y / texel) * texel;
    // Eye one metre towards the light from the centre, as before.
    const glm::mat4 lightView =
        glm::translate(glm::mat4(1.0f), -(lc + glm::vec3(0.0f, 0.0f, 1.0f))) * lightRot;

    // Depth: the sphere as seen from that eye, then pulled back / pushed out
    // so casters outside the slice (between the light and it) still write
    // depth. Constant per cascade, like the rest of the box.
    constexpr float zMult = 10.0f;
    float minZ = -1.0f - radius, maxZ = -1.0f + radius;
    minZ = (minZ < 0.0f) ? minZ * zMult : minZ / zMult;
    maxZ = (maxZ < 0.0f) ? maxZ / zMult : maxZ * zMult;

    const glm::mat4 lightProj = glm::ortho(-radius, radius, -radius, radius, minZ, maxZ);
    return lightProj * lightView;
}

void CascadedShadowMap::setResolution(int resolution) {
    const int res = std::clamp(resolution, 64, 8192);
    if (res == m_resolution || !m_depthTex) return;
    m_resolution = res;
    // A new array in place of the old. Nothing downstream holds on to it: the
    // renderer binds it to its fixed unit through bindTextureArray every frame
    // and the lit shader keeps its sampler. The framebuffer stops pointing at
    // the old one before it goes.
    rhi::Device& gpu = rhi::device();
    gpu.setAttachments(m_fbo, rhi::FramebufferDesc{});
    gpu.destroy(m_depthTex);
    m_depthTex = allocCascadeArray(m_resolution, m_cascades);
}

void CascadedShadowMap::beginCascade(int index) {
    rhi::Device& gpu = rhi::device();
    gpu.setViewport(0, 0, m_resolution, m_resolution);
    rhi::FramebufferDesc fb;
    fb.depth = rhi::Attachment{m_depthTex, 0, index};
    gpu.setAttachments(m_fbo, fb);
    gpu.bindFramebuffer(m_fbo);
    if (index == 0 && !gpu.framebufferComplete(m_fbo)) {
        std::fprintf(stderr, "[Fitzel] CSM framebuffer is incomplete\n");
    }
    gpu.clear(rhi::ClearDepth);
    // Slope/constant depth bias in the shadow pass. Kept modest so the shadow
    // stays attached to its caster (a large offset here reads as peter-panning);
    // the fragment shader adds a small remaining bias.
    gpu.setPolygonOffset(true, 1.2f, 2.0f);
}

void CascadedShadowMap::end(int viewportWidth, int viewportHeight) {
    rhi::Device& gpu = rhi::device();
    gpu.setPolygonOffsetEnabled(false);
    gpu.bindFramebuffer(rhi::FramebufferHandle{});
    gpu.setViewport(0, 0, viewportWidth, viewportHeight);
}

void CascadedShadowMap::bindTextureArray(std::uint32_t unit) const {
    rhi::device().bindTexture(static_cast<int>(unit), m_depthTex);
}

} // namespace fitzel
