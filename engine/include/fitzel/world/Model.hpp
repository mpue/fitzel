#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <fitzel/graphics/Mesh.hpp> // Vertex (skinning output)

namespace fitzel {

// Per-vertex skin binding, parallel to a skinned primitive's de-indexed vertices:
// up to four skeleton joint indices with blend weights (summing to ~1).
struct VertexSkin {
    int   joints[4]  = {0, 0, 0, 0};
    float weights[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

// One skeleton joint. `parent` indexes the skeleton (-1 = a root). `inverseBind`
// maps a model-space vertex into this joint's bind-pose local space. rest* is the
// joint's local transform when no animation channel drives it. `baseParent` is
// the world transform of a root joint's non-joint ancestor (e.g. an armature),
// so the rest pose reproduces the bind pose exactly. `name` is the node's name in
// the file ("CC_Base_R_Hand"), so a script can hang a pistol on a hand.
struct SkeletonJoint {
    std::string name;
    int       parent = -1;
    glm::mat4 inverseBind{1.0f};
    glm::mat4 baseParent{1.0f};
    glm::vec3 restT{0.0f};
    glm::quat restR{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 restS{1.0f};
};

// A joint's animated tracks within a clip (an empty track = use the joint rest).
struct JointTrack {
    // How the keys are joined, per glTF: a straight line between them, a hold
    // until the next one (STEP), or a Hermite curve through them with the
    // tangents the file gives (CUBICSPLINE: the In/Out vectors, one per key,
    // already scaled per second). Assimp clips are always Linear.
    enum class Interp : std::uint8_t { Linear, Step, Cubic };
    std::vector<float>     tTimes; std::vector<glm::vec3> tVals;
    std::vector<float>     rTimes; std::vector<glm::quat> rVals;
    std::vector<float>     sTimes; std::vector<glm::vec3> sVals;
    Interp tInterp = Interp::Linear, rInterp = Interp::Linear, sInterp = Interp::Linear;
    std::vector<glm::vec3> tIn, tOut, sIn, sOut;   // Cubic only
    std::vector<glm::quat> rIn, rOut;              // Cubic only
};

// One blend-shape channel's weight over a clip, straight lines between the keys.
struct MorphTrack {
    int                channel = 0;   // into ModelData::morphs
    std::vector<float> times, values;
};

// A named animation: one track per skeleton joint, sampled over [0, duration],
// and the weights of the blend shapes it drives (a blink, a smile).
struct AnimationClip {
    std::string             name;
    float                   duration = 0.0f;
    std::vector<JointTrack> tracks; // sized to the skeleton's joint count
    std::vector<MorphTrack> morphs;
};

// A blend shape of one primitive (glTF calls it a morph target): how far it
// moves the vertices it moves, at full weight. Added to the bind pose before
// the skin, scaled by its channel's weight -- the eyelids close, then turn
// with the head.
struct MorphTarget {
    int                        channel = 0;   // into ModelData::morphs
    std::vector<std::uint32_t> vertex;        // the vertices it moves
    std::vector<glm::vec3>     offset;        // by how much, one per vertex
    std::vector<glm::vec3>     normal;        // the normals' change (empty: none given)
};

// The decoded RGBA pixels of one image, shared and read-only. Every primitive
// that samples the same image holds the same buffer: parts of one model share
// their atlases, and a copy per part is what took medieval_house.glb (107 parts,
// 30 images) to 5 GB of RAM and medieval_watchtower.glb to an estimated 49.
// Reads like the vector it wraps; copying it shares, never duplicates.
class SharedPixels {
public:
    SharedPixels() = default;
    explicit SharedPixels(std::vector<std::uint8_t> px)
        : px_(std::make_shared<const std::vector<std::uint8_t>>(std::move(px))) {}

    bool                empty() const { return !px_ || px_->empty(); }
    std::size_t         size()  const { return px_ ? px_->size() : 0; }
    const std::uint8_t* data()  const { return px_ ? px_->data() : nullptr; }
    std::uint8_t operator[](std::size_t i) const { return (*px_)[i]; }
    void                reset() { px_.reset(); }

private:
    std::shared_ptr<const std::vector<std::uint8_t>> px_;
};

// One material group of a loaded model: a de-indexed triangle list interleaved
// as position(3) + normal(3) + uv(2) per vertex (8 floats), plus its decoded
// base-colour texture (RGBA, top-to-bottom). Node transforms are baked in for
// static meshes; for skinned meshes the vertices stay in model space and `skin`
// (one entry per vertex) drives the deformation.
struct ModelPrimitive {
    std::vector<float>         vertices;  // 8 floats per vertex
    std::vector<VertexSkin>    skin;      // per-vertex binding (empty = static)
    std::vector<MorphTarget>   morphs;    // its blend shapes (skinned primitives only)
    SharedPixels               texPixels; // RGBA base colour, empty if untextured
    int   texWidth    = 0;
    int   texHeight   = 0;
    SharedPixels               normalPixels; // RGBA tangent-space normal map (opt)
    int   normalWidth  = 0;
    int   normalHeight = 0;
    float normalScale  = 1.0f;               // glTF normalTexture.scale: the relief's strength
    SharedPixels               emissionPixels; // RGBA emission/_Illum map (opt)
    int   emissionWidth  = 0;
    int   emissionHeight = 0;
    bool  alphaCutout = false;            // material uses MASK/BLEND (foliage)
    bool  doubleSided = false;            // glTF doubleSided (no back-face culling)
    // A dielectric seen through: glTF's KHR_materials_transmission, USD's
    // transparent (and still reflective) surface. Becomes MaterialDef::glass --
    // what gets through is the index's business there, not the alpha's.
    bool  glass = false;
    float ior   = 1.5f;
    float baseColor[4] = {0.8f, 0.8f, 0.8f, 1.0f}; // PBR base-colour factor (tint)
    // glTF metallic-roughness. The map is re-packed into glTF's own channel
    // layout -- occlusion R, roughness G, metalness B -- so a packed ORM texture
    // arrives as it is and a separate occlusion map is folded into R. R is 255
    // (unoccluded) wherever the file had no occlusion to give. The FACTORS are
    // kept apart from the map: the file's value is factor * texel.
    SharedPixels               ormPixels;
    int   ormWidth  = 0;
    int   ormHeight = 0;
    bool  hasPbr    = false;              // the two factors below came from the file
    float metallic  = 0.0f;
    float roughness = 0.5f;
    float emissive[3] = {0.0f, 0.0f, 0.0f}; // glTF emissive factor (linear)
    std::string materialName;             // glTF material name (may be empty)

    int vertexCount() const { return static_cast<int>(vertices.size() / 8); }
};

// A loaded glTF/GLB model split into material primitives, optionally with a
// skeleton + animation clips (skinned characters).
struct ModelData {
    std::vector<ModelPrimitive> primitives;
    std::vector<SkeletonJoint>  skeleton;   // empty for static models
    std::vector<AnimationClip>  animations; // empty for static models
    std::vector<std::string>    morphs;     // blend-shape channels, by name
    float minY = 0.0f;
    float maxY = 0.0f;

    bool  empty()    const { return primitives.empty(); }
    bool  animated() const { return !skeleton.empty() && !animations.empty(); }
    float height()   const { return maxY - minY; }
};

// Joint palette (each = animated global-joint transform * inverseBind) for
// `clip` sampled at `timeSec`. NOT looped: a time before the first key holds
// the first, past the last holds the last -- a caller playing a loop wraps the
// time itself (std::fmod by the clip's duration). Empty if the model isn't
// animated / clip index is out of range. Feed to skinPrimitive.
std::vector<glm::mat4> sampleSkeleton(const ModelData& model, int clip, float timeSec);

// Two clips of one skeleton blended into one palette -- a crossfade. `w` is
// clip B's share: 0 = A alone, 1 = B alone. Blended per JOINT (position and
// scale mixed, rotation along the shorter arc) before the hierarchy is composed,
// so a limb swinging between two poses keeps its length; mixing two finished
// palettes instead shrinks it through the middle of the swing. An invalid clip
// falls back to the other one alone.
std::vector<glm::mat4> sampleSkeletonBlend(const ModelData& model,
                                           int clipA, float timeA,
                                           int clipB, float timeB, float w);

// The blend-shape weights of `clip` at `timeSec` into `out`, one per
// ModelData::morphs channel (0 where the clip leaves one alone), held outside
// the keys as sampleSkeleton holds the pose. Empty for a model without any.
void sampleMorphWeights(const ModelData& model, int clip, float timeSec, std::vector<float>& out);
// Two clips' weights mixed, `w` clip B's share -- sampleSkeletonBlend's fade.
void sampleMorphWeightsBlend(const ModelData& model, int clipA, float timeA, int clipB, float timeB,
                             float w, std::vector<float>& out);

// CPU-skin a primitive's bind vertices with `palette` into `out` (ready for
// Mesh::update). A static primitive (no skin) is copied through unchanged.
// With `morphWeights` (sampleMorphWeights) its blend shapes are added to the
// bind pose first.
void skinPrimitive(const ModelPrimitive& prim, const std::vector<glm::mat4>& palette,
                   std::vector<Vertex>& out, const std::vector<float>* morphWeights = nullptr);

// Does an RGBA base-colour map cut holes in the surface it dresses -- a
// nearly binary alpha over a tenth of it or more, the leaf mask of a material
// that claims to be opaque? Every loader asks before it believes "opaque".
bool textureAlphaCutsHoles(const SharedPixels& rgba);

// Load a glTF / GLB file (with embedded textures) via cgltf + stb_image.
// Returns an empty ModelData on failure.
ModelData loadGltf(const std::string& path);

// Load a Collada (.dae) file via assimp: node transforms are baked into the
// vertices exactly like loadGltf, so it feeds the same static render path.
// (Skeleton/animation parsing is a later phase.) Empty ModelData on failure.
// `flipV` mirrors the V texture coordinate (FBX/DAE usually need it; see below).
ModelData loadCollada(const std::string& path, bool flipV = true);

// Load a rigged model via assimp (FBX and friends): as loadCollada, but also
// extracts the skeleton, per-vertex skin bindings and animation clips, so a
// character feeds the same skinning path as loadGltf -- sampleSkeleton and
// skinPrimitive don't care which format the rig came from.
//
// Unlike loadGltf (where the spec says a skinned mesh's node transform is ignored),
// vertices are baked through their node transform here and the palette deforms them
// from that world-space bind pose. A file with bones but no clips can only ever
// stand in bind pose, so it falls back to loadCollada's static output rather than
// paying for a skinning pass to do nothing. Empty ModelData on failure.
ModelData loadSkinnedModel(const std::string& path, bool flipV = true);

// One mesh-bearing node of a model imported with its structure preserved: the
// node's meshes (world transform baked, then recentred on their combined AABB so
// each sits at the origin) plus `center`, where that origin belongs in model
// space. Lets a caller spread a model across one editor entity per node.
struct ModelNode {
    std::string name;
    ModelData   data;         // meshes centred at the origin
    glm::vec3   center{0.0f}; // world position of that centre (model space)
};

// Load a glTF / GLB the way loadModelNodes does: one ModelNode per mesh-bearing
// node instead of one flat model, so a scene exported from Blender arrives as
// its parts rather than a single fused object. Node transforms are baked and no
// skeleton is kept, so this is for static models -- a rigged one still belongs
// on loadGltf. Textures come from inside the file exactly as in loadGltf.
std::vector<ModelNode> loadGltfNodes(const std::string& path);

// Load a model, one ModelNode per mesh-bearing node, so the caller can create a
// separate entity per element (structure preserved, no animation). Empty on
// failure. glTF/GLB is handed to loadGltfNodes (cgltf); FBX, DAE and friends go
// through assimp, where `flipV` mirrors the V texture coordinate: most FBX/DAE
// author UVs bottom-left (glTF/our upload are top-left), so V needs flipping --
// but it varies per exporter, hence the toggle. It is ignored for glTF, which
// fixes the UV origin.
std::vector<ModelNode> loadModelNodes(const std::string& path, bool flipV = true);

// One material's Unity-convention texture matches, for the import-preview UI.
// `albedo`/`normal` are absolute paths of the maps found next to the model
// ("<Material or Model>_Albedo" etc.), or empty when none matched.
struct UnityTexMatch {
    std::string material;
    std::string albedo;
    std::string normal;
    std::string emission; // matched _Illum/emission map, empty if none
};

// Inspect a model file WITHOUT importing: list its materials and the albedo /
// normal maps found for each by Unity naming convention (sibling Textures/
// folders). Drives the "Import Unity Asset" panel's preview; the same matching
// runs during the real import (see loadModelNodes), so a preview is faithful.
std::vector<UnityTexMatch> previewUnityTextures(const std::string& path);

// The image files found in the folders the matcher searches around `path` (bare
// filenames, sorted, de-duplicated). Diagnostic for the import panel: shows what
// textures are actually present so mismatched naming is visible at a glance.
std::vector<std::string> nearbyTextureFiles(const std::string& path);

} // namespace fitzel
