#include "UpscaleJob.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

#include "ComfyUi.hpp"
#include "fitzel/rhi/Device.hpp"

namespace rhi = fitzel::rhi;

namespace upscale {
namespace {

double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// --- Resampling ---------------------------------------------------------------------------
float lanczos3(float x) {
    x = std::fabs(x);
    if (x < 1e-6f) return 1.0f;
    // Exactly nothing at the other whole numbers (sin(pi n) in floats is not
    // quite 0): a resample by a whole factor is then a plain copy.
    if (x >= 3.0f || std::fabs(x - std::round(x)) < 1e-5f) return 0.0f;
    const float px = 3.14159265358979f * x;
    return 3.0f * std::sin(px) * std::sin(px / 3.0f) / (px * px);
}

// The taps of a resample along one axis: output sample i reads source samples
// idx[start[i] .. start[i+1]) with weights w (summing to 1). Source sample j
// sits at coordinate j; output i at pos(i). A reduction (`scale` > 1: source
// samples per output sample) widens the kernel by that much, so nothing aliases.
struct Taps {
    std::vector<int>   start, idx;
    std::vector<float> w;
};

template <class Pos>
Taps makeTaps(int count, Pos pos, double scale, int n, bool wrap) {
    Taps t;
    t.start.reserve(static_cast<std::size_t>(count) + 1);
    const double s = std::max(1.0, scale), support = 3.0 * s;
    for (int i = 0; i < count; ++i) {
        t.start.push_back(static_cast<int>(t.idx.size()));
        const double c = pos(i);
        const int a = static_cast<int>(std::ceil(c - support)), b = static_cast<int>(std::floor(c + support));
        const std::size_t at = t.w.size();
        float sum = 0.0f;
        for (int j = a; j <= b; ++j) {
            const float wgt = lanczos3(static_cast<float>((j - c) / s));
            if (wgt == 0.0f) continue;
            t.idx.push_back(wrap ? ((j % n) + n) % n : std::clamp(j, 0, n - 1));
            t.w.push_back(wgt);
            sum += wgt;
        }
        if (t.w.size() == at || std::fabs(sum) < 1e-6f) {
            t.idx.resize(at);
            t.w.resize(at);
            t.idx.push_back(std::clamp(static_cast<int>(std::lround(c)), 0, n - 1));
            t.w.push_back(1.0f);
        } else {
            for (std::size_t k = at; k < t.w.size(); ++k) t.w[k] /= sum;
        }
    }
    t.start.push_back(static_cast<int>(t.idx.size()));
    return t;
}

// `src` (rows of `stride` pixels, C floats each) through the taps: ow x oh.
// Only the rows the vertical taps read are filtered across.
void resample(const float* src, int stride, int C, const Taps& tx, const Taps& ty, std::vector<float>& out) {
    const int ow = static_cast<int>(tx.start.size()) - 1, oh = static_cast<int>(ty.start.size()) - 1;
    int r0 = 1 << 30, r1 = -1;
    for (int j : ty.idx) { r0 = std::min(r0, j); r1 = std::max(r1, j); }
    out.assign(static_cast<std::size_t>(ow) * oh * C, 0.0f);
    if (r1 < r0) return;
    std::vector<float> tmp(static_cast<std::size_t>(r1 - r0 + 1) * ow * C, 0.0f);
    for (int y = r0; y <= r1; ++y) {
        const float* row = src + static_cast<std::size_t>(y) * stride * C;
        float* t = tmp.data() + static_cast<std::size_t>(y - r0) * ow * C;
        for (int x = 0; x < ow; ++x)
            for (int k = tx.start[x]; k < tx.start[x + 1]; ++k) {
                const float wgt = tx.w[static_cast<std::size_t>(k)];
                const float* p = row + static_cast<std::size_t>(tx.idx[static_cast<std::size_t>(k)]) * C;
                for (int c = 0; c < C; ++c) t[x * C + c] += wgt * p[c];
            }
    }
    for (int y = 0; y < oh; ++y) {
        float* o = out.data() + static_cast<std::size_t>(y) * ow * C;
        for (int k = ty.start[y]; k < ty.start[y + 1]; ++k) {
            const float wgt = ty.w[static_cast<std::size_t>(k)];
            const float* t = tmp.data() + static_cast<std::size_t>(ty.idx[static_cast<std::size_t>(k)] - r0) * ow * C;
            for (int i = 0; i < ow * C; ++i) o[i] += wgt * t[i];
        }
    }
}

// --- Blur ------------------------------------------------------------------------------------
// A Gaussian as three box blurs (Kovesi's widths): the same picture to well
// within what the grain restore needs, in time independent of sigma.
void boxWidths(float sigma, int out[3]) {
    const float ideal = std::sqrt(12.0f * sigma * sigma / 3.0f + 1.0f);
    int wl = static_cast<int>(std::floor(ideal));
    if (wl % 2 == 0) --wl;
    wl = std::max(wl, 1);
    const int wu = wl + 2;
    const float mIdeal = (12.0f * sigma * sigma - 3.0f * wl * wl - 12.0f * wl - 9.0f) / (-4.0f * wl - 4.0f);
    const int m = static_cast<int>(std::lround(mIdeal));
    for (int i = 0; i < 3; ++i) out[i] = i < m ? wl : wu;
}

// One box of radius r along a line of n values `step` apart, the ends held.
void boxLine(float* v, int n, int step, int r, std::vector<float>& line) {
    if (r <= 0 || n <= 1) return;
    line.resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) line[static_cast<std::size_t>(i)] = v[static_cast<std::size_t>(i) * step];
    auto at = [&](int i) { return line[static_cast<std::size_t>(std::clamp(i, 0, n - 1))]; };
    double s = 0.0;
    for (int j = -r; j <= r; ++j) s += at(j);
    const double inv = 1.0 / (2 * r + 1);
    for (int i = 0; i < n; ++i) {
        v[static_cast<std::size_t>(i) * step] = static_cast<float>(s * inv);
        s += at(i + r + 1) - at(i - r);
    }
}

void blurPlane(std::vector<float>& p, int w, int h, float sigma) {
    int widths[3];
    boxWidths(sigma, widths);
    std::vector<float> line;
    for (int b = 0; b < 3; ++b) {
        const int r = (widths[b] - 1) / 2;
        for (int y = 0; y < h; ++y) boxLine(p.data() + static_cast<std::size_t>(y) * w, w, 1, r, line);
        for (int x = 0; x < w; ++x) boxLine(p.data() + x, h, w, r, line);
    }
}

std::uint8_t to8(float v) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

} // namespace

// --- The pieces around the network --------------------------------------------------------------

void fillTransparent(const Pixels& rgba, int w, int h, std::vector<float>& rgb) {
    const std::size_t n = static_cast<std::size_t>(w) * h;
    rgb.resize(n * 3);
    bool anyHole = false, anyColour = false;
    for (std::size_t i = 0; i < n; ++i) {
        for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = rgba[i * 4 + c] / 255.0f;
        (rgba[i * 4 + 3] ? anyColour : anyHole) = true;
    }
    if (!anyHole || !anyColour) return;
    // Sums of colour and of "is visible" down a pyramid of 2x2 sums, then back
    // up: a level's average where it has any visible pixel, else the coarser
    // level's colour (bilinear) -- holes get the colour around them, far ones
    // the colour of their surroundings at large.
    struct Level { int w, h; std::vector<float> acc, wt; };
    std::vector<Level> lv;
    Level l0{w, h, std::vector<float>(n * 3), std::vector<float>(n)};
    for (std::size_t i = 0; i < n; ++i) {
        const float vis = rgba[i * 4 + 3] ? 1.0f : 0.0f;
        l0.wt[i] = vis;
        for (int c = 0; c < 3; ++c) l0.acc[i * 3 + c] = rgb[i * 3 + c] * vis;
    }
    lv.push_back(std::move(l0));
    while (lv.back().w > 1 || lv.back().h > 1) {
        const Level& f = lv.back();
        Level c{std::max(1, (f.w + 1) / 2), std::max(1, (f.h + 1) / 2), {}, {}};
        c.acc.assign(static_cast<std::size_t>(c.w) * c.h * 3, 0.0f);
        c.wt.assign(static_cast<std::size_t>(c.w) * c.h, 0.0f);
        for (int y = 0; y < f.h; ++y)
            for (int x = 0; x < f.w; ++x) {
                const std::size_t s = static_cast<std::size_t>(y) * f.w + x, d = static_cast<std::size_t>(y / 2) * c.w + x / 2;
                c.wt[d] += f.wt[s];
                for (int k = 0; k < 3; ++k) c.acc[d * 3 + k] += f.acc[s * 3 + k];
            }
        lv.push_back(std::move(c));
    }
    // Coarse to fine: a level's own colour where it has one, else the coarser's.
    std::vector<float> col(3, 0.0f);
    {
        const Level& top = lv.back();
        for (int k = 0; k < 3; ++k) col[static_cast<std::size_t>(k)] = top.wt[0] > 0 ? top.acc[static_cast<std::size_t>(k)] / top.wt[0] : 0.0f;
    }
    int cw = 1, ch = 1;
    for (int li = static_cast<int>(lv.size()) - 2; li >= 0; --li) {
        const Level& L = lv[static_cast<std::size_t>(li)];
        std::vector<float> next(static_cast<std::size_t>(L.w) * L.h * 3);
        for (int y = 0; y < L.h; ++y)
            for (int x = 0; x < L.w; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * L.w + x;
                if (L.wt[i] > 0.0f) {
                    for (int k = 0; k < 3; ++k) next[i * 3 + k] = L.acc[i * 3 + k] / L.wt[i];
                    continue;
                }
                // Bilinear from the coarser level's colours (pixel centres).
                const float fx = std::clamp((x + 0.5f) * cw / L.w - 0.5f, 0.0f, static_cast<float>(cw - 1));
                const float fy = std::clamp((y + 0.5f) * ch / L.h - 0.5f, 0.0f, static_cast<float>(ch - 1));
                const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy);
                const int x1 = std::min(x0 + 1, cw - 1), y1 = std::min(y0 + 1, ch - 1);
                const float ax = fx - x0, ay = fy - y0;
                for (int k = 0; k < 3; ++k) {
                    auto C = [&](int xx, int yy) { return col[(static_cast<std::size_t>(yy) * cw + xx) * 3 + k]; };
                    next[i * 3 + k] = (C(x0, y0) * (1 - ax) + C(x1, y0) * ax) * (1 - ay) + (C(x0, y1) * (1 - ax) + C(x1, y1) * ax) * ay;
                }
            }
        col.swap(next);
        cw = L.w;
        ch = L.h;
    }
    for (std::size_t i = 0; i < n; ++i)
        if (!rgba[i * 4 + 3])
            for (int k = 0; k < 3; ++k) rgb[i * 3 + k] = col[i * 3 + k];
}

bool tilesOn(const std::vector<float>& rgb, int w, int h, int axis) {
    const int n = axis == 0 ? w : h, across = axis == 0 ? h : w;
    if (n < 8 || across < 2) return false;
    auto px = [&](int i, int a, int c) {
        const int x = axis == 0 ? i : a, y = axis == 0 ? a : i;
        return rgb[(static_cast<std::size_t>(y) * w + x) * 3 + c];
    };
    // Measured on textures (the STALKER levels): tiling ones jump across the
    // wrap about as much as between neighbours (0.6 .. 1.5 times), photos and
    // renders 10 to 40 times as much.
    double inner = 0.0, edge = 0.0, along = 0.0;
    for (int a = 0; a < across; ++a)
        for (int c = 0; c < 3; ++c) {
            for (int i = 0; i + 1 < n; ++i) inner += std::fabs(px(i + 1, a, c) - px(i, a, c));
            edge += std::fabs(px(0, a, c) - px(n - 1, a, c));
            if (a + 1 < across)
                along += std::fabs(px(0, a + 1, c) - px(0, a, c)) + std::fabs(px(n - 1, a + 1, c) - px(n - 1, a, c));
        }
    inner = inner / (static_cast<double>(n - 1) * across * 3) + 1e-3;
    edge /= static_cast<double>(across) * 3;
    along /= static_cast<double>(across - 1) * 6;
    // Flat edges (a white sky, a black border) have no seam to keep, and
    // wrapping would only show each side the other's content.
    if (along < 0.002) return false;
    return edge / inner < 2.2;
}

bool oneBitAlpha(const Pixels& rgba, int w, int h) {
    std::size_t some = 0, mid = 0;
    for (std::size_t i = 0, n = static_cast<std::size_t>(w) * h; i < n; ++i) {
        const int a = rgba[i * 4 + 3];
        if (a == 0) continue;
        ++some;
        if (a > 5 && a < 250) ++mid;
    }
    return some > 0 && mid * 100 < some;
}

Info inspectFile(const std::string& path, std::string& err) {
    weights::Tensors t;
    if (!weights::readShapes(path, t, err)) {
        Info in;
        in.what = err;
        return in;
    }
    return inspect(t);
}

// --- The job ------------------------------------------------------------------------------------

// One thing that goes through the network: a layer's colour, or its alpha as grey.
struct Job::Item {
    int  layer = 0;
    bool alpha = false;
    int  rx0 = 0, ry0 = 0, rw = 0, rh = 0;   // the part of the layer
    int  px = 0, py = 0;                     // wrap padding on each side
    int  sw = 0, sh = 0;                     // the source, padding included
    std::vector<float> src;                  // sw x sh, three floats a pixel
    float grain = 0.0f;
    struct Piece {
        int ix0, iy0, ix1, iy1;              // the middle that is kept (source pixels)
        int cx0, cy0, cx1, cy1;              // with its context: what goes through
    };
    std::vector<Piece> pieces;
};

struct Job::LayerOut {
    enum Alpha { Empty, Opaque, OneBit, Model } alpha = Empty;
    int  rx0 = 0, ry0 = 0, rw = 0, rh = 0;
    bool wrapX = false, wrapY = false;
};

// Workers for the pieces' finishing and the other CPU stages.
struct Job::Pool {
    std::mutex lock;
    std::condition_variable cv, idle;
    std::deque<std::function<void()>> queue;
    std::vector<std::thread> threads;
    int busy = 0;
    bool stop = false;

    explicit Pool(int n) {
        for (int i = 0; i < n; ++i)
            threads.emplace_back([this] {
                for (;;) {
                    std::function<void()> f;
                    {
                        std::unique_lock<std::mutex> g(lock);
                        cv.wait(g, [&] { return stop || !queue.empty(); });
                        if (queue.empty()) return;
                        f = std::move(queue.front());
                        queue.pop_front();
                        ++busy;
                    }
                    f();
                    std::lock_guard<std::mutex> g(lock);
                    --busy;
                    if (queue.empty() && busy == 0) idle.notify_all();
                }
            });
    }
    ~Pool() {
        {
            std::lock_guard<std::mutex> g(lock);
            stop = true;
            queue.clear();
        }
        cv.notify_all();
        for (std::thread& t : threads) t.join();
    }
    void submit(std::function<void()> f) {
        {
            std::lock_guard<std::mutex> g(lock);
            queue.push_back(std::move(f));
        }
        cv.notify_one();
    }
    int pending() {
        std::lock_guard<std::mutex> g(lock);
        return static_cast<int>(queue.size()) + busy;
    }
    void drop() {
        std::lock_guard<std::mutex> g(lock);
        queue.clear();
    }
    void wait() {
        std::unique_lock<std::mutex> g(lock);
        idle.wait(g, [&] { return queue.empty() && busy == 0; });
    }
};

Job::Job(std::vector<std::shared_ptr<const Pixels>> layers, int w, int h, Options o)
    : m_in(std::move(layers)), m_w(w), m_h(h), m_o(std::move(o)) {
    m_start = now();
    m_tw = std::clamp(static_cast<int>(std::lround(w * static_cast<double>(m_o.scale))), 1, 16384);
    m_th = std::clamp(static_cast<int>(std::lround(h * static_cast<double>(m_o.scale))), 1, 16384);
    const int hw = static_cast<int>(std::max(2u, std::thread::hardware_concurrency()));
    m_pool = std::make_unique<Pool>(std::clamp(hw / 2, 2, 16));
    m_doing = "Reading the network";
    m_pool->submit([this] { prepare(); });
}

Job::~Job() {
    cancel();
    m_pool.reset();   // joins
}

void Job::fail(const std::string& e) {
    if (m_stage == Stage::Failed) return;
    m_error = e;
    m_stage = Stage::Failed;
    m_net.cancel();
    if (m_comfyJob) comfy::client().cancel(m_comfyJob);
    if (m_pool) m_pool->drop();
}

void Job::cancel() {
    if (!finished()) fail("cancelled");
}

// On a worker: the network's weights, and every layer made ready to go
// through it. Writes only what step() does not read until m_prepDone.
void Job::prepare() {
    struct Done {
        std::atomic<bool>& flag;
        ~Done() { flag = true; }
    } done{m_prepDone};
    std::string err, notes;
    if (m_o.source.kind == Source::File) {
        if (!weights::read(m_o.source.path, m_tensors, err)) { m_prepError = err; return; }
        if (!m_o.source.twin.empty() && m_o.source.twinWeight < 1.0f) {
            weights::Tensors twin, mixed;
            if (!weights::read(m_o.source.twin, twin, err) || !blend(m_tensors, twin, m_o.source.twinWeight, mixed, err)) {
                m_prepError = err;
                return;
            }
            m_tensors = std::move(mixed);
        }
    }
    // Context around each piece: enough that the network cannot tell where a
    // piece ends. ESRGAN's 23 blocks see far (upscalecheck measures it: 16
    // pixels leave seams of up to 76 levels, 48 of 12); Compact's plain chain
    // much less; a server tiles for itself, so there it only feeds the grain
    // restore and the resample.
    m_pad = m_o.pad > 0 ? m_o.pad
          : m_o.source.kind == Source::Comfy ? 32
          : inspect(m_tensors).arch == Arch::Compact ? 24 : 48;
    const int W = m_w, H = m_h;
    m_result.assign(m_in.size(), Pixels());
    int wrapped = 0, cutouts = 0, soft = 0;
    for (std::size_t li = 0; li < m_in.size(); ++li) {
        if (m_stage == Stage::Failed) return;
        const Pixels& px = *m_in[li];
        auto lo = std::make_unique<LayerOut>();
        m_result[li].assign(static_cast<std::size_t>(m_tw) * m_th * 4, 0);
        // What the layer has painted, and how its alpha is.
        int x0 = W, y0 = H, x1 = -1, y1 = -1;
        bool opaque = true;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const std::uint8_t a = px[(static_cast<std::size_t>(y) * W + x) * 4 + 3];
                if (a != 255) opaque = false;
                if (!a) continue;
                x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
        if (x1 < 0) { m_layers.push_back(std::move(lo)); continue; }   // nothing on it
        lo->alpha = opaque ? LayerOut::Opaque : oneBitAlpha(px, W, H) ? LayerOut::OneBit : LayerOut::Model;
        cutouts += lo->alpha == LayerOut::OneBit;
        soft += lo->alpha == LayerOut::Model;

        // A tiling texture is all there, and its sides meet.
        std::vector<float> full;
        if (m_o.wrap != Wrap::Off && (opaque || m_o.wrap == Wrap::On)) {
            fillTransparent(px, W, H, full);
            lo->wrapX = m_o.wrap == Wrap::On || tilesOn(full, W, H, 0);
            lo->wrapY = m_o.wrap == Wrap::On || tilesOn(full, W, H, 1);
        }
        wrapped += lo->wrapX || lo->wrapY;
        if (lo->wrapX || lo->wrapY) {
            lo->rx0 = 0; lo->ry0 = 0; lo->rw = W; lo->rh = H;
        } else {
            // Only what is painted, with room for context around it.
            const int m = m_pad;
            lo->rx0 = std::max(0, x0 - m);
            lo->ry0 = std::max(0, y0 - m);
            lo->rw = std::min(W, x1 + 1 + m) - lo->rx0;
            lo->rh = std::min(H, y1 + 1 + m) - lo->ry0;
        }
        Pixels crop(static_cast<std::size_t>(lo->rw) * lo->rh * 4);
        for (int y = 0; y < lo->rh; ++y)
            std::copy_n(px.begin() + ((static_cast<std::ptrdiff_t>(lo->ry0) + y) * W + lo->rx0) * 4, lo->rw * 4,
                        crop.begin() + static_cast<std::ptrdiff_t>(y) * lo->rw * 4);
        std::vector<float> rgb;
        if (!full.empty() && lo->rw == W && lo->rh == H) rgb = std::move(full);
        else fillTransparent(crop, lo->rw, lo->rh, rgb);

        // The items: the colour, and a soft alpha as grey. Padded by wrapping
        // on the axes that tile.
        auto item = [&](bool alpha) {
            auto it = std::make_unique<Item>();
            it->layer = static_cast<int>(li);
            it->alpha = alpha;
            it->rx0 = lo->rx0; it->ry0 = lo->ry0; it->rw = lo->rw; it->rh = lo->rh;
            it->px = lo->wrapX ? std::min(m_pad, lo->rw) : 0;
            it->py = lo->wrapY ? std::min(m_pad, lo->rh) : 0;
            it->sw = it->rw + 2 * it->px;
            it->sh = it->rh + 2 * it->py;
            it->grain = alpha ? 0.0f : m_o.grain;
            it->src.resize(static_cast<std::size_t>(it->sw) * it->sh * 3);
            for (int y = 0; y < it->sh; ++y) {
                const int sy = ((y - it->py) % it->rh + it->rh) % it->rh;
                for (int x = 0; x < it->sw; ++x) {
                    const int sx = ((x - it->px) % it->rw + it->rw) % it->rw;
                    const std::size_t s = static_cast<std::size_t>(sy) * it->rw + sx;
                    float* d = &it->src[(static_cast<std::size_t>(y) * it->sw + x) * 3];
                    if (alpha) d[0] = d[1] = d[2] = crop[s * 4 + 3] / 255.0f;
                    else for (int c = 0; c < 3; ++c) d[c] = rgb[s * 3 + c];
                }
            }
            m_items.push_back(std::move(it));
        };
        item(false);
        if (lo->alpha == LayerOut::Model) item(true);
        m_layers.push_back(std::move(lo));
    }
    if (wrapped) notes += std::to_string(wrapped) + (wrapped == 1 ? " layer tiles" : " layers tile") + " -- kept seamless";
    if (cutouts) notes += std::string(notes.empty() ? "" : "; ") + std::to_string(cutouts) + " cut-out alpha";
    if (soft) notes += std::string(notes.empty() ? "" : "; ") + std::to_string(soft) + " soft alpha (through the network too)";
    m_prepNotes = notes;
}

bool Job::startRun() {
    int k = 0, side = 0, granule = 1;
    const int pad = m_pad;
    if (m_o.source.kind == Source::File) {
        if (!m_net.init(m_o.shaderPath, m_tensors)) { fail(m_net.error()); return false; }
        m_tensors.clear();
        k = m_net.scale();
        granule = m_net.granule();
        std::size_t budget = m_o.budgetBytes;
        if (!budget) {
            // A quarter of what the card has free, within reason.
            std::int64_t used = 0, total = 0;
            budget = std::size_t(768) << 20;
            if (rhi::device().videoMemory(used, total) && total > used)
                budget = std::clamp<std::size_t>(static_cast<std::size_t>(total - used) * 1024 / 4,
                                                 std::size_t(256) << 20, std::size_t(3) << 30);
        }
        side = m_o.tile > 0 ? m_o.tile : m_net.tileFor(budget);
        m_notes = m_net.info().what + (m_prepNotes.empty() ? "" : "; " + m_prepNotes);
    } else {
        side = 256 + 2 * pad;   // finishing pieces only: the server tiles for itself
        m_notes = "ComfyUI: " + m_o.source.comfyModel + (m_prepNotes.empty() ? "" : "; " + m_prepNotes);
    }
    if (k && m_o.scale > static_cast<float>(k) + 1e-3f) {
        fail("this network enlarges " + std::to_string(k) + " times at most");
        return false;
    }
    m_k = k;
    // At least twice the context in the middle, or the context is most of the work.
    const int inner = std::max(std::max(granule * 4, 2 * pad), (side - 2 * pad) / granule * granule);
    m_totalArea = 0;
    for (auto& it : m_items) {
        it->pieces.clear();
        for (int y = it->py; y < it->py + it->rh; y += inner)
            for (int x = it->px; x < it->px + it->rw; x += inner) {
                Item::Piece p;
                p.ix0 = x;
                p.iy0 = y;
                p.ix1 = std::min(x + inner, it->px + it->rw);
                p.iy1 = std::min(y + inner, it->py + it->rh);
                p.cx0 = std::max(0, p.ix0 - pad);
                p.cy0 = std::max(0, p.iy0 - pad);
                p.cx1 = std::min(it->sw, p.ix1 + pad);
                p.cy1 = std::min(it->sh, p.iy1 + pad);
                // The network takes sides that are multiples of its granule.
                p.cx1 += (granule - (p.cx1 - p.cx0) % granule) % granule;
                p.cy1 += (granule - (p.cy1 - p.cy0) % granule) % granule;
                it->pieces.push_back(p);
                m_totalArea += static_cast<long long>(p.ix1 - p.ix0) * (p.iy1 - p.iy0);
            }
    }
    m_item = m_piece = 0;
    m_stage = Stage::Run;
    return true;
}

// On a worker: one piece's network output (its context, k per source pixel)
// -> grain restored -> resampled to the final size -> into the layer.
void Job::finishPiece(std::size_t itemIndex, std::size_t pieceIndex, std::shared_ptr<std::vector<float>> native,
                      int stride, int ox, int oy, int k) {
    if (m_stage == Stage::Failed) return;
    const Item& it = *m_items[itemIndex];
    const Item::Piece& p = it.pieces[pieceIndex];
    const int nw = (p.cx1 - p.cx0) * k, nh = (p.cy1 - p.cy0) * k;
    std::vector<float> nat(static_cast<std::size_t>(nw) * nh * 3);
    for (int y = 0; y < nh; ++y)
        std::copy_n(native->data() + ((static_cast<std::size_t>(oy) + y) * stride + ox) * 3, static_cast<std::size_t>(nw) * 3,
                    nat.data() + static_cast<std::size_t>(y) * nw * 3);

    if (it.grain > 0.0f) {
        // The source enlarged smoothly onto the network's grid; what the network
        // smoothed away is the difference, and the band of it the source itself
        // could hold (features of about one to three of its pixels) goes back.
        const Taps tx = makeTaps(nw, [&](int a) { return p.cx0 + (a + 0.5) / k - 0.5; }, 1.0, it.sw, false);
        const Taps ty = makeTaps(nh, [&](int b) { return p.cy0 + (b + 0.5) / k - 0.5; }, 1.0, it.sh, false);
        std::vector<float> up;
        resample(it.src.data(), it.sw, 3, tx, ty, up);
        std::vector<float> d(static_cast<std::size_t>(nw) * nh), b1, b2;
        for (int c = 0; c < 3; ++c) {
            for (std::size_t i = 0; i < d.size(); ++i) d[i] = up[i * 3 + c] - nat[i * 3 + c];
            b1 = d;
            b2 = d;
            blurPlane(b1, nw, nh, 0.35f * k);
            blurPlane(b2, nw, nh, 2.5f * k);
            for (std::size_t i = 0; i < d.size(); ++i)
                nat[i * 3 + c] = std::clamp(nat[i * 3 + c] + it.grain * (b1[i] - b2[i]), 0.0f, 1.0f);
        }
    }

    // The final pixels whose centres fall into the piece's middle.
    const double sx = static_cast<double>(m_tw) / m_w, sy = static_cast<double>(m_th) / m_h;
    const double lx0 = it.rx0 - it.px + p.ix0, lx1 = it.rx0 - it.px + p.ix1;
    const double ly0 = it.ry0 - it.py + p.iy0, ly1 = it.ry0 - it.py + p.iy1;
    const int X0 = std::max(0, static_cast<int>(std::ceil(lx0 * sx - 0.5)));
    const int X1 = std::min(m_tw, static_cast<int>(std::ceil(lx1 * sx - 0.5)));
    const int Y0 = std::max(0, static_cast<int>(std::ceil(ly0 * sy - 0.5)));
    const int Y1 = std::min(m_th, static_cast<int>(std::ceil(ly1 * sy - 0.5)));
    if (X1 > X0 && Y1 > Y0) {
        const double ax = it.rx0 - it.px + p.cx0, ay = it.ry0 - it.py + p.cy0;   // the context's corner, layer pixels
        const Taps tx = makeTaps(X1 - X0, [&](int i) { return ((X0 + i + 0.5) / sx - ax) * k - 0.5; }, k / sx, nw, false);
        const Taps ty = makeTaps(Y1 - Y0, [&](int i) { return ((Y0 + i + 0.5) / sy - ay) * k - 0.5; }, k / sy, nh, false);
        std::vector<float> out;
        resample(nat.data(), nw, 3, tx, ty, out);
        Pixels& dst = m_result[static_cast<std::size_t>(it.layer)];
        const int ow = X1 - X0;
        for (int y = Y0; y < Y1; ++y)
            for (int x = X0; x < X1; ++x) {
                const float* v = &out[(static_cast<std::size_t>(y - Y0) * ow + (x - X0)) * 3];
                std::uint8_t* o = &dst[(static_cast<std::size_t>(y) * m_tw + x) * 4];
                if (it.alpha) {
                    o[3] = to8((v[0] + v[1] + v[2]) / 3.0f);
                } else {
                    o[0] = to8(v[0]);
                    o[1] = to8(v[1]);
                    o[2] = to8(v[2]);
                }
            }
    }
    m_doneArea += static_cast<long long>(p.ix1 - p.ix0) * (p.iy1 - p.iy0);
}

// On a worker, once every piece is in: the alpha the network did not make.
void Job::assemble() {
    const double sx = static_cast<double>(m_tw) / m_w, sy = static_cast<double>(m_th) / m_h;
    for (std::size_t li = 0; li < m_layers.size(); ++li) {
        if (m_stage == Stage::Failed) return;
        const LayerOut& lo = *m_layers[li];
        Pixels& dst = m_result[li];
        if (lo.alpha == LayerOut::Empty || lo.alpha == LayerOut::Model) continue;
        const int X0 = std::max(0, static_cast<int>(std::ceil(lo.rx0 * sx - 0.5)));
        const int X1 = std::min(m_tw, static_cast<int>(std::ceil((lo.rx0 + lo.rw) * sx - 0.5)));
        const int Y0 = std::max(0, static_cast<int>(std::ceil(lo.ry0 * sy - 0.5)));
        const int Y1 = std::min(m_th, static_cast<int>(std::ceil((lo.ry0 + lo.rh) * sy - 0.5)));
        if (lo.alpha == LayerOut::Opaque) {
            for (int y = Y0; y < Y1; ++y)
                for (int x = X0; x < X1; ++x) dst[(static_cast<std::size_t>(y) * m_tw + x) * 4 + 3] = 255;
            continue;
        }
        // A cut-out: enlarged smoothly and cut steeply at half -- round,
        // clean contours, where the network would ring around every hole.
        const Pixels& src = *m_in[li];
        std::vector<float> a(static_cast<std::size_t>(m_w) * m_h);
        for (std::size_t i = 0; i < a.size(); ++i) a[i] = src[i * 4 + 3] / 255.0f;
        const Taps tx = makeTaps(X1 - X0, [&](int i) { return (X0 + i + 0.5) / sx - 0.5; }, 1.0 / sx, m_w, lo.wrapX);
        const Taps ty = makeTaps(Y1 - Y0, [&](int i) { return (Y0 + i + 0.5) / sy - 0.5; }, 1.0 / sy, m_h, lo.wrapY);
        std::vector<float> out;
        resample(a.data(), m_w, 1, tx, ty, out);
        const int ow = X1 - X0;
        for (int y = Y0; y < Y1; ++y)
            for (int x = X0; x < X1; ++x) {
                const float t = std::clamp((out[static_cast<std::size_t>(y - Y0) * ow + (x - X0)] - 0.3f) / 0.4f, 0.0f, 1.0f);
                dst[(static_cast<std::size_t>(y) * m_tw + x) * 4 + 3] = to8(t * t * (3.0f - 2.0f * t));
            }
    }
}

void Job::runLocal(double budgetMs) {
    const double until = now() + budgetMs / 1000.0;
    // A few pieces may wait for the workers; more would only hold memory.
    const int backlog = 2 * static_cast<int>(m_pool->threads.size());
    while (m_item < m_items.size()) {
        Item& it = *m_items[m_item];
        if (m_piece >= it.pieces.size()) { ++m_item; m_piece = 0; continue; }
        const Item::Piece& p = it.pieces[m_piece];
        if (!m_pieceRunning) {
            if (budgetMs > 0.0 && m_pool->pending() > backlog) return;
            const int cw = p.cx1 - p.cx0, ch = p.cy1 - p.cy0;
            std::vector<float> in(static_cast<std::size_t>(cw) * ch * 3);
            for (int y = 0; y < ch; ++y) {
                const int sy = std::min(p.cy0 + y, it.sh - 1);
                for (int x = 0; x < cw; ++x) {
                    const int sx = std::min(p.cx0 + x, it.sw - 1);
                    std::copy_n(&it.src[(static_cast<std::size_t>(sy) * it.sw + sx) * 3], 3,
                                &in[(static_cast<std::size_t>(y) * cw + x) * 3]);
                }
            }
            if (!m_net.begin(in.data(), cw, ch)) { fail(m_net.error()); return; }
            m_pieceRunning = true;
        }
        const double left = budgetMs > 0.0 ? std::max(0.5, (until - now()) * 1000.0) : 0.0;
        if (!m_net.step(left)) {
            if (!m_net.busy()) { fail(m_net.error().empty() ? "the network stopped" : m_net.error()); return; }
            if (budgetMs > 0.0) return;   // the rest next frame
            continue;
        }
        m_pieceRunning = false;
        auto native = std::make_shared<std::vector<float>>(m_net.output());
        const std::size_t ii = m_item, pi = m_piece;
        const int k = m_k, stride = m_net.outW();
        m_pool->submit([this, ii, pi, native, stride, k] { finishPiece(ii, pi, native, stride, 0, 0, k); });
        ++m_piece;
        if (budgetMs > 0.0 && now() > until) return;
    }
}

void Job::runComfy() {
    while (m_item < m_items.size()) {
        Item& it = *m_items[m_item];
        if (!m_comfyJob) {
            comfy::Image img;
            img.w = it.sw;
            img.h = it.sh;
            img.px.resize(static_cast<std::size_t>(it.sw) * it.sh * 4, 255);
            for (std::size_t i = 0, n = static_cast<std::size_t>(it.sw) * it.sh; i < n; ++i)
                for (int c = 0; c < 3; ++c) img.px[i * 4 + c] = to8(it.src[i * 3 + c]);
            m_comfyJob = comfy::client().upscale(img, m_o.source.comfyModel);
        }
        {
            std::lock_guard<std::mutex> g(m_comfyJob->lock);
            m_comfyStage = m_comfyJob->stage;
            if (!m_comfyJob->done) return;
        }
        if (!m_comfyJob->ok || m_comfyJob->images.empty()) {
            fail(m_comfyJob->error.empty() ? "ComfyUI gave no picture back" : m_comfyJob->error);
            return;
        }
        const comfy::Image& out = m_comfyJob->images.front();
        const int k = it.sw > 0 ? out.w / it.sw : 0;
        if (k < 1 || out.w != it.sw * k || out.h != it.sh * k) {
            fail("ComfyUI's picture is " + std::to_string(out.w) + "x" + std::to_string(out.h) + ", not a whole multiple of " +
                 std::to_string(it.sw) + "x" + std::to_string(it.sh));
            return;
        }
        if (m_k == 0) {
            m_k = k;
            if (m_o.scale > static_cast<float>(k) + 1e-3f) {
                fail(m_o.source.comfyModel + " enlarges " + std::to_string(k) + " times at most");
                return;
            }
        }
        auto native = std::make_shared<std::vector<float>>(static_cast<std::size_t>(out.w) * out.h * 3);
        for (std::size_t i = 0, n = static_cast<std::size_t>(out.w) * out.h; i < n; ++i)
            for (int c = 0; c < 3; ++c) (*native)[i * 3 + c] = out.px[i * 4 + c] / 255.0f;
        for (std::size_t pi = 0; pi < it.pieces.size(); ++pi) {
            const Item::Piece& p = it.pieces[pi];
            const std::size_t ii = m_item;
            const int stride = out.w, ox = p.cx0 * k, oy = p.cy0 * k;
            m_pool->submit([this, ii, pi, native, stride, ox, oy, k] { finishPiece(ii, pi, native, stride, ox, oy, k); });
        }
        m_comfyJob.reset();
        ++m_item;
    }
}

bool Job::step(double budgetMs) {
    for (;;) {
        switch (m_stage) {
        case Stage::Prepare:
            if (!m_prepDone) {
                if (budgetMs > 0.0) return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            m_pool->wait();
            if (!m_prepError.empty()) { fail(m_prepError); return true; }
            if (!startRun()) return true;
            m_doing.clear();
            if (budgetMs > 0.0) return false;
            continue;
        case Stage::Run:
            if (m_o.source.kind == Source::File) runLocal(budgetMs);
            else runComfy();
            if (m_stage == Stage::Failed) return true;
            if (m_item < m_items.size()) {
                if (budgetMs > 0.0) return false;
                if (m_o.source.kind == Source::Comfy) std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            m_net.releaseBuffers();
            m_stage = Stage::Assemble;
            m_pool->submit([this] { assemble(); });
            continue;
        case Stage::Assemble:
            if (budgetMs > 0.0 && m_pool->pending() > 0) return false;
            m_pool->wait();
            if (m_stage == Stage::Failed) return true;
            m_stage = Stage::Done;
            return true;
        case Stage::Done:
        case Stage::Failed:
            return true;
        }
    }
}

float Job::progress() const {
    if (m_stage == Stage::Done) return 1.0f;
    if (m_totalArea <= 0) return 0.0f;
    return static_cast<float>(std::min(1.0, static_cast<double>(m_doneArea.load()) / static_cast<double>(m_totalArea)) * 0.98);
}

std::string Job::doing() const {
    switch (m_stage) {
    case Stage::Prepare: return m_doing.empty() ? "Getting the layers ready" : m_doing;
    case Stage::Run: {
        if (m_item >= m_items.size()) return "Finishing the last pieces";
        const Item& it = *m_items[m_item];
        std::string s = "Layer " + std::to_string(it.layer + 1) + " of " + std::to_string(m_in.size());
        if (it.alpha) s += " (its alpha)";
        if (m_o.source.kind == Source::Comfy) return s + ": " + (m_comfyStage.empty() ? "ComfyUI" : m_comfyStage);
        return s + ", piece " + std::to_string(std::min(m_piece + 1, it.pieces.size())) + " of " + std::to_string(it.pieces.size());
    }
    case Stage::Assemble: return "Putting the layers together";
    case Stage::Done: return "Done";
    case Stage::Failed: return m_error;
    }
    return {};
}

double Job::secondsLeft() const {
    const float p = progress();
    if (m_stage != Stage::Run || p < 0.03f) return -1.0;
    const double spent = now() - m_start;
    return spent * (1.0 - p) / p;
}

} // namespace upscale
