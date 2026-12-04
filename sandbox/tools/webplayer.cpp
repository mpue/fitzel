// webplayer -- the browser window that plays a fitzel web export, so a game for
// the web is tried in Fitzel itself (File > Test in Browser, or "Web" beside
// Play) rather than through python serve.py and whatever browser the system
// opens.
//
// Light on purpose: there is no browser in the build. It is the system's own
// web view -- WebKitGTK on Linux, WebView2 (the Edge every Windows 10/11 has)
// on Windows, WKWebView on macOS -- in a window of its own, through the webview
// library (header only), with the small server it needs in the same process
// (WebServe.hpp): the export's page has to come from a server that sends the
// cross-origin isolation headers, or the engine's threads do not start.
//
//   webplayer <export folder | http(s) URL> [--size 1280x720] [--title T] [--port N]
//             [--no-autostart]     leave "Click to play" to a click, as on the web
//   webplayer <folder> --control     the editor's way: commands on stdin
//                                    (reload, devtools, size W H, quit), events on
//                                    stdout (ready, console, fps, closed), JSON lines
//   webplayer --selftest             what this machine's web view can do; exit 0
//                                    when it can run an export
//   webplayer <folder> --control --embed <file>
//                                    the editor's Web view (Linux): the page drawn
//                                    where nobody sees it, each picture into <file>
//                                    (WebFrames.hpp), the pointer and the keys
//                                    coming in as commands (mouse, wheel, key, focus)
//
// In the window: F5 / Ctrl+R reload, F12 the web inspector.

#include "WebFrames.hpp"
#include "WebServe.hpp"

#include <nlohmann/json.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include "webview/webview.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

namespace fs = std::filesystem;

namespace {

// Before every page: the page's console, its errors and its frame rate come
// across to this side, and the window's own keys are taken before a game can
// swallow them. Bound functions (webview_bind) exist by the time this runs.
const char* kBridgeJs = R"JS(
(function () {
  if (window.__fitzelBridge || !window.__fitzelConsole) return;
  window.__fitzelBridge = true;
  var text = function (args) {
    return Array.prototype.map.call(args, function (a) {
      if (typeof a === 'string') return a;
      if (a instanceof Error) return a.stack || String(a);
      try { return JSON.stringify(a); } catch (e) { return String(a); }
    }).join(' ');
  };
  ['log', 'info', 'warn', 'error', 'debug'].forEach(function (level) {
    var original = console[level];
    console[level] = function () {
      try { window.__fitzelConsole(level, text(arguments)); } catch (e) {}
      return original.apply(console, arguments);
    };
  });
  window.addEventListener('error', function (e) {
    window.__fitzelConsole('error', (e.message || 'error') + (e.filename ? ' (' + e.filename + ':' + e.lineno + ')' : ''));
  });
  window.addEventListener('unhandledrejection', function (e) {
    var r = e.reason;
    window.__fitzelConsole('error', 'unhandled rejection: ' + (r && r.stack ? r.stack : String(r)));
  });
  var frames = 0, last = 0;
  var tick = function (t) {
    if (!last) last = t;
    ++frames;
    if (t - last >= 1000) {
      window.__fitzelFps(Math.round(frames * 1000 / (t - last)));
      frames = 0; last = t;
    }
    requestAnimationFrame(tick);
  };
  requestAnimationFrame(tick);
  // A test does not need the player's "Click to play" every time: pressed as
  // soon as it shows (--no-autostart leaves it to the player, as on the web).
  if (window.__fitzelAutostart) {
    var poll = setInterval(function () {
      var b = document.getElementById('play');
      if (b && b.offsetParent !== null && !b.disabled) { clearInterval(poll); b.click(); }
    }, 100);
  }
  window.addEventListener('keydown', function (e) {
    var key = e.key === 'F5' || e.key === 'F12' ? e.key
            : (e.key === 'r' || e.key === 'R') && (e.ctrlKey || e.metaKey) ? 'F5' : null;
    if (!key) return;
    e.preventDefault();
    e.stopImmediatePropagation();
    window.__fitzelKey(key);
  }, true);
})();
)JS";

// What --selftest looks at: everything an export needs from the web view,
// down to a worker and the page sharing memory -- which is what the engine's
// threads do.
const char* kSelftestPage = R"HTML(<!doctype html>
<meta charset="utf-8"><title>webplayer selftest</title>
<body style="background:#111;color:#ddd;font:16px sans-serif">webplayer selftest ...
<script>
(function () {
  var r = { crossOriginIsolated: !!self.crossOriginIsolated,
            sharedArrayBuffer: typeof SharedArrayBuffer !== 'undefined' };
  try {
    var gl = document.createElement('canvas').getContext('webgl2');
    r.webgl2 = !!gl;
    if (gl) r.maxTextureSize = gl.getParameter(gl.MAX_TEXTURE_SIZE);
  } catch (e) { r.webgl2 = false; }
  try { new WebAssembly.Memory({ initial: 1, maximum: 2, shared: true }); r.wasmThreads = true; }
  catch (e) { r.wasmThreads = false; }
  r.userAgent = navigator.userAgent;
  var done = function () {
    var send = function () {
      if (window.__fitzelProbe) window.__fitzelProbe(JSON.stringify(r)); else setTimeout(send, 50);
    };
    send();
  };
  r.workerShared = false;
  if (!r.sharedArrayBuffer) { done(); return; }
  try {
    var sab = new SharedArrayBuffer(8), cell = new Int32Array(sab);
    var src = 'onmessage=function(e){var a=new Int32Array(e.data);Atomics.store(a,0,42);Atomics.notify(a,0);postMessage(1);}';
    var w = new Worker(URL.createObjectURL(new Blob([src], { type: 'text/javascript' })));
    var timer = setTimeout(function () { done(); }, 3000);
    w.onmessage = function () { clearTimeout(timer); r.workerShared = Atomics.load(cell, 0) === 42; done(); };
    w.onerror = function () { clearTimeout(timer); done(); };
    w.postMessage(sab);
  } catch (e) { done(); }
})();
</script>
)HTML";

struct Embed;

struct App {
    webview_t   w = nullptr;
    Embed*      embed = nullptr;   // --embed: the page drawn offscreen for the editor
    bool        control = false;
    bool        selftest = false;
    bool        autostart = true;
    std::string title;
    int         fps = -1;
    int         exitCode = 0;
    std::mutex  out;

    void emit(const nlohmann::json& j) {
        std::lock_guard<std::mutex> g(out);
        std::cout << j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << "\n" << std::flush;
    }
    void say(const std::string& line) {
        std::lock_guard<std::mutex> g(out);
        std::cout << line << "\n" << std::flush;
    }
    void retitle() {
        const std::string t = fps >= 0 ? title + "  -  " + std::to_string(fps) + " fps" : title;
        webview_set_title(w, t.c_str());
    }
};

// The arguments a bound JS function was called with, as JSON.
nlohmann::json args(const char* req) {
    nlohmann::json j = nlohmann::json::parse(req ? req : "[]", nullptr, false);
    return j.is_array() ? j : nlohmann::json::array();
}

// --- What each platform's web view needs besides what webview.h sets ----------

void tune(webview_t w) {
#if defined(WEBVIEW_GTK)
    auto* view = WEBKIT_WEB_VIEW(webview_get_native_handle(w, WEBVIEW_NATIVE_HANDLE_KIND_BROWSER_CONTROLLER));
    if (!view) return;
    WebKitSettings* s = webkit_web_view_get_settings(view);
    webkit_settings_set_enable_webgl(s, TRUE);
    webkit_settings_set_hardware_acceleration_policy(s, WEBKIT_HARDWARE_ACCELERATION_POLICY_ALWAYS);
    webkit_settings_set_enable_developer_extras(s, TRUE);
    // The page's console reaches us through the bridge, once, with its level.
    webkit_settings_set_enable_write_console_messages_to_stdout(s, FALSE);
    // A game's sound starts with the game, not with a first click.
    webkit_settings_set_media_playback_requires_user_gesture(s, FALSE);
#else
    (void)w;
#endif
}

void inspector(webview_t w) {
#if defined(WEBVIEW_GTK)
    auto* view = WEBKIT_WEB_VIEW(webview_get_native_handle(w, WEBVIEW_NATIVE_HANDLE_KIND_BROWSER_CONTROLLER));
    if (view) webkit_web_inspector_show(webkit_web_view_get_inspector(view));
#elif defined(WEBVIEW_EDGE)
    auto* ctl = static_cast<ICoreWebView2Controller*>(
        webview_get_native_handle(w, WEBVIEW_NATIVE_HANDLE_KIND_BROWSER_CONTROLLER));
    ICoreWebView2* core = nullptr;
    if (ctl && SUCCEEDED(ctl->get_CoreWebView2(&core)) && core) {
        core->OpenDevToolsWindow();
        core->Release();
    }
#else
    (void)w;   // macOS: right click > Inspect Element
#endif
}

void reload(webview_t w) { webview_eval(w, "location.reload()"); }

// The inspector, from F12 or the editor. WebKit cannot show one for a page
// drawn offscreen (it wants the page window's native handle), so an embedded
// page asks the editor instead, which moves it to a window of its own and
// opens the inspector there.
void inspect(App& a) {
    if (a.embed) a.emit({{"ev", "inspector"}});
    else inspector(a.w);
}

// --- --embed: the page for the editor's Web view -------------------------------------
// The web view lives in a GtkOffscreenWindow: it draws as it would on screen
// (WebGL included), into a picture this program reads after each paint and
// hands to the editor through WebFrames.hpp. Its pointer and keys are the
// editor's, sent as commands and turned into the GDK events a real window
// would get.
#if defined(WEBVIEW_GTK)
struct Embed {
    GtkWidget*     window = nullptr;   // the offscreen toplevel
    GtkWidget*     view = nullptr;     // the WebKitWebView in it
    webframes::Map frames;
    bool           dirty = true;       // painted since the last picture went out
    bool           inside = false;     // the pointer is over the page
    guint          buttons = 0;        // GDK_BUTTONn_MASK held
    guint          mods = 0;           // GDK_SHIFT_MASK ... held
    double         x = 0, y = 0;
};

guint32 stamp() { return static_cast<guint32>(g_get_monotonic_time() / 1000); }

GdkDevice* device(bool keyboard) {
    GdkSeat* seat = gdk_display_get_default_seat(gdk_display_get_default());
    return keyboard ? gdk_seat_get_keyboard(seat) : gdk_seat_get_pointer(seat);
}

// Hand `e` to GTK as if the windowing system had sent it to `target`.
void deliver(GdkEvent* e, GtkWidget* target, bool keyboard) {
    e->any.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(target)));
    e->any.send_event = TRUE;
    gdk_event_set_device(e, device(keyboard));
    gtk_main_do_event(e);
    gdk_event_free(e);
}

void crossing(Embed& m, bool enter) {
    GdkEvent* e = gdk_event_new(enter ? GDK_ENTER_NOTIFY : GDK_LEAVE_NOTIFY);
    e->crossing.x = e->crossing.x_root = m.x;
    e->crossing.y = e->crossing.y_root = m.y;
    e->crossing.time = stamp();
    e->crossing.mode = GDK_CROSSING_NORMAL;
    e->crossing.detail = GDK_NOTIFY_NONLINEAR;
    e->crossing.state = m.mods | m.buttons;
    deliver(e, m.view, false);
    m.inside = enter;
}

void pointerMove(Embed& m, double x, double y) {
    m.x = x;
    m.y = y;
    if (!m.inside) crossing(m, true);
    GdkEvent* e = gdk_event_new(GDK_MOTION_NOTIFY);
    e->motion.x = e->motion.x_root = x;
    e->motion.y = e->motion.y_root = y;
    e->motion.time = stamp();
    e->motion.state = m.mods | m.buttons;
    deliver(e, m.view, false);
}

void pointerButton(Embed& m, double x, double y, int button, bool down) {
    pointerMove(m, x, y);
    const guint mask = button == 1 ? GDK_BUTTON1_MASK : button == 2 ? GDK_BUTTON2_MASK : GDK_BUTTON3_MASK;
    GdkEvent* e = gdk_event_new(down ? GDK_BUTTON_PRESS : GDK_BUTTON_RELEASE);
    e->button.x = e->button.x_root = x;
    e->button.y = e->button.y_root = y;
    e->button.time = stamp();
    e->button.button = static_cast<guint>(button);
    e->button.state = m.mods | m.buttons;   // as held before this one
    deliver(e, m.view, false);
    if (down) m.buttons |= mask; else m.buttons &= ~mask;
}

void wheel(Embed& m, double x, double y, double dx, double dy) {
    pointerMove(m, x, y);
    GdkEvent* e = gdk_event_new(GDK_SCROLL);
    e->scroll.x = e->scroll.x_root = x;
    e->scroll.y = e->scroll.y_root = y;
    e->scroll.time = stamp();
    e->scroll.direction = GDK_SCROLL_SMOOTH;
    e->scroll.delta_x = dx;
    e->scroll.delta_y = dy;
    e->scroll.state = m.mods | m.buttons;
    deliver(e, m.view, false);
}

void focus(Embed& m, bool in) {
    if (in) gtk_widget_grab_focus(m.view);
    GdkEvent* e = gdk_event_new(GDK_FOCUS_CHANGE);
    e->focus_change.in = in ? TRUE : FALSE;
    deliver(e, m.window, true);
}

// `name` is an X keysym name ("a", "Left", "F5", "space", "Shift_L"), the way
// the editor sends keys without knowing GTK; `mods` 1 shift, 2 ctrl, 4 alt, 8 super.
void key(Embed& m, const std::string& name, int mods, bool down) {
    const guint keyval = gdk_keyval_from_name(name.c_str());
    if (keyval == GDK_KEY_VoidSymbol || keyval == 0) return;
    m.mods = ((mods & 1) ? GDK_SHIFT_MASK : 0) | ((mods & 2) ? GDK_CONTROL_MASK : 0) |
             ((mods & 4) ? GDK_MOD1_MASK : 0) | ((mods & 8) ? GDK_SUPER_MASK : 0);
    GdkEvent* e = gdk_event_new(down ? GDK_KEY_PRESS : GDK_KEY_RELEASE);
    e->key.time = stamp();
    e->key.state = m.mods;
    e->key.keyval = keyval;
    // The hardware code too: the page's KeyboardEvent.code comes from it.
    GdkKeymapKey* keys = nullptr;
    gint n = 0;
    if (gdk_keymap_get_entries_for_keyval(gdk_keymap_get_for_display(gdk_display_get_default()), keyval, &keys, &n) && n > 0)
        e->key.hardware_keycode = static_cast<guint16>(keys[0].keycode);
    g_free(keys);
    const gunichar ch = gdk_keyval_to_unicode(keyval);
    char utf8[8] = {};
    if (ch >= 0x20 && ch != 0x7f) g_unichar_to_utf8(ch, utf8);
    e->key.string = g_strdup(utf8);
    e->key.length = static_cast<gint>(std::strlen(utf8));
    e->key.is_modifier = (keyval >= GDK_KEY_Shift_L && keyval <= GDK_KEY_Hyper_R) ? 1 : 0;
    deliver(e, m.window, true);
}

// An offscreen window is as big as the larger of its default size and what its
// child asks for (gtk_window_resize does nothing to it): set both.
void resize(Embed& m, int w, int h) {
    w = std::max(1, std::min(w, webframes::kMaxW));
    h = std::max(1, std::min(h, webframes::kMaxH));
    gtk_window_set_default_size(GTK_WINDOW(m.window), w, h);
    gtk_widget_set_size_request(m.view, w, h);
    gtk_widget_queue_resize(m.window);
}

// After the frame clock's paint: the picture, if the page drew since the last.
gboolean sendPicture(GtkWidget* w, GdkFrameClock*, gpointer p) {
    Embed& m = *static_cast<Embed*>(p);
    if (!m.dirty) return G_SOURCE_CONTINUE;
    cairo_surface_t* s = gtk_offscreen_window_get_surface(GTK_OFFSCREEN_WINDOW(w));
    if (!s || cairo_surface_get_type(s) != CAIRO_SURFACE_TYPE_IMAGE) return G_SOURCE_CONTINUE;
    cairo_surface_flush(s);
    m.frames.publishBgra(cairo_image_surface_get_data(s), cairo_image_surface_get_width(s),
                         cairo_image_surface_get_height(s), cairo_image_surface_get_stride(s));
    m.dirty = false;
    return G_SOURCE_CONTINUE;
}

gboolean painted(GtkWidget*, cairo_t*, gpointer p) {
    static_cast<Embed*>(p)->dirty = true;
    return FALSE;
}

// The offscreen window, the web view inside it, and the picture file. Null
// (and `err`) when one of them cannot be made.
Embed* makeEmbed(const std::string& file, int width, int height, webview_t* w, std::string& err) {
    if (!gtk_init_check(nullptr, nullptr)) { err = "GTK would not start"; return nullptr; }
    auto* m = new Embed;
    if (!m->frames.create(file)) { err = "cannot make " + file; delete m; return nullptr; }
    m->window = gtk_offscreen_window_new();
    *w = webview_create(1, m->window);
    if (!*w) { err = "no web view"; delete m; return nullptr; }
    m->view = GTK_WIDGET(webview_get_native_handle(*w, WEBVIEW_NATIVE_HANDLE_KIND_BROWSER_CONTROLLER));
    resize(*m, width, height);
    g_signal_connect_after(m->view, "draw", G_CALLBACK(painted), m);
    gtk_widget_add_tick_callback(m->window, sendPicture, m, nullptr);
    gtk_widget_show_all(m->window);
    return m;
}
#else
struct Embed {};
#endif

// A command from the editor, on the window's own thread.
struct Command {
    App*        app;
    std::string line;
};

void runCommand(webview_t w, void* arg) {
    Command* c = static_cast<Command*>(arg);
    const std::string& l = c->line;
    if (l == "reload") reload(w);
    else if (l == "devtools") inspect(*c->app);
    else if (l == "quit") webview_terminate(w);
    else if (l.rfind("size ", 0) == 0) {
        int wd = 0, ht = 0;
        if (std::sscanf(l.c_str() + 5, "%d %d", &wd, &ht) == 2 && wd > 0 && ht > 0) {
#if defined(WEBVIEW_GTK)
            if (c->app->embed) resize(*c->app->embed, wd, ht);
            else
#endif
                webview_set_size(w, wd, ht, WEBVIEW_HINT_NONE);
        }
    }
#if defined(WEBVIEW_GTK)
    // The editor's pointer and keys, for the page drawn offscreen.
    else if (Embed* m = c->app->embed) {
        double x = 0, y = 0, dx = 0, dy = 0;
        int b = 0, mods = 0;
        char name[64] = {};
        if (std::sscanf(l.c_str(), "mouse move %lf %lf", &x, &y) == 2) pointerMove(*m, x, y);
        else if (std::sscanf(l.c_str(), "mouse down %lf %lf %d", &x, &y, &b) == 3) pointerButton(*m, x, y, b, true);
        else if (std::sscanf(l.c_str(), "mouse up %lf %lf %d", &x, &y, &b) == 3) pointerButton(*m, x, y, b, false);
        else if (l == "mouse leave") { if (m->inside) crossing(*m, false); }
        else if (std::sscanf(l.c_str(), "wheel %lf %lf %lf %lf", &x, &y, &dx, &dy) == 4) wheel(*m, x, y, dx, dy);
        else if (std::sscanf(l.c_str(), "key down %63s %d", name, &mods) == 2) key(*m, name, mods, true);
        else if (std::sscanf(l.c_str(), "key up %63s %d", name, &mods) == 2) key(*m, name, mods, false);
        else if (l == "focus 1" || l == "focus 0") focus(*m, l == "focus 1");
    }
#endif
    else if (l.rfind("title ", 0) == 0) {
        c->app->title = l.substr(6);
        c->app->retitle();
    }
    delete c;
}

void quitFromThread(webview_t w, void*) { webview_terminate(w); }

// A port of its own per export folder, so a game's saves (IndexedDB, kept per
// origin) are still there the next time it is tested.
int portFor(const std::string& folder) {
    std::uint32_t h = 2166136261u;
    for (const char ch : folder) h = (h ^ static_cast<unsigned char>(ch)) * 16777619u;
    return 20000 + static_cast<int>(h % 10000u);
}

int usage() {
    std::fprintf(stderr,
                 "usage: webplayer <export folder | http(s) URL> [--size WxH] [--title T] [--port N] [--control]\n"
                 "                 [--no-autostart]\n"
                 "       webplayer --selftest\n");
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    App app;
    std::string target;
    int width = 1280, height = 720, port = -1;
    std::string embedFile;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--control") app.control = true;
        else if (a == "--selftest") app.selftest = true;
        else if (a == "--no-autostart") app.autostart = false;
        else if (a == "--size" && more) std::sscanf(argv[++i], "%dx%d", &width, &height);
        else if (a == "--title" && more) app.title = argv[++i];
        else if (a == "--port" && more) port = std::atoi(argv[++i]);
        else if (a == "--embed" && more) embedFile = argv[++i];
        else if (!a.empty() && a[0] == '-') return usage();
        else target = a;
    }
    if (target.empty() && !app.selftest) return usage();

#if defined(__linux__)
    // WebKitGTK keeps the SharedArrayBuffer constructor hidden even from a
    // cross-origin isolated page unless JavaScriptCore is told otherwise, and
    // Emscripten's threads look for it by name. Its web process inherits this.
    setenv("JSC_useSharedArrayBuffer", "1", 0);
#elif defined(_WIN32)
    // Chromium's autoplay rule would hold the game's sound until a click.
    SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", L"--autoplay-policy=no-user-gesture-required");
#endif

    // --- What to show ------------------------------------------------------------
    webserve::Server server;
    std::string url;
    std::error_code ec;
    if (app.selftest) {
        std::string err;
        if (!server.start(fs::temp_directory_path(ec).string(), 0, true, &err)) {
            std::fprintf(stderr, "webplayer: %s\n", err.c_str());
            return 3;
        }
        server.addPage("/__fitzel/selftest.html", "text/html; charset=utf-8", kSelftestPage);
        url = server.url() + "__fitzel/selftest.html";
        if (app.title.empty()) app.title = "webplayer selftest";
    } else if (target.rfind("http://", 0) == 0 || target.rfind("https://", 0) == 0) {
        url = target;
    } else {
        const fs::path folder = fs::absolute(fs::path(target), ec);
        if (!fs::is_regular_file(folder / "index.html", ec)) {
            std::fprintf(stderr, "webplayer: %s has no index.html -- is it a web export?\n",
                         folder.string().c_str());
            return 3;
        }
        std::string err;
        const int want = port >= 0 ? port : portFor(folder.generic_string());
        if (!server.start(folder.string(), want, true, &err)) {
            std::fprintf(stderr, "webplayer: %s\n", err.c_str());
            return 3;
        }
        url = server.url();
        if (app.title.empty()) app.title = folder.filename().string();
    }
    if (app.title.empty()) app.title = url;
    app.title = "Fitzel Web  -  " + app.title;

    // --- The window ----------------------------------------------------------------
    if (!embedFile.empty()) {
#if defined(WEBVIEW_GTK)
        std::string err;
        app.embed = makeEmbed(embedFile, width, height, &app.w, err);
        if (!app.embed) {
            std::fprintf(stderr, "webplayer: --embed: %s\n", err.c_str());
            return 5;
        }
#else
        std::fprintf(stderr, "webplayer: --embed needs WebKitGTK; on this system the page opens in its own window\n");
        return 5;
#endif
    } else {
        app.w = webview_create(1, nullptr);
    }
    if (!app.w) {
        std::fprintf(stderr,
                     "webplayer: no web view on this system -- Linux needs WebKitGTK "
                     "(libwebkit2gtk-4.1), Windows the WebView2 runtime.\n");
        return 4;
    }
    tune(app.w);
    app.retitle();
    if (!app.embed) webview_set_size(app.w, width, height, WEBVIEW_HINT_NONE);

    webview_bind(app.w, "__fitzelConsole", [](const char* id, const char* req, void* p) {
        App* a = static_cast<App*>(p);
        const nlohmann::json j = args(req);
        const std::string level = j.size() > 0 && j[0].is_string() ? j[0].get<std::string>() : "log";
        const std::string text  = j.size() > 1 && j[1].is_string() ? j[1].get<std::string>() : "";
        if (a->control) a->emit({{"ev", "console"}, {"level", level}, {"text", text}});
        else a->say("[" + level + "] " + text);
        webview_return(a->w, id, 0, "");
    }, &app);
    webview_bind(app.w, "__fitzelFps", [](const char* id, const char* req, void* p) {
        App* a = static_cast<App*>(p);
        const nlohmann::json j = args(req);
        const int fps = j.size() > 0 && j[0].is_number() ? j[0].get<int>() : -1;
        if (fps != a->fps) {
            a->fps = fps;
            a->retitle();
            if (a->control) a->emit({{"ev", "fps"}, {"fps", fps}});
        }
        webview_return(a->w, id, 0, "");
    }, &app);
    webview_bind(app.w, "__fitzelKey", [](const char* id, const char* req, void* p) {
        App* a = static_cast<App*>(p);
        const nlohmann::json j = args(req);
        const std::string key = j.size() > 0 && j[0].is_string() ? j[0].get<std::string>() : "";
        webview_return(a->w, id, 0, "");
        if (key == "F5") reload(a->w);
        else if (key == "F12") inspect(*a);
    }, &app);
    webview_bind(app.w, "__fitzelProbe", [](const char* id, const char* req, void* p) {
        App* a = static_cast<App*>(p);
        const nlohmann::json j = args(req);
        nlohmann::json r = nlohmann::json::parse(j.size() > 0 && j[0].is_string() ? j[0].get<std::string>() : "{}",
                                                 nullptr, false);
        webview_return(a->w, id, 0, "");
        if (!a->selftest) return;
        const bool enough = r.is_object() && r.value("crossOriginIsolated", false) &&
                            r.value("sharedArrayBuffer", false) && r.value("webgl2", false) &&
                            r.value("wasmThreads", false) && r.value("workerShared", false);
        if (r.is_object()) r["enough"] = enough;
        a->say("selftest " + r.dump());
        a->exitCode = enough ? 0 : 1;
        webview_terminate(a->w);
    }, &app);
    if (app.autostart) webview_init(app.w, "window.__fitzelAutostart = true;");
    webview_init(app.w, kBridgeJs);
    webview_navigate(app.w, url.c_str());

    if (app.control) {
        app.emit({{"ev", "ready"}, {"url", url}, {"port", server.port()}, {"embed", app.embed != nullptr}});
        // Commands from the editor. Its end of the pipe closing means the
        // editor has gone: the window goes with it.
        std::thread([&app] {
            std::string line;
            while (std::getline(std::cin, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) continue;
                webview_dispatch(app.w, runCommand, new Command{&app, line});
            }
            webview_dispatch(app.w, quitFromThread, nullptr);
        }).detach();
    }
    if (app.selftest) {
        std::thread([&app] {
            std::this_thread::sleep_for(std::chrono::seconds(30));
            app.say("selftest {\"enough\":false,\"error\":\"the page did not answer in 30 s\"}");
            app.exitCode = 1;
            webview_dispatch(app.w, quitFromThread, nullptr);
        }).detach();
    } else {
        std::fprintf(stderr, "webplayer: %s\n", url.c_str());
    }

    webview_run(app.w);
    webview_destroy(app.w);
#if defined(WEBVIEW_GTK)
    if (app.embed) app.embed->frames.close();   // the picture file goes with it
#endif
    server.stop();
    if (app.control) app.emit({{"ev", "closed"}});
    std::fflush(stdout);
    // Detached readers may still sit in a blocking read: leave without
    // waiting for them.
    std::_Exit(app.exitCode);
}
