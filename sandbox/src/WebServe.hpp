#pragma once

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

// The web server behind the browser window that plays a web export (webplayer,
// File > Test in Browser): a folder served to this machine only, every answer
// with the two headers that make the page cross-origin isolated -- the engine
// runs on threads, and a browser hands out SharedArrayBuffer only to such a
// page -- and never from a cache, so a page reloaded after a new export gets
// the new files. What serve.py does beside an export, without needing Python.
//
// Built on geonet's serving half (GeoNet.hpp): one connection per request, a
// thread per connection. A page of a dozen files (a C# game: a hundred, its
// .NET) over loopback does not notice.
namespace webserve {

// The Content-Type a file goes out with, by its extension.
std::string contentType(const std::string& path);

// The file under `root` that a request path names -- "/" and a folder mean its
// index.html -- or "" when there is none, or the path would leave the root
// ("..", a drive or a backslash in it).
std::string resolve(const std::string& root, const std::string& requestPath);

// What every answer carries besides its type: cross-origin isolation, and no
// caching.
const std::map<std::string, std::string>& headers();

class Server {
public:
    ~Server() { stop(); }

    // Serve `root` on 127.0.0.1:`port`. Port 0 -- or, with `orAnyPort`, a
    // port that is taken -- gets any free one. False and `err` when nothing
    // could listen.
    bool start(const std::string& root, int port, bool orAnyPort, std::string* err = nullptr);
    void stop();

    int         port() const { return m_port; }
    std::string url() const;   // http://127.0.0.1:<port>/
    long        requests() const { return m_requests.load(); }

    // A page that is not on disk: `path` ("/__fitzel/selftest.html") answers
    // `body` as `type`, ahead of the folder.
    void addPage(const std::string& path, const std::string& type, const std::string& body);

private:
    void acceptLoop();
    void answer(long long sock);

    std::string       m_root;
    int               m_port = 0;
    long long         m_listener = -1;
    std::atomic<bool> m_stop{false};
    std::atomic<long> m_requests{0};
    std::atomic<int>  m_busy{0};   // connections still being answered
    std::thread       m_thread;
    std::mutex        m_lock;      // m_pages
    std::map<std::string, std::pair<std::string, std::string>> m_pages;   // path -> type, body
};

} // namespace webserve
