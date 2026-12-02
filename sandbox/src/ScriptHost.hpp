#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "fitzel/rhi/Types.hpp"

class SynthSystem;
class SongSystem;
class MusicSystem;

// The host bridge exposed to Lua scripts as the global `game` table. The sandbox
// fills these callbacks and fields in before ticking scripts each frame; the
// ScriptSystem's C functions call through them. Entity creation/removal is
// deferred by the host (the tick loop is iterating the entity list), so
// game.spawn returns the new id immediately but the entity appears next frame.
//
// Most callbacks are wired in ScriptBridge.cpp (assets, models, materials,
// entity queries, world helpers); the ones that need main()'s own state (input,
// physics bodies, audio voices, camera) are wired in main.cpp. Every callback is
// optional -- an unset one makes the matching Lua function a harmless no-op that
// returns nil/false.

// A request to create an entity at runtime (see game.spawn in Lua).
struct ScriptSpawn {
    int         type    = 3;          // EntityType (3 = Sphere)
    glm::vec3   pos{0.0f};
    glm::vec3   half{0.5f};           // half extents
    glm::vec3   rot{0.0f};            // Euler degrees
    glm::vec3   color{0.8f};
    glm::vec3   vel{0.0f};            // initial linear velocity (dynamic bodies)
    float       mass    = 1.0f;
    int         physics = 2;          // 0 none, 1 static, 2 dynamic
    std::string name;
    std::string script;               // Lua file under scripts/ ("" = none)
    // Asset-driven spawning. `model` is a Model asset (file name or GUID): set
    // it and the spawn becomes a Model entity sized from the model's AABB,
    // scaled by `scale`. `material` is a library material (name or GUID) applied
    // to a solid. `parent` attaches the new entity to an existing one (-1 root).
    std::string model;
    float       scale   = 1.0f;
    std::string material;
    int         parent  = -1;
};

// One row of the asset database as scripts see it (see game.assets).
struct ScriptAssetInfo {
    std::string id;       // 32-char GUID
    std::string name;     // file name with extension
    std::string path;     // '/'-separated path relative to its source root
    std::string type;     // "Texture" | "Model" | "Sound" | "Material"
    std::string source;   // "Engine" | "Project"
};

// An imported model in the ModelLibrary (see game.modelInfo).
struct ScriptModelInfo {
    std::string name;
    std::string path;
    glm::vec3   boundsMin{0.0f};
    glm::vec3   boundsMax{0.0f};
    int         meshes   = 0;
    bool        animated = false;
};

// A library material as scripts see it (see game.materialInfo).
struct ScriptMaterialInfo {
    std::string id;                   // material GUID
    std::string name;
    glm::vec3   albedo{0.72f};
    float       reflectivity = 0.0f;
    float       roughness    = 0.2f;
    float       opacity      = 1.0f;
    bool        glass        = false;
    int         alphaMode    = 0;     // 0 opaque, 1 cutout, 2 blend
    float       alphaCutoff  = 0.5f;
    bool        doubleSided  = false;
    glm::vec3   emission{0.0f};
    float       emissionStrength = 1.0f;
    std::string texture;              // texture asset GUID ("" = none)
    std::string normalMap;
    std::string emissionMap;
    bool        fromModel    = false; // owned by a model import
};

// The fields a script wants to change on a material (game.createMaterial /
// game.setMaterialProps). Only the engaged ones are written, so a script can
// tweak one value without restating the rest. The three map slots take an asset
// name or GUID; an empty string clears the slot.
struct ScriptMaterialEdit {
    std::optional<std::string> name;
    std::optional<glm::vec3>   albedo;
    std::optional<float>       reflectivity;
    std::optional<float>       roughness;
    std::optional<float>       opacity;
    std::optional<bool>        glass;
    std::optional<int>         alphaMode;
    std::optional<float>       alphaCutoff;
    std::optional<bool>        doubleSided;
    std::optional<glm::vec3>   emission;
    std::optional<float>       emissionStrength;
    std::optional<std::string> texture;
    std::optional<std::string> normalMap;
    std::optional<std::string> emissionMap;
    // The material's custom shader parameters, by uniform name (a number fills
    // x); the ones not named keep their values. Empty: none touched.
    std::map<std::string, glm::vec4> shaderValues;
};

// What a script can change on a Light component (game.setLight).
struct ScriptLightEdit {
    std::optional<glm::vec3> color;
    std::optional<float>     intensity;
    std::optional<float>     range;
    std::optional<int>       type;       // 0 point, 1 spot
    std::optional<float>     spotAngle;
    std::optional<float>     spotBlend;
    std::optional<bool>      shadows;    // castShadows (the renderer shadows the first few)
    std::optional<bool>      baked;      // bakedOnly: only in the light-grid bake
};

// One field of any component, as game.setComponent / game.getComponent carry it
// across: the key the component saves it under (Property::key) and a value that
// is a number, up to four of them (a vector or a colour), a text or a truth.
struct ScriptField {
    std::string key;
    int         kind = 0;          // 0 numbers, 1 text, 2 bool
    float       v[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int         n    = 0;          // how many numbers
    std::string text;
    bool        b = false;
};

// One 2D drawing call a script queued for this frame's HUD (game.hudRect and
// friends). Coordinates are on a virtual canvas 1080 units high and as wide as
// the view's aspect makes it (game.hudSize), so a layout written once holds at
// any window size and in the editor's inset viewport alike. The host scales and
// offsets them onto the rendered view when it draws the HUD.
struct ScriptHudCmd {
    enum class Kind : unsigned char { Rect, Gradient, Frame, Line, Circle, Ring, Tri, Text,
                                      Image };
    Kind        kind = Kind::Rect;
    float       a[6] = {};         // Rect/Frame: x, y, w, h, rounding | Gradient:
                                   // x, y, w, h | Line: x1, y1, x2, y2 | Circle/Ring:
                                   // cx, cy, r | Tri: three corners | Text: x, y |
                                   // Image: x, y, w, h
    float       size    = 0.0f;    // Frame/Line/Ring: thickness | Text: height
    float       align   = 0.0f;    // Text: 0 left .. 0.5 centred .. 1 right
    bool        bold    = false;   // Text: the UI's semibold face
    unsigned    col     = 0;       // RGBA8 (ImGui's IM_COL32 layout) | Image: the tint
    unsigned    col2    = 0;       // Gradient: the bottom colour
    fitzel::rhi::TextureHandle tex; // Image: the texture (kept alive by the host)
    float       uv[4]   = {0.0f, 0.0f, 1.0f, 1.0f}; // Image: u0, v0, u1, v1 (v down)
    std::string text;
};

// A picture as the script HUD holds it (game.hudImage / game.imageSize): the
// texture, its size in pixels as loaded (long side at most 1024), and the box its
// visible -- not fully transparent -- part fills, in 0..1 with v running down the
// picture, so an icon rendered with a margin can be fitted to a slot.
struct ScriptImage {
    fitzel::rhi::TextureHandle tex;
    int       width  = 0;
    int       height = 0;
    glm::vec4 content{0.0f, 0.0f, 1.0f, 1.0f}; // u0, v0, u1, v1
};

// What game.castRay met: where, the surface normal there, the object it belongs
// to (-1 = the world itself: terrain, a road, a bridge) and how far along.
struct ScriptRayHit {
    glm::vec3 pos{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    int       id   = -1;
    float     dist = 0.0f;
};

// How a limb comes off (game.sever; Sever.hpp): the library material of the cut
// face (by name; empty: none), how fast it leaves (m/s) and turns (rad/s).
struct ScriptSever {
    std::string cap;
    glm::vec3   vel{0.0f};
    glm::vec3   spin{0.0f};
};

// One bone of a figure as game.skeleton reports it and game.setPose takes it: in
// the object's own space (metres from its middle, before its turn), the rotation
// as a quaternion (x, y, z, w). `parent` is an index into the same list, -1 at a root.
struct ScriptBone {
    std::string name;
    int         parent = -1;
    glm::vec3   pos{0.0f};
    glm::vec4   rot{0.0f, 0.0f, 0.0f, 1.0f};
};

// A place in a town as scripts see it (game.townPlaces; TownNav.hpp): `pos` is
// on the pavement in front of it, `at` the place itself (x, z).
struct ScriptPlace {
    std::string name, kind, street;
    int         number = 0;
    glm::vec3   pos{0.0f};
    glm::vec2   at{0.0f};
    int         town = 0;
};

// A Collectible component as scripts see it (game.collectible). `item` is the
// name to show -- the component's own, or the object's when it has none.
struct ScriptCollectible {
    float       points    = 0.0f;
    float       radius    = 0.0f;
    std::string sound;
    bool        inventory = false;  // picked up by a script, not on contact
    std::string item;
    std::string icon;               // Texture asset (file name), "" = none
    std::string category;           // "misc", "weapon", "ammo", "health", "key", "document"
    std::string description;
    int         count     = 1;
};

// A scene entity as scripts see it (see game.entityInfo).
struct ScriptEntityInfo {
    int         id     = 0;
    int         type   = 0;       // EntityType
    int         parent = -1;
    std::string name;
    std::string script;           // Script component's file ("" = none)
    std::string material;         // Material component's GUID ("" = none)
    std::string model;            // Model component's source path ("" = none)
    bool        active           = true;
    bool        activeInHierarchy = true;
    bool        hasPhysics = false;
    bool        dynamic    = false;
};

// One object's LOCAL transform, set by a script in a batch (game.setLocals):
// relative to its parent, which for a part of a unit -- a turret on a hull, a
// leg on a torso -- is exactly the number the script has. `hasRot` false keeps
// the rotation it has.
struct ScriptLocal {
    int       id = 0;
    glm::vec3 pos{0.0f};
    glm::vec3 rot{0.0f};
    bool      hasRot = false;
};

struct ScriptHost {
    // --- Input ----------------------------------------------------------------
    // `key` is a GLFW key code (see game.KEY_* constants); `button` is
    // 0=left, 1=right, 2=middle. *Pressed variants are true only on the frame
    // the key/button goes down.
    std::function<bool(int)> keyDown;
    std::function<bool(int)> keyPressed;
    // What was typed since the last call, as UTF-8 (letters, digits, umlauts,
    // punctuation -- not Backspace or Enter, which are keys). game.textInput.
    std::function<std::string()> textInput;
    std::function<bool(int)> mouseDown;
    std::function<bool(int)> mousePressed;
    // Gamepads, numbered 0.. in the order they were plugged in (game.padCount).
    // `button` is a GLFW_GAMEPAD_BUTTON_*, `axis` a GLFW_GAMEPAD_AXIS_*; a stick
    // comes with its dead zone applied (-1..1), a trigger as 0..1. *Pressed is
    // true only on the frame the button goes down.
    std::function<int()>               padCount;
    std::function<bool(int, int)>      padDown;
    std::function<bool(int, int)>      padPressed;
    std::function<float(int, int)>     padAxis;
    std::function<std::string(int)>    padName;
    // The pointer, for a game played with the mouse: where it is in the HUD's
    // 1080-high canvas (origin top left; false when it is not over the view),
    // and the world ray from the eye through it.
    std::function<bool(glm::vec2&)>             mousePos;
    // How far the mouse wheel turned this frame (notches; + = away from you).
    std::function<float()>                      mouseWheel;
    std::function<bool(glm::vec3&, glm::vec3&)> mouseRay;
    // Free the pointer during Play (the walking player holds it), or hand it back.
    std::function<void(bool)>                   showCursor;

    // --- Camera ---------------------------------------------------------------
    // Player camera, refreshed each frame (Play mode).
    glm::vec3 camPos{0.0f};
    glm::vec3 camDir{0.0f, 0.0f, -1.0f};
    glm::vec2 screen{0.0f};       // viewport size in pixels

    std::function<void(glm::vec3)> setCamPos;
    std::function<void(glm::vec3)> setCamDir;   // direction is normalised by the host
    std::function<void(float)>     setCamFov;
    // game.releaseCamera: the walking player takes the eye back after game.setCameraPos
    // (a cutscene in the middle of a level) -- the view returns to its capsule.
    std::function<void()>          releaseCam;
    // The strategy view (game.rtsCamera / game.rtsFocus): where the RTS camera
    // that is the view looks -- the point on the ground, its distance, the
    // view's heading in the camera's degrees (0 = +X, 90 = +Z) and how far below
    // the horizon it looks -- and sending it to look somewhere else (dist < 0
    // keeps the zoom, a NaN yaw the heading). False when the view is not one.
    std::function<bool(glm::vec3& focus, float& dist, float& yaw, float& pitch)> rtsCamera;
    std::function<bool(float x, float z, float dist, float yaw)>                 rtsFocus;
    // game.setStageWorld(x, y, z, size): the square of the world that lies on
    // raum's table while the game is a diorama in a room of the 3D desktop
    // (RaumStage.hpp) -- its middle, on the ground, and its edge in metres.
    std::function<void(glm::vec3, float)> setStageWorld;
    // The time of day (game.timeOfDay & co): the scene's clock in hours
    // [0, 24) -- set it and the sun, the sky, the light and the street lamps
    // follow -- and how many real seconds a whole day takes while Play runs
    // (0 = the clock stands; below 0 = as the scene has it again). Back to the
    // scene's own when Play stops.
    std::function<float()>         getTimeOfDay;
    std::function<void(float)>     setTimeOfDay;
    std::function<float()>         getDayLength;
    std::function<void(float)>     setDayLength;
    // The weather turning into a preset of the project (game.weather): by name,
    // over `seconds` (0 = at once). False when there is no preset of that name.
    // The clock goes along when the preset sets one -- or to `hour` when that is
    // 0..24 (below 0: the preset's) -- forward, through the dawn; all of it back
    // to the scene's own when Play stops. And how far a running blend is (0..1),
    // below 0 when none runs.
    std::function<bool(const std::string& name, float seconds, float hour)> weather;
    std::function<float()>         weatherShare;
    // Object `id` coming apart (game.dissolve): `amount` 0 whole .. 1 gone, its
    // burning edge in `glow` (linear, HDR). id -1: the marks scripts left
    // (game.decal). `cell` > 0: in cubes that wide (metres) instead of the noise,
    // showing their edges `band` (share) ahead of the cut (0 = the default);
    // `front`: xyz and the share added per metre from there (w 0 = none). All
    // whole again when Play stops.
    std::function<void(int id, float amount, glm::vec3 glow, float cell, float band, glm::vec4 front)> dissolve;
    // The towns' street lamps by hand: -1 by the dusk (as always), 0 off, 1 on;
    // and the mode they are in, with whether they are lit right now.
    std::function<void(int)>       setStreetLamps;
    std::function<int(bool& lit)>  streetLamps;
    // Depth of field for the script's view: sharp up to nearM, fully blurred
    // beyond farM. farM <= 0 hands the focus back to the view's own settings.
    std::function<void(float nearM, float farM)> setFocus;
    // The comic look for this Play: 1 on, 0 off, -1 the scene's own setting.
    std::function<void(int)>       setComic;
    // The tilt-shift look the same way, and where its sharp band sits (0 the
    // bottom of the picture .. 1 the top; < 0 the scene's own).
    std::function<void(int, float)> setTiltShift;
    // A post shader of the scene's stack (by its name), for this Play: its
    // parameters by uniform name (a number fills x, a table x..w) and whether it
    // runs (`enabled` -1 leaves the scene's switch). False when the scene's
    // stack holds no shader of that name.
    std::function<bool(const std::string& shader, const std::map<std::string, glm::vec4>& values,
                       int enabled)> postShader;
    // Liquid on the camera lens (LensDrops): a splash stamped from an image, its
    // drops running down; clear wipes it; colour sets how the liquid absorbs
    // per channel and what it dries to.
    struct LensSplash {
        float x = 0.5f, y = 0.5f, size = 0.3f, aspect = 1.0f, angle = 0.0f, amount = 1.0f;
        std::string image;
        bool dry = false;
        int  drops = -1;
    };
    std::function<void(const LensSplash&)> lensSplash;
    std::function<void()>                  lensClear;
    // game.lensWipe(a0, a1, px, py, r0, r1): a wiper blade swept that sector (LensDrops::wipe)
    std::function<void(float, float, float, float, float, float)> lensWipe;
    std::function<void(glm::vec3 absorb, glm::vec3 dryTint)> lensColor;
    // Render from the Camera component on this entity (-1 = the player view).
    std::function<void(int)>       setActiveCamera;

    // --- Entities: lifetime ---------------------------------------------------
    // spawn returns the new id immediately (creation deferred to the end of the
    // frame). getPos fills outPos and returns false for unknown ids.
    std::function<int(const ScriptSpawn&)>          spawn;
    // Instantiate a prefab by name at a world position (yaw in degrees). Returns
    // the new root entity's id, or 0 if no prefab of that name exists. Deferred
    // like spawn -- the whole subtree appears next frame. See game.spawnPrefab.
    std::function<int(const std::string& name, glm::vec3 pos, float yawDeg)> spawnPrefab;
    std::function<void(int)>                        destroy;
    // Remove an object after `seconds` of Play (game.destroy(id, seconds), a
    // spawn's lifetime). Counted with the game's frames, so a pause holds it.
    std::function<void(int, float seconds)>         destroyAfter;
    // Copy an object -- its components and its children -- under the same
    // parent, as it stands. Deferred like spawn; returns the copy's id (0 for an
    // unknown id). `name` renames the copy ("" keeps the original's).
    std::function<int(int, const std::string& name)> clone;
    std::function<bool(int, glm::vec3&)>            getPos;
    std::function<void(int, glm::vec3)>            setPos;
    // Many objects' local transforms at once (game.setLocal / game.setLocals):
    // one call a frame for a whole army instead of one per part, and one id
    // lookup table for the batch instead of a scan per object.
    std::function<void(const std::vector<ScriptLocal>&)> setLocals;

    // --- Entities: query & transform ------------------------------------------
    std::function<std::vector<int>()>               allEntities;
    std::function<int(const std::string&)>          findEntity;   // -1 if absent
    std::function<std::vector<int>(const std::string&)> findEntities;
    std::function<bool(int, ScriptEntityInfo&)>     entityInfo;
    std::function<bool(int, glm::vec3&)>            getRot;
    std::function<void(int, glm::vec3)>             setRot;
    std::function<bool(int, glm::vec3&)>            getScale;     // half extents
    std::function<void(int, glm::vec3)>             setScale;
    std::function<void(int, const std::string&)>    setName;
    std::function<void(int, bool)>                  setActive;
    std::function<void(int, int)>                   setParent;    // -1 = detach
    // The pickups (game.collectibles / game.collectible): every active object
    // with a Collectible component, and one component's data.
    std::function<std::vector<int>()>               collectibles;
    std::function<bool(int, ScriptCollectible&)>    collectible;

    // --- Bones of an animated figure (BoneAttach.hpp) ---------------------------
    // Where a bone of a skinned model is, as the figure was last drawn: world
    // position and rotation (scene Euler degrees). False for an unknown object or
    // bone, or a figure that has not been posed yet.
    std::function<bool(int, const std::string& bone, glm::vec3& pos, glm::vec3& rotDeg)> boneWorld;
    std::function<std::vector<std::string>(int)>    boneNames;
    // Hang `child` on a bone of `figure`: from then on it follows the bone every
    // frame, after the pose and before the picture. `pos`/`rotDeg` (bone space,
    // metres / degrees) place it on the bone; null keeps it where it is now,
    // relative to the bone. `blend` seconds: travel there from where it is now.
    // False for an unknown object or bone.
    std::function<bool(int child, int figure, const std::string& bone,
                       const glm::vec3* pos, const glm::vec3* rotDeg, float blend)> attach;
    std::function<void(int child)>                  detach;
    // Scale a bone of `figure` and everything under it about the bone's own
    // origin, after the animation and the IK (game.boneScale). 1 takes it back.
    // False for an unknown object or bone.
    std::function<bool(int figure, const std::string& bone, float scale)> boneScale;
    // The rest (bind) pose of `figure`'s skeleton, every bone (game.skeleton). Empty
    // for an unknown object or a model without bones.
    std::function<std::vector<ScriptBone>(int figure)> skeleton;
    // Pose bones of `figure` from the script, after the animation, the IK and the
    // spring bones (game.setPose): each entry a bone (by its index in game.skeleton,
    // `name` unused) and where it is and how it is turned. Bones not given follow
    // their parents as the animation has them. Holds until the next call; an empty
    // list hands the figure back to its animation. False for an unknown object.
    std::function<bool(int figure, const std::vector<std::pair<int, ScriptBone>>& bones)> setPose;
    // Push a limb of `figure` (game.push, BonePush.hpp): bone `bone` struck at
    // world point `at`, that point to move at `vel` (world units / s); `joints`
    // ("name[:weight], ...", empty = the bone and the two above it) give way and
    // swing back on springs of `frequency` Hz and `damping`, at most `maxAngle`
    // degrees, the named joints below the bone lagging by `lag`. False for an
    // unknown object or bone, or when no named joint holds the bone.
    std::function<bool(int figure, const std::string& bone, glm::vec3 at, glm::vec3 vel,
                       const std::string& joints, float frequency, float damping, float maxAngle,
                       float lag)> push;
    // How far a pushed figure is turned off its pose now, degrees (game.pushAngle):
    // one bone, or (empty) the most any of its joints is. 0 at rest.
    std::function<float(int figure, const std::string& bone)> pushAngle;
    // Cut what hangs on a bone of `figure` off into a piece that falls on its own,
    // and take the bone away from the figure (game.sever). `at` and `normal`: the
    // cut, and which way the piece's cut face looks. False for an unknown object
    // or bone, a figure not drawn yet, or a bone without skin on it.
    std::function<bool(int figure, const std::string& bone, const ScriptSever& opts,
                       glm::vec3& at, glm::vec3& normal, int& piece)> sever;
    // A piece game.sever made, as it lies now (game.severPiece): its cut face,
    // which way that looks, and whether it has come to rest. False once gone.
    std::function<bool(int piece, glm::vec3& at, glm::vec3& normal, bool& resting)> severPiece;
    // A ray against a figure's skin as last drawn (game.rayFigure): the hit, the
    // normal there, the bone that carries it. False on a miss.
    std::function<bool(int figure, glm::vec3 origin, glm::vec3 dir, float maxT,
                       glm::vec3& hit, glm::vec3& normal, std::string& bone)> rayFigure;
    // The same ray, and a hole where it strikes (game.wound, Wounds.hpp): `radius`
    // metres; into one already there it grows that one, up to `most` metres.
    std::function<bool(int figure, glm::vec3 origin, glm::vec3 dir, float maxT, float radius, float most,
                       glm::vec3& hit, glm::vec3& normal, std::string& bone)> wound;
    // A point given in an object's own frame -- metres from its centre, turned
    // with it, not scaled -- in the world (the muzzle of a pistol in a hand).
    std::function<bool(int, glm::vec3 local, glm::vec3& world)> toWorld;

    // --- Animation state machines (AnimGraph.hpp) -------------------------
    // Driving an object's graph from a script: this is the point of the graph
    // having parameters at all. A trigger rings once and is cleared by the
    // transition that reads it, so a script may fire it on any frame without
    // knowing when the machine next steps.
    std::function<void(int, const std::string&)>          animTrigger;
    std::function<void(int, const std::string&, bool)>    animSetBool;
    std::function<void(int, const std::string&, float)>   animSetNumber;
    // The name of the state the object is in ("" when it has no graph running),
    // so a script can wait for a door to have finished opening.
    std::function<std::string(int)>                       animState;
    std::function<std::vector<int>(int)>            children;

    // --- Physics on a dynamic body (by entity id). No-ops on unknown ids. ------
    std::function<void(int, glm::vec3)> setVelocity;
    // An impulse on object `id` -- struck at `at` (world), when given: what turns
    // a hanging thing (Swing.hpp) as well as pushing it.
    std::function<void(int, glm::vec3, const glm::vec3* at)> applyImpulse;
    std::function<bool(int, glm::vec3&)> getVelocity;
    std::function<void(int, glm::vec3)> setAngularVelocity;

    // --- Assets ---------------------------------------------------------------
    // List every asset of `type` ("" = all types). findAsset resolves a file name
    // (or a relative path, or a GUID) to a GUID, optionally restricted to a type;
    // it returns "" when nothing matches.
    std::function<std::vector<ScriptAssetInfo>(const std::string& type)> assetList;
    std::function<std::string(const std::string& name, const std::string& type)> findAsset;
    std::function<bool(const std::string& id, ScriptAssetInfo&)> assetInfo;
    std::function<std::string(const std::string& id)> assetPath; // absolute path
    std::function<void()> refreshAssets;                         // rescan from disk

    // --- Models ---------------------------------------------------------------
    // Import a Model asset (name or GUID) into the model library and return its
    // runtime id (-1 on failure). Already-imported models are reused.
    std::function<int(const std::string& asset)> loadModel;
    std::function<bool(int, ScriptModelInfo&)>   modelInfo;

    // --- Materials ------------------------------------------------------------
    std::function<std::vector<ScriptMaterialInfo>()>            materialList;
    std::function<std::string(const std::string& name)>         findMaterial; // "" if absent
    std::function<bool(const std::string& id, ScriptMaterialInfo&)> materialInfo;
    std::function<std::string(const ScriptMaterialEdit&)>       createMaterial;
    std::function<bool(const std::string& id, const ScriptMaterialEdit&)> setMaterialProps;
    // Assign a library material to an entity / read back the assigned GUID.
    std::function<bool(int, const std::string& id)> setEntityMaterial;
    std::function<std::string(int)>                 entityMaterial;
    // Give this entity its own material tinted to `rgb` (creating one on first
    // use, reused afterwards), so recolouring one object never affects another.
    std::function<bool(int, glm::vec3)>             setEntityColor;

    // --- Lights ---------------------------------------------------------------
    std::function<bool(int, const ScriptLightEdit&)> setLight;
    std::function<bool(int, ScriptLightEdit&)>       getLight;   // fills every field
    // Any component's fields by key: the count set (-1 = the entity has no
    // component of that type), and every field of it.
    std::function<int(int, const std::string& type, const std::vector<ScriptField>&)> setComponent;
    std::function<bool(int, const std::string& type, std::vector<ScriptField>&)>      getComponent;
    // The look of rocket exhaust (ExhaustFx::Look) by field name, and how many
    // puffs of it there are right now.
    std::function<void(const std::vector<ScriptField>&)> exhaustLook;
    std::function<int()>                                 exhaustPuffs;

    // --- World ----------------------------------------------------------------
    std::function<float(float, float)> terrainHeight;
    // Water at a world XZ: a river's surface or the sea/lake level when the
    // ground is below it. False where it is dry.
    std::function<bool(float, float, float&)> waterAt;
    // The procedural forest: trees in a rectangle (x, y, z, scale each), and a
    // disc the forest stops growing in (a building went up there).
    std::function<void(glm::vec2 lo, glm::vec2 hi, std::vector<glm::vec4>& out)> trees;
    std::function<void(float x, float z, float r)> clearTrees;
    // A tree of the forest knocked over at (x, z): it tips over away along
    // (dx, dz) and lies there. False when no tree stands there.
    std::function<bool(float x, float z, float dx, float dz)> fellTree;
    // ...or set on fire: it chars over `seconds` and stands as a black snag.
    std::function<bool(float x, float z, float seconds)> burnTree;
    // Ray vs. the entity pick boxes. Returns the hit entity id (-1 = miss) and
    // fills the world-space hit point and distance.
    std::function<int(glm::vec3 origin, glm::vec3 dir, float maxDist,
                      glm::vec3& outHit, float& outDist)> raycast;
    // A figure walked through the physics world (game.moveCharacter): the first
    // call for an object makes its capsule, standing on whatever is under the
    // object; each call walks it at the horizontal velocity `vel` (x, z in m/s)
    // for `dt` and writes where its feet are now (world space), whether it
    // stands on something, and whether that something is the terrain. False when
    // there is no physics world (not playing) or no such object.
    std::function<bool(int id, glm::vec2 vel, float dt, glm::vec3& foot,
                       bool& onGround, bool& onTerrain)> moveCharacter;
    // ...and how far whatever it rides on (a tram, a platform) turned it in that
    // call, radians about +Y: a game turns the figure's facing along.
    float moveTurn = 0.0f;
    // ...and the size of the capsule it makes on the first call (game.moveCharacter's
    // fifth and sixth arguments): radius and height in metres; 0 = a person's (a third
    // of a metre across, as tall as the object up to 2.6 m).
    float moveRadius = 0.0f, moveHeight = 0.0f;
    // Drop an object's capsule again (a figure getting into a car, say).
    std::function<void(int id)> removeCharacter;
    // Scene vehicles from a script: a figure getting into a car and out again.
    // spawnVehicle puts the object's Vehicle into the physics world without
    // driving it (parked, handbrake on) -- true when it is there now; there is
    // one physics car per world, so asking for a second one is false.
    // driveVehicle does the same and hands the player's controls to it (what V
    // does with the nearest one); leaveVehicle takes them back and leaves the
    // car braking where it is. drivenVehicle: the object being driven (-1 none)
    // with its speed (m/s, + forward), steering (-1 left .. 1 right) and
    // throttle (-1 .. 1), for a steering wheel and pedals that move.
    struct DrivenVehicle {
        int   id       = -1;
        float speed    = 0.0f;
        float steer    = 0.0f;
        float throttle = 0.0f;
    };
    std::function<bool(int id)>      spawnVehicle;
    std::function<bool(int id)>      driveVehicle;
    std::function<void()>            leaveVehicle;
    std::function<DrivenVehicle()>   drivenVehicle;
    // A ray through the physics world and the terrain as it is DRAWN (the
    // terrain's own collider is coarse): the first thing it meets within
    // `maxDist`. False on a miss.
    std::function<bool(glm::vec3 origin, glm::vec3 dir, float maxDist,
                       ScriptRayHit& out)> castRay;
    // Frame the orbit camera for this frame (CameraSystem::frameOrbit).
    std::function<void(float weight, float dist, float side, float up, float fov)> orbitFrame;
    // A hand of figure `id` (0 left, 1 right) -- or a foot (2 left, 3 right) --
    // to a point in the world, this frame, `weight` of the way from where the
    // animation has it (game.reach; LimbIK.hpp).
    std::function<void(int id, int side, glm::vec3 target, float weight)> reach;
    // An image where something hit (game.decal): at `pos` on a surface with
    // normal `normal`, `size` across, in library material `material` ("" = the
    // engine's bullet hole), turned `spin` degrees. False when nothing that
    // stands still is there (Decals.hpp).
    std::function<bool(glm::vec3 pos, glm::vec3 normal, float size, const std::string& material,
                       float spin)> decal;
    // Glass broken where a shot struck it (game.shatter; Shatter.hpp): object
    // `id` (-1: whatever is there, as castRay reports the world) at `pos`, the
    // shot going `dir`, `strength` 1 for a bullet. False when there is no glass.
    std::function<bool(int id, glm::vec3 pos, glm::vec3 dir, float strength)> shatter;
    // Replay an object's Particle burst where it stands now (an impact, a flash).
    std::function<void(int id)> emit;
    // An object's Door component (game.door): `setOpen` 1 opens it, 0 closes it,
    // -1 only asks. Reports how far open it is (0..1) and where it is headed.
    // False when the object has no Door.
    std::function<bool(int id, int setOpen, float& t, bool& open)> door;
    // The walking player set down elsewhere (game.teleport): feet at `foot`, at rest, and -- when
    // `hasYaw` -- looking along `yaw` (degrees, as the camera: 0 = +X, 90 = +Z). False when there
    // is no walker (outside Play, or a scene without one).
    std::function<bool(glm::vec3 foot, bool hasYaw, float yaw)> teleport;
    // What a thing let go of at `from` comes to rest on, straight down within
    // `maxDist`: a road, a bridge deck, a floor -- or the terrain as it is
    // DRAWN (never below it). False when nothing is there.
    std::function<bool(glm::vec3 from, float maxDist, float& outY)> groundHeight;
    // The towns as somewhere to go (TownNav.hpp): every named place, a way on
    // foot over the pavements and crossings, and the street nearest a point
    // ("" when none is named within maxDist).
    std::function<std::vector<ScriptPlace>()>                          townPlaces;
    std::function<std::vector<glm::vec3>(glm::vec2 from, glm::vec2 to)> townPath;
    std::function<std::string(glm::vec2 p, float maxDist, float& dist)> streetAt;
    // Load another scene of the open project by name (deferred to frame end).
    std::function<void(const std::string&)> loadScene;
    // The open scene's name, as loadScene takes it ("" = never saved), and the
    // one after it in Game Settings' scene order ("" = none).
    std::function<std::string()> currentScene;
    std::function<std::string()> nextScene;
    // Play again from how the scene stood when Play began (deferred): the
    // overlay's Restart. Unsaved editor edits survive it, the file is not read.
    std::function<void()> restart;
    // Leave the game (deferred): the player closes, the editor drops out of Play.
    std::function<void()> quit;
    // Whose saves game.saveData / game.loadData keep (SaveData.hpp): the game
    // being played, set by the host when Play starts. Empty = "default".
    std::string saveGame;
    // Where `require` finds a script's modules: the folder its scripts live in
    // (the project's scripts/, or the bundled one). Set when Play starts.
    std::string scriptsDir;
    // Print a line to the console / editor log.
    std::function<void(const std::string&)> log;

    // --- Audio ----------------------------------------------------------------
    // Play a one-shot sound file from the project's sounds/ folder.
    std::function<void(const std::string&)> playSound;
    // game.sound: a one-shot at a volume and pitch, and -- with `pos` -- heard
    // from a place in the world, full within nearM, silent past farM. `channel`
    // names the mixer channel ("" = SFX).
    std::function<void(const std::string&, float volume, float pitch, const glm::vec3* pos,
                       float nearM, float farM, const std::string& channel)> playSoundEx;
    // game.loop / game.stopLoop: a looping voice a script holds by `key`, its
    // volume, pitch and place set anew on every call (see ScriptSfx::loop).
    std::function<void(const std::string& key, const std::string& sound, float volume,
                       float pitch, const glm::vec3* pos, float nearM, float farM,
                       const std::string& channel)> loopSound;
    std::function<void(const std::string& key)> stopLoop;

    // Start / stop an entity's AudioSource component by id (game.playAudio /
    // game.stopAudio). No-ops on ids without an AudioSource.
    std::function<void(int)> playAudio;
    std::function<void(int)> stopAudio;
    // Run one of the scene's sequences by name from the top (game.playSequence;
    // false = no such sequence), stop the one running (game.stopSequence), and
    // where its playhead is (game.sequenceTime; < 0 = none is running).
    std::function<bool(const std::string&)> playSequence;
    std::function<void()>                   stopSequence;
    std::function<float()>                  sequenceTime;
    // The Synth components' players, for the `synth` table (synth.noteOn,
    // synth.playMidi, ...). Null = every synth.* call is a no-op returning false.
    SynthSystem* synths = nullptr;
    // The Song Player components' songs, for the `song` table (song.play,
    // song.mute, song.bar, ...). Null = every song.* call a no-op.
    SongSystem* songs = nullptr;
    // The game's song with its clock and filter, for the `music` table
    // (music.play, music.time, music.analyze, ...). Null = every call a no-op.
    MusicSystem* music = nullptr;

    // --- Shared game state ----------------------------------------------------
    // Lua script environments are per-entity (isolated), so shared state like the
    // score lives here and is reached via game.addScore / game.getScore /
    // game.setHud.
    int         score = 0;
    std::string hud;

    // --- Script-drawn HUD -----------------------------------------------------
    // Cleared by the host before the scripts tick each frame, drawn after the
    // frame is rendered, so what a script queued is exactly one frame's HUD.
    std::vector<ScriptHudCmd> hudCmds;
    // game.setCrosshair: a game that draws its own HUD has no use for the
    // editor's aiming cross. Reset to shown whenever Play starts.
    bool crosshair = true;
    // game.rest: nothing in this game moves on its own this frame, so the next
    // one may wait for input -- at most `restFps` frames a second (0 = run
    // free). Asked for anew every frame; the main loop takes it and clears it,
    // so a script that stops asking (or stops running) is back at full rate.
    float restFps = 0.0f;
    // Width/height in HUD units of a line of text at `size` (see ScriptHudCmd).
    std::function<glm::vec2(const std::string&, float size, bool bold)> measureText;
    // A Texture asset (file name or GUID) loaded for the HUD (see ScriptImage).
    std::function<bool(const std::string&, ScriptImage&)> hudImage;
    // Where a world point lands on the HUD canvas; false when it is behind the eye.
    std::function<bool(glm::vec3, glm::vec2&)> worldToHud;
};
