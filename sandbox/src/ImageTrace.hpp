#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "Svg.hpp"

// A picture traced into a vector drawing (ImageTrace.cpp): the Image editor's
// Image > Trace to SVG, and what the Procedural window's SVG node then turns
// into curves and solids.
//
// The picture is read as a field -- how dark, how light or how opaque each
// pixel is -- and the outline is where that field crosses the threshold,
// between pixel centres (marching squares). An anti-aliased edge therefore
// lands where it really is, a fraction of a pixel in, instead of on the
// staircase of whole pixels. Specks below a size go, then each outline is cut
// at its corners and the runs between them are fitted with cubic Beziers
// (Schneider's least-squares fit, split until within the tolerance). Out comes
// one black shape, even-odd, every outline a closed subpath: holes are holes.
//
// Pixels, y down, (0, 0) the top-left corner of the top-left pixel. Pure.
namespace imgtrace {

enum class Source { Dark, Light, Alpha };

struct Options {
    Source source    = Source::Dark;   // what counts as the shape
    float  threshold = 0.5f;           // 0..1: how much of it makes a pixel inside
    float  speckle   = 16.0f;          // outlines enclosing less than this (px^2) go
    float  smooth    = 1.0f;           // px: how far a curve may stray from the outline
    float  corner    = 60.0f;          // degrees: a turn sharper than this stays a corner
};

struct Result {
    svg::Drawing drawing;    // w x h canvas, one shape
    int outlines = 0;        // closed subpaths
    int pieces   = 0;        // lines and cubics in them
    // The outlines as points (px), for drawing over the picture.
    std::vector<std::vector<glm::vec2>> preview;
};

Result trace(const std::uint8_t* rgba, int w, int h, const Options& o);

} // namespace imgtrace
