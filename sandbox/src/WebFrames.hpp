#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// The pictures of a page drawn where nobody sees it (webplayer --embed), on
// their way into the editor's Web view: a file mapped by both programs -- in
// /dev/shm, so memory, never the disk -- holding a header and three picture
// buffers. webplayer writes the next buffer and then counts `seq` up; the
// editor takes the buffer `seq` names whenever it has moved. Three, so the
// one being written is never the one being read while the editor is at most a
// frame behind.
//
// The pixels are RGBA8, rows top to bottom, packed (stride = 4 * width), opaque:
// what Texture/rhi upload as they are. POSIX only for now: on Windows the page
// shows in a window of its own (webplayer without --embed).
namespace webframes {

constexpr std::uint32_t kMagic   = 0x46574246u;   // "FBWF"
constexpr int           kBuffers = 3;
constexpr int           kMaxW    = 3840;
constexpr int           kMaxH    = 2160;
constexpr std::size_t   kHeaderBytes = 4096;
constexpr std::size_t   kBufferBytes = std::size_t(kMaxW) * kMaxH * 4;
constexpr std::size_t   kFileBytes   = kHeaderBytes + kBuffers * kBufferBytes;

struct Header {
    std::uint32_t              magic;
    std::uint32_t              buffers;
    std::atomic<std::uint32_t> seq;   // pictures written; the newest is in buffer seq % kBuffers
    std::uint32_t              size[kBuffers][2];   // each buffer's width, height
};
static_assert(sizeof(Header) <= kHeaderBytes, "the header outgrew its page");

// A file in memory: /dev/shm where there is one, else the temp folder.
inline std::string pathFor(const std::string& name) {
#ifndef _WIN32
    struct stat st{};
    if (::stat("/dev/shm", &st) == 0 && S_ISDIR(st.st_mode)) return "/dev/shm/" + name;
    const char* tmp = std::getenv("TMPDIR");
    return std::string(tmp && *tmp ? tmp : "/tmp") + "/" + name;
#else
    return name;
#endif
}

class Map {
public:
    ~Map() { close(); }

    // webplayer: make the file (replacing one left over) and map it.
    bool create(const std::string& path) {
#ifndef _WIN32
        close();
        ::unlink(path.c_str());
        const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd < 0) return false;
        if (::ftruncate(fd, static_cast<off_t>(kFileBytes)) != 0) { ::close(fd); ::unlink(path.c_str()); return false; }
        if (!mapFd(fd, true)) { ::unlink(path.c_str()); return false; }
        m_path = path;
        m_owner = true;
        Header* h = header();
        h->magic = kMagic;
        h->buffers = kBuffers;
        h->seq.store(0, std::memory_order_release);
        return true;
#else
        (void)path;
        return false;
#endif
    }

    // The editor: map what webplayer made, read only.
    bool open(const std::string& path) {
#ifndef _WIN32
        close();
        const int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0) return false;
        struct stat st{};
        if (::fstat(fd, &st) != 0 || static_cast<std::size_t>(st.st_size) < kFileBytes) { ::close(fd); return false; }
        if (!mapFd(fd, false)) return false;
        if (header()->magic != kMagic) { close(); return false; }
        m_path = path;
        return true;
#else
        (void)path;
        return false;
#endif
    }

    void close() {
#ifndef _WIN32
        if (m_base) ::munmap(m_base, kFileBytes);
        if (m_owner && !m_path.empty()) ::unlink(m_path.c_str());
#endif
        m_base = nullptr;
        m_owner = false;
        m_path.clear();
    }

    bool    mapped() const { return m_base != nullptr; }
    Header* header() const { return static_cast<Header*>(m_base); }
    unsigned char* buffer(int i) const {
        return static_cast<unsigned char*>(m_base) + kHeaderBytes + std::size_t(i) * kBufferBytes;
    }

    // webplayer: one picture, BGRA premultiplied rows as cairo keeps them,
    // into the next buffer as opaque RGBA, then announced.
    void publishBgra(const unsigned char* src, int w, int h, int stride) {
        Header* hd = header();
        if (!hd || w <= 0 || h <= 0) return;
        if (w > kMaxW) w = kMaxW;
        if (h > kMaxH) h = kMaxH;
        const std::uint32_t next = hd->seq.load(std::memory_order_relaxed) + 1;
        const int b = static_cast<int>(next % kBuffers);
        unsigned char* dst = buffer(b);
        for (int y = 0; y < h; ++y) {
            const unsigned char* s = src + std::size_t(y) * stride;
            unsigned char* d = dst + std::size_t(y) * w * 4;
            for (int x = 0; x < w; ++x, s += 4, d += 4) {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
                d[3] = 255;
            }
        }
        hd->size[b][0] = static_cast<std::uint32_t>(w);
        hd->size[b][1] = static_cast<std::uint32_t>(h);
        hd->seq.store(next, std::memory_order_release);
    }

private:
#ifndef _WIN32
    bool mapFd(int fd, bool write) {
        void* p = ::mmap(nullptr, kFileBytes, write ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
        ::close(fd);
        if (p == MAP_FAILED) return false;
        m_base = p;
        return true;
    }
#endif
    void*       m_base = nullptr;
    bool        m_owner = false;
    std::string m_path;
};

} // namespace webframes
