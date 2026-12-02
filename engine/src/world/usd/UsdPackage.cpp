// .usdz packages and the resolver that finds the files a layer names
// (UsdLayer.hpp).
#include <fitzel/world/UsdLayer.hpp>

#include <cctype>
#include <cstring>
#include <filesystem>

#include <fitzel/asset/Vfs.hpp>

#include "miniz.h"

namespace fitzel::usd {
namespace {

void put16(std::vector<std::uint8_t>& o, std::uint32_t v) {
    o.push_back(static_cast<std::uint8_t>(v & 0xFF));
    o.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
}
void put32(std::vector<std::uint8_t>& o, std::uint32_t v) {
    put16(o, v & 0xFFFF);
    put16(o, v >> 16);
}

// "dir/car.usdz[textures/paint.png]" -> ("dir/car.usdz", "textures/paint.png").
bool splitPackage(const std::string& id, std::string& pkg, std::string& inner) {
    if (id.empty() || id.back() != ']') return false;
    const std::size_t open = id.find('[');
    if (open == std::string::npos) return false;
    pkg   = id.substr(0, open);
    inner = id.substr(open + 1, id.size() - open - 2);
    return true;
}

bool isAbsolute(const std::string& p) {
    return (!p.empty() && (p[0] == '/' || p[0] == '\\')) ||
           (p.size() > 2 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':');
}

std::string normal(const std::filesystem::path& p) {
    return p.lexically_normal().generic_string();
}

} // namespace

std::vector<std::uint8_t> writeUsdz(const std::vector<PackageFile>& files) {
    std::vector<std::uint8_t> out;
    struct Entry { std::uint32_t crc, size, offset; const std::string* name; };
    std::vector<Entry> entries;
    for (const PackageFile& f : files) {
        const std::uint32_t crc = static_cast<std::uint32_t>(
            mz_crc32(MZ_CRC32_INIT, f.data.data(), f.data.size()));
        const std::uint32_t offset = static_cast<std::uint32_t>(out.size());
        // The data has to start on a 64-byte boundary; the gap is an extra field
        // of its own (id 0x1986, as Pixar's writer uses), at least its 4-byte head.
        const std::size_t headerEnd = out.size() + 30 + f.name.size();
        std::size_t pad = (64 - headerEnd % 64) % 64;
        if (pad > 0 && pad < 4) pad += 64;
        put32(out, 0x04034b50);
        put16(out, 20);         // version needed: 2.0
        put16(out, 0);          // flags
        put16(out, 0);          // stored
        put16(out, 0);          // time
        put16(out, 0x21);       // date: 1980-01-01
        put32(out, crc);
        put32(out, static_cast<std::uint32_t>(f.data.size()));
        put32(out, static_cast<std::uint32_t>(f.data.size()));
        put16(out, static_cast<std::uint32_t>(f.name.size()));
        put16(out, static_cast<std::uint32_t>(pad));
        out.insert(out.end(), f.name.begin(), f.name.end());
        if (pad) {
            put16(out, 0x1986);
            put16(out, static_cast<std::uint32_t>(pad - 4));
            out.insert(out.end(), pad - 4, 0);
        }
        out.insert(out.end(), f.data.begin(), f.data.end());
        entries.push_back({crc, static_cast<std::uint32_t>(f.data.size()), offset, &f.name});
    }
    const std::uint32_t cdStart = static_cast<std::uint32_t>(out.size());
    for (const Entry& e : entries) {
        put32(out, 0x02014b50);
        put16(out, 20);         // made by
        put16(out, 20);         // needed
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0x21);
        put32(out, e.crc);
        put32(out, e.size);
        put32(out, e.size);
        put16(out, static_cast<std::uint32_t>(e.name->size()));
        put16(out, 0);          // extra
        put16(out, 0);          // comment
        put16(out, 0);          // disk
        put16(out, 0);          // internal attributes
        put32(out, 0);          // external attributes
        put32(out, e.offset);
        out.insert(out.end(), e.name->begin(), e.name->end());
    }
    const std::uint32_t cdSize = static_cast<std::uint32_t>(out.size()) - cdStart;
    put32(out, 0x06054b50);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put32(out, cdSize);
    put32(out, cdStart);
    put16(out, 0);
    return out;
}

bool readUsdz(const std::vector<std::uint8_t>& zip, std::vector<PackageFile>& out, std::string& err) {
    mz_zip_archive z{};
    if (zip.empty() || !mz_zip_reader_init_mem(&z, zip.data(), zip.size(), 0)) {
        err = "not a zip archive";
        return false;
    }
    const mz_uint n = mz_zip_reader_get_num_files(&z);
    for (mz_uint i = 0; i < n; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory) continue;
        // A package's files are read whole into memory; a size the archive
        // claims but cannot hold is refused before the allocation.
        if (st.m_uncomp_size > (1ull << 31)) continue;
        PackageFile f;
        f.name = st.m_filename;
        f.data.resize(static_cast<std::size_t>(st.m_uncomp_size));
        if (!f.data.empty() &&
            !mz_zip_reader_extract_to_mem(&z, i, f.data.data(), f.data.size(), 0))
            continue;
        out.push_back(std::move(f));
    }
    mz_zip_reader_end(&z);
    if (out.empty()) {
        err = "the package holds no files";
        return false;
    }
    return true;
}

std::string Resolver::resolve(const std::string& anchor, const std::string& assetPath) const {
    if (assetPath.empty()) return {};
    std::string a = assetPath;
    // Written on Windows with backslashes: as a path everywhere else would say it.
    for (char& c : a)
        if (c == '\\') c = '/';
    // A tiled texture set: the first tile stands in for it.
    if (const std::size_t u = a.find("<UDIM>"); u != std::string::npos) a.replace(u, 6, "1001");
    std::string pkg, inner;
    if (splitPackage(anchor, pkg, inner)) {
        if (isAbsolute(a)) return normal(a);
        const std::string in = normal(std::filesystem::path(inner).parent_path() / a);
        if (in.compare(0, 2, "..") != 0) return pkg + "[" + in + "]";
        return normal(std::filesystem::path(pkg).parent_path() / a);
    }
    if (isAbsolute(a)) return normal(a);
    return normal(std::filesystem::path(anchor).parent_path() / a);
}

Resolver::Package& Resolver::package(const std::string& id) {
    auto it = packages_.find(id);
    if (it != packages_.end()) return it->second;
    Package& p = packages_[id];
    const std::vector<std::uint8_t> zip = readFile ? readFile(id) : vfs::read(id);
    std::string err;
    p.ok = readUsdz(zip, p.files, err);
    return p;
}

std::vector<std::uint8_t> Resolver::read(const std::string& id) {
    std::string pkg, inner;
    if (splitPackage(id, pkg, inner)) {
        Package& p = package(pkg);
        for (const PackageFile& f : p.files)
            if (f.name == inner || normal(f.name) == inner) return f.data;
        return {};
    }
    return readFile ? readFile(id) : vfs::read(id);
}

std::vector<std::string> assetPaths(const Layer& layer) {
    std::vector<std::string> out;
    const auto value = [&](const Value& v, auto&& self) -> void {
        if (v.kind == Value::Kind::String && v.type.compare(0, 5, "asset") == 0)
            for (const std::string& s : v.str) out.push_back(s);
        if (v.kind == Value::Kind::RefOp && v.more)
            for (const auto* list : {&v.more->refs.explicitItems, &v.more->refs.added,
                                     &v.more->refs.prepended, &v.more->refs.appended})
                for (const Reference& r : *list)
                    if (!r.asset.empty()) out.push_back(r.asset);
        if (v.kind == Value::Kind::Samples && v.more)
            for (const auto& [t, s] : v.more->samples) self(s, self);
        if (v.kind == Value::Kind::Dict && v.more)
            for (const auto& [k, d] : v.more->dict) self(d, self);
    };
    for (const auto& [path, spec] : layer.specs)
        for (const auto& [name, v] : spec.fields) {
            if (name == "subLayers") {
                for (const std::string& s : v.str) out.push_back(s);
                continue;
            }
            value(v, value);
        }
    return out;
}

std::vector<std::string> dependencies(const std::string& path) {
    Resolver r;
    std::vector<std::string> out;
    std::unordered_map<std::string, bool> seen;
    std::vector<std::string> todo{normal(path)};
    seen[todo[0]] = true;
    while (!todo.empty()) {
        const std::string id = todo.back();
        todo.pop_back();
        std::string e = std::filesystem::path(id).extension().string();
        for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (e != ".usd" && e != ".usda" && e != ".usdc") continue;   // a package or a picture: needs nothing
        Layer L;
        std::string err;
        if (!readLayer(r.read(id), L, err)) continue;
        for (const std::string& a : assetPaths(L)) {
            const std::string dep = r.resolve(id, a);
            if (dep.empty() || seen[dep]) continue;
            seen[dep] = true;
            out.push_back(dep);
            todo.push_back(dep);
        }
    }
    return out;
}

std::string Resolver::packageRoot(const std::string& usdzId) {
    Package& p = package(usdzId);
    for (const PackageFile& f : p.files) {
        std::string e = std::filesystem::path(f.name).extension().string();
        for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (e == ".usd" || e == ".usda" || e == ".usdc") return usdzId + "[" + f.name + "]";
    }
    return {};
}

} // namespace fitzel::usd
