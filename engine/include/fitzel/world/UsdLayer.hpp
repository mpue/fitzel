#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Universal Scene Description, the layer level: what one .usda, .usdc or the
// root of a .usdz says, as fields on specs at paths -- Pixar's Sdf data model,
// which the text format and the binary "crate" format both write down. Both
// readers fill the same Layer, both writers take one, so a file can be turned
// from one form into the other (usdcheck does) and the stage above never knows
// which it was read from.
//
// The stage (Stage, openStage) is the layers composed: sublayers stacked,
// references and payloads pulled in, variants selected, classes inherited --
// the prims a USD viewer would show, with each property's strongest opinion.
// Enough of USD for models to come in from Blender, Houdini, Omniverse, Maya,
// Apple's Reality tools and Pixar's own sample sets; what is left out (value
// clips, relocates, splines) says so in Stage::warnings rather than failing.
// Time samples arrive in the stage's time: moved by the offsets of sublayers
// and references, rescaled between layers of other time codes per second.
//
// Model.hpp's loaders take the stage from here and turn its meshes into
// ModelData (Usd.hpp); the exporter goes the other way.
namespace fitzel::usd {

// An edit to a list, as USD composes them: `explicitItems` replaces what weaker
// opinions said, the others edit it.
template <class T>
struct ListOp {
    bool           isExplicit = false;
    std::vector<T> explicitItems, added, prepended, appended, deleted, ordered;

    bool empty() const {
        return !isExplicit && explicitItems.empty() && added.empty() && prepended.empty() &&
               appended.empty() && deleted.empty();
    }
    // The list this edit leaves when laid over `weaker`.
    std::vector<T> apply(std::vector<T> weaker) const {
        if (isExplicit) return explicitItems;
        const auto erase = [&](const T& v) {
            for (auto it = weaker.begin(); it != weaker.end();)
                it = (*it == v) ? weaker.erase(it) : it + 1;
        };
        for (const T& d : deleted) erase(d);
        for (const T& a : added) {
            bool there = false;
            for (const T& w : weaker) there = there || (w == a);
            if (!there) weaker.push_back(a);
        }
        for (auto it = prepended.rbegin(); it != prepended.rend(); ++it) {
            erase(*it);
            weaker.insert(weaker.begin(), *it);
        }
        for (const T& a : appended) {
            erase(a);
            weaker.push_back(a);
        }
        return weaker;
    }
};

// A reference or a payload: a prim of another layer (or of this one, when
// `asset` is empty) brought in at the prim that names it. An empty `prim` is
// the other layer's defaultPrim.
struct Reference {
    std::string asset;
    std::string prim;
    double      offset = 0.0;
    double      scale  = 1.0;
    bool operator==(const Reference& o) const { return asset == o.asset && prim == o.prim; }
};

// One field's value. Numbers of every kind -- bools, ints, halves, floats,
// doubles, vectors, quaternions, matrices, and arrays of them -- are kept as
// doubles in `num`, `width` per element; strings, tokens and asset paths in
// `str`. `type` is USD's own name for it ("point3f[]", "token", "matrix4d"),
// which is what a writer writes and what tells a float3 from a color3f.
// Quaternions are (w, x, y, z) as USDA writes them; matrices row by row as
// USD stores them (glm::make_mat4 of the 16 gives the column-vector matrix).
struct Value {
    enum class Kind : std::uint8_t {
        Empty,      // nothing authored
        Block,      // authored as None: "no value", stronger than any weaker one
        Number,     // num
        String,     // str: a string, token or asset path (or an array of them)
        Path,       // str: one path or a vector of them
        Dict,       // more->dict
        TokenOp,    // more->op: a token / string / path list op (paths absolute)
        PathOp,
        RefOp,      // more->refs: references or payloads
        Samples,    // more->samples: time samples
        Selection,  // more->dict, every value a String: variant selections
        Enum,       // str[0]: a specifier, variability or permission ("def", "uniform")
    };
    struct More;

    Kind                     kind  = Kind::Empty;
    bool                     array = false;
    std::uint8_t             width = 1;
    std::string              type;
    std::vector<double>      num;
    std::vector<std::string> str;
    std::shared_ptr<More>    more;

    bool empty() const { return kind == Kind::Empty; }
    // Element count (array length, or 1 for a scalar).
    std::size_t count() const;
    double             number(std::size_t i = 0, double fallback = 0.0) const;
    const std::string& text(std::size_t i = 0) const;

    static Value block();
    static Value boolean(bool b);
    static Value integer(long long v, const std::string& type = "int");
    static Value real(double v, const std::string& type = "double");
    static Value numbers(std::vector<double> v, int width, const std::string& type, bool array);
    static Value string(const std::string& s, const std::string& type = "string");
    static Value strings(std::vector<std::string> s, const std::string& type);  // an array (token[], asset[], ...)
    static Value tokenVector(std::vector<std::string> s);                       // field-level token vector
    static Value path(const std::string& p);
    static Value paths(std::vector<std::string> p);
    static Value enumerant(const std::string& e, const std::string& type);
    static Value tokenOp(ListOp<std::string> op, const std::string& type = "tokenListOp");
    static Value pathOp(ListOp<std::string> op);
    static Value refOp(ListOp<Reference> op, const std::string& type = "referenceListOp");
    static Value dict(std::vector<std::pair<std::string, Value>> d);
    static Value selections(std::vector<std::pair<std::string, std::string>> sel);
    static Value samples(std::vector<std::pair<double, Value>> s);
};

struct Value::More {
    std::vector<std::pair<std::string, Value>> dict;
    ListOp<std::string>                        op;
    ListOp<Reference>                          refs;
    std::vector<std::pair<double, Value>>      samples;
};

// What a spec is. The numbers are Sdf's, as the crate format stores them.
enum class SpecType : std::uint8_t {
    Unknown = 0, Attribute = 1, Connection = 2, Expression = 3, Mapper = 4, MapperArg = 5,
    Prim = 6, PseudoRoot = 7, Relationship = 8, RelationshipTarget = 9, Variant = 10,
    VariantSet = 11,
};

// The fields authored at one path. Few per spec, so a list.
struct Spec {
    SpecType                                   type = SpecType::Unknown;
    std::vector<std::pair<std::string, Value>> fields;

    const Value* get(const std::string& name) const;
    Value&       set(const std::string& name);   // added at the end when new
};

// One layer. Paths are Sdf's text: "/" is the layer itself (its metadata),
// "/World/Car" a prim, "/World/Car.xformOp:translate" a property,
// "/World/Car{look=red}" the red variant of the look set and
// "/World/Car{look=red}Paint" a prim inside it.
struct Layer {
    std::string                           id;   // where it came from (see Resolver)
    std::unordered_map<std::string, Spec> specs;

    const Spec* spec(const std::string& path) const;
    Spec&       make(const std::string& path, SpecType type);
};

// Path text helpers.
std::string childPath(const std::string& prim, const std::string& name);
std::string propertyPath(const std::string& prim, const std::string& name);
std::string parentPath(const std::string& path);
std::string pathName(const std::string& path);        // last element, without '.' or '{'
std::string stripVariants(const std::string& path);   // "/A{v=x}B" -> "/A/B"

// --- Reading and writing one layer ----------------------------------------------
// Each returns false with `err` set (and leaves what it read in `out`).

// USDA text, "#usda 1.0" first.
bool parseUsda(const std::string& text, Layer& out, std::string& err);
// The crate format, "PXR-USDC" first (versions 0.4.0 and later).
bool readUsdc(const std::uint8_t* data, std::size_t size, Layer& out, std::string& err);
// Either of the two, told apart by their first bytes.
bool readLayer(const std::vector<std::uint8_t>& bytes, Layer& out, std::string& err);

// USDA text of a layer: prims in primChildren order, properties in theirs.
std::string writeUsda(const Layer& layer);
// The crate form of a layer (version 0.8.0, what OpenUSD writes by default).
std::vector<std::uint8_t> writeUsdc(const Layer& layer);

// --- Packages and where files come from ------------------------------------------
// A .usdz is a zip whose first file is the root layer, stored, each file's data
// on a 64-byte boundary so it can be mapped. Its files are named as USD names
// them: "dir/car.usdz[textures/paint.png]".

struct PackageFile {
    std::string               name;   // inside the package, '/' separated
    std::vector<std::uint8_t> data;
};
// The bytes of a .usdz, files in order (the root layer first).
std::vector<std::uint8_t> writeUsdz(const std::vector<PackageFile>& files);
// The files of one, in order. False if it is not a zip.
bool readUsdz(const std::vector<std::uint8_t>& zip, std::vector<PackageFile>& out, std::string& err);

// Turns the asset paths a layer names into identifiers and identifiers into
// bytes. Plain files through the engine's VFS (so an exported game reads them
// from its archive), packages opened once and kept.
class Resolver {
public:
    // `assetPath` as a layer at `anchor` wrote it ("./tex.png", "../a.usd",
    // "@/abs/b.usda@" without the @s). Empty for an empty path.
    std::string resolve(const std::string& anchor, const std::string& assetPath) const;
    // The bytes of an identifier, a package's inner file included. Empty when
    // it cannot be read.
    std::vector<std::uint8_t> read(const std::string& id);
    // A .usdz's root layer, as an identifier.
    std::string packageRoot(const std::string& usdzId);
    // Instead of the VFS: tests read from memory.
    std::function<std::vector<std::uint8_t>(const std::string&)> readFile;

private:
    struct Package {
        std::vector<PackageFile> files;
        bool                     ok = false;
    };
    Package& package(const std::string& id);
    std::unordered_map<std::string, Package> packages_;
};

// The asset paths a layer names, as written: sublayers, references, payloads
// and asset-valued attributes (its textures).
std::vector<std::string> assetPaths(const Layer& layer);
// Every file the layer at `path` needs, transitively, resolved: other layers,
// textures, packages (a .usdz is one file and needs nothing beside it).
// Without `path` itself. For shipping a model with what hangs off it.
std::vector<std::string> dependencies(const std::string& path);

// --- The composed stage ------------------------------------------------------------

// One property as the stage sees it: the strongest default and the strongest
// time samples, the composed connections (attributes) or targets
// (relationships) in the stage's own namespace, and the metadata that matters
// for geometry. Asset values are already resolved to identifiers.
struct Property {
    std::string              name;
    std::string              typeName;          // "point3f[]", "" for a relationship
    bool                     relationship = false;
    bool                     uniform = false;
    Value                    value;             // default (Empty or Block when none)
    Value                    samples;           // timeSamples (Empty when none)
    std::vector<std::string> targets;           // connections or relationship targets
    std::string              interpolation;     // primvars
    int                      elementSize = 1;
    std::string              colorSpace;

    bool authored() const { return (!value.empty() && value.kind != Value::Kind::Block) || !samples.empty(); }
    // The value at time `t`: a sample held from the one before (or after the
    // last / before the first), else the default.
    const Value& at(double t) const;
};

struct Prim {
    std::string                name;
    std::string                path;
    std::string                typeName;
    std::string                specifier = "over";   // "def", "over", "class"
    std::string                typeLayer;            // the layer whose opinion gave the type
    std::string                kind;
    bool                       active = true;
    bool                       instanceable = false;
    std::vector<std::string>   apiSchemas;
    int                        parent = -1;
    std::vector<int>           children;
    std::vector<Property>      properties;
    std::unordered_map<std::string, int> propIndex;

    const Property* prop(const std::string& name) const;
    bool            defined() const { return specifier == "def"; }
};

struct Stage {
    std::vector<Prim> prims;                         // [0] is the pseudo-root "/"
    std::unordered_map<std::string, int> byPath;
    std::string upAxis        = "Y";
    double      metersPerUnit = 0.01;                // USD's fallback is centimetres
    bool        metersAuthored = false;
    std::string defaultPrim;
    double      startTime = 0.0;
    double      timeCodesPerSecond = 24.0;
    std::string rootId;
    std::vector<std::string> warnings;
    Resolver    resolver;                            // reads the textures the stage names

    const Prim* find(const std::string& path) const;
};

// Open and compose `path` (.usd, .usda, .usdc or .usdz). False with `err` set
// when the root layer cannot be read; anything below it that cannot be (a
// missing reference) is a warning.
bool openStage(const std::string& path, Stage& out, std::string& err);
// The same from a layer already in memory (tests): `rootId` anchors relative
// paths, `resolver` reads what it references.
bool composeStage(const Layer& root, Resolver resolver, Stage& out, std::string& err);

} // namespace fitzel::usd
