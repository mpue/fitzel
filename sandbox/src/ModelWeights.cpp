#include "ModelWeights.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace weights {
namespace {

using json = nlohmann::json;

// --- The file, read where it is needed ------------------------------------------------
class File {
public:
    explicit File(const std::string& path) : m_f(path, std::ios::binary) {
        if (m_f) {
            m_f.seekg(0, std::ios::end);
            m_size = static_cast<std::uint64_t>(m_f.tellg());
        }
        m_open = static_cast<bool>(m_f);
    }
    bool open() const { return m_open; }
    std::uint64_t size() const { return m_size; }
    bool readAt(std::uint64_t at, void* out, std::size_t n) {
        if (at > m_size || n > m_size - at) return false;
        m_f.clear();
        m_f.seekg(static_cast<std::streamoff>(at));
        m_f.read(static_cast<char*>(out), static_cast<std::streamsize>(n));
        return static_cast<bool>(m_f);
    }
    bool bytes(std::uint64_t at, std::size_t n, std::string& out) {
        out.assign(n, '\0');
        return readAt(at, out.data(), n);
    }

private:
    std::ifstream m_f;
    std::uint64_t m_size = 0;
    bool m_open = false;
};

std::uint64_t le(const unsigned char* p, int n) {
    std::uint64_t v = 0;
    for (int i = n - 1; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}
std::uint64_t le(const std::string& s, std::size_t at, int n) {
    return at + static_cast<std::size_t>(n) <= s.size()
               ? le(reinterpret_cast<const unsigned char*>(s.data()) + at, n) : 0;
}

// --- Numbers ---------------------------------------------------------------------------
enum class DType { F32, F16, BF16, F64, Other };

int elemSize(DType t) {
    switch (t) {
    case DType::F32: return 4;
    case DType::F16: case DType::BF16: return 2;
    case DType::F64: return 8;
    default: return 0;
    }
}

float halfToFloat(std::uint16_t h) {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000u) << 16;
    std::uint32_t exp = (h >> 10) & 0x1Fu;
    std::uint32_t man = h & 0x3FFu;
    std::uint32_t bits;
    if (exp == 0) {
        if (man == 0) {
            bits = sign;
        } else {                       // subnormal: normalise it
            exp = 127 - 15 + 1;
            while (!(man & 0x400u)) { man <<= 1; --exp; }
            bits = sign | (exp << 23) | ((man & 0x3FFu) << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (man << 13);
    } else {
        bits = sign | ((exp - 15 + 127) << 23) | (man << 13);
    }
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

float toFloat(const unsigned char* p, DType t) {
    switch (t) {
    case DType::F32: { float f; std::memcpy(&f, p, 4); return f; }
    case DType::F16: return halfToFloat(static_cast<std::uint16_t>(le(p, 2)));
    case DType::BF16: {
        const std::uint32_t bits = static_cast<std::uint32_t>(le(p, 2)) << 16;
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    }
    case DType::F64: { double d; std::memcpy(&d, p, 8); return static_cast<float>(d); }
    default: return 0.0f;
    }
}

// torch's storage classes (torch.FloatStorage ...) by the name the pickle gives.
DType storageType(const std::string& global) {
    const std::size_t dot = global.find_last_of('.');
    const std::string n = dot == std::string::npos ? global : global.substr(dot + 1);
    if (n == "FloatStorage") return DType::F32;
    if (n == "HalfStorage") return DType::F16;
    if (n == "BFloat16Storage") return DType::BF16;
    if (n == "DoubleStorage") return DType::F64;
    return DType::Other;
}

// --- The pickle machine ------------------------------------------------------------------
struct Obj;
using Ref = std::shared_ptr<Obj>;
struct Obj {
    enum Kind { None, Bool, Int, Float, Str, Tuple, List, Dict, Global, Storage, Tensor, Opaque } kind = None;
    long long   i = 0;
    double      f = 0.0;
    std::string s;              // Str (also bytes), Global ("module.name"), Storage (its key)
    std::vector<Ref> items;     // Tuple, List; Dict: key, value, key, value ...
    // Storage: what its elements are, how many, and (an old file's view of a
    // bigger storage) where in its root it starts.
    DType       dtype = DType::Other;
    std::uint64_t numel = 0, base = 0;
    // Tensor
    Ref storage;
    std::uint64_t offset = 0;
    std::vector<long long> size, stride;
};

Ref make(Obj::Kind k) {
    Ref r = std::make_shared<Obj>();
    r->kind = k;
    return r;
}
Ref makeStr(std::string s) {
    Ref r = make(Obj::Str);
    r->s = std::move(s);
    return r;
}
Ref makeInt(long long v) {
    Ref r = make(Obj::Int);
    r->i = v;
    return r;
}

class Unpickler {
public:
    // Persistent ids (a tensor's storage) become what this returns.
    std::function<Ref(const Ref& pid)> persistent;

    Unpickler(const std::string& b, std::size_t at) : m_b(b), m_at(at) {}
    std::size_t at() const { return m_at; }

    // One pickle, to its STOP. Null on a malformed or unsupported stream.
    Ref run(std::string& err) {
        m_stack.clear();
        m_marks.clear();
        m_memo.clear();
        for (;;) {
            if (m_at >= m_b.size()) { err = "the pickle ends without STOP"; return nullptr; }
            const unsigned char op = static_cast<unsigned char>(m_b[m_at++]);
            if (op == '.') {
                if (m_stack.empty()) { err = "an empty pickle"; return nullptr; }
                return m_stack.back();
            }
            if (!step(op, err)) {
                if (err.empty()) err = "pickle opcode 0x" + hex(op) + " is not one torch.save writes";
                return nullptr;
            }
        }
    }

private:
    static std::string hex(unsigned v) {
        const char* d = "0123456789abcdef";
        return std::string{d[(v >> 4) & 15], d[v & 15]};
    }
    bool take(std::size_t n, std::string& out) {
        if (n > m_b.size() - m_at) return false;
        out.assign(m_b, m_at, n);
        m_at += n;
        return true;
    }
    bool num(int n, std::uint64_t& v) {
        if (static_cast<std::size_t>(n) > m_b.size() - m_at) return false;
        v = le(reinterpret_cast<const unsigned char*>(m_b.data()) + m_at, n);
        m_at += static_cast<std::size_t>(n);
        return true;
    }
    bool line(std::string& out) {
        const std::size_t nl = m_b.find('\n', m_at);
        if (nl == std::string::npos) return false;
        out.assign(m_b, m_at, nl - m_at);
        m_at = nl + 1;
        return true;
    }
    Ref pop() {
        if (m_stack.empty() || (!m_marks.empty() && m_stack.size() <= m_marks.back())) return nullptr;
        Ref r = m_stack.back();
        m_stack.pop_back();
        return r;
    }
    bool popMark(std::vector<Ref>& out) {
        if (m_marks.empty()) return false;
        const std::size_t m = m_marks.back();
        m_marks.pop_back();
        out.assign(m_stack.begin() + static_cast<std::ptrdiff_t>(m), m_stack.end());
        m_stack.resize(m);
        return true;
    }
    void push(Ref r) { m_stack.push_back(std::move(r)); }
    bool memoPut(std::uint64_t idx) {
        if (m_stack.empty()) return false;
        m_memo[static_cast<std::uint32_t>(idx)] = m_stack.back();
        return true;
    }
    bool memoGet(std::uint64_t idx) {
        auto it = m_memo.find(static_cast<std::uint32_t>(idx));
        if (it == m_memo.end()) return false;
        push(it->second);
        return true;
    }
    static Ref tuple(std::vector<Ref> items) {
        Ref t = make(Obj::Tuple);
        t->items = std::move(items);
        return t;
    }
    static bool addPairs(const Ref& d, const std::vector<Ref>& kv) {
        if (kv.size() % 2) return false;
        if (d->kind == Obj::Dict) d->items.insert(d->items.end(), kv.begin(), kv.end());
        return true;
    }
    // What calling `fn` with `args` gives -- for the few callables a state dict
    // is made of; anything else is carried along unopened.
    static Ref call(const Ref& fn, const Ref& args) {
        const std::string name = fn && fn->kind == Obj::Global ? fn->s : std::string();
        const std::vector<Ref> none;
        const std::vector<Ref>& a = args && args->kind == Obj::Tuple ? args->items : none;
        if (name == "collections.OrderedDict") return make(Obj::Dict);
        if (name.rfind("torch._utils._rebuild_tensor", 0) == 0 && a.size() >= 4 && a[0] &&
            a[0]->kind == Obj::Storage && a[1] && a[1]->kind == Obj::Int && a[2] &&
            a[2]->kind == Obj::Tuple && a[3] && a[3]->kind == Obj::Tuple) {
            Ref t = make(Obj::Tensor);
            t->storage = a[0];
            t->offset  = static_cast<std::uint64_t>(std::max(0LL, a[1]->i));
            for (const Ref& d : a[2]->items) t->size.push_back(d && d->kind == Obj::Int ? d->i : 0);
            for (const Ref& d : a[3]->items) t->stride.push_back(d && d->kind == Obj::Int ? d->i : 0);
            if (t->size.size() != t->stride.size()) return make(Obj::Opaque);
            return t;
        }
        if (name.rfind("torch._utils._rebuild_parameter", 0) == 0 && !a.empty() && a[0]) return a[0];
        return make(Obj::Opaque);
    }

    bool step(unsigned char op, std::string& err) {
        std::uint64_t n = 0;
        std::string s;
        switch (op) {
        case 0x80: return num(1, n);                                   // PROTO
        case 0x95: return num(8, n);                                   // FRAME
        case '(':  m_marks.push_back(m_stack.size()); return true;     // MARK
        case 'N':  push(make(Obj::None)); return true;
        case 0x88: case 0x89: {                                        // NEWTRUE / NEWFALSE
            Ref b = make(Obj::Bool);
            b->i = op == 0x88;
            push(b);
            return true;
        }
        case '}':  push(make(Obj::Dict)); return true;                 // EMPTY_DICT
        case ']':  push(make(Obj::List)); return true;                 // EMPTY_LIST
        case ')':  push(tuple({})); return true;                       // EMPTY_TUPLE
        case 0x8f: push(make(Obj::Opaque)); return true;               // EMPTY_SET
        case 'K':  if (!num(1, n)) return false; push(makeInt(static_cast<long long>(n))); return true;
        case 'M':  if (!num(2, n)) return false; push(makeInt(static_cast<long long>(n))); return true;
        case 'J':  if (!num(4, n)) return false;
                   push(makeInt(static_cast<std::int32_t>(static_cast<std::uint32_t>(n)))); return true;
        case 0x8a: case 0x8b: {                                        // LONG1 / LONG4
            if (!num(op == 0x8a ? 1 : 4, n) || n > m_b.size() - m_at) return false;
            long long v = 0;
            if (n > 0 && n <= 8) {
                std::uint64_t u = le(reinterpret_cast<const unsigned char*>(m_b.data()) + m_at, static_cast<int>(n));
                if (n < 8 && (u >> (n * 8 - 1)) & 1) u |= ~0ULL << (n * 8);   // sign-extend
                v = static_cast<long long>(u);
            }
            m_at += static_cast<std::size_t>(n);
            push(n <= 8 ? makeInt(v) : make(Obj::Opaque));             // a magic number, say
            return true;
        }
        case 'I': case 'L': {                                          // INT / LONG (text)
            if (!line(s)) return false;
            if (s == "01" || s == "00") { Ref b = make(Obj::Bool); b->i = s == "01"; push(b); return true; }
            if (!s.empty() && s.back() == 'L') s.pop_back();
            push(makeInt(std::strtoll(s.c_str(), nullptr, 10)));
            return true;
        }
        case 'G': {                                                    // BINFLOAT, big-endian
            if (!take(8, s)) return false;
            std::uint64_t u = 0;
            for (char c : s) u = (u << 8) | static_cast<unsigned char>(c);
            Ref f = make(Obj::Float);
            std::memcpy(&f->f, &u, 8);
            push(f);
            return true;
        }
        case 'X': case 'T': case 'B':                                  // BINUNICODE / BINSTRING / BINBYTES
            if (!num(4, n) || !take(static_cast<std::size_t>(n), s)) return false;
            push(makeStr(std::move(s)));
            return true;
        case 0x8c: case 'U': case 'C':                                 // their short forms
            if (!num(1, n) || !take(static_cast<std::size_t>(n), s)) return false;
            push(makeStr(std::move(s)));
            return true;
        case 0x8d: case 0x8e:                                          // BINUNICODE8 / BINBYTES8
            if (!num(8, n) || !take(static_cast<std::size_t>(n), s)) return false;
            push(makeStr(std::move(s)));
            return true;
        case 'c': {                                                    // GLOBAL module\nname\n
            std::string mod, name;
            if (!line(mod) || !line(name)) return false;
            Ref g = make(Obj::Global);
            g->s = mod + "." + name;
            push(g);
            return true;
        }
        case 0x93: {                                                   // STACK_GLOBAL
            Ref name = pop(), mod = pop();
            if (!name || !mod) return false;
            Ref g = make(Obj::Global);
            g->s = mod->s + "." + name->s;
            push(g);
            return true;
        }
        case 'q':  return num(1, n) && memoPut(n);                     // BINPUT
        case 'r':  return num(4, n) && memoPut(n);                     // LONG_BINPUT
        case 0x94: return memoPut(m_memo.size());                      // MEMOIZE
        case 'p':  return line(s) && memoPut(std::strtoull(s.c_str(), nullptr, 10));
        case 'h':  return num(1, n) && memoGet(n);                     // BINGET
        case 'j':  return num(4, n) && memoGet(n);                     // LONG_BINGET
        case 'g':  return line(s) && memoGet(std::strtoull(s.c_str(), nullptr, 10));
        case 't': {                                                    // TUPLE
            std::vector<Ref> items;
            if (!popMark(items)) return false;
            push(tuple(std::move(items)));
            return true;
        }
        case 0x85: case 0x86: case 0x87: {                             // TUPLE1..3
            const int k = op - 0x84;
            std::vector<Ref> items(static_cast<std::size_t>(k));
            for (int i = k - 1; i >= 0; --i)
                if (!(items[static_cast<std::size_t>(i)] = pop())) return false;
            push(tuple(std::move(items)));
            return true;
        }
        case 'l': {                                                    // LIST
            std::vector<Ref> items;
            if (!popMark(items)) return false;
            Ref l = make(Obj::List);
            l->items = std::move(items);
            push(l);
            return true;
        }
        case 'd': {                                                    // DICT
            std::vector<Ref> kv;
            if (!popMark(kv)) return false;
            Ref d = make(Obj::Dict);
            if (!addPairs(d, kv)) return false;
            push(d);
            return true;
        }
        case 's': {                                                    // SETITEM
            Ref v = pop(), k = pop();
            if (!v || !k || m_stack.empty()) return false;
            return addPairs(m_stack.back(), {k, v});
        }
        case 'u': {                                                    // SETITEMS
            std::vector<Ref> kv;
            if (!popMark(kv) || m_stack.empty()) return false;
            return addPairs(m_stack.back(), kv);
        }
        case 'a': {                                                    // APPEND
            Ref v = pop();
            if (!v || m_stack.empty()) return false;
            if (m_stack.back()->kind == Obj::List) m_stack.back()->items.push_back(v);
            return true;
        }
        case 'e': case 0x90: {                                         // APPENDS / ADDITEMS
            std::vector<Ref> items;
            if (!popMark(items) || m_stack.empty()) return false;
            if (op == 'e' && m_stack.back()->kind == Obj::List)
                m_stack.back()->items.insert(m_stack.back()->items.end(), items.begin(), items.end());
            return true;
        }
        case 0x91: {                                                   // FROZENSET
            std::vector<Ref> items;
            if (!popMark(items)) return false;
            push(make(Obj::Opaque));
            return true;
        }
        case 'R': {                                                    // REDUCE
            Ref args = pop(), fn = pop();
            if (!args || !fn) return false;
            push(call(fn, args));
            return true;
        }
        case 0x81: {                                                   // NEWOBJ
            Ref args = pop(), cls = pop();
            if (!args || !cls) return false;
            push(call(cls, args));
            return true;
        }
        case 0x92: {                                                   // NEWOBJ_EX
            Ref kw = pop(), args = pop(), cls = pop();
            if (!kw || !args || !cls) return false;
            push(make(Obj::Opaque));
            return true;
        }
        case 'b': return pop() != nullptr && !m_stack.empty();         // BUILD: the state is not ours to apply
        case '0': return pop() != nullptr;                             // POP
        case '1': { std::vector<Ref> drop; return popMark(drop); }     // POP_MARK
        case '2': if (m_stack.empty()) return false; push(m_stack.back()); return true;   // DUP
        case 'Q': {                                                    // BINPERSID
            Ref pid = pop();
            if (!pid) return false;
            Ref r = persistent ? persistent(pid) : nullptr;
            if (!r) { err = "a tensor's storage that is not torch's"; return false; }
            push(r);
            return true;
        }
        default:
            return false;
        }
    }

    const std::string& m_b;
    std::size_t m_at;
    std::vector<Ref> m_stack;
    std::vector<std::size_t> m_marks;
    std::unordered_map<std::uint32_t, Ref> m_memo;
};

// The tensors in what the pickle gave, named by the dict keys on the way down.
void collect(const Ref& o, const std::string& prefix, std::vector<std::pair<std::string, Ref>>& out, int depth = 0) {
    if (!o || depth > 8) return;
    if (o->kind == Obj::Tensor) {
        if (!prefix.empty()) out.emplace_back(prefix, o);
        return;
    }
    if (o->kind != Obj::Dict) return;
    for (std::size_t i = 0; i + 1 < o->items.size(); i += 2) {
        const Ref& k = o->items[i];
        if (!k || k->kind != Obj::Str) continue;
        collect(o->items[i + 1], prefix.empty() ? k->s : prefix + "." + k->s, out, depth + 1);
    }
}

// A tensor's numbers out of its storage's bytes (`raw`, starting at element
// `rawFirst` of the root storage), through its strides.
bool gather(const Obj& t, const std::string& raw, std::uint64_t rawFirst, Tensor& out, std::string& err) {
    const Obj& st = *t.storage;
    const int es = elemSize(st.dtype);
    const std::size_t n = out.count();
    out.data.resize(n);
    const std::size_t nd = t.size.size();
    std::vector<long long> idx(nd, 0);
    for (std::size_t i = 0; i < n; ++i) {
        std::uint64_t e = st.base + t.offset;
        for (std::size_t d = 0; d < nd; ++d) e += static_cast<std::uint64_t>(idx[d] * t.stride[d]);
        if (e < rawFirst || (e - rawFirst + 1) * static_cast<std::uint64_t>(es) > raw.size()) {
            err = "a tensor reaches past its storage";
            return false;
        }
        out.data[i] = toFloat(reinterpret_cast<const unsigned char*>(raw.data()) + (e - rawFirst) * es, st.dtype);
        for (std::size_t d = nd; d-- > 0;) {
            if (++idx[d] < t.size[d]) break;
            idx[d] = 0;
        }
    }
    return true;
}

// The range of root-storage elements a tensor touches: [first, last].
void span(const Obj& t, std::uint64_t& first, std::uint64_t& last) {
    first = last = t.storage->base + t.offset;
    for (std::size_t d = 0; d < t.size.size(); ++d)
        if (t.size[d] > 0) last += static_cast<std::uint64_t>((t.size[d] - 1) * std::max(0LL, t.stride[d]));
}

Tensor shapeOf(const Obj& t) {
    Tensor r;
    for (long long d : t.size) r.dims.push_back(static_cast<int>(std::max(0LL, d)));
    return r;
}

// --- The zip a .pth is since torch 1.6 ----------------------------------------------------
struct ZipEntry {
    std::uint64_t header = 0, size = 0;
    int method = 0;
};

bool readZip(File& f, std::unordered_map<std::string, ZipEntry>& out, std::string& err) {
    const std::uint64_t tail = std::min<std::uint64_t>(f.size(), 65557);
    std::string t;
    if (!f.bytes(f.size() - tail, static_cast<std::size_t>(tail), t)) { err = "could not read the file"; return false; }
    std::size_t e = std::string::npos;
    for (std::size_t i = t.size() >= 22 ? t.size() - 22 : 0;; --i) {
        if (t.compare(i, 4, "PK\x05\x06") == 0) { e = i; break; }
        if (i == 0) break;
    }
    if (e == std::string::npos) { err = "not a zip archive"; return false; }
    std::uint64_t count = le(t, e + 10, 2), cdSize = le(t, e + 12, 4), cdOff = le(t, e + 16, 4);
    if (count == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOff == 0xFFFFFFFFu) {
        // ZIP64: the locator sits right before the end record.
        const std::uint64_t locAt = f.size() - tail + e - 20;
        std::string loc, rec;
        if (e < 20 || !f.bytes(locAt, 20, loc) || loc.compare(0, 4, "PK\x06\x07") != 0 ||
            !f.bytes(le(loc, 8, 8), 56, rec) || rec.compare(0, 4, "PK\x06\x06") != 0) {
            err = "a broken ZIP64 archive";
            return false;
        }
        count = le(rec, 32, 8);
        cdSize = le(rec, 40, 8);
        cdOff = le(rec, 48, 8);
    }
    std::string cd;
    if (cdSize > (1u << 28) || !f.bytes(cdOff, static_cast<std::size_t>(cdSize), cd)) {
        err = "the zip's directory cannot be read";
        return false;
    }
    std::size_t at = 0;
    for (std::uint64_t i = 0; i < count; ++i) {
        if (at + 46 > cd.size() || cd.compare(at, 4, "PK\x01\x02") != 0) { err = "a broken zip directory"; return false; }
        ZipEntry z;
        z.method = static_cast<int>(le(cd, at + 10, 2));
        z.size = le(cd, at + 24, 4);
        std::uint64_t comp = le(cd, at + 20, 4);
        z.header = le(cd, at + 42, 4);
        const std::size_t nameLen = le(cd, at + 28, 2), extraLen = le(cd, at + 30, 2), commentLen = le(cd, at + 32, 2);
        if (at + 46 + nameLen + extraLen > cd.size()) { err = "a broken zip directory"; return false; }
        const std::string name = cd.substr(at + 46, nameLen);
        // ZIP64 sizes and offset, in that order, for the fields that overflowed.
        for (std::size_t x = at + 46 + nameLen; x + 4 <= at + 46 + nameLen + extraLen;) {
            const std::uint64_t id = le(cd, x, 2), len = le(cd, x + 2, 2);
            if (id == 1) {
                std::size_t y = x + 4;
                if (z.size == 0xFFFFFFFFu) { z.size = le(cd, y, 8); y += 8; }
                if (comp == 0xFFFFFFFFu) { comp = le(cd, y, 8); y += 8; }
                if (z.header == 0xFFFFFFFFu) z.header = le(cd, y, 8);
            }
            x += 4 + len;
        }
        if (z.method == 0 && comp != z.size) z.size = std::min(z.size, comp);
        out[name] = z;
        at += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool zipData(File& f, const ZipEntry& z, std::uint64_t from, std::uint64_t bytes, std::string& out, std::string& err) {
    if (z.method != 0) { err = "a compressed entry (torch stores its files uncompressed)"; return false; }
    std::string h;
    if (!f.bytes(z.header, 30, h) || h.compare(0, 4, "PK\x03\x04") != 0) { err = "a broken zip entry"; return false; }
    const std::uint64_t data = z.header + 30 + le(h, 26, 2) + le(h, 28, 2);
    if (from + bytes > z.size || !f.bytes(data + from, static_cast<std::size_t>(bytes), out)) {
        err = "a zip entry ends early";
        return false;
    }
    return true;
}

// A storage's persistent id: ('storage', <type>, key, location, numel[, view]).
bool storageId(const Ref& pid, std::string& key, DType& dtype, std::uint64_t& numel) {
    if (!pid || pid->kind != Obj::Tuple || pid->items.size() < 5) return false;
    const auto& a = pid->items;
    if (!a[0] || a[0]->kind != Obj::Str || a[0]->s != "storage" || !a[1] || a[1]->kind != Obj::Global ||
        !a[2] || a[2]->kind != Obj::Str || !a[4] || a[4]->kind != Obj::Int)
        return false;
    key = a[2]->s;
    dtype = storageType(a[1]->s);
    numel = static_cast<std::uint64_t>(std::max(0LL, a[4]->i));
    return true;
}

bool readZipPth(File& f, Tensors& out, bool data, std::string& err) {
    std::unordered_map<std::string, ZipEntry> zip;
    if (!readZip(f, zip, err)) return false;
    std::string pklName;
    for (const auto& [name, z] : zip) {
        const std::size_t s = name.rfind("data.pkl");
        if (s != std::string::npos && s + 8 == name.size() && (s == 0 || name[s - 1] == '/') &&
            (pklName.empty() || name.size() < pklName.size()))
            pklName = name;
    }
    if (pklName.empty()) { err = "a zip without data.pkl -- not a torch.save file"; return false; }
    const std::string dir = pklName.substr(0, pklName.size() - 8);   // "archive/"
    std::string pkl;
    if (!zipData(f, zip[pklName], 0, zip[pklName].size, pkl, err)) return false;
    if (zip.count(dir + "byteorder")) {
        std::string bo;
        if (zipData(f, zip[dir + "byteorder"], 0, zip[dir + "byteorder"].size, bo, err) && bo.rfind("big", 0) == 0) {
            err = "a big-endian file";
            return false;
        }
    }

    std::unordered_map<std::string, Ref> storages;
    Unpickler up(pkl, 0);
    up.persistent = [&](const Ref& pid) -> Ref {
        std::string key;
        DType dt;
        std::uint64_t numel;
        if (!storageId(pid, key, dt, numel)) return nullptr;
        Ref& s = storages[key];
        if (!s) {
            s = make(Obj::Storage);
            s->s = key;
            s->dtype = dt;
            s->numel = numel;
        }
        return s;
    };
    const Ref root = up.run(err);
    if (!root) return false;
    std::vector<std::pair<std::string, Ref>> found;
    collect(root, "", found);
    if (found.empty()) { err = "no tensors in the file (a whole pickled model rather than its state dict?)"; return false; }
    for (const auto& [name, t] : found) {
        Tensor ten = shapeOf(*t);
        if (data && elemSize(t->storage->dtype) > 0) {
            std::uint64_t first, last;
            span(*t, first, last);
            const int es = elemSize(t->storage->dtype);
            auto z = zip.find(dir + "data/" + t->storage->s);
            if (z == zip.end()) { err = "the storage of " + name + " is missing"; return false; }
            std::string raw;
            if (!zipData(f, z->second, first * es, (last - first + 1) * es, raw, err) || !gather(*t, raw, first, ten, err)) {
                err = name + ": " + err;
                return false;
            }
        }
        out[name] = std::move(ten);
    }
    return true;
}

// --- The stream before torch 1.6 ------------------------------------------------------------
// Five pickles (magic number, protocol, system info, the object, the storage
// keys), then each storage: its element count, then its bytes.
bool readLegacyPth(const std::string& path, Tensors& out, bool data, std::string& err) {
    std::ifstream in(path, std::ios::binary);
    std::string b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::unordered_map<std::string, Ref> roots;
    std::vector<Ref> views;
    Unpickler up(b, 0);
    for (int i = 0; i < 3; ++i)
        if (!up.run(err)) { err = "not a torch file: " + err; return false; }
    Unpickler body(b, up.at());
    body.persistent = [&](const Ref& pid) -> Ref {
        std::string key;
        DType dt;
        std::uint64_t numel;
        if (!storageId(pid, key, dt, numel)) return nullptr;
        Ref& s = roots[key];
        if (!s) {
            s = make(Obj::Storage);
            s->s = key;
            s->dtype = dt;
            s->numel = numel;
        }
        // A view: (view key, offset, size) -- the root's elements from offset on.
        const auto& a = pid->items;
        if (a.size() >= 6 && a[5] && a[5]->kind == Obj::Tuple && a[5]->items.size() >= 3 && a[5]->items[1] &&
            a[5]->items[1]->kind == Obj::Int) {
            Ref v = std::make_shared<Obj>(*s);
            v->base = static_cast<std::uint64_t>(std::max(0LL, a[5]->items[1]->i));
            return v;
        }
        return s;
    };
    const Ref root = body.run(err);
    if (!root) return false;
    Unpickler keysUp(b, body.at());
    const Ref keys = keysUp.run(err);
    if (!keys || keys->kind != Obj::List) { err = "no storage list after the object"; return false; }
    // Where each root storage's bytes are.
    std::unordered_map<std::string, std::size_t> where;
    std::size_t at = keysUp.at();
    for (const Ref& k : keys->items) {
        if (!k || k->kind != Obj::Str) { err = "a storage key that is no string"; return false; }
        auto r = roots.find(k->s);
        const int es = r != roots.end() ? std::max(1, elemSize(r->second->dtype)) : 1;
        if (at + 8 > b.size()) { err = "the storages end early"; return false; }
        const std::uint64_t n = le(b, at, 8);
        where[k->s] = at + 8;
        if (r == roots.end() || elemSize(r->second->dtype) == 0) {
            // A storage of a type this does not read: skip by the size it says
            // (its element size is unknown here, so it must be the last).
            if (&k != &keys->items.back()) { err = "a storage of a type that cannot be skipped"; return false; }
            break;
        }
        at += 8 + n * static_cast<std::size_t>(es);
    }
    std::vector<std::pair<std::string, Ref>> found;
    collect(root, "", found);
    if (found.empty()) { err = "no tensors in the file"; return false; }
    for (const auto& [name, t] : found) {
        Tensor ten = shapeOf(*t);
        if (data && elemSize(t->storage->dtype) > 0) {
            auto w = where.find(t->storage->s);
            if (w == where.end()) { err = "the storage of " + name + " is missing"; return false; }
            std::uint64_t first, last;
            span(*t, first, last);
            const int es = elemSize(t->storage->dtype);
            const std::size_t from = w->second + static_cast<std::size_t>(first) * es;
            const std::size_t len = static_cast<std::size_t>(last - first + 1) * es;
            if (from + len > b.size()) { err = name + " reaches past the end of the file"; return false; }
            if (!gather(*t, b.substr(from, len), first, ten, err)) { err = name + ": " + err; return false; }
        }
        out[name] = std::move(ten);
    }
    return true;
}

// --- .safetensors ----------------------------------------------------------------------------
bool readSafetensors(File& f, Tensors& out, bool data, std::string& err) {
    unsigned char h8[8];
    if (!f.readAt(0, h8, 8)) { err = "too short for a .safetensors"; return false; }
    const std::uint64_t n = le(h8, 8);
    if (n < 2 || n > (100u << 20) || n > f.size() - 8) { err = "not a .safetensors (header size)"; return false; }
    std::string head;
    if (!f.bytes(8, static_cast<std::size_t>(n), head)) { err = "could not read the header"; return false; }
    const json j = json::parse(head, nullptr, false);
    if (!j.is_object()) { err = "the .safetensors header is not JSON"; return false; }
    const std::uint64_t base = 8 + n;
    for (const auto& [name, v] : j.items()) {
        if (name == "__metadata__" || !v.is_object()) continue;
        const std::string dt = v.value("dtype", "");
        const DType t = dt == "F32" ? DType::F32 : dt == "F16" ? DType::F16 : dt == "BF16" ? DType::BF16
                      : dt == "F64" ? DType::F64 : DType::Other;
        Tensor ten;
        if (v.contains("shape") && v["shape"].is_array())
            for (const json& d : v["shape"]) ten.dims.push_back(d.is_number_integer() ? d.get<int>() : 0);
        if (data && t != DType::Other) {
            const json& off = v.contains("data_offsets") ? v["data_offsets"] : json();
            if (!off.is_array() || off.size() != 2) { err = name + " has no data_offsets"; return false; }
            const std::uint64_t b0 = off[0].get<std::uint64_t>(), b1 = off[1].get<std::uint64_t>();
            const std::size_t cnt = ten.count();
            if (b1 < b0 || b1 - b0 != cnt * static_cast<std::uint64_t>(elemSize(t))) {
                err = name + ": its size does not match its shape";
                return false;
            }
            std::string raw;
            if (!f.bytes(base + b0, static_cast<std::size_t>(b1 - b0), raw)) { err = name + " reaches past the end"; return false; }
            ten.data.resize(cnt);
            const int es = elemSize(t);
            for (std::size_t i = 0; i < cnt; ++i)
                ten.data[i] = toFloat(reinterpret_cast<const unsigned char*>(raw.data()) + i * es, t);
        }
        out[name] = std::move(ten);
    }
    if (out.empty()) { err = "no tensors in the file"; return false; }
    return true;
}

std::string lowerExt(const std::string& path) {
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
    std::string e = path.substr(dot);
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

bool readAny(const std::string& path, Tensors& out, bool data, std::string& err) {
    out.clear();
    File f(path);
    if (!f.open()) { err = "cannot open " + path; return false; }
    unsigned char magic[4] = {};
    f.readAt(0, magic, 4);
    bool ok;
    if (lowerExt(path) == ".safetensors") ok = readSafetensors(f, out, data, err);
    else if (std::memcmp(magic, "PK\x03\x04", 4) == 0) ok = readZipPth(f, out, data, err);
    else if (magic[0] == 0x80) ok = readLegacyPth(path, out, data, err);
    else { err = "neither a torch file nor a .safetensors"; ok = false; }
    if (!ok) out.clear();
    return ok;
}

} // namespace

bool readShapes(const std::string& path, Tensors& out, std::string& err) { return readAny(path, out, false, err); }
bool read(const std::string& path, Tensors& out, std::string& err) { return readAny(path, out, true, err); }

bool isWeightsFile(const std::string& path) {
    const std::string e = lowerExt(path);
    return e == ".pth" || e == ".pt" || e == ".ckpt" || e == ".safetensors";
}

} // namespace weights
