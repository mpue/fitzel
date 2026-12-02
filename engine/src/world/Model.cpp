#include "fitzel/world/Model.hpp"
#include "fitzel/world/Usd.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>

#include <stb_image.h>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <assimp/DefaultIOSystem.h>
#include <assimp/IOStream.hpp>
#include <assimp/IOSystem.hpp>
#include <assimp/Importer.hpp>
#include <assimp/config.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include "fitzel/asset/Vfs.hpp"

namespace fitzel {

namespace {

// --- Reading model files through the VFS ------------------------------------
// Both importers here open files by path, and in an exported game there are no
// paths -- the model is a range inside the mounted archive. Each gets the one
// hook it offers for that: assimp an IOSystem, cgltf a read callback. Plugging
// in at that level covers the companion files too (a .gltf's .bin, a Collada
// file's includes), which a "load the main file from memory" call would not.

// An archive entry handed to assimp: the bytes are already decrypted and in
// memory, this only walks a cursor over them.
class VfsIOStream : public Assimp::IOStream {
public:
    explicit VfsIOStream(std::vector<std::uint8_t> data) : m_data(std::move(data)) {}

    std::size_t Read(void* buffer, std::size_t size, std::size_t count) override {
        if (size == 0) return 0;
        const std::size_t left = (m_data.size() - m_pos) / size;
        const std::size_t take = std::min(count, left);
        std::memcpy(buffer, m_data.data() + m_pos, take * size);
        m_pos += take * size;
        return take;
    }
    std::size_t Write(const void*, std::size_t, std::size_t) override { return 0; }
    aiReturn    Seek(std::size_t offset, aiOrigin origin) override {
        std::size_t base = 0;
        if (origin == aiOrigin_CUR)      base = m_pos;
        else if (origin == aiOrigin_END) base = m_data.size();
        if (base + offset > m_data.size()) return AI_FAILURE;
        m_pos = base + offset;
        return AI_SUCCESS;
    }
    std::size_t Tell() const override     { return m_pos; }
    std::size_t FileSize() const override { return m_data.size(); }
    void        Flush() override {}

private:
    std::vector<std::uint8_t> m_data;
    std::size_t               m_pos = 0;
};

class VfsIOSystem : public Assimp::IOSystem {
public:
    bool Exists(const char* file) const override { return vfs::exists(file); }
    char getOsSeparator() const override { return '/'; }

    Assimp::IOStream* Open(const char* file, const char* mode) override {
        // Writing is not something an importer does, and an archive cannot take
        // it anyway.
        if (mode && (std::strchr(mode, 'w') || std::strchr(mode, 'a'))) return nullptr;
        std::vector<std::uint8_t> bytes = vfs::read(file);
        if (bytes.empty()) return nullptr;
        return new VfsIOStream(std::move(bytes));
    }
    void Close(Assimp::IOStream* stream) override { delete stream; }
};

// Point an importer at the VFS. One call at every ReadFile site, so nothing has
// to remember whether this build is packed.
void useVfs(Assimp::Importer& imp) {
    imp.SetIOHandler(new VfsIOSystem()); // the importer takes ownership
}

// cgltf's file hook: same idea, and it carries the external .bin along with it.
//
// The allocator has to be null-checked. cgltf_parse_file calls the read hook
// BEFORE it fills in its default allocators, so on the very first call
// mem->alloc_func is whatever the caller left in the options -- null, unless the
// caller set one. cgltf's own default reader checks; ours has to as well, or the
// first model loaded jumps to address zero.
//
// And it has to honour the size asked for. cgltf asks for a buffer's DECLARED
// byteLength and from then on trusts that many bytes are there; a .bin shorter
// than its glTF says was handed back as a success with fewer, and every read
// past its end ran off the heap block. As cgltf's own reader does: a request of
// 0 means the whole file, anything else must be met in full.
cgltf_result cgltfRead(const cgltf_memory_options* mem, const cgltf_file_options*,
                       const char* path, cgltf_size* size, void** data) {
    const std::vector<std::uint8_t> bytes = vfs::read(path);
    if (bytes.empty()) return cgltf_result_file_not_found;
    const cgltf_size want = (size && *size) ? *size : bytes.size();
    if (bytes.size() < want) return cgltf_result_io_error;
    void* buf = mem && mem->alloc_func ? mem->alloc_func(mem->user_data, want)
                                       : std::malloc(want);
    if (!buf) return cgltf_result_out_of_memory;
    std::memcpy(buf, bytes.data(), want);
    *size = want;
    *data = buf;
    return cgltf_result_success;
}

void cgltfRelease(const cgltf_memory_options* mem, const cgltf_file_options*,
                  void* data) {
    if (mem && mem->free_func) mem->free_func(mem->user_data, data);
    else                       std::free(data);
}

// glTF options with the VFS hooked in. cgltf fills the default allocator in
// itself when the fields are left null, and reads every buffer through `file`.
cgltf_options gltfOptions() {
    cgltf_options o{};
    o.file.read    = cgltfRead;
    o.file.release = cgltfRelease;
    return o;
}

// Floats out of an accessor, sparse ones included. cgltf_accessor_read_float
// refuses a sparse accessor outright (returns 0 and leaves the output alone),
// so without this its values came out as whatever the caller had preset --
// zeros for a sparse animation track. A sparse accessor is unpacked once,
// with its substitutions applied, and read from that.
struct FloatAccess {
    const cgltf_accessor* a     = nullptr;
    cgltf_size            comps = 0;
    std::vector<float>    unpacked;

    explicit FloatAccess(const cgltf_accessor* acc) : a(acc) {
        if (!a) return;
        comps = cgltf_num_components(a->type);
        if (a->is_sparse) {
            const cgltf_size n = cgltf_accessor_unpack_floats(a, nullptr, 0);
            unpacked.resize(n);
            if (n == 0 || cgltf_accessor_unpack_floats(a, unpacked.data(), n) != n)
                unpacked.clear();
        }
    }
    // `n` floats of element `i`; false (and `out` untouched) if they cannot be
    // read -- past the end, too few components, an unreadable sparse block.
    bool read(cgltf_size i, float* out, cgltf_size n) const {
        if (!a || i >= a->count || n > comps) return false;
        if (!a->is_sparse) return cgltf_accessor_read_float(a, i, out, n) != 0;
        if ((i + 1) * comps > unpacked.size()) return false;
        for (cgltf_size k = 0; k < n; ++k) out[k] = unpacked[i * comps + k];
        return true;
    }
};

// stb_image into RGBA, refusing images too big to be a texture before it
// allocates for them: the header's size is the file's word, and up to eight
// decodes run at once -- a crafted 60000x60000 PNG asks for 14 GB.
unsigned char* decodeRGBA(const unsigned char* bytes, std::size_t size,
                          int& w, int& h, int& ch) {
    constexpr int kMaxSide = 16384;
    if (!bytes || size == 0 || size > static_cast<std::size_t>(INT_MAX)) return nullptr;
    const int n = static_cast<int>(size);
    int iw = 0, ih = 0, ic = 0;
    if (!stbi_info_from_memory(bytes, n, &iw, &ih, &ic)) return nullptr;
    if (iw <= 0 || ih <= 0 || iw > kMaxSide || ih > kMaxSide) {
        std::fprintf(stderr, "[Fitzel] model texture is %dx%d, over the %d limit -- skipped\n",
                     iw, ih, kMaxSide);
        return nullptr;
    }
    return stbi_load_from_memory(bytes, n, &w, &h, &ch, 4);
}

// Read an image file (a model's external texture) into RGBA. Bytes come from the
// VFS; stb decodes them from memory either way.
unsigned char* decodeImageFile(const std::string& file, int& w, int& h, int& ch) {
    const std::vector<std::uint8_t> bytes = vfs::read(file);
    if (bytes.empty()) return nullptr;
    return decodeRGBA(bytes.data(), bytes.size(), w, h, ch);
}

// Regular files directly in `dir`, from the archive when this build is packed
// and from disk otherwise. Absolute paths, as the callers pass around.
std::vector<std::string> filesIn(const std::filesystem::path& dir) {
    if (vfs::packed()) return vfs::listFiles(dir.generic_string(), false);
    std::vector<std::string> out;
    std::error_code          ec;
    for (const auto& f : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (f.is_regular_file(ec)) out.push_back(f.path().generic_string());
    }
    return out;
}

// Store decoded RGBA pixels into an output buffer + dimensions.
void storePixels(unsigned char* px, int w, int h,
                 SharedPixels& outPix, int& outW, int& outH) {
    if (!px) return;
    outPix = SharedPixels(
        std::vector<std::uint8_t>(px, px + static_cast<std::size_t>(w) * h * 4));
    outW = w; outH = h;
    stbi_image_free(px);
}

// One decoded image and its size.
struct DecodedImage {
    SharedPixels px;
    int          w = 0;
    int          h = 0;
};

void assignImage(const DecodedImage& d, SharedPixels& outPix, int& outW, int& outH) {
    outPix = d.px; outW = d.w; outH = d.h;
}

// Does this base-colour map cut holes in the surface it dresses?
//
// A material is supposed to SAY so -- glTF has alphaMode, FBX has an opacity
// below one -- and most do. Plenty of exported foliage does not: an RGBA leaf
// atlas under a material marked OPAQUE is one of the commonest things to find in
// a downloaded tree (content/models/tree2.glb is one), and there is nothing in
// the file to go on. Drawn as declared, every leaf card is a rectangle of
// background colour. That is the whole of the bug this answers: "my tree has no
// transparency".
//
// So when the material claims to be opaque, the pixels get a vote -- but only a
// clear one, because base-colour alpha is not always alpha. Unity-style packs
// put SMOOTHNESS in it, and honouring that would punch holes in a car door. The
// two are easy to tell apart without knowing which is which: a cut-out mask is
// almost binary (transparent or solid, with a thin anti-aliased rim), while a
// data channel is a continuous ramp. Hence the three-way count:
//
//   holes  a < 16   -- more than a tenth of the image, or this is not a mask
//                      (incidental transparency in an atlas runs a few percent;
//                      foliage runs 30-90). Under 99%, because an all-zero alpha
//                      channel is a broken export, and obeying it would make the
//                      model vanish rather than merely look wrong.
//   mid            -- under a sixth, or the channel is carrying something that
//                      is not coverage.
//
// Sampled, not scanned: every seventh texel is far more than a ratio this coarse
// needs, and it keeps a 4k atlas to a few hundred thousand reads.
bool alphaCutsHoles(const SharedPixels& rgba) {
    const std::size_t texels = rgba.size() / 4;
    if (texels < 64) return false;
    std::size_t seen = 0, holes = 0, mid = 0;
    for (std::size_t i = 0; i < texels; i += 7) {
        const std::uint8_t a = rgba[i * 4 + 3];
        ++seen;
        if      (a < 16)  ++holes;
        else if (a < 240) ++mid;
    }
    if (seen == 0) return false;
    const float holeFrac = static_cast<float>(holes) / static_cast<float>(seen);
    const float midFrac  = static_cast<float>(mid)   / static_cast<float>(seen);
    return holeFrac > 0.10f && holeFrac < 0.99f && midFrac < 0.15f;
}

// Does this base-colour image's NAME say its alpha is coverage?
//
// Blender's glTF exporter packs a separate opacity map into the base colour's
// alpha and names the result after both ("Std_Eyelash_Diffuse-Std_Eyelash_
// Opacity") -- and then declares the material OPAQUE, because the shader graph
// it read that from was too elaborate for it to see the transparency. Lashes,
// hair and lace out of Character Creator, DAZ and most figure pipelines arrive
// exactly like that. Their soft alpha fails alphaCutsHoles on purpose (a ramp
// looks like a data channel there), so the name is what is left to go on.
bool nameSaysOpacity(const cgltf_image* img) {
    if (!img) return false;
    std::string n;
    if (img->name) n = img->name;
    else if (img->uri && std::strncmp(img->uri, "data:", 5) != 0) n = img->uri;
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const char* k : {"opacity", "alpha", "transparen", "cutout"})
        if (n.find(k) != std::string::npos) return true;
    return false;
}

// Is any of the alpha channel actually transparent? A map named for opacity
// that is solid throughout (a shoe whose template was never painted) must not
// turn its material into a cut-out for nothing. Sampled like alphaCutsHoles.
bool alphaHasTransparency(const SharedPixels& rgba) {
    const std::size_t texels = rgba.size() / 4;
    std::size_t seen = 0, clear = 0;
    for (std::size_t i = 0; i < texels; i += 7) {
        ++seen;
        if (rgba[i * 4 + 3] < 128) ++clear;
    }
    return seen > 0 && static_cast<float>(clear) / static_cast<float>(seen) > 0.005f;
}

// Name an encoded image's container from its magic bytes, so an undecodable
// embedded texture reports WHAT it is (stb can't read WebP/KTX2/etc.).
const char* imageFormat(const unsigned char* p, std::size_t n) {
    if (n >= 8 && p[0] == 0x89 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G') return "PNG";
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF)             return "JPEG";
    if (n >= 12 && !std::memcmp(p, "RIFF", 4) && !std::memcmp(p + 8, "WEBP", 4)) return "WebP";
    if (n >= 12 && !std::memcmp(p + 4, "ftypavif", 8))                     return "AVIF";
    if (n >= 4 && p[0] == 0xAB && p[1] == 'K' && p[2] == 'T' && p[3] == 'X') return "KTX";
    if (n >= 4 && !std::memcmp(p, "GIF8", 4))                              return "GIF";
    if (n >= 2 && p[0] == 'B' && p[1] == 'M')                             return "BMP";
    return "unknown";
}

// Decode a glTF base-colour/diffuse image into RGBA, from wherever it lives:
// an embedded buffer view (the GLB case), an inline base64 data URI, or an
// external file relative to the model. Missing any of these left textures
// undecoded before -- so a model mixing storage/workflows lost some textures.
//
// Safe to run on several threads at once, provided each has stb's flip flag at 0
// (glTF UVs match GL once uploaded as-is): the caller sets it, because the global
// setter must stay on the main thread and the thread-local one must stay off it
// (see stb_image_impl.cpp).
void decodeImage(const cgltf_image* img, const std::string& baseDir,
                 SharedPixels& outPix, int& outW, int& outH,
                 const std::string& matName) {
    if (!img) return;
    int w = 0, h = 0, ch = 0;

    if (img->buffer_view) {                       // embedded (typical GLB)
        const cgltf_buffer_view* bv = img->buffer_view;
        // A buffer without a uri that is not the GLB's own has no data at all.
        const auto* src = static_cast<const unsigned char*>(cgltf_buffer_view_data(bv));
        if (!src) {
            std::fprintf(stderr, "[Fitzel] glTF material '%s': texture's buffer has no data\n",
                         matName.empty() ? "?" : matName.c_str());
            return;
        }
        unsigned char* px = decodeRGBA(src, bv->size, w, h, ch);
        if (!px)
            std::fprintf(stderr,
                "[Fitzel] glTF material '%s': embedded texture is %s, which "
                "stb_image can't decode -> shows flat colour\n",
                matName.empty() ? "?" : matName.c_str(),
                imageFormat(src, bv->size));
        storePixels(px, w, h, outPix, outW, outH);
        return;
    }
    if (!img->uri) return;

    // In the two branches below the decode is its own statement: passed straight
    // into storePixels next to w/h, MSVC reads w/h (still 0) before the decode
    // sets them, and the image comes out 0x0 (see loadTextureFileRGBA).
    if (std::strncmp(img->uri, "data:", 5) == 0) { // inline base64 data URI
        const char* comma = std::strchr(img->uri, ',');
        if (!comma) return;
        const char* b64 = comma + 1;
        // The bytes the characters carry, padding left out: cgltf's decoder
        // stops with an error on an '=' it is asked to read, and two images in
        // three end in one -- they arrived as flat colour.
        std::size_t chars = std::strlen(b64);
        while (chars > 0 && b64[chars - 1] == '=') --chars;
        const cgltf_size outSize = chars * 3 / 4;
        void* decoded = nullptr;
        cgltf_options opts{};
        if (cgltf_load_buffer_base64(&opts, outSize, b64, &decoded) ==
                cgltf_result_success && decoded) {
            unsigned char* px = decodeRGBA(static_cast<unsigned char*>(decoded),
                                           outSize, w, h, ch);
            std::free(decoded);
            storePixels(px, w, h, outPix, outW, outH);
        }
        return;
    }

    // External file, relative to the model (percent-decoded). And inside the
    // model's folder: a uri is the file's word, and "/etc/..." or "../../"
    // (percent-encoded or not) would read whatever it names.
    std::string uri = img->uri;
    uri.push_back('\0');
    cgltf_decode_uri(&uri[0]);
    const std::filesystem::path rel = std::filesystem::path(uri.c_str()).lexically_normal();
    if (rel.empty() || rel.has_root_name() || rel.has_root_directory() ||
        *rel.begin() == "..") {
        std::fprintf(stderr, "[Fitzel] glTF material '%s': image uri '%s' leaves the "
                     "model's folder -- ignored\n",
                     matName.empty() ? "?" : matName.c_str(), uri.c_str());
        return;
    }
    const std::string file = (std::filesystem::path(baseDir) / rel).generic_string();
    unsigned char* px = decodeImageFile(file, w, h, ch);
    storePixels(px, w, h, outPix, outW, outH);
}

// What one glTF load has decoded so far. Parts of a model share their images --
// medieval_house.glb samples 30 images from 107 primitives -- so each image is
// decoded once and handed to every primitive that uses it, and each pairing of
// metal-rough and occlusion map is packed once (see readMetalRoughOcclusion).
struct GltfImages {
    std::string baseDir; // where external (non-embedded) images are resolved
    std::unordered_map<const cgltf_image*, DecodedImage> decoded;
    std::map<std::pair<const cgltf_image*, const cgltf_image*>, DecodedImage> orm;
};

// `img` decoded -- by an earlier primitive of this load, or now. A failed decode
// is remembered too, so a broken image warns once, not once per part.
const DecodedImage& gltfImage(GltfImages& images, const cgltf_image* img,
                              const std::string& matName) {
    auto it = images.decoded.find(img);
    if (it == images.decoded.end()) {
        DecodedImage d;
        stbi_set_flip_vertically_on_load_thread(0); // see decodeImage
        decodeImage(img, images.baseDir, d.px, d.w, d.h, matName);
        it = images.decoded.emplace(img, std::move(d)).first;
    }
    return it->second;
}

// The metal-rough map `mrImg` and the occlusion map `occImg` (either may be
// null) packed into one RGBA map in glTF's channel layout. A packed ORM -- one
// image for both -- already is that, and is shared as it is.
DecodedImage packOrm(GltfImages& images, const cgltf_image* mrImg,
                     const cgltf_image* occImg, const std::string& matName) {
    const DecodedImage mr = mrImg ? gltfImage(images, mrImg, matName) : DecodedImage{};
    // Packed ORM: the occlusion is already in R, which is exactly why glTF put
    // it there.
    if (mrImg && mrImg == occImg) return mr;
    const DecodedImage occ = occImg ? gltfImage(images, occImg, matName) : DecodedImage{};
    if (mr.px.empty() && occ.px.empty()) return {};

    std::vector<std::uint8_t> orm;
    int w = mr.w, h = mr.h;
    if (!mr.px.empty()) {
        // Anything else in an MR map's R is unspecified and must not be read as
        // occlusion (it is often 0, which would black the model out).
        orm.assign(mr.px.data(), mr.px.data() + mr.px.size());
        for (std::size_t i = 0; i < orm.size(); i += 4) orm[i] = 255;
    }
    if (!occ.px.empty()) {
        if (orm.empty()) {
            // Occlusion alone: roughness and metalness come from the factors, so
            // their channels are 1 (factor * 1).
            orm.assign(occ.px.size(), 255);
            w = occ.w; h = occ.h;
        }
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int sx = x * occ.w / w, sy = y * occ.h / h;
                orm[(static_cast<std::size_t>(y) * w + x) * 4] =
                    occ.px[(static_cast<std::size_t>(sy) * occ.w + sx) * 4];
            }
    }
    return {SharedPixels(std::move(orm)), w, h};
}

// A material's metallic-roughness and occlusion, packed into one RGBA map in
// glTF's channel layout (R occlusion, G roughness, B metalness).
//
// Only maps that read the SAME UV set as the base colour are taken: the vertices
// carry one set, and an occlusion map on TEXCOORD_1 (the usual place for a baked
// AO) sampled with the colour's UVs is noise laid over the model, not shading.
// An occlusion map of a different size is resampled nearest onto the MR map's
// grid rather than dropped -- they are the same surface, merely exported at two
// resolutions.
void readMetalRoughOcclusion(const cgltf_material& mat, GltfImages& images,
                             int uvSet, ModelPrimitive& mp) {
    if (!mat.has_pbr_metallic_roughness) return;   // spec-gloss: leave the defaults
    const cgltf_pbr_metallic_roughness& pbr = mat.pbr_metallic_roughness;
    mp.hasPbr    = true;
    mp.metallic  = pbr.metallic_factor;
    mp.roughness = pbr.roughness_factor;

    const cgltf_texture* mrTex  = pbr.metallic_roughness_texture.texture;
    const cgltf_texture* occTex = mat.occlusion_texture.texture;
    if (mrTex && pbr.metallic_roughness_texture.texcoord != uvSet) mrTex = nullptr;
    if (occTex && mat.occlusion_texture.texcoord != uvSet) occTex = nullptr;
    if (!mrTex && !occTex) return;

    const auto key = std::make_pair(mrTex ? mrTex->image : nullptr,
                                    occTex ? occTex->image : nullptr);
    auto it = images.orm.find(key);
    if (it == images.orm.end())
        it = images.orm.emplace(key, packOrm(images, key.first, key.second,
                                             mp.materialName)).first;
    assignImage(it->second, mp.ormPixels, mp.ormWidth, mp.ormHeight);
}

// The view a material's base colour is sampled through: metallic-roughness base
// colour, or -- when that has no texture -- the spec-gloss diffuse. The same
// choice gltfPrimitive makes; null when the material has neither workflow.
const cgltf_texture_view* gltfColorView(const cgltf_material& mat) {
    const cgltf_texture_view* v = nullptr;
    if (mat.has_pbr_metallic_roughness) v = &mat.pbr_metallic_roughness.base_color_texture;
    if ((!v || !v->texture) && mat.has_pbr_specular_glossiness)
        v = &mat.pbr_specular_glossiness.diffuse_texture;
    return v;
}

// The UV set the vertices are built with: the base-colour texture's, which a
// KHR_texture_transform may override. 0 for an untextured material.
int gltfUvSet(const cgltf_texture_view* colorView) {
    if (!colorView || !colorView->texture) return 0;
    if (colorView->has_transform && colorView->transform.has_texcoord)
        return colorView->transform.texcoord;
    return colorView->texcoord;
}

// At most this many images decode at once. Each one in flight holds its
// compressed bytes, stb's inflate buffer and the RGBA result -- about 0.2 GB for
// a 4k PNG, 0.75 GB for an 8k one -- so the cap is what keeps a model of big
// maps from spiking the process by gigabytes while it loads.
constexpr std::size_t kDecodeThreads = 8;

// job(i) for every i in [0, n), on worker threads. The calling thread only
// waits: stb's flip flag is set per worker through the thread-local setter,
// which must never run on the main thread (it would pin the main thread's flag
// against the global one the texture loaders set there).
template <class Job>
void decodeInParallel(std::size_t n, const Job& job) {
    const std::size_t hw      = std::max(1u, std::thread::hardware_concurrency());
#ifdef __EMSCRIPTEN__
    // Joined right here, so every one of them has to start at once: a browser
    // thread past the prepared worker pool only starts after the main thread
    // returns to the page, which it will not while it waits for them.
    const std::size_t threads = std::min({n, hw, kDecodeThreads, std::size_t{4}});
#else
    const std::size_t threads = std::min({n, hw, kDecodeThreads});
#endif
    std::atomic<std::size_t> next{0};
    std::vector<std::thread> pool;
    pool.reserve(threads);
    for (std::size_t t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            stbi_set_flip_vertically_on_load_thread(0);
            for (std::size_t i; (i = next.fetch_add(1)) < n;) {
                // An allocation that fails leaves that image undecoded (flat
                // colour) instead of terminating the editor from a worker.
                try { job(i); } catch (...) {}
            }
        });
    for (std::thread& t : pool) t.join();
}

// Decode, up front and in parallel, every image the primitives of this load are
// going to sample, into `images` -- where gltfImage then finds them. Decoding
// was nearly all of a big model's load time, one image after another: 11 4k maps
// of medieval_watchtower.glb took 2.2 s. The selection mirrors gltfPrimitive (a
// map on another UV set than the base colour is not read, so not decoded
// either); anything it misses still decodes on first use, just not in parallel.
void predecodeGltfImages(const cgltf_data* data, GltfImages& images) {
    struct Job {
        const cgltf_image* img = nullptr;
        std::string        matName; // the first material that uses it, for warnings
        std::size_t        bytes = 0;
        DecodedImage       out;
    };
    std::vector<Job> jobs;
    std::unordered_set<const cgltf_image*> seen;
    auto want = [&](const cgltf_texture* tex, const cgltf_material& mat) {
        if (!tex || !tex->image || !seen.insert(tex->image).second) return;
        Job j;
        j.img     = tex->image;
        j.matName = mat.name ? mat.name : "";
        if (tex->image->buffer_view) j.bytes = tex->image->buffer_view->size;
        jobs.push_back(std::move(j));
    };
    std::unordered_set<const cgltf_material*> mats;
    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_mesh* mesh = data->nodes[ni].mesh;
        if (!mesh) continue;
        for (cgltf_size pi = 0; pi < mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles || !prim.material) continue;
            if (!mats.insert(prim.material).second) continue;
            const cgltf_material&     mat   = *prim.material;
            const cgltf_texture_view* color = gltfColorView(mat);
            const int                 uvSet = gltfUvSet(color);
            if (color) want(color->texture, mat);
            want(mat.normal_texture.texture, mat);
            if (mat.has_pbr_metallic_roughness) {
                const cgltf_texture_view& mr = mat.pbr_metallic_roughness.metallic_roughness_texture;
                if (mr.texcoord == uvSet) want(mr.texture, mat);
                if (mat.occlusion_texture.texcoord == uvSet)
                    want(mat.occlusion_texture.texture, mat);
            }
            if (mat.emissive_texture.texcoord == uvSet)
                want(mat.emissive_texture.texture, mat);
        }
    }
    if (jobs.size() < 2) return; // nothing to overlap: gltfImage decodes it inline
    // Biggest first, so the longest decode is not the one left running alone at
    // the end.
    std::sort(jobs.begin(), jobs.end(),
              [](const Job& a, const Job& b) { return a.bytes > b.bytes; });
    decodeInParallel(jobs.size(), [&](std::size_t i) {
        Job& j = jobs[i];
        decodeImage(j.img, images.baseDir, j.out.px, j.out.w, j.out.h, j.matName);
    });
    for (Job& j : jobs) images.decoded.emplace(j.img, std::move(j.out));
}

// Where a skinned primitive's joint indices point. `skin` is the node's glTF
// skin, `slots` maps its joints (by their index in the skin) to slots in
// ModelData::skeleton, and `active` says a skeleton was actually built -- the
// structured import (which bakes transforms and keeps no skeleton) leaves this
// false and gets static vertices out of the same code the animated path uses.
struct GltfSkinCtx {
    const cgltf_skin*       skin   = nullptr;
    const std::vector<int>* slots  = nullptr;
    bool                    active = false;
    int                     morphBase = -1;   // the node's first blend-shape channel (-1: none)
};

// Convert one glTF triangle primitive into a ModelPrimitive: its material and
// maps, KHR_texture_transform baked into the UVs, positions/normals pushed
// through `model`, and -- when `sk` is active and the primitive carries
// JOINTS/WEIGHTS -- the per-vertex skin binding. Returns an empty primitive for
// anything that isn't a triangle list with positions, so callers skip on
// vertexCount() == 0. Shared by loadGltf (one flat model) and loadGltfNodes (one
// entry per node), which differ only in how they group the results. `images` is
// the load's decode cache: pass the same one for every primitive of a file.
ModelPrimitive gltfPrimitive(const cgltf_primitive& prim, const glm::mat4& model,
                             GltfImages& images, const GltfSkinCtx& sk) {
    ModelPrimitive mp;
    if (prim.type != cgltf_primitive_type_triangles) return mp;

    const cgltf_accessor* pos = nullptr;
    const cgltf_accessor* nrm = nullptr;
    const cgltf_accessor* jnt = nullptr;
    const cgltf_accessor* wgt = nullptr;
    // Keep every UV set (TEXCOORD_n) indexed by n: a material's base-colour
    // texture chooses which one it samples, and multi-material models often
    // route different materials through different sets.
    const cgltf_accessor* uvSets[8] = {};
    for (cgltf_size ai = 0; ai < prim.attributes_count; ++ai) {
        const cgltf_attribute& at = prim.attributes[ai];
        switch (at.type) {
            case cgltf_attribute_type_position: pos = at.data; break;
            case cgltf_attribute_type_normal:   nrm = at.data; break;
            case cgltf_attribute_type_texcoord:
                if (at.index >= 0 && at.index < 8 && !uvSets[at.index])
                    uvSets[at.index] = at.data;
                break;
            case cgltf_attribute_type_joints:   if (!jnt) jnt = at.data; break;
            case cgltf_attribute_type_weights:  if (!wgt) wgt = at.data; break;
            default: break;
        }
    }
    if (!pos) return mp;
    const bool primSkinned = sk.active && jnt && wgt && sk.skin && sk.slots;

    const glm::mat3 normalM = glm::mat3(glm::transpose(glm::inverse(model)));

    // UV routing for this primitive's base-colour texture: which TEXCOORD set it
    // samples, and the KHR_texture_transform (offset/rotation/scale) that remaps
    // the coords -- both fixed per material. Atlas-packed multi-material models
    // rely on the transform to place each material in its own atlas tile;
    // ignoring it maps every material to the same region. Baked into the UVs
    // below so the render path stays uniform.
    int   uvSet       = 0;
    bool  uvHasXform  = false;
    float uvOffset[2] = {0.0f, 0.0f};
    float uvScale[2]  = {1.0f, 1.0f};
    float uvRotation  = 0.0f;

    if (prim.material) {
        const cgltf_material* mat = prim.material;
        if (mat->name) mp.materialName = mat->name;
        mp.alphaCutout = (mat->alpha_mode != cgltf_alpha_mode_opaque);
        mp.doubleSided = mat->double_sided != 0;
        // Support both PBR workflows: metallic-roughness base colour and the KHR
        // spec-gloss diffuse (older exporters). Whichever provides the colour
        // texture wins -- a model mixing them keeps all its maps.
        const cgltf_texture*      colorTex  = nullptr;
        const cgltf_texture_view* colorView = nullptr;
        if (mat->has_pbr_metallic_roughness) {
            const auto& pbr = mat->pbr_metallic_roughness;
            for (int c = 0; c < 4; ++c) mp.baseColor[c] = pbr.base_color_factor[c];
            colorTex  = pbr.base_color_texture.texture;
            colorView = &pbr.base_color_texture;
        }
        if (!colorTex && mat->has_pbr_specular_glossiness) {
            const auto& sg = mat->pbr_specular_glossiness;
            for (int c = 0; c < 4; ++c) mp.baseColor[c] = sg.diffuse_factor[c];
            colorTex  = sg.diffuse_texture.texture;
            colorView = &sg.diffuse_texture;
        }
        // The base-colour view drives the vertex UVs (base colour, normal and
        // emission share one set in every workflow we target).
        uvSet = gltfUvSet(colorView);
        if (colorView && colorView->texture && colorView->has_transform) {
            const cgltf_texture_transform& tr = colorView->transform;
            uvHasXform  = true;
            uvOffset[0] = tr.offset[0]; uvOffset[1] = tr.offset[1];
            uvScale[0]  = tr.scale[0];  uvScale[1]  = tr.scale[1];
            uvRotation  = tr.rotation;
        }
        if (colorTex)
            assignImage(gltfImage(images, colorTex->image, mp.materialName),
                        mp.texPixels, mp.texWidth, mp.texHeight);
        // ...and if the material claimed to be opaque, let the pixels answer:
        // foliage that ships as OPAQUE with a leaf mask is common (see
        // alphaCutsHoles), and taking it at its word draws the leaf cards solid.
        if (!mp.alphaCutout && alphaCutsHoles(mp.texPixels)) mp.alphaCutout = true;
        // ...or the image's name does (see nameSaysOpacity).
        if (!mp.alphaCutout && colorTex && nameSaysOpacity(colorTex->image) &&
            alphaHasTransparency(mp.texPixels))
            mp.alphaCutout = true;
        // KHR_materials_transmission: a pane, a bottle, a lens. Mostly through
        // is glass; a little is a tinted surface the transmission map paints.
        if (mat->has_transmission && mat->transmission.transmission_factor >= 0.5f) {
            mp.glass = true;
            mp.ior   = mat->has_ior ? mat->ior.ior : 1.5f;
        }
        // Tangent-space normal map (KHR standard normal_texture).
        if (mat->normal_texture.texture) {
            assignImage(gltfImage(images, mat->normal_texture.texture->image,
                                  mp.materialName),
                        mp.normalPixels, mp.normalWidth, mp.normalHeight);
            mp.normalScale = mat->normal_texture.scale;
        }
        readMetalRoughOcclusion(*mat, images, uvSet, mp);
        // Emission. The glTF path never read it, so every lit screen, lamp and
        // neon strip in a GLB came in dark. The factor alone is a colour; with a
        // map the map is the colour and the factor its tint -- which is how
        // emissionTex * uEmission already combines on the lit side.
        for (int c = 0; c < 3; ++c) mp.emissive[c] = mat->emissive_factor[c];
        if (mat->has_emissive_strength)
            for (float& e : mp.emissive) e *= mat->emissive_strength.emissive_strength;
        if (mat->emissive_texture.texture &&
            mat->emissive_texture.texcoord == uvSet)
            assignImage(gltfImage(images, mat->emissive_texture.texture->image,
                                  mp.materialName),
                        mp.emissionPixels, mp.emissionWidth, mp.emissionHeight);
    }

    // Resolve the UV accessor for the chosen set, falling back to the first
    // available set when the requested one is absent.
    const cgltf_accessor* uv = (uvSet >= 0 && uvSet < 8) ? uvSets[uvSet] : nullptr;
    if (!uv)
        for (const cgltf_accessor* a : uvSets) if (a) { uv = a; break; }

    const FloatAccess posR(pos), nrmR(nrm), uvR(uv);
    const cgltf_size count = prim.indices ? prim.indices->count : pos->count;
    mp.vertices.reserve(count * 8);
    if (primSkinned) mp.skin.reserve(count);
    for (cgltf_size i = 0; i < count; ++i) {
        const cgltf_size idx =
            prim.indices ? cgltf_accessor_read_index(prim.indices, i) : i;
        // cgltf_validate (see validGltf) has refused files whose indices run
        // past their vertices; asked again here because the read below is a
        // raw pointer sum, and a primitive that gets this wrong is dropped
        // whole rather than read out of bounds.
        if (idx >= pos->count) {
            mp.vertices.clear();
            mp.skin.clear();
            return mp;
        }

        float p[3] = {0, 0, 0}, n[3] = {0, 1, 0}, t[2] = {0, 0};
        posR.read(idx, p, 3);
        nrmR.read(idx, n, 3);
        uvR.read(idx, t, 2);
        if (uvHasXform) { // KHR_texture_transform: scale, then rotate, then offset
            // The rotation turns the other way from the textbook matrix: glTF's
            // V runs DOWN the image, so "counter-clockwise" as the spec means it
            // (and as the Khronos viewer and Blender's exporter compute it) is
            // R(-angle) in these coordinates. The textbook sign turned a 90-degree
            // mapping by 180 -- a roof's tiles standing on their heads.
            const float u = t[0], v = t[1];
            const float cs = std::cos(uvRotation), sn = std::sin(uvRotation);
            t[0] =  uvScale[0] * u * cs + uvScale[1] * v * sn + uvOffset[0];
            t[1] = -uvScale[0] * u * sn + uvScale[1] * v * cs + uvOffset[1];
        }

        const glm::vec3 wp = glm::vec3(model * glm::vec4(p[0], p[1], p[2], 1.0f));
        const glm::vec3 wn = glm::normalize(normalM * glm::vec3(n[0], n[1], n[2]));

        mp.vertices.insert(mp.vertices.end(),
            {wp.x, wp.y, wp.z, wn.x, wn.y, wn.z, t[0], t[1]});

        if (primSkinned) {
            cgltf_uint ji[4] = {0, 0, 0, 0};
            float      jw[4] = {0, 0, 0, 0};
            if (idx < jnt->count) cgltf_accessor_read_uint(jnt, idx, ji, 4);
            if (idx < wgt->count) cgltf_accessor_read_float(wgt, idx, jw, 4);
            VertexSkin vs;
            for (int k = 0; k < 4; ++k) {
                int mapped = 0;
                const int local = static_cast<int>(ji[k]);
                if (local >= 0 && local < static_cast<int>(sk.slots->size()))
                    mapped = (*sk.slots)[static_cast<std::size_t>(local)];
                vs.joints[k]  = mapped;
                vs.weights[k] = jw[k];
            }
            mp.skin.push_back(vs);
        }
    }
    // Its morph targets (a skinned primitive's: nothing animates a static one),
    // the offsets of each corner, channel by channel. Unpacked whole, which is
    // what reads a sparse accessor (the element reads see none of it) and fills
    // in its zeros; a corner a target leaves alone is left out.
    if (primSkinned && sk.morphBase >= 0) {
        const glm::mat3 lin(model);
        std::vector<float> dpAll, dnAll;
        const auto unpack = [](const cgltf_accessor* a, std::vector<float>& to) {
            to.assign(a->count * 3, 0.0f);
            return a->type == cgltf_type_vec3 && cgltf_accessor_unpack_floats(a, to.data(), to.size()) == to.size();
        };
        for (cgltf_size ti = 0; ti < prim.targets_count; ++ti) {
            const cgltf_morph_target& tg = prim.targets[ti];
            const cgltf_accessor* dp = nullptr;
            const cgltf_accessor* dn = nullptr;
            for (cgltf_size ai = 0; ai < tg.attributes_count; ++ai) {
                if (tg.attributes[ai].type == cgltf_attribute_type_position) dp = tg.attributes[ai].data;
                if (tg.attributes[ai].type == cgltf_attribute_type_normal) dn = tg.attributes[ai].data;
            }
            if (!dp || dp->count < pos->count || !unpack(dp, dpAll)) continue;
            MorphTarget mt;
            mt.channel = sk.morphBase + static_cast<int>(ti);
            const bool normals = dn && dn->count >= pos->count && unpack(dn, dnAll);
            for (cgltf_size i = 0; i < count; ++i) {
                const cgltf_size idx = prim.indices ? cgltf_accessor_read_index(prim.indices, i) : i;
                const float* d = &dpAll[idx * 3];
                const float  none[3] = {0, 0, 0};
                const float* e = normals ? &dnAll[idx * 3] : none;
                if (d[0] == 0.0f && d[1] == 0.0f && d[2] == 0.0f && e[0] == 0.0f && e[1] == 0.0f && e[2] == 0.0f)
                    continue;
                mt.vertex.push_back(static_cast<std::uint32_t>(i));
                mt.offset.push_back(lin * glm::vec3(d[0], d[1], d[2]));
                if (normals) mt.normal.push_back(normalM * glm::vec3(e[0], e[1], e[2]));
            }
            if (!mt.vertex.empty()) mp.morphs.push_back(std::move(mt));
        }
    }
    return mp;
}

} // namespace

bool textureAlphaCutsHoles(const SharedPixels& rgba) { return alphaCutsHoles(rgba); }

namespace {

// cgltf reads accessors without a single bounds check: an element is wherever
// offset + stride * index lands, and an index is whatever number the file
// holds. A file whose index exceeds its vertex count, whose accessor outruns
// its buffer view or whose view outruns its buffer -- by accident or by design
// -- reads (and, for images, decodes) past the end of the heap block; a node
// that is its own ancestor recurses for ever. cgltf_validate checks all of
// that once the buffers are in. Anything that fails it is refused whole.
bool validGltf(cgltf_data* data, const std::string& path) {
    const cgltf_result r = cgltf_validate(data);
    if (r == cgltf_result_success) return true;
    std::fprintf(stderr, "[Fitzel] refusing glTF '%s': it does not validate (cgltf error %d)\n",
                 path.c_str(), static_cast<int>(r));
    return false;
}

} // namespace

ModelData loadGltf(const std::string& path) {
    ModelData out;

    cgltf_options options = gltfOptions();
    cgltf_data*   data    = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) {
        std::fprintf(stderr, "[Fitzel] failed to parse glTF '%s'\n", path.c_str());
        return out;
    }
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success) {
        std::fprintf(stderr, "[Fitzel] failed to load glTF buffers '%s'\n", path.c_str());
        cgltf_free(data);
        return out;
    }
    if (!validGltf(data, path)) {
        cgltf_free(data);
        return out;
    }
    // Directory the model lives in, for resolving external (non-embedded) images.
    GltfImages images;
    images.baseDir = std::filesystem::path(path).parent_path().generic_string();
    predecodeGltfImages(data, images);

    float lo = std::numeric_limits<float>::max();
    float hi = std::numeric_limits<float>::lowest();

    // --- Skeleton + animation clips (skinned models) ---
    // Every skin, not just the first: a character split into body, head and
    // clothes often carries one skin per part, and a joint of the second skin
    // looked up in the first's table landed on joint 0 -- the hair on the hips.
    // A joint node gets one slot, shared by the skins that bind it the same way
    // (same inverse bind matrix); a skin that binds it differently gets a slot
    // of its own, animated by the same tracks.
    std::unordered_map<const cgltf_node*, int>               jointIndex;  // first slot
    std::unordered_map<const cgltf_node*, std::vector<int>>  nodeSlots;   // all slots
    std::unordered_map<const cgltf_skin*, std::vector<int>>  skinSlots;   // per skin
    std::vector<const cgltf_node*>                           slotNode;
    std::vector<const cgltf_skin*>                           slotSkin;
    for (cgltf_size si = 0; si < data->skins_count; ++si) {
        const cgltf_skin* skin = &data->skins[si];
        std::vector<int>& slots = skinSlots[skin];
        slots.assign(skin->joints_count, 0);
        for (cgltf_size j = 0; j < skin->joints_count; ++j) {
            const cgltf_node* jn = skin->joints[j];
            // As many matrices as joints, or the read runs past the accessor;
            // and identity where one cannot be read, never stack garbage.
            glm::mat4 ibm(1.0f);
            if (skin->inverse_bind_matrices && j < skin->inverse_bind_matrices->count) {
                float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                if (cgltf_accessor_read_float(skin->inverse_bind_matrices, j, m, 16))
                    ibm = glm::make_mat4(m);
            }
            int slot = -1;
            for (int cand : nodeSlots[jn]) {
                const glm::mat4& o = out.skeleton[static_cast<std::size_t>(cand)].inverseBind;
                bool same = true;
                for (int c = 0; c < 4 && same; ++c)
                    for (int r = 0; r < 4 && same; ++r)
                        same = std::abs(o[c][r] - ibm[c][r]) <= 1e-5f;
                if (same) { slot = cand; break; }
            }
            if (slot < 0) {
                slot = static_cast<int>(out.skeleton.size());
                out.skeleton.emplace_back();
                slotNode.push_back(jn);
                slotSkin.push_back(skin);
                nodeSlots[jn].push_back(slot);
                jointIndex.emplace(jn, slot);
                SkeletonJoint& sj = out.skeleton.back();
                sj.inverseBind = ibm;
                if (jn->name) sj.name = jn->name;
                if (jn->has_matrix) {
                    glm::vec3 skew; glm::vec4 persp;
                    glm::decompose(glm::make_mat4(jn->matrix), sj.restS, sj.restR,
                                   sj.restT, skew, persp);
                } else {
                    if (jn->has_translation)
                        sj.restT = glm::vec3(jn->translation[0], jn->translation[1], jn->translation[2]);
                    if (jn->has_rotation)
                        sj.restR = glm::quat(jn->rotation[3], jn->rotation[0],
                                             jn->rotation[1], jn->rotation[2]);
                    if (jn->has_scale)
                        sj.restS = glm::vec3(jn->scale[0], jn->scale[1], jn->scale[2]);
                }
            }
            slots[j] = slot;
        }
    }
    // Parents, once every slot exists: the parent node's slot in the same skin
    // if it has one there, else its first slot anywhere; a root joint under a
    // non-joint (an armature) keeps that node's world transform as its base.
    for (std::size_t k = 0; k < out.skeleton.size(); ++k) {
        const cgltf_node* parent = slotNode[k]->parent;
        if (!parent) continue;
        SkeletonJoint& sj = out.skeleton[k];
        const auto pit = nodeSlots.find(parent);
        if (pit != nodeSlots.end() && !pit->second.empty()) {
            sj.parent = pit->second.front();
            for (int cand : pit->second)
                if (slotSkin[static_cast<std::size_t>(cand)] == slotSkin[k]) { sj.parent = cand; break; }
        } else {
            float w[16]; cgltf_node_transform_world(parent, w);
            sj.baseParent = glm::make_mat4(w);
        }
    }
    // Blend-shape channels: one per morph target of every skinned mesh node --
    // glTF weights a node's targets, so two nodes of one mesh are two sets.
    // Named after the mesh's targetNames (Blender's extras) where it has them.
    std::unordered_map<const cgltf_node*, int> morphBase;
    if (!out.skeleton.empty())
        for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
            const cgltf_node& node = data->nodes[ni];
            if (!node.mesh || !node.skin || node.mesh->primitives_count == 0) continue;
            const cgltf_size targets = node.mesh->primitives[0].targets_count;
            if (targets == 0) continue;
            morphBase[&node] = static_cast<int>(out.morphs.size());
            for (cgltf_size t = 0; t < targets; ++t)
                out.morphs.push_back(t < node.mesh->target_names_count && node.mesh->target_names[t]
                                         ? node.mesh->target_names[t]
                                         : std::string(node.name ? node.name : "mesh") + "_" + std::to_string(t));
        }
    if (!out.skeleton.empty()) {
        out.animations.resize(data->animations_count);
        for (cgltf_size a = 0; a < data->animations_count; ++a) {
            const cgltf_animation& anim = data->animations[a];
            AnimationClip& clip = out.animations[a];
            clip.name = anim.name ? anim.name : ("clip " + std::to_string(a));
            clip.tracks.resize(out.skeleton.size());
            for (cgltf_size c = 0; c < anim.channels_count; ++c) {
                const cgltf_animation_channel& ch = anim.channels[c];
                // A mesh node's blend-shape weights: a track per target, the
                // output holding every target's weight key after key.
                if (ch.target_path == cgltf_animation_path_type_weights && ch.sampler && ch.sampler->input &&
                    ch.sampler->output) {
                    const auto mb = morphBase.find(ch.target_node);
                    const cgltf_size n = ch.sampler->input->count;
                    if (mb == morphBase.end() || n == 0) continue;
                    const cgltf_size targets = ch.target_node->mesh->primitives[0].targets_count;
                    const bool cubic = ch.sampler->interpolation == cgltf_interpolation_type_cubic_spline;
                    const cgltf_size per = targets * (cubic ? 3 : 1);
                    if (ch.sampler->output->count < n * per) continue;
                    std::vector<float> times(n), vals(n * per);
                    for (cgltf_size k = 0; k < n; ++k) cgltf_accessor_read_float(ch.sampler->input, k, &times[k], 1);
                    for (cgltf_size k = 0; k < n * per; ++k) cgltf_accessor_read_float(ch.sampler->output, k, &vals[k], 1);
                    if (!std::is_sorted(times.begin(), times.end())) continue;
                    for (cgltf_size t = 0; t < targets; ++t) {
                        MorphTrack mt;
                        mt.channel = mb->second + static_cast<int>(t);
                        mt.times   = times;
                        for (cgltf_size k = 0; k < n; ++k)   // a cubic key's value sits between its tangents
                            mt.values.push_back(vals[k * per + (cubic ? targets + t : t)]);
                        clip.morphs.push_back(std::move(mt));
                    }
                    clip.duration = std::max(clip.duration, times.back());
                    continue;
                }
                auto jit = jointIndex.find(ch.target_node);
                if (jit == jointIndex.end() || !ch.sampler) continue;
                JointTrack& tr = clip.tracks[jit->second];
                const cgltf_animation_sampler* s = ch.sampler;
                if (!s->input || !s->output || s->input->count == 0) continue;
                const cgltf_size n = s->input->count;
                // The interpolation decides what the outputs ARE: one value per
                // key for LINEAR and STEP, three for CUBICSPLINE -- in-tangent,
                // value, out-tangent. Read as plain values, a cubic track came
                // out as its tangents. And there must be that many.
                const bool cubic = s->interpolation == cgltf_interpolation_type_cubic_spline;
                const JointTrack::Interp mode =
                    cubic ? JointTrack::Interp::Cubic
                          : s->interpolation == cgltf_interpolation_type_step ? JointTrack::Interp::Step
                                                                              : JointTrack::Interp::Linear;
                if (s->output->count < (cubic ? 3 * n : n)) continue;
                // Every read checked: a track any of whose keys cannot be read
                // (or whose times are not finite and in order -- the sampler
                // searches them) is dropped whole rather than keyed to zeros.
                const FloatAccess inR(s->input), outR(s->output);
                bool readable = true;
                std::vector<float> times(n);
                for (cgltf_size k = 0; k < n; ++k) {
                    float tt = 0.0f;
                    if (!inR.read(k, &tt, 1) || !std::isfinite(tt) ||
                        (k > 0 && tt < times[k - 1])) { readable = false; break; }
                    times[k] = tt;
                }
                if (!readable) continue;
                auto vec3At = [&](cgltf_size i) {
                    float v[3] = {0, 0, 0};
                    if (!outR.read(i, v, 3)) readable = false;
                    return glm::vec3(v[0], v[1], v[2]);
                };
                auto quatAt = [&](cgltf_size i) {
                    float v[4] = {0, 0, 0, 1};
                    if (!outR.read(i, v, 4)) readable = false;
                    return glm::quat(v[3], v[0], v[1], v[2]);
                };
                const cgltf_size stride = cubic ? 3 : 1, at = cubic ? 1 : 0;
                if (ch.target_path == cgltf_animation_path_type_translation) {
                    tr.tTimes = times; tr.tInterp = mode; tr.tVals.resize(n);
                    for (cgltf_size k = 0; k < n; ++k) tr.tVals[k] = vec3At(k * stride + at);
                    if (cubic) {
                        tr.tIn.resize(n); tr.tOut.resize(n);
                        for (cgltf_size k = 0; k < n; ++k) { tr.tIn[k] = vec3At(3 * k); tr.tOut[k] = vec3At(3 * k + 2); }
                    }
                } else if (ch.target_path == cgltf_animation_path_type_rotation) {
                    tr.rTimes = times; tr.rInterp = mode; tr.rVals.resize(n);
                    for (cgltf_size k = 0; k < n; ++k) tr.rVals[k] = quatAt(k * stride + at);
                    if (cubic) {
                        tr.rIn.resize(n); tr.rOut.resize(n);
                        for (cgltf_size k = 0; k < n; ++k) { tr.rIn[k] = quatAt(3 * k); tr.rOut[k] = quatAt(3 * k + 2); }
                    }
                } else if (ch.target_path == cgltf_animation_path_type_scale) {
                    tr.sTimes = times; tr.sInterp = mode; tr.sVals.resize(n);
                    for (cgltf_size k = 0; k < n; ++k) tr.sVals[k] = vec3At(k * stride + at);
                    if (cubic) {
                        tr.sIn.resize(n); tr.sOut.resize(n);
                        for (cgltf_size k = 0; k < n; ++k) { tr.sIn[k] = vec3At(3 * k); tr.sOut[k] = vec3At(3 * k + 2); }
                    }
                } else {   // weights (morph targets): not animated, but timed
                    clip.duration = std::max(clip.duration, times.back());
                    continue;
                }
                if (!readable) {   // an output key failed: the path stays unkeyed
                    if (ch.target_path == cgltf_animation_path_type_translation) {
                        tr.tTimes.clear(); tr.tVals.clear(); tr.tIn.clear(); tr.tOut.clear();
                    } else if (ch.target_path == cgltf_animation_path_type_rotation) {
                        tr.rTimes.clear(); tr.rVals.clear(); tr.rIn.clear(); tr.rOut.clear();
                    } else {
                        tr.sTimes.clear(); tr.sVals.clear(); tr.sIn.clear(); tr.sOut.clear();
                    }
                    continue;
                }
                clip.duration = std::max(clip.duration, times.back());
            }
            // A node bound by two skins differently has two slots; both move
            // with the node's tracks, which were read into its first.
            for (const auto& [node, slots] : nodeSlots)
                for (std::size_t k = 1; k < slots.size(); ++k)
                    clip.tracks[static_cast<std::size_t>(slots[k])] =
                        clip.tracks[static_cast<std::size_t>(slots[0])];
        }
    }

    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node& node = data->nodes[ni];
        if (!node.mesh) continue;

        const bool skinnedNode = node.skin != nullptr;
        float wm[16];
        cgltf_node_transform_world(&node, wm);
        // Skinned meshes ignore the node transform (joints place them); static
        // meshes bake the node world transform into their vertices.
        const glm::mat4 model = skinnedNode ? glm::mat4(1.0f) : glm::make_mat4(wm);
        const auto slotIt = node.skin ? skinSlots.find(node.skin) : skinSlots.end();
        const auto mbIt = morphBase.find(&node);
        const GltfSkinCtx sk{node.skin,
                             slotIt != skinSlots.end() ? &slotIt->second : nullptr,
                             skinnedNode && !out.skeleton.empty(),
                             mbIt != morphBase.end() ? mbIt->second : -1};

        for (cgltf_size pi = 0; pi < node.mesh->primitives_count; ++pi) {
            ModelPrimitive mp =
                gltfPrimitive(node.mesh->primitives[pi], model, images, sk);
            if (mp.vertexCount() == 0) continue;
            for (int i = 1; i + 6 < static_cast<int>(mp.vertices.size()); i += 8) {
                lo = glm::min(lo, mp.vertices[i]);
                hi = glm::max(hi, mp.vertices[i]);
            }
            out.primitives.push_back(std::move(mp));
        }
    }

    cgltf_free(data);
    if (!out.primitives.empty()) { out.minY = lo; out.maxY = hi; }
    return out;
}

std::vector<ModelNode> loadGltfNodes(const std::string& path) {
    std::vector<ModelNode> out;

    cgltf_options options = gltfOptions();
    cgltf_data*   data    = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) {
        std::fprintf(stderr, "[Fitzel] failed to parse glTF '%s'\n", path.c_str());
        return out;
    }
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success) {
        std::fprintf(stderr, "[Fitzel] failed to load glTF buffers '%s'\n", path.c_str());
        cgltf_free(data);
        return out;
    }
    if (!validGltf(data, path)) {
        cgltf_free(data);
        return out;
    }
    GltfImages images;
    images.baseDir = std::filesystem::path(path).parent_path().generic_string();
    predecodeGltfImages(data, images);

    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node& node = data->nodes[ni];
        if (!node.mesh) continue;

        // Every node bakes its world transform, skinned ones included: this
        // import keeps no skeleton, so nothing else would ever place those
        // vertices. (A rigged model is routed to loadGltf by the caller.)
        float wm[16];
        cgltf_node_transform_world(&node, wm);
        const glm::mat4 world = glm::make_mat4(wm);

        ModelNode mn;
        mn.name = node.name         ? node.name
                  : node.mesh->name ? node.mesh->name
                                    : "part";

        glm::vec3 lo(1e30f), hi(-1e30f);
        for (cgltf_size pi = 0; pi < node.mesh->primitives_count; ++pi) {
            ModelPrimitive mp =
                gltfPrimitive(node.mesh->primitives[pi], world, images, {});
            if (mp.vertexCount() == 0) continue;
            for (int i = 0; i + 7 < static_cast<int>(mp.vertices.size()); i += 8) {
                const glm::vec3 v(mp.vertices[i], mp.vertices[i + 1], mp.vertices[i + 2]);
                lo = glm::min(lo, v);
                hi = glm::max(hi, v);
            }
            mn.data.primitives.push_back(std::move(mp));
        }
        if (mn.data.primitives.empty()) continue;

        // Recentre on this node's own AABB so the part sits at the origin, and
        // report where that origin belongs -- the same contract collectStructuredNode
        // gives the assimp path, so one entity per node lands in the right place.
        const glm::vec3 c = 0.5f * (lo + hi);
        for (ModelPrimitive& p : mn.data.primitives)
            for (int i = 0; i + 7 < static_cast<int>(p.vertices.size()); i += 8) {
                p.vertices[i]     -= c.x;
                p.vertices[i + 1] -= c.y;
                p.vertices[i + 2] -= c.z;
            }
        mn.data.minY = lo.y - c.y;
        mn.data.maxY = hi.y - c.y;
        mn.center    = c;
        out.push_back(std::move(mn));
    }

    cgltf_free(data);
    return out;
}

namespace {

glm::mat4 aiToGlm(const aiMatrix4x4& m) {
    // aiMatrix4x4 is row-major; glm::mat4 columns are the transposed rows.
    return glm::mat4(m.a1, m.b1, m.c1, m.d1,
                     m.a2, m.b2, m.c2, m.d2,
                     m.a3, m.b3, m.c3, m.d3,
                     m.a4, m.b4, m.c4, m.d4);
}

// The assimp loaders' counterpart of GltfImages: each image decoded once per
// load, keyed by where it came from ("*N" for an embedded one, else the file) --
// and the folder sweep the Unity texture matching reads (see unityCandidates).
struct AiImages {
    std::unordered_map<std::string, DecodedImage> decoded;
    bool                                          listed = false;
    std::vector<std::filesystem::path>            candidates;
};

// Decode an assimp EMBEDDED texture (compressed like PNG/JPG, or raw BGRA) into
// an RGBA buffer + dimensions. Thread-safe the way decodeImage is: the caller
// sets stb's flip flag to 0 on its thread.
void decodeAiTexture(const aiTexture* tex, SharedPixels& outPix,
                     int& outW, int& outH) {
    if (!tex) return;
    if (tex->mHeight == 0) {                 // compressed blob of mWidth bytes
        int w = 0, h = 0, ch = 0;
        // Its own statement: see loadTextureFileRGBA.
        unsigned char* px = decodeRGBA(
            reinterpret_cast<const unsigned char*>(tex->pcData), tex->mWidth, w, h, ch);
        storePixels(px, w, h, outPix, outW, outH);
    } else {                                 // raw aiTexel grid (B,G,R,A)
        outW = static_cast<int>(tex->mWidth);
        outH = static_cast<int>(tex->mHeight);
        const std::size_t n = static_cast<std::size_t>(tex->mWidth) * tex->mHeight;
        std::vector<std::uint8_t> px(n * 4);
        for (std::size_t i = 0; i < n; ++i) {
            px[i * 4 + 0] = tex->pcData[i].r;
            px[i * 4 + 1] = tex->pcData[i].g;
            px[i * 4 + 2] = tex->pcData[i].b;
            px[i * 4 + 3] = tex->pcData[i].a;
        }
        outPix = SharedPixels(std::move(px));
    }
}

// Resolve an external texture reference (as stored in the model, often a stale
// absolute path or one with backslashes) to a real file. Tries it as given
// relative to the model, then the bare filename in the model dir, then in every
// sibling and sub directory -- so textures kept in a folder next to the models
// are still found. Empty if nothing matches.
std::string findTextureFile(const std::string& baseDir, const std::string& ref) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string r = ref;
    for (char& c : r) if (c == '\\') c = '/';
    const std::string base = fs::path(r).filename().string();
    if (base.empty()) return {};

    // Existence goes through the VFS: in a packed build the file the model names
    // is an archive entry, and fs::exists would say no to every one of them.
    if (fs::path(r).is_absolute() && vfs::exists(r)) return r;
    fs::path p = fs::path(baseDir) / r;                 // as given, relative
    if (vfs::exists(p.generic_string())) return p.generic_string();
    p = fs::path(baseDir) / base;                       // bare name in model dir
    if (vfs::exists(p.generic_string())) return p.generic_string();
    // Bare name in sibling dirs of the model dir, then in sub dirs of it.
    for (const fs::path& dir : {fs::path(baseDir).parent_path(), fs::path(baseDir)})
        for (const std::string& sub : vfs::listDirs(dir.generic_string())) {
            const fs::path cand = dir / sub / base;
            if (vfs::exists(cand.generic_string())) return cand.generic_string();
        }
    return {};
}

// Load a material's texture of `type` (embedded or an external file resolved via
// findTextureFile) into an RGBA buffer + dimensions.
// Load an external image file into an RGBA buffer + dimensions (empty on fail),
// from `images` when this load already decoded it.
void loadTextureFileRGBA(const std::string& file, AiImages& images,
                         SharedPixels& outPix, int& outW, int& outH) {
    if (file.empty()) return;
    auto it = images.decoded.find(file);
    if (it == images.decoded.end()) {
        stbi_set_flip_vertically_on_load_thread(0);
        int w = 0, h = 0, ch = 0;
        // Load into its own variable first: passing the decode as an argument
        // *alongside* w/h reads w/h before the call populates them (argument
        // evaluation order is unspecified), yielding a 0x0 image on MSVC.
        unsigned char* px = decodeImageFile(file, w, h, ch);
        DecodedImage d;
        storePixels(px, w, h, d.px, d.w, d.h);
        it = images.decoded.emplace(file, std::move(d)).first;
    }
    assignImage(it->second, outPix, outW, outH);
}

// Where a material's `type` texture comes from, as the AiImages key: "*N" for an
// embedded one, else the file it resolves to (see findTextureFile). Empty when
// the material has none, or names a file that cannot be found (warned about when
// `warn`).
std::string aiTextureKey(const aiScene* scene, const aiMaterial* mat, aiTextureType type,
                         const std::string& baseDir, bool warn) {
    aiString texPath;
    if (mat->GetTexture(type, 0, &texPath) != AI_SUCCESS || texPath.length == 0) return {};
    if (texPath.data[0] == '*') { // embedded (*N -> scene->mTextures)
        const int ti = std::atoi(texPath.C_Str() + 1);
        if (ti < 0 || ti >= static_cast<int>(scene->mNumTextures)) return {};
        return texPath.C_Str();
    }
    const std::string file = findTextureFile(baseDir, texPath.C_Str());
    if (file.empty() && warn)
        std::fprintf(stderr, "[Fitzel] model texture not found: '%s' (near %s)\n",
                     texPath.C_Str(), baseDir.c_str());
    return file;
}

void loadAiTexture(const aiScene* scene, const aiMaterial* mat, aiTextureType type,
                   const std::string& baseDir, AiImages& images,
                   SharedPixels& outPix, int& outW, int& outH) {
    const std::string key = aiTextureKey(scene, mat, type, baseDir, true);
    if (key.empty()) return;
    if (key[0] != '*') { loadTextureFileRGBA(key, images, outPix, outW, outH); return; }
    auto it = images.decoded.find(key);
    if (it == images.decoded.end()) {
        DecodedImage d;
        stbi_set_flip_vertically_on_load_thread(0); // see decodeAiTexture
        decodeAiTexture(scene->mTextures[std::atoi(key.c_str() + 1)], d.px, d.w, d.h);
        it = images.decoded.emplace(key, std::move(d)).first;
    }
    assignImage(it->second, outPix, outW, outH);
}

// --- Unity-style external texture matching ---------------------------------
// Unity FBX exports carry no usable texture references (materials live in
// separate .mat files), so assimp finds nothing to load. Purchased assets ship
// the maps as PNG/TGA in a Textures/ folder near the model, named by convention
// like "<set>_<Role>" -- e.g. Rock_01_Albedo, T_Rock_BC, wall_Normal, oak_N.
// We resolve those so the maps map automatically. Matching is token-based (split
// on _ - space .), so prefix mismatches (M_Rock vs T_Rock) and role
// abbreviations (BC/D/N) are handled.

bool isImageExt(std::string e) {
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".tga" ||
           e == ".tif" || e == ".tiff" || e == ".bmp" || e == ".psd";
}

// Lowercase tokens of a name, split on the usual separators.
std::vector<std::string> tokenize(const std::string& s) {
    std::vector<std::string> t; std::string cur;
    for (unsigned char c : s) {
        if (c == '_' || c == '-' || c == ' ' || c == '.' || c == '(' || c == ')') {
            if (!cur.empty()) { t.push_back(cur); cur.clear(); }
        } else cur.push_back(static_cast<char>(std::tolower(c)));
    }
    if (!cur.empty()) t.push_back(cur);
    return t;
}

// Classify a single filename token: 1 = albedo/colour, 2 = normal, 3 = emission
// (_Illum/glow), 4 = some other known map (metallic/roughness/AO/...), 0 = not a
// role word.
int tokenRole(const std::string& t) {
    static const std::unordered_set<std::string> A = {
        "albedo", "albedotransparency", "basecolor", "base", "diffuse", "diff",
        "color", "colour", "col", "alb", "bc", "d", "c", "dif", "basecolour"};
    static const std::unordered_set<std::string> N = {
        "normal", "normals", "normalmap", "normalgl", "normaldx", "nrm", "norm",
        "nor", "n", "nml"};
    static const std::unordered_set<std::string> E = {
        "illum", "illumination", "emission", "emissive", "emissivemap", "emit",
        "glow", "selfillum", "self", "illumin"};
    static const std::unordered_set<std::string> O = {
        "metallic", "metalness", "metal", "metallicsmoothness", "metalsmoothness",
        "smoothness", "roughness", "rough", "specular", "spec", "gloss", "glossiness",
        "height", "displacement", "displace", "disp", "occlusion", "ambientocclusion",
        "ao", "mask", "opacity", "alpha", "transparency",
        "curvature", "cavity", "detail", "subsurface", "sss", "orm", "rma", "packed",
        "ms", "mg", "m", "r", "s", "h", "g"};
    if (A.count(t)) return 1;
    if (N.count(t)) return 2;
    if (E.count(t)) return 3;
    if (O.count(t)) return 4;
    if (t.find("albedo") != std::string::npos || t.find("basecolor") != std::string::npos ||
        t.find("diffuse") != std::string::npos) return 1;
    if (t.find("normal") != std::string::npos) return 2;
    if (t.find("illum") != std::string::npos || t.find("emissi") != std::string::npos) return 3;
    return 0;
}

enum class UnityRole { Albedo, Normal, Emission };

// Gather image files from the folders Unity assets keep textures in, relative to
// the model dir. Falls back to a bounded recursive sweep of the asset root when
// none of the usual folders hold any -- so unconventional layouts still resolve.
std::vector<std::filesystem::path> gatherCandidateImages(const std::string& baseDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path b(baseDir), up = b.parent_path(), up2 = up.parent_path();
    const std::vector<fs::path> dirs = {
        b, b / "Textures", b / "Texture", b / "textures", b / "Tex", b / "Materials",
        b / "Maps", up, up / "Textures", up / "Texture", up / "textures", up / "Tex",
        up / "Materials", up / "Maps", up2 / "Textures", up2 / "Materials",
    };
    std::vector<fs::path> imgs;
    for (const fs::path& d : dirs)
        for (const std::string& f : filesIn(d))
            if (isImageExt(fs::path(f).extension().string())) imgs.emplace_back(f);

    if (imgs.empty() && vfs::packed()) {
        // Packed: the archive knows its whole subtree in one call, so the bounded
        // directory walk below has nothing to walk.
        for (const std::string& f : vfs::listFiles((up.empty() ? b : up).generic_string(),
                                                   true)) {
            if (imgs.size() >= 4000) break;
            if (isImageExt(fs::path(f).extension().string())) imgs.emplace_back(f);
        }
    }
    if (imgs.empty()) { // nothing in the usual places -> sweep the asset root
        std::vector<fs::path> stack{ up.empty() ? b : up };
        int scanned = 0;
        while (!stack.empty() && imgs.size() < 4000 && scanned < 60000) {
            const fs::path d = stack.back(); stack.pop_back();
            std::error_code lec;
            fs::directory_iterator it(d, fs::directory_options::skip_permission_denied, lec), end;
            for (; !lec && it != end; it.increment(lec)) {
                ++scanned;
                std::error_code tec;
                if (it->is_directory(tec)) { stack.push_back(it->path()); continue; }
                if (isImageExt(it->path().extension().string())) imgs.push_back(it->path());
            }
        }
    }
    return imgs;
}

// Pick the `role` map for `matName` (or the model `modelStem`) from a gathered
// image list. CONSERVATIVE: a texture is only assigned when the file's name
// genuinely ties to the material (or, as a fallback, the model) -- so materials
// that have no matching map (e.g. "Glass", "Metal") stay untextured instead of
// grabbing an unrelated atlas. Never crosses roles; empty when nothing ties.
std::string matchUnityTexture(const std::vector<std::filesystem::path>& imgs,
                              const std::string& matName, const std::string& modelStem,
                              UnityRole role) {
    const int wantRole = (role == UnityRole::Albedo) ? 1
                       : (role == UnityRole::Normal) ? 2 : 3;
    static const std::unordered_set<std::string> matPrefix = {
        "m", "mat", "mi", "material", "sm", "sk", "mesh"};
    auto allDigits = [](const std::string& t) {
        for (char c : t) if (!std::isdigit(static_cast<unsigned char>(c))) return false;
        return !t.empty();
    };
    // Material tokens keep numbers -- in atlas kits the material name IS the
    // texture stem ("Wall_Atlas_04_Dif"), so the digit "04" is what distinguishes
    // atlas 04 from 01. Model tokens are the weak fallback and DROP bare numbers
    // and 1-2 char tokens, so a shared "01" between "Dome_Angle_01" and
    // "Wall_Atlas_01" can't texture an unrelated material.
    auto tokenSet = [&](const std::string& s, bool strict) {
        std::unordered_set<std::string> out;
        for (const std::string& t : tokenize(s))
            if (!matPrefix.count(t) && (!strict || (t.size() >= 3 && !allDigits(t))))
                out.insert(t);
        return out;
    };
    const std::unordered_set<std::string> matToks = tokenSet(matName, false);
    const std::unordered_set<std::string> modToks = tokenSet(modelStem, true);

    std::string bestNamed, bestAtlas;
    int scNamed = -1;
    for (const std::filesystem::path& f : imgs) {
        const std::vector<std::string> toks = tokenize(f.stem().string());
        if (toks.empty()) continue;
        // The file's role is its right-most token that names a map role.
        int fileRole = 0, roleFromEnd = -1;
        for (int i = static_cast<int>(toks.size()) - 1; i >= 0; --i)
            if (int r = tokenRole(toks[i])) {
                fileRole = r; roleFromEnd = static_cast<int>(toks.size()) - 1 - i; break;
            }
        // Shared-token counts. Material overlap dominates; model overlap is a weak
        // tie-breaker; a trailing role token (…_Dif) beats a variant (…_Dif_02).
        int matO = 0, modO = 0;
        const std::unordered_set<std::string> uniq(toks.begin(), toks.end());
        for (const std::string& t : uniq) {
            if (matToks.count(t)) ++matO;
            if (modToks.count(t)) ++modO;
        }
        if (matO == 0 && modO == 0) continue; // no real tie -> not this material's map
        if (fileRole == wantRole) {
            const int score = matO * 100 + modO * 10 + (roleFromEnd == 0 ? 3 : 0);
            if (score > scNamed) { scNamed = score; bestNamed = f.generic_string(); }
        } else if (fileRole == 0 && wantRole == 1 && bestAtlas.empty()) {
            bestAtlas = f.generic_string(); // albedo atlas, no role suffix, name-tied
        }
    }
    return !bestNamed.empty() ? bestNamed : bestAtlas;
}

// The images the Unity matching chooses from, gathered once per load. It used to
// be once per mesh and role -- three folder sweeps for every part, and when the
// usual folders hold no images, three recursive walks of the asset root: the same
// cx5.fbx took 1.9, 3.2 or 4.3 s depending on which project folder it sat in.
const std::vector<std::filesystem::path>& unityCandidates(AiImages& images,
                                                          const std::string& baseDir) {
    if (!images.listed) {
        images.candidates = gatherCandidateImages(baseDir);
        images.listed     = true;
    }
    return images.candidates;
}

// The assimp counterpart of predecodeGltfImages: every map the meshes of this
// load will ask for, decoded up front and in parallel into `images`. The choice
// per material mirrors aiMeshToPrimitive -- DIFFUSE else BASE_COLOR, NORMALS else
// HEIGHT, the Unity-named files where the material names nothing -- and anything
// it does not foresee still decodes on first use.
void predecodeAiImages(const aiScene* scene, const std::string& baseDir,
                       const std::string& modelStem, AiImages& images) {
    std::vector<std::string>        keys;
    std::unordered_set<std::string> seen;
    auto want = [&](const std::string& k) {
        if (!k.empty() && seen.insert(k).second) keys.push_back(k);
    };
    std::unordered_set<unsigned> mats;
    for (unsigned i = 0; i < scene->mNumMeshes; ++i) {
        const aiMesh* mesh = scene->mMeshes[i];
        if (!mesh || mesh->mNumFaces == 0 || mesh->mMaterialIndex >= scene->mNumMaterials)
            continue;
        if (!mats.insert(mesh->mMaterialIndex).second) continue;
        const aiMaterial* mat = scene->mMaterials[mesh->mMaterialIndex];
        aiString nm;
        const std::string matName =
            mat->Get(AI_MATKEY_NAME, nm) == AI_SUCCESS ? nm.C_Str() : "";
        std::string color = aiTextureKey(scene, mat, aiTextureType_DIFFUSE, baseDir, false);
        if (color.empty())
            color = aiTextureKey(scene, mat, aiTextureType_BASE_COLOR, baseDir, false);
        std::string normal = aiTextureKey(scene, mat, aiTextureType_NORMALS, baseDir, false);
        if (normal.empty())
            normal = aiTextureKey(scene, mat, aiTextureType_HEIGHT, baseDir, false);
        const auto& cand = unityCandidates(images, baseDir);
        if (color.empty())
            color = matchUnityTexture(cand, matName, modelStem, UnityRole::Albedo);
        if (normal.empty())
            normal = matchUnityTexture(cand, matName, modelStem, UnityRole::Normal);
        want(color);
        want(normal);
        want(matchUnityTexture(cand, matName, modelStem, UnityRole::Emission));
    }
    if (keys.size() < 2) return; // nothing to overlap: decoded inline on first use

    struct Job {
        std::string  key;
        std::size_t  bytes = 0;
        DecodedImage out;
    };
    std::vector<Job> jobs;
    jobs.reserve(keys.size());
    for (std::string& k : keys) {
        Job j;
        std::error_code ec;
        if (k[0] == '*') {
            const aiTexture* t = scene->mTextures[std::atoi(k.c_str() + 1)];
            j.bytes = t->mHeight == 0 ? t->mWidth
                                      : static_cast<std::size_t>(t->mWidth) * t->mHeight * 4;
        } else {
            // Only an ordering hint: an archive entry (packed build) sorts last.
            const auto sz = std::filesystem::file_size(k, ec);
            j.bytes = ec ? 0 : static_cast<std::size_t>(sz);
        }
        j.key = std::move(k);
        jobs.push_back(std::move(j));
    }
    // Biggest first (see predecodeGltfImages).
    std::sort(jobs.begin(), jobs.end(),
              [](const Job& a, const Job& b) { return a.bytes > b.bytes; });
    decodeInParallel(jobs.size(), [&](std::size_t i) {
        Job& j = jobs[i];
        if (j.key[0] == '*') {
            decodeAiTexture(scene->mTextures[std::atoi(j.key.c_str() + 1)],
                            j.out.px, j.out.w, j.out.h);
            return;
        }
        int w = 0, h = 0, ch = 0;
        unsigned char* px = decodeImageFile(j.key, w, h, ch); // see loadTextureFileRGBA
        storePixels(px, w, h, j.out.px, j.out.w, j.out.h);
    });
    for (Job& j : jobs) images.decoded.emplace(j.key, std::move(j.out));
}

// Walk the node tree, baking each node's world transform into its meshes so the
// output matches loadGltf (de-indexed 8-float verts, one primitive per mesh).
// Convert one assimp mesh into a de-indexed ModelPrimitive, baking `world` into
// the positions/normals (matching loadGltf's static output). `modelStem` is the
// source file's name (no ext), used as a fallback key for Unity texture matching.
// `srcSkin`, when given, is the mesh's per-vertex binding (indexed like
// mesh->mVertices); it is de-indexed alongside the vertices. `world` is baked in
// either way -- see loadSkinnedModel for why a skinned mesh wants that too.
// `images` is the load's decode cache, shared by every mesh of the file.
ModelPrimitive aiMeshToPrimitive(const aiScene* scene, const aiMesh* mesh,
                                 const glm::mat4& world, const std::string& baseDir,
                                 const std::string& modelStem, bool flipV,
                                 AiImages& images,
                                 const std::vector<VertexSkin>* srcSkin = nullptr) {
    const glm::mat3 normalM = glm::mat3(glm::transpose(glm::inverse(world)));
    ModelPrimitive mp;
    if (mesh->mMaterialIndex < scene->mNumMaterials) {
        const aiMaterial* mat = scene->mMaterials[mesh->mMaterialIndex];
        aiString nm;
        if (mat->Get(AI_MATKEY_NAME, nm) == AI_SUCCESS) mp.materialName = nm.C_Str();
        aiColor4D col;
        if (mat->Get(AI_MATKEY_COLOR_DIFFUSE, col) == AI_SUCCESS) {
            mp.baseColor[0] = col.r; mp.baseColor[1] = col.g;
            mp.baseColor[2] = col.b; mp.baseColor[3] = col.a;
        }
        float opacity = 1.0f;
        if (mat->Get(AI_MATKEY_OPACITY, opacity) == AI_SUCCESS && opacity < 0.999f)
            mp.alphaCutout = true;
        // Base colour (embedded or external file next to the model).
        loadAiTexture(scene, mat, aiTextureType_DIFFUSE, baseDir, images,
                      mp.texPixels, mp.texWidth, mp.texHeight);
        if (mp.texPixels.empty()) // some FBX put the colour map under BASE_COLOR
            loadAiTexture(scene, mat, aiTextureType_BASE_COLOR, baseDir, images,
                          mp.texPixels, mp.texWidth, mp.texHeight);
        // Normal map (FBX often uses HEIGHT/bump for it).
        loadAiTexture(scene, mat, aiTextureType_NORMALS, baseDir, images,
                      mp.normalPixels, mp.normalWidth, mp.normalHeight);
        if (mp.normalPixels.empty())
            loadAiTexture(scene, mat, aiTextureType_HEIGHT, baseDir, images,
                          mp.normalPixels, mp.normalWidth, mp.normalHeight);
        // Unity/PBR fallback: no (resolvable) texture in the FBX -> look for maps
        // shipped alongside it under Unity naming conventions.
        if (mp.texPixels.empty())
            loadTextureFileRGBA(matchUnityTexture(unityCandidates(images, baseDir),
                                                  mp.materialName, modelStem,
                                                  UnityRole::Albedo),
                                images, mp.texPixels, mp.texWidth, mp.texHeight);
        if (mp.normalPixels.empty())
            loadTextureFileRGBA(matchUnityTexture(unityCandidates(images, baseDir),
                                                  mp.materialName, modelStem,
                                                  UnityRole::Normal),
                                images, mp.normalPixels, mp.normalWidth, mp.normalHeight);
        // Emission (_Illum) map, if the pack ships one for this material.
        loadTextureFileRGBA(matchUnityTexture(unityCandidates(images, baseDir),
                                              mp.materialName, modelStem,
                                              UnityRole::Emission),
                            images, mp.emissionPixels, mp.emissionWidth,
                            mp.emissionHeight);
        // The same last word the glTF path gives the pixels: an FBX/OBJ material
        // with full opacity and a cut-out leaf map is the same tree, exported by
        // a different tool. alphaCutsHoles is what keeps a Unity albedo whose
        // alpha carries SMOOTHNESS out of this.
        if (!mp.alphaCutout && alphaCutsHoles(mp.texPixels)) mp.alphaCutout = true;
    }
    const bool hasN  = mesh->HasNormals();
    const bool hasUV = mesh->HasTextureCoords(0);
    mp.vertices.reserve(static_cast<std::size_t>(mesh->mNumFaces) * 3 * 8);
    if (srcSkin) mp.skin.reserve(static_cast<std::size_t>(mesh->mNumFaces) * 3);
    for (unsigned f = 0; f < mesh->mNumFaces; ++f) {
        const aiFace& face = mesh->mFaces[f];
        if (face.mNumIndices != 3) continue; // triangulated on import
        for (int k = 0; k < 3; ++k) {
            const unsigned idx = face.mIndices[k];
            if (srcSkin && idx < srcSkin->size()) mp.skin.push_back((*srcSkin)[idx]);
            const aiVector3D& P = mesh->mVertices[idx];
            const glm::vec3 wp = glm::vec3(world * glm::vec4(P.x, P.y, P.z, 1.0f));
            glm::vec3 wn(0.0f, 1.0f, 0.0f);
            if (hasN) {
                const aiVector3D& N = mesh->mNormals[idx];
                wn = glm::normalize(normalM * glm::vec3(N.x, N.y, N.z));
            }
            float u = 0.0f, v = 0.0f;
            if (hasUV) {
                const aiVector3D& T = mesh->mTextureCoords[0][idx];
                // FBX/Collada often author UVs with a bottom-left origin while the
                // glTF path (and our texture upload) use top-left, so V usually
                // needs flipping. But it varies per exporter/pack -> `flipV`.
                u = T.x; v = flipV ? 1.0f - T.y : T.y;
            }
            mp.vertices.insert(mp.vertices.end(),
                {wp.x, wp.y, wp.z, wn.x, wn.y, wn.z, u, v});
        }
    }
    return mp;
}

void collectColladaNode(const aiScene* scene, const aiNode* node,
                        const glm::mat4& parent, const std::string& baseDir,
                        const std::string& modelStem, bool flipV, AiImages& images,
                        ModelData& out, float& lo, float& hi) {
    const glm::mat4 world = parent * aiToGlm(node->mTransformation);
    for (unsigned mi = 0; mi < node->mNumMeshes; ++mi) {
        const aiMesh* mesh = scene->mMeshes[node->mMeshes[mi]];
        if (!mesh || mesh->mNumFaces == 0) continue;
        ModelPrimitive mp = aiMeshToPrimitive(scene, mesh, world, baseDir, modelStem,
                                              flipV, images);
        for (int i = 0; i + 7 < static_cast<int>(mp.vertices.size()); i += 8) {
            lo = glm::min(lo, mp.vertices[i + 1]);
            hi = glm::max(hi, mp.vertices[i + 1]);
        }
        if (mp.vertexCount() > 0) out.primitives.push_back(std::move(mp));
    }
    for (unsigned c = 0; c < node->mNumChildren; ++c)
        collectColladaNode(scene, node->mChildren[c], world, baseDir, modelStem, flipV,
                           images, out, lo, hi);
}

// --- Rig extraction (assimp -> SkeletonJoint / VertexSkin / AnimationClip) ---

// The skeleton plus the node->joint lookup used to resolve bones and animation
// channels back to it.
struct Rig {
    std::vector<SkeletonJoint>             joints;
    std::unordered_map<const aiNode*, int> index;
};

// Build the skeleton from every node that is a bone of some mesh, plus every
// ancestor up to the scene root. The ancestors matter twice over: they complete
// the transform chain (assimp's bone offset matrix is the inverse of the *whole*
// chain's bind transform, so a missing link silently misplaces the joint), and an
// exporter often animates an in-between node -- a hip pivot, an armature, the
// root's own unit-scale transform -- that is not itself a bone.
Rig buildRig(const aiScene* scene) {
    Rig rig;
    std::unordered_set<const aiNode*> needed;
    for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
        const aiMesh* mesh = scene->mMeshes[m];
        for (unsigned b = 0; b < mesh->mNumBones; ++b) {
            const aiNode* n = scene->mRootNode->FindNode(mesh->mBones[b]->mName);
            // Walk to the root; stop at the first node already marked, since
            // everything above it was marked by whoever put it there.
            for (; n; n = n->mParent)
                if (!needed.insert(n).second) break;
        }
    }
    if (needed.empty()) return rig;

    // Pre-order, so a joint's parent always has the lower index. Only marked nodes
    // are visited, and a marked node's parent is marked by construction.
    std::function<void(const aiNode*, int)> walk = [&](const aiNode* n, int parent) {
        if (!needed.count(n)) return;
        const int me = static_cast<int>(rig.joints.size());
        rig.index[n] = me;
        rig.joints.emplace_back();
        SkeletonJoint& sj = rig.joints[me];
        sj.name   = n->mName.C_Str();
        sj.parent = parent;
        // The node's own transform is the pose the joint sits in when no channel
        // drives it -- exactly what restT/R/S mean to sampleSkeleton.
        glm::vec3 skew; glm::vec4 persp;
        glm::decompose(aiToGlm(n->mTransformation), sj.restS, sj.restR, sj.restT,
                       skew, persp);
        for (unsigned c = 0; c < n->mNumChildren; ++c) walk(n->mChildren[c], me);
    };
    walk(scene->mRootNode, -1);

    // inverseBind comes from the bones themselves. A pure in-between node skins
    // nothing, so its identity default is never sampled -- it only passes its
    // transform down the chain.
    for (unsigned m = 0; m < scene->mNumMeshes; ++m) {
        const aiMesh* mesh = scene->mMeshes[m];
        for (unsigned b = 0; b < mesh->mNumBones; ++b) {
            const aiBone* bone = mesh->mBones[b];
            const auto it = rig.index.find(scene->mRootNode->FindNode(bone->mName));
            if (it != rig.index.end())
                rig.joints[it->second].inverseBind = aiToGlm(bone->mOffsetMatrix);
        }
    }
    return rig;
}

// One mesh's per-vertex bindings, keyed like mesh->mVertices.
std::vector<VertexSkin> buildMeshSkin(const aiScene* scene, const aiMesh* mesh,
                                      const Rig& rig) {
    std::vector<VertexSkin> vs(mesh->mNumVertices);
    std::vector<int> used(mesh->mNumVertices, 0);
    for (unsigned b = 0; b < mesh->mNumBones; ++b) {
        const aiBone* bone = mesh->mBones[b];
        const auto it = rig.index.find(scene->mRootNode->FindNode(bone->mName));
        if (it == rig.index.end()) continue;
        for (unsigned w = 0; w < bone->mNumWeights; ++w) {
            const aiVertexWeight& vw = bone->mWeights[w];
            if (vw.mVertexId >= mesh->mNumVertices || vw.mWeight <= 0.0f) continue;
            VertexSkin& s = vs[vw.mVertexId];
            int& n = used[vw.mVertexId];
            if (n < 4) {
                s.joints[n] = it->second; s.weights[n] = vw.mWeight; ++n;
            } else {
                // Past four influences keep the strongest: dropping the largest
                // weight instead would visibly tear the mesh.
                int weakest = 0;
                for (int k = 1; k < 4; ++k)
                    if (s.weights[k] < s.weights[weakest]) weakest = k;
                if (vw.mWeight > s.weights[weakest]) {
                    s.joints[weakest]  = it->second;
                    s.weights[weakest] = vw.mWeight;
                }
            }
        }
    }
    // Renormalise: dropping the fifth-and-beyond influences leaves the sum short,
    // which would shrink those vertices toward the origin.
    for (VertexSkin& s : vs) {
        const float sum = s.weights[0] + s.weights[1] + s.weights[2] + s.weights[3];
        if (sum > 1e-6f)
            for (float& w : s.weights) w /= sum;
    }
    return vs;
}

// Every animation in the scene, with the channels resolved onto rig joints.
void collectAnimations(const aiScene* scene, const Rig& rig, ModelData& out) {
    for (unsigned a = 0; a < scene->mNumAnimations; ++a) {
        const aiAnimation* an = scene->mAnimations[a];
        // assimp keys are in ticks. mTicksPerSecond is 0 when the file omits it;
        // 25 is assimp's own documented fallback.
        const double tps = an->mTicksPerSecond > 1e-6 ? an->mTicksPerSecond : 25.0;
        AnimationClip clip;
        clip.name = an->mName.length ? an->mName.C_Str()
                                     : ("clip " + std::to_string(a));
        clip.duration = static_cast<float>(an->mDuration / tps);
        clip.tracks.resize(rig.joints.size());
        for (unsigned c = 0; c < an->mNumChannels; ++c) {
            const aiNodeAnim* ch = an->mChannels[c];
            const aiNode* n = scene->mRootNode->FindNode(ch->mNodeName);
            const auto it = n ? rig.index.find(n) : rig.index.end();
            if (it == rig.index.end()) continue; // a channel on something we don't skin
            JointTrack& tr = clip.tracks[it->second];

            tr.tTimes.resize(ch->mNumPositionKeys);
            tr.tVals.resize(ch->mNumPositionKeys);
            for (unsigned k = 0; k < ch->mNumPositionKeys; ++k) {
                tr.tTimes[k] = static_cast<float>(ch->mPositionKeys[k].mTime / tps);
                const aiVector3D& v = ch->mPositionKeys[k].mValue;
                tr.tVals[k] = glm::vec3(v.x, v.y, v.z);
            }
            tr.rTimes.resize(ch->mNumRotationKeys);
            tr.rVals.resize(ch->mNumRotationKeys);
            for (unsigned k = 0; k < ch->mNumRotationKeys; ++k) {
                tr.rTimes[k] = static_cast<float>(ch->mRotationKeys[k].mTime / tps);
                const aiQuaternion& q = ch->mRotationKeys[k].mValue;
                tr.rVals[k] = glm::quat(q.w, q.x, q.y, q.z);
            }
            tr.sTimes.resize(ch->mNumScalingKeys);
            tr.sVals.resize(ch->mNumScalingKeys);
            for (unsigned k = 0; k < ch->mNumScalingKeys; ++k) {
                tr.sTimes[k] = static_cast<float>(ch->mScalingKeys[k].mTime / tps);
                const aiVector3D& v = ch->mScalingKeys[k].mValue;
                tr.sVals[k] = glm::vec3(v.x, v.y, v.z);
            }
        }
        if (clip.duration > 0.0f) out.animations.push_back(std::move(clip));
    }
}

// Flat walk for a rigged model: like collectColladaNode, but skinned meshes also
// carry their per-vertex bindings out.
void collectSkinnedNode(const aiScene* scene, const aiNode* node,
                        const glm::mat4& parent, const std::string& baseDir,
                        const std::string& modelStem, bool flipV, const Rig& rig,
                        AiImages& images, ModelData& out, float& lo, float& hi) {
    const glm::mat4 world = parent * aiToGlm(node->mTransformation);
    for (unsigned mi = 0; mi < node->mNumMeshes; ++mi) {
        const aiMesh* mesh = scene->mMeshes[node->mMeshes[mi]];
        if (!mesh || mesh->mNumFaces == 0) continue;
        const bool skinned = mesh->mNumBones > 0 && !rig.joints.empty();
        std::vector<VertexSkin> vs;
        if (skinned) vs = buildMeshSkin(scene, mesh, rig);
        ModelPrimitive mp = aiMeshToPrimitive(scene, mesh, world, baseDir, modelStem,
                                              flipV, images, skinned ? &vs : nullptr);
        for (int i = 0; i + 7 < static_cast<int>(mp.vertices.size()); i += 8) {
            lo = glm::min(lo, mp.vertices[i + 1]);
            hi = glm::max(hi, mp.vertices[i + 1]);
        }
        if (mp.vertexCount() > 0) out.primitives.push_back(std::move(mp));
    }
    for (unsigned c = 0; c < node->mNumChildren; ++c)
        collectSkinnedNode(scene, node->mChildren[c], world, baseDir, modelStem,
                           flipV, rig, images, out, lo, hi);
}

// Structure-preserving walk: one ModelNode per mesh-bearing node, its meshes
// world-baked then recentred on their combined AABB (so each sits at the origin;
// `center` is where that origin belongs in model space).
void collectStructuredNode(const aiScene* scene, const aiNode* node,
                           const glm::mat4& parent, const std::string& baseDir,
                           const std::string& modelStem, bool flipV,
                           AiImages& images, std::vector<ModelNode>& out) {
    const glm::mat4 world = parent * aiToGlm(node->mTransformation);
    if (node->mNumMeshes > 0) {
        ModelNode mn;
        mn.name = node->mName.length ? node->mName.C_Str() : "part";
        glm::vec3 lo(1e30f), hi(-1e30f);
        for (unsigned mi = 0; mi < node->mNumMeshes; ++mi) {
            const aiMesh* mesh = scene->mMeshes[node->mMeshes[mi]];
            if (!mesh || mesh->mNumFaces == 0) continue;
            ModelPrimitive mp = aiMeshToPrimitive(scene, mesh, world, baseDir, modelStem,
                                                  flipV, images);
            if (mp.vertexCount() == 0) continue;
            for (int i = 0; i + 7 < static_cast<int>(mp.vertices.size()); i += 8) {
                lo = glm::min(lo, glm::vec3(mp.vertices[i], mp.vertices[i+1], mp.vertices[i+2]));
                hi = glm::max(hi, glm::vec3(mp.vertices[i], mp.vertices[i+1], mp.vertices[i+2]));
            }
            mn.data.primitives.push_back(std::move(mp));
        }
        if (!mn.data.primitives.empty()) {
            const glm::vec3 c = 0.5f * (lo + hi);
            for (ModelPrimitive& p : mn.data.primitives)
                for (int i = 0; i + 7 < static_cast<int>(p.vertices.size()); i += 8) {
                    p.vertices[i]     -= c.x;
                    p.vertices[i + 1] -= c.y;
                    p.vertices[i + 2] -= c.z;
                }
            mn.data.minY = lo.y - c.y;
            mn.data.maxY = hi.y - c.y;
            mn.center = c;
            out.push_back(std::move(mn));
        }
    }
    for (unsigned c = 0; c < node->mNumChildren; ++c)
        collectStructuredNode(scene, node->mChildren[c], world, baseDir, modelStem, flipV,
                              images, out);
}

// True for the two glTF spellings. Those always take the cgltf path: assimp is
// built without its glTF importer, and even with it the textures a GLB keeps
// inside itself would not survive the trip.
bool isGltfPath(const std::string& path) {
    std::string e = std::filesystem::path(path).extension().string();
    for (char& c : e)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ".glb" || e == ".gltf";
}

} // namespace

ModelData loadCollada(const std::string& path, bool flipV) {
    ModelData out;
    Assimp::Importer imp;
    useVfs(imp);
    const aiScene* scene = imp.ReadFile(
        path, aiProcess_Triangulate | aiProcess_GenSmoothNormals |
              aiProcess_JoinIdenticalVertices | aiProcess_ImproveCacheLocality);
    if (!scene || !scene->mRootNode ||
        (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE)) {
        std::fprintf(stderr, "[Fitzel] failed to load Collada '%s': %s\n",
                     path.c_str(), imp.GetErrorString());
        return out;
    }

    const std::string baseDir =
        std::filesystem::path(path).parent_path().generic_string();
    const std::string stem = std::filesystem::path(path).stem().string();
    float lo = std::numeric_limits<float>::max();
    float hi = std::numeric_limits<float>::lowest();
    AiImages images;
    predecodeAiImages(scene, baseDir, stem, images);
    collectColladaNode(scene, scene->mRootNode, glm::mat4(1.0f), baseDir, stem,
                       flipV, images, out, lo, hi);
    if (!out.primitives.empty()) { out.minY = lo; out.maxY = hi; }
    return out;
}

ModelData loadSkinnedModel(const std::string& path, bool flipV) {
    ModelData out;
    Assimp::Importer imp;
    useVfs(imp);
    // Collapse FBX pivots. Left on (assimp's default), every node is split into a
    // "<name>_$AssimpFbx$_PreRotation / _Rotation / _Translation / ..." chain, with
    // the exporter's axis conversion sitting on one synthetic node while the clip's
    // channels address another. The two then fight: measured on a Reallusion
    // character, its T-pose stack stood up but the walk -- whose extra channel
    // drives the node right under the pre-rotation -- laid it on its back. Off,
    // each joint is one node whose transform and animation already agree.
    imp.SetPropertyBool(AI_CONFIG_IMPORT_FBX_PRESERVE_PIVOTS, false);
    const aiScene* scene = imp.ReadFile(
        path, aiProcess_Triangulate | aiProcess_GenSmoothNormals |
              aiProcess_JoinIdenticalVertices | aiProcess_ImproveCacheLocality |
              aiProcess_LimitBoneWeights); // skinPrimitive blends four at most
    if (!scene || !scene->mRootNode ||
        (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE)) {
        std::fprintf(stderr, "[Fitzel] failed to load model '%s': %s\n",
                     path.c_str(), imp.GetErrorString());
        return out;
    }

    const std::string baseDir =
        std::filesystem::path(path).parent_path().generic_string();
    const std::string stem = std::filesystem::path(path).stem().string();

    // Skinning here runs in world space: the vertices are baked through their
    // node's bind transform (as the static path does), and the palette then moves
    // them relative to that bind pose. That is what assimp's bone offset matrix
    // wants -- measured on a Reallusion FBX it is inverse(bone's world bind
    // transform) alone, and does *not* fold in the mesh node's transform the way
    // the docs' "mesh space to bone space" reading suggests. Leave the vertices in
    // mesh space and the palette resolves to identity at rest, which drops the
    // exporter's axis conversion on the floor: the character renders lying down.
    const Rig rig = buildRig(scene);
    if (!rig.joints.empty()) {
        out.skeleton = rig.joints;
        collectAnimations(scene, rig, out);
    }
    // Bones but no clips: the model can only ever stand in its bind pose, and
    // skinning it every frame to do that is waste. Fall through to the static path,
    // which bakes the node transforms in and renders it exactly as before.
    const bool skinned = !out.skeleton.empty() && !out.animations.empty();
    if (!skinned) { out.skeleton.clear(); out.animations.clear(); }

    float lo = std::numeric_limits<float>::max();
    float hi = std::numeric_limits<float>::lowest();
    AiImages images;
    predecodeAiImages(scene, baseDir, stem, images);
    if (skinned)
        collectSkinnedNode(scene, scene->mRootNode, glm::mat4(1.0f), baseDir, stem,
                           flipV, rig, images, out, lo, hi);
    else
        collectColladaNode(scene, scene->mRootNode, glm::mat4(1.0f), baseDir, stem,
                           flipV, images, out, lo, hi);
    if (!out.primitives.empty()) { out.minY = lo; out.maxY = hi; }
    return out;
}

std::vector<ModelNode> loadModelNodes(const std::string& path, bool flipV) {
    // glTF carries both its structure and its textures, and cgltf reads them; the
    // assimp path below cannot. `flipV` is not offered there because glTF fixes
    // the UV origin at top-left like our upload -- the toggle exists only for the
    // FBX/DAE exporters that disagree about it.
    if (isGltfPath(path)) return loadGltfNodes(path);
    // USD has its own reader (Usd.hpp); its UV origin is fixed like glTF's.
    if (isUsdPath(path)) return loadUsdNodes(path);

    std::vector<ModelNode> out;
    Assimp::Importer imp;
    useVfs(imp);
    const aiScene* scene = imp.ReadFile(
        path, aiProcess_Triangulate | aiProcess_GenSmoothNormals |
              aiProcess_JoinIdenticalVertices | aiProcess_ImproveCacheLocality);
    if (!scene || !scene->mRootNode ||
        (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE)) {
        std::fprintf(stderr, "[Fitzel] failed to load model '%s': %s\n",
                     path.c_str(), imp.GetErrorString());
        return out;
    }
    const std::string baseDir =
        std::filesystem::path(path).parent_path().generic_string();
    const std::string stem = std::filesystem::path(path).stem().string();
    AiImages images;
    predecodeAiImages(scene, baseDir, stem, images);
    collectStructuredNode(scene, scene->mRootNode, glm::mat4(1.0f), baseDir, stem, flipV,
                          images, out);
    return out;
}

std::vector<UnityTexMatch> previewUnityTextures(const std::string& path) {
    std::vector<UnityTexMatch> out;
    Assimp::Importer imp;
    useVfs(imp);
    const aiScene* scene = imp.ReadFile(path, aiProcess_Triangulate);
    if (!scene) {
        std::fprintf(stderr, "[Fitzel] Unity preview: cannot read '%s': %s\n",
                     path.c_str(), imp.GetErrorString());
        return out;
    }
    const std::string baseDir =
        std::filesystem::path(path).parent_path().generic_string();
    const std::string stem = std::filesystem::path(path).stem().string();
    const std::vector<std::filesystem::path> imgs = gatherCandidateImages(baseDir);
    for (unsigned i = 0; i < scene->mNumMaterials; ++i) {
        aiString nm;
        scene->mMaterials[i]->Get(AI_MATKEY_NAME, nm);
        UnityTexMatch m;
        m.material = nm.length ? nm.C_Str() : ("material " + std::to_string(i));
        m.albedo   = matchUnityTexture(imgs, m.material, stem, UnityRole::Albedo);
        m.normal   = matchUnityTexture(imgs, m.material, stem, UnityRole::Normal);
        m.emission = matchUnityTexture(imgs, m.material, stem, UnityRole::Emission);
        out.push_back(std::move(m));
    }
    return out;
}

std::vector<std::string> nearbyTextureFiles(const std::string& path) {
    const std::string baseDir =
        std::filesystem::path(path).parent_path().generic_string();
    std::vector<std::string> names;
    for (const std::filesystem::path& p : gatherCandidateImages(baseDir))
        names.push_back(p.filename().string());
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

namespace {

using Interp = JointTrack::Interp;

// The key at or before t and how far toward the next one it is. Callers have
// handled t outside the keys.
void bracket(const std::vector<float>& times, float t, std::size_t& i, float& f, float& span) {
    // Binary search (the times are sorted -- the loader drops tracks whose are
    // not): the first key at or past t, from the second on, and the one before
    // it. A linear walk cost a long clip's whole key list per joint per frame.
    const auto k = std::lower_bound(times.begin() + 1, times.end(), t);
    i = std::min(static_cast<std::size_t>(k - times.begin()) - 1, times.size() - 2);
    span = times[i + 1] - times[i];
    f = span > 1e-8f ? (t - times[i]) / span : 0.0f;
}

// glTF's cubic spline (Hermite): the values at the keys, the out-tangent of
// the one and the in-tangent of the next, scaled by the time between them.
template <typename T>
T hermite(const T& v0, const T& out0, const T& v1, const T& in1, float f, float span) {
    const float f2 = f * f, f3 = f2 * f;
    return v0 * (2.0f * f3 - 3.0f * f2 + 1.0f) + out0 * (span * (f3 - 2.0f * f2 + f)) +
           v1 * (-2.0f * f3 + 3.0f * f2) + in1 * (span * (f3 - f2));
}

glm::vec3 sampleVec3(const std::vector<float>& times, const std::vector<glm::vec3>& vals,
                     float t, Interp mode = Interp::Linear,
                     const std::vector<glm::vec3>* in = nullptr,
                     const std::vector<glm::vec3>* out = nullptr) {
    if (t <= times.front()) return vals.front();
    if (t >= times.back())  return vals.back();
    std::size_t i; float f, span;
    bracket(times, t, i, f, span);
    if (mode == Interp::Step) return vals[i];
    if (mode == Interp::Cubic && in && out && in->size() == vals.size() && out->size() == vals.size())
        return hermite(vals[i], (*out)[i], vals[i + 1], (*in)[i + 1], f, span);
    return glm::mix(vals[i], vals[i + 1], f);
}

glm::quat sampleQuat(const std::vector<float>& times, const std::vector<glm::quat>& vals,
                     float t, Interp mode = Interp::Linear,
                     const std::vector<glm::quat>* in = nullptr,
                     const std::vector<glm::quat>* out = nullptr) {
    if (t <= times.front()) return vals.front();
    if (t >= times.back())  return vals.back();
    std::size_t i; float f, span;
    bracket(times, t, i, f, span);
    if (mode == Interp::Step) return vals[i];
    if (mode == Interp::Cubic && in && out && in->size() == vals.size() && out->size() == vals.size()) {
        // Hermite on the components, as the glTF spec has it, then back to a
        // unit rotation.
        const glm::quat q = hermite(vals[i], (*out)[i], vals[i + 1], (*in)[i + 1], f, span);
        const float l = glm::length(q);
        return l > 1e-8f ? q / l : vals[i];
    }
    glm::quat a = vals[i], b = vals[i + 1];
    if (glm::dot(a, b) < 0.0f) b = -b;                // shortest arc
    return glm::normalize(a * (1.0f - f) + b * f);    // nlerp
}

} // namespace

namespace {

// One joint's local transform, kept apart so two poses can be mixed before
// they become matrices.
struct JointPose {
    glm::vec3 T{0.0f};
    glm::quat R{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 S{1.0f};
};

bool validClip(const ModelData& model, int clip) {
    return clip >= 0 && clip < static_cast<int>(model.animations.size()) &&
           !model.skeleton.empty();
}

// `clip` at `timeSec` as a local pose per joint (rest where a track is absent),
// into `pose` -- a buffer the caller keeps, so a crowd sampled every frame does
// not allocate one per figure.
void sampleLocal(const ModelData& model, int clip, float timeSec, std::vector<JointPose>& pose) {
    const AnimationClip& c = model.animations[clip];
    const std::size_t J = model.skeleton.size();
    pose.resize(J);
    for (std::size_t j = 0; j < J; ++j) {
        const SkeletonJoint& sj = model.skeleton[j];
        JointPose& p = pose[j];
        p.T = sj.restT; p.R = sj.restR; p.S = sj.restS;
        if (j < c.tracks.size()) {
            const JointTrack& tr = c.tracks[j];
            if (!tr.tVals.empty()) p.T = sampleVec3(tr.tTimes, tr.tVals, timeSec, tr.tInterp, &tr.tIn, &tr.tOut);
            if (!tr.rVals.empty()) p.R = sampleQuat(tr.rTimes, tr.rVals, timeSec, tr.rInterp, &tr.rIn, &tr.rOut);
            if (!tr.sVals.empty()) p.S = sampleVec3(tr.sTimes, tr.sVals, timeSec, tr.sInterp, &tr.sIn, &tr.sOut);
        }
    }
}

// Per-thread scratch for the palette: sampling runs on the main thread and on
// workers (the retarget panel), and every call used to allocate four vectors
// and a std::function.
struct PaletteScratch {
    std::vector<JointPose> poseA, poseB;
    std::vector<glm::mat4> global;
    std::vector<char>      done;
    std::vector<int>       chain;
};
PaletteScratch& paletteScratch() {
    thread_local PaletteScratch s;
    return s;
}

std::vector<glm::mat4> composePalette(const ModelData& model,
                                      const std::vector<JointPose>& pose) {
    const std::size_t J = model.skeleton.size();
    PaletteScratch& sc = paletteScratch();
    auto localOf = [&](std::size_t j) {
        return glm::translate(glm::mat4(1.0f), pose[j].T) * glm::mat4_cast(pose[j].R) *
               glm::scale(glm::mat4(1.0f), pose[j].S);
    };

    // Global transform, resolving parents first (works for any joint order).
    std::vector<glm::mat4>& global = sc.global;
    global.resize(J);
    // 0 = not yet, 1 = on the way (its parents are being resolved), 2 = done.
    // A skeleton whose parents loop back on themselves -- a broken file the
    // glTF loader now refuses, but skeletons arrive from assimp and from the
    // retargeter too -- is cut at the joint where the loop closes. An
    // out-of-range parent is a root. Walked up iteratively (the chain of
    // unresolved ancestors), then down: no recursion, however deep the rig.
    std::vector<char>& done = sc.done;
    done.assign(J, 0);
    std::vector<int>& chain = sc.chain;
    for (std::size_t start = 0; start < J; ++start) {
        if (done[start] == 2) continue;
        chain.clear();
        int j = static_cast<int>(start);
        for (;;) {
            done[j] = 1;
            chain.push_back(j);
            const int p = model.skeleton[j].parent;
            if (p < 0 || p >= static_cast<int>(J) || done[p] != 0) break;
            j = p;
        }
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            const int c = *it;
            const int p = model.skeleton[c].parent;
            // The parent counts only if it is resolved: one still on the way
            // (state 1) is where a loop closes, and is treated as absent.
            const bool hasParent = p >= 0 && p < static_cast<int>(J) && done[p] == 2;
            global[c] = (hasParent ? global[p] : model.skeleton[c].baseParent) * localOf(c);
            done[c] = 2;
        }
    }

    std::vector<glm::mat4> palette(J);
    for (std::size_t j = 0; j < J; ++j)
        palette[j] = global[j] * model.skeleton[j].inverseBind;
    return palette;
}

} // namespace

std::vector<glm::mat4> sampleSkeleton(const ModelData& model, int clip, float timeSec) {
    if (!validClip(model, clip)) return {};
    PaletteScratch& sc = paletteScratch();
    sampleLocal(model, clip, timeSec, sc.poseA);
    return composePalette(model, sc.poseA);
}

std::vector<glm::mat4> sampleSkeletonBlend(const ModelData& model,
                                           int clipA, float timeA,
                                           int clipB, float timeB, float w) {
    const bool okA = validClip(model, clipA), okB = validClip(model, clipB);
    if (!okA || !okB || w >= 1.0f) return okB ? sampleSkeleton(model, clipB, timeB)
                                              : sampleSkeleton(model, clipA, timeA);
    if (w <= 0.0f) return sampleSkeleton(model, clipA, timeA);
    PaletteScratch& sc = paletteScratch();
    std::vector<JointPose>& pose = sc.poseA;
    std::vector<JointPose>& b    = sc.poseB;
    sampleLocal(model, clipA, timeA, pose);
    sampleLocal(model, clipB, timeB, b);
    for (std::size_t j = 0; j < pose.size(); ++j) {
        pose[j].T = glm::mix(pose[j].T, b[j].T, w);
        pose[j].S = glm::mix(pose[j].S, b[j].S, w);
        glm::quat q = b[j].R;
        if (glm::dot(pose[j].R, q) < 0.0f) q = -q;                    // shorter arc
        pose[j].R = glm::normalize(pose[j].R * (1.0f - w) + q * w);   // nlerp
    }
    return composePalette(model, pose);
}

void sampleMorphWeights(const ModelData& model, int clip, float timeSec, std::vector<float>& out) {
    out.assign(model.morphs.size(), 0.0f);
    if (clip < 0 || clip >= static_cast<int>(model.animations.size())) return;
    for (const MorphTrack& m : model.animations[static_cast<std::size_t>(clip)].morphs) {
        if (m.channel < 0 || m.channel >= static_cast<int>(out.size()) || m.values.empty() ||
            m.times.size() != m.values.size())
            continue;
        float w;
        if (timeSec <= m.times.front()) {
            w = m.values.front();
        } else if (timeSec >= m.times.back()) {
            w = m.values.back();
        } else {
            std::size_t i; float f, span;
            bracket(m.times, timeSec, i, f, span);
            w = m.values[i] + (m.values[i + 1] - m.values[i]) * f;
        }
        out[static_cast<std::size_t>(m.channel)] += w;
    }
}

void sampleMorphWeightsBlend(const ModelData& model, int clipA, float timeA, int clipB, float timeB,
                             float w, std::vector<float>& out) {
    thread_local std::vector<float> b;
    sampleMorphWeights(model, clipA, timeA, out);
    sampleMorphWeights(model, clipB, timeB, b);
    for (std::size_t k = 0; k < out.size() && k < b.size(); ++k) out[k] += (b[k] - out[k]) * w;
}

void skinPrimitive(const ModelPrimitive& prim, const std::vector<glm::mat4>& palette,
                   std::vector<Vertex>& out, const std::vector<float>* morphWeights) {
    const int vc = prim.vertexCount();
    out.resize(static_cast<std::size_t>(vc));
    const bool skinned = !palette.empty() &&
                         prim.skin.size() == static_cast<std::size_t>(vc);
    // The blend shapes at their weights, summed per vertex -- added to the
    // bind pose before the joints move it.
    thread_local std::vector<glm::vec3> dP, dN;
    bool morphed = false;
    if (morphWeights)
        for (const MorphTarget& t : prim.morphs) {
            const std::size_t c = static_cast<std::size_t>(t.channel);
            const float w = c < morphWeights->size() ? (*morphWeights)[c] : 0.0f;
            if (w == 0.0f || t.offset.size() != t.vertex.size()) continue;
            if (!morphed) {
                dP.assign(static_cast<std::size_t>(vc), glm::vec3(0.0f));
                dN.assign(static_cast<std::size_t>(vc), glm::vec3(0.0f));
                morphed = true;
            }
            const bool normals = t.normal.size() == t.vertex.size();
            for (std::size_t k = 0; k < t.vertex.size(); ++k) {
                const std::uint32_t v = t.vertex[k];
                if (v >= static_cast<std::uint32_t>(vc)) continue;
                dP[v] += t.offset[k] * w;
                if (normals) dN[v] += t.normal[k] * w;
            }
        }
    for (int i = 0; i < vc; ++i) {
        const float* v = &prim.vertices[static_cast<std::size_t>(i) * 8];
        glm::vec3 P(v[0], v[1], v[2]);
        glm::vec3 N(v[3], v[4], v[5]);
        if (morphed) {
            P += dP[static_cast<std::size_t>(i)];
            N += dN[static_cast<std::size_t>(i)];
        }
        if (skinned) {
            const VertexSkin& s = prim.skin[static_cast<std::size_t>(i)];
            glm::mat4 m(0.0f);
            float wsum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                const float w = s.weights[k];
                if (w <= 0.0f) continue;
                const int j = s.joints[k];
                if (j < 0 || j >= static_cast<int>(palette.size())) continue;
                m += palette[j] * w;
                wsum += w;
            }
            if (wsum > 1e-5f) {
                if (wsum < 0.999f || wsum > 1.001f) m /= wsum; // normalize stray weights
                P = glm::vec3(m * glm::vec4(P, 1.0f));
                N = glm::mat3(m) * N;
            }
        }
        out[static_cast<std::size_t>(i)].position = P;
        out[static_cast<std::size_t>(i)].normal   = glm::normalize(N);
        out[static_cast<std::size_t>(i)].uv        = glm::vec2(v[6], v[7]);
    }
}

} // namespace fitzel
