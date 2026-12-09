// AVIF pictures for the Image editor (ImageDoc.hpp), through libavif and libaom.
//
// Read: the file's picture (a sequence's first frame), any bit depth and chroma
// layout, with its alpha, as 8-bit RGBA, laid the way the file says to show it --
// the clean-aperture crop, then the rotation, then the mirror, HEIF's order;
// libavif leaves all three to the caller. The colour numbers are taken as they
// are: an HDR or wide-gamut AVIF is not converted to sRGB.
// Written: 8-bit 4:4:4 -- no halved chroma, textures have hard colour edges --
// sRGB, full range, an alpha plane only when something is see-through. Quality
// 100 is lossless (the identity matrix, so RGB survives exactly). libaom at
// speed 6 on every core.
//
// A build without libavif (FITZEL_AVIF unset, cmake/Dependencies.cmake) keeps
// the functions and says no.
#include "ImageDoc.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <thread>

#if FITZEL_AVIF
#include <avif/avif.h>
#endif

namespace img {

#if FITZEL_AVIF

namespace {

int threads() { return std::max(1, int(std::thread::hardware_concurrency())); }

std::string why(avifResult r, const avifDiagnostics& d) {
    std::string s = avifResultToString(r);
    if (d.error[0]) s += std::string(": ") + d.error;
    return s;
}

void crop(Pixels& px, int& w, int& h, int x0, int y0, int cw, int ch) {
    Pixels out(std::size_t(cw) * ch * 4);
    for (int y = 0; y < ch; ++y)
        std::memcpy(&out[std::size_t(y) * cw * 4], &px[(std::size_t(y0 + y) * w + x0) * 4], std::size_t(cw) * 4);
    px = std::move(out);
    w = cw; h = ch;
}

// A quarter turn anticlockwise: the top-right corner becomes the top-left.
void turnLeft(Pixels& px, int& w, int& h) {
    Pixels out(px.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            std::memcpy(&out[(std::size_t(w - 1 - x) * h + y) * 4], &px[(std::size_t(y) * w + x) * 4], 4);
    px = std::move(out);
    std::swap(w, h);
}

void flipRows(Pixels& px, int w, int h) {
    const std::size_t row = std::size_t(w) * 4;
    for (int y = 0; y < h / 2; ++y)
        std::swap_ranges(px.begin() + std::ptrdiff_t(y * row), px.begin() + std::ptrdiff_t((y + 1) * row),
                         px.begin() + std::ptrdiff_t((h - 1 - y) * row));
}

void flipColumns(Pixels& px, int w, int h) {
    for (int y = 0; y < h; ++y)
        for (int a = 0, b = w - 1; a < b; ++a, --b)
            std::swap_ranges(&px[(std::size_t(y) * w + a) * 4], &px[(std::size_t(y) * w + a) * 4 + 4],
                             &px[(std::size_t(y) * w + b) * 4]);
}

} // namespace

bool avifAvailable() { return true; }

bool readAvif(const std::vector<unsigned char>& bytes, int& w, int& h, Pixels& out, std::string& err) {
    std::unique_ptr<avifDecoder, decltype(&avifDecoderDestroy)> dec(avifDecoderCreate(), avifDecoderDestroy);
    if (!dec) { err = "Out of memory"; return false; }
    dec->maxThreads = threads();
    // Files in the wild bend the rules (no pixi, a clap off by a pixel); show them anyway.
    dec->strictFlags = AVIF_STRICT_DISABLED;
    dec->ignoreExif = AVIF_TRUE;
    dec->ignoreXMP = AVIF_TRUE;
    avifResult r = avifDecoderSetIOMemory(dec.get(), bytes.data(), bytes.size());
    if (r == AVIF_RESULT_OK) r = avifDecoderParse(dec.get());
    if (r == AVIF_RESULT_OK) r = avifDecoderNextImage(dec.get());
    if (r != AVIF_RESULT_OK) { err = "Not an AVIF this editor reads (" + why(r, dec->diag) + ")"; return false; }
    const avifImage* im = dec->image;
    w = int(im->width); h = int(im->height);
    out.assign(std::size_t(w) * h * 4, 0);
    avifRGBImage rgb;
    avifRGBImageSetDefaults(&rgb, im);
    rgb.format = AVIF_RGB_FORMAT_RGBA;
    rgb.depth = 8;                      // 10 and 12 bits come down to 8
    rgb.maxThreads = threads();
    rgb.pixels = out.data();
    rgb.rowBytes = std::uint32_t(w) * 4;
    r = avifImageYUVToRGB(im, &rgb);    // no alpha plane: opaque
    if (r != AVIF_RESULT_OK) { err = std::string("Could not convert the AVIF to RGB (") + avifResultToString(r) + ")"; return false; }

    if (im->transformFlags & AVIF_TRANSFORM_CLAP) {
        avifCropRect cr;
        avifDiagnostics diag;
        // A crop that breaks the rules is left out, not the picture.
        if (avifCropRectFromCleanApertureBox(&cr, &im->clap, im->width, im->height, &diag) &&
            cr.width > 0 && cr.height > 0 && (cr.x > 0 || cr.y > 0 || int(cr.width) != w || int(cr.height) != h))
            crop(out, w, h, int(cr.x), int(cr.y), int(cr.width), int(cr.height));
    }
    if (im->transformFlags & AVIF_TRANSFORM_IROT)
        for (int i = 0; i < (im->irot.angle & 3); ++i) turnLeft(out, w, h);
    if (im->transformFlags & AVIF_TRANSFORM_IMIR) {
        if (im->imir.axis == 0) flipRows(out, w, h);      // top and bottom change places
        else                    flipColumns(out, w, h);   // left and right
    }
    return true;
}

bool writeAvif(const Pixels& px, int w, int h, int quality, std::vector<unsigned char>& out, std::string& err) {
    quality = std::clamp(quality, 0, 100);
    const bool lossless = quality == AVIF_QUALITY_LOSSLESS;
    bool opaque = true;
    for (std::size_t i = 3; i < px.size() && opaque; i += 4) opaque = px[i] == 255;

    std::unique_ptr<avifImage, decltype(&avifImageDestroy)> im(
        avifImageCreate(std::uint32_t(w), std::uint32_t(h), 8, AVIF_PIXEL_FORMAT_YUV444), avifImageDestroy);
    if (!im) { err = "Out of memory"; return false; }
    im->colorPrimaries = AVIF_COLOR_PRIMARIES_BT709;
    im->transferCharacteristics = AVIF_TRANSFER_CHARACTERISTICS_SRGB;
    im->matrixCoefficients = lossless ? AVIF_MATRIX_COEFFICIENTS_IDENTITY : AVIF_MATRIX_COEFFICIENTS_BT601;
    im->yuvRange = AVIF_RANGE_FULL;
    avifRGBImage rgb;
    avifRGBImageSetDefaults(&rgb, im.get());
    rgb.format = AVIF_RGB_FORMAT_RGBA;
    rgb.depth = 8;
    rgb.ignoreAlpha = opaque ? AVIF_TRUE : AVIF_FALSE;   // no alpha plane for nothing
    rgb.pixels = const_cast<std::uint8_t*>(px.data());
    rgb.rowBytes = std::uint32_t(w) * 4;
    avifResult r = avifImageRGBToYUV(im.get(), &rgb);
    if (r != AVIF_RESULT_OK) { err = std::string("Could not convert the picture to YUV (") + avifResultToString(r) + ")"; return false; }

    std::unique_ptr<avifEncoder, decltype(&avifEncoderDestroy)> enc(avifEncoderCreate(), avifEncoderDestroy);
    if (!enc) { err = "Out of memory"; return false; }
    enc->maxThreads = threads();
    enc->speed = 6;
    enc->quality = quality;
    enc->qualityAlpha = quality;
    enc->autoTiling = AVIF_TRUE;        // tiles, so a big picture keeps every core busy
    avifRWData data = AVIF_DATA_EMPTY;
    r = avifEncoderWrite(enc.get(), im.get(), &data);
    if (r != AVIF_RESULT_OK) {
        avifRWDataFree(&data);
        err = "Could not encode the AVIF (" + why(r, enc->diag) + ")";
        return false;
    }
    out.assign(data.data, data.data + data.size);
    avifRWDataFree(&data);
    return true;
}

#else

bool avifAvailable() { return false; }

static const char* const kNoAvif = "This build has no AVIF (libavif was left out when it was configured)";

bool readAvif(const std::vector<unsigned char>&, int&, int&, Pixels&, std::string& err) {
    err = kNoAvif;
    return false;
}

bool writeAvif(const Pixels&, int, int, int, std::vector<unsigned char>&, std::string& err) {
    err = kNoAvif;
    return false;
}

#endif

} // namespace img
