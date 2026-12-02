#pragma once

#include <cstddef>
#include <vector>

#include <glm/glm.hpp>

#include <fitzel/world/Usd.hpp>

class Document;
class ModelLibrary;

// What is selected -- or the whole scene -- as USD, for Blender, Houdini,
// Omniverse, Reality Composer and the AR viewers (fitzel::usd::writeUsd writes
// it as .usda, .usdc or .usdz).
//
// Unlike a 3MF, which is one welded surface for a printer, this keeps what the
// scene is made of: every object an Xform with its transform relative to its
// parent, the hierarchy as in the Hierarchy panel, each object's surface in its
// own space -- an imported model as it is drawn, a modelled mesh through its
// modifiers, a solid as its shape -- with normals and UVs, and every material
// as a UsdPreviewSurface with its maps: colour (its alpha the cut-out),
// normal, emission and the occlusion-roughness-metalness map. Metres, Y up, as
// in the scene. Editor only: models and maps are read back from the GPU.
namespace exportusd {

struct Result {
    fitzel::usd::ExportScene scene;
    int         objects   = 0;     // with a surface
    std::size_t triangles = 0;
    int         skipped   = 0;     // objects whose surface could not be read
    glm::dvec3  lo{0.0}, hi{0.0};  // world bounds of every surface

    bool empty() const { return objects == 0; }
};

// The root objects of the scene, for "Export Scene".
std::vector<int> everything(const Document& doc);

// The objects `selected` names, each with what hangs below it. Render thread
// only (GPU read-backs).
Result gather(const Document& doc, ModelLibrary& models, const std::vector<int>& selected);

// Move the whole so it stands on the origin: centred in X and Z, its lowest
// point at Y 0 -- where an AR viewer or a DCC's import puts the thing it opens.
void toOrigin(Result& r);

} // namespace exportusd
