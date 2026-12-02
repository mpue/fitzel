#include "ShaderParamsUi.hpp"

#include <algorithm>
#include <cstdio>
#include <string>

#include <imgui.h>

#include <fitzel/asset/AssetDatabase.hpp>

#include "Document.hpp"
#include "UiStyle.hpp"

namespace shaderui {

using customshader::Param;

namespace {

// The texture slot: the file's name on a button, a drop target for the Assets
// panel's drag, and a popup with every texture asset to pick from by click.
bool textureSlot(const Param& p, customshader::Values& values, fitzel::AssetDatabase& db) {
    bool changed = false;
    auto it = values.tex.find(p.name);
    const fitzel::AssetId cur = it != values.tex.end() ? it->second : fitzel::AssetId{};
    std::string shown = "(white)";
    if (cur.valid()) {
        const fitzel::AssetDatabase::Entry* e = db.entry(cur);
        shown = e ? e->absPath.filename().string() : std::string("(missing)");
    }
    const std::string popup = "##texpick_" + p.name;
    if (ImGui::Button((shown + "##tex_" + p.name).c_str(), ImVec2(ImGui::GetContentRegionAvail().x - 26.0f, 0.0f)))
        ImGui::OpenPopup(popup.c_str());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Drop a texture from the Assets panel here, or click to pick one.");
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_GUID")) {
            const fitzel::AssetId gid = fitzel::AssetId::fromString(
                std::string(static_cast<const char*>(pl->Data), static_cast<std::size_t>(pl->DataSize)));
            if (db.typeForId(gid) == fitzel::AssetType::Texture) {
                values.tex[p.name] = gid;
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!cur.valid());
    if (ImGui::Button(("x##texclear_" + p.name).c_str(), ImVec2(20.0f, 0.0f))) {
        values.tex.erase(p.name);
        changed = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("No texture (white)");
    ImGui::EndDisabled();
    if (ImGui::BeginPopup(popup.c_str())) {
        static char filter[96] = "";
        ui::searchBox("##texfilter", filter, sizeof(filter), "search textures");
        ImGui::BeginChild("##texlist", ImVec2(360.0f, 300.0f));
        for (const fitzel::AssetId id : db.allAssets()) {
            const fitzel::AssetDatabase::Entry* e = db.entry(id);
            if (!e || e->type != fitzel::AssetType::Texture) continue;
            if (filter[0] && !ui::icontains(e->relPath.c_str(), filter)) continue;
            if (ImGui::Selectable(e->relPath.c_str(), id == cur)) {
                values.tex[p.name] = id;
                changed = true;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    return changed;
}

} // namespace

bool params(const std::vector<Param>& params, customshader::Values& values,
            fitzel::AssetDatabase& db, const char* idScope) {
    bool changed = false;
    ImGui::PushID(idScope);
    if (params.empty()) ui::hint("This shader has no parameters.");
    const float labelW = 130.0f;
    for (const Param& p : params) {
        ImGui::PushID(p.name.c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(p.label.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s %s  (uniform %s)", customshader::typeName(p.type), p.label.c_str(),
                              p.name.c_str());
        ImGui::SameLine(labelW);
        if (p.type == Param::Type::Texture) {
            changed |= textureSlot(p, values, db);
            ImGui::PopID();
            continue;
        }
        const auto found = values.num.find(p.name);
        glm::vec4 v = found != values.num.end() ? found->second : p.def;
        const bool isDefault = found == values.num.end();
        // Room for the reset button on the right.
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 26.0f);
        bool edited = false;
        switch (p.type) {
            case Param::Type::Float:
                if (p.hasRange)
                    edited = ImGui::SliderFloat("##v", &v.x, p.lo, p.hi, "%.3g",
                                                ImGuiSliderFlags_AlwaysClamp);
                else
                    edited = ImGui::InputFloat("##v", &v.x, 0.1f, 1.0f, "%.4g");
                break;
            case Param::Type::Int: {
                int i = static_cast<int>(std::lround(v.x));
                if (p.hasRange)
                    edited = ImGui::SliderInt("##v", &i, static_cast<int>(p.lo), static_cast<int>(p.hi));
                else
                    edited = ImGui::InputInt("##v", &i);
                if (edited) v = glm::vec4(static_cast<float>(i));
                break;
            }
            case Param::Type::Bool: {
                bool b = v.x > 0.5f;
                edited = ImGui::Checkbox("##v", &b);
                if (edited) v = glm::vec4(b ? 1.0f : 0.0f);
                break;
            }
            case Param::Type::Vec2:  edited = ImGui::InputFloat2("##v", &v.x, "%.3g"); break;
            case Param::Type::Vec3:  edited = ImGui::InputFloat3("##v", &v.x, "%.3g"); break;
            case Param::Type::Vec4:  edited = ImGui::InputFloat4("##v", &v.x, "%.3g"); break;
            case Param::Type::Color:
                edited = ImGui::ColorEdit3("##v", &v.x, ImGuiColorEditFlags_Float |
                                                        ImGuiColorEditFlags_PickerHueWheel);
                break;
            case Param::Type::Texture: break;
        }
        if (edited) {
            values.num[p.name] = v;
            changed = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(isDefault);
        if (ImGui::Button("<##reset", ImVec2(20.0f, 0.0f))) {
            values.num.erase(p.name);
            changed = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(isDefault ? "At the shader's default" : "Back to the shader's default");
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::PopID();
    return changed;
}

bool shaderCombo(const char* label, const customshader::Library& lib, customshader::Kind kind,
                 fitzel::AssetId& id, bool allowNone, float width) {
    bool changed = false;
    const customshader::Library::Entry* cur = id.valid() ? lib.find(id) : nullptr;
    std::string preview = cur ? cur->asset.name
                              : (id.valid() ? "(missing shader)" : (allowNone ? "(none)" : "Add an effect..."));
    if (cur && !cur->ok()) preview += "  (does not compile)";
    if (width > 0.0f) ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(label, preview.c_str())) {
        if (allowNone && ImGui::Selectable(kind == customshader::Kind::Surface ? "(standard material)" : "(none)",
                                           !id.valid())) {
            id = {};
            changed = true;
        }
        for (const customshader::Library::Entry* e : lib.list(kind)) {
            std::string name = e->asset.name;
            if (!e->ok()) name += "  (does not compile)";
            if (e->asset.kind == customshader::Kind::Post)
                name += e->asset.stage == customshader::PostStage::Hdr ? "   [HDR]" : "   [display]";
            ImGui::PushID(e->asset.id.toString().c_str());
            if (ImGui::Selectable(name.c_str(), e->asset.id == id)) {
                id = e->asset.id;
                changed = true;
            }
            ImGui::PopID();
        }
        if (lib.list(kind).empty())
            ImGui::TextDisabled("No %s shaders in the project yet.",
                                kind == customshader::Kind::Surface ? "material" : "post");
        ImGui::EndCombo();
    }
    return changed;
}

int materialFor(Document& doc, const customshader::Library::Entry& e) {
    std::vector<MaterialDef>& mats = doc.materials();
    for (int i = 0; i < static_cast<int>(mats.size()); ++i)
        if (mats[i].shaderId == e.asset.id && mats[i].name == e.asset.name) return i;
    doc.addMaterial(e.asset.name, glm::vec3(0.8f), 0.0f, 0.5f);
    mats.back().shaderId = e.asset.id;
    return static_cast<int>(mats.size()) - 1;
}

int shaderRows(Document& doc, const customshader::Library& lib, const char* filter) {
    const std::vector<const customshader::Library::Entry*> list = lib.list(customshader::Kind::Surface);
    if (list.empty()) return -1;
    int picked = -1;
    bool heading = false;
    for (const customshader::Library::Entry* e : list) {
        if (filter && filter[0] && !ui::icontains(e->asset.name.c_str(), filter)) continue;
        if (!heading) {
            ImGui::SeparatorText("Shaders");
            heading = true;
        }
        ImGui::PushID(e->asset.id.toString().c_str());
        std::string label = e->asset.name;
        if (!e->ok()) label += "  (does not compile)";
        if (ImGui::Selectable(label.c_str())) picked = materialFor(doc, *e);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A material wearing this shader (made for it if there is\n"
                              "none yet). Its values are set in the Materials panel.");
        ImGui::PopID();
    }
    return picked;
}

void status(const customshader::Library::Entry* e) {
    if (!e) return;
    const customshader::Diagnostic* first = nullptr;
    for (const customshader::Diagnostic& d : e->diags)
        if (d.error) { first = &d; break; }
    if (e->ok() && !first) {
        ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.5f, 1.0f), "compiles");
    } else if (first) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), first->line > 0 ? "line %d: " : "", first->line);
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s%s%s", e->ok() ? "(last good version in use) " : "",
                           buf, first->text.c_str());
    }
}

} // namespace shaderui
