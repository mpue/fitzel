// A Layer in the crate format (UsdLayer.hpp), version 0.8.0.
//
// Values first, each written once where the file stands and named by offset
// (or carried in the field itself when it fits), then the tables -- tokens,
// strings, fields, field sets, paths, specs -- compressed, then the table of
// contents, whose offset goes back into the header.
#include <fitzel/world/UsdLayer.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>

#include "UsdCrate.hpp"

namespace fitzel::usd {
namespace {

using namespace crate;

class Writer {
public:
    std::vector<std::uint8_t> run(const Layer& L) {
        out_.assign(88, 0);              // the bootstrap header, filled in at the end
        token("");                       // index 0: never a property name (see writePaths)
        path("/");
        // Specs in path order, so the file does not depend on hash order.
        std::vector<const std::pair<const std::string, Spec>*> specs;
        for (const auto& kv : L.specs) specs.push_back(&kv);
        std::sort(specs.begin(), specs.end(), [](auto* a, auto* b) { return a->first < b->first; });
        for (const auto* kv : specs) {
            const Spec& s = kv->second;
            std::vector<std::uint32_t> set;
            for (const auto& [name, v] : s.fields) {
                if (v.empty()) continue;
                const Rep r = pack(name, v);
                set.push_back(field(token(name), r));
            }
            const std::uint32_t pi = path(kv->first);
            const std::uint32_t fs = static_cast<std::uint32_t>(fieldSets_.size());
            fieldSets_.insert(fieldSets_.end(), set.begin(), set.end());
            fieldSets_.push_back(-1);
            SpecType type = s.type;
            if (kv->first == "/") type = SpecType::PseudoRoot;
            specs_.push_back({pi, fs, static_cast<std::uint32_t>(type)});
        }
        align();
        struct Section { const char* name; std::uint64_t start, size; };
        std::vector<Section> sections;
        const auto section = [&](const char* name, auto&& write) {
            align();
            const std::uint64_t start = out_.size();
            write();
            sections.push_back({name, start, out_.size() - start});
        };
        section("TOKENS", [&] {
            std::vector<std::uint8_t> raw;
            for (const std::string& t : tokens_) {
                raw.insert(raw.end(), t.begin(), t.end());
                raw.push_back(0);
            }
            const std::vector<std::uint8_t> c = fastCompress(raw.data(), raw.size());
            u64(tokens_.size());
            u64(raw.size());
            u64(c.size());
            bytes(c);
        });
        section("STRINGS", [&] {
            u64(strings_.size());
            for (std::uint32_t s : strings_) u32(s);
        });
        section("FIELDS", [&] {
            u64(fields_.size());
            std::vector<std::int32_t> names;
            std::vector<std::uint8_t> reps;
            for (const auto& f : fields_) {
                names.push_back(static_cast<std::int32_t>(f.first));
                const std::uint64_t b = f.second;
                const auto* p = reinterpret_cast<const std::uint8_t*>(&b);
                reps.insert(reps.end(), p, p + 8);
            }
            ints(names);
            const std::vector<std::uint8_t> c = fastCompress(reps.data(), reps.size());
            u64(c.size());
            bytes(c);
        });
        section("FIELDSETS", [&] {
            u64(fieldSets_.size());
            ints(fieldSets_);
        });
        section("PATHS", [&] { writePaths(); });
        section("SPECS", [&] {
            u64(specs_.size());
            std::vector<std::int32_t> a, b, c;
            for (const auto& s : specs_) {
                a.push_back(static_cast<std::int32_t>(s[0]));
                b.push_back(static_cast<std::int32_t>(s[1]));
                c.push_back(static_cast<std::int32_t>(s[2]));
            }
            ints(a);
            ints(b);
            ints(c);
        });
        align();
        const std::uint64_t toc = out_.size();
        u64(sections.size());
        for (const Section& s : sections) {
            char name[16] = {};
            std::strncpy(name, s.name, 15);
            out_.insert(out_.end(), name, name + 16);
            u64(s.start);
            u64(s.size);
        }
        std::memcpy(out_.data(), "PXR-USDC", 8);
        out_[8]  = 0;
        out_[9]  = 8;
        out_[10] = 0;
        std::memcpy(out_.data() + 16, &toc, 8);
        return std::move(out_);
    }

private:
    // --- raw output --------------------------------------------------------------
    template <class T>
    void put(T v) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
        out_.insert(out_.end(), p, p + sizeof(T));
    }
    void u32(std::uint32_t v) { put(v); }
    void u64(std::uint64_t v) { put(v); }
    void bytes(const std::vector<std::uint8_t>& b) { out_.insert(out_.end(), b.begin(), b.end()); }
    void align() { while (out_.size() % 8) out_.push_back(0); }
    template <class T>
    void patch(std::size_t at, T v) { std::memcpy(out_.data() + at, &v, sizeof(T)); }
    void ints(const std::vector<std::int32_t>& v) {
        const std::vector<std::uint8_t> c = encodeInts32(v);
        u64(c.size());
        bytes(c);
    }

    // --- tables --------------------------------------------------------------------
    std::uint32_t token(const std::string& t) {
        const auto [it, fresh] = tokenIx_.try_emplace(t, static_cast<std::uint32_t>(tokens_.size()));
        if (fresh) tokens_.push_back(t);
        return it->second;
    }
    std::uint32_t string(const std::string& s) {
        const auto [it, fresh] = stringIx_.try_emplace(s, static_cast<std::uint32_t>(strings_.size()));
        if (fresh) strings_.push_back(token(s));
        return it->second;
    }
    std::uint32_t path(const std::string& p) {
        if (const auto it = pathIx_.find(p); it != pathIx_.end()) return it->second;
        // The empty path (a reference to a layer's default prim) has an index
        // but no place in the tree; a reader leaves it empty.
        if (p.empty()) {
            const std::uint32_t ix = static_cast<std::uint32_t>(paths_.size());
            pathIx_[p] = ix;
            paths_.push_back(p);
            elems_.push_back(0);
            return ix;
        }
        if (p != "/") path(parentPath(p).empty() ? "/" : parentPath(p));   // the tree needs every ancestor
        const std::uint32_t ix = static_cast<std::uint32_t>(paths_.size());
        pathIx_[p] = ix;
        paths_.push_back(p);
        // Its element's token now: the token table is written before the paths.
        elems_.push_back(p == "/" ? 0 : elementToken(p));
        return ix;
    }
    // A path's last element as the path table names it: a prim or variant
    // selection by its token, a property by its token negated.
    std::int32_t elementToken(const std::string& p) {
        const std::string parent = parentPath(p);
        std::string e = p.substr(parent.size() == 1 ? 1 : parent.size());
        bool prop = false;
        if (!e.empty() && (e[0] == '/' || e[0] == '.')) {
            prop = e[0] == '.';
            e = e.substr(1);
        }
        const std::int32_t t = static_cast<std::int32_t>(token(e));
        return prop ? -t : t;
    }
    std::uint32_t field(std::uint32_t name, Rep r) {
        const auto key = std::make_pair(name, r.bits);
        const auto [it, fresh] = fieldIx_.try_emplace(key, static_cast<std::uint32_t>(fields_.size()));
        if (fresh) fields_.push_back(key);
        return it->second;
    }

    // The path tree, depth first: each node's element token (negative for a
    // property) and a jump -- -1 a child follows and no sibling, 0 a sibling
    // follows and no child, -2 neither, else how far ahead the sibling is (the
    // child follows directly).
    void writePaths() {
        std::vector<std::vector<std::uint32_t>> kids(paths_.size());
        for (std::uint32_t i = 0; i < paths_.size(); ++i) {
            if (paths_[i] == "/" || paths_[i].empty()) continue;
            kids[pathIx_[parentPath(paths_[i])]].push_back(i);
        }
        std::vector<std::int32_t> index, elem, jump;
        index.reserve(paths_.size());
        const auto element = [&](std::uint32_t i) { return elems_[i]; };
        // Iterative pre-order with the jump patched once a subtree is done.
        struct Frame { const std::vector<std::uint32_t>* list; std::size_t next; std::size_t slot; };
        index.push_back(static_cast<std::int32_t>(pathIx_["/"]));
        elem.push_back(0);
        jump.push_back(kids[pathIx_["/"]].empty() ? -2 : -1);
        std::vector<Frame> stack;
        if (!kids[pathIx_["/"]].empty()) stack.push_back({&kids[pathIx_["/"]], 0, 0});
        while (!stack.empty()) {
            Frame& f = stack.back();
            if (f.next >= f.list->size()) {
                stack.pop_back();
                continue;
            }
            // The previous sibling at this level now knows where this one is.
            if (f.next > 0 && jump[f.slot] != 0) jump[f.slot] = static_cast<std::int32_t>(index.size() - f.slot);
            const std::uint32_t node = (*f.list)[f.next];
            const bool sibling = f.next + 1 < f.list->size();
            const bool child = !kids[node].empty();
            const std::size_t slot = index.size();
            index.push_back(static_cast<std::int32_t>(node));
            elem.push_back(element(node));
            jump.push_back(child ? (sibling ? 1 /* patched */ : -1) : (sibling ? 0 : -2));
            f.slot = slot;
            ++f.next;
            if (child) stack.push_back({&kids[node], 0, 0});
        }
        u64(paths_.size());
        u64(index.size());
        ints(index);
        ints(elem);
        ints(jump);
    }

    // --- values --------------------------------------------------------------------
    static bool int8(double v) { return v == std::floor(v) && v >= -128.0 && v <= 127.0; }

    Rep inlineNumbers(Type t, const std::vector<double>& n) {
        std::uint64_t bits = 0;
        for (std::size_t k = 0; k < n.size(); ++k)
            bits |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(static_cast<std::int8_t>(n[k]))) << (8 * k);
        return Rep::make(t, true, false, bits);
    }

    // Raw element data of a numeric type.
    void rawNumbers(Type t, const std::vector<double>& n, bool quat) {
        const int w = widthOf(t);
        for (std::size_t i = 0; i < n.size(); ++i) {
            // Quaternions go imaginary first: (w, x, y, z) -> (x, y, z, w).
            const std::size_t j = quat ? (i / 4) * 4 + ((i % 4) + 1) % 4 : i;
            const double v = n[j];
            switch (t) {
                case Bool: case UChar: out_.push_back(static_cast<std::uint8_t>(v)); break;
                case Half: case Vec2h: case Vec3h: case Vec4h: case Quath: put(floatToHalf(static_cast<float>(v))); break;
                case Float: case Vec2f: case Vec3f: case Vec4f: case Quatf: put(static_cast<float>(v)); break;
                case Int: case Vec2i: case Vec3i: case Vec4i: put(static_cast<std::int32_t>(v)); break;
                case UInt: put(static_cast<std::uint32_t>(v)); break;
                case Int64: put(static_cast<std::int64_t>(v)); break;
                case UInt64: put(static_cast<std::uint64_t>(v)); break;
                default: put(v); break;
            }
        }
        (void)w;
    }

    Rep numbers(const Value& v) {
        std::string base = v.type;
        const bool array = v.array || (base.size() > 2 && base.compare(base.size() - 2, 2, "[]") == 0);
        if (base.size() > 2 && base.compare(base.size() - 2, 2, "[]") == 0) base.resize(base.size() - 2);
        if (v.type == "layerOffsetVector") {
            const std::uint64_t at = out_.size();
            u64(v.num.size() / 2);
            for (double d : v.num) put(d);
            return Rep::make(LayerOffsetVector, false, false, at);
        }
        Type t = typeFromName(base);
        if (t == Invalid) t = v.width == 1 ? Double : v.width == 2 ? Vec2d : v.width == 3 ? Vec3d : v.width == 4 ? Vec4d : Double;
        const bool quat = t == Quatd || t == Quatf || t == Quath;
        if (array) {
            const std::size_t n = v.count();
            if (n == 0) return Rep::make(t, false, true, 0);
            align();
            const std::uint64_t at = out_.size();
            u64(n);
            if ((t == Int || t == UInt) && n >= 16) {
                std::vector<std::int32_t> iv(v.num.size());
                for (std::size_t i = 0; i < iv.size(); ++i)
                    iv[i] = t == UInt ? static_cast<std::int32_t>(static_cast<std::uint32_t>(v.num[i])) : static_cast<std::int32_t>(v.num[i]);
                ints(iv);
                return Rep::make(t, false, true, at, true);
            }
            rawNumbers(t, v.num, quat);
            return Rep::make(t, false, true, at);
        }
        const double x = v.num.empty() ? 0.0 : v.num[0];
        switch (t) {
            case Bool: return Rep::make(t, true, false, x != 0.0 ? 1 : 0);
            case UChar: return Rep::make(t, true, false, static_cast<std::uint8_t>(x));
            case Int: return Rep::make(t, true, false, static_cast<std::uint32_t>(static_cast<std::int32_t>(x)));
            case UInt: return Rep::make(t, true, false, static_cast<std::uint32_t>(x));
            case Half: return Rep::make(t, true, false, floatToHalf(static_cast<float>(x)));
            case Float: {
                const float f = static_cast<float>(x);
                std::uint32_t b;
                std::memcpy(&b, &f, 4);
                return Rep::make(t, true, false, b);
            }
            case Double: case TimeCode: {
                const float f = static_cast<float>(x);
                if (static_cast<double>(f) == x) {
                    std::uint32_t b;
                    std::memcpy(&b, &f, 4);
                    return Rep::make(t, true, false, b);
                }
                const std::uint64_t at = out_.size();
                put(x);
                return Rep::make(t, false, false, at);
            }
            case Int64: case UInt64:
                if (x >= -2147483648.0 && x <= 2147483647.0 && (t == Int64 || x >= 0.0))
                    return Rep::make(t, true, false, static_cast<std::uint32_t>(static_cast<std::int32_t>(x)));
                break;
            case Vec2h: {
                const std::uint32_t b = floatToHalf(static_cast<float>(v.number(0))) |
                                        (static_cast<std::uint32_t>(floatToHalf(static_cast<float>(v.number(1)))) << 16);
                return Rep::make(t, true, false, b);
            }
            case Vec2d: case Vec2f: case Vec2i: case Vec3d: case Vec3f: case Vec3h: case Vec3i:
            case Vec4d: case Vec4f: case Vec4h: case Vec4i:
                if (std::all_of(v.num.begin(), v.num.end(), int8)) return inlineNumbers(t, v.num);
                break;
            case Matrix2d: case Matrix3d: case Matrix4d: {
                const std::size_t dim = t == Matrix2d ? 2 : t == Matrix3d ? 3 : 4;
                bool diag = v.num.size() == dim * dim;
                std::vector<double> d;
                for (std::size_t r = 0; r < dim && diag; ++r)
                    for (std::size_t c = 0; c < dim; ++c) {
                        const double e = v.num[r * dim + c];
                        if (r == c) { diag = diag && int8(e); d.push_back(e); }
                        else diag = diag && e == 0.0;
                    }
                if (diag) return inlineNumbers(t, d);
                break;
            }
            default: break;
        }
        align();
        const std::uint64_t at = out_.size();
        rawNumbers(t, v.num, quat);
        return Rep::make(t, false, false, at);
    }

    template <class T, class Item>
    Rep listOp(Type t, const ListOp<T>& op, Item item) {
        const std::uint64_t at = out_.size();
        std::uint8_t h = op.isExplicit ? 1 : 0;
        if (op.isExplicit && !op.explicitItems.empty()) h |= 2;
        if (!op.added.empty()) h |= 4;
        if (!op.deleted.empty()) h |= 8;
        if (!op.ordered.empty()) h |= 16;
        if (!op.prepended.empty()) h |= 32;
        if (!op.appended.empty()) h |= 64;
        out_.push_back(h);
        const auto list = [&](const std::vector<T>& items) {
            u64(items.size());
            for (const T& x : items) item(x);
        };
        if (h & 2) list(op.explicitItems);
        if (h & 4) list(op.added);
        if (h & 32) list(op.prepended);
        if (h & 64) list(op.appended);
        if (h & 8) list(op.deleted);
        if (h & 16) list(op.ordered);
        return Rep::make(t, false, false, at);
    }

    Rep pack(const std::string& field, const Value& v) {
        switch (v.kind) {
            case Value::Kind::Block: return Rep::make(ValueBlock, true, false, 0);
            case Value::Kind::Number: return numbers(v);
            case Value::Kind::Enum: {
                const std::string& e = v.text();
                if (v.type == "specifier") return Rep::make(Specifier, true, false, e == "def" ? 0 : e == "over" ? 1 : 2);
                if (v.type == "variability") return Rep::make(Variability, true, false, e == "uniform" ? 1 : 0);
                return Rep::make(Permission, true, false, e == "private" ? 1 : 0);
            }
            case Value::Kind::String: {
                const bool isAsset = v.type.compare(0, 5, "asset") == 0;
                const bool isString = v.type.compare(0, 6, "string") == 0;
                if (v.type == "tokenVector" || field == "primChildren" || field == "properties" ||
                    field == "variantSetChildren" || field == "variantChildren") {
                    const std::uint64_t at = out_.size();
                    u64(v.str.size());
                    for (const std::string& s : v.str) u32(token(s));
                    return Rep::make(TokenVector, false, false, at);
                }
                if (field == "subLayers") {
                    const std::uint64_t at = out_.size();
                    u64(v.str.size());
                    for (const std::string& s : v.str) u32(string(s));
                    return Rep::make(StringVector, false, false, at);
                }
                const Type t = isAsset ? AssetPath : isString ? String : Token;
                if (!v.array)
                    return Rep::make(t, true, false, t == String ? string(v.text()) : token(v.text()));
                if (v.str.empty()) return Rep::make(t, false, true, 0);
                align();
                const std::uint64_t at = out_.size();
                u64(v.str.size());
                for (const std::string& s : v.str) u32(t == Token ? token(s) : string(s));
                return Rep::make(t, false, true, at);
            }
            case Value::Kind::Path: {
                const std::uint64_t at = out_.size();
                u64(v.str.size());
                for (const std::string& s : v.str) u32(path(s));
                return Rep::make(PathVector, false, false, at);
            }
            case Value::Kind::TokenOp: {
                const bool str = v.type == "stringListOp";
                return listOp(str ? StringListOp : TokenListOp, v.more->op,
                              [&](const std::string& s) { u32(str ? string(s) : token(s)); });
            }
            case Value::Kind::PathOp:
                return listOp(PathListOp, v.more->op, [&](const std::string& s) { u32(path(s)); });
            case Value::Kind::RefOp: {
                const bool payload = v.type.compare(0, 7, "payload") == 0;
                return listOp(payload ? PayloadListOp : ReferenceListOp, v.more->refs, [&](const Reference& r) {
                    u32(string(r.asset));
                    u32(path(r.prim));
                    put(r.offset);
                    put(r.scale);
                    if (!payload) u64(0);      // customData: an empty dictionary
                });
            }
            case Value::Kind::Selection: {
                const std::uint64_t at = out_.size();
                u64(v.more->dict.size());
                for (const auto& [k, sel] : v.more->dict) {
                    u32(string(k));
                    u32(string(sel.text()));
                }
                return Rep::make(VariantSelectionMap, false, false, at);
            }
            case Value::Kind::Dict: {
                // The entries' slots first (key, offset to the rep, rep), the
                // values' own data after them, the reps patched in.
                align();
                const std::uint64_t at = out_.size();
                const auto& d = v.more->dict;
                u64(d.size());
                std::vector<std::size_t> slots;
                for (const auto& [k, item] : d) {
                    u32(string(k));
                    put(std::int64_t{8});
                    slots.push_back(out_.size());
                    u64(0);
                }
                for (std::size_t i = 0; i < d.size(); ++i) patch(slots[i], pack(d[i].first, d[i].second).bits);
                return Rep::make(Dictionary, false, false, at);
            }
            case Value::Kind::Samples: {
                align();
                const std::uint64_t at = out_.size();
                const auto& s = v.more->samples;
                put(std::int64_t{8});
                const std::size_t timesSlot = out_.size();
                u64(0);
                put(std::int64_t{8});
                u64(s.size());
                const std::size_t repsSlot = out_.size();
                for (std::size_t i = 0; i < s.size(); ++i) u64(0);
                std::vector<double> times;
                for (const auto& [t, sv] : s) times.push_back(t);
                const std::uint64_t timesAt = out_.size();
                u64(times.size());
                for (double t : times) put(t);
                patch(timesSlot, Rep::make(DoubleVector, false, false, timesAt).bits);
                for (std::size_t i = 0; i < s.size(); ++i) {
                    Value sv = s[i].second;
                    if (sv.type.empty()) sv.type = v.type;
                    patch(repsSlot + i * 8, pack(field, sv).bits);
                }
                return Rep::make(TimeSamples, false, false, at);
            }
            default: return Rep::make(ValueBlock, true, false, 0);
        }
    }

    std::vector<std::uint8_t>                     out_;
    std::vector<std::string>                      tokens_;
    std::unordered_map<std::string, std::uint32_t> tokenIx_;
    std::vector<std::uint32_t>                    strings_;
    std::unordered_map<std::string, std::uint32_t> stringIx_;
    std::vector<std::string>                      paths_;
    std::vector<std::int32_t>                     elems_;
    std::unordered_map<std::string, std::uint32_t> pathIx_;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> fields_;
    std::map<std::pair<std::uint32_t, std::uint64_t>, std::uint32_t> fieldIx_;
    std::vector<std::int32_t>                     fieldSets_;
    std::vector<std::array<std::uint32_t, 3>>     specs_;
};

} // namespace

std::vector<std::uint8_t> writeUsdc(const Layer& layer) { return Writer().run(layer); }

} // namespace fitzel::usd
