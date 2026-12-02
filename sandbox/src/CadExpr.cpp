#include "CadExpr.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>

namespace cad {

struct ExprNode {
    enum Kind { Num, UnitWord, Name, Neg, Not, Bin, Call, Ternary } kind = Num;
    double      v = 0.0;          // Num; UnitWord: its scale
    Unit        u;                // UnitWord
    std::string name;             // Name, Call
    std::string op;               // Bin: + - * / ^ < <= > >= == != && ||
    std::vector<std::shared_ptr<const ExprNode>> kids;
};

namespace {

constexpr double kPi = 3.14159265358979323846;

using NodeP = std::shared_ptr<const ExprNode>;

struct UnitDef {
    const char* word;
    Unit        u;
    double      scale;
};
constexpr UnitDef kUnits[] = {
    {"mm", kLength, 1.0},     {"cm", kLength, 10.0},       {"m", kLength, 1000.0},
    {"um", kLength, 0.001},   {"in", kLength, 25.4},       {"ft", kLength, 304.8},
    {"deg", kAngle, 1.0},     {"rad", kAngle, 180.0 / kPi},
};

const char* const kFunctions[] = {"sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sqrt",
                                  "abs", "min", "max", "floor", "ceil", "round"};

bool isFunction(const std::string& w) {
    for (const char* f : kFunctions)
        if (w == f) return true;
    return false;
}

// --- Parsing --------------------------------------------------------------------------

class Parser {
public:
    explicit Parser(const std::string& s) : m_s(s) {}

    NodeP parseAll(std::string& err, int& pos) {
        NodeP n = ternary();
        skip();
        if (m_err.empty() && m_i < m_s.size()) fail("unexpected '" + std::string(1, m_s[m_i]) + "'");
        err = m_err;
        pos = static_cast<int>(m_errAt);
        return m_err.empty() ? n : nullptr;
    }

private:
    void skip() {
        while (m_i < m_s.size() && std::isspace(static_cast<unsigned char>(m_s[m_i]))) ++m_i;
    }
    bool peek(const char* t) {
        skip();
        const std::size_t n = std::char_traits<char>::length(t);
        return m_s.compare(m_i, n, t) == 0;
    }
    bool eat(const char* t) {
        if (!peek(t)) return false;
        m_i += std::char_traits<char>::length(t);
        return true;
    }
    void fail(const std::string& what) {
        if (!m_err.empty()) return;
        m_err = what;
        m_errAt = m_i;
    }
    static NodeP bin(const char* op, NodeP a, NodeP b) {
        auto n = std::make_shared<ExprNode>();
        n->kind = ExprNode::Bin;
        n->op = op;
        n->kids = {std::move(a), std::move(b)};
        return n;
    }
    bool identStart() {
        skip();
        return m_i < m_s.size() && (std::isalpha(static_cast<unsigned char>(m_s[m_i])) || m_s[m_i] == '_');
    }
    std::string ident() {
        skip();
        const std::size_t a = m_i;
        while (m_i < m_s.size() && (std::isalnum(static_cast<unsigned char>(m_s[m_i])) || m_s[m_i] == '_')) ++m_i;
        return m_s.substr(a, m_i - a);
    }

    NodeP ternary() {
        NodeP c = orExpr();
        if (!m_err.empty()) return nullptr;
        if (!eat("?")) return c;
        NodeP a = ternary();
        if (!eat(":")) { fail("'?' without its ':'"); return nullptr; }
        NodeP b = ternary();
        auto n = std::make_shared<ExprNode>();
        n->kind = ExprNode::Ternary;
        n->kids = {c, a, b};
        return n;
    }
    NodeP orExpr() {
        NodeP a = andExpr();
        while (m_err.empty() && eat("||")) a = bin("||", a, andExpr());
        return a;
    }
    NodeP andExpr() {
        NodeP a = cmp();
        while (m_err.empty() && eat("&&")) a = bin("&&", a, cmp());
        return a;
    }
    NodeP cmp() {
        NodeP a = add();
        static const char* const ops[] = {"<=", ">=", "==", "!=", "<", ">"};
        for (const char* op : ops)
            if (m_err.empty() && eat(op)) return bin(op, a, add());
        return a;
    }
    NodeP add() {
        NodeP a = mul();
        for (;;) {
            if (!m_err.empty()) return a;
            if (eat("+")) a = bin("+", a, mul());
            else if (peek("-")) { ++m_i; a = bin("-", a, mul()); }
            else return a;
        }
    }
    NodeP mul() {
        NodeP a = unary();
        for (;;) {
            if (!m_err.empty()) return a;
            if (eat("*")) a = bin("*", a, unary());
            else if (eat("/")) a = bin("/", a, unary());
            else return a;
        }
    }
    NodeP unary() {
        if (eat("-")) {
            auto n = std::make_shared<ExprNode>();
            n->kind = ExprNode::Neg;
            n->kids = {unary()};
            return n;
        }
        if (eat("+")) return unary();
        if (peek("!") && !peek("!=")) {
            ++m_i;
            auto n = std::make_shared<ExprNode>();
            n->kind = ExprNode::Not;
            n->kids = {unary()};
            return n;
        }
        return power();
    }
    // A power and the unit written after it: "10 mm", "(a + b) in", "2 ^ 3 mm".
    NodeP power() {
        NodeP a = primary();
        if (m_err.empty() && eat("^")) a = bin("^", a, exponent());
        return postfix(a);
    }
    // What a power is raised to: a signed primary, its own powers, no unit.
    NodeP exponent() {
        if (eat("-")) {
            auto n = std::make_shared<ExprNode>();
            n->kind = ExprNode::Neg;
            n->kids = {exponent()};
            return n;
        }
        NodeP a = primary();
        if (m_err.empty() && eat("^")) return bin("^", a, exponent());
        return a;
    }
    NodeP postfix(NodeP a) {
        if (!m_err.empty()) return a;
        const std::size_t save = m_i;
        if (identStart()) {
            const std::string w = ident();
            Unit u;
            double sc = 1.0;
            if (unitOf(w, u, sc)) {
                auto un = std::make_shared<ExprNode>();
                un->kind = ExprNode::UnitWord;
                un->u = u;
                un->v = sc;
                return bin("*", a, un);
            }
            m_i = save;   // not a unit: let the caller complain about it
        }
        return a;
    }
    NodeP primary() {
        skip();
        if (m_i >= m_s.size()) { fail("unexpected end"); return nullptr; }
        const char c = m_s[m_i];
        if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') {
            // A number; "2e3" yes, but "2em" is 2 and a word.
            const char* b = m_s.c_str() + m_i;
            char* e = nullptr;
            double v = std::strtod(b, &e);
            std::size_t len = static_cast<std::size_t>(e - b);
            // strtod takes "2e" as 2 when no digits follow, which is right.
            if (len == 0) { fail("bad number"); return nullptr; }
            m_i += len;
            auto n = std::make_shared<ExprNode>();
            n->kind = ExprNode::Num;
            n->v = v;
            return n;
        }
        if (eat("(")) {
            NodeP n = ternary();
            if (!eat(")")) fail("missing ')'");
            return n;
        }
        if (identStart()) {
            const std::size_t at = m_i;
            const std::string w = ident();
            if (eat("(")) {
                auto n = std::make_shared<ExprNode>();
                n->kind = ExprNode::Call;
                n->name = w;
                if (!isFunction(w)) { m_i = at; fail("unknown function '" + w + "'"); return nullptr; }
                if (!eat(")")) {
                    do n->kids.push_back(ternary());
                    while (m_err.empty() && eat(","));
                    if (!eat(")")) fail("missing ')' after the arguments of " + w);
                }
                return n;
            }
            Unit u;
            double sc = 1.0;
            if (unitOf(w, u, sc)) {
                // A unit on its own: "mm" is one millimetre.
                auto n = std::make_shared<ExprNode>();
                n->kind = ExprNode::UnitWord;
                n->u = u;
                n->v = sc;
                return n;
            }
            auto n = std::make_shared<ExprNode>();
            if (w == "pi" || w == "e") {
                n->kind = ExprNode::Num;
                n->v = w == "pi" ? kPi : std::exp(1.0);
                return n;
            }
            n->kind = ExprNode::Name;
            n->name = w;
            return n;
        }
        fail("unexpected '" + std::string(1, c) + "'");
        return nullptr;
    }

    const std::string& m_s;
    std::size_t m_i = 0;
    std::string m_err;
    std::size_t m_errAt = 0;
};

// --- Evaluation ---------------------------------------------------------------------

std::string unitName(Unit u) {
    std::string s;
    auto part = [&](const char* w, int p) {
        if (p == 0) return;
        if (!s.empty()) s += ' ';
        s += w;
        if (p != 1) s += "^" + std::to_string(p);
    };
    part("mm", u.len);
    part("deg", u.ang);
    return s.empty() ? "a plain number" : s;
}

struct Evaluator {
    Expr::Lookup lookup;
    const void*  ctx;
    std::string  err;

    bool same(Quantity& a, Quantity& b, const char* what) {
        if (a.bare && !b.bare) a.u = b.u;
        else if (b.bare && !a.bare) b.u = a.u;
        else if (!(a.u == b.u)) {
            err = std::string("cannot ") + what + " " + unitName(a.u) + " and " + unitName(b.u);
            return false;
        }
        return true;
    }

    bool run(const ExprNode& n, Quantity& out) {
        switch (n.kind) {
        case ExprNode::Num:
            out = {n.v, kBareUnit, true};
            return true;
        case ExprNode::UnitWord:
            out = {n.v, n.u, false};
            return true;
        case ExprNode::Name: {
            const Quantity* q = lookup ? lookup(ctx, n.name) : nullptr;
            if (!q) { err = "unknown name '" + n.name + "'"; return false; }
            out = *q;
            return true;
        }
        case ExprNode::Neg:
            if (!run(*n.kids[0], out)) return false;
            out.v = -out.v;
            return true;
        case ExprNode::Not:
            if (!run(*n.kids[0], out)) return false;
            out = {out.v == 0.0 ? 1.0 : 0.0, kBareUnit, true};
            return true;
        case ExprNode::Ternary: {
            Quantity c;
            if (!run(*n.kids[0], c)) return false;
            return run(*n.kids[c.v != 0.0 ? 1 : 2], out);
        }
        case ExprNode::Bin: {
            Quantity a, b;
            if (!run(*n.kids[0], a) || !run(*n.kids[1], b)) return false;
            const std::string& op = n.op;
            if (op == "+" || op == "-") {
                if (!same(a, b, op == "+" ? "add" : "subtract")) return false;
                out = {op == "+" ? a.v + b.v : a.v - b.v, a.u, a.bare && b.bare};
                return true;
            }
            if (op == "*") {
                out = {a.v * b.v, {a.u.len + b.u.len, a.u.ang + b.u.ang}, a.bare && b.bare};
                return true;
            }
            if (op == "/") {
                if (b.v == 0.0) { err = "division by zero"; return false; }
                out = {a.v / b.v, {a.u.len - b.u.len, a.u.ang - b.u.ang}, a.bare && b.bare};
                return true;
            }
            if (op == "^") {
                if (!(b.u == kBareUnit)) { err = "a power must be a plain number"; return false; }
                const bool unitless = a.u == kBareUnit;
                const double k = std::round(b.v);
                if (!unitless && std::abs(b.v - k) > 1e-9) {
                    err = "a quantity with a unit only takes whole powers";
                    return false;
                }
                out = {std::pow(a.v, b.v), {a.u.len * static_cast<int>(k), a.u.ang * static_cast<int>(k)}, a.bare};
                if (!std::isfinite(out.v)) { err = "the power is not a number"; return false; }
                return true;
            }
            if (op == "&&" || op == "||") {
                const bool r = op == "&&" ? (a.v != 0.0 && b.v != 0.0) : (a.v != 0.0 || b.v != 0.0);
                out = {r ? 1.0 : 0.0, kBareUnit, true};
                return true;
            }
            if (!same(a, b, "compare")) return false;
            bool r = false;
            if (op == "<") r = a.v < b.v;
            else if (op == "<=") r = a.v <= b.v;
            else if (op == ">") r = a.v > b.v;
            else if (op == ">=") r = a.v >= b.v;
            else if (op == "==") r = std::abs(a.v - b.v) <= 1e-9 * std::max(1.0, std::abs(a.v));
            else if (op == "!=") r = std::abs(a.v - b.v) > 1e-9 * std::max(1.0, std::abs(a.v));
            out = {r ? 1.0 : 0.0, kBareUnit, true};
            return true;
        }
        case ExprNode::Call:
            return call(n, out);
        }
        return false;
    }

    bool call(const ExprNode& n, Quantity& out) {
        std::vector<Quantity> a(n.kids.size());
        for (std::size_t i = 0; i < a.size(); ++i)
            if (!run(*n.kids[i], a[i])) return false;
        const std::string& f = n.name;
        auto want = [&](std::size_t k) {
            if (a.size() == k) return true;
            err = f + " takes " + std::to_string(k) + " argument" + (k == 1 ? "" : "s");
            return false;
        };
        if (f == "sin" || f == "cos" || f == "tan") {
            if (!want(1)) return false;
            if (!(a[0].u == kAngle) && !(a[0].u == kBareUnit)) {
                err = f + " takes an angle, not " + unitName(a[0].u);
                return false;
            }
            const double r = a[0].v * kPi / 180.0;
            out = {f == "sin" ? std::sin(r) : f == "cos" ? std::cos(r) : std::tan(r), kBareUnit, true};
            return true;
        }
        if (f == "asin" || f == "acos" || f == "atan") {
            if (!want(1)) return false;
            if (!(a[0].u == kBareUnit)) { err = f + " takes a plain number"; return false; }
            double r = f == "asin" ? std::asin(a[0].v) : f == "acos" ? std::acos(a[0].v) : std::atan(a[0].v);
            if (!std::isfinite(r)) { err = f + " of " + formatNumber(a[0].v) + " is not a number"; return false; }
            out = {r * 180.0 / kPi, kAngle, false};
            return true;
        }
        if (f == "atan2") {
            if (!want(2) || !same(a[0], a[1], "compare")) return false;
            out = {std::atan2(a[0].v, a[1].v) * 180.0 / kPi, kAngle, false};
            return true;
        }
        if (f == "sqrt") {
            if (!want(1)) return false;
            if (a[0].u.len % 2 || a[0].u.ang % 2) { err = "sqrt of " + unitName(a[0].u); return false; }
            if (a[0].v < 0.0) { err = "sqrt of a negative number"; return false; }
            out = {std::sqrt(a[0].v), {a[0].u.len / 2, a[0].u.ang / 2}, a[0].bare};
            return true;
        }
        if (f == "abs" || f == "floor" || f == "ceil" || f == "round") {
            if (!want(1)) return false;
            out = a[0];
            out.v = f == "abs" ? std::abs(out.v) : f == "floor" ? std::floor(out.v)
                  : f == "ceil" ? std::ceil(out.v) : std::round(out.v);
            return true;
        }
        if (f == "min" || f == "max") {
            if (a.empty()) { err = f + " takes at least one argument"; return false; }
            out = a[0];
            for (std::size_t i = 1; i < a.size(); ++i) {
                if (!same(out, a[i], "compare")) return false;
                out.v = f == "min" ? std::min(out.v, a[i].v) : std::max(out.v, a[i].v);
                out.bare = out.bare && a[i].bare;
            }
            return true;
        }
        err = "unknown function '" + f + "'";
        return false;
    }
};

void collect(const ExprNode& n, std::vector<std::string>& out) {
    if (n.kind == ExprNode::Name && std::find(out.begin(), out.end(), n.name) == out.end()) out.push_back(n.name);
    for (const auto& k : n.kids)
        if (k) collect(*k, out);
}

const Quantity* scopeLookup(const void* ctx, const std::string& name) {
    return static_cast<const Scope*>(ctx)->find(name);
}

} // namespace

bool Expr::parse(const std::string& text, std::string& err, int* errPos) {
    m_root.reset();
    Parser p(text);
    int pos = 0;
    NodeP n = p.parseAll(err, pos);
    if (errPos) *errPos = pos;
    if (!n) return false;
    m_root = std::move(n);
    return true;
}

std::vector<std::string> Expr::names() const {
    std::vector<std::string> out;
    if (m_root) collect(*m_root, out);
    return out;
}

bool Expr::eval(Lookup lookup, const void* ctx, Quantity& out, std::string& err) const {
    if (!m_root) { err = "empty"; return false; }
    Evaluator ev{lookup, ctx, {}};
    if (!ev.run(*m_root, out)) { err = ev.err; return false; }
    if (!std::isfinite(out.v)) { err = "not a number"; return false; }
    return true;
}

bool Scope::evalAs(const std::string& text, Unit want, double& out, std::string& err, double fallback) const {
    bool blank = true;
    for (char c : text)
        if (!std::isspace(static_cast<unsigned char>(c))) blank = false;
    if (blank) { out = fallback; return true; }
    Expr e;
    if (!e.parse(text, err)) return false;
    Quantity q;
    if (!e.eval(scopeLookup, this, q, err)) return false;
    if (!q.bare && !(q.u == want)) {
        err = "is " + unitName(q.u) + ", wants " + unitName(want);
        return false;
    }
    out = q.v;
    return true;
}

bool Scope::evalCount(const std::string& text, int lo, int& out, std::string& err) const {
    double v = 0.0;
    if (!evalAs(text, kBareUnit, v, err, lo)) return false;
    if (v > 1e6) { err = "too many"; return false; }
    out = std::max(lo, static_cast<int>(std::lround(v)));
    return true;
}

bool evaluate(std::vector<Param>& params, const Variant* variant, Scope& scope) {
    scope.clear();
    const std::size_t n = params.size();
    std::vector<Expr> ex(n);
    std::vector<std::vector<int>> deps(n);
    std::unordered_map<std::string, int> index;
    bool ok = true;
    for (std::size_t i = 0; i < n; ++i) {
        Param& p = params[i];
        p.error.clear();
        p.value = {};
        if (!validName(p.name)) p.error = "'" + p.name + "' is not a usable name";
        else if (index.count(p.name)) p.error = "a second '" + p.name + "'";
        else index[p.name] = static_cast<int>(i);
    }
    for (std::size_t i = 0; i < n; ++i) {
        Param& p = params[i];
        if (!p.error.empty()) continue;
        const std::string* over = variant ? variant->find(p.name) : nullptr;
        std::string err;
        if (!ex[i].parse(over ? *over : p.expr, err)) { p.error = err; continue; }
        for (const std::string& name : ex[i].names()) {
            const auto it = index.find(name);
            if (it == index.end()) { p.error = "unknown name '" + name + "'"; break; }
            deps[i].push_back(it->second);
        }
    }
    // Kahn's order; what is left over sits in (or behind) a cycle.
    std::vector<int> pending(n, 0), order;
    std::vector<std::vector<int>> readers(n);
    for (std::size_t i = 0; i < n; ++i)
        for (int d : deps[i]) {
            ++pending[i];
            readers[static_cast<std::size_t>(d)].push_back(static_cast<int>(i));
        }
    for (std::size_t i = 0; i < n; ++i)
        if (pending[i] == 0) order.push_back(static_cast<int>(i));
    for (std::size_t k = 0; k < order.size(); ++k)
        for (int r : readers[static_cast<std::size_t>(order[k])])
            if (--pending[static_cast<std::size_t>(r)] == 0) order.push_back(r);
    std::vector<char> done(n, 0);
    for (int i : order) {
        Param& p = params[static_cast<std::size_t>(i)];
        done[static_cast<std::size_t>(i)] = 1;
        if (!p.error.empty()) { ok = false; continue; }
        for (int d : deps[static_cast<std::size_t>(i)])
            if (!params[static_cast<std::size_t>(d)].error.empty()) {
                p.error = "reads " + params[static_cast<std::size_t>(d)].name + ", which has an error";
                break;
            }
        if (p.error.empty()) {
            std::string err;
            if (ex[static_cast<std::size_t>(i)].eval(scopeLookup, &scope, p.value, err)) scope.set(p.name, p.value);
            else p.error = err;
        }
        if (!p.error.empty()) ok = false;
    }
    for (std::size_t i = 0; i < n; ++i)
        if (!done[i]) {
            ok = false;
            if (params[i].error.empty()) params[i].error = "depends on itself (a cycle)";
        }
    return ok;
}

bool unitOf(const std::string& word, Unit& u, double& scale) {
    for (const UnitDef& d : kUnits)
        if (word == d.word) {
            u = d.u;
            scale = d.scale;
            return true;
        }
    return false;
}

bool validName(const std::string& name) {
    if (name.empty() || !(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_')) return false;
    for (char c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    Unit u;
    double s;
    if (unitOf(name, u, s) || isFunction(name) || name == "pi" || name == "e") return false;
    return true;
}

std::string formatNumber(double v) {
    if (std::abs(v) < 5e-10) v = 0.0;
    char b[64];
    std::snprintf(b, sizeof b, "%.6f", v);
    std::string s = b;
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string format(const Quantity& q) {
    std::string s = formatNumber(q.v);
    if (q.u == kBareUnit) return s;
    return s + " " + unitName(q.u);
}

std::string freshName(const std::vector<Param>& params, const std::string& stem) {
    std::unordered_set<std::string> used;
    for (const Param& p : params) used.insert(p.name);
    for (int i = 1;; ++i) {
        std::string n = stem + std::to_string(i);
        if (!used.count(n)) return n;
    }
}

} // namespace cad
