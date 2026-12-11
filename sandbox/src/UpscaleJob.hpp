#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Upscale.hpp"

namespace comfy { struct Job; }

// The image editor's AI upscale, the whole of it: Image > Upscale (AI) hands a
// picture's layers to a Job, steps it once a frame, and takes the enlarged
// layers back as one undo step (ImageUpscale.cpp is the dialog).
//
// A network enlarges a piece of picture; making a picture bigger well takes
// more than that, and what it takes was learnt on real textures (the STALKER
// remaster, tools/remaster-textures.py) before it came here:
//   * SEE-THROUGH PIXELS have whatever colour the painter left -- often black.
//     The network would draw that black into the edges of what is visible, so
//     the holes are filled first with colour pulled in from around them.
//   * ALPHA: a soft one (smoke, glass, a soft brush) goes through the network
//     too, as grey; a cut-out one (leaves, a fence -- only on or off) would ring
//     there, so it is enlarged smoothly and cut steeply at half, which gives
//     clean round contours.
//   * A TILING TEXTURE must still tile. Its edges are given the picture's other
//     side as context (wrapped), and everything after -- the grain, the resample
//     to the size asked for -- reads across the edge the same way.
//   * GRAIN: networks take fine grain (concrete, rust, soil, skin) for noise and
//     smooth it away -- the "waxy" look. Optionally the original's detail in
//     the band it can hold itself (about one to three of its pixels) is put back.
//   * SIZE: a network has one factor (x4, x2); any smaller one is its result
//     resampled (Lanczos, filtered for the reduction).
//
// The work is cut into pieces with a border of context (Options::pad) so a
// picture of any size fits the card; each piece's result is cut back to its
// middle, finished on a worker thread while the card runs the next one, and
// written straight into the layer at its final size. Only the final layers are
// ever whole in memory, not the network's x4 intermediate.
//
// Networks run on the card (Upscale.hpp) or on a ComfyUI server (any model it
// has, the transformers among them); everything around them is the same.
namespace upscale {

using Pixels = std::vector<std::uint8_t>;   // RGBA8, top row first -- the image editor's layers

// Where the network is.
struct Source {
    enum Kind { File, Comfy } kind = File;
    std::string path;            // File: a .pth or .safetensors
    std::string twin;            // File: a second network of the same shape, blended in (Real-ESRGAN's dni)
    float       twinWeight = 1.0f;   // the weight of `path`; (1 - this) of `twin`
    std::string comfyModel;      // Comfy: the model's name in the server's upscale_models
};

enum class Wrap { Auto, On, Off };

struct Options {
    Source      source;
    float       scale = 4.0f;    // the new size per side (1 .. the network's own factor)
    float       grain = 0.0f;    // 0..1: how much of the original's fine detail comes back
    Wrap        wrap = Wrap::Auto;
    int         pad = 0;         // context around each piece, in the picture's pixels (0: by the network)
    std::size_t budgetBytes = 0; // card memory a piece may take (0: a quarter of what is free)
    int         tile = 0;        // a piece's side, context included (0: from budgetBytes)
    std::string shaderPath = "assets/shaders/upscale.comp";
};

// --- The pieces around the network (pure CPU; upscalecheck holds them) ---------------
// Colour for the see-through pixels (alpha 0) of `rgba` (w x h), pulled in from
// the visible ones through a pyramid of averages: three floats a pixel (0..1).
void fillTransparent(const Pixels& rgba, int w, int h, std::vector<float>& rgb);
// Does the picture wrap around on this axis (0 = x, 1 = y)? The jump across
// the edge against the usual jump between neighbours.
bool tilesOn(const std::vector<float>& rgb, int w, int h, int axis);
// Alpha that is only on or off where it is anything (a cut-out).
bool oneBitAlpha(const Pixels& rgba, int w, int h);

// What a model file is, read cheaply (its shapes only) -- for a list of them.
Info inspectFile(const std::string& path, std::string& err);

class Job {
public:
    // `layers`: w x h RGBA8 each, as the document keeps them (bottom first).
    Job(std::vector<std::shared_ptr<const Pixels>> layers, int w, int h, Options o);
    ~Job();
    Job(const Job&)            = delete;
    Job& operator=(const Job&) = delete;

    // Work for about `budgetMs` of this frame (the card's share; the CPU's runs
    // on workers); 0 = to the end, waiting. True once it has finished.
    bool step(double budgetMs);
    bool finished() const { const Stage s = m_stage; return s == Stage::Done || s == Stage::Failed; }
    bool ok() const { return m_stage == Stage::Done; }
    const std::string& error() const { return m_error; }
    void cancel();

    float       progress() const;      // 0..1
    std::string doing() const;         // what it does now, in words
    double      secondsLeft() const;   // an estimate; < 0 while it cannot say
    // Found on the way: the network, tiling, alpha ("ESRGAN, 23 blocks, x4;
    // tiles left-right ...").
    const std::string& notes() const { return m_notes; }

    int outW() const { return m_tw; }
    int outH() const { return m_th; }
    // Once ok(): the layers at outW() x outH(), in the order given.
    std::vector<Pixels>& result() { return m_result; }

private:
    enum class Stage { Prepare, Run, Assemble, Done, Failed };
    struct Item;
    struct LayerOut;
    struct Pool;

    void prepare();                    // on a worker: the network's weights, the items
    bool startRun();                   // main thread: the network on the card, the pieces
    void runLocal(double budgetMs);
    void runComfy();
    // On a worker: a piece's network output -- the context's pixels at k per
    // source pixel, found at (ox, oy) in rows of `stride` -- into the layer.
    void finishPiece(std::size_t item, std::size_t piece, std::shared_ptr<std::vector<float>> native,
                     int stride, int ox, int oy, int k);
    void assemble();                   // on a worker: the alpha the network did not make
    void fail(const std::string& e);

    std::vector<std::shared_ptr<const Pixels>> m_in;
    int m_w = 0, m_h = 0, m_tw = 0, m_th = 0;
    Options m_o;

    std::atomic<Stage> m_stage{Stage::Prepare};
    std::string m_error, m_notes, m_doing, m_comfyStage;
    std::vector<std::unique_ptr<Item>> m_items;
    std::vector<std::unique_ptr<LayerOut>> m_layers;
    std::vector<Pixels> m_result;
    std::unique_ptr<Pool> m_pool;

    // Written by prepare() on a worker; read once m_prepDone says so.
    std::atomic<bool> m_prepDone{false};
    std::string m_prepError, m_prepNotes;
    weights::Tensors m_tensors;

    Network m_net;
    int m_pad = 16;                    // Options::pad, decided
    int m_k = 0;                       // the network's factor (0 until known)
    std::size_t m_item = 0, m_piece = 0;
    bool m_pieceRunning = false;
    std::shared_ptr<comfy::Job> m_comfyJob;
    double m_start = 0.0;
    // Progress: source pixels finished, of all of them.
    std::atomic<long long> m_doneArea{0};
    long long m_totalArea = 0;
};

} // namespace upscale
