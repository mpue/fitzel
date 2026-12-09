// imagecheck -- the image editor's core (ImageDoc) without a window.
//
// Every operation the Image editor window offers, run on small synthetic
// pictures and checked by numbers: strokes write absolutely (the tremor test),
// undo/redo restore exactly and share memory, blend modes composite as the spec
// says, selections confine paint, transforms keep pixels, filters stay in range,
// a tileable result really wraps, files survive a round trip, text renders.
//
//   imagecheck [outDir]      (writes a few PNGs there to look at; default: temp)

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "../src/ImageDoc.hpp"
#include "../src/ImageTrace.hpp"
#include "../src/Svg.hpp"

#if FITZEL_AVIF
#include <avif/avif.h>   // files laid out by the AVIF test below (rotation, mirror, crop)
#endif

namespace fs = std::filesystem;
using namespace img;

static int g_fail = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) { ++g_fail; std::printf("  FAIL %s:%d  ", __FILE__, __LINE__); \
                       std::printf(__VA_ARGS__); std::printf("\n"); }      \
    } while (0)

static const std::uint8_t* at(const Document& d, int layer, int x, int y) {
    return d.pixels(layer).data() + (std::size_t(y) * d.width() + x) * 4;
}

static int diff(const Pixels& a, const Pixels& b) {
    if (a.size() != b.size()) return 9999;
    int m = 0;
    for (std::size_t i = 0; i < a.size(); ++i) m = std::max(m, std::abs(int(a[i]) - int(b[i])));
    return m;
}

int main(int argc, char** argv) {
    const fs::path out = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "imagecheck";
    fs::create_directories(out);

    // --- The tremor test: a stroke is a function of where it went -----------------
    {
        Document a, b;
        a.create(64, 64, {1, 1, 1, 1});
        b.create(64, 64, {1, 1, 1, 1});
        Brush br; br.radius = 6; br.hardness = 0.5f; br.opacity = 0.5f;
        Stroke s;
        s.begin(a, PaintMode::Paint, {0, 0, 0, 1}, br);
        s.to(10, 32); s.to(54, 32);
        s.end();
        // The same path, but the hand shakes back and forth over it twenty times.
        s.begin(b, PaintMode::Paint, {0, 0, 0, 1}, br);
        s.to(10, 32);
        for (int k = 0; k < 20; ++k) { s.to(54, 32.4f); s.to(10, 31.6f); }
        s.to(54, 32);
        s.end();
        const int mid = at(a, 0, 32, 32)[0];
        CHECK(std::abs(mid - 128) <= 2, "half-opacity stroke centre should be ~128, is %d", mid);
        CHECK(std::abs(int(at(b, 0, 32, 32)[0]) - mid) <= 2,
              "twenty passes should leave what one leaves: %d vs %d", at(b, 0, 32, 32)[0], mid);
        CHECK(a.canUndo() && a.undoLabel() == "Brush", "a stroke is one undo step (%s)", a.undoLabel().c_str());
        a.undo();
        CHECK(at(a, 0, 32, 32)[0] == 255, "undo puts the white back");
        a.redo();
        CHECK(at(a, 0, 32, 32)[0] == mid, "redo puts the stroke back");
        std::printf("[imagecheck] stroke: centre %d, after 20 shaky passes %d\n", mid, at(b, 0, 32, 32)[0]);
    }

    // --- Undo shares pixels; a cancelled edit leaves no step --------------------------
    {
        Document d;
        d.create(32, 32, {0, 0, 0, 0});
        d.addLayer("A");
        d.addLayer("B");
        CHECK(d.layerCount() == 3 && d.active() == 2, "two new layers on top (%d, active %d)", d.layerCount(), d.active());
        const std::uint8_t* before = d.pixels(0).data();
        d.fillSelection({1, 0, 0, 1});   // on B
        CHECK(d.pixels(0).data() == before, "painting B does not copy the background");
        Stroke s;
        s.begin(d, PaintMode::Paint, {0, 1, 0, 1}, Brush{});
        s.end();  // never moved: nothing painted
        CHECK(d.undoLabel() == "Fill", "an empty stroke leaves no undo step (%s)", d.undoLabel().c_str());
        int applied = 0;
        auto hist = d.history(applied);
        CHECK(applied == 3 && hist.size() == 3, "history: 3 applied (%d of %zu)", applied, hist.size());
        d.jumpTo(1);
        CHECK(d.layerCount() == 2, "jump back to after the first new layer (%d layers)", d.layerCount());
        d.jumpTo(3);
        CHECK(d.layerCount() == 3 && at(d, 2, 5, 5)[0] == 255, "and forward again");
        CHECK(d.modified(), "a changed document is modified");
    }

    // --- Blend modes ----------------------------------------------------------------
    {
        Document d;
        d.create(4, 4, {0.5f, 0.5f, 0.5f, 1});
        d.addLayer();
        d.fillSelection({0.5f, 0.25f, 1.0f, 1});
        auto px = [&](Blend b) {
            d.setBlend(1, b);
            Pixels f = d.flattened();
            return std::array<int, 3>{f[0], f[1], f[2]};
        };
        auto m = px(Blend::Multiply);
        CHECK(std::abs(m[0] - 64) <= 1 && std::abs(m[1] - 32) <= 1 && std::abs(m[2] - 128) <= 1,
              "multiply %d %d %d", m[0], m[1], m[2]);
        auto sc = px(Blend::Screen);
        CHECK(std::abs(sc[0] - 191) <= 1 && std::abs(sc[2] - 255) <= 1, "screen %d %d", sc[0], sc[2]);
        auto df = px(Blend::Difference);
        CHECK(df[0] <= 1 && std::abs(df[2] - 127) <= 1, "difference %d %d", df[0], df[2]);
        d.setBlend(1, Blend::Normal);
        d.setOpacity(1, 0.5f);
        d.setOpacity(1, 0.25f);
        CHECK(d.undoLabel() == "Layer opacity", "opacity steps fold into one (%s)", d.undoLabel().c_str());
        d.undo();
        CHECK(d.layer(1).opacity == 1.0f, "one undo takes all the opacity clicks back (%.2f)", d.layer(1).opacity);
        d.setOpacity(1, 0.5f);
        d.mergeDown();
        CHECK(d.layerCount() == 1, "merged");
        CHECK(std::abs(int(at(d, 0, 1, 1)[0]) - 128) <= 1 && std::abs(int(at(d, 0, 1, 1)[2]) - 191) <= 1,
              "merge keeps the look: %d %d", at(d, 0, 1, 1)[0], at(d, 0, 1, 1)[2]);
    }

    // --- Selections confine paint; move carries the selection -------------------------
    {
        Document d;
        d.create(40, 40, {0, 0, 0, 1});
        d.selectRect({10, 10, 20, 20}, SelOp::Replace, false);
        d.fillSelection({1, 1, 1, 1});
        CHECK(at(d, 0, 15, 15)[0] == 255 && at(d, 0, 5, 5)[0] == 0, "fill stays inside the selection");
        d.selectRect({15, 10, 30, 20}, SelOp::Subtract, false);
        CHECK(d.selectionBounds().x1 == 15, "subtract trims the box (x1 %d)", d.selectionBounds().x1);
        d.selectRect({10, 10, 20, 20}, SelOp::Replace, false);
        d.moveSelected(5, 0);
        CHECK(at(d, 0, 24, 15)[0] == 255 && at(d, 0, 12, 15)[3] == 0, "move lifts and sets down (%d, a %d)",
              at(d, 0, 24, 15)[0], at(d, 0, 12, 15)[3]);
        CHECK(d.selectionBounds().x0 == 15, "the selection moves with it (%d)", d.selectionBounds().x0);
        d.deselect();
        d.selectColor(1, 1, 0.1f, true, false, SelOp::Replace);
        CHECK(d.hasSelection() && d.selectionBounds().w() == 40, "wand takes the black around");
        d.invertSelection();
        CHECK(d.selectionBounds().x0 >= 10, "and its inverse is the moved square plus the hole");
        d.selectRect({0, 0, 40, 40}, SelOp::Replace, true);
        CHECK(d.selAt(0) == 0 && d.selAt(20 * 40 + 20) == 255, "an ellipse leaves the corners out");
    }

    // --- Transforms -------------------------------------------------------------------
    {
        Document d;
        d.create(30, 20, {0, 0, 1, 1});
        d.pixelsMut(0)[0] = 255;   // top-left pixel red-ish
        d.rotate90(true);
        CHECK(d.width() == 20 && d.height() == 30, "rotate swaps the sides");
        CHECK(at(d, 0, 19, 0)[0] == 255, "top-left goes to the top right turning right");
        d.rotate90(false);
        CHECK(at(d, 0, 0, 0)[0] == 255, "and back");
        d.flipImage(true);
        CHECK(at(d, 0, 29, 0)[0] == 255, "flip horizontal");
        d.resize(60, 40);
        CHECK(d.width() == 60 && at(d, 0, 30, 20)[2] == 255, "resize keeps the colour of flat areas");
        d.canvasSize(80, 40, 1, 1);
        CHECK(d.width() == 80 && at(d, 0, 2, 20)[3] == 0 && at(d, 0, 40, 20)[3] == 255, "canvas grows around the middle");
        d.crop({10, 0, 70, 40});
        CHECK(d.width() == 60 && at(d, 0, 0, 20)[3] == 255, "crop");
        const auto shapes = d.shapeVersion();
        d.undo();
        CHECK(d.width() == 80 && d.shapeVersion() != shapes, "undo of a crop changes the size back");
    }

    // --- Filters ----------------------------------------------------------------------
    {
        Document d;
        const int W = 64, H = 48;
        d.create(W, H, {0, 0, 0, 1});
        std::uint8_t* p = d.pixelsMut(0);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                std::uint8_t* q = p + (std::size_t(y) * W + x) * 4;
                q[0] = std::uint8_t(x * 4); q[1] = std::uint8_t(y * 5); q[2] = std::uint8_t((x * y) / 12);
            }
        const Pixels orig = d.pixels(0);
        for (int f = 0; f < int(Filter::Count); ++f) {
            const FilterInfo& fi = filterInfo(Filter(f));
            Pixels o;
            applyFilter(Filter(f), fi.def, orig, o, W, H, nullptr, 7);
            CHECK(o.size() == orig.size(), "%s keeps the size", fi.name);
            const bool identity = std::string(fi.group) == "Adjust" && fi.params > 0 && Filter(f) != Filter::Levels;
            if (identity || Filter(f) == Filter::Levels)
                CHECK(diff(o, orig) <= 1, "%s at its defaults changes nothing (max diff %d)", fi.name, diff(o, orig));
        }
        // Live preview: changing the parameter recomputes from the base.
        d.beginEdit("Blur");
        float big[3] = {20, 0, 0}, small[3] = {1, 0, 0};
        d.filter(Filter::Blur, big);
        d.filter(Filter::Blur, small);
        Pixels once;
        applyFilter(Filter::Blur, small, orig, once, W, H, nullptr);
        CHECK(diff(d.pixels(0), once) == 0, "a preview is redone from the base, not stacked");
        d.cancelEdit();
        CHECK(diff(d.pixels(0), orig) == 0 && !d.canUndo(), "cancel restores exactly and leaves no step");

        // Tileable: the left and right columns must meet like neighbours.
        float t[3] = {35, 0, 0};
        Pixels tile;
        applyFilter(Filter::Tileable, t, orig, tile, W, H, nullptr);
        int seam = 0, inner = 0;
        for (int y = 0; y < H; ++y)
            for (int c = 0; c < 3; ++c) {
                seam = std::max(seam, std::abs(int(tile[(std::size_t(y) * W + W - 1) * 4 + c]) - int(tile[(std::size_t(y) * W) * 4 + c])));
                inner = std::max(inner, std::abs(int(orig[(std::size_t(y) * W + W - 1) * 4 + c]) - int(orig[(std::size_t(y) * W) * 4 + c])));
            }
        CHECK(seam < 24, "tileable wraps: seam step %d (was %d)", seam, inner);
        std::printf("[imagecheck] tileable seam step %d (before %d)\n", seam, inner);

        // Normal map of a bump: left of it points left, below it points down.
        Pixels bump(std::size_t(W) * H * 4, 0), nm;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const float r = std::hypot(x - 32.0f, y - 24.0f);
                const std::uint8_t v = std::uint8_t(std::max(0.0f, 255.0f - r * 12.0f));
                std::uint8_t* q = &bump[(std::size_t(y) * W + x) * 4];
                q[0] = q[1] = q[2] = v; q[3] = 255;
            }
        float nmp[3] = {6, 0, 0};
        applyFilter(Filter::NormalMap, nmp, bump, nm, W, H, nullptr);
        CHECK(nm[(std::size_t(24) * W + 26) * 4 + 0] < 110, "left slope points left (r %d)", nm[(std::size_t(24) * W + 26) * 4]);
        CHECK(nm[(std::size_t(30) * W + 32) * 4 + 1] < 110, "lower slope points down, green up (g %d)", nm[(std::size_t(30) * W + 32) * 4 + 1]);
        stbi_write_png((out / "normal.png").string().c_str(), W, H, 4, nm.data(), W * 4);
        stbi_write_png((out / "tile.png").string().c_str(), W, H, 4, tile.data(), W * 4);
    }

    // --- Fill, shapes, gradient, clone ----------------------------------------------------
    {
        Document d;
        d.create(50, 50, {1, 1, 1, 1});
        Stroke s;
        s.begin(d, PaintMode::Paint, {0, 0, 0, 1}, Brush{}, 0, 0, "Rectangle");
        s.shape(Stroke::Shape::Rect, 10, 10, 40, 40, 2);
        s.shape(Stroke::Shape::Ellipse, 5, 5, 45, 45, 2);   // the preview moved on
        s.shape(Stroke::Shape::Rect, 10, 10, 40, 40, 2);    // ... and back
        s.end();
        CHECK(at(d, 0, 10, 25)[0] < 40 && at(d, 0, 25, 25)[0] == 255, "rectangle outline (%d / %d)", at(d, 0, 10, 25)[0], at(d, 0, 25, 25)[0]);
        CHECK(at(d, 0, 5, 25)[0] == 255, "the ellipse it passed through is gone (%d)", at(d, 0, 5, 25)[0]);
        d.floodFill(25, 25, {1, 0, 0, 1}, 0.1f, true, false, 1.0f);
        CHECK(at(d, 0, 25, 25)[1] == 0 && at(d, 0, 2, 2)[1] == 255, "bucket fills inside the outline only");
        d.beginEdit("Gradient");
        gradient(d, 0, 0, 50, 0, {0, 0, 0, 1}, {1, 1, 1, 1}, false, 1.0f);
        d.endEdit();
        CHECK(at(d, 0, 1, 1)[0] < 15 && at(d, 0, 48, 1)[0] > 240, "gradient runs black to white");
        Document c;
        c.create(20, 20, {0, 0, 0, 1});
        c.pixelsMut(0)[(std::size_t(5) * 20 + 5) * 4] = 255;
        Brush cb; cb.radius = 2; cb.hardness = 1;
        s.begin(c, PaintMode::Clone, {}, cb, -10, -10);
        s.to(15, 15);   // samples (5, 5)
        s.end();
        CHECK(at(c, 0, 15, 15)[0] == 255, "clone stamp copies from the offset (%d)", at(c, 0, 15, 15)[0]);
        s.begin(c, PaintMode::Erase, {}, cb);
        s.to(15.5f, 15.5f);
        s.end();
        CHECK(at(c, 0, 15, 15)[3] == 0, "eraser clears to transparent");
    }

    // --- Copy / paste ---------------------------------------------------------------------
    {
        Document d;
        d.create(30, 30, {0, 1, 0, 1});
        d.selectRect({5, 5, 15, 10}, SelOp::Replace, false);
        Clip c = d.copy(false);
        CHECK(c.valid() && c.w == 10 && c.h == 5 && c.x == 5, "copy takes the selection's box");
        d.paste(c);
        CHECK(d.layerCount() == 2 && at(d, 1, 6, 6)[3] == 255 && at(d, 1, 20, 20)[3] == 0, "paste lands in place on a new layer");
    }

    // --- Files ---------------------------------------------------------------------------
    {
        Document d;
        d.create(17, 9, {0.2f, 0.4f, 0.6f, 0.5f});
        std::string err;
        const std::string png = (out / "round.png").string(), jpg = (out / "round.jpg").string();
        CHECK(d.save(png, err), "save png: %s", err.c_str());
        CHECK(!d.modified(), "saved means not modified");
        Document e;
        CHECK(e.load(png, err), "load png: %s", err.c_str());
        CHECK(e.width() == 17 && e.height() == 9 && diff(e.pixels(0), d.pixels(0)) == 0, "png round trip is exact");
        CHECK(d.save(jpg, err), "save jpg: %s", err.c_str());
        CHECK(e.load(jpg, err) && at(e, 0, 3, 3)[3] == 255, "jpg loads opaque");
        CHECK(!d.save((out / "x.webp").string(), err), "an unknown format is refused");
        CHECK(!fs::exists(png + ".saving"), "no temp file left behind");
    }

    // --- Text ----------------------------------------------------------------------------
    {
        const auto& fonts = systemFonts();
        std::printf("[imagecheck] %zu system fonts\n", fonts.size());
        CHECK(!fonts.empty(), "the system has fonts");
        std::string arial;
        for (const auto& f : fonts) if (f.name == "Arial") arial = f.path;
        if (arial.empty() && !fonts.empty()) arial = fonts[0].path;
        Pixels t; int w = 0, h = 0;
        CHECK(renderText(arial, "Fitzel\nBild", 48, {1, 0, 0, 1}, t, w, h), "render text with %s", arial.c_str());
        int ink = 0;
        for (std::size_t i = 3; i < t.size(); i += 4) ink += t[i] > 128;
        CHECK(w > 100 && h > 90 && ink > 500, "two lines of 48 px text (%dx%d, %d inked)", w, h, ink);
        if (w > 0) stbi_write_png((out / "text.png").string().c_str(), w, h, 4, t.data(), w * 4);
    }

    // --- Lasso, Select > Modify, Reselect -----------------------------------------------
    {
        Document d;
        d.create(80, 60, {1, 1, 1, 1});
        // A triangle: inside its middle, outside its corner box.
        d.selectPolygon({10, 10, 70, 10, 10, 50}, SelOp::Replace);
        CHECK(d.hasSelection() && d.selAt(std::size_t(20) * 80 + 20) == 255 && d.selAt(std::size_t(45) * 80 + 65) == 0,
              "lasso triangle (%d in, %d out)", d.selAt(std::size_t(20) * 80 + 20), d.selAt(std::size_t(45) * 80 + 65));
        const Rect b = d.selectionBounds();
        CHECK(b.x0 == 10 && b.y0 == 10 && b.x1 <= 71 && b.y1 <= 51, "lasso bounds (%d %d %d %d)", b.x0, b.y0, b.x1, b.y1);
        d.selectRect({20, 20, 40, 40}, SelOp::Replace, false);
        d.modifySelection(SelModify::Expand, 3);
        CHECK(d.selectionBounds().x0 == 17 && d.selectionBounds().x1 == 43, "expand by 3 (%d..%d)",
              d.selectionBounds().x0, d.selectionBounds().x1);
        d.modifySelection(SelModify::Contract, 5);
        CHECK(d.selectionBounds().x0 == 22 && d.selectionBounds().x1 == 38, "contract by 5 (%d..%d)",
              d.selectionBounds().x0, d.selectionBounds().x1);
        d.modifySelection(SelModify::Border, 4);
        CHECK(d.selAt(std::size_t(30) * 80 + 30) == 0 && d.selAt(std::size_t(30) * 80 + 22) > 200,
              "border keeps the edge, drops the middle");
        d.modifySelection(SelModify::Feather, 6);
        int soft = 0;
        for (std::size_t i = 0; i < 80 * 60; ++i) soft += d.selAt(i) > 0 && d.selAt(i) < 255;
        CHECK(soft > 100, "feather makes a soft edge (%d partial pixels)", soft);
        d.deselect();
        CHECK(!d.hasSelection() && d.canReselect(), "deselect remembers");
        d.reselect();
        CHECK(d.hasSelection() && d.undoLabel() == "Reselect", "reselect brings it back");
        // Stroke the selection: a band inside the edge.
        d.selectRect({20, 20, 60, 50}, SelOp::Replace, false);
        d.strokeSelection({1, 0, 0, 1}, 3, 0);
        CHECK(at(d, 0, 21, 30)[1] < 10 && at(d, 0, 18, 30)[1] == 255 && at(d, 0, 40, 35)[1] == 255,
              "stroke inside: on the edge, not outside, not the middle (%d %d %d)",
              at(d, 0, 21, 30)[1], at(d, 0, 18, 30)[1], at(d, 0, 40, 35)[1]);
        // Moving the marquee alone.
        auto base = d.selectionShared();
        d.checkpoint("Move selection");
        d.shiftSelection(base, 5, -2);
        CHECK(d.selectionBounds().x0 == 25 && d.selectionBounds().y0 == 18, "the marquee moved, not the pixels");
    }

    // --- Layers: via copy / cut, reorder, merge visible, lock transparency ----------------
    {
        Document d;
        d.create(40, 30, {0, 0, 1, 1});
        d.selectRect({5, 5, 15, 15}, SelOp::Replace, false);
        d.layerViaCopy(false);
        CHECK(d.layerCount() == 2 && d.active() == 1 && at(d, 1, 10, 10)[3] == 255 && at(d, 1, 20, 20)[3] == 0,
              "layer via copy takes just the selection");
        d.setActive(0);
        d.layerViaCopy(true);
        CHECK(d.layerCount() == 3 && at(d, 0, 10, 10)[3] == 0 && at(d, 0, 20, 20)[3] == 255, "via cut leaves a hole");
        d.layerViaCopy(false);
        d.moveLayerTo(d.active(), 0);
        CHECK(d.active() == 0 && d.undoLabel() == "Move layer", "move layer to the bottom");
        d.setVisible(1, false);
        const int before = d.layerCount();
        d.mergeVisible();
        CHECK(d.layerCount() == before - 2 && !d.layer(1).visible, "merge visible keeps the hidden one (%d)", d.layerCount());

        Document l;
        l.create(20, 20, {0, 0, 0, 0});
        l.selectRect({0, 0, 10, 20}, SelOp::Replace, false);
        l.fillSelection({1, 1, 1, 1});
        l.deselect();
        l.setLockAlpha(0, true);
        Stroke s;
        Brush br; br.radius = 30; br.hardness = 1;
        s.begin(l, PaintMode::Paint, {1, 0, 0, 1}, br);
        s.to(10, 10);
        s.end();
        CHECK(at(l, 0, 5, 5)[0] == 255 && at(l, 0, 5, 5)[1] == 0 && at(l, 0, 15, 5)[3] == 0,
              "a locked layer is painted only where it already had pixels");
        l.fillSelection({0, 1, 0, 1});
        CHECK(at(l, 0, 15, 5)[3] == 0 && at(l, 0, 5, 5)[1] == 255, "fill keeps the alpha too");
    }

    // --- Free transform, trim -------------------------------------------------------------
    {
        Document d;
        d.create(64, 64, {0, 0, 0, 0});
        d.selectRect({10, 10, 20, 20}, SelOp::Replace, false);
        d.fillSelection({1, 0, 0, 1});
        Xform x;
        x.px = 15; x.py = 15; x.tx = 20; x.ty = 5;
        d.transformSelected(x);
        CHECK(at(d, 0, 15, 15)[3] == 0 && at(d, 0, 35, 20)[3] == 255 && d.selectionBounds().x0 == 30,
              "a pure move by transform (%d %d, sel x0 %d)", at(d, 0, 15, 15)[3], at(d, 0, 35, 20)[3], d.selectionBounds().x0);
        d.undo();
        x = Xform{};
        x.px = 15; x.py = 15; x.sx = 2; x.sy = 2;
        d.transformSelected(x);
        CHECK(at(d, 0, 7, 7)[3] > 200 && at(d, 0, 22, 22)[3] > 200 && at(d, 0, 27, 27)[3] == 0,
              "scaled twice about the middle (%d %d %d)", at(d, 0, 7, 7)[3], at(d, 0, 22, 22)[3], at(d, 0, 27, 27)[3]);
        d.undo();
        x = Xform{};
        x.px = 15; x.py = 15; x.rot = 45;
        d.beginEdit("Free transform");
        d.transformSelected(x);
        x.rot = 90;
        d.transformSelected(x);   // live: redone from the base
        d.endEdit();
        CHECK(at(d, 0, 15, 15)[3] == 255 && at(d, 0, 11, 11)[3] > 200, "a quarter turn of a square is the square");
        d.deselect();
        d.trim();
        CHECK(d.width() == 10 && d.height() == 10, "trim to the painted box (%dx%d)", d.width(), d.height());
    }

    // --- Retouching brushes, curves, new filters ------------------------------------------
    {
        Document d;
        d.create(40, 40, {0.5f, 0.5f, 0.5f, 1});
        Stroke s;
        Brush br; br.radius = 6; br.hardness = 1;
        s.begin(d, PaintMode::Dodge, {}, br); s.to(10, 10); s.end();
        s.begin(d, PaintMode::Burn, {}, br); s.to(30, 30); s.end();
        CHECK(at(d, 0, 10, 10)[0] > 150 && at(d, 0, 30, 30)[0] < 100, "dodge lightens, burn darkens (%d %d)",
              at(d, 0, 10, 10)[0], at(d, 0, 30, 30)[0]);
        Curves c;
        curveTable({{0, 255}, {255, 0}}, c.lut[0]);
        d.curves(c);
        CHECK(at(d, 0, 30, 30)[0] > 150 && d.undoLabel() == "Curves", "an inverted curve inverts");
        std::uint8_t id[256];
        curveTable({{0, 0}, {128, 128}, {255, 255}}, id);
        int worst = 0;
        for (int v = 0; v < 256; ++v) worst = std::max(worst, std::abs(int(id[v]) - v));
        CHECK(worst <= 1, "a straight curve is the identity (off by %d)", worst);
        const Color pair[2] = {{1, 0, 0, 1}, {0, 0, 1, 1}};
        float cl[3] = {16, 50, 0};
        Pixels o;
        applyFilter(Filter::Clouds, cl, d.pixels(0), o, 40, 40, nullptr, 3, pair);
        int seam = 0;
        for (int y = 0; y < 40; ++y)
            seam = std::max(seam, std::abs(int(o[(std::size_t(y) * 40 + 39) * 4]) - int(o[(std::size_t(y) * 40) * 4])));
        CHECK(o[1] == 0 && seam < 40, "clouds are made of the two colours and wrap (seam %d)", seam);
    }

    // --- Layer masks: hide, paint, follow the layer, apply ----------------------------------
    {
        Document d;
        d.create(40, 30, {1, 1, 1, 1});
        d.addLayer("Red");
        d.fillSelection({1, 0, 0, 1});
        d.selectRect({0, 0, 20, 30}, SelOp::Replace, false);
        d.addMask(MaskInit::RevealSelection);
        CHECK(d.editingMask() && !d.hasSelection() && d.canReselect(), "a new mask is what the tools edit; the selection is used up");
        CHECK(d.undoLabel() == "Reveal selection", "adding a mask is one step (%s)", d.undoLabel().c_str());
        CHECK(d.sample(5, 5, true).g < 0.01f && d.sample(30, 5, true).g > 0.99f, "the mask shows the left half only");
        // Painting on the mask: the colour goes grey (luminance) and shows that much.
        Brush br; br.radius = 3; br.hardness = 1; br.opacity = 1;
        Stroke s;
        s.begin(d, PaintMode::Paint, {0.2f, 1, 1, 1}, br);
        s.to(30, 15);
        s.end();
        CHECK(at(d, 1, 30, 15)[1] == 0, "the layer's own pixels stay as they were");
        const float g = d.sample(30, 15, true).g;   // red at 76 % over white
        CHECK(std::fabs(g - 0.24f) < 0.03f, "a light grey on the mask shows most of the layer (g %.2f)", g);
        s.begin(d, PaintMode::Erase, {0, 0, 0, 1}, br);
        s.to(30, 15);
        s.end();
        CHECK(d.sample(30, 15, true).g > 0.98f, "erasing the mask hides again");
        CHECK(d.layer(1).mask && (*d.layer(1).mask)[(15 * 40 + 30) * 4 + 3] == 255, "the mask is opaque grey again afterwards");
        d.filter(Filter::Invert, nullptr);
        CHECK(d.sample(5, 5, true).g > 0.99f && d.sample(30, 5, true).g < 0.01f, "Invert on the mask swaps the halves");
        d.undo();
        d.setMaskOn(1, false);
        CHECK(d.sample(30, 5, true).g < 0.01f, "a mask switched off hides nothing");
        d.setMaskOn(1, true);
        // The whole layer moves with its mask.
        d.setEditMask(false);
        d.moveSelected(5, 0);
        CHECK(d.sample(22, 5, true).g < 0.01f && d.sample(27, 5, true).g > 0.99f, "moved by 5, the mask went along");
        d.undo();
        // The mask on its own moves alone.
        d.setEditMask(true);
        d.moveSelected(5, 0);
        CHECK(at(d, 1, 2, 5)[0] == 255 && d.sample(22, 5, true).g < 0.01f && d.sample(2, 5, true).g < 0.01f,
              "a moved mask leaves white behind and the layer stays");
        d.undo();
        d.canvasSize(50, 30, 0, 1);
        CHECK(d.layer(1).mask && d.layer(1).mask->size() == std::size_t(50 * 30 * 4), "the mask grows with the canvas");
        d.undo();
        d.resize(20, 15);
        CHECK(d.layer(1).mask->size() == std::size_t(20 * 15 * 4) && d.sample(2, 2, true).g < 0.01f &&
              d.sample(17, 2, true).g > 0.99f, "and scales with the picture");
        d.undo();
        d.maskToSelection(SelOp::Replace);
        CHECK(d.selAt(5 * 40 + 5) == 255 && d.selAt(5 * 40 + 19) == 255 && d.selAt(5 * 40 + 20) == 0 && d.selAt(5 * 40 + 35) == 0,
              "the mask as a selection");
        d.deselect();
        d.deleteMask(true);
        CHECK(!d.layer(1).mask && at(d, 1, 30, 5)[3] == 0 && at(d, 1, 5, 5)[3] == 255 && !d.editingMask(),
              "applying bakes the mask into the alpha");
        d.undo();
        CHECK(d.layer(1).mask != nullptr, "undo brings the mask back");
    }

    // --- Layer effects ----------------------------------------------------------------------
    {
        Document d;
        d.create(64, 64, {1, 1, 1, 1});
        d.addLayer("Square");
        d.selectRect({20, 20, 40, 40}, SelOp::Replace, false);
        d.fillSelection({0, 0, 1, 1});
        d.deselect();
        LayerStyle st;
        Effect& sh = st.fx[int(Fx::DropShadow)];
        sh = defaultEffect(Fx::DropShadow);
        sh.opacity = 1.0f; sh.size = 0.0f;            // a hard shadow 3 right, 4 down
        d.setStyle(1, st);
        CHECK(d.undoLabel() == "Layer style", "a style is one undo step");
        CHECK(d.sample(41, 42, true).r < 0.02f && d.sample(30, 30, true).b > 0.99f && d.sample(10, 10, true).r > 0.99f,
              "drop shadow: black down right of the square, the square on top, nothing far away");
        Effect& sk = st.fx[int(Fx::Stroke)];
        sk = defaultEffect(Fx::Stroke);
        sk.color = {1, 0, 0, 1}; sk.size = 3;
        d.setStyle(1, st);
        CHECK(d.sample(18, 30, true).r > 0.95f && d.sample(18, 30, true).g < 0.05f, "stroke: red outside the edge");
        CHECK(d.sample(15, 30, true).g > 0.99f && d.sample(22, 30, true).b > 0.99f, "and only 3 px of it");
        Effect& co = st.fx[int(Fx::ColorOverlay)];
        co = defaultEffect(Fx::ColorOverlay);
        co.color = {0, 1, 0, 1};
        d.setStyle(1, st);
        d.setFill(1, 0.0f);
        CHECK(d.sample(30, 30, true).g > 0.99f && d.sample(30, 30, true).b < 0.01f,
              "colour overlay paints the shape even at fill 0");
        d.setFill(1, 1.0f);
        co.on = false;
        Effect& bv = st.fx[int(Fx::Bevel)];
        bv = defaultEffect(Fx::Bevel);
        bv.size = 6;
        Effect& is = st.fx[int(Fx::InnerShadow)];
        is = defaultEffect(Fx::InnerShadow);
        d.setStyle(1, st);
        const Color top = d.sample(30, 21, true), bottom = d.sample(30, 38, true);
        CHECK(top.r + top.g > bottom.r + bottom.g + 0.3f, "bevel: the edge toward the light is lighter (%.2f vs %.2f)",
              top.r + top.g, bottom.r + bottom.g);
        // The effect maps are redone only round what a stroke changed: the result
        // must be what a fresh document makes of the same layers.
        Brush br; br.radius = 4; br.hardness = 0.6f; br.opacity = 1;
        Stroke s;
        s.begin(d, PaintMode::Paint, {1, 1, 0, 1}, br);
        s.to(46, 8); s.to(52, 30); s.to(45, 55);
        s.end();
        (void)d.flattened();
        s.begin(d, PaintMode::Erase, {0, 0, 0, 1}, br);
        s.to(30, 20); s.to(30, 40);
        s.end();
        const Pixels inc = d.flattened();
        std::string err;
        const std::string psd = (out / "fx.psd").string();
        CHECK(d.save(psd, err), "save fx psd: %s", err.c_str());
        Document e;
        CHECK(e.load(psd, err), "load fx psd: %s", err.c_str());
        CHECK(e.layerCount() == 2 && e.layer(1).style == d.layer(1).style, "the style survives the PSD");
        const int dd = diff(inc, e.flattened());
        CHECK(dd <= 1, "maps updated in place match maps made afresh (max diff %d)", dd);
        stbi_write_png((out / "fx-square.png").string().c_str(), 64, 64, 4, inc.data(), 64 * 4);

        // Something to look at: text with a style.
        const auto& fonts = systemFonts();
        std::string font;
        for (const auto& f : fonts) if (f.name == "Arial Black" || (font.empty() && f.name == "Arial")) font = f.path;
        if (font.empty() && !fonts.empty()) font = fonts[0].path;
        Pixels t; int tw = 0, th = 0;
        if (renderText(font, "fitzel", 120, {0.95f, 0.6f, 0.15f, 1}, t, tw, th)) {
            const int W = tw + 80, H = th + 60;
            for (int k = 0; k < 2; ++k) {
                Document p;
                p.create(W, H, {0.55f, 0.62f, 0.7f, 1});
                p.checkpoint("Text");
                p.insertLayer("fitzel", t, tw, th, 40, 30);
                LayerStyle ts;
                if (k == 0) {
                    ts.fx[int(Fx::DropShadow)] = defaultEffect(Fx::DropShadow);
                    ts.fx[int(Fx::DropShadow)].distance = 8; ts.fx[int(Fx::DropShadow)].size = 10;
                    ts.fx[int(Fx::Stroke)] = defaultEffect(Fx::Stroke);
                    ts.fx[int(Fx::Stroke)].color = {1, 1, 1, 1}; ts.fx[int(Fx::Stroke)].size = 4;
                    ts.fx[int(Fx::GradientOverlay)] = defaultEffect(Fx::GradientOverlay);
                    ts.fx[int(Fx::GradientOverlay)].color = {0.85f, 0.25f, 0.05f, 1};
                    ts.fx[int(Fx::GradientOverlay)].color2 = {1, 0.85f, 0.2f, 1};
                    ts.fx[int(Fx::GradientOverlay)].blend = Blend::Normal;
                } else {
                    ts.fx[int(Fx::Bevel)] = defaultEffect(Fx::Bevel);
                    ts.fx[int(Fx::Bevel)].size = 9;
                    ts.fx[int(Fx::InnerGlow)] = defaultEffect(Fx::InnerGlow);
                    ts.fx[int(Fx::OuterGlow)] = defaultEffect(Fx::OuterGlow);
                    ts.fx[int(Fx::OuterGlow)].size = 14;
                    ts.fx[int(Fx::InnerShadow)] = defaultEffect(Fx::InnerShadow);
                }
                p.setStyle(1, ts);
                const Pixels f = p.flattened();
                stbi_write_png((out / (k == 0 ? "fx-text1.png" : "fx-text2.png")).string().c_str(), W, H, 4, f.data(), W * 4);
            }
        }
    }

    // --- Effects on a big canvas: a stroke redoes them only where it went ---------------------
    {
        Document d;
        d.create(2048, 2048, {1, 1, 1, 1});
        d.addLayer("Shape");
        d.selectRect({300, 300, 1700, 1700}, SelOp::Replace, true);
        d.fillSelection({0.2f, 0.4f, 0.8f, 1});
        d.deselect();
        LayerStyle st;
        for (Fx f : {Fx::DropShadow, Fx::Stroke, Fx::Bevel, Fx::OuterGlow}) st.fx[int(f)] = defaultEffect(f);
        st.fx[int(Fx::DropShadow)].size = 20;
        st.fx[int(Fx::Bevel)].size = 12;
        d.setStyle(1, st);
        std::vector<std::uint8_t> buf(std::size_t(2048) * 2048 * 4);
        auto ms = [](auto t0) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
        auto t0 = std::chrono::steady_clock::now();
        d.composite({0, 0, 2048, 2048}, buf.data());
        const double full = ms(t0);
        (void)d.takeDirty();   // that was all of it
        Brush br; br.radius = 12; br.hardness = 0.8f;
        Stroke s;
        s.begin(d, PaintMode::Paint, {0, 0, 0, 1}, br);
        double worst = 0.0;
        for (int k = 0; k < 20; ++k) {
            s.to(1650.0f + k * 4.0f, 900.0f + k * 3.0f);   // across the edge, where the effects are
            const Rect r = d.takeDirty();
            t0 = std::chrono::steady_clock::now();
            d.composite(r, buf.data());
            worst = std::max(worst, ms(t0));
        }
        s.end();
        std::printf("[imagecheck] 2048^2, four effects: first composite %.0f ms, per brush dab %.1f ms at worst\n", full, worst);
        CHECK(worst < full * 0.5, "a dab redoes the effects round it, not across the canvas (%.1f vs %.0f ms)", worst, full);
    }

    // --- Select > Color range ---------------------------------------------------------------
    {
        Document d;
        d.create(60, 20, {0, 0, 0, 1});
        d.selectRect({0, 0, 20, 20}, SelOp::Replace, false);
        d.fillSelection({1, 0, 0, 1});
        d.selectRect({20, 0, 40, 20}, SelOp::Replace, false);
        d.fillSelection({0.9f, 0.1f, 0.1f, 1});
        d.selectRect({40, 0, 60, 20}, SelOp::Replace, false);
        d.fillSelection({0.1f, 0.2f, 0.9f, 1});
        d.deselect();
        auto sel = [&](int x) { return d.selAt(std::size_t(10) * 60 + std::size_t(x)); };
        ColorRange cr;
        cr.add = {{1, 0, 0, 1}};
        d.selectColorRange(cr, SelOp::Replace);
        CHECK(d.undoLabel() == "Color range", "color range is one step");
        CHECK(sel(10) == 255 && sel(30) > 200 && sel(50) == 0, "fuzziness 40: both reds, not the blue (%d %d %d)", sel(10), sel(30), sel(50));
        cr.fuzziness = 5;
        d.selectColorRange(cr, SelOp::Replace);
        CHECK(sel(10) == 255 && sel(30) == 0, "fuzziness 5: only the picked red (%d)", sel(30));
        cr.fuzziness = 20;
        cr.sub = {{0.9f, 0.1f, 0.1f, 1}};
        d.selectColorRange(cr, SelOp::Replace);
        CHECK(sel(30) == 0 && sel(10) > 0, "a colour taken away leaves (%d %d)", sel(10), sel(30));
        cr = {};
        cr.kind = Range::Blues;
        d.selectColorRange(cr, SelOp::Replace);
        CHECK(sel(50) > 200 && sel(10) == 0, "Blues: the blue (%d)", sel(50));
        cr.kind = Range::Reds;
        cr.invert = true;
        d.selectColorRange(cr, SelOp::Replace);
        CHECK(sel(50) > 200 && sel(10) < 30, "Reds inverted: everything but the reds");
        // The dialog's preview: recomputed against the selection it began with.
        d.selectRect({50, 0, 60, 20}, SelOp::Replace, false);
        d.beginEdit("Color range");
        cr = {};
        cr.add = {{1, 0, 0, 1}};
        d.selectColorRange(cr, SelOp::Add);
        cr.fuzziness = 5;
        d.selectColorRange(cr, SelOp::Add);
        CHECK(sel(10) == 255 && sel(30) == 0 && sel(55) == 255, "the preview adds to the old selection, not to itself");
        d.cancelEdit();
        CHECK(sel(10) == 0 && sel(55) == 255, "cancel puts the old selection back");
        const Mask m = colorRangeMask(d.flattened(), 60, 20, cr);
        CHECK(m[10] == 255 && m[50] == 0, "colorRangeMask on its own");
    }

    // --- Photoshop files keep their layers -------------------------------------------------
    {
        Document d;
        d.create(33, 21, {0.1f, 0.6f, 0.3f, 1});
        d.addLayer("Über");
        d.selectRect({4, 4, 20, 12}, SelOp::Replace, false);
        d.fillSelection({1, 0.5f, 0, 0.8f});
        d.deselect();
        d.setBlend(1, Blend::Multiply);
        d.setOpacity(1, 0.5f);
        d.addLayer("hidden");
        d.fillSelection({0, 0, 1, 1});
        d.setVisible(2, false);
        d.setLockAlpha(2, true);
        d.setActive(1);
        d.selectRect({0, 0, 10, 21}, SelOp::Replace, false);
        d.addMask(MaskInit::HideSelection);
        d.setMaskOn(1, false);
        d.setFill(1, 0.4f);
        std::string err;
        const std::string psd = (out / "layers.psd").string();
        CHECK(d.save(psd, err), "save psd: %s", err.c_str());
        Document e;
        CHECK(e.load(psd, err), "load psd: %s", err.c_str());
        CHECK(e.layerCount() == 3 && e.width() == 33 && e.height() == 21, "three layers come back (%d)", e.layerCount());
        if (e.layerCount() == 3) {
            CHECK(e.layer(1).name == "Über" && e.layer(1).blend == Blend::Multiply && std::fabs(e.layer(1).opacity - 0.5f) < 0.01f,
                  "name, blend and opacity survive (%s)", e.layer(1).name.c_str());
            CHECK(!e.layer(2).visible && e.layer(2).lockAlpha, "hidden and locked survive");
            CHECK(e.layer(1).mask && !e.layer(1).maskOn && diff(*e.layer(1).mask, *d.layer(1).mask) == 0,
                  "the layer mask survives, switched off as it was");
            CHECK(std::fabs(e.layer(1).fill - 0.4f) < 0.01f && !e.layer(0).mask, "fill survives (%.2f)", e.layer(1).fill);
            int worst = 0;
            for (int i = 0; i < 3; ++i) worst = std::max(worst, diff(e.pixels(i), d.pixels(i)));
            CHECK(worst == 0, "layer pixels are exact (max diff %d)", worst);
        }
        // What other programs (and the engine's texture loader) read: the merged picture.
        std::vector<unsigned char> bytes;
        {
            std::FILE* f = std::fopen(psd.c_str(), "rb");
            if (f) { int c; while ((c = std::fgetc(f)) != EOF) bytes.push_back(std::uint8_t(c)); std::fclose(f); }
        }
        PsdLayers pl;
        CHECK(readPsd(bytes, pl, err) && pl.layers.size() == 3, "readPsd on the bytes");
    }

    // --- AVIF: lossy and lossless round trips, alpha, and how the file says to lay it -------
#if FITZEL_AVIF
    {
        CHECK(avifAvailable() && isImageFile("a/b/Photo.AVIF"), "the editor reads .avif");
        // Four flat quarters, a soft gradient and a see-through band.
        Document d;
        d.create(96, 64, {1, 1, 1, 1});
        {
            std::uint8_t* p = d.pixelsMut(0);
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 96; ++x) {
                    std::uint8_t* q = p + (std::size_t(y) * 96 + x) * 4;
                    const bool r = x < 48, b = y < 32;
                    q[0] = r ? 200 : 30; q[1] = std::uint8_t(x * 2 + y); q[2] = b ? 220 : 40;
                    q[3] = y >= 40 && y < 50 ? std::uint8_t(60 + x) : 255;
                }
        }
        std::string err;
        const std::string lossy = (out / "round.avif").string(), exact = (out / "round_lossless.avif").string();
        const auto t0 = std::chrono::steady_clock::now();
        CHECK(d.save(lossy, err), "save avif: %s", err.c_str());
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CHECK(!d.modified() && d.path() == fs::path(lossy).generic_string(), "a saved avif is the document's file");
        Document e;
        CHECK(e.load(lossy, err), "load avif: %s", err.c_str());
        CHECK(e.width() == 96 && e.height() == 64, "avif keeps its size (%dx%d)", e.width(), e.height());
        double sum = 0;
        int worst = 0;
        if (e.width() == 96 && e.height() == 64) {
            const Pixels &a = d.pixels(0), &b = e.pixels(0);
            for (std::size_t i = 0; i < a.size(); ++i) {
                const int dd = std::abs(int(a[i]) - int(b[i]));
                sum += dd; worst = std::max(worst, dd);
            }
            sum /= double(a.size());
        }
        std::printf("[imagecheck] avif q%d: %.1f ms, %ju bytes, mean diff %.2f, max %d\n", Document::kAvifQuality, ms,
                    std::uintmax_t(fs::file_size(lossy)), sum, worst);
        CHECK(sum < 1.5 && worst < 48, "quality %d stays close (mean %.2f, max %d)", Document::kAvifQuality, sum, worst);
        CHECK(at(e, 0, 10, 45)[3] < 120 && at(e, 0, 10, 10)[3] == 255, "alpha comes back (%d, %d)",
              at(e, 0, 10, 45)[3], at(e, 0, 10, 10)[3]);

        CHECK(d.save(exact, err, 92, 100), "save lossless avif: %s", err.c_str());
        CHECK(e.load(exact, err) && diff(e.pixels(0), d.pixels(0)) == 0, "quality 100 is lossless (max diff %d)",
              diff(e.pixels(0), d.pixels(0)));
        CHECK(!fs::exists(lossy + ".saving"), "no temp file left behind");

        // An opaque picture writes no alpha plane.
        Document o;
        o.create(32, 32, {0.3f, 0.6f, 0.9f, 1});
        const std::string opaque = (out / "opaque.avif").string();
        CHECK(o.save(opaque, err), "save opaque avif: %s", err.c_str());
        {
            std::vector<unsigned char> bytes;
            std::FILE* f = std::fopen(opaque.c_str(), "rb");
            if (f) { int c; while ((c = std::fgetc(f)) != EOF) bytes.push_back(std::uint8_t(c)); std::fclose(f); }
            avifDecoder* dec = avifDecoderCreate();
            avifImage* im = avifImageCreateEmpty();
            const avifResult r = avifDecoderReadMemory(dec, im, bytes.data(), bytes.size());
            CHECK(r == AVIF_RESULT_OK && !im->alphaPlane && im->yuvFormat == AVIF_PIXEL_FORMAT_YUV444,
                  "opaque: no alpha plane, 4:4:4 (%s)", avifResultToString(r));
            avifImageDestroy(im);
            avifDecoderDestroy(dec);
        }

        // Rotation, mirror and crop as the file asks: a 40x20 picture, red in the
        // top-left corner, green in the top-right, blue in the bottom-left.
        Pixels src(std::size_t(40) * 20 * 4, 128);
        auto put = [&](int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i) {
                    std::uint8_t* q = &src[(std::size_t(y + j) * 40 + x + i) * 4];
                    q[0] = r; q[1] = g; q[2] = b; q[3] = 255;
                }
        };
        for (std::size_t i = 3; i < src.size(); i += 4) src[i] = 255;
        put(0, 0, 255, 0, 0); put(36, 0, 0, 255, 0); put(0, 16, 0, 0, 255);
        auto writeWith = [&](const std::string& path, int flags, int angle, int axis, avifCropRect cropTo) {
            avifImage* im = avifImageCreate(40, 20, 8, AVIF_PIXEL_FORMAT_YUV444);
            im->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_IDENTITY;
            avifRGBImage rgb;
            avifRGBImageSetDefaults(&rgb, im);
            rgb.pixels = src.data();
            rgb.rowBytes = 40 * 4;
            rgb.ignoreAlpha = AVIF_TRUE;
            bool ok = avifImageRGBToYUV(im, &rgb) == AVIF_RESULT_OK;
            im->transformFlags = flags;
            im->irot.angle = std::uint8_t(angle);
            im->imir.axis = std::uint8_t(axis);
            avifDiagnostics diag;
            if (flags & AVIF_TRANSFORM_CLAP) ok = ok && avifCleanApertureBoxFromCropRect(&im->clap, &cropTo, 40, 20, &diag);
            avifEncoder* enc = avifEncoderCreate();
            enc->quality = AVIF_QUALITY_LOSSLESS;
            avifRWData data = AVIF_DATA_EMPTY;
            ok = ok && avifEncoderWrite(enc, im, &data) == AVIF_RESULT_OK;
            if (ok) {
                std::FILE* f = std::fopen(path.c_str(), "wb");
                ok = f && std::fwrite(data.data, 1, data.size, f) == data.size;
                if (f) std::fclose(f);
            }
            avifRWDataFree(&data);
            avifEncoderDestroy(enc);
            avifImageDestroy(im);
            return ok;
        };
        auto colour = [](const Document& doc, int x, int y) {
            const std::uint8_t* q = at(doc, 0, x, y);
            return q[0] > 200 ? 'r' : q[1] > 200 ? 'g' : q[2] > 200 ? 'b' : '.';
        };
        const std::string turned = (out / "turned.avif").string();
        // A quarter turn anticlockwise: green goes to the top-left, red to the bottom-left.
        CHECK(writeWith(turned, AVIF_TRANSFORM_IROT, 1, 0, {}), "write an irot avif");
        CHECK(e.load(turned, err) && e.width() == 20 && e.height() == 40 && colour(e, 1, 1) == 'g' &&
              colour(e, 1, 38) == 'r' && colour(e, 18, 38) == 'b',
              "irot 90 turns it anticlockwise (%dx%d: %c %c %c)", e.width(), e.height(), colour(e, 1, 1),
              colour(e, 1, 38), colour(e, 18, 38));
        // Left and right swapped (axis 1): green top-left, red top-right.
        CHECK(writeWith(turned, AVIF_TRANSFORM_IMIR, 0, 1, {}), "write an imir avif");
        CHECK(e.load(turned, err) && e.width() == 40 && colour(e, 1, 1) == 'g' && colour(e, 38, 1) == 'r' &&
              colour(e, 38, 18) == 'b', "imir axis 1 mirrors left-right (%c %c %c)", colour(e, 1, 1), colour(e, 38, 1),
              colour(e, 38, 18));
        // Top and bottom swapped (axis 0): blue top-left, red bottom-left.
        CHECK(writeWith(turned, AVIF_TRANSFORM_IMIR, 0, 0, {}), "write an imir avif");
        CHECK(e.load(turned, err) && colour(e, 1, 1) == 'b' && colour(e, 1, 18) == 'r', "imir axis 0 mirrors top-bottom (%c %c)",
              colour(e, 1, 1), colour(e, 1, 18));
        // The clean aperture first, then the turn: the left 20 columns, then a quarter turn.
        CHECK(writeWith(turned, AVIF_TRANSFORM_CLAP | AVIF_TRANSFORM_IROT, 1, 0, {0, 0, 20, 20}), "write a clap+irot avif");
        CHECK(e.load(turned, err) && e.width() == 20 && e.height() == 20 && colour(e, 1, 18) == 'r' &&
              colour(e, 18, 18) == 'b' && colour(e, 1, 1) == '.',
              "crop, then turn (%dx%d: %c %c %c)", e.width(), e.height(), colour(e, 1, 18), colour(e, 18, 18), colour(e, 1, 1));

        // Not an AVIF: refused with a reason, the open picture untouched.
        const std::string junk = (out / "junk.avif").string();
        { std::FILE* f = std::fopen(junk.c_str(), "wb"); if (f) { std::fputs("not a picture at all", f); std::fclose(f); } }
        err.clear();
        CHECK(!e.load(junk, err) && !err.empty() && e.width() == 20, "a broken avif is refused (%s)", err.c_str());
    }
#else
    std::printf("[imagecheck] built without AVIF -- skipped\n");
    CHECK(!isImageFile("x.avif"), "without libavif .avif is not offered");
#endif

    // --- Trace to SVG: outlines where they are, corners kept, holes as holes --------------
    {
        auto loopArea = [](const svg::Subpath& sp) {
            const std::vector<glm::dvec2> p = svg::flatten(sp, 0.02);
            double a = 0.0;
            for (std::size_t i = 0; i < p.size(); ++i) {
                const glm::dvec2 &u = p[i], &v = p[(i + 1) % p.size()];
                a += u.x * v.y - v.x * u.y;
            }
            return 0.5 * a;
        };
        // A black plate 120 x 90 with a round hole of radius 25, on white, hard-edged.
        const int W = 200, H = 150;
        Pixels px(std::size_t(W) * H * 4, 255);
        for (int y = 30; y < 120; ++y)
            for (int x = 40; x < 160; ++x) {
                const double dx = x + 0.5 - 100.0, dy = y + 0.5 - 75.0;
                if (dx * dx + dy * dy < 625.0) continue;
                std::uint8_t* q = &px[(std::size_t(y) * W + x) * 4];
                q[0] = q[1] = q[2] = 0;
            }
        // Two specks of 2 x 2 pixels.
        for (int y = 5; y < 7; ++y)
            for (int x = 5; x < 7; ++x) {
                px[(std::size_t(y) * W + x) * 4 + 0] = 0;
                px[(std::size_t(y) * W + x) * 4 + 1] = 0;
                px[(std::size_t(y) * W + x) * 4 + 2] = 0;
                px[(std::size_t(y + 130) * W + x + 180) * 4 + 0] = 0;
                px[(std::size_t(y + 130) * W + x + 180) * 4 + 1] = 0;
                px[(std::size_t(y + 130) * W + x + 180) * 4 + 2] = 0;
            }
        imgtrace::Options o;
        const auto t0 = std::chrono::steady_clock::now();
        const imgtrace::Result r = imgtrace::trace(px.data(), W, H, o);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CHECK(r.outlines == 2 && r.drawing.shapes.size() == 1 && r.drawing.shapes[0].evenOdd,
              "plate with a hole: two outlines, one even-odd shape, specks gone (%d)", r.outlines);
        if (r.outlines == 2) {
            const auto& subs = r.drawing.shapes[0].subs;
            const double a0 = std::fabs(loopArea(subs[0])), a1 = std::fabs(loopArea(subs[1]));
            const svg::Subpath& outer = a0 > a1 ? subs[0] : subs[1];
            const svg::Subpath& hole  = a0 > a1 ? subs[1] : subs[0];
            const double filled = std::max(a0, a1) - std::min(a0, a1);
            // What was drawn: 120 x 90 less a circle of 25 (the pixels' staircase is
            // half a pixel either side of it).
            const double want = 120.0 * 90.0 - 3.14159265358979 * 625.0;
            CHECK(std::fabs(filled - want) < 0.006 * want, "the outlines enclose the plate less its hole (%.1f of %.1f px2)",
                  filled, want);
            bool straight = outer.segs.size() == 4;
            double cornerOff = 0.0;
            const glm::dvec2 wantCorner[4] = {{40, 30}, {160, 30}, {160, 120}, {40, 120}};
            for (const svg::Seg& s : outer.segs) {
                straight = straight && !s.cubic;
                double nearest = 1e9;
                for (const glm::dvec2& c : wantCorner) nearest = std::min(nearest, glm::length(s.to - c));
                cornerOff = std::max(cornerOff, nearest);
            }
            CHECK(straight && cornerOff < 0.01, "the plate's outline is four straight sides, square corners (%zu pieces, off %.3f px)",
                  outer.segs.size(), cornerOff);
            double worst = 0.0;
            for (const glm::dvec2& p : svg::flatten(hole, 0.02))
                worst = std::max(worst, std::fabs(glm::length(p - glm::dvec2(100.0, 75.0)) - 25.0));
            CHECK(worst < 0.75 && hole.segs.size() <= 16, "the hole is a circle of radius 25 (off by %.2f px at most, %zu curves)",
                  worst, hole.segs.size());
        }
        std::printf("[imagecheck] trace %dx%d: %.1f ms, %d outlines, %d pieces\n", W, H, ms, r.outlines, r.pieces);
        imgtrace::Options keep = o;
        keep.speckle = 0.0f;
        CHECK(imgtrace::trace(px.data(), W, H, keep).outlines == 4, "with Ignore specks at 0 the specks are outlines too");
        // The same picture inverted, read as light on dark.
        Pixels inv = px;
        for (std::size_t i = 0; i < inv.size(); i += 4)
            for (int c = 0; c < 3; ++c) inv[i + std::size_t(c)] = std::uint8_t(255 - inv[i + std::size_t(c)]);
        imgtrace::Options light = o;
        light.source = imgtrace::Source::Light;
        CHECK(imgtrace::trace(inv.data(), W, H, light).outlines == 2, "white on black, traced as Light: the same two");

        // An anti-aliased disc on transparency: the edge lands a fraction of a pixel in, where it is.
        const int S = 128;
        const double cx = 64.7, cy = 64.2, rad = 30.3;
        Pixels disc(std::size_t(S) * S * 4, 0);
        for (int y = 0; y < S; ++y)
            for (int x = 0; x < S; ++x) {
                int in = 0;
                for (int sy = 0; sy < 8; ++sy)
                    for (int sx = 0; sx < 8; ++sx) {
                        const double dx = x + (sx + 0.5) / 8.0 - cx, dy = y + (sy + 0.5) / 8.0 - cy;
                        in += dx * dx + dy * dy < rad * rad;
                    }
                disc[(std::size_t(y) * S + x) * 4 + 3] = std::uint8_t(std::lround(in * 255.0 / 64.0));
            }
        imgtrace::Options alpha;
        alpha.source = imgtrace::Source::Alpha;
        alpha.smooth = 0.2f;   // follow it closely: the point here is where the outline is
        const imgtrace::Result d = imgtrace::trace(disc.data(), S, S, alpha);
        double worstR = 0.0;
        if (d.outlines == 1)
            for (const glm::dvec2& p : svg::flatten(d.drawing.shapes[0].subs[0], 0.02))
                worstR = std::max(worstR, std::fabs(glm::length(p - glm::dvec2(cx, cy)) - rad));
        CHECK(d.outlines == 1 && worstR < 0.25, "an anti-aliased disc: one outline, its radius to a quarter pixel (off %.3f)", worstR);

        // What is written reads back the same.
        const std::string text = svg::write(r.drawing);
        svg::Drawing back;
        std::string err;
        CHECK(svg::parse(text, back, err) && back.shapes.size() == 1 && back.shapes[0].evenOdd &&
                  back.shapes[0].subs.size() == r.drawing.shapes[0].subs.size() && back.size == r.drawing.size,
              "the SVG reads back: one even-odd shape, its outlines, its canvas (%s)", err.c_str());
        if (back.shapes.size() == 1 && r.outlines == 2) {
            double da = 0.0;
            for (std::size_t i = 0; i < 2; ++i)
                da = std::max(da, std::fabs(loopArea(back.shapes[0].subs[i]) - loopArea(r.drawing.shapes[0].subs[i])));
            CHECK(da < 1.0, "...with the same areas (off %.3f px2)", da);
        }
        CHECK(svg::save((out / "traced.svg").string(), r.drawing, err), "save the SVG: %s", err.c_str());

        // Something big: 2048^2 of rings, for the time it takes.
        const int B = 2048;
        Pixels big(std::size_t(B) * B * 4, 255);
        for (int y = 0; y < B; ++y)
            for (int x = 0; x < B; ++x) {
                const double dx = (x % 256) - 128.0, dy = (y % 256) - 128.0, rr = std::sqrt(dx * dx + dy * dy);
                if (rr < 100.0 && rr > 60.0) {
                    std::uint8_t* q = &big[(std::size_t(y) * B + x) * 4];
                    q[0] = q[1] = q[2] = 0;
                }
            }
        const auto t1 = std::chrono::steady_clock::now();
        const imgtrace::Result bigR = imgtrace::trace(big.data(), B, B, o);
        const double bms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        std::printf("[imagecheck] trace 2048^2, 64 rings: %.0f ms, %d outlines, %d pieces\n", bms, bigR.outlines, bigR.pieces);
        CHECK(bigR.outlines == 128, "64 rings: 128 outlines (%d)", bigR.outlines);
    }

    std::printf(g_fail ? "[imagecheck] %d FAILED\n" : "[imagecheck] all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
