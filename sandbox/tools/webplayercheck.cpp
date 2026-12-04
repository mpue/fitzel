// webplayercheck: the browser window that plays a web export (webplayer, File >
// Test in Browser) -- its server, and the web view it runs in.
//
// What has to hold for an export to play in it:
//   1. A request path reaches files under the export folder and nothing else:
//      "/" and folders mean their index.html; "..", encoded or not, a drive, a
//      backslash and a relative path reach nothing.
//   2. Every file goes out with the type a browser insists on (application/wasm
//      for the player, or it will not compile it streaming) and every answer --
//      a 404 too -- with the cross-origin isolation headers and no caching:
//      without them the engine's threads never start, and with a cache a reload
//      after a new export shows the old game.
//   3. Over real loopback requests: a file as it lies on disk, byte for byte, a
//      page that is not on disk, many requests at once.
//   4. The web view (`webplayer --selftest`, where there is a display and the
//      webplayer beside this check): cross-origin isolated, SharedArrayBuffer,
//      WebGL 2, shared WebAssembly memory, and a worker writing into memory the
//      page reads -- the engine's threads in miniature.
//   5. The editor's Web view (`webplayer --embed`, Linux): the page's pictures
//      arrive through the shared file at the size asked for and follow a new
//      size; a click and a key sent as commands reach the page as DOM events;
//      quitting removes the file.
//
//   cd build/linux/bin && ./webplayercheck [--no-window]

#include "GeoNet.hpp"
#include "WebFrames.hpp"
#include "WebServe.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_fail = 0;
void check(bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what.c_str());
    if (!ok) ++g_fail;
}

void write(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

bool isolated(const geonet::Response& r) {
    const auto has = [&](const char* k, const char* v) {
        const auto it = r.headers.find(k);
        return it != r.headers.end() && it->second == v;
    };
    return has("cross-origin-opener-policy", "same-origin") &&
           has("cross-origin-embedder-policy", "require-corp") &&
           has("cache-control", "no-store");
}

std::string type(const geonet::Response& r) {
    const auto it = r.headers.find("content-type");
    return it != r.headers.end() ? it->second : "";
}

// `webplayer --selftest`'s answer line, or "" when it did not run.
std::string selftest(const fs::path& exe) {
#ifdef _WIN32
    const std::string cmd = "\"\"" + exe.string() + "\" --selftest\"";
    FILE* p = _popen(cmd.c_str(), "r");
#else
    const std::string cmd = "'" + exe.string() + "' --selftest 2>/dev/null";
    FILE* p = popen(cmd.c_str(), "r");
#endif
    if (!p) return {};
    std::string out, line;
    char buf[4096];
    while (std::fgets(buf, sizeof buf, p)) {
        line = buf;
        if (line.rfind("selftest ", 0) == 0) out = line.substr(9);
    }
#ifdef _WIN32
    _pclose(p);
#else
    pclose(p);
#endif
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

#ifndef _WIN32
// webplayer --control --embed as the editor runs it: its stdin to write
// commands to, its stdout read line by line.
struct Child {
    pid_t pid = -1;
    int   in = -1, out = -1;
    std::string buf;

    bool start(const fs::path& exe, const std::vector<std::string>& args) {
        int a[2], b[2];
        if (pipe(a) != 0 || pipe(b) != 0) return false;
        std::vector<std::string> all{exe.string()};
        all.insert(all.end(), args.begin(), args.end());
        std::vector<char*> argv;
        for (std::string& s : all) argv.push_back(s.data());
        argv.push_back(nullptr);
        pid = fork();
        if (pid == 0) {
            dup2(a[0], 0);
            dup2(b[1], 1);
            close(a[0]); close(a[1]); close(b[0]); close(b[1]);
            execv(argv[0], argv.data());
            _exit(127);
        }
        close(a[0]);
        close(b[1]);
        in = a[1];
        out = b[0];
        signal(SIGPIPE, SIG_IGN);
        return pid > 0;
    }
    void send(const std::string& l) {
        const std::string s = l + "\n";
        if (::write(in, s.data(), s.size()) < 0) {}
    }
    // The next line within `sec` seconds; false on silence or the end.
    bool line(std::string& l, double sec) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(int(sec * 1000));
        for (;;) {
            const std::size_t nl = buf.find('\n');
            if (nl != std::string::npos) {
                l = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                return true;
            }
            const int left = int(std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count());
            if (left <= 0) return false;
            pollfd p{out, POLLIN, 0};
            if (poll(&p, 1, left) <= 0) return false;
            char c[4096];
            const ssize_t n = read(out, c, sizeof c);
            if (n <= 0) return false;
            buf.append(c, std::size_t(n));
        }
    }
    int finish() {
        if (in >= 0) close(in);
        int st = 0;
        for (int i = 0; i < 50; ++i) {
            if (waitpid(pid, &st, WNOHANG) == pid) { close(out); return WIFEXITED(st) ? WEXITSTATUS(st) : -1; }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        kill(pid, SIGKILL);
        waitpid(pid, &st, 0);
        close(out);
        return -1;
    }
};

// Wait for a picture newer than `after` in the shared file; its size.
bool picture(const webframes::Map& m, std::uint32_t& after, int& w, int& h, double sec) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(int(sec * 1000));
    while (std::chrono::steady_clock::now() < until) {
        const std::uint32_t seq = m.header()->seq.load(std::memory_order_acquire);
        if (seq != after && seq != 0) {
            after = seq;
            const int b = int(seq % webframes::kBuffers);
            w = int(m.header()->size[b][0]);
            h = int(m.header()->size[b][1]);
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}
#endif

} // namespace

int main(int argc, char** argv) {
    const bool noWindow = argc > 1 && std::strcmp(argv[1], "--no-window") == 0;
    const fs::path tmp = fs::temp_directory_path() /
                         ("webplayercheck-" + std::to_string(std::rand() ^ std::time(nullptr)));
    const fs::path root = tmp / "export";
    write(root / "index.html", "<!doctype html><title>game</title>");
    write(root / "player.wasm", std::string("\0asm\1\0\0\0", 8));
    write(root / "sub" / "a.js", "console.log('a')");
    write(root / "sub" / "index.html", "sub");
    write(tmp / "secret.txt", "outside the export");
    std::string big(5 * 1024 * 1024 + 123, '\0');
    std::mt19937 rng(7);
    for (char& c : big) c = static_cast<char>(rng());
    write(root / "game.fpak", big);
    const std::string R = root.string();

    // --- 1. What a request path reaches ------------------------------------------------
    check(fs::path(webserve::resolve(R, "/")) == root / "index.html", "/ is the export's index.html");
    check(fs::path(webserve::resolve(R, "/sub")) == root / "sub" / "index.html" &&
              fs::path(webserve::resolve(R, "/sub/")) == root / "sub" / "index.html",
          "a folder is its index.html");
    check(fs::path(webserve::resolve(R, "/sub/a.js")) == root / "sub" / "a.js", "a file in a subfolder");
    check(webserve::resolve(R, "/../secret.txt").empty() &&
              webserve::resolve(R, "/sub/../../secret.txt").empty(),
          "\"..\" does not climb out of the export");
    check(webserve::resolve(R, "/C:/Windows/win.ini").empty() && webserve::resolve(R, "/sub\\a.js").empty() &&
              webserve::resolve(R, "sub/a.js").empty() && webserve::resolve(R, "/missing.js").empty(),
          "a drive, a backslash, a relative path, a missing file reach nothing");

    // --- 2. Types ---------------------------------------------------------------------
    check(webserve::contentType("player.wasm") == "application/wasm", "player.wasm is application/wasm");
    check(webserve::contentType("x/player.JS") == "text/javascript" &&
              webserve::contentType("index.html").rfind("text/html", 0) == 0 &&
              webserve::contentType("game.fpak") == "application/octet-stream" &&
              webserve::contentType("_framework/dotnet.native.wasm") == "application/wasm",
          "html, js (any case), the archive, .NET's wasm");

    // --- 3. Over loopback -------------------------------------------------------------------
    webserve::Server server;
    std::string err;
    check(server.start(R, 0, true, &err) && server.port() > 0, "the server listens" + (err.empty() ? std::string() : " (" + err + ")"));
    server.addPage("/__fitzel/selftest.html", "text/html; charset=utf-8", "<p>probe</p>");
    const int port = server.port();
    geonet::Response r;
    geonet::get("127.0.0.1", port, "/", 5, r);
    check(r.status == 200 && r.body == "<!doctype html><title>game</title>" && type(r).rfind("text/html", 0) == 0,
          "GET / answers index.html as text/html");
    check(isolated(r), "...with Cross-Origin-Opener-Policy, -Embedder-Policy and Cache-Control: no-store");
    geonet::Response w;
    geonet::get("127.0.0.1", port, "/player.wasm", 5, w);
    check(w.status == 200 && type(w) == "application/wasm" && w.body.size() == 8, "the player as application/wasm");
    geonet::Response b;
    geonet::get("127.0.0.1", port, "/game.fpak", 20, b);
    check(b.status == 200 && b.body == big, "a 5 MB archive arrives byte for byte");
    geonet::Response nf, up, upEnc;
    geonet::get("127.0.0.1", port, "/missing.js", 5, nf);
    geonet::get("127.0.0.1", port, "/../secret.txt", 5, up);
    geonet::get("127.0.0.1", port, "/%2e%2e/secret.txt", 5, upEnc);
    check(nf.status == 404 && isolated(nf), "a missing file is a 404, isolated too");
    check(up.status == 404 && upEnc.status == 404 && up.body.find("outside") == std::string::npos &&
              upEnc.body.find("outside") == std::string::npos,
          "a file beside the export is out of reach, \"..\" written plainly or as %2e%2e");
    geonet::Response page;
    geonet::get("127.0.0.1", port, "/__fitzel/selftest.html", 5, page);
    check(page.status == 200 && page.body == "<p>probe</p>" && isolated(page), "a page that is not on disk");
    std::atomic<int> good{0};
    std::vector<std::thread> many;
    for (int i = 0; i < 24; ++i)
        many.emplace_back([&] {
            geonet::Response x;
            if (geonet::get("127.0.0.1", port, "/sub/a.js", 10, x) && x.status == 200 &&
                x.body == "console.log('a')" && type(x) == "text/javascript")
                ++good;
        });
    for (std::thread& t : many) t.join();
    check(good.load() == 24, "24 requests at once, all answered (" + std::to_string(good.load()) + ")");
    const long before = server.requests();
    server.stop();
    geonet::Response gone;
    check(!geonet::get("127.0.0.1", port, "/", 1, gone) && before >= 30, "stopped, it answers no more");

    // --- 4. The web view ----------------------------------------------------------------------
#ifdef _WIN32
    const fs::path exe = fs::path(argv[0]).parent_path() / "webplayer.exe";
    const bool display = true;
#else
    const fs::path exe = fs::absolute(fs::path(argv[0])).parent_path() / "webplayer";
    const bool display = std::getenv("DISPLAY") || std::getenv("WAYLAND_DISPLAY");
#endif
    if (noWindow || !display || !fs::exists(exe)) {
        std::printf("  [skip] the web view (%s)\n", noWindow ? "--no-window" : !display ? "no display" : "no webplayer beside this check");
    } else {
        const std::string out = selftest(exe);
        const nlohmann::json j = nlohmann::json::parse(out.empty() ? "{}" : out, nullptr, false);
        const auto yes = [&](const char* k) { return j.is_object() && j.value(k, false); };
        std::printf("         %s\n", out.empty() ? "(no answer)" : out.c_str());
        check(yes("crossOriginIsolated"), "the page is cross-origin isolated");
        check(yes("sharedArrayBuffer") && yes("wasmThreads"), "SharedArrayBuffer and shared WebAssembly memory");
        check(yes("webgl2"), "WebGL 2");
        check(yes("workerShared"), "a worker writes into memory the page reads (threads)");
    }

    // --- 5. The editor's Web view -------------------------------------------------------------
#ifndef _WIN32
    if (noWindow || !display || !fs::exists(exe)) {
        std::printf("  [skip] the Web view (%s)\n", noWindow ? "--no-window" : !display ? "no display" : "no webplayer beside this check");
    } else {
        write(tmp / "events" / "index.html",
              "<!doctype html><style>html,body{margin:0;height:100%;background:#234}</style><body><script>"
              "addEventListener('mousedown',function(e){console.log('mousedown '+e.button+' '+e.clientX+','+e.clientY)});"
              "addEventListener('keydown',function(e){console.log('keydown '+e.key+' '+e.code)});"
              "addEventListener('load',function(){console.log('page ready')});"
              "</script>");
        const std::string file = webframes::pathFor("webplayercheck-" + std::to_string(getpid()) + ".frames");
        Child c;
        check(c.start(exe, {(tmp / "events").string(), "--control", "--embed", file, "--no-autostart"}),
              "webplayer --embed starts");
        std::string l;
        bool ready = false;
        while (!ready && c.line(l, 20.0)) ready = l.find("\"ready\"") != std::string::npos && l.find("\"embed\":true") != std::string::npos;
        check(ready, "it says ready, embedded");
        webframes::Map m;
        check(ready && m.open(file), "its picture file opens");
        std::uint32_t seq = 0;
        int w = 0, h = 0;
        const bool first = m.mapped() && picture(m, seq, w, h, 15.0);
        check(first && w == 1280 && h == 720, "pictures arrive, 1280x720 (" + std::to_string(w) + "x" + std::to_string(h) + ")");
        // What follows needs the page itself, not the blank one before it.
        bool loaded = false;
        while (!loaded && c.line(l, 15.0)) loaded = l.find("page ready") != std::string::npos;
        check(loaded, "the page loads and its console comes across");
        c.send("size 640 360");
        bool resized = false;
        for (int i = 0; i < 60 && !resized && m.mapped(); ++i)
            resized = picture(m, seq, w, h, 1.0) && w == 640 && h == 360;
        check(resized, "\"size 640 360\": the pictures follow");
        if (m.mapped()) {
            const int b = int(seq % webframes::kBuffers);
            const unsigned char* px = m.buffer(b) + (std::size_t(180) * 640 + 320) * 4;
            check(px[0] == 0x22 && px[1] == 0x33 && px[2] == 0x44 && px[3] == 255,
                  "the page's own colour, RGBA and opaque (" + std::to_string(px[0]) + "," + std::to_string(px[1]) + "," +
                      std::to_string(px[2]) + ")");
        }
        c.send("focus 1");
        c.send("mouse move 100 50");
        c.send("mouse down 100 50 1");
        c.send("mouse up 100 50 1");
        c.send("key down a 0");
        c.send("key up a 0");
        bool clicked = false, typed = false;
        while ((!clicked || !typed) && c.line(l, 5.0)) {
            clicked = clicked || l.find("mousedown 0 100,50") != std::string::npos;
            typed = typed || l.find("keydown a KeyA") != std::string::npos;
        }
        check(clicked, "a click sent as commands is a mousedown at that point");
        check(typed, "a key sent as a command is a keydown with its key and code");
        c.send("quit");
        m.close();
        check(c.finish() == 0, "quit: it ends cleanly");
        check(!fs::exists(file), "...and its picture file is gone");
    }
#endif

    std::error_code ec;
    fs::remove_all(tmp, ec);
    std::printf(g_fail ? "webplayercheck: %d FAILED\n" : "webplayercheck: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
