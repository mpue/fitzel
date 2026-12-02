// The crate format (.usdc) read into a Layer (UsdLayer.hpp).
//
// A crate file is the Sdf data model laid out flat: a table of tokens, the
// fields (a name and a value each), sets of fields, a tree of paths and the
// specs, each spec a path, a type and a set of fields. Values that fit in 48
// bits sit in the field itself; the rest are stored once elsewhere in the file
// and the field says where. The structural tables are LZ4-compressed, integer
// tables delta-coded first.
//
// Everything is bounds-checked against the file: a count read from a corrupt or
// hostile file is never trusted with an allocation it cannot fill.
#include <fitzel/world/UsdLayer.hpp>

#include <cmath>
#include <cstring>
#include <stdexcept>

#include "UsdCrate.hpp"

namespace fitzel::usd {
namespace {

using namespace crate;

struct Corrupt : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Reader {
public:
    Reader(const std::uint8_t* d, std::size_t n) : d_(d), n_(n) {}

    void read(Layer& out) {
        if (n_ < 88 || std::memcmp(d_, "PXR-USDC", 8) != 0) throw Corrupt("not a crate file");
        ver_[0] = d_[8];
        ver_[1] = d_[9];
        ver_[2] = d_[10];
        if (ver_[0] == 0 && ver_[1] < 4)
            throw Corrupt("crate version 0." + std::to_string(ver_[1]) + " is older than this reader (0.4)");
        p_ = 16;
        const std::uint64_t toc = u64();
        seek(toc);
        const std::uint64_t nSections = u64();
        if (nSections > 64) throw Corrupt("table of contents");
        struct Section { std::string name; std::uint64_t start = 0, size = 0; };
        std::vector<Section> sections;
        for (std::uint64_t i = 0; i < nSections; ++i) {
            need(32);
            Section s;
            s.name.assign(reinterpret_cast<const char*>(d_ + p_), strnlen(reinterpret_cast<const char*>(d_ + p_), 16));
            p_ += 16;
            s.start = u64();
            s.size  = u64();
            sections.push_back(std::move(s));
        }
        const auto at = [&](const char* name) -> bool {
            for (const Section& s : sections)
                if (s.name == name) {
                    seek(s.start);
                    return true;
                }
            return false;
        };
        if (at("TOKENS")) readTokens();
        if (at("STRINGS")) {
            const std::uint64_t n = count(4);
            strings_.resize(n);
            for (auto& s : strings_) s = u32();
        }
        if (at("FIELDS")) readFields();
        if (at("FIELDSETS")) {
            const std::uint64_t n = u64();
            fieldSets_ = ints32(n);
        }
        if (at("PATHS")) readPaths();
        if (!at("SPECS")) throw Corrupt("no SPECS section");
        readSpecs(out);
    }

private:
    // --- the cursor ------------------------------------------------------------------
    void need(std::size_t k) const {
        if (p_ > n_ || n_ - p_ < k) throw Corrupt("truncated");
    }
    void seek(std::uint64_t p) {
        if (p > n_) throw Corrupt("offset past the end");
        p_ = static_cast<std::size_t>(p);
    }
    template <class T>
    T get() {
        need(sizeof(T));
        T v;
        std::memcpy(&v, d_ + p_, sizeof(T));
        p_ += sizeof(T);
        return v;
    }
    std::uint8_t  u8()  { return get<std::uint8_t>(); }
    std::uint32_t u32() { return get<std::uint32_t>(); }
    std::uint64_t u64() { return get<std::uint64_t>(); }
    std::int64_t  i64() { return get<std::int64_t>(); }
    double        f64() { return get<double>(); }

    // A count of elements of `elem` bytes each that the rest of the file can hold.
    std::uint64_t count(std::size_t elem) {
        const std::uint64_t c = u64();
        if (elem && c > (n_ - p_) / elem) throw Corrupt("count larger than the file");
        return c;
    }
    // An array's length: 64 bits from version 0.7, before that a rank and 32 bits.
    std::uint64_t arrayLength(std::size_t elemMin) {
        std::uint64_t c;
        if (ver_[0] == 0 && ver_[1] < 7) {
            u32();
            c = u32();
        } else {
            c = u64();
        }
        if (elemMin && c > (n_ - p_) / elemMin) throw Corrupt("array larger than the file");
        if (c > (1ull << 31)) throw Corrupt("array too long");
        return c;
    }

    std::vector<std::int32_t> ints32(std::uint64_t n) {
        if (n > (1ull << 31)) throw Corrupt("too many integers");
        const std::uint64_t size = u64();
        need(static_cast<std::size_t>(size));
        std::vector<std::int32_t> out;
        if (!decodeInts32(d_ + p_, static_cast<std::size_t>(size), static_cast<std::size_t>(n), out))
            throw Corrupt("compressed integers");
        p_ += static_cast<std::size_t>(size);
        return out;
    }
    std::vector<std::int64_t> ints64(std::uint64_t n) {
        if (n > (1ull << 31)) throw Corrupt("too many integers");
        const std::uint64_t size = u64();
        need(static_cast<std::size_t>(size));
        std::vector<std::int64_t> out;
        if (!decodeInts64(d_ + p_, static_cast<std::size_t>(size), static_cast<std::size_t>(n), out))
            throw Corrupt("compressed integers");
        p_ += static_cast<std::size_t>(size);
        return out;
    }

    const std::string& token(std::uint64_t i) const {
        if (i >= tokens_.size()) throw Corrupt("token index");
        return tokens_[static_cast<std::size_t>(i)];
    }
    const std::string& string(std::uint64_t i) const {
        if (i >= strings_.size()) throw Corrupt("string index");
        return token(strings_[static_cast<std::size_t>(i)]);
    }
    const std::string& path(std::uint64_t i) const {
        if (i >= paths_.size()) throw Corrupt("path index");
        return paths_[static_cast<std::size_t>(i)];
    }

    // --- sections ------------------------------------------------------------------
    void readTokens() {
        const std::uint64_t n    = u64();
        const std::uint64_t raw  = u64();
        const std::uint64_t comp = u64();
        need(static_cast<std::size_t>(comp));
        if (raw > (1ull << 32)) throw Corrupt("token table");
        std::vector<std::uint8_t> chars;
        if (!fastDecompress(d_ + p_, static_cast<std::size_t>(comp), chars, static_cast<std::size_t>(raw)))
            throw Corrupt("token table");
        tokens_.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(n, chars.size() + 1)));
        std::size_t b = 0;
        for (std::uint64_t i = 0; i < n; ++i) {
            std::size_t e = b;
            while (e < chars.size() && chars[e]) ++e;
            if (e > chars.size()) throw Corrupt("token table");
            tokens_.emplace_back(reinterpret_cast<const char*>(chars.data()) + b, e - b);
            b = e + 1;
            if (b > chars.size() && i + 1 < n) throw Corrupt("token table");
        }
    }

    void readFields() {
        const std::uint64_t n = u64();
        const std::vector<std::int32_t> names = ints32(n);
        const std::uint64_t size = u64();
        need(static_cast<std::size_t>(size));
        std::vector<std::uint8_t> reps;
        if (!fastDecompress(d_ + p_, static_cast<std::size_t>(size), reps, static_cast<std::size_t>(n * 8)) ||
            reps.size() != n * 8)
            throw Corrupt("field values");
        p_ += static_cast<std::size_t>(size);
        fields_.resize(static_cast<std::size_t>(n));
        for (std::size_t i = 0; i < fields_.size(); ++i) {
            fields_[i].name = static_cast<std::uint32_t>(names[i]);
            std::memcpy(&fields_[i].rep.bits, reps.data() + i * 8, 8);
        }
    }

    void readPaths() {
        const std::uint64_t total   = u64();
        const std::uint64_t encoded = u64();
        if (total > (1ull << 31) || encoded > total) throw Corrupt("path table");
        const auto index = ints32(encoded);
        const auto elem  = ints32(encoded);
        const auto jumps = ints32(encoded);
        paths_.assign(static_cast<std::size_t>(total), std::string());
        // The tree in depth-first order: a jump says whether a node has a child
        // (the next node) and where its next sibling is. Walked with a stack of
        // (node, parent path) instead of recursion, so a deep or wide tree costs
        // memory, not the call stack.
        struct Item { std::size_t at; std::string parent; };
        std::vector<Item> todo;
        if (encoded) todo.push_back({0, std::string()});
        while (!todo.empty()) {
            Item it = std::move(todo.back());
            todo.pop_back();
            std::size_t i = it.at;
            std::string parent = std::move(it.parent);
            for (;;) {
                if (i >= encoded) throw Corrupt("path tree");
                const std::int32_t pi = index[i];
                if (pi < 0 || static_cast<std::uint64_t>(pi) >= total) throw Corrupt("path index");
                std::string self;
                if (parent.empty()) {
                    self = "/";
                } else {
                    const std::int32_t t = elem[i];
                    const std::string& name = token(static_cast<std::uint64_t>(t < 0 ? -static_cast<std::int64_t>(t) : t));
                    if (t < 0) self = propertyPath(parent, name);
                    else if (!name.empty() && name[0] == '{') self = parent + name;   // a variant selection
                    else self = childPath(parent, name);
                }
                paths_[static_cast<std::size_t>(pi)] = self;
                const std::int32_t j = jumps[i];
                const bool child = j > 0 || j == -1;
                const bool sibling = j >= 0;
                if (child && sibling) todo.push_back({i + static_cast<std::size_t>(j), parent});
                if (child) {
                    parent = self;
                    ++i;
                } else if (sibling) {
                    ++i;
                } else {
                    break;
                }
            }
        }
    }

    void readSpecs(Layer& out) {
        const std::uint64_t n = u64();
        const auto pathIdx = ints32(n);
        const auto setIdx  = ints32(n);
        const auto types   = ints32(n);
        for (std::size_t i = 0; i < pathIdx.size(); ++i) {
            const std::string& p = path(static_cast<std::uint32_t>(pathIdx[i]));
            Spec& s = out.make(p, static_cast<SpecType>(types[i] & 0xFF));
            s.type = static_cast<SpecType>(types[i] & 0xFF);
            for (std::size_t f = static_cast<std::uint32_t>(setIdx[i]); ; ++f) {
                if (f >= fieldSets_.size()) throw Corrupt("field set");
                const std::int32_t fi = fieldSets_[f];
                if (fi < 0) break;                              // ~0u ends a set
                if (static_cast<std::size_t>(fi) >= fields_.size()) throw Corrupt("field index");
                const Field& field = fields_[static_cast<std::size_t>(fi)];
                const std::string& name = token(field.name);
                Value v = unpack(field.rep);
                // Payloads written one at a time by older writers: as a list op.
                if (name == "payload" && v.kind == Value::Kind::RefOp && v.type == "payload") v.type = "payloadListOp";
                s.set(name) = std::move(v);
            }
            // An attribute's values carry its declared type ("color3f[]"), which
            // the crate only knows as a Vec3f array.
            if (s.type == SpecType::Attribute) {
                const Value* tn = s.get("typeName");
                if (tn && !tn->str.empty()) {
                    const std::string type = tn->str[0];
                    for (auto& [fname, fv] : s.fields) {
                        if (fname == "default" && fv.kind != Value::Kind::Block) fv.type = type;
                        if (fname == "timeSamples" && fv.more)
                            for (auto& [t, sv] : fv.more->samples)
                                if (sv.kind != Value::Kind::Block) sv.type = type;
                    }
                }
            }
        }
    }

    // --- values ----------------------------------------------------------------------
    static double int8At(std::uint64_t bits, int k) {
        return static_cast<double>(static_cast<std::int8_t>((bits >> (8 * k)) & 0xFF));
    }

    Value unpack(Rep r) {
        const Type t = r.type();
        if (r.isInlined()) return inlined(r);
        if (r.isArray()) {
            if (r.payload() == 0) return emptyArray(t);
            seek(r.payload());
            return array(t, r.isCompressed());
        }
        seek(r.payload());
        return scalar(t);
    }

    Value emptyArray(Type t) {
        const int w = widthOf(t);
        if (w > 0) return Value::numbers({}, w, std::string(typeNameOf(t)) + "[]", true);
        return Value::strings({}, std::string(typeNameOf(t)) + "[]");
    }

    Value inlined(Rep r) {
        const std::uint64_t b = r.payload();
        const Type t = r.type();
        const std::uint32_t lo = static_cast<std::uint32_t>(b & 0xFFFFFFFFu);
        float f;
        switch (t) {
            case Bool:   return Value::boolean(lo != 0);
            case UChar:  return Value::integer(lo & 0xFF, "uchar");
            case Int:    return Value::integer(static_cast<std::int32_t>(lo), "int");
            case UInt:   return Value::integer(lo, "uint");
            case Int64:  return Value::integer(static_cast<std::int32_t>(lo), "int64");
            case UInt64: return Value::integer(lo, "uint64");
            case Half:   return Value::real(halfToFloat(static_cast<std::uint16_t>(lo & 0xFFFF)), "half");
            case Float:  std::memcpy(&f, &lo, 4); return Value::real(f, "float");
            case Double: std::memcpy(&f, &lo, 4); return Value::real(f, "double");
            case TimeCode: std::memcpy(&f, &lo, 4); return Value::real(f, "timecode");
            case String: return Value::string(string(b), "string");
            case Token:  return Value::string(token(b), "token");
            case AssetPath: return Value::string(token(b), "asset");
            case Specifier: return Value::enumerant(lo == 0 ? "def" : lo == 1 ? "over" : "class", "specifier");
            case Variability: return Value::enumerant(lo == 1 ? "uniform" : "varying", "variability");
            case Permission: return Value::enumerant(lo == 1 ? "private" : "public", "permission");
            case ValueBlock: return Value::block();
            case Vec2h:
                return Value::numbers({halfToFloat(static_cast<std::uint16_t>(lo & 0xFFFF)),
                                       halfToFloat(static_cast<std::uint16_t>(lo >> 16))},
                                      2, "half2", false);
            case Vec2d: case Vec2f: case Vec2i: case Vec3d: case Vec3f: case Vec3h: case Vec3i:
            case Vec4d: case Vec4f: case Vec4h: case Vec4i: {
                const int w = widthOf(t);
                std::vector<double> n;
                for (int k = 0; k < w; ++k) n.push_back(int8At(b, k));
                return Value::numbers(std::move(n), w, typeNameOf(t), false);
            }
            case Matrix2d: case Matrix3d: case Matrix4d: {
                const int dim = t == Matrix2d ? 2 : t == Matrix3d ? 3 : 4;
                std::vector<double> n(static_cast<std::size_t>(dim * dim), 0.0);
                for (int k = 0; k < dim; ++k) n[static_cast<std::size_t>(k * dim + k)] = int8At(b, k);
                return Value::numbers(std::move(n), dim * dim, typeNameOf(t), false);
            }
            case Dictionary: return Value::dict({});
            case TokenVector: return Value::tokenVector({});
            case PathVector: return Value::paths({});
            default: return {};
        }
    }

    // `w` numbers per element, `bytes` each, of the element type of `t`.
    void rawNumbers(Type t, std::uint64_t n, std::vector<double>& out) {
        const int w = widthOf(t);
        switch (t) {
            case Bool: case UChar: {
                need(static_cast<std::size_t>(n));
                for (std::uint64_t i = 0; i < n; ++i) out.push_back(d_[p_ + i]);
                p_ += static_cast<std::size_t>(n);
                return;
            }
            case Half: case Vec2h: case Vec3h: case Vec4h: case Quath: {
                const std::size_t k = static_cast<std::size_t>(n) * w;
                need(k * 2);
                for (std::size_t i = 0; i < k; ++i) out.push_back(halfToFloat(get<std::uint16_t>()));
                return;
            }
            case Float: case Vec2f: case Vec3f: case Vec4f: case Quatf: {
                const std::size_t k = static_cast<std::size_t>(n) * w;
                need(k * 4);
                for (std::size_t i = 0; i < k; ++i) out.push_back(get<float>());
                return;
            }
            case Int: case Vec2i: case Vec3i: case Vec4i: {
                const std::size_t k = static_cast<std::size_t>(n) * w;
                need(k * 4);
                for (std::size_t i = 0; i < k; ++i) out.push_back(get<std::int32_t>());
                return;
            }
            case UInt: {
                need(static_cast<std::size_t>(n) * 4);
                for (std::uint64_t i = 0; i < n; ++i) out.push_back(get<std::uint32_t>());
                return;
            }
            case Int64: {
                need(static_cast<std::size_t>(n) * 8);
                for (std::uint64_t i = 0; i < n; ++i) out.push_back(static_cast<double>(get<std::int64_t>()));
                return;
            }
            case UInt64: {
                need(static_cast<std::size_t>(n) * 8);
                for (std::uint64_t i = 0; i < n; ++i) out.push_back(static_cast<double>(get<std::uint64_t>()));
                return;
            }
            default: {   // doubles: Double, TimeCode, Vec*d, Quatd, Matrix*d
                const std::size_t k = static_cast<std::size_t>(n) * w;
                need(k * 8);
                for (std::size_t i = 0; i < k; ++i) out.push_back(get<double>());
                return;
            }
        }
    }

    // Quaternions are stored imaginary first; USD text and Value say (w, x, y, z).
    static void quatOrder(std::vector<double>& n) {
        for (std::size_t i = 0; i + 3 < n.size(); i += 4) {
            const double w = n[i + 3];
            n[i + 3] = n[i + 2];
            n[i + 2] = n[i + 1];
            n[i + 1] = n[i];
            n[i]     = w;
        }
    }

    // A compressed float/double/half array: whole numbers coded as integers ('i'),
    // or a table of distinct values and an index per element ('t').
    template <class T>
    void compressedReals(std::uint64_t n, std::vector<double>& out, double (*conv)(T)) {
        const char code = static_cast<char>(u8());
        if (code == 'i') {
            for (std::int32_t v : ints32(n)) out.push_back(static_cast<double>(v));
        } else if (code == 't') {
            const std::uint32_t lutSize = u32();
            need(static_cast<std::size_t>(lutSize) * sizeof(T));
            std::vector<double> lut(lutSize);
            for (auto& l : lut) l = conv(get<T>());
            for (std::int32_t ix : ints32(n)) {
                if (ix < 0 || static_cast<std::uint32_t>(ix) >= lutSize) throw Corrupt("lookup index");
                out.push_back(lut[static_cast<std::size_t>(ix)]);
            }
        } else {
            throw Corrupt("unknown array compression");
        }
    }

    Value array(Type t, bool compressed) {
        const int w = widthOf(t);
        const std::string type = std::string(typeNameOf(t)) + "[]";
        if (t == String || t == Token || t == AssetPath) {
            const std::uint64_t n = arrayLength(4);
            std::vector<std::string> s;
            s.reserve(static_cast<std::size_t>(n));
            // In an array an asset path is written as a string (a scalar one
            // inlined is a token).
            for (std::uint64_t i = 0; i < n; ++i) s.push_back(t == Token ? token(u32()) : string(u32()));
            return Value::strings(std::move(s), type);
        }
        if (w <= 0) throw Corrupt("an array of a type that has none");
        const std::uint64_t n = arrayLength(compressed ? 0 : 1);
        // Delta coding and LZ4 shrink a long run of equal values a long way, but
        // not past a few hundred elements per byte.
        if (compressed && n > static_cast<std::uint64_t>(n_ - p_) * 1024) throw Corrupt("array too long");
        std::vector<double> num;
        num.reserve(static_cast<std::size_t>(n) * w);
        const bool packed = compressed && n >= 16;     // shorter ones are always stored as they are
        if (packed && (t == Int || t == UInt)) {
            for (std::int32_t v : ints32(n))
                num.push_back(t == UInt ? static_cast<double>(static_cast<std::uint32_t>(v)) : v);
        } else if (packed && (t == Int64 || t == UInt64)) {
            for (std::int64_t v : ints64(n))
                num.push_back(t == UInt64 ? static_cast<double>(static_cast<std::uint64_t>(v)) : static_cast<double>(v));
        } else if (packed && t == Float) {
            compressedReals<float>(n, num, [](float f) { return static_cast<double>(f); });
        } else if (packed && t == Double) {
            compressedReals<double>(n, num, [](double f) { return f; });
        } else if (packed && t == Half) {
            compressedReals<std::uint16_t>(n, num, [](std::uint16_t h) { return static_cast<double>(halfToFloat(h)); });
        } else {
            rawNumbers(t, n, num);
        }
        if (t == Quatd || t == Quatf || t == Quath) quatOrder(num);
        return Value::numbers(std::move(num), w, type, true);
    }

    // A value stored elsewhere and pointed at by an offset from where the offset
    // is; the cursor ends past that value's rep.
    Value recursive() {
        const std::size_t at = p_;
        const std::int64_t off = i64();
        if (off < 0 || static_cast<std::uint64_t>(off) > n_ - at) throw Corrupt("value offset");
        seek(at + static_cast<std::uint64_t>(off));
        Rep r;
        r.bits = u64();
        const std::size_t after = p_;
        Value v = unpack(r);
        p_ = after;
        return v;
    }

    std::vector<std::string> tokenItems(Type item) {
        const std::uint64_t n = count(4);
        std::vector<std::string> out;
        out.reserve(static_cast<std::size_t>(n));
        for (std::uint64_t i = 0; i < n; ++i) {
            const std::uint32_t ix = u32();
            out.push_back(item == String ? string(ix) : item == Token ? token(ix) : path(ix));
        }
        return out;
    }

    std::vector<Reference> refItems(bool payload) {
        const std::uint64_t n = count(8);
        std::vector<Reference> out;
        for (std::uint64_t i = 0; i < n; ++i) out.push_back(reference(payload));
        return out;
    }

    Reference reference(bool payload) {
        Reference r;
        r.asset = string(u32());
        r.prim  = path(u32());
        if (r.prim == "/") r.prim.clear();
        if (!payload || !(ver_[0] == 0 && ver_[1] < 8)) {
            r.offset = f64();
            r.scale  = f64();
        }
        if (!payload) dictionary();   // a reference's customData
        return r;
    }

    Value dictionary() {
        const std::uint64_t n = count(12);
        std::vector<std::pair<std::string, Value>> d;
        for (std::uint64_t i = 0; i < n; ++i) {
            std::string key = string(u32());
            d.emplace_back(std::move(key), recursive());
        }
        return Value::dict(std::move(d));
    }

    template <class T, class Fill>
    void listOp(ListOp<T>& op, Fill items) {
        const std::uint8_t h = u8();
        op.isExplicit = h & 1;
        if (h & 2)  op.explicitItems = items();
        if (h & 4)  op.added         = items();
        if (h & 32) op.prepended     = items();
        if (h & 64) op.appended      = items();
        if (h & 8)  op.deleted       = items();
        if (h & 16) op.ordered       = items();
    }

    Value scalar(Type t) {
        switch (t) {
            case Int64:  return Value::integer(i64(), "int64");
            case UInt64: return Value::real(static_cast<double>(u64()), "uint64");
            case Double: return Value::real(f64(), "double");
            case TimeCode: return Value::real(f64(), "timecode");
            case Vec2d: case Vec2f: case Vec2h: case Vec2i: case Vec3d: case Vec3f: case Vec3h:
            case Vec3i: case Vec4d: case Vec4f: case Vec4h: case Vec4i: case Matrix2d: case Matrix3d:
            case Matrix4d: case Quatd: case Quatf: case Quath: {
                std::vector<double> n;
                rawNumbers(t, 1, n);
                if (t == Quatd || t == Quatf || t == Quath) quatOrder(n);
                return Value::numbers(std::move(n), widthOf(t), typeNameOf(t), false);
            }
            case Dictionary: return dictionary();
            case TokenVector: return Value::tokenVector(tokenItems(Token));
            case StringVector: return Value::strings(tokenItems(String), "string[]");
            case PathVector: return Value::paths(tokenItems(Invalid));
            case DoubleVector: {
                const std::uint64_t n = count(8);
                std::vector<double> v;
                for (std::uint64_t i = 0; i < n; ++i) v.push_back(f64());
                return Value::numbers(std::move(v), 1, "double[]", true);
            }
            case LayerOffsetVector: {
                const std::uint64_t n = count(16);
                std::vector<double> v;
                for (std::uint64_t i = 0; i < 2 * n; ++i) v.push_back(f64());
                return Value::numbers(std::move(v), 2, "layerOffsetVector", true);
            }
            case VariantSelectionMap: {
                const std::uint64_t n = count(8);
                std::vector<std::pair<std::string, std::string>> sel;
                for (std::uint64_t i = 0; i < n; ++i) {
                    std::string k = string(u32());
                    sel.emplace_back(std::move(k), string(u32()));
                }
                return Value::selections(std::move(sel));
            }
            case TokenListOp: case StringListOp: case PathListOp: {
                ListOp<std::string> op;
                const Type item = t == TokenListOp ? Token : t == StringListOp ? String : Invalid;
                listOp(op, [&] { return tokenItems(item); });
                return t == PathListOp ? Value::pathOp(std::move(op))
                                       : Value::tokenOp(std::move(op), t == TokenListOp ? "tokenListOp" : "stringListOp");
            }
            case ReferenceListOp: case PayloadListOp: {
                ListOp<Reference> op;
                const bool payload = t == PayloadListOp;
                listOp(op, [&] { return refItems(payload); });
                return Value::refOp(std::move(op), payload ? "payloadListOp" : "referenceListOp");
            }
            case Payload: {
                ListOp<Reference> op;
                op.isExplicit = true;
                op.explicitItems.push_back(reference(true));
                if (op.explicitItems[0].asset.empty() && op.explicitItems[0].prim.empty()) op.explicitItems.clear();
                return Value::refOp(std::move(op), "payload");
            }
            case IntListOp: case UIntListOp: case Int64ListOp: case UInt64ListOp:
                return {};   // not used by anything read here
            case TimeSamples: {
                const std::size_t at = p_;
                const std::int64_t off = i64();
                if (off < 0 || static_cast<std::uint64_t>(off) > n_ - at) throw Corrupt("time samples");
                seek(at + static_cast<std::uint64_t>(off));
                Rep timesRep;
                timesRep.bits = u64();
                const std::size_t valuesAt = p_;
                const Value times = unpack(timesRep);
                seek(valuesAt);
                const std::int64_t off2 = i64();
                if (off2 < 0 || static_cast<std::uint64_t>(off2) > n_ - valuesAt) throw Corrupt("time samples");
                seek(valuesAt + static_cast<std::uint64_t>(off2));
                const std::uint64_t n = count(8);
                if (n != times.num.size()) throw Corrupt("time samples: times and values differ");
                std::vector<Rep> reps(static_cast<std::size_t>(n));
                for (auto& r : reps) r.bits = u64();
                std::vector<std::pair<double, Value>> s;
                s.reserve(reps.size());
                for (std::size_t i = 0; i < reps.size(); ++i) s.emplace_back(times.num[i], unpack(reps[i]));
                return Value::samples(std::move(s));
            }
            case VtValue: return recursive();
            case ValueBlock: return Value::block();
            default: return {};
        }
    }

    struct Field {
        std::uint32_t name = 0;
        Rep           rep;
    };

    const std::uint8_t*        d_;
    std::size_t                n_;
    std::size_t                p_ = 0;
    std::uint8_t               ver_[3] = {0, 0, 0};
    std::vector<std::string>   tokens_;
    std::vector<std::uint32_t> strings_;
    std::vector<Field>         fields_;
    std::vector<std::int32_t>  fieldSets_;
    std::vector<std::string>   paths_;
};

} // namespace

bool readUsdc(const std::uint8_t* data, std::size_t size, Layer& out, std::string& err) {
    try {
        Reader r(data, size);
        r.read(out);
        return true;
    } catch (const Corrupt& e) {
        err = std::string("corrupt .usdc: ") + e.what();
    } catch (const std::bad_alloc&) {
        err = "corrupt .usdc: asks for more memory than there is";
    }
    return false;
}

} // namespace fitzel::usd
