#include "WebTest.hpp"

#include "UserDir.hpp"

#include <fitzel/rhi/Device.hpp>
#include <fitzel/ui/ImGuiTexture.hpp>
#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace webtest {

namespace fs = std::filesystem;

fs::path exportDir(const std::string& projectFile) {
    const fs::path proj = fs::path(projectFile).parent_path();
    std::string name = proj.filename().string();
    if (name.empty()) name = "project";
    return userdir::stateDir() / "webtest" / name;
}

fs::path playerExe() {
    // The editor's working folder is its exe's (startup::setWorkingDirToExe),
    // which is where the build puts webplayer.
#ifdef _WIN32
    const fs::path p = fs::current_path() / "webplayer.exe";
#else
    const fs::path p = fs::current_path() / "webplayer";
#endif
    std::error_code ec;
    return fs::exists(p, ec) ? p : fs::path();
}

bool canEmbed() {
#if defined(__linux__)
    return true;
#else
    return false;
#endif
}

std::string Browser::url() const {
    std::lock_guard<std::mutex> g(m_lock);
    return m_url;
}

bool Browser::show(const std::string& folder, const std::string& title, bool embed, std::string& err) {
    if (!m_running.load() && m_reader.joinable()) reap();   // closed by hand: clean up first
    if (m_running.load() && m_folder == folder && m_embedded == embed) {
        send("reload");
        return true;
    }
    close();
    return start(folder, title, embed, err);
}

const unsigned char* Browser::newFrame(int& w, int& h) {
    const webframes::Header* hd = m_frames.header();
    if (!hd) return nullptr;
    const std::uint32_t seq = hd->seq.load(std::memory_order_acquire);
    if (seq == m_seq || seq == 0) return nullptr;
    m_seq = seq;
    const int b = static_cast<int>(seq % webframes::kBuffers);
    w = static_cast<int>(hd->size[b][0]);
    h = static_cast<int>(hd->size[b][1]);
    if (w <= 0 || h <= 0 || w > webframes::kMaxW || h > webframes::kMaxH) return nullptr;
    return m_frames.buffer(b);
}

void Browser::close() {
    if (m_running.load()) send("quit");
    // It answers "quit" by closing its window; one that hangs is not waited for
    // long.
    for (int i = 0; i < 40 && m_running.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (m_running.load()) {
#ifdef _WIN32
        if (m_process) TerminateProcess(static_cast<HANDLE>(m_process), 1);
#else
        if (m_pid > 0) kill(m_pid, SIGTERM);
#endif
    }
    reap();
}

bool Browser::start(const std::string& folder, const std::string& title, bool embed, std::string& err) {
    const fs::path exe = playerExe();
    if (exe.empty()) {
#ifdef _WIN32
        err = "webplayer.exe is not beside the editor - build the webplayer target.";
#else
        err = "webplayer is not beside the editor - it needs WebKitGTK to build "
              "(sudo apt install libwebkit2gtk-4.1-dev), then build the webplayer target.";
#endif
        return false;
    }
    m_fps.store(-1);
    {
        std::lock_guard<std::mutex> g(m_lock);
        m_url.clear();
    }
    embed = embed && canEmbed();
    m_embedded = embed;
    m_seq = 0;
#ifndef _WIN32
    m_framesPath = embed ? webframes::pathFor("fitzel-web-" + std::to_string(getpid()) + ".frames") : std::string();
#endif

#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE inRd = nullptr, inWr = nullptr, outRd = nullptr, outWr = nullptr;
    if (!CreatePipe(&inRd, &inWr, &sa, 0) || !CreatePipe(&outRd, &outWr, &sa, 0)) {
        err = "no pipes for the browser window";
        return false;
    }
    SetHandleInformation(inWr, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(outRd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb         = sizeof si;
    si.dwFlags    = STARTF_USESTDHANDLES;
    si.hStdInput  = inRd;
    si.hStdOutput = outWr;
    si.hStdError  = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    const auto wide = [](const std::string& s) {
        std::wstring w(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), static_cast<int>(w.size()));
        if (!w.empty()) w.pop_back();   // the terminator
        return w;
    };
    std::wstring cmd = L"\"" + exe.wstring() + L"\" \"" + fs::path(folder).wstring() +
                       L"\" --control --title \"" + wide(title) + L"\"";
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr,
                                   nullptr, &si, &pi);
    CloseHandle(inRd);
    CloseHandle(outWr);
    if (!ok) {
        CloseHandle(inWr);
        CloseHandle(outRd);
        err = "the browser window would not start";
        return false;
    }
    CloseHandle(pi.hThread);
    m_process = pi.hProcess;
    m_in = inWr;
    m_out = outRd;
#else
    int in[2], out[2];
    if (pipe(in) != 0 || pipe(out) != 0) {
        err = "no pipes for the browser window";
        return false;
    }
    // Everything the child needs, made before fork: between fork and exec in a
    // process this full of threads nothing may allocate.
    const std::string e = exe.string();
    const char* frames = m_framesPath.c_str();
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        ::close(in[0]); ::close(in[1]); ::close(out[0]); ::close(out[1]);
        if (embed)
            execl(e.c_str(), e.c_str(), folder.c_str(), "--control", "--title", title.c_str(), "--embed", frames,
                  static_cast<char*>(nullptr));
        else
            execl(e.c_str(), e.c_str(), folder.c_str(), "--control", "--title", title.c_str(),
                  static_cast<char*>(nullptr));
        _exit(127);
    }
    ::close(in[0]);
    ::close(out[1]);
    if (pid < 0) {
        ::close(in[1]);
        ::close(out[0]);
        err = "the browser window would not start";
        return false;
    }
    std::signal(SIGPIPE, SIG_IGN);   // a window closed by hand must not take the editor along
    m_pid = pid;
    m_in = in[1];
    m_out = out[0];
#endif
    m_folder = folder;
    m_ready.store(false);
    m_running.store(true);
    m_reader = std::thread([this] { readLoop(); });
    // It says "ready" as soon as its window and server are up. One that ends
    // first never had a window: on Linux most likely no WebKitGTK to load.
    for (int i = 0; i < 100 && m_running.load() && !m_ready.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (!m_ready.load()) {
        close();
#ifdef _WIN32
        err = "The browser window did not open - it needs the WebView2 runtime "
              "(part of Windows 10/11, else from microsoft.com/edge/webview2).";
#else
        err = "The browser window did not open - it needs WebKitGTK "
              "(sudo apt install libwebkit2gtk-4.1-0); run webplayer --selftest to see why.";
#endif
        return false;
    }
    if (embed && !m_frames.open(m_framesPath)) {
        close();
        err = "The page's pictures (" + m_framesPath + ") could not be opened.";
        return false;
    }
    std::fprintf(stderr, "[Web] %s for %s\n", embed ? "Web view" : "browser window", folder.c_str());
    return true;
}

void Browser::send(const std::string& line) {
    const std::string l = line + "\n";
#ifdef _WIN32
    DWORD n = 0;
    if (m_in) WriteFile(static_cast<HANDLE>(m_in), l.data(), static_cast<DWORD>(l.size()), &n, nullptr);
#else
    if (m_in >= 0) {
        const ssize_t n = write(m_in, l.data(), l.size());
        (void)n;
    }
#endif
}

// Its events: the page's console into the editor's (the Log window shows it),
// the frame rate, and its end.
void Browser::readLoop() {
    std::string buf;
    char chunk[4096];
    for (;;) {
#ifdef _WIN32
        DWORD n = 0;
        if (!ReadFile(static_cast<HANDLE>(m_out), chunk, sizeof chunk, &n, nullptr) || n == 0) break;
#else
        const ssize_t n = read(m_out, chunk, sizeof chunk);
        if (n <= 0) break;
#endif
        buf.append(chunk, static_cast<std::size_t>(n));
        std::size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            const std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            const nlohmann::json j = nlohmann::json::parse(line, nullptr, false);
            if (j.is_discarded() || !j.is_object()) continue;
            const std::string ev = j.value("ev", std::string());
            if (ev == "console") {
                const std::string level = j.value("level", std::string("log"));
                const std::string text  = j.value("text", std::string());
                // The engine's own stderr reaches the page as console.error;
                // only what the page itself calls a warning is marked.
                if (level == "warn") std::fprintf(stderr, "[Web] warning: %s\n", text.c_str());
                else std::fprintf(stderr, "[Web] %s\n", text.c_str());
            } else if (ev == "inspector") {
                m_wantInspector.store(true);
            } else if (ev == "fps") {
                m_fps.store(j.value("fps", -1));
            } else if (ev == "ready") {
                std::lock_guard<std::mutex> g(m_lock);
                m_url = j.value("url", std::string());
                m_ready.store(true);
                std::fprintf(stderr, "[Web] serving at %s\n", m_url.c_str());
            } else if (ev == "closed") {
                break;
            }
        }
    }
    m_running.store(false);
}

void Browser::reap() {
    if (m_reader.joinable()) {
        // The reader ends with the window's stdout; close ours of its stdin
        // first so a window still waiting on it goes too.
#ifdef _WIN32
        if (m_in) { CloseHandle(static_cast<HANDLE>(m_in)); m_in = nullptr; }
#else
        if (m_in >= 0) { ::close(m_in); m_in = -1; }
#endif
        m_reader.join();
    }
#ifdef _WIN32
    if (m_in) { CloseHandle(static_cast<HANDLE>(m_in)); m_in = nullptr; }
    if (m_out) { CloseHandle(static_cast<HANDLE>(m_out)); m_out = nullptr; }
    if (m_process) {
        WaitForSingleObject(static_cast<HANDLE>(m_process), 2000);
        CloseHandle(static_cast<HANDLE>(m_process));
        m_process = nullptr;
    }
#else
    if (m_in >= 0) { ::close(m_in); m_in = -1; }
    if (m_out >= 0) { ::close(m_out); m_out = -1; }
    if (m_pid > 0) {
        int status = 0;
        waitpid(m_pid, &status, 0);
        m_pid = -1;
    }
#endif
    m_frames.close();
#ifndef _WIN32
    // webplayer removes its picture file itself; one that was killed cannot.
    if (!m_framesPath.empty()) ::unlink(m_framesPath.c_str());
#endif
    m_framesPath.clear();
    m_running.store(false);
    m_ready.store(false);
    m_fps.store(-1);
    m_folder.clear();
}

// --- The Web view ----------------------------------------------------------------------

namespace {

// ImGui's keys by the X keysym names webplayer turns back into key events.
struct KeyName {
    ImGuiKey    key;
    const char* sym;
};
const KeyName kKeys[] = {
    {ImGuiKey_Space, "space"},          {ImGuiKey_Enter, "Return"},         {ImGuiKey_Escape, "Escape"},
    {ImGuiKey_Tab, "Tab"},              {ImGuiKey_Backspace, "BackSpace"},  {ImGuiKey_Delete, "Delete"},
    {ImGuiKey_Insert, "Insert"},        {ImGuiKey_Home, "Home"},            {ImGuiKey_End, "End"},
    {ImGuiKey_PageUp, "Page_Up"},       {ImGuiKey_PageDown, "Page_Down"},   {ImGuiKey_LeftArrow, "Left"},
    {ImGuiKey_RightArrow, "Right"},     {ImGuiKey_UpArrow, "Up"},           {ImGuiKey_DownArrow, "Down"},
    {ImGuiKey_LeftShift, "Shift_L"},    {ImGuiKey_RightShift, "Shift_R"},   {ImGuiKey_LeftCtrl, "Control_L"},
    {ImGuiKey_RightCtrl, "Control_R"},  {ImGuiKey_LeftAlt, "Alt_L"},        {ImGuiKey_RightAlt, "Alt_R"},
    {ImGuiKey_LeftSuper, "Super_L"},    {ImGuiKey_RightSuper, "Super_R"},   {ImGuiKey_Minus, "minus"},
    {ImGuiKey_Equal, "equal"},          {ImGuiKey_Comma, "comma"},          {ImGuiKey_Period, "period"},
    {ImGuiKey_Slash, "slash"},          {ImGuiKey_Semicolon, "semicolon"},  {ImGuiKey_Apostrophe, "apostrophe"},
    {ImGuiKey_LeftBracket, "bracketleft"}, {ImGuiKey_RightBracket, "bracketright"},
    {ImGuiKey_Backslash, "backslash"},  {ImGuiKey_GraveAccent, "grave"},    {ImGuiKey_CapsLock, "Caps_Lock"},
    {ImGuiKey_KeypadEnter, "KP_Enter"}, {ImGuiKey_KeypadAdd, "KP_Add"},     {ImGuiKey_KeypadSubtract, "KP_Subtract"},
    {ImGuiKey_KeypadMultiply, "KP_Multiply"}, {ImGuiKey_KeypadDivide, "KP_Divide"},
    {ImGuiKey_KeypadDecimal, "KP_Decimal"},
};

std::string keysym(ImGuiKey k, bool shift) {
    if (k >= ImGuiKey_A && k <= ImGuiKey_Z) return std::string(1, static_cast<char>((shift ? 'A' : 'a') + (k - ImGuiKey_A)));
    if (k >= ImGuiKey_0 && k <= ImGuiKey_9) return std::string(1, static_cast<char>('0' + (k - ImGuiKey_0)));
    if (k >= ImGuiKey_F1 && k <= ImGuiKey_F12) return "F" + std::to_string(1 + (k - ImGuiKey_F1));
    if (k >= ImGuiKey_Keypad0 && k <= ImGuiKey_Keypad9) return "KP_" + std::to_string(k - ImGuiKey_Keypad0);
    for (const KeyName& e : kKeys)
        if (e.key == k) return e.sym;
    return {};
}

int modifiers(const ImGuiIO& io) {
    return (io.KeyShift ? 1 : 0) | (io.KeyCtrl ? 2 : 0) | (io.KeyAlt ? 4 : 0) | (io.KeySuper ? 8 : 0);
}

} // namespace

void View::dropKeyboard(Browser& b) {
    for (const auto& [k, sym] : m_heldKeys) b.command("key up " + sym + " 0");
    m_heldKeys.clear();
    if (m_keyboard) b.command("focus 0");
    m_keyboard = false;
}

void View::draw(Browser& b, bool* open, const Actions& a) {
    if (!*open) {
        dropKeyboard(b);
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(960.0f, 600.0f), ImGuiCond_FirstUseEver);
    // No keyboard navigation and no scrolling: arrows, Tab, Space and the wheel
    // are the page's.
    if (!ImGui::Begin(kTitle, open, ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoScrollbar |
                                        ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        dropKeyboard(b);
        return;
    }
    const bool live = b.open() && b.embedded();

    // --- Bar ------------------------------------------------------------------------
    if (ImGui::Button(live ? "Export & reload" : "Test in Browser") && a.test) a.test();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Export the saved project for the web and play it here (Ctrl+F5).");
    ImGui::SameLine();
    ImGui::BeginDisabled(!live);
    if (ImGui::Button("Reload")) b.reload();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("The page again, without exporting (F5 in the page).");
    ImGui::SameLine();
    if ((ImGui::Button("Inspector") || b.wantsInspector()) && a.inspect) a.inspect();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("The web inspector (F12 in the page). It needs the page in a window of its own:\n"
                          "the page moves there and starts again.");
    ImGui::SameLine();
    if (ImGui::Button("Own window") && a.ownWindow) a.ownWindow();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("The same page in a browser window of its own: full screen, pointer lock.");
    ImGui::SameLine();
    if (ImGui::Button("Close") && a.close) a.close();
    ImGui::EndDisabled();
    if (live) {
        ImGui::SameLine();
        const int fps = b.fps();
        ImGui::TextDisabled("%s   %s%s", b.url().c_str(), fps >= 0 ? std::to_string(fps).c_str() : "",
                            fps >= 0 ? " fps" : "");
    }

    // --- The page -------------------------------------------------------------------------
    ImVec2 avail = ImGui::GetContentRegionAvail();
    avail.x = std::max(avail.x, 16.0f);
    avail.y = std::max(avail.y, 16.0f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (!live) {
        dropKeyboard(b);
        dl->AddRectFilled(p0, ImVec2(p0.x + avail.x, p0.y + avail.y), IM_COL32(18, 20, 24, 255));
        const char* msg = b.open() ? "The page is playing in its own window."
                                   : "Test in Browser exports the saved project for the web and plays it here.";
        const ImVec2 ts = ImGui::CalcTextSize(msg);
        dl->AddText(ImVec2(p0.x + (avail.x - ts.x) * 0.5f, p0.y + (avail.y - ts.y) * 0.5f),
                    ImGui::GetColorU32(ImGuiCol_TextDisabled), msg);
        ImGui::Dummy(avail);
        ImGui::End();
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    // The page as big as the view, in the screen's pixels -- asked again when the
    // area changes size, though not every frame while a divider is dragged.
    const int pw = std::max(1, static_cast<int>(avail.x * io.DisplayFramebufferScale.x));
    const int ph = std::max(1, static_cast<int>(avail.y * io.DisplayFramebufferScale.y));
    const double now = ImGui::GetTime();
    if ((pw != m_sentW || ph != m_sentH) && now - m_sentAt > 0.15) {
        b.command("size " + std::to_string(pw) + " " + std::to_string(ph));
        m_sentW = pw;
        m_sentH = ph;
        m_sentAt = now;
    }
    int fw = 0, fh = 0;
    if (const unsigned char* px = b.newFrame(fw, fh)) {
        if (!m_tex.isValid() || m_tex.width() != fw || m_tex.height() != fh) m_tex = fitzel::Texture::blank(fw, fh);
        if (m_tex.isValid()) fitzel::rhi::device().updateTexture(m_tex.id(), fitzel::rhi::TextureRegion{}, fitzel::rhi::Format::RGBA8, px);
    }

    ImGui::InvisibleButton("##page", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                                ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 p1(p0.x + avail.x, p0.y + avail.y);
    if (m_tex.isValid()) dl->AddImage(fitzel::imTexture(m_tex.id()), p0, p1);
    else dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 255));

    // --- Pointer: in the page's own pixels -----------------------------------------------
    const float scaleX = static_cast<float>(m_tex.isValid() ? m_tex.width() : pw) / avail.x;
    const float scaleY = static_cast<float>(m_tex.isValid() ? m_tex.height() : ph) / avail.y;
    const float x = (io.MousePos.x - p0.x) * scaleX;
    const float y = (io.MousePos.y - p0.y) * scaleY;
    const auto at = [&] { return std::to_string(x) + " " + std::to_string(y); };
    if (hovered || m_heldButtons) {
        if (x != m_lastX || y != m_lastY) {
            b.command("mouse move " + at());
            m_lastX = x;
            m_lastY = y;
        }
        m_inside = true;
        for (int i = 0; i < 3; ++i) {
            const int button = i == 0 ? 1 : i == 1 ? 3 : 2;   // ImGui left, right, middle -> X's 1, 3, 2
            if (hovered && ImGui::IsMouseClicked(i)) {
                b.command("mouse down " + at() + " " + std::to_string(button));
                m_heldButtons |= 1 << i;
                if (!m_keyboard) {
                    m_keyboard = true;
                    b.command("focus 1");
                }
            }
            if ((m_heldButtons & (1 << i)) && ImGui::IsMouseReleased(i)) {
                b.command("mouse up " + at() + " " + std::to_string(button));
                m_heldButtons &= ~(1 << i);
            }
        }
        if (hovered && (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f))
            b.command("wheel " + at() + " " + std::to_string(-io.MouseWheelH) + " " + std::to_string(-io.MouseWheel));
    } else if (m_inside) {
        b.command("mouse leave");
        m_inside = false;
        m_lastX = m_lastY = -1.0f;
    }

    // --- Keys: once the page was clicked, while this window has the focus ---------------
    if (m_keyboard && !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) dropKeyboard(b);
    if (m_keyboard) {
        const int mods = modifiers(io);
        for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
            const ImGuiKey key = static_cast<ImGuiKey>(k);
            if (ImGui::IsKeyPressed(key, false)) {
                const std::string sym = keysym(key, io.KeyShift);
                if (sym.empty()) continue;
                b.command("key down " + sym + " " + std::to_string(mods));
                m_heldKeys[k] = sym;
            } else if (ImGui::IsKeyReleased(key)) {
                const auto it = m_heldKeys.find(k);
                if (it == m_heldKeys.end()) continue;
                b.command("key up " + it->second + " " + std::to_string(mods));
                m_heldKeys.erase(it);
            }
        }
    } else if (hovered) {
        ImGui::SetTooltip("Click into the page to give it the keyboard.");
    }
    ImGui::End();
}

} // namespace webtest
