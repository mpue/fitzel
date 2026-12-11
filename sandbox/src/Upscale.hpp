#pragma once

#include <string>
#include <vector>

#include "ModelWeights.hpp"
#include "fitzel/rhi/Types.hpp"

// The image editor's AI upscaler, the network part: an ESRGAN-family network
// run on the card through the RHI (assets/shaders/upscale.comp), the way the
// path tracer's denoiser runs OIDN's (Denoise.hpp).
//
// WHY A NETWORK AND WHY THIS ONE. Enlarging a picture by any filter -- bicubic,
// Lanczos -- can only spread the pixels it has: edges go soft, a texture's grain
// turns to mush, and four times the size looks it. A super-resolution network
// has learnt what the missing detail of such pictures usually is and draws it.
// Real-ESRGAN (Xintao Wang et al., BSD-3-Clause) is the one the open tools
// settled on: its weights are published, it was trained on degraded pictures
// (blur, noise, JPEG) so it copes with real ones rather than only with clean
// downscales, and its architecture is the one most community upscalers share,
// so the same code runs those too. What it needs is convolutions, which a
// compute shader does well -- so, as with the denoiser, no inference library:
// the network runs on the context the editor already has, GL or Vulkan.
//
// THE NETWORKS, recognised from their tensors' names and shapes, whichever
// file they came in (ModelWeights.hpp):
//   ESRGAN   RRDBNet, as Real-ESRGAN names it (conv_first, body.N.rdbM.convK
//            ...) and as the original ESRGAN did (model.0, model.1.sub.N.RDBM
//            ...): Real-ESRGAN x4plus, x4plus_anime_6B, x2plus, and the
//            "4x-..." models trained on it (UltraSharp v1, Remacri, Siax ...).
//   Compact  SRVGGNetCompact: Real-ESRGAN's general-x4v3 (and its weak-denoise
//            twin, which Blend() mixes in by a strength), animevideov3 ...
// Transformers (DAT, SwinIR, HAT -- UltraSharp v2 is a DAT) are another kind of
// arithmetic; Info says so, and the Image editor sends those to ComfyUI.
//
// A picture goes through in pieces (tiles) small enough for the card's memory,
// each with a border of context that is cut off again (UpscaleJob.cpp); this
// class runs one piece, cut across frames by a time budget like the denoiser,
// so the editor never stalls while it works.
namespace upscale {

enum class Arch { Esrgan, Compact };

// What a network is, read off its tensors (readShapes is enough).
struct Info {
    bool        ok = false;
    Arch        arch = Arch::Esrgan;
    int         scale = 4;          // output pixels per input pixel, each way
    int         unshuffle = 1;      // ESRGAN x2 / x1: input pixels folded into channels first
    int         feat = 0, grow = 0, blocks = 0;  // ESRGAN
    int         convs = 0;          // Compact: its feat -> feat convolutions
    int         ups = 0;            // ESRGAN: its x2 steps
    std::string prefix;             // what the names start with ("params_ema.", "")
    bool        oldNames = false;   // ESRGAN's original key names (model.0 ...)
    long long   macs = 0;           // multiply-adds per input pixel
    std::string what;               // "ESRGAN, 23 blocks, x4" -- or why it is not one this runs
};
Info inspect(const weights::Tensors& t);

// Real-ESRGAN's "dni": two networks of one shape mixed parameter by parameter,
// wa * a + (1 - wa) * b -- general-x4v3 with its weak-denoise twin gives a
// denoising strength between the two.
bool blend(const weights::Tensors& a, const weights::Tensors& b, float wa, weights::Tensors& out,
           std::string& err);

class Network {
public:
    Network() = default;
    ~Network();
    Network(const Network&)            = delete;
    Network& operator=(const Network&) = delete;

    // Compile the passes (`shaderPath`: assets/shaders/upscale.comp) and load
    // the network from its tensors. False leaves the reason in error().
    bool init(const std::string& shaderPath, const weights::Tensors& t);
    bool ready() const { return m_conv && m_weights; }
    const Info& info() const { return m_info; }
    int  scale() const { return m_info.scale; }
    // What a piece's side must be a multiple of (the unshuffle factor).
    int  granule() const { return m_info.unshuffle; }

    // The biggest square piece (its side, context included, a multiple of 16)
    // whose buffers fit into `budgetBytes` and into what one storage buffer
    // may hold on this card.
    int tileFor(std::size_t budgetBytes) const;
    // Bytes the buffers take for a piece of w x h.
    std::size_t bytesFor(int w, int h) const;

    // Start a piece: `rgb` is w x h pixels, three floats each (0..1, row 0 =
    // top), w and h multiples of granule(). Throws away a piece in progress.
    bool begin(const float* rgb, int w, int h);
    // Run as many of the network's layers as fit into about `budgetMs` of GPU
    // time (at least one); 0 = all that are left, and wait for the result.
    // True once output() holds the piece.
    bool step(double budgetMs);
    bool busy() const { return m_next >= 0; }
    void cancel();
    // The piece enlarged: (w * scale) x (h * scale) pixels, three floats each,
    // clamped to 0..1.
    const std::vector<float>& output() const { return m_output; }
    int outW() const { return m_w * m_info.scale; }
    int outH() const { return m_h * m_info.scale; }
    // Give back the buffers a piece's size needed; the network stays loaded.
    void releaseBuffers();

    // What a piece of the current size costs on the card, as measured (0 until
    // it has been), and its arithmetic.
    double pieceMs() const { return m_msPerMac * static_cast<double>(m_pieceMacs); }
    long long pieceMacs() const { return m_pieceMacs; }
    const std::string& error() const { return m_error; }

private:
    struct Slot {                  // a tensor: where it lives, how big it is
        int level = 0, quads = 0;  // level 0 = the network's input size, +1 per x2
        int buffer = -1;
    };
    struct Conv {
        std::string name;
        int  src = -1, dst = -1, res1 = -1, res2 = -1;   // slots
        int  srcQ0 = 0, srcQuads = 0, dstQ0 = 0, res1Q0 = 0, res2Q0 = 0;
        int  outQuads = 0;          // even: a workgroup writes eight channels
        int  level = 0;             // of the output
        bool up = false;
        int  act = 0;               // 0 none, 1 leaky ReLU 0.2, 2 PReLU
        float s0 = 1.0f, s1 = 1.0f;
        int  wOff = 0, bOff = 0, aOff = 0;   // vec4s
        long long macsPerPixel = 0;          // per pixel of its level
    };

    void release();
    bool build(const weights::Tensors& t);
    // The buffer each slot goes into and the buffers' sizes, for a piece of w x h.
    void plan(int w, int h, std::vector<int>& slotBuffer, std::vector<std::size_t>& bufferBytes) const;
    bool allocate(int w, int h);
    void runConv(const Conv& c);
    void runOutput();

    Info m_info;
    std::vector<Slot> m_slots;
    std::vector<Conv> m_convs;
    int  m_inSlot = -1, m_outSlot = -1;
    int  m_inQuads = 1;

    fitzel::rhi::ProgramHandle m_inputPass, m_conv, m_outputPass;
    fitzel::rhi::BufferHandle  m_weights, m_pix, m_out;
    std::vector<fitzel::rhi::BufferHandle> m_buffers;
    std::vector<std::size_t> m_bufferBytes;
    fitzel::rhi::FenceHandle m_fence;
    int  m_w = 0, m_h = 0;           // the piece
    int  m_allocW = 0, m_allocH = 0; // what the buffers are made for
    int  m_next = -1;                // the next conv; size() = the output pass; -1 = idle
    bool m_reading = false;          // the output pass is in, waiting for its fence
    std::vector<float> m_output;

    fitzel::rhi::QueryHandle m_query;
    bool      m_queryPending = false;
    long long m_queriedMacs = 0;
    double    m_msPerMac = 0.0;
    long long m_pieceMacs = 0;

    std::string m_error;
};

} // namespace upscale
