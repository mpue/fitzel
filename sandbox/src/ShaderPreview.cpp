#include "ShaderPreview.hpp"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

#include <fitzel/render/Renderer.hpp>
#include <fitzel/rhi/Device.hpp>
#include <fitzel/scene/Camera.hpp>

#include "Primitives.hpp"

namespace rhi = fitzel::rhi;

namespace {

// The studio: a soft grey dome, darker under the horizon, with a big light box
// up to the right and a cooler strip to the left -- what a product shot is lit
// by, and what gives a metal something to mirror.
constexpr const char* kStudioFrag = R"(#version 330 core
in vec2 vNdc;
out vec4 FragColor;
uniform mat4 uInvViewProj;
uniform int  uTonemap;
vec3 aces(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}
void main() {
    vec4 far  = uInvViewProj * vec4(vNdc, 1.0, 1.0);
    vec4 near = uInvViewProj * vec4(vNdc, -1.0, 1.0);
    vec3 d = normalize(far.xyz / far.w - near.xyz / near.w);
    vec3 top = vec3(0.30, 0.32, 0.36), hor = vec3(0.17, 0.175, 0.185), bot = vec3(0.04, 0.04, 0.045);
    vec3 c = d.y > 0.0 ? mix(hor, top, pow(d.y, 0.6)) : mix(hor, bot, pow(-d.y, 0.5));
    c += vec3(4.0, 3.85, 3.6) * pow(max(dot(d, normalize(vec3(0.6, 0.6, 0.55))), 0.0), 90.0);
    c += vec3(0.7, 0.75, 0.9) * pow(max(dot(d, normalize(vec3(-0.8, 0.25, 0.3))), 0.0), 25.0);
    if (uTonemap == 1) c = pow(aces(c), vec3(1.0 / 2.2));
    FragColor = vec4(c, 1.0);
}
)";

// Linear HDR -> display, as lit.frag's toOutput does it (ACES and gamma).
constexpr const char* kTonemapFrag = R"(#version 330 core
in vec2 vNdc;
out vec4 FragColor;
uniform sampler2D uSrc;
vec3 aces(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}
void main() {
    vec3 c = texture(uSrc, vNdc * 0.5 + 0.5).rgb;
    FragColor = vec4(pow(aces(max(c, vec3(0.0))), vec3(1.0 / 2.2)), 1.0);
}
)";

fitzel::Mesh makeQuad() {
    const std::vector<fitzel::Vertex> verts = {
        {{-1.0f, -1.0f, 0.0f}, {0, 0, 1}, {0, 0}},
        {{ 1.0f, -1.0f, 0.0f}, {0, 0, 1}, {1, 0}},
        {{ 1.0f,  1.0f, 0.0f}, {0, 0, 1}, {1, 1}},
        {{-1.0f,  1.0f, 0.0f}, {0, 0, 1}, {0, 1}},
    };
    return fitzel::Mesh::create(verts, {0, 1, 2, 0, 2, 3});
}

// Everything a preview touches of the device, to put back: it draws inside the
// editor's frame, between the scene and the UI.
struct SavedState {
    rhi::FramebufferHandle fbo;
    rhi::ProgramHandle     prog;
    rhi::VertexArrayHandle vao;
    rhi::Rect              vp;
    glm::vec4              clear;
    rhi::RenderState       state;
    rhi::TextureHandle     tex[32];
    SavedState() {
        rhi::Device& gpu = rhi::device();
        fbo = gpu.boundFramebuffer(); prog = gpu.boundProgram(); vao = gpu.boundVertexArray();
        vp = gpu.viewport(); clear = gpu.clearColor(); state = gpu.renderState();
        for (int u = 0; u < 32; ++u) tex[u] = gpu.boundTexture(u);
    }
    ~SavedState() {
        rhi::Device& gpu = rhi::device();
        for (int u = 0; u < 32; ++u) gpu.bindTexture(u, tex[u]);
        gpu.bindFramebuffer(fbo);
        gpu.bindProgram(prog);
        gpu.bindVertexArray(vao);
        gpu.setViewport(vp);
        gpu.setClearColor(clear);
        gpu.setRenderState(state);
    }
};

} // namespace

ShaderPreview::ShaderPreview() = default;
ShaderPreview::~ShaderPreview() = default;

bool ShaderPreview::init() {
    if (m_ready) return true;
    if (m_failed) return false;
    const std::string vs = fitzel::Shader::readSource("assets/shaders/sky.vert");
    m_studio  = fitzel::Shader::fromSource(vs, kStudioFrag);
    m_tonemap = fitzel::Shader::fromSource(vs, kTonemapFrag);
    m_litOwned = std::make_unique<fitzel::Shader>(
        fitzel::Shader::fromFiles("assets/shaders/lit.vert", "assets/shaders/lit.frag"));
    m_lit = m_litOwned.get();
    if (!m_studio.isValid() || !m_tonemap.isValid() || !m_lit->isValid()) {
        m_failed = true;
        return false;
    }
    m_quad     = makeQuad();
    m_sphere   = std::make_unique<fitzel::Mesh>(fitzel::Mesh::create(makeSphereVerts(48, 64)));
    m_cube     = std::make_unique<fitzel::Mesh>(fitzel::Mesh::create(makeCubeVerts()));
    m_plane    = std::make_unique<fitzel::Mesh>(fitzel::Mesh::create(makePlaneVerts(16)));
    m_cylinder = std::make_unique<fitzel::Mesh>(fitzel::Mesh::create(makeCylinderYVerts(48)));
    // The post studio's own materials: a floor, a wall, and three balls --
    // matte white, red plastic, polished metal -- so a post effect has edges,
    // depth, colour and highlights to work on.
    auto mat = [&](glm::vec3 albedo, float rough, float metal) {
        fitzel::Material m(*m_lit);
        m.set("uColorMode", 0).set("uAlbedo", albedo).set("uRoughness", rough)
         .set("uReflectivity", metal).set("uHasNormalMap", 0).set("uHasOrmMap", 0)
         .set("uWaterLevel", -1.0e4f).set("uWetness", 0.0f).set("uMeshPaint", 0)
         .set("uAlphaCutout", 0).set("uWindowGrid", 0).set("uHasEmissionMap", 0);
        m_studioMats.push_back(std::move(m));
    };
    mat({0.30f, 0.30f, 0.31f}, 0.8f, 0.0f);   // floor
    mat({0.75f, 0.74f, 0.72f}, 0.9f, 0.0f);   // wall
    mat({0.85f, 0.85f, 0.85f}, 0.5f, 0.0f);   // white
    mat({0.80f, 0.06f, 0.05f}, 0.3f, 0.0f);   // red
    mat({0.95f, 0.93f, 0.90f}, 0.1f, 1.0f);   // metal
    m_renderer = std::make_unique<fitzel::Renderer>(1024, 2);
    m_ready = true;
    return true;
}

void ShaderPreview::ensureTargets(int w, int h) {
    w = std::max(w, 8);
    h = std::max(h, 8);
    if (m_out && m_w == w && m_h == h) return;
    using RT = fitzel::RenderTarget;
    m_hdr = std::make_unique<RT>(w, h, RT::Format::RGBA16F, /*depthAsTexture=*/true);
    m_mid = std::make_unique<RT>(w, h, RT::Format::RGBA16F);
    m_out = std::make_unique<RT>(w, h, RT::Format::RGBA8);
    m_w = w;
    m_h = h;
}

void ShaderPreview::drawStudio(const glm::mat4& invViewProj) {
    rhi::Device& gpu = rhi::device();
    const rhi::RenderState saved = gpu.renderState();
    gpu.setDepthTest(false);
    gpu.setDepthWrite(false);
    gpu.setCullEnabled(false);
    gpu.setBlendEnabled(false);
    m_studio.bind();
    m_studio.setMat4("uInvViewProj", invViewProj);
    m_quad.draw();
    gpu.setRenderState(saved);
}

void ShaderPreview::captureStudio() {
    if (m_studioCaptured) return;
    m_studio.bind();
    m_studio.setInt("uTonemap", 0);
    m_studioIbl.captureSky([&](const glm::mat4& ivp, const glm::vec3&) { drawStudio(ivp); },
                           glm::vec3(0.0f), glm::vec3(2.0f), 0.25f);
    m_studioCaptured = m_studioIbl.valid();
}

void ShaderPreview::renderSurface(const fitzel::Material& material, Shape shape, int w, int h,
                                  float yaw, float pitch, float time) {
    if (!init()) return;
    SavedState keep;
    rhi::Device& gpu = rhi::device();
    ensureTargets(w, h);
    captureStudio();

    const float aspect = static_cast<float>(m_w) / static_cast<float>(m_h);
    const float dist = shape == Shape::Plane ? 2.6f : 3.1f;
    const float yr = glm::radians(yaw), pr = glm::radians(std::clamp(pitch, -80.0f, 80.0f));
    const glm::vec3 centre(0.0f, shape == Shape::Plane ? 0.0f : 0.05f, 0.0f);
    const glm::vec3 eye = centre + dist * glm::vec3(std::cos(pr) * std::sin(yr), std::sin(pr),
                                                    std::cos(pr) * std::cos(yr));
    const glm::vec3 fwd = glm::normalize(centre - eye);
    const float camYaw   = glm::degrees(std::atan2(fwd.z, fwd.x));
    const float camPitch = glm::degrees(std::asin(std::clamp(fwd.y, -1.0f, 1.0f)));
    fitzel::Camera cam(eye, camYaw, camPitch);
    cam.setFov(35.0f);
    cam.setNearPlane(0.05f);
    cam.setFarPlane(50.0f);
    const glm::mat4 view = cam.viewMatrix();
    const glm::mat4 proj = cam.projectionMatrix(aspect);

    fitzel::DirectionalLight light;
    light.direction = glm::normalize(glm::vec3(0.55f, 0.75f, 0.45f));
    light.color     = glm::vec3(2.3f, 2.25f, 2.1f);
    light.ambient   = glm::vec3(0.12f, 0.125f, 0.135f);

    fitzel::Renderer& renderer = *m_renderer;
    renderer.setViewport(m_w, m_h);
    renderer.setExposure(1.0f);
    renderer.begin(cam, aspect, light);
    renderer.setSkyLight(&m_studioIbl, m_studioCaptured, 1.0f);

    if (fitzel::Shader* s = material.shader()) s->setFloat("fz_Time", time);
    const fitzel::Mesh* mesh = m_sphere.get();
    glm::mat4 model(1.0f);
    switch (shape) {
        case Shape::Sphere:   model = glm::scale(model, glm::vec3(1.5f)); break;
        case Shape::Cube:
            mesh = m_cube.get();
            model = glm::rotate(glm::scale(model, glm::vec3(0.95f)), 0.6f, glm::vec3(0, 1, 0));
            break;
        case Shape::Plane:
            mesh = m_plane.get();
            model = glm::scale(model, glm::vec3(2.2f));
            break;
        case Shape::Cylinder:
            mesh = m_cylinder.get();
            model = glm::scale(model, glm::vec3(1.1f, 1.3f, 1.1f));
            break;
    }
    // Marked reflective: kept out of its own probe, which is taken from inside it.
    renderer.submit(*mesh, material, model, true, /*reflective=*/true);
    if (shape != Shape::Plane)
        renderer.submit(*m_plane, m_studioMats[0],
                        glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.76f, 0.0f)) *
                            glm::scale(glm::mat4(1.0f), glm::vec3(8.0f)),
                        false);
    renderer.prepareShadows();
    renderer.prepareEnvProbe(centre, [&](const glm::mat4& ivp, const glm::vec3&) {
        m_studio.bind();
        m_studio.setInt("uTonemap", 0);
        drawStudio(ivp);
    });

    m_out->bind();
    gpu.setScissorTest(false);
    gpu.setClearColor(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    gpu.clear(rhi::ClearColor | rhi::ClearDepth);
    m_studio.bind();
    m_studio.setInt("uTonemap", 1);
    drawStudio(glm::inverse(proj * view));
    gpu.setDepthTest(true);
    gpu.setDepthWrite(true);
    renderer.renderScene(view, proj, eye, fitzel::Renderer::kNoClip, /*tonemap=*/true);
}

void ShaderPreview::tonemap(const fitzel::RenderTarget& src, const fitzel::RenderTarget& dst) {
    rhi::Device& gpu = rhi::device();
    dst.bind();
    gpu.setDepthTest(false);
    gpu.setCullEnabled(false);
    gpu.setBlendEnabled(false);
    m_tonemap.bind();
    src.bindColorTexture(0);
    m_tonemap.setInt("uSrc", 0);
    m_quad.draw();
}

void ShaderPreview::renderPost(const fitzel::Shader& program,
                               const std::function<void(const fitzel::Shader&)>& params,
                               bool display, int w, int h, float yaw, float time) {
    if (!init()) return;
    SavedState keep;
    rhi::Device& gpu = rhi::device();
    ensureTargets(w, h);
    captureStudio();

    const float aspect = static_cast<float>(m_w) / static_cast<float>(m_h);
    const float yr = glm::radians(yaw);
    const glm::vec3 centre(0.0f, 0.55f, 0.0f);
    const glm::vec3 eye = centre + glm::vec3(4.2f * std::sin(yr), 1.2f, 4.2f * std::cos(yr));
    const glm::vec3 fwd = glm::normalize(centre - eye);
    fitzel::Camera cam(eye, glm::degrees(std::atan2(fwd.z, fwd.x)),
                       glm::degrees(std::asin(std::clamp(fwd.y, -1.0f, 1.0f))));
    cam.setFov(45.0f);
    cam.setNearPlane(0.1f);
    cam.setFarPlane(60.0f);
    const glm::mat4 view = cam.viewMatrix();
    const glm::mat4 proj = cam.projectionMatrix(aspect);

    fitzel::DirectionalLight light;
    light.direction = glm::normalize(glm::vec3(0.45f, 0.7f, 0.55f));
    light.color     = glm::vec3(2.3f, 2.25f, 2.1f);
    light.ambient   = glm::vec3(0.12f, 0.125f, 0.135f);
    fitzel::Renderer& renderer = *m_renderer;
    renderer.setViewport(m_w, m_h);
    renderer.setExposure(1.0f);
    renderer.begin(cam, aspect, light);
    renderer.setSkyLight(&m_studioIbl, m_studioCaptured, 1.0f);
    const glm::mat4 I(1.0f);
    renderer.submit(*m_plane, m_studioMats[0],
                    glm::scale(glm::translate(I, glm::vec3(0, 0, 0)), glm::vec3(14.0f)), false);
    renderer.submit(*m_cube, m_studioMats[1],
                    glm::scale(glm::translate(I, glm::vec3(0, 1.5f, -2.2f)), glm::vec3(7.0f, 3.0f, 0.2f)));
    renderer.submit(*m_sphere, m_studioMats[2],
                    glm::scale(glm::translate(I, glm::vec3(-1.3f, 0.5f, 0.2f)), glm::vec3(1.0f)));
    renderer.submit(*m_sphere, m_studioMats[3],
                    glm::scale(glm::translate(I, glm::vec3(0.0f, 0.5f, 0.6f)), glm::vec3(1.0f)));
    renderer.submit(*m_sphere, m_studioMats[4],
                    glm::scale(glm::translate(I, glm::vec3(1.3f, 0.5f, 0.2f)), glm::vec3(1.0f)),
                    true, /*reflective=*/true);
    renderer.prepareShadows();
    renderer.prepareEnvProbe(glm::vec3(1.3f, 0.5f, 0.2f), [&](const glm::mat4& ivp, const glm::vec3&) {
        m_studio.bind();
        m_studio.setInt("uTonemap", 0);
        drawStudio(ivp);
    });

    // The scene, linear, with its depth.
    m_hdr->bind();
    gpu.setScissorTest(false);
    gpu.setClearColor(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    gpu.clear(rhi::ClearColor | rhi::ClearDepth);
    m_studio.bind();
    m_studio.setInt("uTonemap", 0);
    drawStudio(glm::inverse(proj * view));
    gpu.setDepthTest(true);
    gpu.setDepthWrite(true);
    renderer.renderScene(view, proj, eye, fitzel::Renderer::kNoClip, /*tonemap=*/false);

    // The pass, before or after the tonemap.
    auto run = [&](const fitzel::RenderTarget& src, const fitzel::RenderTarget& dst) {
        dst.bind();
        gpu.setDepthTest(false);
        gpu.setDepthWrite(false);
        gpu.setCullEnabled(false);
        gpu.setBlendEnabled(false);
        program.bind();
        src.bindColorTexture(0);
        m_hdr->bindDepthTexture(1);
        program.setInt("fz_Scene", 0);
        program.setInt("fz_Depth", 1);
        program.setVec2("fz_Resolution", glm::vec2(m_w, m_h));
        program.setVec2("fz_Texel", glm::vec2(1.0f / m_w, 1.0f / m_h));
        program.setFloat("fz_Near", cam.nearPlane());
        program.setFloat("fz_Far", cam.farPlane());
        program.setInt("fz_Ortho", 0);
        program.setMat4("fz_InvViewProj", glm::inverse(proj * view));
        program.setVec3("fz_CameraPos", eye);
        program.setInt("fz_Display", display ? 1 : 0);
        program.setFloat("fz_Time", time);
        if (params) params(program);
        m_quad.draw();
    };
    if (display) {
        tonemap(*m_hdr, *m_mid);
        run(*m_mid, *m_out);
    } else {
        run(*m_hdr, *m_mid);
        tonemap(*m_mid, *m_out);
    }
}

fitzel::rhi::TextureHandle ShaderPreview::texture() const {
    return m_out ? m_out->colorTexture() : fitzel::rhi::TextureHandle{};
}
int ShaderPreview::width() const { return m_w; }
int ShaderPreview::height() const { return m_h; }

std::vector<unsigned char> ShaderPreview::read() {
    std::vector<unsigned char> px;
    if (!m_out) return px;
    px.resize(static_cast<std::size_t>(m_w) * m_h * 4);
    rhi::device().readPixels(m_out->framebuffer(), 0, rhi::Rect{0, 0, m_w, m_h},
                             rhi::Format::RGBA8, px.data());
    return px;
}
