// USDA, the text form of a layer (UsdLayer.hpp), read into Sdf fields.
//
// Recursive descent over the text, with the lexer pulled one token at a time.
// Attribute values are read by their declared type: a mesh's million points go
// straight from the text into a vector of doubles instead of through a tree of
// tuples first. Metadata, which is small, goes through a generic value tree.
#include <fitzel/world/UsdLayer.hpp>

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>

namespace fitzel::usd {
namespace {

// --- Types -------------------------------------------------------------------------

// How many numbers one element of a USD value type holds, 0 for the non-numeric
// ones (string, token, asset) and -1 for what is not a value type at all.
int typeWidth(const std::string& base) {
    static const std::unordered_map<std::string, int> kWidth = {
        {"bool", 1}, {"uchar", 1}, {"int", 1}, {"uint", 1}, {"int64", 1}, {"uint64", 1},
        {"half", 1}, {"float", 1}, {"double", 1}, {"timecode", 1},
        {"int2", 2}, {"int3", 3}, {"int4", 4},
        {"half2", 2}, {"half3", 3}, {"half4", 4},
        {"float2", 2}, {"float3", 3}, {"float4", 4},
        {"double2", 2}, {"double3", 3}, {"double4", 4},
        {"point3h", 3}, {"point3f", 3}, {"point3d", 3},
        {"normal3h", 3}, {"normal3f", 3}, {"normal3d", 3},
        {"vector3h", 3}, {"vector3f", 3}, {"vector3d", 3},
        {"color3h", 3}, {"color3f", 3}, {"color3d", 3},
        {"color4h", 4}, {"color4f", 4}, {"color4d", 4},
        {"texCoord2h", 2}, {"texCoord2f", 2}, {"texCoord2d", 2},
        {"texCoord3h", 3}, {"texCoord3f", 3}, {"texCoord3d", 3},
        {"quath", 4}, {"quatf", 4}, {"quatd", 4},
        {"matrix2d", 4}, {"matrix3d", 9}, {"matrix4d", 16}, {"frame4d", 16},
        {"string", 0}, {"token", 0}, {"asset", 0},
    };
    const auto it = kWidth.find(base);
    return it == kWidth.end() ? -1 : it->second;
}

// --- Lexer -------------------------------------------------------------------------

enum class Tok : std::uint8_t { End, Ident, Number, String, Asset, Path, Punct };

struct Token {
    Tok         t = Tok::End;
    std::string s;      // identifier, string contents, asset path, path, or the punctuation
    double      n = 0.0;
};

class Lexer {
public:
    explicit Lexer(const std::string& text) : s_(text) {
        // "#usda 1.0" looks like a comment and is one, as far as the grammar goes.
        skipSpace();
    }

    const Token& peek() {
        if (!have_) {
            next_ = lex();
            have_ = true;
        }
        return next_;
    }
    Token take() {
        peek();
        have_ = false;
        return std::move(next_);
    }
    bool isPunct(char c) { return peek().t == Tok::Punct && peek().s[0] == c; }
    bool isIdent(const char* w) { return peek().t == Tok::Ident && peek().s == w; }
    bool eat(char c) {
        if (!isPunct(c)) return false;
        take();
        return true;
    }
    bool eatIdent(const char* w) {
        if (!isIdent(w)) return false;
        take();
        return true;
    }
    int line() const { return line_; }

    // Numbers straight off the text up to the bracket that closes the value,
    // whatever nesting of ( ) and [ ] there is: the fast path for arrays.
    // Starts at the opening bracket (or a lone number). False on anything that is
    // not a number, bracket or comma.
    bool numbers(std::vector<double>& out) {
        if (have_) {
            // A single number already peeked.
            if (next_.t == Tok::Number) { out.push_back(next_.n); have_ = false; return true; }
            if (next_.t == Tok::Ident) {
                double v = 0;
                if (!identNumber(next_.s, v)) return false;
                out.push_back(v);
                have_ = false;
                return true;
            }
            if (next_.t != Tok::Punct || (next_.s[0] != '(' && next_.s[0] != '[')) return false;
            have_ = false;
        } else {
            skipSpace();
            if (p_ >= s_.size()) return false;
            if (s_[p_] != '(' && s_[p_] != '[') {
                const Token t = lex();
                if (t.t == Tok::Number) { out.push_back(t.n); return true; }
                double v = 0;
                if (t.t == Tok::Ident && identNumber(t.s, v)) { out.push_back(v); return true; }
                return false;
            }
            ++p_;
        }
        int depth = 1;
        while (depth > 0) {
            skipSpace();
            if (p_ >= s_.size()) return false;
            const char c = s_[p_];
            if (c == '(' || c == '[') { ++depth; ++p_; continue; }
            if (c == ')' || c == ']') { --depth; ++p_; continue; }
            if (c == ',') { ++p_; continue; }
            if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
                double v = 0;
                if (!number(v)) return false;
                out.push_back(v);
                continue;
            }
            if (std::isalpha(static_cast<unsigned char>(c))) {
                const Token t = lex();
                double v = 0;
                if (t.t != Tok::Ident || !identNumber(t.s, v)) return false;
                out.push_back(v);
                continue;
            }
            return false;
        }
        return true;
    }

    // Skip one balanced value: a bracketed group or a single token.
    void skipValue() {
        const Token t = take();
        if (t.t != Tok::Punct) return;
        const char open = t.s[0];
        if (open != '(' && open != '[' && open != '{') return;
        int depth = 1;
        while (depth > 0 && peek().t != Tok::End) {
            const Token u = take();
            if (u.t != Tok::Punct) continue;
            if (u.s[0] == '(' || u.s[0] == '[' || u.s[0] == '{') ++depth;
            if (u.s[0] == ')' || u.s[0] == ']' || u.s[0] == '}') --depth;
        }
    }

    static bool identNumber(const std::string& w, double& v) {
        if (w == "inf")  { v = std::numeric_limits<double>::infinity(); return true; }
        if (w == "nan")  { v = std::numeric_limits<double>::quiet_NaN(); return true; }
        if (w == "true") { v = 1.0; return true; }
        if (w == "false"){ v = 0.0; return true; }
        return false;
    }

private:
    void skipSpace() {
        for (;;) {
            while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\r' || s_[p_] == '\n')) {
                if (s_[p_] == '\n') ++line_;
                ++p_;
            }
            if (p_ >= s_.size()) return;
            if (s_[p_] == '#' || (s_[p_] == '/' && p_ + 1 < s_.size() && s_[p_ + 1] == '/')) {
                while (p_ < s_.size() && s_[p_] != '\n') ++p_;
                continue;
            }
            if (s_[p_] == '/' && p_ + 1 < s_.size() && s_[p_ + 1] == '*') {
                const std::size_t e = s_.find("*/", p_ + 2);
                for (std::size_t i = p_; i < (e == std::string::npos ? s_.size() : e); ++i)
                    if (s_[i] == '\n') ++line_;
                p_ = e == std::string::npos ? s_.size() : e + 2;
                continue;
            }
            return;
        }
    }

    bool number(double& v) {
        const char* b = s_.data() + p_;
        const char* e = s_.data() + s_.size();
        const char* q = b;
        if (q < e && *q == '+') ++q;
        if (q < e && *q == '-' && q + 1 < e && (q[1] == 'i' || q[1] == 'n')) {
            // -inf
            std::size_t w = 1;
            while (q + w < e && std::isalpha(static_cast<unsigned char>(q[w]))) ++w;
            const std::string word(q + 1, q + w);
            if (!identNumber(word, v)) return false;
            v = -v;
            p_ = static_cast<std::size_t>(q + w - s_.data());
            return true;
        }
        const auto r = std::from_chars(q, e, v);
        if (r.ec != std::errc{}) return false;
        p_ = static_cast<std::size_t>(r.ptr - s_.data());
        return true;
    }

    Token lex() {
        skipSpace();
        Token t;
        if (p_ >= s_.size()) return t;
        const char c = s_[p_];
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            const std::size_t b = p_;
            while (p_ < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[p_])) || s_[p_] == '_' ||
                                      s_[p_] == ':'))
                ++p_;
            // A namespaced name never ends on ':' -- a dictionary key followed by
            // one would: give it back.
            while (p_ > b + 1 && s_[p_ - 1] == ':') --p_;
            t.t = Tok::Ident;
            t.s = s_.substr(b, p_ - b);
            return t;
        }
        const char n1 = p_ + 1 < s_.size() ? s_[p_ + 1] : '\0';
        if ((c >= '0' && c <= '9') ||
            ((c == '-' || c == '+') && (std::isdigit(static_cast<unsigned char>(n1)) || n1 == '.' || n1 == 'i' || n1 == 'n')) ||
            (c == '.' && std::isdigit(static_cast<unsigned char>(n1)))) {
            t.t = Tok::Number;
            if (!number(t.n)) {
                t.t = Tok::Punct;
                t.s = std::string(1, s_[p_++]);
            }
            return t;
        }
        if (c == '"' || c == '\'') {
            t.t = Tok::String;
            const bool triple = p_ + 2 < s_.size() && s_[p_ + 1] == c && s_[p_ + 2] == c;
            p_ += triple ? 3 : 1;
            while (p_ < s_.size()) {
                const char d = s_[p_];
                if (d == '\\' && p_ + 1 < s_.size()) {
                    const char e = s_[p_ + 1];
                    switch (e) {
                        case 'n': t.s.push_back('\n'); break;
                        case 't': t.s.push_back('\t'); break;
                        case 'r': t.s.push_back('\r'); break;
                        default:  t.s.push_back(e);    break;
                    }
                    p_ += 2;
                    continue;
                }
                if (d == c && (!triple || (p_ + 2 < s_.size() && s_[p_ + 1] == c && s_[p_ + 2] == c))) {
                    p_ += triple ? 3 : 1;
                    break;
                }
                if (d == '\n') ++line_;
                t.s.push_back(d);
                ++p_;
            }
            return t;
        }
        if (c == '@') {
            t.t = Tok::Asset;
            if (s_.compare(p_, 3, "@@@") == 0) {
                const std::size_t e = s_.find("@@@", p_ + 3);
                t.s = s_.substr(p_ + 3, (e == std::string::npos ? s_.size() : e) - p_ - 3);
                p_ = e == std::string::npos ? s_.size() : e + 3;
            } else {
                const std::size_t e = s_.find('@', p_ + 1);
                t.s = s_.substr(p_ + 1, (e == std::string::npos ? s_.size() : e) - p_ - 1);
                p_ = e == std::string::npos ? s_.size() : e + 1;
            }
            return t;
        }
        if (c == '<') {
            t.t = Tok::Path;
            const std::size_t e = s_.find('>', p_ + 1);
            t.s = s_.substr(p_ + 1, (e == std::string::npos ? s_.size() : e) - p_ - 1);
            p_ = e == std::string::npos ? s_.size() : e + 1;
            return t;
        }
        t.t = Tok::Punct;
        t.s = std::string(1, c);
        ++p_;
        return t;
    }

    const std::string& s_;
    std::size_t        p_ = 0;
    int                line_ = 1;
    Token              next_;
    bool               have_ = false;
};

// --- A generic value, for metadata ---------------------------------------------------

struct PVal {
    enum class T : std::uint8_t { None, Number, Str, Asset, Path, Ident, Tuple, List, Dict } t = T::None;
    double            n = 0.0;
    std::string       s;
    std::vector<PVal> items;
    // Dict: (type, key, value) as items of three: s = type, items[0].s = key...
    std::vector<std::pair<std::string, std::pair<std::string, PVal>>> dict;
};

// --- The parser ------------------------------------------------------------------------

class Parser {
public:
    Parser(const std::string& text, Layer& layer) : lx_(text), L_(layer) {}

    bool run(std::string& err) {
        Spec& root = L_.make("/", SpecType::PseudoRoot);
        if (lx_.eat('(')) {
            if (!metadata(root, "/", Where::Layer)) return fail(err);
        }
        while (ok_ && lx_.peek().t != Tok::End) {
            if (lx_.isIdent("def") || lx_.isIdent("over") || lx_.isIdent("class")) {
                if (!prim("/")) break;
            } else if (lx_.isIdent("reorder")) {
                lx_.take();
                lx_.take();                 // rootPrims
                expect('=');
                lx_.skipValue();
            } else {
                error("expected a prim (def, over or class)");
            }
        }
        return ok_ ? true : fail(err);
    }

private:
    enum class Where { Layer, Prim, Property };

    bool fail(std::string& err) {
        err = msg_.empty() ? "USDA syntax error" : msg_;
        return false;
    }
    bool error(const std::string& what) {
        if (ok_) {
            const Token& t = lx_.peek();
            msg_ = "line " + std::to_string(lx_.line()) + ": " + what +
                   (t.t == Tok::End ? " (at the end)" : " (at '" + t.s + "')");
        }
        ok_ = false;
        return false;
    }
    bool expect(char c) {
        if (lx_.eat(c)) return true;
        return error(std::string("expected '") + c + "'");
    }

    static void addToken(Spec& s, const char* field, const std::string& name) {
        Value& v = s.set(field);
        if (v.empty()) v = Value::tokenVector({});
        for (const std::string& n : v.str)
            if (n == name) return;
        v.str.push_back(name);
    }

    // A path as written, made absolute: relative to the prim the statement is in.
    static std::string absolute(const std::string& anchorPrim, const std::string& p) {
        if (p.empty() || p[0] == '/') return p;
        std::string base = stripVariants(anchorPrim);
        std::string rest = p;
        for (;;) {
            if (rest.compare(0, 3, "../") == 0) {
                base = parentPath(base);
                rest = rest.substr(3);
            } else if (rest == "..") {
                base = parentPath(base);
                rest.clear();
            } else if (rest.compare(0, 2, "./") == 0) {
                rest = rest.substr(2);
            } else {
                break;
            }
        }
        if (rest.empty()) return base;
        if (rest[0] == '.') return base + rest;       // ".prop"
        return childPath(base, rest);
    }

    // --- generic values ---------------------------------------------------------------
    PVal value() {
        PVal v;
        const Token& t = lx_.peek();
        switch (t.t) {
            case Tok::Number: v.t = PVal::T::Number; v.n = lx_.take().n; return v;
            case Tok::String: v.t = PVal::T::Str;    v.s = lx_.take().s; return v;
            case Tok::Asset:  v.t = PVal::T::Asset;  v.s = lx_.take().s; return v;
            case Tok::Path:   v.t = PVal::T::Path;   v.s = lx_.take().s; return v;
            case Tok::Ident: {
                Token w = lx_.take();
                double n = 0;
                if (w.s == "None") return v;
                if (Lexer::identNumber(w.s, n)) { v.t = PVal::T::Number; v.n = n; return v; }
                v.t = PVal::T::Ident;
                v.s = std::move(w.s);
                return v;
            }
            case Tok::Punct: {
                const char c = t.s[0];
                if (c == '(' || c == '[') {
                    lx_.take();
                    v.t = c == '(' ? PVal::T::Tuple : PVal::T::List;
                    const char close = c == '(' ? ')' : ']';
                    while (ok_ && !lx_.isPunct(close)) {
                        if (lx_.peek().t == Tok::End) { error("unclosed list"); return v; }
                        v.items.push_back(value());
                        // A reference's (offset = ...) after an asset inside a list.
                        if (lx_.isPunct('(') && !v.items.empty() &&
                            (v.items.back().t == PVal::T::Asset || v.items.back().t == PVal::T::Path))
                            lx_.skipValue();
                        lx_.eat(',');
                    }
                    lx_.eat(close);
                    return v;
                }
                if (c == '{') {
                    lx_.take();
                    v.t = PVal::T::Dict;
                    while (ok_ && !lx_.isPunct('}')) {
                        if (lx_.peek().t == Tok::End) { error("unclosed dictionary"); return v; }
                        // [type] key = value
                        Token a = lx_.take();
                        std::string type, key;
                        if (lx_.isPunct('=')) {
                            key = a.s;
                        } else {
                            type = a.s;
                            if (lx_.isPunct('[')) { lx_.take(); lx_.eat(']'); type += "[]"; }
                            key = lx_.take().s;
                        }
                        if (!expect('=')) return v;
                        PVal item = value();
                        v.dict.emplace_back(key, std::make_pair(type, std::move(item)));
                        lx_.eat(';');
                        lx_.eat(',');
                    }
                    lx_.eat('}');
                    return v;
                }
                if (c == '-') {   // "-inf" lexed as punct + ident
                    lx_.take();
                    PVal inner = value();
                    inner.n = -inner.n;
                    return inner;
                }
                error("unexpected punctuation in a value");
                return v;
            }
            default:
                error("missing value");
                return v;
        }
    }

    static void flatten(const PVal& v, std::vector<double>& out) {
        if (v.t == PVal::T::Number) out.push_back(v.n);
        for (const PVal& i : v.items) flatten(i, out);
    }

    // A metadata value of no particular field, kept for what it looks like.
    static Value generic(const PVal& v, const std::string& type = {}) {
        switch (v.t) {
            case PVal::T::None:   return Value::block();
            case PVal::T::Number: return Value::real(v.n, type.empty() ? "double" : type);
            case PVal::T::Str:    return Value::string(v.s, type.empty() ? "string" : type);
            case PVal::T::Ident:  return Value::string(v.s, "token");
            case PVal::T::Asset:  return Value::string(v.s, "asset");
            case PVal::T::Path:   return Value::path(v.s);
            case PVal::T::Dict: {
                std::vector<std::pair<std::string, Value>> d;
                for (const auto& [k, tv] : v.dict) d.emplace_back(k, generic(tv.second, tv.first));
                return Value::dict(std::move(d));
            }
            case PVal::T::Tuple:
            case PVal::T::List: {
                bool allText = !v.items.empty();
                for (const PVal& i : v.items)
                    allText = allText && (i.t == PVal::T::Str || i.t == PVal::T::Asset || i.t == PVal::T::Ident);
                if (allText) {
                    std::vector<std::string> s;
                    for (const PVal& i : v.items) s.push_back(i.s);
                    return Value::strings(std::move(s), type.empty() ? "string[]" : type);
                }
                std::vector<double> n;
                flatten(v, n);
                const int w = v.items.empty() || v.items[0].items.empty()
                                  ? 1 : static_cast<int>(v.items[0].items.size());
                return Value::numbers(std::move(n), v.t == PVal::T::Tuple ? static_cast<int>(v.items.size()) : w,
                                      type.empty() ? "double[]" : type, v.t == PVal::T::List);
            }
        }
        return {};
    }

    // --- list ops ---------------------------------------------------------------------
    template <class T>
    static void put(ListOp<T>& op, const std::string& verb, std::vector<T> items, bool none) {
        if (verb.empty()) {
            op.isExplicit    = true;
            op.explicitItems = none ? std::vector<T>{} : std::move(items);
        } else if (verb == "prepend") {
            op.prepended = std::move(items);
        } else if (verb == "append") {
            op.appended = std::move(items);
        } else if (verb == "add") {
            op.added = std::move(items);
        } else if (verb == "delete") {
            op.deleted = std::move(items);
        } else if (verb == "reorder") {
            op.ordered = std::move(items);
        }
    }

    // references / payload / subLayers: assets with optional prim paths and
    // (offset = ...; scale = ...).
    bool references(std::vector<Reference>& out, bool& none, const std::string& anchor) {
        none = false;
        const auto one = [&]() -> bool {
            Reference r;
            if (lx_.peek().t == Tok::Asset) {
                r.asset = lx_.take().s;
                if (lx_.peek().t == Tok::Path) r.prim = lx_.take().s;
            } else if (lx_.peek().t == Tok::Path) {
                r.prim = absolute(anchor, lx_.take().s);
            } else {
                return error("expected an asset or a path");
            }
            if (lx_.eat('(')) {
                while (ok_ && !lx_.isPunct(')')) {
                    if (lx_.peek().t == Tok::End) return error("unclosed reference arguments");
                    Token k = lx_.take();
                    if (!expect('=')) return false;
                    PVal v = value();
                    if (k.s == "offset") r.offset = v.n;
                    else if (k.s == "scale") r.scale = v.n;
                    lx_.eat(';');
                    lx_.eat(',');
                }
                lx_.eat(')');
            }
            out.push_back(std::move(r));
            return true;
        };
        if (lx_.isIdent("None")) {
            lx_.take();
            none = true;
            return true;
        }
        if (lx_.eat('[')) {
            while (ok_ && !lx_.isPunct(']')) {
                if (lx_.peek().t == Tok::End) return error("unclosed list");
                if (!one()) return false;
                lx_.eat(',');
            }
            return expect(']');
        }
        return one();
    }

    // A list of paths (relationship targets, connections, inherits).
    bool pathList(std::vector<std::string>& out, bool& none, const std::string& anchor) {
        none = false;
        if (lx_.isIdent("None")) {
            lx_.take();
            none = true;
            return true;
        }
        if (lx_.peek().t == Tok::Path) {
            out.push_back(absolute(anchor, lx_.take().s));
            return true;
        }
        if (!lx_.eat('[')) return error("expected a path or a list of paths");
        while (ok_ && !lx_.isPunct(']')) {
            if (lx_.peek().t != Tok::Path) return error("expected a path");
            out.push_back(absolute(anchor, lx_.take().s));
            lx_.eat(',');
        }
        return expect(']');
    }

    // --- metadata --------------------------------------------------------------------
    bool metadata(Spec& spec, const std::string& path, Where where) {
        while (ok_ && !lx_.isPunct(')')) {
            const Token& t = lx_.peek();
            if (t.t == Tok::End) return error("unclosed metadata");
            if (t.t == Tok::String) {                 // a bare string is the documentation
                spec.set("documentation") = Value::string(lx_.take().s);
                continue;
            }
            if (t.t != Tok::Ident) return error("expected a metadata name");
            std::string verb;
            if (t.s == "prepend" || t.s == "append" || t.s == "add" || t.s == "delete" || t.s == "reorder")
                verb = lx_.take().s;
            std::string key = lx_.take().s;
            if (!expect('=')) return false;
            const std::string anchor = where == Where::Property ? parentPath(path) : path;
            if (key == "references" || key == "payload") {
                std::vector<Reference> refs;
                bool none = false;
                if (!references(refs, none, anchor)) return false;
                Value& v = spec.set(key);
                if (v.empty()) v = Value::refOp({}, key == "payload" ? "payloadListOp" : "referenceListOp");
                put(v.more->refs, verb, std::move(refs), none);
            } else if (key == "subLayers" && where == Where::Layer) {
                std::vector<Reference> refs;
                bool none = false;
                if (!references(refs, none, "/")) return false;
                std::vector<std::string> ids;
                std::vector<double> offsets;
                for (const Reference& r : refs) {
                    ids.push_back(r.asset);
                    offsets.push_back(r.offset);
                    offsets.push_back(r.scale);
                }
                spec.set("subLayers") = Value::strings(std::move(ids), "string[]");
                spec.set("subLayerOffsets") = Value::numbers(std::move(offsets), 2, "layerOffsetVector", true);
            } else if (key == "inherits" || key == "specializes") {
                std::vector<std::string> ps;
                bool none = false;
                if (!pathList(ps, none, anchor)) return false;
                Value& v = spec.set(key == "inherits" ? "inheritPaths" : "specializes");
                if (v.empty()) v = Value::pathOp({});
                put(v.more->op, verb, std::move(ps), none);
            } else if (key == "variantSets" || key == "apiSchemas") {
                PVal pv = value();
                std::vector<std::string> names;
                if (pv.t == PVal::T::Str) names.push_back(pv.s);
                for (const PVal& i : pv.items) names.push_back(i.s);
                const char* field = key == "variantSets" ? "variantSetNames" : "apiSchemas";
                Value& v = spec.set(field);
                if (v.empty()) v = Value::tokenOp({}, key == "variantSets" ? "stringListOp" : "tokenListOp");
                put(v.more->op, verb, std::move(names), pv.t == PVal::T::None);
            } else if (key == "variants") {
                PVal pv = value();
                std::vector<std::pair<std::string, std::string>> sel;
                for (const auto& [k, tv] : pv.dict) sel.emplace_back(k, tv.second.s);
                spec.set("variantSelection") = Value::selections(std::move(sel));
            } else if (key == "doc") {
                spec.set("documentation") = Value::string(value().s);
            } else if (key == "kind" || key == "defaultPrim" || key == "upAxis" || key == "interpolation" ||
                       key == "colorSpace" || key == "bindMaterialAs" || key == "connectability" ||
                       key == "renderType") {
                spec.set(key) = Value::string(value().s, "token");
            } else if (key == "active" || key == "instanceable" || key == "hidden") {
                const PVal pv = value();
                spec.set(key) = Value::boolean(pv.t == PVal::T::Number ? pv.n != 0.0
                                                                        : pv.s == "true");
            } else if (key == "elementSize") {
                spec.set(key) = Value::integer(static_cast<long long>(value().n));
            } else if (key == "permission") {
                spec.set(key) = Value::enumerant(value().s, "permission");
            } else {
                const PVal pv = value();
                if (!ok_) return false;
                spec.set(key) = generic(pv);
            }
            lx_.eat(';');
        }
        return expect(')');
    }

    // --- prims -----------------------------------------------------------------------
    bool prim(const std::string& parent) {
        const std::string specifier = lx_.take().s;
        std::string type;
        if (lx_.peek().t == Tok::Ident) type = lx_.take().s;
        if (lx_.peek().t != Tok::String) return error("expected the prim's name");
        const std::string name = lx_.take().s;
        const std::string path = childPath(parent, name);
        addToken(L_.make(parent, parent == "/" ? SpecType::PseudoRoot : SpecType::Prim), "primChildren", name);
        Spec& s = L_.make(path, SpecType::Prim);
        // "over" is the fallback, and Sdf keeps no field for it.
        if (specifier != "over") s.set("specifier") = Value::enumerant(specifier, "specifier");
        if (!type.empty()) s.set("typeName") = Value::string(type, "token");
        if (lx_.eat('(') && !metadata(L_.specs[path], path, Where::Prim)) return false;
        if (!expect('{')) return false;
        return body(path) && expect('}');
    }

    bool body(const std::string& path) {
        while (ok_ && !lx_.isPunct('}')) {
            const Token& t = lx_.peek();
            if (t.t == Tok::End) return error("unclosed prim");
            if (t.t != Tok::Ident) return error("expected a property, a prim or a variant set");
            if (t.s == "def" || t.s == "over" || t.s == "class") {
                if (!prim(path)) return false;
            } else if (t.s == "variantSet") {
                if (!variantSet(path)) return false;
            } else if (t.s == "reorder" ) {
                lx_.take();
                if (lx_.isIdent("nameChildren") || lx_.isIdent("properties")) {
                    lx_.take();
                    if (!expect('=')) return false;
                    lx_.skipValue();
                } else if (!property(path, "reorder")) {
                    return false;
                }
            } else if (t.s == "prepend" || t.s == "append" || t.s == "add" || t.s == "delete") {
                const std::string verb = lx_.take().s;
                if (!property(path, verb)) return false;
            } else {
                if (!property(path, {})) return false;
            }
            lx_.eat(';');
        }
        return ok_;
    }

    bool variantSet(const std::string& path) {
        lx_.take();   // variantSet
        if (lx_.peek().t != Tok::String) return error("expected the variant set's name");
        const std::string set = lx_.take().s;
        if (!expect('=') || !expect('{')) return false;
        addToken(L_.specs[path], "variantSetChildren", set);
        const std::string setPath = path + "{" + set + "=}";
        L_.make(setPath, SpecType::VariantSet);
        while (ok_ && !lx_.isPunct('}')) {
            if (lx_.peek().t != Tok::String) return error("expected a variant's name");
            const std::string variant = lx_.take().s;
            addToken(L_.specs[setPath], "variantChildren", variant);
            const std::string vPath = path + "{" + set + "=" + variant + "}";
            L_.make(vPath, SpecType::Variant);
            if (lx_.eat('(') && !metadata(L_.specs[vPath], vPath, Where::Prim)) return false;
            if (!expect('{') || !body(vPath) || !expect('}')) return false;
        }
        return expect('}');
    }

    bool property(const std::string& prim, const std::string& verb) {
        bool custom = false;
        std::string variability;
        for (;;) {
            if (lx_.eatIdent("custom")) { custom = true; continue; }
            if (lx_.isIdent("uniform") || lx_.isIdent("varying") || lx_.isIdent("config")) {
                variability = lx_.take().s;
                continue;
            }
            break;
        }
        if (lx_.peek().t != Tok::Ident) return error("expected a property type");
        const bool rel = lx_.isIdent("rel");
        std::string type = lx_.take().s;
        if (!rel && lx_.isPunct('[')) {
            lx_.take();
            if (!expect(']')) return false;
            type += "[]";
        }
        if (lx_.peek().t != Tok::Ident && lx_.peek().t != Tok::String) return error("expected a property name");
        std::string name = lx_.take().s;
        std::string suffix;
        while (lx_.eat('.')) {
            if (lx_.peek().t != Tok::Ident) return error("expected connect, timeSamples or spline");
            suffix = lx_.take().s;
        }
        const std::string ppath = propertyPath(prim, name);
        addToken(L_.specs[prim], "properties", name);
        Spec& s = L_.make(ppath, rel ? SpecType::Relationship : SpecType::Attribute);
        if (custom) s.set("custom") = Value::boolean(true);
        // A relationship is uniform unless it says otherwise; Sdf stores it.
        if (variability == "uniform" || (rel && variability != "varying"))
            s.set("variability") = Value::enumerant("uniform", "variability");
        else if (rel)
            s.set("variability") = Value::enumerant("varying", "variability");
        if (!rel && s.get("typeName") == nullptr) s.set("typeName") = Value::string(type, "token");

        if (rel) {
            if (lx_.eat('=')) {
                std::vector<std::string> targets;
                bool none = false;
                if (!pathList(targets, none, prim)) return false;
                Value& v = L_.specs[ppath].set("targetPaths");
                if (v.empty()) v = Value::pathOp({});
                put(v.more->op, verb, std::move(targets), none);
            }
        } else if (suffix == "connect") {
            if (!expect('=')) return false;
            std::vector<std::string> targets;
            bool none = false;
            if (!pathList(targets, none, prim)) return false;
            Value& v = L_.specs[ppath].set("connectionPaths");
            if (v.empty()) v = Value::pathOp({});
            put(v.more->op, verb, std::move(targets), none);
        } else if (suffix == "timeSamples") {
            if (!expect('=') || !expect('{')) return false;
            std::vector<std::pair<double, Value>> samples;
            while (ok_ && !lx_.isPunct('}')) {
                if (lx_.peek().t != Tok::Number) return error("expected a time");
                const double time = lx_.take().n;
                if (!expect(':')) return false;
                samples.emplace_back(time, typed(type));
                if (!ok_) return false;
                lx_.eat(',');
            }
            if (!expect('}')) return false;
            L_.specs[ppath].set("timeSamples") = Value::samples(std::move(samples));
        } else if (suffix == "spline") {
            if (!expect('=')) return false;
            lx_.skipValue();
        } else if (lx_.eat('=')) {
            Value v = typed(type);
            if (!ok_) return false;
            L_.specs[ppath].set("default") = std::move(v);
        }
        if (lx_.eat('(') && !metadata(L_.specs[ppath], ppath, Where::Property)) return false;
        return ok_;
    }

    // A value of a declared type.
    Value typed(const std::string& type) {
        if (lx_.isIdent("None")) {
            lx_.take();
            return Value::block();
        }
        const bool array = type.size() > 2 && type.compare(type.size() - 2, 2, "[]") == 0;
        const std::string base = array ? type.substr(0, type.size() - 2) : type;
        const int width = typeWidth(base);
        if (width > 0) {
            std::vector<double> n;
            if (!lx_.numbers(n)) {
                error("expected numbers for a " + type);
                return {};
            }
            return Value::numbers(std::move(n), width, type, array);
        }
        if (width == 0) {
            const Tok want = base == "asset" ? Tok::Asset : Tok::String;
            if (!array) {
                if (lx_.peek().t != want) {
                    error("expected a " + base);
                    return {};
                }
                return Value::string(lx_.take().s, base);
            }
            std::vector<std::string> items;
            if (!lx_.eat('[')) {
                error("expected a list");
                return {};
            }
            while (ok_ && !lx_.isPunct(']')) {
                if (lx_.peek().t != want) {
                    error("expected a " + base);
                    return {};
                }
                items.push_back(lx_.take().s);
                lx_.eat(',');
            }
            lx_.eat(']');
            return Value::strings(std::move(items), type);
        }
        // dictionary, opaque, anything newer than this reader: kept as it looks.
        return generic(value(), type);
    }

    Lexer       lx_;
    Layer&      L_;
    bool        ok_ = true;
    std::string msg_;
};

} // namespace

bool parseUsda(const std::string& text, Layer& out, std::string& err) {
    if (text.compare(0, 5, "#usda") != 0) {
        err = "not USDA text (no #usda header)";
        return false;
    }
    Parser p(text, out);
    return p.run(err);
}

} // namespace fitzel::usd
