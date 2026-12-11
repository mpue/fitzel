// The Image editor's Image > Upscale (AI): a network draws the detail a bigger
// picture needs -- every layer, one undo step. The networks are Real-ESRGAN's,
// shipped beside the editor (upscale/) and run on the card (Upscale.hpp), any
// ESRGAN or Compact network the user has in a folder, or any upscale model a
// ComfyUI server has (the transformers among them). The work around the network
// -- alpha, tiling, grain, the size asked for -- is UpscaleJob.hpp. The rest of
// the editor is ImageEditPanel.cpp.
#include "ImageEditPanel.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include <imgui.h>
#include <nlohmann/json.hpp>

#include "ComfyUi.hpp"
#include "FolderDialog.hpp"
#include "UiStyle.hpp"
#include "UserDir.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace imageui {

namespace {

float em() { return ImGui::GetFontSize(); }

bool bigButton(const char* label, const char* tip = nullptr, float w = 0.0f) {
    const bool r = ImGui::Button(label, ImVec2(w, ImGui::GetFrameHeight() + em() * 0.45f));
    if (tip) ImGui::SetItemTooltip("%s", tip);
    return r;
}

bool toggle(const char* label, bool on, float w = 0.0f, const char* tip = nullptr) {
    if (on) {
        const ImVec4 c = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
        ImGui::PushStyleColor(ImGuiCol_Button, c);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, c);
    }
    const bool r = bigButton(label, tip, w);
    if (on) ImGui::PopStyleColor(2);
    return r;
}

// The shipped networks: Real-ESRGAN's (BSD-3-Clause), fetched by the build.
struct Builtin {
    const char* key;
    const char* label;
    const char* file;
    const char* twin;
    const char* tip;
};
const Builtin kBuiltins[] = {
    {"photo", "Photo & texture", "RealESRGAN_x4plus.pth", nullptr,
     "Real-ESRGAN x4plus: photos, textures, renders -- the best of the three and the slowest\n"
     "(a 1024 picture takes a couple of seconds on a fast card). Smooths fine grain: Keep grain\n"
     "brings it back."},
    {"drawing", "Drawing & flat colour", "RealESRGAN_x4plus_anime_6B.pth", nullptr,
     "Real-ESRGAN x4plus anime: drawings, comics, icons -- clean lines and flat areas stay clean."},
    {"fast", "Fast", "realesr-general-x4v3.pth", "realesr-general-wdn-x4v3.pth",
     "Real-ESRGAN general v3: a small network, about ten times quicker. Denoise sets how much\n"
     "noise and JPEG blocking it takes out."},
};

// "4x-UltraSharpV2.safetensors" -> 4: what a model's name says it does, for one
// the editor cannot read itself (a ComfyUI model, before it has run).
int factorFromName(const std::string& name) {
    for (std::size_t i = 0; i + 1 < name.size(); ++i)
        if (std::isdigit(static_cast<unsigned char>(name[i])) && (name[i + 1] == 'x' || name[i + 1] == 'X') &&
            (i == 0 || !std::isalnum(static_cast<unsigned char>(name[i - 1]))))
            return std::clamp(name[i] - '0', 1, 8);
    return 4;
}

std::string fileName(const std::string& p) { return fs::path(p).filename().string(); }

} // namespace

// --- Settings -------------------------------------------------------------------------------

void ImageEditor::loadUpscaleSettings() {
    if (m_upLoaded) return;
    m_upLoaded = true;
    std::ifstream f(userdir::file("upscale.json"));
    if (!f) return;
    const json j = json::parse(f, nullptr, false);
    if (!j.is_object()) return;
    m_upModel   = j.value("model", m_upModel);
    m_upScale   = std::clamp(j.value("scale", m_upScale), 1.0f, 8.0f);
    m_upGrain   = std::clamp(j.value("grain", m_upGrain), 0.0f, 1.0f);
    m_upDenoise = std::clamp(j.value("denoise", m_upDenoise), 0.0f, 1.0f);
    m_upWrap    = std::clamp(j.value("wrap", m_upWrap), 0, 2);
    if (j.contains("folders") && j["folders"].is_array())
        for (const json& d : j["folders"])
            if (d.is_string()) m_upFolders.push_back(d.get<std::string>());
}

void ImageEditor::saveUpscaleSettings() const {
    const json j = {{"model", m_upModel}, {"scale", m_upScale}, {"grain", m_upGrain},
                    {"denoise", m_upDenoise}, {"wrap", m_upWrap}, {"folders", m_upFolders}};
    std::ofstream(userdir::file("upscale.json")) << j.dump(2);
}

// --- The networks to choose from ---------------------------------------------------------------

void ImageEditor::scanUpscaleModels() {
    m_upModels.clear();
    for (const Builtin& b : kBuiltins) {
        UpModel m;
        m.key = b.key;
        m.label = b.label;
        m.tip = b.tip;
        m.path = (fs::path(upscaleDir) / b.file).generic_string();
        if (b.twin) m.twin = (fs::path(upscaleDir) / b.twin).generic_string();
        std::string err;
        std::error_code ec;
        if (!fs::exists(m.path, ec)) m.info.what = "missing: " + m.path + " (the build fetches it -- FITZEL_UPSCALE_MODELS)";
        else m.info = upscale::inspectFile(m.path, err);
        m_upModels.push_back(std::move(m));
    }
    // The user's own: the editor's folder for them, and any added.
    std::vector<std::string> dirs = {(userdir::root() / "upscale").generic_string()};
    for (const std::string& d : m_upFolders)
        if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) dirs.push_back(d);
    for (const std::string& d : dirs) {
        std::error_code ec;
        std::vector<std::string> files;
        for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && weights::isWeightsFile(it->path().string())) files.push_back(it->path().generic_string());
        std::sort(files.begin(), files.end());
        for (const std::string& f : files) {
            UpModel m;
            m.key = "file:" + f;
            m.label = fs::path(f).stem().string();
            m.path = f;
            std::string err;
            m.info = upscale::inspectFile(f, err);
            m.tip = f + "\n" + m.info.what;
            m_upModels.push_back(std::move(m));
        }
    }
    for (const std::string& n : m_upComfyNames) {
        UpModel m;
        m.key = "comfy:" + n;
        m.label = n;
        m.comfy = n;
        m.tip = "Runs on the ComfyUI at " + comfy::client().settings.url + " -- any kind of upscale model it has.";
        m_upModels.push_back(std::move(m));
    }
}

const ImageEditor::UpModel* ImageEditor::upscaleModel() const {
    for (const UpModel& m : m_upModels)
        if (m.key == m_upModel) return &m;
    return nullptr;
}

int ImageEditor::upscaleFactor() const {
    const UpModel* m = upscaleModel();
    if (!m) return 4;
    if (!m->comfy.empty()) return factorFromName(m->comfy);
    return m->info.ok ? m->info.scale : 4;
}

// --- The dialog -----------------------------------------------------------------------------------

void ImageEditor::openUpscale(View& v) {
    cancelGesture(v);
    if (m_xf.on) transformCommit(v);
    loadUpscaleSettings();
    // A ComfyUI model from last time is offered again (its list comes on asking).
    if (m_upModel.rfind("comfy:", 0) == 0 &&
        std::find(m_upComfyNames.begin(), m_upComfyNames.end(), m_upModel.substr(6)) == m_upComfyNames.end())
        m_upComfyNames.push_back(m_upModel.substr(6));
    scanUpscaleModels();
    if (!upscaleModel()) m_upModel = kBuiltins[0].key;
    m_upMsg.clear();
    // What "Auto" will see: a picture whose sides meet is kept seamless.
    const img::Pixels flat = v.doc.flattened();
    const int w = v.doc.width(), h = v.doc.height();
    bool opaque = true;
    for (std::size_t i = 3; i < flat.size() && opaque; i += 4) opaque = flat[i] == 255;
    std::vector<float> rgb;
    upscale::fillTransparent(flat, w, h, rgb);
    const bool tx = opaque && upscale::tilesOn(rgb, w, h, 0), ty = opaque && upscale::tilesOn(rgb, w, h, 1);
    m_upSees = tx && ty ? "this picture tiles both ways" : tx ? "this picture tiles left-right"
             : ty ? "this picture tiles top-bottom" : "this picture does not tile";
    m_pane = Pane::Upscale;
    m_paneOpened = false;
}

void ImageEditor::upscaleStart(View& v) {
    if (m_upJob) return;
    const UpModel* m = upscaleModel();
    if (!m || (m->comfy.empty() && !m->info.ok)) {
        m_upMsg = m ? "This network does not run here: " + m->info.what : "Pick a network.";
        return;
    }
    img::Document& d = v.doc;
    const int k = upscaleFactor();
    const float scale = std::clamp(m_upScale, 1.0f, static_cast<float>(k));
    const long long tw = std::lround(d.width() * static_cast<double>(scale)), th = std::lround(d.height() * static_cast<double>(scale));
    if (tw > 16384 || th > 16384) {
        m_upMsg = "That would be " + std::to_string(tw) + " x " + std::to_string(th) + " -- pictures here go up to 16384 a side.";
        return;
    }
    upscale::Options o;
    o.scale = scale;
    o.grain = m_upGrain;
    o.wrap = static_cast<upscale::Wrap>(m_upWrap);
    if (!m->comfy.empty()) {
        o.source.kind = upscale::Source::Comfy;
        o.source.comfyModel = m->comfy;
    } else {
        o.source.path = m->path;
        if (!m->twin.empty()) {
            // Denoise 1 is the general network as it is, 0 its weak-denoise twin.
            o.source.twin = m->twin;
            o.source.twinWeight = m_upDenoise;
        }
    }
    std::vector<std::shared_ptr<const upscale::Pixels>> layers;
    for (int i = 0; i < d.layerCount(); ++i) layers.push_back(d.layer(i).px);
    m_upJob = std::make_unique<upscale::Job>(std::move(layers), d.width(), d.height(), o);
    m_upView = v.id;
    m_upShape = d.shapeVersion();
    m_upMsg.clear();
    saveUpscaleSettings();
}

// Each frame while it runs: a few milliseconds of the card's time, and the
// layers in as one undo step when it is done.
void ImageEditor::upscalePoll(View& v) {
    if (!m_upJob) return;
    if (!m_upJob->step(8.0)) return;
    std::unique_ptr<upscale::Job> job = std::move(m_upJob);
    if (!job->ok()) {
        m_upMsg = job->error() == "cancelled" ? std::string()
                : job->error().empty() ? std::string("The upscale stopped without saying why.") : job->error();
        std::printf("[Fitzel] upscale: %s\n", job->error().c_str());
        return;
    }
    img::Document& d = v.doc;
    const int ow = d.width(), oh = d.height();
    if (v.id != m_upView || d.shapeVersion() != m_upShape ||
        !d.replaceScaled(job->outW(), job->outH(), std::move(job->result()), "Upscale (AI)")) {
        m_upMsg = "The picture changed while it was being enlarged -- nothing was changed.";
        return;
    }
    v.fitPending = true;
    const UpModel* m = upscaleModel();
    char buf[200];
    std::snprintf(buf, sizeof buf, "Upscaled %dx%d to %dx%d with %s (%s).", ow, oh, job->outW(), job->outH(),
                  m ? m->label.c_str() : "a network", job->notes().c_str());
    m_d.status = buf;
    std::printf("[Fitzel] %s\n", buf);
    m_pane = Pane::None;
}

void ImageEditor::upscaleDialog(View& v, bool& close, bool enter, bool esc) {
    img::Document& d = v.doc;
    const float labelW = em() * 6.5f, fieldW = em() * 21.0f;
    const bool running = m_upJob != nullptr;
    auto label = [&](const char* s) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(s);
        ImGui::SameLine(labelW);
    };
    ImGui::PushTextWrapPos(labelW + fieldW);
    ui::hint("A network draws the detail a bigger picture needs -- every layer, as one step to undo.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::BeginDisabled(running);

    // The network.
    const UpModel* cur = upscaleModel();
    label("Network");
    ImGui::SetNextItemWidth(fieldW);
    if (ImGui::BeginCombo("##upmodel", cur ? cur->label.c_str() : "(none)", ImGuiComboFlags_HeightLarge)) {
        bool sepFiles = false, sepComfy = false;
        for (const UpModel& m : m_upModels) {
            const bool comfyOne = !m.comfy.empty();
            const bool fileOne = !comfyOne && m.key.rfind("file:", 0) == 0;
            if (fileOne && !sepFiles) { sepFiles = true; ImGui::SeparatorText("Your networks"); }
            if (comfyOne && !sepComfy) { sepComfy = true; ImGui::SeparatorText("ComfyUI"); }
            const bool runs = comfyOne || m.info.ok;
            ImGui::BeginDisabled(!runs);
            if (ImGui::Selectable((m.label + "##" + m.key).c_str(), m.key == m_upModel)) {
                m_upModel = m.key;
                m_upScale = std::min(m_upScale, static_cast<float>(upscaleFactor()));
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s", runs ? m.tip.c_str() : ("Does not run here: " + m.info.what).c_str());
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (bigButton("Folder...", "Look for networks (.pth / .safetensors -- ESRGAN or Compact, like the\n"
                               "\"4x-...\" models people share) in a folder, e.g. ComfyUI's models/upscale_models.")) {
        std::string dir;
        if (ed::pickFolder(dir) && std::find(m_upFolders.begin(), m_upFolders.end(), dir) == m_upFolders.end()) {
            m_upFolders.push_back(dir);
            saveUpscaleSettings();
            scanUpscaleModels();
        }
    }
    ImGui::SameLine();
    const bool asking = m_upComfyList && !m_upComfyList->finished();
    ImGui::BeginDisabled(asking);
    if (bigButton(asking ? "Asking..." : "ComfyUI...", ("The upscale models of the ComfyUI at " + comfy::client().settings.url +
                                                         " (the server New image from prompt uses) --\n"
                                                         "any kind, transformers (DAT, HAT, SwinIR) included.").c_str()))
        m_upComfyList = comfy::client().upscaleModels();
    ImGui::EndDisabled();
    if (m_upComfyList && m_upComfyList->finished()) {
        if (m_upComfyList->ok) {
            m_upComfyNames = m_upComfyList->names;
            if (m_upComfyNames.empty()) m_upMsg = "That ComfyUI has no upscale models (models/upscale_models).";
            scanUpscaleModels();
        } else {
            m_upMsg = m_upComfyList->error;
        }
        m_upComfyList.reset();
    }
    if (cur) {
        ImGui::Dummy(ImVec2(labelW - ImGui::GetStyle().ItemSpacing.x, 0.0f));
        ImGui::SameLine();
        ImGui::PushTextWrapPos(labelW + fieldW);
        if (!cur->comfy.empty()) ui::hint("on ComfyUI (%s)", comfy::client().settings.url.c_str());
        else ui::hint("%s", cur->info.ok ? (cur->info.what + " -- " + fileName(cur->path)).c_str() : cur->info.what.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::Spacing();

    // The size.
    const int k = upscaleFactor();
    label("Size");
    for (int f = 2; f <= std::min(k, 4); ++f) {
        if (f > 2) ImGui::SameLine();
        char b[8];
        std::snprintf(b, sizeof b, "%dx", f);
        if (toggle(b, std::fabs(m_upScale - static_cast<float>(f)) < 1e-3f, em() * 4.0f)) m_upScale = static_cast<float>(f);
    }
    if (k < 2) {
        ImGui::TextUnformatted("1x");
        m_upScale = 1.0f;
    }
    m_upScale = std::clamp(m_upScale, 1.0f, static_cast<float>(k));
    ImGui::SameLine();
    const long long tw = std::lround(d.width() * static_cast<double>(m_upScale)), th = std::lround(d.height() * static_cast<double>(m_upScale));
    ImGui::AlignTextToFramePadding();
    if (tw > 16384 || th > 16384)
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%lld x %lld -- too big (16384 a side)", tw, th);
    else
        ui::hint("%d x %d  ->  %lld x %lld", d.width(), d.height(), tw, th);

    // Denoise: the fast network's strength between it and its weak-denoise twin.
    if (cur && !cur->twin.empty()) {
        label("Denoise");
        ui::stepper("##updn", m_upDenoise, 0.1f, 0.0f, 1.0f, "%.1f", em() * 9.0f);
        ImGui::SetItemTooltip("How much noise and JPEG blocking the network takes out: 0 keeps the picture's own\n"
                              "texture, 1 cleans it as far as it goes (and smooths more).");
    }
    // Keep grain.
    label("Keep grain");
    ui::stepper("##upgr", m_upGrain, 0.1f, 0.0f, 1.0f, m_upGrain > 0.0f ? "%.1f" : "off", em() * 9.0f);
    ImGui::SetItemTooltip("Networks take fine grain -- concrete, rust, soil, skin -- for noise and smooth it away.\n"
                          "This puts the original's detail back, in the band the original itself could hold\n"
                          "(features of one to three of its pixels); finer detail stays the network's.\n"
                          "For textures 0.5 to 1, for clean drawings off.");
    // Tiling.
    label("Tiling");
    static const char* kWrap[] = {"Auto", "Seamless", "Off"};
    static const char* kWrapTip[] = {"Keeps a texture seamless when its sides meet, by looking.",
                                     "Treats every layer as a tiling texture: each edge sees the other side.",
                                     "Edges are edges."};
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine();
        if (toggle(kWrap[i], m_upWrap == i, em() * 5.5f, kWrapTip[i])) m_upWrap = i;
    }
    if (m_upWrap == 0) {
        ImGui::Dummy(ImVec2(labelW - ImGui::GetStyle().ItemSpacing.x, 0.0f));
        ImGui::SameLine();
        ui::hint("%s", m_upSees.c_str());
    }
    ImGui::EndDisabled();

    // Progress, or the last word.
    ImGui::Spacing();
    if (running) {
        const float p = m_upJob->progress();
        const double left = m_upJob->secondsLeft();
        char over[96];
        if (left >= 0.0) std::snprintf(over, sizeof over, "%.0f %%  -- %.0f s left", p * 100.0f, std::ceil(left));
        else std::snprintf(over, sizeof over, "%.0f %%", p * 100.0f);
        ImGui::ProgressBar(p, ImVec2(-FLT_MIN, 0.0f), over);
        ImGui::PushTextWrapPos(labelW + fieldW);
        ui::hint("%s", m_upJob->doing().c_str());
        if (!m_upJob->notes().empty()) ui::hint("%s", m_upJob->notes().c_str());
        ImGui::PopTextWrapPos();
    } else if (!m_upMsg.empty()) {
        ImGui::PushTextWrapPos(labelW + fieldW);
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s", m_upMsg.c_str());
        ImGui::PopTextWrapPos();
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    const float bw = em() * 7.0f;
    const bool canRun = !running && cur && (cur->info.ok || !cur->comfy.empty()) && tw <= 16384 && th <= 16384;
    ImGui::BeginDisabled(!canRun);
    if (bigButton("Upscale", "Enter", bw) || (enter && canRun)) upscaleStart(v);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (bigButton("Cancel", running ? "Stops it; the picture stays as it was (Esc)" : "Esc", bw) || esc) {
        if (running) m_upJob.reset();
        else close = true;
    }
    upscalePoll(v);
}

} // namespace imageui
