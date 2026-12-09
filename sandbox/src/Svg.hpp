#pragma once

#include <string>
#include <vector>

#include <glm/glm.hpp>

// SVG drawings as outlines (Svg.cpp): what the Procedural window's SVG node
// turns into curves and faces, and what the Image editor's Trace to SVG writes.
//
// Read: the shapes a drawing fills or strokes -- path, rect (rounded too),
// circle, ellipse, line, polyline, polygon -- inside any nesting of groups,
// every transform on the way applied, the viewBox kept as the canvas; fill,
// stroke and fill-rule from attributes, style="..." and a <style> sheet's
// element, .class and #id rules; <use> of an element by its id. Arcs and
// quadratics become cubics, so every outline is lines and cubics only.
// Not read: text, embedded images, clip paths, masks, markers, patterns; a
// gradient fill counts as a fill.
// Written: every shape a <path> of lines and cubics.
//
// User units (px), y down as SVG has it. Pure, no GL.
namespace svg {

using DV2 = glm::dvec2;

// From the point before it to `to`: a straight line, or a cubic through c1, c2.
struct Seg {
    DV2  c1{0.0}, c2{0.0}, to{0.0};
    bool cubic = false;
};

struct Subpath {
    DV2              from{0.0};
    std::vector<Seg> segs;
    bool             closed = false;   // ended by Z (a filled shape closes it anyway)
};

struct Shape {
    std::vector<Subpath> subs;
    bool        fill    = true;        // fill is not "none"
    bool        stroke  = false;
    bool        evenOdd = false;       // fill-rule: evenodd, else nonzero
    glm::vec3   color{0.0f};           // the fill (the stroke when unfilled), 0..1
    std::string id;                    // the element's id, "" without one
};

struct Drawing {
    // The canvas: the viewBox, else width x height from 0,0. Size 0 when the
    // file gives neither.
    DV2 origin{0.0}, size{0.0};
    std::vector<Shape> shapes;
};

bool parse(const std::string& text, Drawing& out, std::string& err);
bool load(const std::string& path, Drawing& out, std::string& err);

// The subpath as points, none further than `tol` from the true curve: the
// start first, and a closed one does not repeat it at the end.
std::vector<DV2> flatten(const Subpath& s, double tol);

// The drawing as an SVG file, numbers to `decimals` places.
std::string write(const Drawing& d, int decimals = 2);
// Written beside the target and swapped in.
bool save(const std::string& path, const Drawing& d, std::string& err);

} // namespace svg
