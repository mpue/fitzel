#pragma once

#include <initializer_list>

#include <imgui.h>

// The pictures of the "Parametric design" window (CadPanel.hpp): every tool,
// every choice and every switch in it is a picture with its name and what it
// does in the tooltip -- a word only where the thing has no shape (a number,
// a name the user typed). Painted like picto:: (Pictogram.hpp) and shown on
// its buttons, so the window reads as part of the editor and not as a form
// beside it: the same stroke, the same accent for what is on, the same size.
//
// The pictures follow Fusion 360's where Fusion has one (a pencil on a
// rectangle for a sketch, a ring of arrows round an axis for a revolve, the
// constraint glyphs of its sketches), so a hand that knows Fusion finds them.
namespace cadicon {

enum class Icon {
    // the part (Design: the window's own picture, also on its tab)
    Design, NewPart, Example, Frame,
    // features
    Sketch, Extrude, Revolve, Box, Cylinder, Sphere, Torus, Hole, Shell, Pattern, Mirror,
    // the timeline
    ToStart, StepBack, StepForward, ToEnd, RollHere, Suppress, Unsuppress, EditSketch,
    // how a feature goes into the part
    NewBody, Join, Cut, Intersect, Fillet, Chamfer,
    // which way it goes
    OneWay, Symmetric, TwoWays, Flip,
    // planes
    PlaneXY, PlaneXZ, PlaneYZ, PlaneFace,
    // holes
    HoleSimple, HoleCounterbore, HoleCountersink, Through, DrillPoint,
    // patterns
    PatternLinear, PatternCircular, AllRegions, WholeBody,
    // the view
    ViewIso, ViewTop, ViewFront, ViewRight, ViewBack, ZoomIn, ZoomOut, TurnLeft, TurnRight, Edges,
    Pick, ClearPick,
    // quality
    Draft, Normal, Fine,
    // the sketch
    Finish, Select, Line, Rect, CenterRect, Circle, Arc, Point, SketchFillet, Dimension,
    DimAligned, DimHorizontal, DimVertical, Construction, Section, Fit, Deselect,
    // constraints
    Horizontal, Vertical, Coincident, Parallel, Perpendicular, Equal, Tangent, Concentric,
    OnCurve, Midpoint, Symmetry, Fix, Driving, Driven,
    // lists
    Add, Remove, Visible, Hidden, Export, ExportAll, Variant, Material, Parameters, Bodies,
    Up,
};

// Paint `icon` centred on `c`, fitting a circle of radius `r`.
void draw(ImDrawList* dl, Icon icon, ImVec2 c, float r, ImU32 col);

// The editor's picture button (picto::button) with one of these. `size` 0 is
// the editor's standard; `active` puts it on the accent.
bool button(const char* id, Icon icon, const char* tip, bool enabled = true, bool active = false,
            float size = 0.0f);
// A switch: on sits on the accent; a click flips it. True when it flipped.
bool toggle(const char* id, Icon icon, const char* tip, bool& on, float size = 0.0f);

// A row of pictures where one is chosen (the window's choices: Join / Cut /
// ..., One way / Centred / ...). `tips` in the order of `icons`. True when
// `v` changed.
struct Choice {
    Icon icon;
    const char* tip;
};
bool choice(const char* id, int& v, std::initializer_list<Choice> items, float size = 0.0f);

// A small one, for rows in a list (remove, visible): the frame height.
float small();

} // namespace cadicon
