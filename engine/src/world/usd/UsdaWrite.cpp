// A Layer as USDA text (UsdLayer.hpp).
#include <fitzel/world/UsdLayer.hpp>

#include <charconv>
#include <cmath>

namespace fitzel::usd {
namespace {

bool singlePrecision(const std::string& type) {
    std::string base = type.substr(0, type.find('['));
    if (base.empty()) return false;
    if (base == "float" || base == "half" || base.compare(0, 5, "float") == 0 || base.compare(0, 4, "half") == 0)
        return true;
    const char last = base.back();
    return last == 'f' || last == 'h';
}

bool integral(const std::string& type) {
    const std::string base = type.substr(0, type.find('['));
    return base == "int" || base == "uint" || base == "int64" || base == "uint64" || base == "uchar" ||
           base == "int2" || base == "int3" || base == "int4" || base == "bool";
}

void num(std::string& o, double v, bool single, bool isInt) {
    char b[64];
    std::to_chars_result r;
    if (isInt) {
        r = std::to_chars(b, b + sizeof b, static_cast<long long>(std::llround(v)));
    } else if (std::isinf(v)) {
        o += v < 0 ? "-inf" : "inf";
        return;
    } else if (std::isnan(v)) {
        o += "nan";
        return;
    } else if (single) {
        r = std::to_chars(b, b + sizeof b, static_cast<float>(v));
    } else {
        r = std::to_chars(b, b + sizeof b, v);
    }
    o.append(b, r.ptr);
}

std::string quoted(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n";  break;
            case '\t': o += "\\t";  break;
            default:   o += c;
        }
    }
    return o + "\"";
}

std::string asset(const std::string& s) {
    return s.find('@') == std::string::npos ? "@" + s + "@" : "@@@" + s + "@@@";
}

void indent(std::string& o, int depth) { o.append(static_cast<std::size_t>(depth) * 4, ' '); }

class Writer {
public:
    explicit Writer(const Layer& L) : L_(L) {}

    std::string run() {
        o_ = "#usda 1.0\n";
        const Spec* root = L_.spec("/");
        if (root) {
            std::string meta;
            for (const auto& [name, v] : root->fields) {
                if (name == "primChildren" || name == "subLayerOffsets") continue;
                if (name == "subLayers") {
                    const Value* offs = root->get("subLayerOffsets");
                    indent(meta, 1);
                    meta += "subLayers = [\n";
                    for (std::size_t i = 0; i < v.str.size(); ++i) {
                        indent(meta, 2);
                        meta += asset(v.str[i]);
                        if (offs && offs->num.size() >= 2 * i + 2 && (offs->num[2 * i] != 0.0 || offs->num[2 * i + 1] != 1.0)) {
                            meta += " (offset = ";
                            num(meta, offs->num[2 * i], false, false);
                            meta += "; scale = ";
                            num(meta, offs->num[2 * i + 1], false, false);
                            meta += ")";
                        }
                        meta += i + 1 < v.str.size() ? ",\n" : "\n";
                    }
                    indent(meta, 1);
                    meta += "]\n";
                    continue;
                }
                metadatum(meta, 1, name, v);
            }
            if (!meta.empty()) o_ += "(\n" + meta + ")\n";
            o_ += "\n";
            if (const Value* kids = root->get("primChildren"))
                for (std::size_t i = 0; i < kids->str.size(); ++i) {
                    if (i) o_ += "\n";
                    prim(childPath("/", kids->str[i]), kids->str[i], 0);
                }
        }
        return o_;
    }

private:
    // --- values ----------------------------------------------------------------
    static void element(std::string& o, const Value& v, std::size_t i, bool single, bool isInt) {
        const std::size_t w = v.width;
        if (w == 1) {
            num(o, v.num[i], single, isInt);
            return;
        }
        const bool matrix = w == 4 && v.type.compare(0, 6, "matrix") == 0 ? true : (w == 9 || w == 16);
        o += "(";
        if (matrix) {
            const std::size_t dim = w == 4 ? 2 : w == 9 ? 3 : 4;
            for (std::size_t r = 0; r < dim; ++r) {
                o += r ? ", (" : "(";
                for (std::size_t c = 0; c < dim; ++c) {
                    if (c) o += ", ";
                    num(o, v.num[i * w + r * dim + c], single, isInt);
                }
                o += ")";
            }
        } else {
            for (std::size_t c = 0; c < w; ++c) {
                if (c) o += ", ";
                num(o, v.num[i * w + c], single, isInt);
            }
        }
        o += ")";
    }

    static void value(std::string& o, const Value& v, int depth) {
        switch (v.kind) {
            case Value::Kind::Empty:
            case Value::Kind::Block: o += "None"; return;
            case Value::Kind::Number: {
                const bool single = singlePrecision(v.type), isInt = integral(v.type);
                if (!v.array) {
                    if (!v.num.empty()) element(o, v, 0, single, isInt);
                    else o += "None";
                    return;
                }
                o += "[";
                const std::size_t n = v.count();
                for (std::size_t i = 0; i < n; ++i) {
                    if (i) o += ", ";
                    element(o, v, i, single, isInt);
                }
                o += "]";
                return;
            }
            case Value::Kind::String:
            case Value::Kind::Path: {
                const bool isAsset = v.type.compare(0, 5, "asset") == 0;
                const bool isPath  = v.kind == Value::Kind::Path;
                const auto one = [&](const std::string& s) {
                    o += isPath ? "<" + s + ">" : isAsset ? asset(s) : quoted(s);
                };
                if (!v.array) {
                    one(v.text());
                    return;
                }
                o += "[";
                for (std::size_t i = 0; i < v.str.size(); ++i) {
                    if (i) o += ", ";
                    one(v.str[i]);
                }
                o += "]";
                return;
            }
            case Value::Kind::Enum: o += v.text(); return;
            case Value::Kind::Dict:
            case Value::Kind::Selection: {
                o += "{\n";
                if (v.more)
                    for (const auto& [k, item] : v.more->dict) {
                        indent(o, depth + 1);
                        o += dictType(item) + " " + k + " = ";
                        value(o, item, depth + 1);
                        o += "\n";
                    }
                indent(o, depth);
                o += "}";
                return;
            }
            default: o += "None"; return;
        }
    }

    static std::string dictType(const Value& v) {
        switch (v.kind) {
            case Value::Kind::Dict: return "dictionary";
            case Value::Kind::String:
                if (v.type.empty()) return v.array ? "string[]" : "string";
                return v.type;
            case Value::Kind::Number: return v.type.empty() ? "double" : v.type;
            default: return "string";
        }
    }

    // `bracket`: a list even for one item -- the grammar wants one for token
    // lists (apiSchemas); paths and references may stand alone.
    template <class T, class One>
    void listOp(std::string& o, int depth, const std::string& key, const ListOp<T>& op, One one, bool bracket = false) {
        const auto list = [&](const char* verb, const std::vector<T>& items, bool always) {
            if (items.empty() && !always) return;
            indent(o, depth);
            if (*verb) o += std::string(verb) + " ";
            o += key + " = ";
            if (items.empty()) {
                o += "None\n";
                return;
            }
            if (items.size() == 1 && !bracket) {
                one(o, items[0]);
            } else {
                o += "[";
                for (std::size_t i = 0; i < items.size(); ++i) {
                    if (i) o += ", ";
                    one(o, items[i]);
                }
                o += "]";
            }
            o += "\n";
        };
        if (op.isExplicit) {
            list("", op.explicitItems, true);
            return;
        }
        list("delete", op.deleted, false);
        list("add", op.added, false);
        list("prepend", op.prepended, false);
        list("append", op.appended, false);
        list("reorder", op.ordered, false);
    }

    void metadatum(std::string& o, int depth, const std::string& name, const Value& v) {
        static const std::unordered_map<std::string, std::string> kKey = {
            {"inheritPaths", "inherits"}, {"variantSetNames", "variantSets"},
            {"variantSelection", "variants"}, {"documentation", "doc"},
        };
        const auto k = kKey.find(name);
        const std::string key = k == kKey.end() ? name : k->second;
        if (v.kind == Value::Kind::TokenOp || v.kind == Value::Kind::PathOp) {
            const bool paths = v.kind == Value::Kind::PathOp;
            listOp(o, depth, key, v.more->op, [&](std::string& s, const std::string& x) {
                s += paths ? "<" + x + ">" : quoted(x);
            }, !paths);
            return;
        }
        if (v.kind == Value::Kind::RefOp) {
            listOp(o, depth, key, v.more->refs, [&](std::string& s, const Reference& r) {
                if (!r.asset.empty()) s += asset(r.asset);
                if (!r.prim.empty()) s += "<" + r.prim + ">";
                if (r.offset != 0.0 || r.scale != 1.0) {
                    s += " (offset = ";
                    num(s, r.offset, false, false);
                    s += "; scale = ";
                    num(s, r.scale, false, false);
                    s += ")";
                }
            });
            return;
        }
        indent(o, depth);
        o += key + " = ";
        if (v.kind == Value::Kind::Number && (v.type == "bool") && !v.array) o += v.number() != 0.0 ? "true" : "false";
        else value(o, v, depth);
        o += "\n";
    }

    // --- specs -----------------------------------------------------------------
    void prim(const std::string& path, const std::string& name, int depth) {
        const Spec* s = L_.spec(path);
        if (!s) return;
        const Value* spec = s->get("specifier");
        const Value* type = s->get("typeName");
        indent(o_, depth);
        o_ += (spec ? spec->text() : std::string("over"));
        if (type && !type->text().empty()) o_ += " " + type->text();
        o_ += " " + quoted(name);
        std::string meta;
        for (const auto& [f, v] : s->fields) {
            if (f == "specifier" || f == "typeName" || f == "primChildren" || f == "properties" ||
                f == "variantSetChildren")
                continue;
            metadatum(meta, depth + 1, f, v);
        }
        if (!meta.empty()) {
            o_ += " (\n" + meta;
            indent(o_, depth);
            o_ += ")";
        }
        o_ += "\n";
        indent(o_, depth);
        o_ += "{\n";
        body(path, *s, depth + 1);
        indent(o_, depth);
        o_ += "}\n";
    }

    void body(const std::string& path, const Spec& s, int depth) {
        bool any = false;
        if (const Value* props = s.get("properties"))
            for (const std::string& p : props->str) {
                property(propertyPath(path, p), p, depth);
                any = true;
            }
        if (const Value* kids = s.get("primChildren"))
            for (const std::string& k : kids->str) {
                if (any) o_ += "\n";
                prim(childPath(path, k), k, depth);
                any = true;
            }
        if (const Value* sets = s.get("variantSetChildren"))
            for (const std::string& set : sets->str) {
                if (any) o_ += "\n";
                any = true;
                indent(o_, depth);
                o_ += "variantSet " + quoted(set) + " = {\n";
                const Spec* vs = L_.spec(path + "{" + set + "=}");
                if (vs)
                    if (const Value* vars = vs->get("variantChildren"))
                        for (const std::string& v : vars->str) {
                            const std::string vp = path + "{" + set + "=" + v + "}";
                            const Spec* vspec = L_.spec(vp);
                            indent(o_, depth + 1);
                            o_ += quoted(v);
                            std::string meta;
                            if (vspec)
                                for (const auto& [f, val] : vspec->fields) {
                                    if (f == "specifier" || f == "typeName" || f == "primChildren" ||
                                        f == "properties" || f == "variantSetChildren")
                                        continue;
                                    metadatum(meta, depth + 2, f, val);
                                }
                            if (!meta.empty()) {
                                o_ += " (\n" + meta;
                                indent(o_, depth + 1);
                                o_ += ")";
                            }
                            o_ += " {\n";
                            if (vspec) body(vp, *vspec, depth + 2);
                            indent(o_, depth + 1);
                            o_ += "}\n";
                        }
                indent(o_, depth);
                o_ += "}\n";
            }
    }

    void property(const std::string& path, const std::string& name, int depth) {
        const Spec* s = L_.spec(path);
        if (!s) return;
        const Value* custom = s->get("custom");
        const Value* var    = s->get("variability");
        std::string head;
        if (custom && custom->number() != 0.0) head += "custom ";
        // Relationships are uniform unless marked: only the exception is written.
        if (s->type == SpecType::Relationship) {
            if (var && var->text() == "varying") head += "varying ";
        } else if (var && var->text() == "uniform") {
            head += "uniform ";
        }
        std::string meta;
        for (const auto& [f, v] : s->fields) {
            if (f == "custom" || f == "variability" || f == "typeName" || f == "default" || f == "timeSamples" ||
                f == "connectionPaths" || f == "targetPaths")
                continue;
            metadatum(meta, depth + 1, f, v);
        }
        const auto close = [&](std::string& o) {
            if (!meta.empty()) {
                o += " (\n" + meta;
                indent(o, depth);
                o += ")";
            }
            o += "\n";
        };
        if (s->type == SpecType::Relationship) {
            const Value* t = s->get("targetPaths");
            if (t && t->more) {
                std::string list;
                listOp(list, depth, head + "rel " + name, t->more->op,
                       [](std::string& o, const std::string& x) { o += "<" + x + ">"; });
                if (!meta.empty() && !list.empty() && list.back() == '\n') {
                    list.pop_back();
                    o_ += list;
                    close(o_);
                } else {
                    o_ += list;
                }
                if (list.empty()) {
                    indent(o_, depth);
                    o_ += head + "rel " + name;
                    close(o_);
                }
            } else {
                indent(o_, depth);
                o_ += head + "rel " + name;
                close(o_);
            }
            return;
        }
        const Value* type = s->get("typeName");
        const std::string t = type ? type->text() : std::string("token");
        const Value* d  = s->get("default");
        const Value* ts = s->get("timeSamples");
        const Value* cp = s->get("connectionPaths");
        if (d || (!ts && !cp)) {
            indent(o_, depth);
            o_ += head + t + " " + name;
            if (d) {
                o_ += " = ";
                value(o_, *d, depth);
            }
            close(o_);
            meta.clear();
        }
        if (ts && ts->more) {
            indent(o_, depth);
            o_ += head + t + " " + name + ".timeSamples = {\n";
            for (const auto& [time, sv] : ts->more->samples) {
                indent(o_, depth + 1);
                num(o_, time, false, false);
                o_ += ": ";
                value(o_, sv, depth + 1);
                o_ += ",\n";
            }
            indent(o_, depth);
            o_ += "}";
            close(o_);
            meta.clear();
        }
        if (cp && cp->more) {
            listOp(o_, depth, head + t + " " + name + ".connect", cp->more->op,
                   [](std::string& o, const std::string& x) { o += "<" + x + ">"; });
            if (!meta.empty()) {
                // A connection with nothing else: its metadata on a declaration of its own.
                indent(o_, depth);
                o_ += head + t + " " + name;
                close(o_);
            }
        }
    }

    const Layer& L_;
    std::string  o_;
};

} // namespace

std::string writeUsda(const Layer& layer) { return Writer(layer).run(); }

} // namespace fitzel::usd
