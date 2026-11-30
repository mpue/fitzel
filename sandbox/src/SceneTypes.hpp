#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include <fitzel/asset/AssetId.hpp>
#include <fitzel/graphics/Mesh.hpp>
#include <fitzel/graphics/Texture.hpp>
#include <fitzel/world/Model.hpp>

#include "Component.hpp"
#include "ShaderValues.hpp"

// Editor scene data types, shared across the sandbox translation units.

// A scene entity: a placed, selectable object. Box/Ramp/Cylinder/Sphere/Plane
// are solid, walkable geometry; Model is an imported glTF/GLB; Light is a point
// light; Sun is the (singleton) directional light driving the whole sky. Empty
// is a transform-only node (no geometry) used to group and parent other objects,
// exactly like an empty GameObject in Unity.
// New types are appended last so the enum value (== serialized index, palette
// combo index) of the existing ones is unaffected.
enum class EntityType { Box, Ramp, Cylinder, Sphere, Light, Sun, Model, Empty,
                        Plane };

inline const char* entityTypeName(EntityType t) {
    switch (t) {
        case EntityType::Box:      return "Box";
        case EntityType::Ramp:     return "Ramp";
        case EntityType::Cylinder: return "Cylinder";
        case EntityType::Sphere:   return "Sphere";
        case EntityType::Plane:    return "Plane";
        case EntityType::Light:    return "Light";
        case EntityType::Sun:      return "Sun";
        case EntityType::Model:    return "Model";
        case EntityType::Empty:    return "Empty";
    }
    return "Entity";
}

// Is this one of the built-in solids -- the shapes that have geometry of their
// own, take a material, and are picked and collided with as themselves?
//
// One function rather than the `t == Box || t == Ramp || ...` chain that used to
// stand in a dozen places: every one of those was a list that a new shape had to
// be added to by hand, and the ones nobody found kept working -- silently
// leaving the new shape out of material drops, ground height or wall collision.
inline bool isSolidPrimitive(EntityType t) {
    return t == EntityType::Box    || t == EntityType::Ramp ||
           t == EntityType::Cylinder || t == EntityType::Sphere ||
           t == EntityType::Plane;
}

struct Entity {
    EntityType  type = EntityType::Box;
    glm::vec3   center;
    glm::vec3   half{1.0f};                  // half-extents (Ramp rises along +Z)
    glm::vec3   rotation{0.0f};              // Euler angles in degrees (gizmo)
    // Capabilities live in components (see Component.hpp): light -> Light/Sun,
    // physics -> Physics, material -> Material, imported model -> ModelComponent.
    std::string name;
    int         id     = 0;   // stable unique id (survives deletion/reordering)
    int         parent = -1;  // parent's id, or -1 for a root object
    // Deactivated objects (Unity's GameObject.SetActive) don't render, emit light,
    // simulate physics, or run scripts/behaviours. `active` is the per-object toggle
    // (serialized, edited in the Hierarchy/Inspector); `activeInHierarchy` is the
    // derived value -- active AND every ancestor active -- filled by resolveHierarchy
    // each frame and read by every consumer, so deactivating a parent hides its
    // whole subtree.
    bool        active           = true;
    bool        activeInHierarchy = true;  // derived (not serialized)
    ComponentList components; // optional attached capabilities (deep-copied)

    // Scene-graph transform: localCenter/localRotation are the SOURCE OF TRUTH
    // (relative to the parent); center/rotation above are the derived WORLD values
    // that every consumer reads, filled by resolveHierarchy() each frame. The
    // inspector/scripts edit local; the gizmo/physics edit world (converted back).
    glm::vec3   localCenter{0.0f};
    glm::vec3   localRotation{0.0f};
};

// How a material's texture-alpha channel is interpreted. The scalar `opacity`
// below is independent and always applies; this governs the *texture*'s alpha:
//   Opaque  - ignore texture alpha (fully solid regardless of the map)
//   Cutout  - discard fragments whose texture alpha < `alphaCutoff` (foliage,
//             fences, gratings); stays in the opaque queue, no sorting needed
//   Blend   - route to the transparent queue and alpha-blend (glass, decals,
//             soft-edged transparency), even when scalar opacity == 1
enum class AlphaMode { Opaque = 0, Cutout = 1, Blend = 2 };

// A reusable surface material asset, saved as a `.fmat` file in the project's
// materials/ folder. Solids reference one by its `assetId` (GUID); several meshes
// can share a material, and editing it updates them all. Drives the lit shader's
// albedo / reflection parameters.
struct MaterialDef {
    fitzel::AssetId assetId;                  // stable GUID (from its .fmat, or
                                              // generated for model-embedded mats)
    std::string name;
    glm::vec3   albedo{0.72f, 0.72f, 0.74f};
    // Metalness, in effect: F0 climbs from a dielectric's 4% towards the albedo,
    // and above 0 the surface reflects the environment probe instead of the sky's
    // average. 1 with a light albedo is a mirror.
    float       reflectivity = 0.0f;
    // GGX roughness: the size of every highlight and the blur of every
    // reflection (0 polished .. 1 chalk). 0.5 is satin -- a new material should
    // neither glint like lacquer nor look like felt.
    float       roughness    = 0.5f;
    float       opacity      = 1.0f;         // 1 opaque .. 0 invisible (alpha blend)
    // A dielectric: what you see through it is bent, and how much of it you see
    // at all is decided by the angle rather than by a slider. `ior` is the index
    // of refraction -- 1.0 is air (nothing happens), 1.5 window glass, 1.33
    // water, 2.42 diamond -- and it drives BOTH halves of that: the reflectance
    // head-on is ((n-1)/(n+1))^2, and the bend is Snell's law.
    bool        glass        = false;
    float       ior          = 1.5f;   // 1..3; only read when `glass` is on
    // How far a ray travels inside the glass before it leaves, in metres. Not
    // measured from the geometry: a pane modelled as a single quad has no
    // thickness to measure, and the number that decides how far the image behind
    // it shifts is the one the author wants in hand anyway.
    float       thickness    = 0.02f;
    // How the base-colour texture's alpha channel drives transparency (a
    // "transparency map"). See AlphaMode above. `alphaCutoff` is the Cutout
    // discard threshold (unused for Opaque/Blend).
    AlphaMode   alphaMode    = AlphaMode::Opaque;
    float       alphaCutoff  = 0.5f;
    // Seen from both sides: no back-face culling in any pass, and a back face
    // is lit as its front (leaves, gratings, fences, cloth, single-plane walls).
    bool        doubleSided  = false;
    // Off: nothing drawn in this material throws a shadow, from the sun or a
    // lamp. For what only shines -- a sun disc, a star dome around the whole
    // scene that would otherwise eclipse the sun, a glow card.
    bool        castsShadow  = true;
    // Multiplies the base-colour texture (textured materials only -- an
    // untextured surface is coloured by `albedo` alone). White = the texture
    // unchanged; darker/coloured tints recolour a model's map without editing it.
    glm::vec3   tint{1.0f};
    // Optional base-colour texture (shared so MaterialDef stays copyable). When
    // set, the surface samples it (uColorMode 2) instead of the flat albedo.
    std::shared_ptr<fitzel::Texture> tex;
    // Asset GUID of `tex` when it comes from a file-backed texture asset (so the
    // reference survives save/load). Invalid for model-embedded textures, which
    // are recreated on import and therefore not serialized.
    fitzel::AssetId texId;
    // Optional video (a .fvid asset) driving the base colour. When set, `tex`
    // points at the video's own texture, whose pixels the VideoLibrary rewrites
    // as it plays -- so nothing downstream of here knows or cares that the
    // surface is moving. Mutually exclusive with `texId`: binding one clears the
    // other, since both feed the same slot.
    fitzel::AssetId videoId;
    // Optional camera driving the base colour: what the camera of this name in
    // the scene sees, live, `cameraSize` pixels (CameraTexture.hpp). Like a
    // video, `tex` is pointed at that picture at run time and nothing
    // downstream knows; a file keeps the name and the size. The third source
    // for the same slot: binding one clears the others. `cameraGlow`: the
    // picture is the emission map too, so the surface shines like a screen.
    std::string cameraName;
    glm::ivec2  cameraSize{640, 360};
    bool        cameraGlow = true;
    // Optional tangent-space normal map (same conventions as `tex`).
    std::shared_ptr<fitzel::Texture> normalTex;
    fitzel::AssetId normalTexId;
    // Emission: self-illumination added on top of lighting. `emission` is the
    // glow colour (sRGB), `emissionStrength` scales it (>1 for a strong glow).
    // With an `emissionTex` (e.g. a Unity _Illum map) only the lit texels glow;
    // without one the whole surface glows in `emission`.
    glm::vec3   emission{0.0f};
    float       emissionStrength = 1.0f;
    std::shared_ptr<fitzel::Texture> emissionTex;
    fitzel::AssetId emissionTexId;
    // When the glow shows: 0 always, 1 only where the sun does not reach (the
    // night side of a planet, lit windows that switch on in a shadow), 2 only
    // where it does (an atmosphere's day side). Decided by the geometry's own
    // normal against the sun and the sun's shadow, so a terminator fades
    // across a few degrees rather than following the bump map.
    int         emissionLight = 0;
    // Fresnel rim: above 0 the emission -- and, on a Blend material, the
    // opacity -- gathers at the silhouette with this sharpness (1 soft .. 8
    // a thin line). A planet's atmosphere, a force field, a hologram edge.
    // `rimEdge` fades the outermost sliver back out (0 = off), so a shell's
    // halo has a soft outer edge instead of ending in a hard ring.
    float       rimPower = 0.0f;
    float       rimEdge  = 0.0f;
    // Optional opacity ("transparency") map: its brightness is the surface's
    // alpha -- white solid, black gone -- in place of the base texture's own
    // alpha channel. For the packs that ship coverage as a grey image of its
    // own (hair, lashes, lace, leaves). Like the alpha it stands in for, it
    // only counts under Cutout or Blend.
    //
    // Folded into the base colour's alpha where the material is handed to the
    // GPU (SceneSubmit), so everything that reads that alpha -- the lit pass,
    // both shadow passes, the path tracers -- gets it without a second sampler.
    std::shared_ptr<fitzel::Texture> opacityTex;
    fitzel::AssetId opacityTexId;
    // That fold, cached (not serialized): the combined texture and the two it
    // was made from, so it is rebuilt when either changes and not every frame.
    struct OpacityFold {
        std::shared_ptr<fitzel::Texture> merged;
        std::weak_ptr<fitzel::Texture>   base, opacity;
        bool                             hadBase = false;
    };
    mutable OpacityFold opacityFold;
    // Procedural window grid: lit windows hashed out of the world position, on
    // the vertical faces only. This is what turns a generated tower's flat
    // glazing into an inhabited facade, and it costs no texture and no geometry
    // -- see the uWindow* uniforms in lit.frag. Off by default: only the
    // building generator's facade materials switch it on.
    bool        windowGrid  = false;
    glm::vec2   windowCell{3.4f, 3.6f};          // metres per window (across, up)
    float       windowLit   = 0.55f;             // fraction of windows lit
    float       windowSeed  = 0.0f;              // decorrelates districts
    glm::vec3   windowColor{1.00f, 0.83f, 0.58f};// warm interior light (sRGB)
    float       windowGlow  = 2.6f;              // emission strength when lit
    // The grid hashed from the position relative to the object's own origin
    // across the facade (height stays the world's, so storeys still sit on the
    // ground) instead of from the world position: scenery a script moves past
    // keeps its windows instead of sliding them across the walls. Off for the
    // generators' own merged districts, which never move.
    bool        windowLocal = false;
    bool        fromModel = false;           // created by a model import
    // The maps the model itself shipped (only filled for `fromModel` materials).
    // The three above are what actually renders; these are kept so an overridden
    // -- or removed -- map can be put back with one click ("Model" in the
    // Materials panel). Not serialized: re-created by the next import.
    std::shared_ptr<fitzel::Texture> modelTex;
    std::shared_ptr<fitzel::Texture> modelNormalTex;
    std::shared_ptr<fitzel::Texture> modelEmissionTex;
    // A fingerprint of the colour map the model shipped (sampled texels), so a
    // second model whose material only shares the name and the map sizes --
    // a retextured copy of a character -- is not merged into this one.
    std::uint64_t modelTexSig = 0;
    // A model's metallic-roughness-occlusion map, glTF layout (R occlusion,
    // G roughness, B metalness). Model-only, re-created by the import like the
    // three above.
    //
    // The sliders stay in charge: `roughness` and `reflectivity` hold the map's
    // AVERAGE (factor * mean texel), and the shader spreads them by
    // texel / ormMean. A slider therefore still does what it says on a mapped
    // material, and the path tracer -- which reads only the sliders -- sees the
    // same material on average.
    std::shared_ptr<fitzel::Texture> ormTex;
    glm::vec2 ormMean{1.0f};   // mean G (roughness) and B (metalness), 0..1
    // The ORM map as a project texture: set when a model material is duplicated
    // (its map is written out, see the Materials panel's Duplicate), so the copy
    // -- a library material, saved to its own .fmat -- keeps it across a reload.
    fitzel::AssetId ormTexId;

    // A custom surface shader (a .fshader asset, CustomShader.hpp): the material
    // is drawn with lit.frag carrying that shader's surface() instead of the
    // plain path. Everything above still applies -- it is what surface() starts
    // from, and what the shadow passes and the path tracer read, which never run
    // user code. The values are this material's own for the shader's
    // parameters: one shader, as many looks as materials wearing it. None: the
    // standard material.
    fitzel::AssetId      shaderId;
    customshader::Values shaderValues;
};

// Reflectivity at and above which a material counts as a MIRROR rather than
// merely glossy, and the two things that follow from being one: it is kept OUT of
// the environment probe (a mirror captured from its own position fills the cube
// with its own interior), and it is where the probe is captured FROM (parallax is
// only exact at the capture point, so it should be exact at the mirror).
//
// This used to be "reflectivity > 0", which was fine while a reflective material
// meant a chrome ball someone had placed deliberately. The building generator
// made it wrong: a glazed facade is 0.015..0.40 reflective -- glossy, not a mirror
// -- so every tower in the city qualified, which deleted the entire skyline from
// every wet-road reflection AND captured the probe from inside whichever tower
// happened to come first in the scene.
//
// And smooth: reflectivity is metalness now, and brushed or cast metal reflects
// nothing anyone could recognise. Such a surface belongs IN the probe like any
// other object, and it is no place to capture one from.
inline constexpr float kMirrorReflectivity = 0.5f;
inline constexpr float kMirrorRoughness    = 0.3f;
inline bool isMirror(const MaterialDef& md) {
    return md.reflectivity >= kMirrorReflectivity && md.roughness <= kMirrorRoughness;
}

// An imported glTF/GLB, uploaded to the GPU: one Mesh + Material per material
// group, sharing a base-colour texture. Model entities reference one by id and
// render it through the normal Renderer (so it gets shadows/lighting/probe).
// Move-only (owns GPU resources); stored behind unique_ptr for stable addresses
// (Materials hold pointers into `texs`). `boundsMin/Max` are the local AABB.
struct LoadedModel {
    int                       id = 0;
    fitzel::AssetId           assetId;       // GUID of the source file (for save/load)
    std::string               name;
    std::string               path;
    std::vector<fitzel::Mesh> meshes;
    std::vector<fitzel::AssetId> primMaterialId; // library MaterialDef GUID per mesh
    std::vector<glm::vec3>    hullPoints;     // raw vertex positions (physics hull)
    // What a STATIC physics body of this model collides with: every triangle,
    // three corners each, in the space of hullPoints -- except the cut-out ones.
    // Leaves, grass and decals are drawn through an alpha mask, and walking into
    // a fern should not stop you. Empty for skinned models (they move).
    std::vector<glm::vec3>    meshTris;
    glm::vec3                 boundsMin{0.0f};
    glm::vec3                 boundsMax{0.0f};
    // Skinned models keep their CPU data (skeleton + clips + bind verts) so an
    // AnimationComponent can CPU-skin the meshes each frame (see main.cpp).
    bool                              animated = false;
    std::shared_ptr<fitzel::ModelData> animData;

    glm::vec3 center() const { return 0.5f * (boundsMin + boundsMax); }
    glm::vec3 size()   const { return boundsMax - boundsMin; }
};
