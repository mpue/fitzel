#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// Numbers in a parametric design (CadDesign.hpp) are never plain numbers: every
// field -- a sketch dimension, an extrusion's distance, a pattern's count -- is
// an expression, "Width / 2 + 3 mm", evaluated against the design's parameter
// table on every rebuild. That is the whole point of a parametric model: change
// Width and everything that was measured from it follows.
//
// UNITS ARE PART OF THE VALUE. A quantity carries its dimension as powers of
// millimetres and degrees, so "10 mm * 2" is a length, "Width * Depth" an area
// and "atan(H / W)" an angle; adding a length to an angle is an error said in
// words rather than a silently wrong model. Lengths are kept in millimetres
// (in, cm, m, um and ft convert on the way in), angles in degrees (rad
// converts). A number written without a unit is BARE: it takes the unit of
// whatever it meets ("Width + 5" adds five millimetres), and a bare result in a
// length field is millimetres -- what anyone typing "40" into a length means.
//
// The language: + - * / ^ (power), unary -, comparisons (< <= > >= == !=, 1 or
// 0), && || !, c ? a : b, parentheses, pi and e, and the functions sin cos tan
// asin acos atan atan2 sqrt abs min max floor ceil round. Trigonometry takes and
// gives degrees -- what a sketch's angles are in.
//
// Pure data, no GL, no ImGui: the panel, the check and the scene loader share it.
namespace cad {

// Powers of millimetres and degrees.
struct Unit {
    int len = 0;
    int ang = 0;
    bool operator==(const Unit&) const = default;
};
inline constexpr Unit kBareUnit{0, 0};
inline constexpr Unit kLength{1, 0};
inline constexpr Unit kAngle{0, 1};

struct Quantity {
    double v = 0.0;
    Unit   u;
    bool   bare = true;   // written without a unit anywhere: takes the unit it meets
};

struct ExprNode;

// A parsed expression. Cheap to copy (the tree is shared and never changed).
class Expr {
public:
    // False with `err` (and the column it happened at in `errPos`) on a syntax error.
    bool parse(const std::string& text, std::string& err, int* errPos = nullptr);
    bool empty() const { return !m_root; }
    // The names it reads (parameters), each once.
    std::vector<std::string> names() const;

    // Look a name up: null when there is no such parameter.
    using Lookup = const Quantity* (*)(const void* ctx, const std::string& name);
    bool eval(Lookup lookup, const void* ctx, Quantity& out, std::string& err) const;

private:
    std::shared_ptr<const ExprNode> m_root;
};

// The evaluated parameters, by name.
class Scope {
public:
    void set(const std::string& name, const Quantity& q) { m_vals[name] = q; }
    const Quantity* find(const std::string& name) const {
        const auto it = m_vals.find(name);
        return it == m_vals.end() ? nullptr : &it->second;
    }
    void clear() { m_vals.clear(); }

    // `text` evaluated as a field of unit `want`: a bare result takes it, any
    // other unit is an error. An empty text is `fallback`.
    bool evalAs(const std::string& text, Unit want, double& out, std::string& err,
                double fallback = 0.0) const;
    // The same for a whole number (a count): rounded, at least `lo`.
    bool evalCount(const std::string& text, int lo, int& out, std::string& err) const;

private:
    std::unordered_map<std::string, Quantity> m_vals;
};

// A user parameter: a name, what it is ("Width", "40 mm") and a note.
struct Param {
    std::string name;
    std::string expr;
    std::string comment;
    // Set by evaluate():
    Quantity    value;
    std::string error;
};

// A named set of parameter values that differ from the table's: the same
// design as an M3 and an M4 version, a small and a large one. Switching the
// active variant is all it takes to rebuild the other.
struct Variant {
    std::string name;
    std::vector<std::pair<std::string, std::string>> values;   // parameter, expression
    const std::string* find(const std::string& param) const {
        for (const auto& [n, e] : values)
            if (n == param) return &e;
        return nullptr;
    }
};

// Every parameter in the order they depend on each other (each one's
// expression, or the variant's for it), into `scope`. A parameter that reads
// an unknown name, sits in a cycle or fails to evaluate gets its `error` and
// is left out of the scope -- the ones that read it fail in turn, the rest
// evaluate. True when none failed.
bool evaluate(std::vector<Param>& params, const Variant* variant, Scope& scope);

// "Width", "d_2", "M3_clearance": a letter or _, then letters, digits, _ -- and
// not a unit, a constant or a function, which would be ambiguous to read.
bool validName(const std::string& name);

// Unit names (mm, in, deg, ...) and what one of them is in the base unit.
bool unitOf(const std::string& word, Unit& u, double& scale);

// "12.5 mm", "30 deg", "4", "250 mm^2": shortest exact-enough form.
std::string format(const Quantity& q);
std::string formatNumber(double v);   // "12.5", "0.333333", "-4"

// A fresh name "<stem><n>" (d1, d2, ...) not in use by `params`.
std::string freshName(const std::vector<Param>& params, const std::string& stem);

} // namespace cad
