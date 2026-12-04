#pragma once

#include "WebFrames.hpp"

#include <fitzel/graphics/Texture.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

// The editor's side of the browser that plays a web export -- webplayer
// (sandbox/tools/webplayer.cpp), started beside the editor as a program of its
// own: the system's web view runs its own event loop, which does not share a
// thread with GLFW's, and a page that hangs or crashes takes only itself down.
//
// File > Test in Browser (and "Web" beside Play) exports the saved project for
// the web into exportDir() and plays it. Where webplayer can draw the page
// offscreen (Linux, WebKitGTK) it plays IN the editor: the "Web browser" view,
// an editor any area can show like a 3D view -- the page's pictures come over
// shared memory (WebFrames.hpp), the view's pointer and keys go back as
// commands. Elsewhere, or on "Own window", it plays in a window of its own.
// Done again, the page reloads. The page's console comes into the editor's log
// ("[Web] ..."), its frame rate into fps().
namespace webtest {

class Browser {
public:
    ~Browser() { close(); }

    // Play the web export in `folder`: in the Web view (`embed`) or a window of
    // its own -- or, open already on that folder the same way, reload it.
    // False and `err` when webplayer is missing or would not start.
    bool show(const std::string& folder, const std::string& title, bool embed, std::string& err);

    bool        open() const { return m_running.load(); }
    bool        embedded() const { return m_embedded; }
    const std::string& folder() const { return m_folder; }
    int         fps() const { return m_fps.load(); }   // -1 until the page reports
    std::string url() const;
    void        reload() { if (open()) send("reload"); }
    void        devtools() { if (open()) send("devtools"); }
    // The embedded page asked for the inspector (F12): it has to move to a
    // window of its own for that. True once per request.
    bool        wantsInspector() { return m_wantInspector.exchange(false); }
    void        close();

    // --- The Web view's side of an embedded page --------------------------------------
    void command(const std::string& line) { if (open()) send(line); }
    // The newest picture, when one came since the last call: pixels (RGBA8,
    // packed) and size. Null otherwise.
    const unsigned char* newFrame(int& w, int& h);

private:
    bool start(const std::string& folder, const std::string& title, bool embed, std::string& err);
    void send(const std::string& line);
    void readLoop();
    void reap();

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_ready{false};   // it said "ready": its window and server are up
    std::atomic<bool> m_wantInspector{false};
    std::atomic<int>  m_fps{-1};
    bool              m_embedded = false;
    std::string       m_folder;
    std::string       m_framesPath;
    webframes::Map    m_frames;
    std::uint32_t     m_seq = 0;        // the picture last handed out
    mutable std::mutex m_lock;          // m_url
    std::string       m_url;
    std::thread       m_reader;
#ifdef _WIN32
    void*             m_process = nullptr;
    void*             m_in = nullptr;
    void*             m_out = nullptr;
#else
    int               m_pid = -1;
    int               m_in = -1;
    int               m_out = -1;
#endif
};

// The "Web browser" view: the embedded page as a picture that takes the
// pointer and, once clicked, the keyboard.
class View {
public:
    // The window's title for the areas (Areas.hpp) and the View menu.
    static constexpr const char* kTitle = "Web browser###WebView";

    struct Actions {
        std::function<void()> test;        // export and play (File > Test in Browser)
        std::function<void()> ownWindow;   // the same page in a window of its own
        std::function<void()> inspect;     // ...with the web inspector open
        std::function<void()> close;       // stop it; the view's area goes back
    };

    void draw(Browser& b, bool* open, const Actions& a);

    // The view has the keyboard: the editor's own keys (Del, Ctrl+Z, F ...)
    // must leave it alone then.
    bool ownsKeys() const { return m_keyboard; }

private:
    void dropKeyboard(Browser& b);

    fitzel::Texture m_tex;
    int  m_sentW = 0, m_sentH = 0;      // the size last asked of the page
    double m_sentAt = 0.0;
    bool m_keyboard = false;            // clicked into: keys go to the page
    bool m_inside = false;
    float m_lastX = -1.0f, m_lastY = -1.0f;
    int  m_heldButtons = 0;             // bit per ImGui mouse button pressed inside
    std::map<int, std::string> m_heldKeys;   // ImGuiKey sent down -> the key name it went as
};

// Where Test in Browser exports a project: with the editor's other per-user
// files, a folder per project -- never inside the project, whose asset
// database would take the export for assets.
std::filesystem::path exportDir(const std::string& projectFile);

// webplayer beside the editor; empty when it was not built (on Linux it needs
// WebKitGTK, see sandbox/CMakeLists.txt).
std::filesystem::path playerExe();

// Can the page play inside the editor here (the Web view)? Linux: webplayer
// draws it offscreen. Elsewhere it opens in a window of its own.
bool canEmbed();

} // namespace webtest
