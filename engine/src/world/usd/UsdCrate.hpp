#pragma once

// What the crate reader and writer share: the type ids a ValueRep carries, the
// USD type names they stand for, LZ4 blocks and the integer coding the
// structural sections are compressed with. The format is Pixar's
// (pxr/usd/sdf/crateFile.cpp, crateDataTypes.h, integerCoding.cpp); this is
// written from its description, not taken from it.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace fitzel::usd::crate {

enum Type : std::uint8_t {
    Invalid = 0, Bool = 1, UChar = 2, Int = 3, UInt = 4, Int64 = 5, UInt64 = 6, Half = 7,
    Float = 8, Double = 9, String = 10, Token = 11, AssetPath = 12, Matrix2d = 13,
    Matrix3d = 14, Matrix4d = 15, Quatd = 16, Quatf = 17, Quath = 18, Vec2d = 19, Vec2f = 20,
    Vec2h = 21, Vec2i = 22, Vec3d = 23, Vec3f = 24, Vec3h = 25, Vec3i = 26, Vec4d = 27,
    Vec4f = 28, Vec4h = 29, Vec4i = 30, Dictionary = 31, TokenListOp = 32, StringListOp = 33,
    PathListOp = 34, ReferenceListOp = 35, IntListOp = 36, Int64ListOp = 37, UIntListOp = 38,
    UInt64ListOp = 39, PathVector = 40, TokenVector = 41, Specifier = 42, Permission = 43,
    Variability = 44, VariantSelectionMap = 45, TimeSamples = 46, Payload = 47,
    DoubleVector = 48, LayerOffsetVector = 49, StringVector = 50, ValueBlock = 51, VtValue = 52,
    UnregisteredValue = 53, UnregisteredValueListOp = 54, PayloadListOp = 55, TimeCode = 56,
    PathExpression = 57,
};

// A field's value as the crate stores it: a type, flags and 48 bits that are
// either the value itself (inlined) or where in the file it is.
struct Rep {
    std::uint64_t bits = 0;

    static constexpr std::uint64_t kArray      = 1ull << 63;
    static constexpr std::uint64_t kInlined    = 1ull << 62;
    static constexpr std::uint64_t kCompressed = 1ull << 61;
    static constexpr std::uint64_t kPayload    = (1ull << 48) - 1;

    Type          type() const { return static_cast<Type>((bits >> 48) & 0xFF); }
    bool          isArray() const { return bits & kArray; }
    bool          isInlined() const { return bits & kInlined; }
    bool          isCompressed() const { return bits & kCompressed; }
    std::uint64_t payload() const { return bits & kPayload; }

    static Rep make(Type t, bool inlined, bool array, std::uint64_t payload, bool compressed = false) {
        Rep r;
        r.bits = (static_cast<std::uint64_t>(t) << 48) | (payload & kPayload) |
                 (inlined ? kInlined : 0) | (array ? kArray : 0) | (compressed ? kCompressed : 0);
        return r;
    }
};

// Numbers per element of a numeric type, and the USD type name it is written as
// in text when nothing more specific is known (a Vec3f is a float3 -- whether it
// was a point3f or a color3f is the attribute's typeName field).
int         widthOf(Type t);
const char* typeNameOf(Type t);
// The crate type a USD value type name is stored as (point3f -> Vec3f).
Type        typeFromName(const std::string& base);

// Half floats.
float         halfToFloat(std::uint16_t h);
std::uint16_t floatToHalf(float f);

// --- LZ4 blocks, with USD's chunk header (TfFastCompression) ---------------------
// False on corrupt input.
bool fastDecompress(const std::uint8_t* src, std::size_t srcSize, std::vector<std::uint8_t>& out,
                std::size_t expectedSize);
std::vector<std::uint8_t> fastCompress(const std::uint8_t* src, std::size_t size);

// --- Integer coding (Usd_IntegerCompression): deltas, a common value, 2-bit codes
bool decodeInts32(const std::uint8_t* src, std::size_t srcSize, std::size_t count, std::vector<std::int32_t>& out);
bool decodeInts64(const std::uint8_t* src, std::size_t srcSize, std::size_t count, std::vector<std::int64_t>& out);
// Compressed (encoded, then LZ4), without the size prefix the file puts before it.
std::vector<std::uint8_t> encodeInts32(const std::vector<std::int32_t>& v);
std::vector<std::uint8_t> encodeInts64(const std::vector<std::int64_t>& v);

} // namespace fitzel::usd::crate
