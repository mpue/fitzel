#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include <fitzel/world/Model.hpp>
#include <fitzel/world/UsdLayer.hpp>

// USD files as models, and models as USD files.
//
// In: a .usd, .usda, .usdc or .usdz opens as a composed stage (UsdLayer.hpp)
// and its meshes come out as ModelData, exactly what the glTF loader gives --
// node transforms baked, the stage's up axis and units turned into Fitzel's
// (Y up, metres), each material's UsdPreviewSurface (or MaterialX standard /
// OpenPBR surface, or Omniverse's OmniPBR) read into base colour, normal,
// emission and the packed occlusion-roughness-metalness map. The geometric
// primitives (Cube, Sphere, Cylinder, Cone, Capsule, Plane) are tessellated and
// point instancers spread their prototypes. A mesh skinned to a UsdSkel
// Skeleton brings the skeleton along, and the SkelAnimations bound to it become
// one clip on the stage's clock -- the same skin and clip the glTF and FBX
// loaders give, so a character plays as theirs do. A skeleton that does not
// move is baked into the points (rest pose, as USD has it).
//
// Out: an ExportScene -- prims with meshes, materials, images -- written as
// .usda (text), .usdc (binary) or .usdz (one package for AR viewers, Blender,
// Omniverse, Reality Composer), textures next to the layer or inside the
// package.
namespace fitzel {

// .usd, .usda, .usdc, .usdz (any case).
bool isUsdPath(const std::string& path);

// The whole stage as one model. Empty on failure, with the reason on stderr.
// With `keepRig` a skinned model keeps its skeleton even when nothing moves it
// (standing in its bind pose, the rest pose on the joints) -- for writing it
// out as a character that is to be given motions (RigGlb.hpp).
ModelData loadUsd(const std::string& path, bool keepRig = false);

// One ModelNode per mesh (or primitive shape, or instance of one), centred on
// its own bounds like loadGltfNodes, so a scene arrives as its parts.
std::vector<ModelNode> loadUsdNodes(const std::string& path);

namespace usd {

// What a stage holds, for the import report and the checks: prims by type,
// meshes and their triangles, materials, and what was skipped and why.
struct StageReport {
    bool        ok = false;
    std::string error;
    std::string upAxis;
    double      metersPerUnit = 0.01;
    int         prims = 0, meshes = 0, shapes = 0, instances = 0, materials = 0, textures = 0;
    std::size_t triangles = 0;
    // The Mesh prims alone (no shapes, nothing an instancer spreads): their
    // triangles and their bounds in Fitzel's space, as OpenUSD would count them.
    std::size_t meshTriangles = 0;
    glm::dvec3  meshLo{1e30}, meshHi{-1e30};
    // UsdSkel: the skeletons something is skinned to, their joints, the skinned
    // gprims, and the clip their animations make (0 s: it only poses them).
    int         skeletons = 0, joints = 0, skinned = 0;
    std::string clip;
    double      clipSeconds = 0.0;
    std::vector<std::string> warnings;
};
StageReport inspect(const std::string& path);

// Is there a mesh skinned to a Skeleton in the stage -- a character? Composes
// the stage, reads no geometry and no image: cheap enough for a folder scan.
bool rigged(const std::string& path);

// --- Export ----------------------------------------------------------------------

// An image a material uses, already encoded (PNG or JPEG bytes). `name` is the
// file name it gets, unique within the export ("Paint_color.png").
struct ExportImage {
    std::string               name;
    std::vector<std::uint8_t> bytes;
};

// A UsdPreviewSurface. Colours linear. A map index is into ExportScene::images,
// -1 for none. The colour map's alpha is the opacity when `opacityFromMap`.
struct ExportMaterial {
    std::string name;
    glm::vec3   diffuse{0.18f};
    int         diffuseMap = -1;
    float       opacity = 1.0f;
    bool        opacityFromMap = false;
    float       cutoff = 0.0f;              // opacityThreshold: above 0 a cut-out
    float       metallic = 0.0f;
    float       roughness = 0.5f;
    int         ormMap = -1;                // R occlusion, G roughness, B metalness
    glm::vec3   emissive{0.0f};
    int         emissiveMap = -1;
    int         normalMap = -1;
    float       ior = 1.5f;
};

// The triangles of one material. UVs as Fitzel keeps them (origin top-left);
// the writer turns them into USD's st (origin bottom-left).
struct ExportMesh {
    std::vector<glm::vec3>     points;
    std::vector<glm::vec3>     normals;     // one per point, or empty
    std::vector<glm::vec2>     uvs;         // one per point, or empty
    std::vector<std::uint32_t> indices;     // three per triangle, counter-clockwise
    int                        material = -1;
};

// A transform with meshes and children. `local` is relative to the parent prim
// (to the stage for a root). Several meshes are one USD Mesh with a GeomSubset
// per material.
struct ExportPrim {
    std::string             name;
    glm::dmat4              local{1.0};
    std::vector<ExportMesh> meshes;
    std::vector<int>        children;
    bool                    doubleSided = false;
};

struct ExportScene {
    std::vector<ExportPrim>     prims;
    std::vector<int>            roots;
    std::vector<ExportMaterial> materials;
    std::vector<ExportImage>    images;
    std::string                 rootName = "Root";   // the defaultPrim everything hangs under
    std::string                 comment;              // the layer's doc string
};

enum class Format { Usda, Usdc, Usdz };
// By extension: .usda text, .usdz package, .usd and .usdc binary.
Format formatOf(const std::string& path);

// The layer an export writes. Textures are named `texDir` + image name
// ("textures/Paint_color.png"), relative to the layer.
Layer exportLayer(const ExportScene& s, const std::string& texDir);

// Write the scene. .usda/.usdc put their textures in "<stem>_textures/" beside
// the file, .usdz inside it. False with `err` set.
bool writeUsd(const std::string& path, const ExportScene& s, std::string& err);

// A prim name USD accepts: letters, digits and '_', not starting with a digit.
std::string primName(const std::string& wanted);

} // namespace usd
} // namespace fitzel
