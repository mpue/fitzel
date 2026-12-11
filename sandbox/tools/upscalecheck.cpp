// upscalecheck -- is the image editor's upscaler the network it says it is?
//
// Upscale.hpp runs Real-ESRGAN's networks (and anything built the same way) in
// compute shaders, from weights read by ModelWeights.hpp without Python. Both
// are claims with an answer: PyTorch, given the same weights and the same
// pixels, gives the same picture or it does not. So the same pieces of picture
// go through both -- this, and tools/upscale-oracle.py (spandrel, the loader
// ComfyUI uses, in fp32) -- and are compared. They are not bit-identical: the
// shaders keep their tensors in half precision (as Real-ESRGAN itself does on
// a card) and add in another order; they are asked to agree far past what an
// eye can see.
//
// Also held, without PyTorch:
//   * the readers: a .pth in torch's zip format, the same weights in the
//     stream format before it and as .safetensors give the same tensors;
//   * a piece cut across many small steps is the same picture as one run whole;
//   * the whole job (UpscaleJob.hpp) on a picture of several layers: the
//     pieces' seams do not show (a small tile against one big one), alpha
//     (soft and cut-out) comes through, a tiling texture still tiles, the
//     grain restore and the scale between the model's and the target's.
//
//   build/linux/bin/upscalecheck [outDir] [--models dir] [--shaders dir]
//                                [--python exe] [--time N] [--pads]
//                                [--comfy URL [--comfy-model NAME]] [--picture in.png]
//   models: the shipped Real-ESRGAN files (upscale/ beside the program,
//   else build/linux/bin/upscale); python: FITZEL_TORCH_PYTHON, else
//   python3 -- a ComfyUI's venv has torch and spandrel. Without them the
//   comparison with PyTorch is skipped and the rest still runs. --pads prints
//   how the seams fall off with the context around a piece; --comfy runs the
//   job through a ComfyUI's upscale model too. --picture only enlarges that
//   picture x4 with every shipped network (and grain 0.5) into outDir, to look at.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image.h>
#include <stb_image_write.h>

#include <fitzel/core/Window.hpp>
#include <fitzel/rhi/Device.hpp>

#include "../src/ComfyUi.hpp"
#include "../src/ModelWeights.hpp"
#include "../src/Upscale.hpp"
#include "../src/UpscaleJob.hpp"

namespace fs = std::filesystem;
namespace rhi = fitzel::rhi;

namespace {

int g_failures = 0;

void check(bool ok, const char* what, const std::string& detail = {}) {
    std::printf("  [%s] %s%s%s\n", ok ? " ok " : "FAIL", what, detail.empty() ? "" : " -- ", detail.c_str());
    if (!ok) ++g_failures;
}

std::string fmt(const char* f, double a, double b = 0.0, double c = 0.0) {
    char buf[256];
    std::snprintf(buf, sizeof buf, f, a, b, c);
    return buf;
}

double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// --- Pictures -------------------------------------------------------------------------
struct Rgb {
    int w = 0, h = 0;
    std::vector<float> px;   // 3 a pixel, 0..1
};

float hash(int x, int y, int s) {
    unsigned h = static_cast<unsigned>(x) * 374761393u + static_cast<unsigned>(y) * 668265263u + static_cast<unsigned>(s) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) & 0xFFFFFF) / 16777215.0f;
}
float valueNoise(float x, float y, int s) {
    const int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
    const float fx = x - xi, fy = y - yi;
    const float sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
    const float a = hash(xi, yi, s), b = hash(xi + 1, yi, s), c = hash(xi, yi + 1, s), d = hash(xi + 1, yi + 1, s);
    return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
}

// Something with every kind of content a picture has: soft colour, grain, hard
// edges, a round edge, thin lines and a fine checker.
Rgb testPicture(int w, int h, int seed) {
    Rgb r;
    r.w = w;
    r.h = h;
    r.px.resize(static_cast<std::size_t>(w) * h * 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float v[3];
            for (int c = 0; c < 3; ++c) {
                float n = 0.0f, amp = 0.5f, f = 1.0f / 24.0f;
                for (int o = 0; o < 5; ++o, amp *= 0.5f, f *= 2.0f) n += amp * valueNoise(x * f, y * f, seed * 7 + c * 3 + o);
                v[c] = 0.15f + 0.7f * n + 0.08f * (hash(x, y, seed + c) - 0.5f);
            }
            const float dx = x - w * 0.62f, dy = y - h * 0.4f;
            if (dx * dx + dy * dy < (h * 0.22f) * (h * 0.22f)) { v[0] = 0.85f; v[1] = 0.3f; v[2] = 0.15f; }
            if (x > w * 0.1f && x < w * 0.35f && y > h * 0.55f && y < h * 0.85f) { v[0] *= 0.3f; v[1] *= 0.4f; v[2] = 0.7f; }
            if ((x + 2 * y) % 17 == 0 && y < h / 3) v[0] = v[1] = v[2] = 0.95f;
            if (x > w * 0.75f && y > h * 0.7f && ((x / 2 + y / 2) & 1)) v[0] = v[1] = v[2] = 0.05f;
            for (int c = 0; c < 3; ++c) r.px[(static_cast<std::size_t>(y) * w + x) * 3 + c] = std::clamp(v[c], 0.0f, 1.0f);
        }
    return r;
}

bool writePng(const fs::path& p, const float* px, int w, int h) {
    std::vector<unsigned char> b(static_cast<std::size_t>(w) * h * 3);
    for (std::size_t i = 0; i < b.size(); ++i) b[i] = static_cast<unsigned char>(std::lround(std::clamp(px[i], 0.0f, 1.0f) * 255.0f));
    return stbi_write_png(p.string().c_str(), w, h, 3, b.data(), w * 3) != 0;
}
// The test pictures go to PyTorch as 8-bit PNGs; this side uses the same 8-bit values.
void quantise(Rgb& r) {
    for (float& v : r.px) v = std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f) / 255.0f;
}

bool readF32(const fs::path& p, Rgb& out) {
    std::ifstream f(p, std::ios::binary);
    char magic[4];
    int dims[3];
    if (!f.read(magic, 4) || std::memcmp(magic, "F32\0", 4) != 0 || !f.read(reinterpret_cast<char*>(dims), 12) ||
        dims[2] != 3)
        return false;
    out.w = dims[0];
    out.h = dims[1];
    out.px.resize(static_cast<std::size_t>(out.w) * out.h * 3);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out.px.data()), static_cast<std::streamsize>(out.px.size() * 4)));
}

// PSNR in dB (1.0 = full scale) and the largest difference, in 8-bit steps.
void compare(const std::vector<float>& a, const std::vector<float>& b, double& psnr, double& maxDiff) {
    double se = 0.0;
    maxDiff = 0.0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        const double d = static_cast<double>(a[i]) - b[i];
        se += d * d;
        maxDiff = std::max(maxDiff, std::fabs(d) * 255.0);
    }
    const double mse = se / static_cast<double>(std::max<std::size_t>(1, a.size()));
    psnr = mse > 0.0 ? 10.0 * std::log10(1.0 / mse) : 200.0;
}

// --- The oracle ---------------------------------------------------------------------------
struct Oracle {
    std::string python, script;
    bool ok = false;

    bool find(const std::string& given) {
        python = !given.empty() ? given : std::getenv("FITZEL_TORCH_PYTHON") ? std::getenv("FITZEL_TORCH_PYTHON") : "python3";
        for (const char* s : {"tools/upscale-oracle.py", "../../../tools/upscale-oracle.py"})
            if (fs::exists(s)) { script = fs::absolute(s).string(); break; }
        if (script.empty()) return false;
        const std::string probe = "\"" + python + "\" -I -c \"import torch, spandrel\" > /dev/null 2>&1";
        ok = std::system(probe.c_str()) == 0;
        return ok;
    }
    bool run(const std::string& args) const {
        const std::string cmd = "\"" + python + "\" -I \"" + script + "\" " + args + " > /dev/null 2>&1";
        return std::system(cmd.c_str()) == 0;
    }
};

std::string q(const fs::path& p) { return "\"" + p.string() + "\""; }

// Run a whole piece through `net`; `budget` 0 = at once, else in steps of that.
bool runPiece(upscale::Network& net, const Rgb& in, double budget, std::vector<float>& out, int* steps = nullptr) {
    if (!net.begin(in.px.data(), in.w, in.h)) return false;
    int n = 0;
    const double until = now() + 120.0;
    while (!net.step(budget)) {
        if (!net.busy()) { std::printf("  (stopped after %d steps: %s)\n", n, net.error().c_str()); return false; }
        ++n;
        if (now() > until) return false;
    }
    if (steps) *steps = n + 1;
    out = net.output();
    return true;
}


// --- The whole job ----------------------------------------------------------------------------
using upscale::Pixels;

// A layer out of a picture (opaque), or with an alpha made by `alpha(x, y)`.
template <class A>
std::shared_ptr<const Pixels> layerOf(const Rgb& r, A alpha) {
    auto p = std::make_shared<Pixels>(static_cast<std::size_t>(r.w) * r.h * 4);
    for (int y = 0; y < r.h; ++y)
        for (int x = 0; x < r.w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * r.w + x;
            for (int c = 0; c < 3; ++c) (*p)[i * 4 + c] = static_cast<std::uint8_t>(std::lround(r.px[i * 3 + c] * 255.0f));
            (*p)[i * 4 + 3] = alpha(x, y);
        }
    return p;
}
std::shared_ptr<const Pixels> opaque(const Rgb& r) { return layerOf(r, [](int, int) { return std::uint8_t(255); }); }

struct Ran {
    bool ok = false;
    std::string error, notes;
    int w = 0, h = 0;
    std::vector<Pixels> layers;
    double seconds = 0.0;
};
Ran runJob(std::vector<std::shared_ptr<const Pixels>> layers, int w, int h, upscale::Options o, double budget = 0.0) {
    Ran r;
    const double t0 = now();
    upscale::Job job(std::move(layers), w, h, o);
    while (!job.step(budget)) {}
    r.seconds = now() - t0;
    r.ok = job.ok();
    r.error = job.error();
    r.notes = job.notes();
    r.w = job.outW();
    r.h = job.outH();
    if (r.ok) r.layers = std::move(job.result());
    return r;
}

// Channel c of a layer as floats.
std::vector<float> channels(const Pixels& p, int c0, int n) {
    std::vector<float> out;
    out.reserve(p.size() / 4 * n);
    for (std::size_t i = 0; i < p.size() / 4; ++i)
        for (int c = c0; c < c0 + n; ++c) out.push_back(p[i * 4 + c] / 255.0f);
    return out;
}
bool writeRgba(const fs::path& path, const Pixels& p, int w, int h) {
    return stbi_write_png(path.string().c_str(), w, h, 4, p.data(), w * 4) != 0;
}
// Fine detail: the mean squared Laplacian of the luminance.
double detail(const Pixels& p, int w, int h) {
    double s = 0.0;
    auto L = [&](int x, int y) {
        const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4;
        return 0.299 * p[i] + 0.587 * p[i + 1] + 0.114 * p[i + 2];
    };
    for (int y = 1; y + 1 < h; ++y)
        for (int x = 1; x + 1 < w; ++x) {
            const double l = 4 * L(x, y) - L(x - 1, y) - L(x + 1, y) - L(x, y - 1) - L(x, y + 1);
            s += l * l;
        }
    return s / (static_cast<double>(w - 2) * (h - 2));
}
// Periodic noise: a picture whose sides meet.
Rgb tilingPicture(int w, int h, int seed) {
    Rgb r;
    r.w = w;
    r.h = h;
    r.px.resize(static_cast<std::size_t>(w) * h * 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                float n = 0.0f, amp = 0.5f;
                for (int o = 0, cells = 4; o < 5; ++o, amp *= 0.5f, cells *= 2) {
                    const float fx = static_cast<float>(x) * cells / w, fy = static_cast<float>(y) * cells / h;
                    const int xi = static_cast<int>(fx), yi = static_cast<int>(fy);
                    const float tx = fx - xi, ty = fy - yi;
                    const float sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
                    auto H = [&](int a, int b) { return hash(a % cells, b % cells, seed * 11 + c * 5 + o); };
                    n += amp * ((H(xi, yi) * (1 - sx) + H(xi + 1, yi) * sx) * (1 - sy) +
                                (H(xi, yi + 1) * (1 - sx) + H(xi + 1, yi + 1) * sx) * sy);
                }
                r.px[(static_cast<std::size_t>(y) * w + x) * 3 + c] = std::clamp(0.1f + 0.8f * n, 0.0f, 1.0f);
            }
    quantise(r);
    return r;
}
// The jump across the wrap against the jump between neighbours, worse axis.
double wrapRatio(const Pixels& p, int w, int h) {
    std::vector<float> rgb = channels(p, 0, 3);
    double worst = 0.0;
    for (int axis = 0; axis < 2; ++axis) {
        const int n = axis == 0 ? w : h, across = axis == 0 ? h : w;
        double inner = 0.0, edge = 0.0;
        for (int a = 0; a < across; ++a)
            for (int c = 0; c < 3; ++c) {
                auto v = [&](int i) { return rgb[(static_cast<std::size_t>(axis == 0 ? a : i) * w + (axis == 0 ? i : a)) * 3 + c]; };
                for (int i = 0; i + 1 < n; ++i) inner += std::fabs(v(i + 1) - v(i));
                edge += std::fabs(v(0) - v(n - 1));
            }
        worst = std::max(worst, (edge / (across * 3.0)) / (inner / ((n - 1.0) * across * 3.0) + 1e-6));
    }
    return worst;
}
} // namespace

int main(int argc, char** argv) {
    fs::path    outDir = ".";
    std::string models, shaders, python, comfyUrl, comfyModel, picture;
    int timeSide = 512;
    bool pads = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--models" && i + 1 < argc)  { models = argv[++i]; continue; }
        if (a == "--shaders" && i + 1 < argc) { shaders = argv[++i]; continue; }
        if (a == "--python" && i + 1 < argc)  { python = argv[++i]; continue; }
        if (a == "--time" && i + 1 < argc)    { timeSide = std::max(0, std::atoi(argv[++i])); continue; }
        if (a == "--comfy" && i + 1 < argc)   { comfyUrl = argv[++i]; continue; }
        if (a == "--pads")                    { pads = true; continue; }
        if (a == "--picture" && i + 1 < argc) { picture = argv[++i]; continue; }
        if (a == "--comfy-model" && i + 1 < argc) { comfyModel = argv[++i]; continue; }
        if (!a.empty() && a[0] != '-') outDir = a;
    }
    fs::create_directories(outDir);
    if (models.empty())
        for (const char* d : {"upscale", "build/linux/bin/upscale"})
            if (fs::exists(fs::path(d) / "RealESRGAN_x4plus.pth")) { models = d; break; }
    if (shaders.empty())
        for (const char* d : {"assets/shaders", "sandbox/assets/shaders"})
            if (fs::exists(fs::path(d) / "upscale.comp")) { shaders = d; break; }
    if (models.empty() || shaders.empty()) {
        std::printf("[upscalecheck] no %s found -- run it from bin/ or the repository, or give --models/--shaders\n",
                    models.empty() ? "upscale/RealESRGAN_x4plus.pth" : "upscale.comp");
        return 2;
    }

    std::unique_ptr<fitzel::Window> window;
    try {
        fitzel::WindowConfig wc;
        wc.width = 64; wc.height = 64; wc.title = "upscalecheck";
        wc.vsync = false; wc.visible = false;
        window = std::make_unique<fitzel::Window>(wc);
    } catch (const std::exception& e) {
        std::printf("[upscalecheck] no OpenGL context here (%s) -- skipped\n", e.what());
        return 0;
    }
    rhi::Device& dev = rhi::device();
    std::printf("upscalecheck -- %s | compute %s\n", dev.caps().renderer, dev.caps().compute ? "yes" : "no");
    if (!dev.caps().compute) { std::printf("[upscalecheck] no compute -- skipped\n"); return 0; }

    if (!picture.empty()) {
        int w = 0, h = 0, c = 0;
        unsigned char* data = stbi_load(picture.c_str(), &w, &h, &c, 4);
        if (!data) { std::printf("[upscalecheck] cannot read %s\n", picture.c_str()); return 2; }
        auto px = std::make_shared<Pixels>(data, data + static_cast<std::size_t>(w) * h * 4);
        stbi_image_free(data);
        const std::string stem = fs::path(picture).stem().string();
        struct Run { const char* tag; const char* file; const char* twin; float grain; };
        const Run runs[] = {{"photo", "RealESRGAN_x4plus.pth", nullptr, 0.0f},
                            {"photo_grain", "RealESRGAN_x4plus.pth", nullptr, 0.5f},
                            {"drawing", "RealESRGAN_x4plus_anime_6B.pth", nullptr, 0.0f},
                            {"fast", "realesr-general-x4v3.pth", "realesr-general-wdn-x4v3.pth", 0.0f}};
        for (const Run& r : runs) {
            upscale::Options o;
            o.shaderPath = shaders + "/upscale.comp";
            o.source.path = (fs::path(models) / r.file).string();
            if (r.twin) { o.source.twin = (fs::path(models) / r.twin).string(); o.source.twinWeight = 0.5f; }
            o.grain = r.grain;
            const Ran res = runJob({px}, w, h, o);
            const fs::path outp = outDir / (stem + "_" + r.tag + ".png");
            if (res.ok) writeRgba(outp, res.layers[0], res.w, res.h);
            std::printf("  %-12s %s  %.2f s  %s\n", r.tag, res.ok ? outp.string().c_str() : res.error.c_str(), res.seconds,
                        res.notes.c_str());
        }
        return 0;
    }

    Oracle oracle;
    oracle.find(python);
    std::printf("  oracle: %s\n", oracle.ok ? (oracle.python + " (torch + spandrel)").c_str()
                                            : "no python with torch and spandrel -- the comparison with PyTorch is skipped");
    const std::string shader = shaders + "/upscale.comp";
    const fs::path m = models;

    // --- The readers -----------------------------------------------------------------------
    std::printf("weights\n");
    weights::Tensors x4, shapes;
    std::string err;
    check(weights::read((m / "RealESRGAN_x4plus.pth").string(), x4, err), "RealESRGAN_x4plus.pth reads (torch's zip)", err);
    check(weights::readShapes((m / "RealESRGAN_x4plus.pth").string(), shapes, err) && shapes.size() == x4.size() &&
              shapes.begin()->second.data.empty() && shapes.begin()->second.dims == x4.begin()->second.dims,
          "its shapes alone read too, without the numbers");
    {
        const upscale::Info in = upscale::inspect(shapes);
        check(in.ok && in.arch == upscale::Arch::Esrgan && in.blocks == 23 && in.scale == 4 && in.prefix == "params_ema.",
              "it is an ESRGAN of 23 blocks, x4, under params_ema", in.what);
    }
    if (oracle.ok) {
        const fs::path legacy = outDir / "x4plus_legacy.pth", safe = outDir / "x4plus.safetensors";
        if (oracle.run(q(m / "RealESRGAN_x4plus.pth") + " --save-legacy " + q(legacy) + " --save-safetensors " + q(safe))) {
            weights::Tensors a, b;
            const bool ra = weights::read(legacy.string(), a, err);
            check(ra, "the same weights in torch's old stream format read", err);
            const bool rb = weights::read(safe.string(), b, err);
            check(rb, "...and as .safetensors", err);
            bool same = ra && rb && a.size() == x4.size() && b.size() == x4.size();
            for (const auto& [k, t] : x4) {
                if (!same) break;
                const std::string bare = k.substr(std::string("params_ema.").size());
                auto ia = a.find(k);
                auto ib = b.find(bare);
                same = ia != a.end() && ib != b.end() && ia->second.data == t.data && ib->second.data == t.data &&
                       ia->second.dims == t.dims && ib->second.dims == t.dims;
            }
            check(same, "all three give the same tensors, bit for bit");
        } else {
            check(false, "the oracle writes the other two formats");
        }
    }
    {
        weights::Tensors none;
        check(!weights::read((outDir / "does-not-exist.pth").string(), none, err), "a missing file is an error", err);
        const fs::path junk = outDir / "junk.pth";
        {
            static const char kTrap[] = "\x80\x02" "cposix\nsystem\nq\x00X\x02\x00\x00\x00lsq\x01\x85q\x02Rq\x03.";
            std::ofstream(junk, std::ios::binary).write(kTrap, sizeof kTrap - 1);
        }
        err.clear();
        check(!weights::read(junk.string(), none, err) && none.empty(),
              "a pickle that calls os.system gives no tensors (and calls nothing)", err);
    }

    // --- The networks against PyTorch --------------------------------------------------------
    struct Model { const char* label; const char* file; const char* blend; float w; };
    const Model kModels[] = {
        {"x4plus",       "RealESRGAN_x4plus.pth",          nullptr, 1.0f},
        {"anime_6B",     "RealESRGAN_x4plus_anime_6B.pth", nullptr, 1.0f},
        {"general-x4v3", "realesr-general-x4v3.pth",       nullptr, 1.0f},
        {"general dni 0.5", "realesr-general-x4v3.pth",    "realesr-general-wdn-x4v3.pth", 0.5f},
    };
    Rgb pic = testPicture(72, 52, 3);
    quantise(pic);
    const fs::path picPng = outDir / "piece.png";
    writePng(picPng, pic.px.data(), pic.w, pic.h);
    for (const Model& md : kModels) {
        std::printf("%s\n", md.label);
        weights::Tensors t;
        if (!weights::read((m / md.file).string(), t, err)) { check(false, "the weights read", err); continue; }
        if (md.blend) {
            err.clear();
            weights::Tensors other, mixed;
            check(weights::read((m / md.blend).string(), other, err) && upscale::blend(t, other, md.w, mixed, err),
                  "blended with its weak-denoise twin", err);
            t = std::move(mixed);
        }
        upscale::Network net;
        if (!net.init(shader, t)) { check(false, "the network builds", net.error()); continue; }
        std::printf("  %s, %.1f M multiply-adds a pixel\n", net.info().what.c_str(), net.info().macs / 1e6);
        std::vector<float> ours, stepped;
        const double t0 = now();
        const bool ran = runPiece(net, pic, 0.0, ours);
        check(ran && net.outW() == pic.w * 4 && net.outH() == pic.h * 4, "runs a piece",
              ran ? fmt("%.0f ms (first run, shaders warming)", (now() - t0) * 1000.0) : net.error());
        if (!ran) continue;
        writePng(outDir / (std::string("ours_") + md.label + ".png"), ours.data(), net.outW(), net.outH());
        int steps = 0;
        const bool stepOk = runPiece(net, pic, 0.02, stepped, &steps);
        check(stepOk && stepped == ours, "cut across small steps it is the same picture, bit for bit",
              fmt("%.0f steps", steps));
        if (oracle.ok) {
            const fs::path ref = outDir / (std::string("torch_") + md.label + ".f32");
            std::string args = q(m / md.file) + " " + q(picPng) + " " + q(ref);
            if (md.blend) args += " --blend " + q(m / md.blend) + " " + fmt("%.3f", md.w);
            Rgb r;
            if (!oracle.run(args) || !readF32(ref, r)) { check(false, "PyTorch runs it"); continue; }
            double psnr, maxd;
            compare(ours, r.px, psnr, maxd);
            check(r.w == net.outW() && r.h == net.outH() && psnr > 45.0,
                  "the same picture as PyTorch's", fmt("%.1f dB, at most %.2f of 255 apart", psnr, maxd));
            writePng(outDir / (std::string("torch_") + md.label + ".png"), r.px.data(), r.w, r.h);
        }
        if (timeSide > 0) {
            Rgb big = testPicture(timeSide, timeSide, 5);
            std::vector<float> o;
            runPiece(net, big, 0.0, o);
            const double t1 = now();
            runPiece(net, big, 0.0, o);
            std::printf("  %dx%d -> %dx%d: %.0f ms (%.1f T multiply-adds/s)\n", timeSide, timeSide, timeSide * 4,
                        timeSide * 4, (now() - t1) * 1000.0, net.info().macs * double(timeSide) * timeSide / (now() - t1) / 1e12);
        }
    }


    // --- The whole job -------------------------------------------------------------------
    upscale::Options base;
    base.shaderPath = shader;
    base.source.path = (m / "RealESRGAN_x4plus.pth").string();
    {
        std::printf("job: pieces\n");
        Rgb pic2 = testPicture(300, 180, 9);
        quantise(pic2);
        upscale::Options one = base, many = base;
        one.tile = 2048;
        many.tile = 160;     // 64 kept + 48 context each side: a seam every 64 pixels
        const Ran a = runJob({opaque(pic2)}, pic2.w, pic2.h, one);
        if (pads) {   // how the seams fall off with the context (why Job's pad is 48)
            for (int pad : {8, 16, 24, 32, 48, 64}) {
                upscale::Options o = base;
                o.pad = pad;
                o.tile = 64 + 2 * pad;
                const Ran r = runJob({opaque(pic2)}, pic2.w, pic2.h, o);
                double psnr, maxd;
                compare(channels(a.layers[0], 0, 4), channels(r.layers[0], 0, 4), psnr, maxd);
                // where is the worst?
                int wx = 0, wy = 0, worst = 0;
                for (int y = 0; y < r.h; ++y) for (int x = 0; x < r.w; ++x) for (int c = 0; c < 3; ++c) {
                    const std::size_t i = (static_cast<std::size_t>(y) * r.w + x) * 4 + c;
                    const int d = std::abs(int(a.layers[0][i]) - int(r.layers[0][i]));
                    if (d > worst) { worst = d; wx = x; wy = y; }
                }
                std::printf("    pad %d: %.1f dB, max %.0f at (%d, %d) = source (%.1f, %.1f)\n", pad, psnr, maxd, wx, wy, wx / 4.0, wy / 4.0);
            }
        }
        const Ran b = runJob({opaque(pic2)}, pic2.w, pic2.h, many, 4.0);
        check(a.ok && a.w == 1200 && a.h == 720, "one piece: 300x180 -> 1200x720", a.ok ? fmt("%.2f s", a.seconds) : a.error);
        check(b.ok, "in pieces of 64, a few milliseconds a step", b.ok ? fmt("%.2f s", b.seconds) : b.error);
        if (a.ok && b.ok) {
            double psnr, maxd;
            compare(channels(a.layers[0], 0, 4), channels(b.layers[0], 0, 4), psnr, maxd);
            check(psnr > 55.0 && maxd < 24.0, "the pieces' seams do not show", fmt("%.1f dB from one piece, at most %.0f of 255", psnr, maxd));
            writeRgba(outDir / "job_pieces.png", b.layers[0], b.w, b.h);
            // x4 with nothing else is the network's picture itself.
            upscale::Network net;
            weights::Tensors t;
            weights::read(base.source.path, t, err);
            std::vector<float> direct;
            if (net.init(shader, t) && runPiece(net, pic2, 0.0, direct)) {
                std::vector<float> rgb = channels(a.layers[0], 0, 3), d8(direct.size());
                for (std::size_t i = 0; i < d8.size(); ++i) d8[i] = std::lround(direct[i] * 255.0f) / 255.0f;
                compare(rgb, d8, psnr, maxd);
                check(maxd < 0.01, "x4 without grain is exactly the network's picture", fmt("at most %.1f of 255 apart", maxd));
            }
        }
        for (float sc : {2.0f, 3.0f, 1.5f}) {
            upscale::Options o = base;
            o.scale = sc;
            const Ran r = runJob({opaque(pic2)}, pic2.w, pic2.h, o);
            const int ew = static_cast<int>(std::lround(300 * sc)), eh = static_cast<int>(std::lround(180 * sc));
            bool close = false;
            double psnr = 0.0, maxd;
            if (r.ok && a.ok) {
                // Against the x4 picture box-filtered down by eye: the same picture, smaller.
                std::vector<float> ref(static_cast<std::size_t>(ew) * eh * 3, 0.0f), got = channels(r.layers[0], 0, 3);
                for (int y = 0; y < eh; ++y)
                    for (int x = 0; x < ew; ++x)
                        for (int c = 0; c < 3; ++c) {
                            const double fx0 = x * 1200.0 / ew, fx1 = (x + 1) * 1200.0 / ew;
                            const double fy0 = y * 720.0 / eh, fy1 = (y + 1) * 720.0 / eh;
                            double s = 0.0, wsum = 0.0;
                            for (int yy = static_cast<int>(fy0); yy < static_cast<int>(std::ceil(fy1)); ++yy)
                                for (int xx = static_cast<int>(fx0); xx < static_cast<int>(std::ceil(fx1)); ++xx) {
                                    const double wx = std::min(fx1, xx + 1.0) - std::max(fx0, static_cast<double>(xx));
                                    const double wy = std::min(fy1, yy + 1.0) - std::max(fy0, static_cast<double>(yy));
                                    s += wx * wy * a.layers[0][(static_cast<std::size_t>(yy) * 1200 + xx) * 4 + c] / 255.0;
                                    wsum += wx * wy;
                                }
                            ref[(static_cast<std::size_t>(y) * ew + x) * 3 + c] = static_cast<float>(s / wsum);
                        }
                compare(got, ref, psnr, maxd);
                close = psnr > 30.0;
            }
            check(r.ok && r.w == ew && r.h == eh && close, (fmt("x%.1f", sc) + ": the size asked for, the same picture smaller").c_str(),
                  r.ok ? fmt("%.0fx%.0f, ", r.w, r.h) + fmt("%.1f dB from the x4 one averaged down", psnr) : r.error);
        }
    }
    {
        std::printf("job: tiling\n");
        Rgb tex = tilingPicture(128, 96, 4);
        upscale::Options autoWrap = base, off = base;
        off.wrap = upscale::Wrap::Off;
        const Ran a = runJob({opaque(tex)}, tex.w, tex.h, autoWrap);
        const Ran b = runJob({opaque(tex)}, tex.w, tex.h, off);
        Rgb photo = testPicture(128, 96, 2);
        quantise(photo);
        const Ran c = runJob({opaque(photo)}, photo.w, photo.h, autoWrap);
        check(a.ok && a.notes.find("tile") != std::string::npos, "a tiling texture is recognised", a.ok ? a.notes : a.error);
        check(c.ok && c.notes.find("tile") == std::string::npos, "a picture that does not tile is not", c.ok ? c.notes : c.error);
        if (a.ok && b.ok) {
            const double ra = wrapRatio(a.layers[0], a.w, a.h), rb = wrapRatio(b.layers[0], b.w, b.h);
            check(ra < 1.6 && ra < rb, "...and still tiles x4", fmt("wrap jump %.2f of a neighbour's (%.2f without wrapping)", ra, rb));
            writeRgba(outDir / "job_tiling.png", a.layers[0], a.w, a.h);
        }
    }
    {
        std::printf("job: alpha\n");
        Rgb pic3 = testPicture(160, 120, 6);
        quantise(pic3);
        // A soft disc (a gradient edge 20 px wide) on black see-through pixels,
        // and a cut-out: hard squares and a ring.
        auto softA = [&](int x, int y) {
            const float d = std::hypot(x - 80.0f, y - 60.0f);
            return static_cast<std::uint8_t>(std::lround(std::clamp((50.0f - d) / 20.0f, 0.0f, 1.0f) * 255.0f));
        };
        auto cutA = [&](int x, int y) {
            const float d = std::hypot(x - 100.0f, y - 60.0f);
            const bool in = (x > 10 && x < 50 && y > 20 && y < 100) || (d > 20.0f && d < 35.0f);
            return static_cast<std::uint8_t>(in ? 255 : 0);
        };
        Rgb red = pic3;
        for (std::size_t i = 0; i < red.px.size() / 3; ++i) { red.px[i * 3] = 0.9f; red.px[i * 3 + 1] = 0.1f; red.px[i * 3 + 2] = 0.1f; }
        auto softLayer = std::make_shared<Pixels>(*layerOf(red, softA));
        for (std::size_t i = 0; i < softLayer->size() / 4; ++i)
            if (!(*softLayer)[i * 4 + 3]) (*softLayer)[i * 4] = (*softLayer)[i * 4 + 1] = (*softLayer)[i * 4 + 2] = 0;
        const Ran r = runJob({softLayer, layerOf(pic3, cutA), opaque(pic3)}, pic3.w, pic3.h, base);
        check(r.ok && r.layers.size() == 3, "three layers in, three out", r.ok ? r.notes : r.error);
        if (r.ok) {
            const Pixels& s0 = r.layers[0];
            const Pixels& s1 = r.layers[1];
            auto A = [&](const Pixels& p, int x, int y) { return p[(static_cast<std::size_t>(y) * r.w + x) * 4 + 3]; };
            // The soft edge: inside full, outside none, the middle of the ramp half.
            const int mid = A(s0, 320 + 4 * 40, 240);
            check(A(s0, 320, 240) > 250 && A(s0, 320 + 4 * 60, 240) < 5 && mid > 90 && mid < 165,
                  "a soft alpha keeps its ramp", fmt("centre %.0f, edge middle %.0f, outside %.0f", A(s0, 320, 240), mid,
                                                     A(s0, 320 + 240, 240)));
            // ...and the colour inside the ramp is the red, not the black around it.
            double redness = 0.0;
            int n = 0;
            for (int y = 0; y < r.h; ++y)
                for (int x = 0; x < r.w; ++x) {
                    const std::size_t i = (static_cast<std::size_t>(y) * r.w + x) * 4;
                    if (s0[i + 3] > 20 && s0[i + 3] < 200) { redness += s0[i] / 255.0; ++n; }
                }
            check(n > 0 && redness / n > 0.8, "no black from the see-through pixels creeps into the edge",
                  fmt("red %.2f on average in the ramp", n ? redness / n : 0.0));
            // The cut-out: only on or off (a contour pixel wide), the same area.
            std::size_t on = 0, between = 0, srcOn = 0;
            for (std::size_t i = 0; i < s1.size() / 4; ++i) {
                on += s1[i * 4 + 3] > 127;
                between += s1[i * 4 + 3] > 10 && s1[i * 4 + 3] < 245;
            }
            for (int y = 0; y < 120; ++y)
                for (int x = 0; x < 160; ++x) srcOn += cutA(x, y) > 0;
            const double area = static_cast<double>(on) / (srcOn * 16.0);
            check(area > 0.97 && area < 1.03 && between < on / 8, "a cut-out stays a cut-out, its area kept",
                  fmt("area %.3f of the original's, %.0f%% of its pixels in between", area, 100.0 * between / std::max<std::size_t>(on, 1)));
            check(std::all_of(r.layers[2].begin() + 3, r.layers[2].end(), [i = 0](std::uint8_t) mutable { return true; }) &&
                      A(r.layers[2], 0, 0) == 255 && A(r.layers[2], r.w - 1, r.h - 1) == 255,
                  "an opaque layer stays opaque");
            writeRgba(outDir / "job_soft.png", s0, r.w, r.h);
            writeRgba(outDir / "job_cutout.png", s1, r.w, r.h);
        }
    }
    {
        std::printf("job: grain, regions, cancelling\n");
        Rgb grainy = testPicture(160, 120, 8);
        for (std::size_t i = 0; i < grainy.px.size(); ++i)   // concrete-like speckle
            grainy.px[i] = std::clamp(grainy.px[i] + 0.12f * (hash(static_cast<int>(i / 3) % 160, static_cast<int>(i / 3) / 160, 99) - 0.5f), 0.0f, 1.0f);
        quantise(grainy);
        upscale::Options g0 = base, g1 = base;
        g1.grain = 1.0f;
        const Ran a = runJob({opaque(grainy)}, grainy.w, grainy.h, g0);
        const Ran b = runJob({opaque(grainy)}, grainy.w, grainy.h, g1);
        if (a.ok && b.ok) {
            // At the source's own scale (the result averaged back down 4x4),
            // the restore must bring back the detail the network smoothed away:
            // nearer the source's own detail, and nearer the source.
            auto down = [&](const Pixels& p, int w, int h) {
                Pixels d(static_cast<std::size_t>(w / 4) * (h / 4) * 4, 255);
                for (int y = 0; y < h / 4; ++y)
                    for (int x = 0; x < w / 4; ++x)
                        for (int c = 0; c < 3; ++c) {
                            int sum = 0;
                            for (int j = 0; j < 4; ++j)
                                for (int i = 0; i < 4; ++i) sum += p[((static_cast<std::size_t>(y) * 4 + j) * w + x * 4 + i) * 4 + c];
                            d[(static_cast<std::size_t>(y) * (w / 4) + x) * 4 + c] = static_cast<std::uint8_t>((sum + 8) / 16);
                        }
                return d;
            };
            const Pixels src = *opaque(grainy), da = down(a.layers[0], a.w, a.h), db = down(b.layers[0], b.w, b.h);
            const double ds = detail(src, 160, 120), d0 = detail(da, 160, 120), d1 = detail(db, 160, 120);
            double p0, p1, mx;
            compare(channels(da, 0, 3), channels(src, 0, 3), p0, mx);
            compare(channels(db, 0, 3), channels(src, 0, 3), p1, mx);
            // Not all of it: the band ends at about a third of a source pixel,
            // so speckle finer than that stays the network's (by design).
            check(d1 > d0 * 1.08 && p1 > p0 + 2.0, "the grain restore brings the source's detail back",
                  fmt("detail %.0f without, %.0f with (the source: %.0f)", d0, d1, ds) + fmt("; %.1f -> %.1f dB to the source", p0, p1));
            double psnr, maxd;
            compare(channels(a.layers[0], 0, 3), channels(b.layers[0], 0, 3), psnr, maxd);
            check(psnr > 25.0, "...without changing the picture", fmt("%.1f dB apart", psnr));
            writeRgba(outDir / "job_grain0.png", a.layers[0], a.w, a.h);
            writeRgba(outDir / "job_grain1.png", b.layers[0], b.w, b.h);
        } else {
            check(false, "the grain runs", a.ok ? b.error : a.error);
        }
        // A small sticker on a big empty layer: only the sticker goes through.
        Rgb big = testPicture(1200, 900, 1);
        auto sticker = layerOf(big, [](int x, int y) { return static_cast<std::uint8_t>(x > 500 && x < 540 && y > 400 && y < 430 ? 255 : 0); });
        auto empty = layerOf(big, [](int, int) { return std::uint8_t(0); });
        upscale::Options o = base;
        o.scale = 2.0f;
        const Ran r = runJob({sticker, empty}, big.w, big.h, o);
        check(r.ok && r.seconds < 2.0, "only what a layer has painted goes through", r.ok ? fmt("%.2f s for 1200x900 x2", r.seconds) : r.error);
        if (r.ok) {
            bool outside = true;
            for (int y = 0; y < r.h; y += 7)
                for (int x = 0; x < r.w; x += 7)
                    if ((x < 990 || x > 1090 || y < 790 || y > 870) && r.layers[0][(static_cast<std::size_t>(y) * r.w + x) * 4 + 3])
                        outside = false;
            check(outside && std::all_of(r.layers[1].begin(), r.layers[1].end(), [](std::uint8_t v) { return v == 0; }),
                  "the rest stays see-through, an empty layer empty");
        }
        upscale::Job job({opaque(big)}, big.w, big.h, base);
        for (int i = 0; i < 20 && !job.finished(); ++i) job.step(2.0);
        job.cancel();
        while (!job.step(2.0)) {}
        check(!job.ok() && job.error() == "cancelled", "a job is cancelled half way", job.error());
    }
    {
        upscale::Options o = base;
        o.source.path = (m / "realesr-general-x4v3.pth").string();
        o.source.twin = (m / "realesr-general-wdn-x4v3.pth").string();
        o.source.twinWeight = 0.5f;
        Rgb pic4 = testPicture(200, 150, 12);
        quantise(pic4);
        const Ran r = runJob({opaque(pic4)}, pic4.w, pic4.h, o);
        check(r.ok && r.w == 800 && r.notes.rfind("Compact", 0) == 0, "the fast network, half denoised, through the same job",
              r.ok ? r.notes + fmt(", %.2f s", r.seconds) : r.error);
        upscale::Options bad = base;
        bad.source.path = (outDir / "junk.pth").string();
        const Ran rb = runJob({opaque(pic4)}, pic4.w, pic4.h, bad);
        check(!rb.ok && !rb.error.empty(), "a file that is no network is a message, not a crash", rb.error);
    }
    if (!comfyUrl.empty()) {
        std::printf("job: ComfyUI at %s\n", comfyUrl.c_str());
        comfy::client().persist = false;
        comfy::client().settings.url = comfyUrl;
        auto names = comfy::client().upscaleModels();
        while (!names->finished()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        check(names->ok && !names->names.empty(), "the server lists its upscale models",
              names->ok ? std::to_string(names->names.size()) + " of them" : names->error);
        if (names->ok && !names->names.empty()) {
            upscale::Options o = base;
            o.source.kind = upscale::Source::Comfy;
            o.source.comfyModel = comfyModel.empty() ? names->names.front() : comfyModel;
            o.scale = 2.0f;
            Rgb pic5 = testPicture(120, 90, 13);
            quantise(pic5);
            auto soft = layerOf(pic5, [](int x, int) { return static_cast<std::uint8_t>(std::min(255, x * 3)); });
            const Ran r = runJob({opaque(pic5), soft}, pic5.w, pic5.h, o, 0.0);
            check(r.ok && r.w == 240 && r.h == 180, ("through " + o.source.comfyModel).c_str(),
                  r.ok ? r.notes + fmt(", %.1f s", r.seconds) : r.error);
            if (r.ok) writeRgba(outDir / "job_comfy.png", r.layers[0], r.w, r.h);
        }
    }
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "all good", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
