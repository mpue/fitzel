#include "Upscale.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include <glm/glm.hpp>

#include "fitzel/rhi/Device.hpp"

namespace rhi = fitzel::rhi;

namespace upscale {
namespace {

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void setUniform(rhi::ProgramHandle p, const char* n, rhi::UniformType type, const void* v) {
    rhi::Device& gpu = rhi::device();
    gpu.setUniform(p, gpu.uniformLocation(p, n), type, v);
}
void setInt(rhi::ProgramHandle p, const char* n, int v) { setUniform(p, n, rhi::UniformType::Int, &v); }
void setFloat(rhi::ProgramHandle p, const char* n, float v) { setUniform(p, n, rhi::UniformType::Float, &v); }
void setIVec2(rhi::ProgramHandle p, const char* n, glm::ivec2 v) { setUniform(p, n, rhi::UniformType::IVec2, &v); }

// A part of a tensor holds whole blocks of eight channels (a workgroup writes
// eight), so each part starts on its own plane boundary: this many quads.
int segQuads(int channels) { return (channels + 7) / 8 * 2; }

const weights::Tensor* get(const weights::Tensors& t, const std::string& k) {
    auto it = t.find(k);
    return it == t.end() ? nullptr : &it->second;
}
bool isConv(const weights::Tensor* w, int oc = -1, int ic = -1) {
    return w && w->dims.size() == 4 && w->dims[2] == 3 && w->dims[3] == 3 && (oc < 0 || w->dims[0] == oc) &&
           (ic < 0 || w->dims[1] == ic);
}
bool isVec(const weights::Tensor* b, int n) { return b && b->dims.size() == 1 && b->dims[0] == n; }

// The names of an ESRGAN's parts in its file.
std::string rdbName(const Info& in, int block, int r, int k) {
    const std::string b = std::to_string(block), rs = std::to_string(r), ks = std::to_string(k);
    return in.oldNames ? in.prefix + "model.1.sub." + b + ".RDB" + rs + ".conv" + ks + ".0"
                       : in.prefix + "body." + b + ".rdb" + rs + ".conv" + ks;
}
std::string firstName(const Info& in) { return in.prefix + (in.oldNames ? "model.0" : "conv_first"); }
std::string bodyName(const Info& in) {
    return in.prefix + (in.oldNames ? "model.1.sub." + std::to_string(in.blocks) : "conv_body");
}
// The x2 steps, then the high-resolution convolution, then the last: in the
// original naming they are model.N in order, past model.1.
std::vector<std::string> tailNames(const weights::Tensors& t, const Info& in) {
    std::vector<std::string> out;
    if (in.oldNames) {
        std::vector<int> idx;
        const std::string p = in.prefix + "model.";
        for (const auto& [k, v] : t) {
            if (k.rfind(p, 0) != 0 || v.dims.size() != 4) continue;
            const std::string rest = k.substr(p.size());
            const std::size_t dot = rest.find('.');
            if (dot == std::string::npos || rest.substr(dot) != ".weight") continue;
            const int n = std::atoi(rest.substr(0, dot).c_str());
            if (n >= 2 && rest.substr(0, dot) == std::to_string(n)) idx.push_back(n);
        }
        std::sort(idx.begin(), idx.end());
        for (int n : idx) out.push_back(p + std::to_string(n));
    } else {
        for (int u = 1; get(t, in.prefix + "conv_up" + std::to_string(u) + ".weight"); ++u)
            out.push_back(in.prefix + "conv_up" + std::to_string(u));
        out.push_back(in.prefix + "conv_hr");
        out.push_back(in.prefix + "conv_last");
    }
    return out;
}

bool convPair(const weights::Tensors& t, const std::string& name, int oc, int ic) {
    return isConv(get(t, name + ".weight"), oc, ic) && isVec(get(t, name + ".bias"), oc);
}

// ESRGAN under `in.prefix` / `in.oldNames`: everything there and the right shape?
bool esrgan(const weights::Tensors& t, Info& in) {
    const weights::Tensor* first = get(t, firstName(in) + ".weight");
    if (!isConv(first)) return false;
    in.arch = Arch::Esrgan;
    in.feat = first->dims[0];
    const int inCh = first->dims[1];
    in.unshuffle = inCh == 3 ? 1 : inCh == 12 && !in.oldNames ? 2 : inCh == 48 && !in.oldNames ? 4 : 0;
    if (!in.unshuffle) { in.what = "an ESRGAN for " + std::to_string(inCh) + " input channels (only colour pictures run here)"; return true; }
    const weights::Tensor* g = get(t, rdbName(in, 0, 1, 1) + ".weight");
    if (!isConv(g, -1, in.feat)) return false;
    in.grow = g->dims[0];
    in.blocks = 0;
    while (get(t, rdbName(in, in.blocks, 1, 1) + ".weight")) ++in.blocks;
    for (int b = 0; b < in.blocks; ++b)
        for (int r = 1; r <= 3; ++r)
            for (int k = 1; k <= 5; ++k)
                if (!convPair(t, rdbName(in, b, r, k), k < 5 ? in.grow : in.feat, in.feat + in.grow * (k - 1))) {
                    in.what = "an ESRGAN whose block " + std::to_string(b) + " is not the usual shape";
                    return true;
                }
    if (!convPair(t, bodyName(in), in.feat, in.feat)) { in.what = "an ESRGAN without its trunk convolution"; return true; }
    const std::vector<std::string> tail = tailNames(t, in);
    if (tail.size() < 3) { in.what = "an ESRGAN without its upsampling"; return true; }
    in.ups = static_cast<int>(tail.size()) - 2;
    for (std::size_t i = 0; i + 1 < tail.size(); ++i)
        if (!convPair(t, tail[i], in.feat, in.feat)) { in.what = "an ESRGAN whose " + tail[i] + " is not the usual shape"; return true; }
    if (!convPair(t, tail.back(), 3, in.feat)) { in.what = "an ESRGAN that does not end in three colours"; return true; }
    if (((1 << in.ups) % in.unshuffle) != 0 || in.ups > 4) { in.what = "an ESRGAN of an odd scale"; return true; }
    in.scale = (1 << in.ups) / in.unshuffle;

    // Multiply-adds per input pixel: per pixel of the network's own grid, over u^2.
    long long m = 2LL * inCh * in.feat * 9;                     // conv_first, run twice (Network::build)
    long long rdb = 0;
    for (int k = 1; k <= 4; ++k) rdb += 9LL * (in.feat + in.grow * (k - 1)) * in.grow;
    rdb += 9LL * (in.feat + 4 * in.grow) * in.feat;
    m += 3LL * in.blocks * rdb + 9LL * in.feat * in.feat;
    for (int u = 1; u <= in.ups; ++u) m += 9LL * in.feat * in.feat << (2 * u);
    m += (9LL * in.feat * in.feat + 9LL * in.feat * 3) << (2 * in.ups);
    in.macs = m / (in.unshuffle * in.unshuffle);
    in.what = "ESRGAN, " + std::to_string(in.blocks) + (in.blocks == 1 ? " block" : " blocks") + ", x" +
              std::to_string(in.scale);
    in.ok = true;
    return true;
}

bool compact(const weights::Tensors& t, Info& in) {
    const weights::Tensor* c0 = get(t, in.prefix + "body.0.weight");
    const weights::Tensor* a0 = get(t, in.prefix + "body.1.weight");
    if (!isConv(c0) || !a0 || a0->dims.size() != 1) return false;
    in.arch = Arch::Compact;
    in.feat = c0->dims[0];
    if (c0->dims[1] != 3) { in.what = "a Compact network for " + std::to_string(c0->dims[1]) + " input channels"; return true; }
    int convs = 0, i = 0;
    int lastOut = 0;
    for (;; i += 2) {
        const std::string n = in.prefix + "body." + std::to_string(i);
        const weights::Tensor* w = get(t, n + ".weight");
        if (!w) break;
        if (!isConv(w, -1, i == 0 ? 3 : in.feat) || !isVec(get(t, n + ".bias"), w->dims[0])) {
            in.what = "a Compact network whose layer " + std::to_string(i) + " is not the usual shape";
            return true;
        }
        ++convs;
        lastOut = w->dims[0];
        const weights::Tensor* a = get(t, in.prefix + "body." + std::to_string(i + 1) + ".weight");
        if (!a) break;
        if (!isVec(a, in.feat) || w->dims[0] != in.feat) {
            in.what = "a Compact network with an activation this does not know";
            return true;
        }
    }
    const int s = static_cast<int>(std::lround(std::sqrt(lastOut / 3.0)));
    if (convs < 2 || s < 1 || 3 * s * s != lastOut) { in.what = "a Compact network that does not end in pixels"; return true; }
    in.convs = convs - 2;
    in.scale = s;
    in.macs = 9LL * (3 * in.feat + static_cast<long long>(in.convs) * in.feat * in.feat + in.feat * lastOut);
    in.what = "Compact, " + std::to_string(in.convs) + " convolutions, x" + std::to_string(s);
    in.ok = true;
    return true;
}

} // namespace

Info inspect(const weights::Tensors& t) {
    // Real-ESRGAN's files hold {"params_ema": {...}} or {"params": {...}}
    // (EMA first: that is what it ships for inference); others a bare state
    // dict, or one a DataParallel prefixed with "module.".
    static const char* kPrefixes[] = {"params_ema.", "params.", "state_dict.", "model_state_dict.", "net_g.", ""};
    for (const char* p0 : kPrefixes)
        for (const std::string& p : {std::string(p0), std::string(p0) + "module."}) {
            Info in;
            in.prefix = p;
            if (esrgan(t, in)) return in;
            in = Info{};
            in.prefix = p;
            in.oldNames = true;
            if (esrgan(t, in)) return in;
            in = Info{};
            in.prefix = p;
            if (compact(t, in)) return in;
        }
    Info in;
    bool attn = false;
    for (const auto& [k, v] : t)
        if (k.find(".attn.") != std::string::npos || k.find("before_RG") != std::string::npos ||
            k.find("residual_group") != std::string::npos)
            attn = true;
    in.what = attn ? "a transformer (DAT, SwinIR, HAT ...) -- the editor runs ESRGAN and Compact networks itself; "
                     "this one only through ComfyUI"
                   : "not an ESRGAN or Compact network";
    return in;
}

bool blend(const weights::Tensors& a, const weights::Tensors& b, float wa, weights::Tensors& out, std::string& err) {
    out.clear();
    for (const auto& [k, ta] : a) {
        auto it = b.find(k);
        if (it == b.end() || it->second.dims != ta.dims || it->second.data.size() != ta.data.size()) {
            err = "the two networks differ at " + k;
            out.clear();
            return false;
        }
        weights::Tensor m;
        m.dims = ta.dims;
        m.data.resize(ta.data.size());
        for (std::size_t i = 0; i < m.data.size(); ++i)
            m.data[i] = wa * ta.data[i] + (1.0f - wa) * it->second.data[i];
        out[k] = std::move(m);
    }
    return true;
}

Network::~Network() { release(); }

void Network::releaseBuffers() {
    rhi::Device& gpu = rhi::device();
    for (rhi::BufferHandle& b : m_buffers) if (b) gpu.destroy(b);
    m_buffers.clear();
    m_bufferBytes.clear();
    if (m_pix) { gpu.destroy(m_pix); m_pix = {}; }
    if (m_out) { gpu.destroy(m_out); m_out = {}; }
    if (m_fence) { gpu.destroy(m_fence); m_fence = {}; }
    m_allocW = m_allocH = 0;
    m_next = -1;
    m_reading = false;
}

void Network::release() {
    releaseBuffers();
    rhi::Device& gpu = rhi::device();
    for (rhi::ProgramHandle* p : {&m_inputPass, &m_conv, &m_outputPass})
        if (*p) { gpu.destroy(*p); *p = {}; }
    if (m_weights) { gpu.destroy(m_weights); m_weights = {}; }
    if (m_query) { gpu.destroy(m_query); m_query = {}; m_queryPending = false; }
    m_slots.clear();
    m_convs.clear();
    m_info = Info{};
}

void Network::cancel() {
    m_next = -1;
    m_reading = false;
    if (m_fence) { rhi::device().destroy(m_fence); m_fence = {}; }
}

bool Network::init(const std::string& shaderPath, const weights::Tensors& t) {
    release();
    rhi::Device& gpu = rhi::device();
    if (!gpu.caps().compute) { m_error = "this context has no compute shaders"; return false; }
    m_info = inspect(t);
    if (!m_info.ok) { m_error = "the file is " + m_info.what; return false; }
    const std::string src = readFile(shaderPath);
    if (src.empty()) { m_error = "could not read " + shaderPath; return false; }
    auto make = [&](const char* define, rhi::ProgramHandle& out) {
        std::string s = src;
        const std::size_t nl = s.find('\n');
        s.insert(nl == std::string::npos ? 0 : nl + 1, std::string("#define ") + define + "\n");
        rhi::ProgramSource ps;
        ps.compute = s.c_str();
        std::string log;
        out = gpu.createProgram(ps, &log);
        if (!out) m_error = std::string("upscale.comp (") + define + ") did not build:\n" + log;
        return static_cast<bool>(out);
    };
    if (!make("UP_INPUT", m_inputPass) || !make("UP_CONV", m_conv) || !make("UP_OUTPUT", m_outputPass) || !build(t)) {
        const std::string e = m_error;
        release();
        m_error = e;
        return false;
    }
    return true;
}

// The program: the tensors (slots), the convolutions in order, and the weights
// laid out the way the shader reads them.
bool Network::build(const weights::Tensors& t) {
    m_slots.clear();
    m_convs.clear();
    std::vector<float> blob;
    const Info& in = m_info;
    auto slot = [&](int level, int quads) {
        m_slots.push_back({level, quads, -1});
        return static_cast<int>(m_slots.size()) - 1;
    };
    // One convolution: its weights packed for an input whose padded channel i
    // is the tensor's real channel realOf[i] (-1: padding, weight 0).
    auto conv = [&](const std::string& name, const std::vector<int>& realOf, const std::string& slope, Conv c) {
        const weights::Tensor* w = get(t, name + ".weight");
        const weights::Tensor* b = get(t, name + ".bias");
        const weights::Tensor* a = slope.empty() ? nullptr : get(t, slope);
        if (!w || !b || w->data.empty() || b->data.empty() || (!slope.empty() && (!a || a->data.empty()))) {
            m_error = "the weights of " + name + " are missing";
            return false;
        }
        const int oc = w->dims[0], ic = w->dims[1];
        int real = 0;
        for (int r : realOf) real += r >= 0;
        if (real != ic) { m_error = name + " does not take the channels it is given"; return false; }
        const int ocP = (oc + 7) / 8 * 8, quads = static_cast<int>(realOf.size()) / 4;
        c.name = name;
        c.srcQuads = quads;
        c.outQuads = ocP / 4;
        c.macsPerPixel = static_cast<long long>(ocP) * quads * 4 * 9;
        c.wOff = static_cast<int>(blob.size() / 4);
        for (int blk = 0; blk < ocP / 8; ++blk)
            for (int q = 0; q < quads; ++q)
                for (int o = 0; o < 8; ++o)
                    for (int tap = 0; tap < 9; ++tap)
                        for (int ch = 0; ch < 4; ++ch) {
                            const int oo = blk * 8 + o, ri = realOf[static_cast<std::size_t>(q * 4 + ch)];
                            blob.push_back(oo < oc && ri >= 0
                                               ? w->data[(static_cast<std::size_t>(oo) * ic + ri) * 9 + tap] : 0.0f);
                        }
        c.bOff = static_cast<int>(blob.size() / 4);
        for (int o = 0; o < ocP; ++o) blob.push_back(o < oc ? b->data[static_cast<std::size_t>(o)] : 0.0f);
        if (a) {
            c.aOff = static_cast<int>(blob.size() / 4);
            for (int o = 0; o < ocP; ++o) blob.push_back(o < oc ? a->data[static_cast<std::size_t>(o)] : 0.0f);
        }
        m_convs.push_back(c);
        return true;
    };
    // A tensor of `channels` real channels in segQuads(channels) planes.
    auto plain = [](int channels) {
        std::vector<int> r(static_cast<std::size_t>(segQuads(channels)) * 4, -1);
        for (int i = 0; i < channels; ++i) r[static_cast<std::size_t>(i)] = i;
        return r;
    };

    if (in.arch == Arch::Esrgan) {
        const int u = in.unshuffle, inCh = 3 * u * u;
        const int segF = segQuads(in.feat), segG = segQuads(in.grow);
        m_inQuads = (inCh + 3) / 4;
        m_inSlot = slot(0, m_inQuads);
        const int F = slot(0, segF);
        const int D[3] = {slot(0, segF + 4 * segG), slot(0, segF + 4 * segG), slot(0, segF + 4 * segG)};
        std::vector<int> inMap(static_cast<std::size_t>(m_inQuads) * 4, -1);
        for (int i = 0; i < inCh; ++i) inMap[static_cast<std::size_t>(i)] = i;

        // The first convolution twice: once into the trunk (kept for the
        // shortcut around the body), once into the first block's input.
        Conv c;
        c.src = m_inSlot;
        c.dst = F;
        if (!conv(firstName(in), inMap, "", c)) return false;
        c.dst = D[0];
        if (!conv(firstName(in), inMap, "", c)) return false;

        // Blocks: each of three dense blocks reads its input and its growing
        // parts from one buffer and writes its output into the next one's;
        // the third writes over the block's own input (D[0]), scaled, with it.
        for (int b = 0; b < in.blocks; ++b)
            for (int r = 1; r <= 3; ++r) {
                const int S = D[r - 1];
                std::vector<int> map = plain(in.feat);
                for (int k = 1; k <= 5; ++k) {
                    Conv d;
                    d.src = S;
                    if (k < 5) {
                        d.dst = S;
                        d.dstQ0 = segF + (k - 1) * segG;
                        d.act = 1;
                    } else {
                        d.dst = D[r % 3];
                        d.s0 = 0.2f;
                        d.res1 = S;
                        if (r == 3) { d.s1 = 0.2f; d.res2 = D[0]; }
                    }
                    if (!conv(rdbName(in, b, r, k), map, "", d)) return false;
                    if (k < 5) {   // the part just written joins the input of the next
                        std::vector<int> part(static_cast<std::size_t>(segG) * 4, -1);
                        for (int i = 0; i < in.grow; ++i) part[static_cast<std::size_t>(i)] = in.feat + in.grow * (k - 1) + i;
                        map.insert(map.end(), part.begin(), part.end());
                    }
                }
            }
        // The trunk: its convolution added to what went in.
        Conv body;
        body.src = D[0];
        body.dst = F;
        body.res1 = F;
        if (!conv(bodyName(in), plain(in.feat), "", body)) return false;
        // x2 steps, then the high-resolution convolution and the last.
        const std::vector<std::string> tail = tailNames(t, in);
        int prev = F;
        for (int s = 1; s <= in.ups; ++s) {
            Conv up;
            up.src = prev;
            up.dst = slot(s, segF);
            up.level = s;
            up.up = true;
            up.act = 1;
            if (!conv(tail[static_cast<std::size_t>(s - 1)], plain(in.feat), "", up)) return false;
            prev = up.dst;
        }
        Conv hr;
        hr.src = prev;
        hr.dst = slot(in.ups, segF);
        hr.level = in.ups;
        hr.act = 1;
        if (!conv(tail[tail.size() - 2], plain(in.feat), "", hr)) return false;
        Conv last;
        last.src = hr.dst;
        last.dst = m_outSlot = slot(in.ups, segQuads(3));
        last.level = in.ups;
        if (!conv(tail.back(), plain(in.feat), "", last)) return false;
    } else {
        const int s = in.scale, segF = segQuads(in.feat);
        m_inQuads = 1;
        m_inSlot = slot(0, 1);
        const int P[2] = {slot(0, segF), slot(0, segF)};
        m_outSlot = slot(0, segQuads(3 * s * s));
        std::vector<int> inMap = {0, 1, 2, -1};
        const int n = in.convs + 2;
        for (int i = 0; i < n; ++i) {
            Conv c;
            c.src = i == 0 ? m_inSlot : P[(i - 1) % 2];
            c.dst = i == n - 1 ? m_outSlot : P[i % 2];
            const bool lastOne = i == n - 1;
            c.act = lastOne ? 0 : 2;
            const std::string name = in.prefix + "body." + std::to_string(2 * i);
            if (!conv(name, i == 0 ? inMap : plain(in.feat),
                      lastOne ? "" : in.prefix + "body." + std::to_string(2 * i + 1) + ".weight", c))
                return false;
        }
    }

    // Each part's quads, now that the convolutions know them.
    rhi::Device& gpu = rhi::device();
    gpu.drainErrors();
    m_weights = gpu.createBuffer(rhi::BufferKind::Storage, rhi::BufferUsage::Static, blob.size() * sizeof(float),
                                 blob.data());
    if (gpu.drainErrors() || !m_weights) { m_error = "could not upload the weights"; return false; }
    return true;
}

// Which buffer each slot lives in: a slot nothing reads any more hands its
// buffer to the next one made (the denoiser's scheme). The mapping is the same
// for every piece size -- every slot's size scales with the piece -- so a
// smaller piece fits the buffers a bigger one made.
void Network::plan(int w, int h, std::vector<int>& slotBuffer, std::vector<std::size_t>& bufferBytes) const {
    const int u = m_info.unshuffle;
    const std::size_t w0 = static_cast<std::size_t>(w / u), h0 = static_cast<std::size_t>(h / u);
    const int n = static_cast<int>(m_convs.size());
    std::vector<int> lastUse(m_slots.size(), -2);
    for (int i = 0; i < n; ++i)
        for (int s : {m_convs[i].src, m_convs[i].res1, m_convs[i].res2})
            if (s >= 0) lastUse[static_cast<std::size_t>(s)] = i;
    lastUse[static_cast<std::size_t>(m_outSlot)] = n;   // the output pass reads it
    auto bytesOf = [&](int s) {
        const Slot& sl = m_slots[static_cast<std::size_t>(s)];
        return static_cast<std::size_t>(sl.quads) * (w0 << sl.level) * (h0 << sl.level) * 8u;
    };
    slotBuffer.assign(m_slots.size(), -1);
    bufferBytes.clear();
    std::vector<int> holder;   // the slot a buffer holds now, -1 free
    auto place = [&](int s) {
        const std::size_t need = bytesOf(s);
        int pick = -1;
        for (int b = 0; b < static_cast<int>(holder.size()); ++b) {
            if (holder[static_cast<std::size_t>(b)] >= 0) continue;
            if (pick < 0) { pick = b; continue; }
            const bool fits = bufferBytes[static_cast<std::size_t>(b)] >= need;
            const bool pickFits = bufferBytes[static_cast<std::size_t>(pick)] >= need;
            if (fits != pickFits ? fits
                                 : (fits ? bufferBytes[static_cast<std::size_t>(b)] < bufferBytes[static_cast<std::size_t>(pick)]
                                         : bufferBytes[static_cast<std::size_t>(b)] > bufferBytes[static_cast<std::size_t>(pick)]))
                pick = b;
        }
        if (pick < 0) {
            pick = static_cast<int>(holder.size());
            holder.push_back(-1);
            bufferBytes.push_back(0);
        }
        holder[static_cast<std::size_t>(pick)] = s;
        bufferBytes[static_cast<std::size_t>(pick)] = std::max(bufferBytes[static_cast<std::size_t>(pick)], need);
        slotBuffer[static_cast<std::size_t>(s)] = pick;
    };
    place(m_inSlot);
    for (int i = 0; i < n; ++i) {
        for (std::size_t b = 0; b < holder.size(); ++b)
            if (holder[b] >= 0 && lastUse[static_cast<std::size_t>(holder[b])] < i) holder[b] = -1;
        if (slotBuffer[static_cast<std::size_t>(m_convs[i].dst)] < 0) place(m_convs[i].dst);
    }
}

std::size_t Network::bytesFor(int w, int h) const {
    std::vector<int> sb;
    std::vector<std::size_t> bb;
    plan(w, h, sb, bb);
    std::size_t total = static_cast<std::size_t>(w) * h * 12u * (1u + static_cast<std::size_t>(m_info.scale * m_info.scale));
    for (std::size_t b : bb) total += b;
    return total;
}

int Network::tileFor(std::size_t budgetBytes) const {
    const std::int64_t maxBlock = rhi::device().caps().maxStorageBlockSize;
    const int g = std::max(16, m_info.unshuffle * 4);
    for (int s = 2048; s > g; s -= g) {
        if (bytesFor(s, s) > budgetBytes) continue;
        std::vector<int> sb;
        std::vector<std::size_t> bb;
        plan(s, s, sb, bb);
        bool ok = maxBlock <= 0 || static_cast<std::size_t>(s) * s * 12u * m_info.scale * m_info.scale <=
                                       static_cast<std::size_t>(maxBlock);
        for (std::size_t b : bb) ok = ok && (maxBlock <= 0 || b <= static_cast<std::size_t>(maxBlock));
        if (ok) return s;
    }
    return g;
}

bool Network::allocate(int w, int h) {
    std::vector<int> sb;
    std::vector<std::size_t> bb;
    plan(w, h, sb, bb);
    const std::size_t pixBytes = static_cast<std::size_t>(w) * h * 12u;
    const std::size_t outBytes = pixBytes * static_cast<std::size_t>(m_info.scale * m_info.scale);
    bool fits = m_buffers.size() == bb.size() && m_pix && m_out &&
                rhi::device().bufferSize(m_pix) >= pixBytes && rhi::device().bufferSize(m_out) >= outBytes;
    for (std::size_t b = 0; fits && b < bb.size(); ++b) fits = m_bufferBytes[b] >= bb[b];
    for (std::size_t s = 0; s < m_slots.size(); ++s) m_slots[s].buffer = sb[s];
    if (fits) return true;

    // Bigger than before: everything anew, as big as the bigger of the two.
    std::vector<std::size_t> keep = m_bufferBytes;
    const std::size_t keepPix = m_pix ? rhi::device().bufferSize(m_pix) : 0;
    const std::size_t keepOut = m_out ? rhi::device().bufferSize(m_out) : 0;
    releaseBuffers();
    rhi::Device& gpu = rhi::device();
    gpu.drainErrors();
    for (std::size_t b = 0; b < bb.size(); ++b) {
        const std::size_t bytes = std::max(bb[b], b < keep.size() ? keep[b] : 0);
        m_bufferBytes.push_back(bytes);
        m_buffers.push_back(gpu.createBuffer(rhi::BufferKind::Storage, rhi::BufferUsage::Dynamic, bytes, nullptr));
    }
    m_pix = gpu.createBuffer(rhi::BufferKind::Storage, rhi::BufferUsage::Dynamic, std::max(pixBytes, keepPix), nullptr);
    m_out = gpu.createBuffer(rhi::BufferKind::Storage, rhi::BufferUsage::Dynamic, std::max(outBytes, keepOut), nullptr);
    bool ok = !gpu.drainErrors() && m_pix && m_out;
    for (rhi::BufferHandle b : m_buffers) ok = ok && static_cast<bool>(b);
    if (!ok) {
        m_error = "the card has no room for a " + std::to_string(w) + "x" + std::to_string(h) + " piece (" +
                  std::to_string(bytesFor(w, h) >> 20) + " MB)";
        releaseBuffers();
        return false;
    }
    m_allocW = w;
    m_allocH = h;
    return true;
}

bool Network::begin(const float* rgb, int w, int h) {
    if (!ready()) { m_error = "begin() before init()"; return false; }
    const int u = m_info.unshuffle;
    if (!rgb || w <= 0 || h <= 0 || w % u || h % u) {
        m_error = "a piece of " + std::to_string(w) + "x" + std::to_string(h) + " (its sides must be multiples of " +
                  std::to_string(u) + ")";
        return false;
    }
    cancel();
    if (!allocate(w, h)) return false;
    m_w = w;
    m_h = h;
    m_pieceMacs = 0;
    for (const Conv& c : m_convs)
        m_pieceMacs += c.macsPerPixel * (static_cast<long long>(w / u) << c.level) * (static_cast<long long>(h / u) << c.level);

    rhi::Device& gpu = rhi::device();
    gpu.drainErrors();
    gpu.bufferSubData(m_pix, 0, static_cast<std::size_t>(w) * h * 12u, rgb);
    gpu.bindProgram(m_inputPass);
    gpu.bindBufferBase(rhi::BufferKind::Storage, 0, m_pix);
    gpu.bindBufferBase(rhi::BufferKind::Storage, 4, m_buffers[static_cast<std::size_t>(m_slots[static_cast<std::size_t>(m_inSlot)].buffer)]);
    setIVec2(m_inputPass, "uInSize", glm::ivec2(w, h));
    setIVec2(m_inputPass, "uSize", glm::ivec2(w / u, h / u));
    setInt(m_inputPass, "uUnshuffle", u);
    setInt(m_inputPass, "uQuads", m_inQuads);
    gpu.dispatch((w / u + 15) / 16, (h / u + 15) / 16, 1);
    gpu.memoryBarrier(rhi::BarrierStorage);
    gpu.bindProgram({});
    if (gpu.drainErrors()) { m_error = "the upscaler's input pass reported an error"; return false; }
    m_next = 0;
    m_reading = false;
    return true;
}

void Network::runConv(const Conv& c) {
    rhi::Device& gpu = rhi::device();
    const int u = m_info.unshuffle;
    const glm::ivec2 base(m_w / u, m_h / u);
    const glm::ivec2 out(base.x << c.level, base.y << c.level);
    auto buf = [&](int slot) { return m_buffers[static_cast<std::size_t>(m_slots[static_cast<std::size_t>(slot)].buffer)]; };
    const rhi::BufferHandle src = buf(c.src);
    gpu.bindBufferBase(rhi::BufferKind::Storage, 2, src);
    gpu.bindBufferBase(rhi::BufferKind::Storage, 3, c.res1 >= 0 ? buf(c.res1) : src);
    gpu.bindBufferBase(rhi::BufferKind::Storage, 6, c.res2 >= 0 ? buf(c.res2) : src);
    gpu.bindBufferBase(rhi::BufferKind::Storage, 4, buf(c.dst));
    const int srcLevel = m_slots[static_cast<std::size_t>(c.src)].level;
    setIVec2(m_conv, "uOutSize", out);
    setIVec2(m_conv, "uSrcSize", glm::ivec2(base.x << srcLevel, base.y << srcLevel));
    setInt(m_conv, "uSrcQ0", c.srcQ0);
    setInt(m_conv, "uSrcQuads", c.srcQuads);
    setInt(m_conv, "uDstQ0", c.dstQ0);
    setInt(m_conv, "uRes1Q0", c.res1 >= 0 ? c.res1Q0 : -1);
    setInt(m_conv, "uRes2Q0", c.res2 >= 0 ? c.res2Q0 : -1);
    setInt(m_conv, "uUp", c.up ? 1 : 0);
    setInt(m_conv, "uAct", c.act);
    setFloat(m_conv, "uScale0", c.s0);
    setFloat(m_conv, "uScale1", c.s1);
    setInt(m_conv, "uWOff", c.wOff);
    setInt(m_conv, "uBOff", c.bOff);
    setInt(m_conv, "uAOff", c.aOff);
    gpu.dispatch((out.x + 15) / 16, (out.y + 15) / 16, c.outQuads / 2);
    gpu.memoryBarrier(rhi::BarrierStorage);
}

void Network::runOutput() {
    rhi::Device& gpu = rhi::device();
    const int u = m_info.unshuffle, s = m_info.scale;
    const Slot& last = m_slots[static_cast<std::size_t>(m_outSlot)];
    gpu.bindProgram(m_outputPass);
    gpu.bindBufferBase(rhi::BufferKind::Storage, 0, m_pix);
    gpu.bindBufferBase(rhi::BufferKind::Storage, 1, m_out);
    gpu.bindBufferBase(rhi::BufferKind::Storage, 2, m_buffers[static_cast<std::size_t>(last.buffer)]);
    setIVec2(m_outputPass, "uOutSize", glm::ivec2(m_w * s, m_h * s));
    setIVec2(m_outputPass, "uSrcSize", glm::ivec2((m_w / u) << last.level, (m_h / u) << last.level));
    setIVec2(m_outputPass, "uInSize", glm::ivec2(m_w, m_h));
    setInt(m_outputPass, "uShuffle", m_info.arch == Arch::Compact ? s : 0);
    gpu.dispatch((m_w * s + 15) / 16, (m_h * s + 15) / 16, 1);
    gpu.memoryBarrier(rhi::BarrierStorage | rhi::BarrierBufferUpdate);
    gpu.bindProgram({});
}

bool Network::step(double budgetMs) {
    if (m_next < 0) return false;
    rhi::Device& gpu = rhi::device();
    const int n = static_cast<int>(m_convs.size());
    if (!m_reading) {
        gpu.drainErrors();
        // What the last timed step cost, per multiply-add, once the card has said.
        if (!m_query) m_query = gpu.createQuery(rhi::QueryType::TimeElapsed);
        if (m_queryPending && gpu.queryReady(m_query)) {
            const double ms = static_cast<double>(gpu.queryResult(m_query)) / 1.0e6;
            if (m_queriedMacs > 0) m_msPerMac = ms / static_cast<double>(m_queriedMacs);
            m_queryPending = false;
        }
        const bool timing = !m_queryPending;
        if (timing) gpu.beginQuery(m_query);
        gpu.bindProgram(m_conv);
        gpu.bindBufferBase(rhi::BufferKind::Storage, 5, m_weights);
        const int u = m_info.unshuffle;
        // Until the card has been timed, a guess on the slow side (5 T
        // multiply-adds a second): the first piece of a job is cut into frames
        // too, rather than costing one frame its whole length.
        const double msPerMac = m_msPerMac > 0.0 ? m_msPerMac : 2.0e-10 * 1000.0;
        double spent = 0.0;
        long long macs = 0;
        while (m_next < n) {
            const Conv& c = m_convs[static_cast<std::size_t>(m_next)];
            const long long lm = c.macsPerPixel * (static_cast<long long>(m_w / u) << c.level) *
                                 (static_cast<long long>(m_h / u) << c.level);
            const double est = msPerMac * static_cast<double>(lm);
            if (budgetMs > 0.0 && macs > 0 && spent + est > budgetMs) break;
            runConv(c);
            spent += est;
            macs += lm;
            ++m_next;
        }
        gpu.bindProgram({});
        if (timing) { gpu.endQuery(m_query); m_queryPending = true; m_queriedMacs = macs; }
        if (m_next == n) {
            runOutput();
            if (m_fence) gpu.destroy(m_fence);
            m_fence = gpu.createFence();
            // On its way now, not at the end of the frame: a Vulkan fence only
            // passes once its work has been handed over (and a check harness
            // has no frames).
            gpu.flush();
            m_reading = true;
        }
        if (gpu.drainErrors()) {
            m_error = "an upscaler pass reported an error";
            cancel();
            return false;
        }
        if (!m_reading) return false;
    }
    // The piece is done when the card says so; with no budget, wait for it.
    if (!gpu.fenceSignaled(m_fence, budgetMs > 0.0 ? 0 : 60'000'000'000ULL)) return false;
    m_output.resize(static_cast<std::size_t>(outW()) * outH() * 3);
    gpu.readBuffer(m_out, 0, m_output.size() * sizeof(float), m_output.data());
    gpu.destroy(m_fence);
    m_fence = {};
    m_reading = false;
    m_next = -1;
    return true;
}

} // namespace upscale
