// The layer data model (UsdLayer.hpp): values, specs, paths.
#include <fitzel/world/UsdLayer.hpp>

#include <cstring>

namespace fitzel::usd {

std::size_t Value::count() const {
    switch (kind) {
        case Kind::Number: return width ? num.size() / width : 0;
        case Kind::String:
        case Kind::Path:   return str.size();
        default:           return kind == Kind::Empty ? 0 : 1;
    }
}

double Value::number(std::size_t i, double fallback) const {
    return (kind == Kind::Number && i < num.size()) ? num[i] : fallback;
}

const std::string& Value::text(std::size_t i) const {
    static const std::string none;
    return i < str.size() ? str[i] : none;
}

Value Value::block() {
    Value v;
    v.kind = Kind::Block;
    return v;
}

Value Value::boolean(bool b) { return numbers({b ? 1.0 : 0.0}, 1, "bool", false); }

Value Value::integer(long long n, const std::string& type) {
    return numbers({static_cast<double>(n)}, 1, type, false);
}

Value Value::real(double d, const std::string& type) { return numbers({d}, 1, type, false); }

Value Value::numbers(std::vector<double> n, int width, const std::string& type, bool array) {
    Value v;
    v.kind  = Kind::Number;
    v.num   = std::move(n);
    v.width = static_cast<std::uint8_t>(width < 1 ? 1 : width);
    v.type  = type;
    v.array = array;
    return v;
}

Value Value::string(const std::string& s, const std::string& type) {
    Value v;
    v.kind = Kind::String;
    v.str  = {s};
    v.type = type;
    return v;
}

Value Value::strings(std::vector<std::string> s, const std::string& type) {
    Value v;
    v.kind  = Kind::String;
    v.str   = std::move(s);
    v.type  = type;
    v.array = true;
    return v;
}

Value Value::tokenVector(std::vector<std::string> s) {
    Value v = strings(std::move(s), "token[]");
    v.type  = "tokenVector";
    return v;
}

Value Value::path(const std::string& p) {
    Value v;
    v.kind = Kind::Path;
    v.str  = {p};
    v.type = "path";
    return v;
}

Value Value::paths(std::vector<std::string> p) {
    Value v;
    v.kind  = Kind::Path;
    v.str   = std::move(p);
    v.type  = "pathVector";
    v.array = true;
    return v;
}

Value Value::enumerant(const std::string& e, const std::string& type) {
    Value v;
    v.kind = Kind::Enum;
    v.str  = {e};
    v.type = type;
    return v;
}

Value Value::tokenOp(ListOp<std::string> op, const std::string& type) {
    Value v;
    v.kind     = Kind::TokenOp;
    v.type     = type;
    v.more     = std::make_shared<More>();
    v.more->op = std::move(op);
    return v;
}

Value Value::pathOp(ListOp<std::string> op) {
    Value v    = tokenOp(std::move(op), "pathListOp");
    v.kind     = Kind::PathOp;
    return v;
}

Value Value::refOp(ListOp<Reference> op, const std::string& type) {
    Value v;
    v.kind       = Kind::RefOp;
    v.type       = type;
    v.more       = std::make_shared<More>();
    v.more->refs = std::move(op);
    return v;
}

Value Value::dict(std::vector<std::pair<std::string, Value>> d) {
    Value v;
    v.kind       = Kind::Dict;
    v.type       = "dictionary";
    v.more       = std::make_shared<More>();
    v.more->dict = std::move(d);
    return v;
}

Value Value::selections(std::vector<std::pair<std::string, std::string>> sel) {
    Value v;
    v.kind = Kind::Selection;
    v.type = "variantSelectionMap";
    v.more = std::make_shared<More>();
    for (auto& [set, choice] : sel) v.more->dict.emplace_back(set, string(choice));
    return v;
}

Value Value::samples(std::vector<std::pair<double, Value>> s) {
    Value v;
    v.kind          = Kind::Samples;
    v.type          = "timeSamples";
    v.more          = std::make_shared<More>();
    v.more->samples = std::move(s);
    return v;
}

const Value* Spec::get(const std::string& name) const {
    for (const auto& [n, v] : fields)
        if (n == name) return &v;
    return nullptr;
}

Value& Spec::set(const std::string& name) {
    for (auto& [n, v] : fields)
        if (n == name) return v;
    fields.emplace_back(name, Value{});
    return fields.back().second;
}

const Spec* Layer::spec(const std::string& path) const {
    const auto it = specs.find(path);
    return it == specs.end() ? nullptr : &it->second;
}

Spec& Layer::make(const std::string& path, SpecType type) {
    Spec& s = specs[path];
    if (s.type == SpecType::Unknown) s.type = type;
    return s;
}

std::string childPath(const std::string& prim, const std::string& name) {
    if (prim.empty() || prim == "/") return "/" + name;
    if (prim.back() == '}') return prim + name;   // inside a variant: "/A{v=x}" + "B"
    return prim + "/" + name;
}

std::string propertyPath(const std::string& prim, const std::string& name) {
    return prim + "." + name;
}

// The position just past the prim part of a path: where '.' starts a property.
// A '.' inside a variant selection ("{lod=0.5}") is not one.
static std::size_t propertyDot(const std::string& p) {
    int depth = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '{') ++depth;
        else if (p[i] == '}') --depth;
        else if (p[i] == '.' && depth == 0) return i;
        else if (p[i] == '[' && depth == 0) return i;   // a relational attribute's target
    }
    return std::string::npos;
}

std::string parentPath(const std::string& path) {
    if (path.empty() || path == "/") return {};
    const std::size_t dot = propertyDot(path);
    if (dot != std::string::npos) return path.substr(0, dot);
    if (path.back() == '}') {                        // "/A{v=x}" -> "/A"
        const std::size_t open = path.rfind('{');
        return open == std::string::npos ? std::string{} : path.substr(0, open);
    }
    // The last '/' or '}' outside braces.
    int depth = 0;
    for (std::size_t i = path.size(); i-- > 0;) {
        const char c = path[i];
        if (c == '}' && i + 1 != path.size()) {
            if (depth == 0) return path.substr(0, i + 1);   // "/A{v=x}B" -> "/A{v=x}"
            ++depth;
        } else if (c == '}') {
            ++depth;
        } else if (c == '{') {
            --depth;
        } else if (c == '/' && depth == 0) {
            return i == 0 ? std::string("/") : path.substr(0, i);
        }
    }
    return "/";
}

std::string pathName(const std::string& path) {
    const std::size_t dot = propertyDot(path);
    if (dot != std::string::npos) return path.substr(dot + 1);
    const std::size_t cut = path.find_last_of("/}");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

std::string stripVariants(const std::string& path) {
    std::string out;
    out.reserve(path.size());
    int depth = 0;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const char c = path[i];
        if (c == '{') {
            ++depth;
            continue;
        }
        if (c == '}') {
            --depth;
            // "/A{v=x}B": the prim inside the variant is a child of A.
            if (depth == 0 && i + 1 < path.size() && path[i + 1] != '{' && path[i + 1] != '.' &&
                path[i + 1] != '/')
                out.push_back('/');
            continue;
        }
        if (depth == 0) out.push_back(c);
    }
    return out.empty() ? std::string("/") : out;
}

bool readLayer(const std::vector<std::uint8_t>& bytes, Layer& out, std::string& err) {
    if (bytes.size() >= 8 && std::memcmp(bytes.data(), "PXR-USDC", 8) == 0)
        return readUsdc(bytes.data(), bytes.size(), out, err);
    if (bytes.size() >= 5 && std::memcmp(bytes.data(), "#usda", 5) == 0)
        return parseUsda(std::string(bytes.begin(), bytes.end()), out, err);
    if (bytes.size() >= 4 && bytes[0] == 'P' && bytes[1] == 'K') {
        err = "a .usdz package, not a layer";
        return false;
    }
    err = bytes.empty() ? "empty or missing file" : "not a USD layer (neither #usda nor PXR-USDC)";
    return false;
}

} // namespace fitzel::usd
