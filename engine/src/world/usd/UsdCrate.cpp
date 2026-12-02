// Crate helpers (UsdCrate.hpp): type tables, halves, LZ4, integer coding.
#include "UsdCrate.hpp"

#include <algorithm>
#include <limits>
#include <type_traits>
#include <unordered_map>

namespace fitzel::usd::crate {

int widthOf(Type t) {
    switch (t) {
        case Bool: case UChar: case Int: case UInt: case Int64: case UInt64: case Half:
        case Float: case Double: case TimeCode: case Specifier: case Permission: case Variability:
            return 1;
        case Vec2d: case Vec2f: case Vec2h: case Vec2i: return 2;
        case Vec3d: case Vec3f: case Vec3h: case Vec3i: return 3;
        case Vec4d: case Vec4f: case Vec4h: case Vec4i: case Quatd: case Quatf: case Quath:
        case Matrix2d: return 4;
        case Matrix3d: return 9;
        case Matrix4d: return 16;
        default: return 0;
    }
}

const char* typeNameOf(Type t) {
    switch (t) {
        case Bool: return "bool";       case UChar: return "uchar";     case Int: return "int";
        case UInt: return "uint";       case Int64: return "int64";     case UInt64: return "uint64";
        case Half: return "half";       case Float: return "float";     case Double: return "double";
        case String: return "string";   case Token: return "token";     case AssetPath: return "asset";
        case Matrix2d: return "matrix2d"; case Matrix3d: return "matrix3d"; case Matrix4d: return "matrix4d";
        case Quatd: return "quatd";     case Quatf: return "quatf";     case Quath: return "quath";
        case Vec2d: return "double2";   case Vec2f: return "float2";    case Vec2h: return "half2";
        case Vec2i: return "int2";      case Vec3d: return "double3";   case Vec3f: return "float3";
        case Vec3h: return "half3";     case Vec3i: return "int3";      case Vec4d: return "double4";
        case Vec4f: return "float4";    case Vec4h: return "half4";     case Vec4i: return "int4";
        case TimeCode: return "timecode";
        default: return "";
    }
}

Type typeFromName(const std::string& base) {
    static const std::unordered_map<std::string, Type> kTypes = [] {
        std::unordered_map<std::string, Type> m = {
            {"bool", Bool}, {"uchar", UChar}, {"int", Int}, {"uint", UInt}, {"int64", Int64},
            {"uint64", UInt64}, {"half", Half}, {"float", Float}, {"double", Double},
            {"timecode", TimeCode}, {"string", String}, {"token", Token}, {"asset", AssetPath},
            {"matrix2d", Matrix2d}, {"matrix3d", Matrix3d}, {"matrix4d", Matrix4d},
            {"frame4d", Matrix4d}, {"quatd", Quatd}, {"quatf", Quatf}, {"quath", Quath},
            {"int2", Vec2i}, {"int3", Vec3i}, {"int4", Vec4i},
        };
        const Type v2[3] = {Vec2h, Vec2f, Vec2d}, v3[3] = {Vec3h, Vec3f, Vec3d}, v4[3] = {Vec4h, Vec4f, Vec4d};
        const char* suffix[3] = {"h", "f", "d"};
        const char* plain[3]  = {"half", "float", "double"};
        for (int k = 0; k < 3; ++k) {
            m[std::string(plain[k]) + "2"] = v2[k];
            m[std::string(plain[k]) + "3"] = v3[k];
            m[std::string(plain[k]) + "4"] = v4[k];
            for (const char* role : {"point3", "normal3", "vector3", "color3", "texCoord3"})
                m[std::string(role) + suffix[k]] = v3[k];
            m[std::string("color4") + suffix[k]]    = v4[k];
            m[std::string("texCoord2") + suffix[k]] = v2[k];
        }
        return m;
    }();
    const auto it = kTypes.find(base);
    return it == kTypes.end() ? Invalid : it->second;
}

float halfToFloat(std::uint16_t h) {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000) << 16;
    std::uint32_t       exp  = (h >> 10) & 0x1F;
    std::uint32_t       man  = h & 0x3FF;
    std::uint32_t       bits;
    if (exp == 0) {
        if (man == 0) {
            bits = sign;
        } else {                                    // subnormal: normalise
            exp = 127 - 15 + 1;
            while (!(man & 0x400)) { man <<= 1; --exp; }
            man &= 0x3FF;
            bits = sign | (exp << 23) | (man << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (man << 13);
    } else {
        bits = sign | ((exp + 127 - 15) << 23) | (man << 13);
    }
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

std::uint16_t floatToHalf(float f) {
    std::uint32_t x;
    std::memcpy(&x, &f, 4);
    const std::uint16_t sign = static_cast<std::uint16_t>((x >> 16) & 0x8000);
    const int           exp  = static_cast<int>((x >> 23) & 0xFF) - 127 + 15;
    std::uint32_t       man  = x & 0x7FFFFF;
    if (((x >> 23) & 0xFF) == 0xFF) return static_cast<std::uint16_t>(sign | 0x7C00 | (man ? 0x200 : 0));
    if (exp >= 31) return static_cast<std::uint16_t>(sign | 0x7C00);
    if (exp <= 0) {
        if (exp < -10) return sign;
        man |= 0x800000;
        const int shift = 14 - exp;
        std::uint32_t h = man >> shift;
        if ((man >> (shift - 1)) & 1) ++h;           // round half up
        return static_cast<std::uint16_t>(sign | h);
    }
    std::uint32_t h = (static_cast<std::uint32_t>(exp) << 10) | (man >> 13);
    if (man & 0x1000) ++h;                           // round
    return static_cast<std::uint16_t>(sign | h);
}

// --- LZ4 ------------------------------------------------------------------------------

namespace {

bool lz4Block(const std::uint8_t* ip, std::size_t n, std::vector<std::uint8_t>& out, std::size_t cap) {
    const std::uint8_t* const end = ip + n;
    while (ip < end) {
        const std::uint8_t token = *ip++;
        std::size_t lit = token >> 4;
        if (lit == 15) {
            std::uint8_t b;
            do {
                if (ip >= end) return false;
                b = *ip++;
                lit += b;
            } while (b == 255);
        }
        if (lit > static_cast<std::size_t>(end - ip) || out.size() + lit > cap) return false;
        out.insert(out.end(), ip, ip + lit);
        ip += lit;
        if (ip >= end) break;                        // the last sequence is literals only
        if (end - ip < 2) return false;
        const std::size_t off = static_cast<std::size_t>(ip[0]) | (static_cast<std::size_t>(ip[1]) << 8);
        ip += 2;
        if (off == 0 || off > out.size()) return false;
        std::size_t len = token & 15;
        if (len == 15) {
            std::uint8_t b;
            do {
                if (ip >= end) return false;
                b = *ip++;
                len += b;
            } while (b == 255);
        }
        len += 4;
        if (out.size() + len > cap) return false;
        std::size_t from = out.size() - off;
        for (std::size_t k = 0; k < len; ++k) out.push_back(out[from + k]);   // may overlap itself
    }
    return true;
}

void emitLength(std::vector<std::uint8_t>& out, std::size_t n) {
    while (n >= 255) {
        out.push_back(255);
        n -= 255;
    }
    out.push_back(static_cast<std::uint8_t>(n));
}

// A greedy LZ4 block: a hash of the next four bytes finds where they were seen
// last. Far from the best LZ4 can do, but the files are a fraction of raw.
std::vector<std::uint8_t> lz4Compress(const std::uint8_t* src, std::size_t size) {
    std::vector<std::uint8_t> out;
    out.reserve(size / 2 + 16);
    std::size_t anchor = 0;
    const auto sequence = [&](std::size_t litEnd, std::size_t off, std::size_t matchLen) {
        const std::size_t lit = litEnd - anchor;
        const std::size_t m   = matchLen ? matchLen - 4 : 0;
        out.push_back(static_cast<std::uint8_t>((std::min<std::size_t>(lit, 15) << 4) |
                                                (matchLen ? std::min<std::size_t>(m, 15) : 0)));
        if (lit >= 15) emitLength(out, lit - 15);
        out.insert(out.end(), src + anchor, src + litEnd);
        if (!matchLen) return;
        out.push_back(static_cast<std::uint8_t>(off & 0xFF));
        out.push_back(static_cast<std::uint8_t>(off >> 8));
        if (m >= 15) emitLength(out, m - 15);
    };
    if (size >= 13) {
        constexpr int kBits = 14;
        std::vector<std::uint32_t> table(1u << kBits, 0);
        const auto read32 = [&](std::size_t i) {
            std::uint32_t v;
            std::memcpy(&v, src + i, 4);
            return v;
        };
        const std::size_t limit = size - 12;          // the last match starts 12 before the end
        std::size_t       i     = 0;
        while (i < limit) {
            const std::uint32_t seq = read32(i);
            const std::uint32_t h   = (seq * 2654435761u) >> (32 - kBits);
            const std::uint32_t ref = table[h];
            table[h]                = static_cast<std::uint32_t>(i + 1);
            if (ref && i + 1 - ref <= 65535 && read32(ref - 1) == seq) {
                const std::size_t r = ref - 1;
                std::size_t       len = 4;
                while (i + len < size - 5 && src[r + len] == src[i + len]) ++len;
                sequence(i, i - r, len);
                i += len;
                anchor = i;
            } else {
                ++i;
            }
        }
    }
    sequence(size, 0, 0);
    return out;
}

} // namespace

bool fastDecompress(const std::uint8_t* src, std::size_t srcSize, std::vector<std::uint8_t>& out,
                std::size_t expectedSize) {
    out.clear();
    out.reserve(expectedSize);
    if (srcSize < 1) return false;
    const int chunks = src[0];
    if (chunks == 0) return lz4Block(src + 1, srcSize - 1, out, expectedSize);
    std::size_t p = 1;
    for (int c = 0; c < chunks; ++c) {
        if (p + 4 > srcSize) return false;
        std::int32_t n;
        std::memcpy(&n, src + p, 4);
        p += 4;
        if (n < 0 || p + static_cast<std::size_t>(n) > srcSize) return false;
        if (!lz4Block(src + p, static_cast<std::size_t>(n), out, expectedSize)) return false;
        p += static_cast<std::size_t>(n);
    }
    return true;
}

std::vector<std::uint8_t> fastCompress(const std::uint8_t* src, std::size_t size) {
    // One chunk is what TfFastCompression writes up to LZ4's input limit (~2 GB):
    // a zero byte, then the block.
    std::vector<std::uint8_t> block = lz4Compress(src, size);
    block.insert(block.begin(), 0);
    return block;
}

// --- Integers ----------------------------------------------------------------------------

namespace {

// Deltas wrap as the unsigned values they are: a uint32 array stored as int32
// runs through the top bit, and signed overflow is undefined.
template <class Int>
Int wrapAdd(Int a, Int b) {
    using U = std::make_unsigned_t<Int>;
    return static_cast<Int>(static_cast<U>(a) + static_cast<U>(b));
}
template <class Int>
Int wrapSub(Int a, Int b) {
    using U = std::make_unsigned_t<Int>;
    return static_cast<Int>(static_cast<U>(a) - static_cast<U>(b));
}

template <class Int, class Small, class Medium>
bool decodeInts(const std::uint8_t* src, std::size_t srcSize, std::size_t count, std::vector<Int>& out) {
    out.clear();
    if (count == 0) return true;
    std::vector<std::uint8_t> raw;
    const std::size_t worst = sizeof(Int) + (count * 2 + 7) / 8 + count * sizeof(Int);
    if (!fastDecompress(src, srcSize, raw, worst)) return false;
    if (raw.size() < sizeof(Int) + (count * 2 + 7) / 8) return false;
    Int common;
    std::memcpy(&common, raw.data(), sizeof(Int));
    const std::uint8_t* codes = raw.data() + sizeof(Int);
    const std::uint8_t* vints = codes + (count * 2 + 7) / 8;
    const std::uint8_t* end   = raw.data() + raw.size();
    out.resize(count);
    Int prev = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const int code = (codes[i / 4] >> (2 * (i % 4))) & 3;
        switch (code) {
            case 0: prev = wrapAdd(prev, common); break;
            case 1: {
                if (vints + sizeof(Small) > end) return false;
                Small v;
                std::memcpy(&v, vints, sizeof v);
                vints += sizeof v;
                prev = wrapAdd(prev, static_cast<Int>(v));
                break;
            }
            case 2: {
                if (vints + sizeof(Medium) > end) return false;
                Medium v;
                std::memcpy(&v, vints, sizeof v);
                vints += sizeof v;
                prev = wrapAdd(prev, static_cast<Int>(v));
                break;
            }
            default: {
                if (vints + sizeof(Int) > end) return false;
                Int v;
                std::memcpy(&v, vints, sizeof v);
                vints += sizeof v;
                prev = wrapAdd(prev, static_cast<Int>(v));
                break;
            }
        }
        out[i] = prev;
    }
    return true;
}

template <class Int, class Small, class Medium>
std::vector<std::uint8_t> encodeInts(const std::vector<Int>& v) {
    const std::size_t n = v.size();
    if (n == 0) return {};
    std::vector<Int> d(n);
    Int prev = 0;
    for (std::size_t i = 0; i < n; ++i) {
        d[i] = wrapSub(v[i], prev);
        prev = v[i];
    }
    // The most common delta costs no bytes at all.
    std::unordered_map<Int, std::size_t> freq;
    Int common = d[0];
    std::size_t best = 0;
    for (Int x : d) {
        const std::size_t c = ++freq[x];
        if (c > best || (c == best && x > common)) { best = c; common = x; }
    }
    std::vector<std::uint8_t> buf(sizeof(Int) + (n * 2 + 7) / 8, 0);
    std::memcpy(buf.data(), &common, sizeof(Int));
    const std::size_t codeAt = sizeof(Int);
    for (std::size_t i = 0; i < n; ++i) {
        const Int x = d[i];
        int code;
        if (x == common) {
            code = 0;
        } else if (x >= std::numeric_limits<Small>::min() && x <= std::numeric_limits<Small>::max()) {
            code = 1;
            const Small s = static_cast<Small>(x);
            const auto* b = reinterpret_cast<const std::uint8_t*>(&s);
            buf.insert(buf.end(), b, b + sizeof s);
        } else if (x >= std::numeric_limits<Medium>::min() && x <= std::numeric_limits<Medium>::max()) {
            code = 2;
            const Medium s = static_cast<Medium>(x);
            const auto* b = reinterpret_cast<const std::uint8_t*>(&s);
            buf.insert(buf.end(), b, b + sizeof s);
        } else {
            code = 3;
            const auto* b = reinterpret_cast<const std::uint8_t*>(&x);
            buf.insert(buf.end(), b, b + sizeof x);
        }
        buf[codeAt + i / 4] = static_cast<std::uint8_t>(buf[codeAt + i / 4] | (code << (2 * (i % 4))));
    }
    return fastCompress(buf.data(), buf.size());
}

} // namespace

bool decodeInts32(const std::uint8_t* src, std::size_t srcSize, std::size_t count, std::vector<std::int32_t>& out) {
    return decodeInts<std::int32_t, std::int8_t, std::int16_t>(src, srcSize, count, out);
}

bool decodeInts64(const std::uint8_t* src, std::size_t srcSize, std::size_t count, std::vector<std::int64_t>& out) {
    return decodeInts<std::int64_t, std::int16_t, std::int32_t>(src, srcSize, count, out);
}

std::vector<std::uint8_t> encodeInts32(const std::vector<std::int32_t>& v) {
    return encodeInts<std::int32_t, std::int8_t, std::int16_t>(v);
}

std::vector<std::uint8_t> encodeInts64(const std::vector<std::int64_t>& v) {
    return encodeInts<std::int64_t, std::int16_t, std::int32_t>(v);
}

} // namespace fitzel::usd::crate
