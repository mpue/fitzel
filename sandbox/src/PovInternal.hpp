#pragma once

// The POV-Ray importer's insides (PovImport.hpp): the scene as the parser
// leaves it (PovParse.cpp) and the writer turns into Strahl (PovEmit.cpp).

#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "PovImport.hpp"

namespace strahl::pov {

struct PLoc {
    int file = -1;      // index into Scene::files
    int line = 0, col = 0;
};

struct PovError : std::runtime_error {
    PLoc loc;
    PovError(const PLoc& l, const std::string& msg) : std::runtime_error(msg), loc(l) {}
};

// --- Transforms ----------------------------------------------------------------
// Kept as the steps they were written as, so the script says rotate: [0, 45, 0]
// where the scene said rotate y*45, and as the matrix they make.
struct XfOp {
    enum Kind { Translate, Rotate, Scale, Matrix } kind = Translate;
    glm::dvec3 v{0.0};
    glm::dmat4 m{1.0};   // Matrix
    glm::dmat4 matrix() const;
};

struct Xf {
    std::vector<XfOp> ops;
    glm::dmat4 m{1.0};
    void push(const XfOp& op);
    void then(const Xf& o) { for (const XfOp& op : o.ops) push(op); }
    bool empty() const { return ops.empty(); }
};

// --- Functions (function { }) -------------------------------------------------------
struct PFunc;
struct Pig;

struct FNode {
    enum K { Num, Param, Unary, Binary, Ternary, Call, Member } k = Num;
    double num = 0.0;
    int    index = 0;                     // Param: which parameter
    std::string op;                       // Unary/Binary: "-", "!", "+", "*", "<", "&" ...; Call: built-in; Member: component
    std::shared_ptr<const PFunc> fn;      // Call: a user function (or one of functions.inc)
    std::vector<std::shared_ptr<const FNode>> args;
};
using FNodeP = std::shared_ptr<const FNode>;

struct PFunc {
    enum Kind { Expr, Internal, Pigment, Pattern } kind = Expr;
    std::vector<std::string> params{"x", "y", "z"};
    FNodeP body;                          // Expr
    std::string internal;                 // Internal: f_sphere, f_noise3d ... (the name it was declared as)
    std::shared_ptr<const Pig> pigment;   // Pigment / Pattern
    std::string name;                     // the identifier it was declared as
    PLoc loc;
};

// --- Pigments, normals, textures ------------------------------------------------
struct Colour {
    double c[5] = {0, 0, 0, 0, 0};       // r g b filter transmit
    glm::dvec3 rgb() const { return {c[0], c[1], c[2]}; }
    bool operator==(const Colour& o) const {
        for (int i = 0; i < 5; ++i) if (c[i] != o.c[i]) return false;
        return true;
    }
};

struct Finish {
    double ambient = 0.1, diffuse = 0.6, brilliance = 1.0;
    double phong = 0.0, phongSize = 40.0, specular = 0.0, roughness = 0.05;
    double reflMin = 0.0, reflMax = 0.0;
    bool   reflFresnel = false, metallic = false, conserve = false;
    double reflMetallic = 0.0, reflFalloff = 1.0;
    glm::dvec3 reflTint{1.0};             // its colour, the brightest channel 1
    glm::dvec3 emission{0.0};
    glm::dvec3 ambientColor{0.1};
    bool   ambientSet = false;
    double oldIor = 0.0;                  // POV-Ray 3.0 kept the ior here
    double crand = 0.0;                   // grain, taken off the diffuse light
};

struct Interior {
    double ior = 1.0, fadeDistance = 0.0, fadePower = 0.0, dispersion = 1.0;
    glm::dvec3 fadeColor{0.0};
    bool media = false;
};

enum Wave { WaveDefault, WaveRamp, WaveTriangle, WaveSine, WaveScallop, WaveCubic, WavePoly };

// warp { }: the point moved on the way to the pattern, after the first `at`
// of the node's transforms have been undone last.
struct Warp {
    enum Kind { Turbulence, Repeat } kind = Turbulence;
    glm::dvec3 turb{0.0};
    int    octaves = 6;
    double omega = 0.5, lambda = 2.0;
    int    axis = 0;                      // Repeat
    double width = 1.0;
    glm::dvec3 offset{0.0}, flip{0.0};
    std::size_t at = 0;
};

struct Pattern {
    std::string type;                     // "" : none (a plain colour, a plain texture)
    glm::dvec3 vec{0.0, 1.0, 0.0};        // gradient's direction, a slope's
    double f[4] = {0, 0, 0, 0};           // agate_turb; crackle metric/offset; brick mortar; arms ...
    glm::dvec3 v2{0.0};                   // brick size, crackle form
    bool solid = false;
    glm::dvec3 turb{0.0};
    int    octaves = 6;
    double omega = 0.5, lambda = 2.0;
    double frequency = 1.0, phase = 0.0;
    Wave   wave = WaveDefault;
    double exponent = 1.0;
    std::shared_ptr<const PFunc> function;     // function pattern
    std::shared_ptr<const Pig>   pigment;      // pigment_pattern
    // image_map / bump_map / image_pattern
    std::string image;
    int    mapType = 0;
    bool   once = false, interpolate = false;
    double filterAll = 0.0, transmitAll = 0.0;
    double bumpSize = -1.0;               // bump_map { bump_size }, -1: not given
    bool   uvMapping = false;
    std::vector<Warp> warps;
};

// A pigment, a normal or a texture: they are built alike (a pattern and a map
// of what it chooses between, or something plain) and nest in each other's
// maps. Shared and never changed once made: a modification copies.
struct Pig {
    enum Kind { Pigment, Normal, Texture } kind = Pigment;
    Xf      xf;                           // transforms: this node's own space -> where it is used
    Pattern pat;
    // A pigment: a plain colour when the pattern is empty.
    Colour  color;
    // Maps: a colour map (node empty) or a pigment/normal/texture map.
    struct Entry {
        double v = 0.0;
        Colour c;
        std::shared_ptr<const Pig> node;
    };
    std::vector<Entry> map;
    // checker / hexagon / brick: the two or three things they alternate.
    std::vector<std::shared_ptr<const Pig>> list;
    // A normal: how strong (bump_size, the number after the pattern).
    double  amount = 0.5;
    // A texture.
    std::shared_ptr<const Pig>    pigment, normal;
    std::shared_ptr<const Finish> finish;
    std::vector<std::shared_ptr<const Pig>> layers;   // a layered texture, bottom first (this one on top)
    // Where it came from, for the writer: the name it was declared under, or
    // the declared node this is a moved copy of (only transforms added since).
    std::string name;
    std::shared_ptr<const Pig> origin;
    PLoc loc;

    bool plain() const { return pat.type.empty() && list.empty(); }
};
using PigP = std::shared_ptr<const Pig>;

// --- Objects ---------------------------------------------------------------------
struct PObj;
using PObjP = std::shared_ptr<PObj>;

struct BlobPart {
    bool cylinder = false;
    glm::dvec3 a{0.0}, b{0.0};
    double radius = 1.0, strength = 1.0;
    Xf xf;
    std::shared_ptr<const Pig> texture;
};

struct TexUse {
    PigP tex;
    glm::dmat4 before{1.0};               // the object's own transforms when it was given
};

struct PObj {
    std::string kind;                      // sphere ... union ... light_source; "ref": a copy of a declared object
    // Geometry, by kind (PovParse.cpp says which is which).
    std::vector<double>     f;
    std::vector<glm::dvec3> v;
    std::vector<glm::dvec3> pts;          // lathe/sor/prism points (x, y), sphere_sweep (x, y, z) and radii in w
    std::vector<double>     radii;
    std::string             spline;       // linear_spline, cubic_spline ...
    std::string             sweep;        // prism: linear_sweep / conic_sweep
    std::shared_ptr<const PFunc> function;
    std::vector<BlobPart>   blob;
    int  order = 0;                       // poly
    bool open = false, sphereBound = false, smooth = false;
    bool maxGradientSet = false, accuracySet = false;
    // Meshes: vertices, optional normals and uvs, triangles.
    std::vector<glm::dvec3> verts, normals;
    std::vector<glm::dvec2> uvs;
    std::vector<glm::ivec3> tris, triNormals, triUvs;
    std::vector<int>        triTex;       // per triangle: index into texList, -1 the mesh's own
    std::vector<PigP>       texList;
    std::string             file;         // height_field image, text's font
    std::string             text;         // text
    int                     resX = 0, resY = 0;   // height_field of a function: its cells
    std::vector<std::shared_ptr<const PFunc>> functions;   // parametric: x, y, z of (u, v)
    // Lights.
    glm::dvec3 color{1.0};
    bool spot = false, parallel = false, shadowless = false, area = false, cylinderLight = false;
    glm::dvec3 pointAt{0.0}, area1{0.0}, area2{0.0};
    double spotRadius = 30.0, falloff = 45.0, tightness = 0.0;
    double fadeDistance = 0.0, fadePower = 0.0;
    // CSG and groups.
    std::vector<PObjP> children;
    // A copy of a declared object.
    std::shared_ptr<const PObj> base;
    // What every object takes.
    Xf xf;
    std::vector<TexUse> textures;          // layered when more than one
    std::shared_ptr<const Interior> interior;
    std::vector<PObjP> clip;               // clipped_by
    std::vector<glm::dmat4> clipBefore;    // and the object's own transforms when it was given
    std::vector<PObjP> bound;              // bounded_by: only its size, and for clipped_by { bounded_by }
    bool inverse = false, noShadow = false, noImage = false, noReflection = false;
    std::string name;                      // declared under
    PLoc loc;
};

struct PCamera {
    glm::dvec3 location{0, 0, 0}, lookAt{0, 0, 1}, right{1.33, 0, 0}, up{0, 1, 0}, direction{0, 0, 1},
               sky{0, 1, 0};
    double angle = 0.0;                    // horizontal, 0: from direction
    bool   lookAtSet = false, angleSet = false, sized = false;   // sized: right or up given
    double aperture = 0.0;
    glm::dvec3 focalPoint{0.0};
    bool   focalSet = false;
    std::string type = "perspective";
    Xf xf;
    PLoc loc;
};

// Something the scene declared, in the order it did: what the writer may
// give a name in the script.
struct Decl {
    std::string name;
    std::shared_ptr<const void> what;     // PObj, Pig, PFunc
    enum Kind { Object, Pigment, Normal, Texture, Function } kind = Object;
    int file = 0;                         // index into Scene::files
};

struct Scene {
    std::vector<std::string> files;        // PLoc::file -> path
    std::vector<PObjP> items;              // what the scene placed, in order
    std::shared_ptr<PCamera> camera;
    bool   backgroundSet = false;
    Colour background;
    std::vector<PigP> skySphere;           // its pigments, the last on top
    Xf     skyXf;
    // fog
    bool   fog = false;
    double fogDistance = 0.0, fogOffset = 0.0, fogAlt = 0.0;
    int    fogType = 1;
    Colour fogColor;
    // global_settings
    double assumedGamma = 0.0;             // 0: not given
    double version = 3.7;
    bool   versionSet = false;
    bool   radiosity = false;
    int    maxTraceLevel = 5;
    glm::dvec3 ambientLight{1.0};
    PigP   defaultTexture;
    std::vector<Decl> decls;
    std::vector<std::string> warnings;
    int width = 1024, height = 768;
    bool sizeFromRightUp = true;

    // Colours as the scene wrote them are linear light (assumed_gamma 1, the
    // rule from POV-Ray 3.7 on), or as shown on the screen (older scenes).
    bool linearColours() const {
        if (assumedGamma > 0.0) return assumedGamma < 1.5;
        return version >= 3.7;
    }
};

// The box an object fills, its own transforms included; false when it goes on
// for ever (a plane, an unbounded quadric).
bool bounds(const PObj& o, glm::dvec3& lo, glm::dvec3& hi);

// Parse a scene. Throws PovError.
void parse(Scene& scene, const std::string& source, const std::filesystem::path& file,
           const ImportOptions& options, std::vector<std::filesystem::path>& filesRead);

// An object's geometry while the scene is being read, for trace() and inside().
class Query {
public:
    Query(const std::shared_ptr<const PObj>& object, const Scene& from, const ImportOptions& options);
    ~Query();
    // Where a ray from `start` first meets it, and the normal there.
    bool trace(const glm::dvec3& start, const glm::dvec3& dir, glm::dvec3& at, glm::dvec3& normal) const;
    bool inside(const glm::dvec3& p) const;
    std::string error;   // why it has none
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

// A function the scene evaluates while it is being read, for those that are
// worked out by the library (f_noise3d, a pigment ...): `more` are the
// arguments after x, y and z.
class FunctionQuery {
public:
    FunctionQuery(const std::shared_ptr<const PFunc>& f, const std::vector<double>& more, const Scene& from,
                  const ImportOptions& options);
    ~FunctionQuery();
    glm::dvec3 eval(const glm::dvec3& p) const;   // a number in all three
    std::string error;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

// Write the Strahl script for a parsed scene; its long lists into `data` when
// there is one and options name it.
std::string emit(Scene& scene, const std::filesystem::path& file, const ImportOptions& options,
                 int& objects, int& lights, int& textures, std::string* data = nullptr);

} // namespace strahl::pov
