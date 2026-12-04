#include "WebServe.hpp"

#include "GeoNet.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>

namespace webserve {

namespace fs = std::filesystem;

std::string contentType(const std::string& path) {
    std::string ext = fs::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // What a web export holds: the page, the player and its .NET, the archive,
    // the splash; and what a hand-made page next to them might add.
    static const std::map<std::string, std::string> types = {
        {".html", "text/html; charset=utf-8"},   {".htm", "text/html; charset=utf-8"},
        {".js", "text/javascript"},              {".mjs", "text/javascript"},
        {".wasm", "application/wasm"},           {".json", "application/json"},
        {".css", "text/css"},                    {".txt", "text/plain; charset=utf-8"},
        {".md", "text/plain; charset=utf-8"},    {".png", "image/png"},
        {".jpg", "image/jpeg"},                  {".jpeg", "image/jpeg"},
        {".webp", "image/webp"},                 {".gif", "image/gif"},
        {".svg", "image/svg+xml"},               {".ico", "image/x-icon"},
        {".wav", "audio/wav"},                   {".ogg", "audio/ogg"},
        {".mp3", "audio/mpeg"},                  {".mp4", "video/mp4"},
        {".webm", "video/webm"},                 {".ttf", "font/ttf"},
        {".otf", "font/otf"},                    {".woff", "font/woff"},
        {".woff2", "font/woff2"},
    };
    const auto it = types.find(ext);
    return it != types.end() ? it->second : "application/octet-stream";   // .fpak, .dll, .dat ...
}

std::string resolve(const std::string& root, const std::string& requestPath) {
    if (root.empty() || requestPath.empty() || requestPath[0] != '/') return {};
    if (requestPath.find('\0') != std::string::npos || requestPath.find('\\') != std::string::npos)
        return {};
    fs::path rel;
    std::size_t i = 1;
    for (;;) {
        const std::size_t j = requestPath.find('/', i);
        const std::string seg = requestPath.substr(i, j == std::string::npos ? std::string::npos : j - i);
        // ".." climbs out; a ':' is a drive ("C:") or a stream on Windows, and
        // a path with a root name appended to another replaces it outright.
        if (seg == ".." || seg.find(':') != std::string::npos) return {};
        if (!seg.empty() && seg != ".") rel /= seg;
        if (j == std::string::npos) break;
        i = j + 1;
    }
    fs::path f = fs::path(root) / rel;
    std::error_code ec;
    if (fs::is_directory(f, ec)) f /= "index.html";
    if (!fs::is_regular_file(f, ec)) return {};
    return f.string();
}

const std::map<std::string, std::string>& headers() {
    static const std::map<std::string, std::string> h = {
        {"Cross-Origin-Opener-Policy", "same-origin"},
        {"Cross-Origin-Embedder-Policy", "require-corp"},
        {"Cross-Origin-Resource-Policy", "same-origin"},
        {"Cache-Control", "no-store"},
    };
    return h;
}

bool Server::start(const std::string& root, int port, bool orAnyPort, std::string* err) {
    stop();
    m_root = root;
    std::string why;
    m_listener = geonet::listenOn("127.0.0.1", port, &why);
    if (m_listener < 0 && port != 0 && orAnyPort) m_listener = geonet::listenOn("127.0.0.1", 0, &why);
    if (m_listener < 0) {
        if (err) *err = why;
        return false;
    }
    m_port = geonet::localPort(m_listener);
    m_stop.store(false);
    m_thread = std::thread([this] { acceptLoop(); });
    return true;
}

void Server::stop() {
    m_stop.store(true);
    if (m_thread.joinable()) m_thread.join();
    if (m_listener >= 0) geonet::closeSocket(m_listener);
    m_listener = -1;
    // The answers still going out hold `this`: let them finish (each is bounded
    // by geonet's timeouts, and over loopback they are quick anyway).
    for (int i = 0; i < 600 && m_busy.load() > 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

std::string Server::url() const { return "http://127.0.0.1:" + std::to_string(m_port) + "/"; }

void Server::addPage(const std::string& path, const std::string& type, const std::string& body) {
    std::lock_guard<std::mutex> g(m_lock);
    m_pages[path] = {type, body};
}

void Server::acceptLoop() {
    while (!m_stop.load()) {
        const geonet::Socket c = geonet::acceptOne(m_listener, 0.2);
        if (c < 0) continue;
        ++m_busy;
        std::thread([this, c] {
            answer(c);
            geonet::closeSocket(c);
            --m_busy;
        }).detach();
    }
}

void Server::answer(long long sock) {
    geonet::Request req;
    if (!geonet::readRequest(sock, req, 10)) return;
    ++m_requests;
    if (req.method != "GET") {
        geonet::respond(sock, 405, "text/plain", "only GET\n", headers());
        return;
    }
    {
        std::lock_guard<std::mutex> g(m_lock);
        const auto it = m_pages.find(req.path);
        if (it != m_pages.end()) {
            geonet::respond(sock, 200, it->second.first, it->second.second, headers());
            return;
        }
    }
    const std::string file = resolve(m_root, req.path);
    if (file.empty() || !geonet::respondFile(sock, contentType(file), file, headers()))
        geonet::respond(sock, 404, "text/plain", "not found: " + req.path + "\n", headers());
}

} // namespace webserve
