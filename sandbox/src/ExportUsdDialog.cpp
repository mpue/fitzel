#include "ExportUsdDialog.hpp"

#include <cstdio>
#include <filesystem>
#include <string_view>

#include <imgui.h>

#include "EditorContext.hpp"
#include "Export3mf.hpp"   // objectsOf
#include "FolderDialog.hpp"

namespace exportusd {
namespace {

constexpr const char* kTitle = "Export as USD";

struct Form {
    const char* label;
    const char* ext;
    const char* filter;
    const char* hint;
};
constexpr Form kForms[] = {
    {"USDZ", "usdz", "USDZ package", "One file, the maps inside: AR Quick Look, Blender, Omniverse, Reality Composer."},
    {"USDC", "usdc", "USD binary", "Binary layer, the maps in a folder beside it. Smallest and fastest to read."},
    {"USDA", "usda", "USD text", "Text layer, the maps in a folder beside it. Readable, diffable, editable."},
};

// A name that is a file name on every system.
std::string fileStem(std::string s, const char* fallback) {
    for (char& c : s)
        if (std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos ||
            static_cast<unsigned char>(c) < 0x20)
            c = '_';
    return s.empty() ? std::string(fallback) : s;
}

} // namespace

bool canExport(const EditorContext& ed) {
    return ed.sel.valid() && !export3mf::objectsOf(ed.document, ed.sel.ids()).empty();
}

bool canExportScene(const EditorContext& ed) {
    return !export3mf::objectsOf(ed.document, everything(ed.document)).empty();
}

void begin(Dialog& d, EditorContext& ed, bool wholeScene) {
    if (!wholeScene && !ed.sel.valid()) return;
    d.wholeScene = wholeScene;
    d.result = gather(ed.document, ed.models, wholeScene ? everything(ed.document) : ed.sel.ids());
    if (d.result.empty()) {
        ed.status = wholeScene ? "USD: nothing in the scene has a surface" : "USD: nothing selected has a surface";
        d.result = Result{};
        return;
    }
    // A scene keeps its coordinates (it is going to be assembled with others);
    // an object stands on the origin, where a viewer opens it.
    d.origin = !wholeScene;
    d.name = wholeScene ? "scene" : fileStem(ed.entities[ed.sel.index()].name, "selection");
    d.result.scene.rootName = d.name;
    d.opening = true;
}

bool write(const Dialog& d, const std::string& path, std::string& msg) {
    Result r = d.result;
    if (d.origin) toOrigin(r);
    r.scene.comment = "Exported from Fitzel";
    std::string err;
    if (!fitzel::usd::writeUsd(path, r.scene, err)) {
        msg = "USD: " + err;
        return false;
    }
    const glm::dvec3 size = r.hi - r.lo;
    char buf[160];
    std::snprintf(buf, sizeof buf, " (%d object%s, %zu triangles, %zu material%s, %.2f x %.2f x %.2f m)", r.objects,
                  r.objects == 1 ? "" : "s", r.triangles, r.scene.materials.size(),
                  r.scene.materials.size() == 1 ? "" : "s", size.x, size.y, size.z);
    msg = "Exported " + std::filesystem::path(path).filename().string() + buf;
    return true;
}

void draw(Dialog& d, EditorContext& ed, const std::string& projectDir) {
    if (d.opening) {
        ImGui::OpenPopup(kTitle);
        d.opening = false;
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 30.0f, 0.0f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoSavedSettings)) return;

    bool done = false;
    const Result& r = d.result;
    ImGui::Text("%s: %d object%s, %zu triangles", d.wholeScene ? "The scene" : "The selection", r.objects,
                r.objects == 1 ? "" : "s", r.triangles);
    ImGui::Text("%zu material%s, %zu map%s", r.scene.materials.size(), r.scene.materials.size() == 1 ? "" : "s",
                r.scene.images.size(), r.scene.images.size() == 1 ? "" : "s");
    if (r.skipped > 0) ImGui::TextDisabled("%d left out: no surface to read (a model not loaded)", r.skipped);
    ImGui::Spacing();

    ImGui::TextUnformatted("Form");
    for (int i = 0; i < 3; ++i) {
        if (ImGui::RadioButton(kForms[i].label, d.format == i)) d.format = i;
        if (i < 2) ImGui::SameLine();
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + em * 28.0f);
    ImGui::TextDisabled("%s", kForms[d.format].hint);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::Checkbox("Stand it on the origin", &d.origin);
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Centred in X and Z, the lowest point at Y 0 -- where a viewer or a\n"
                          "DCC's import puts what it opens. Off: where it is in the scene.");
    const glm::dvec3 size = r.hi - r.lo;
    ImGui::Text("%.2f x %.2f x %.2f m (W x H x D), Y up", size.x, size.y, size.z);
    ImGui::Spacing();

    if (ImGui::Button("Export...", ImVec2(em * 8.0f, 0.0f))) {
        const Form& f = kForms[d.format];
        std::string out;
        const std::string start = !d.dir.empty() ? d.dir : projectDir;
        if (ed::saveFile(out, start, d.name + "." + f.ext, f.filter, std::string("*.") + f.ext, f.ext)) {
            std::string msg;
            if (write(d, out, msg)) d.dir = std::filesystem::path(out).parent_path().generic_string();
            ed.status = msg;
            done = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(em * 8.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) done = true;
    if (done) {
        d.result = Result{};   // a model's worth of triangles and maps: not kept for nothing
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace exportusd
