#include "MaterialsPanel.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>
#include <stb_image_write.h>

#include <glm/glm.hpp>
#include <imgui.h>

#include <fitzel/asset/AssetDatabase.hpp>
#include <fitzel/graphics/Texture.hpp>
#include <fitzel/graphics/VideoTexture.hpp>
#include <fitzel/ui/ImGuiTexture.hpp>

#include "Component.hpp"   // MaterialComponent, CameraComponent
#include "CustomShader.hpp"
#include "MaterialPreview.hpp"
#include "ShaderParamsUi.hpp"
#include "ShaderPreview.hpp"
#include "UiStyle.hpp"
#include "VideoLibrary.hpp"

namespace materialsui {

using fitzel::AssetDatabase;
using fitzel::AssetId;
using fitzel::AssetType;
using fitzel::Texture;

namespace {

// An embedded map as a project texture: written as a PNG into the project's
// textures folder, with a sidecar that loads it the way the model importer
// uploaded it -- unflipped, glTF's UVs start at the top -- and registered, so a
// material can reference it by GUID. Invalid when there is no project to write
// into or nothing to read back.
AssetId exportMap(const PanelState& s, const std::shared_ptr<Texture>& tex,
                  const std::string& base, const char* slot, bool srgb) {
    namespace fs = std::filesystem;
    if (!tex || !tex->isValid()) return {};
    fs::path root;
    for (const auto& src : s.assetDb.sources())
        if (src.kind == fitzel::AssetSourceKind::Project) root = src.root;
    if (root.empty()) return {};
    const fitzel::ImagePixels img = tex->readback();
    if (!img.valid()) return {};
    std::string name;
    for (char c : base) name.push_back(std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
    std::error_code ec;
    fs::create_directories(root / "textures", ec);
    const AssetId id = AssetId::generate();
    const fs::path file = root / "textures" /
        (name + "-" + slot + "-" + id.toString().substr(0, 8) + ".png");
    if (!stbi_write_png(file.string().c_str(), img.width, img.height, 4, img.pixels.data(),
                        img.width * 4))
        return {};
    nlohmann::json meta;
    meta["guid"]     = id.toString();
    meta["type"]     = fitzel::assetTypeName(AssetType::Texture);
    meta["importer"] = {{"flipVertically", false}, {"sRGB", srgb}};
    std::ofstream(file.string() + ".meta") << meta.dump(2) << '\n';
    return s.assetDb.idForPath(file);
}

// "<name> copy", "<name> copy 2", ... -- the first that is free.
std::string copyName(const std::vector<MaterialDef>& mats, const std::string& name) {
    auto taken = [&](const std::string& n) {
        for (const MaterialDef& m : mats) if (m.name == n) return true;
        return false;
    };
    std::string n = name + " copy";
    for (int k = 2; taken(n); ++k) n = name + " copy " + std::to_string(k);
    return n;
}

// A copy of material `i` as a library material of its own, selected. A copy
// of a MODEL material is a library material too -- that is usually the point,
// a variant of the car's paint -- so the maps the model embedded are written
// out as project textures: a library material is saved to a .fmat, which can
// only point at files. Returns what happened, for the panel's status line.
std::string duplicate(const PanelState& s, int i) {
    MaterialDef md = s.materials[static_cast<std::size_t>(i)];
    md.assetId = AssetId::generate();
    md.name    = copyName(s.materials, md.name);
    int exported = 0, lost = 0;
    if (md.fromModel) {
        auto keep = [&](std::shared_ptr<Texture>& tex, AssetId& id, const char* slot, bool srgb) {
            if (!tex || id.valid()) return;
            id = exportMap(s, tex, md.name, slot, srgb);
            if (id.valid()) { tex = s.assetDb.loadTexture(id); ++exported; }
            else ++lost;
        };
        if (!md.videoId.valid()) keep(md.tex, md.texId, "color", true);
        keep(md.normalTex, md.normalTexId, "normal", false);
        keep(md.emissionTex, md.emissionTexId, "emission", true);
        keep(md.ormTex, md.ormTexId, "orm", false);
        // An opacity map on a model's material was loaded the model's way up
        // (loadTextureForModel), but the copy is a library material, reloaded
        // by its file's own flip setting -- so it is written out like the
        // model's maps, which keeps it lined up with the base colour.
        if (md.opacityTex) {
            md.opacityTexId = {};
            keep(md.opacityTex, md.opacityTexId, "opacity", false);
        }
        md.fromModel = false;
        md.modelTex.reset();
        md.modelNormalTex.reset();
        md.modelEmissionTex.reset();
    }
    s.materials.push_back(std::move(md));
    s.sel = static_cast<int>(s.materials.size()) - 1;
    std::string msg = "Duplicated as \"" + s.materials.back().name + "\"";
    if (exported > 0)
        msg += " -- " + std::to_string(exported) + " map(s) from the model saved to textures/";
    if (lost > 0)
        msg += " -- " + std::to_string(lost) + " map(s) could not be saved (no project open?)"
               " and will be missing after a reload";
    return msg + ".";
}

// The selected material, drawn: a sphere (or a cube, or a flat tile for how a
// texture repeats) under a studio light. Turned by dragging across it -- any
// drag, nothing to hit precisely -- or by the arrow buttons, or slowly by itself.
//
// A material with a custom shader of its own is drawn by the renderer instead
// (ShaderPreview): matpreview.frag is a shader of the panel's and knows nothing
// of what the user's surface() does -- a lava material came out plain red.
fitzel::rhi::TextureHandle customPreview(const MaterialDef& md, const PanelState& s, int px,
                                         int shape, float yaw) {
    const customshader::Library::Entry* e = s.shaders ? s.shaders->find(md.shaderId) : nullptr;
    if (!e || !e->ok() || e->asset.kind != customshader::Kind::Surface) return {};
    static ShaderPreview prev;
    static std::vector<std::shared_ptr<Texture>> keep;
    keep.clear();
    fitzel::Material m(*e->program);
    // What SceneSubmit gives every material, as far as a preview needs it.
    m.set("uWaterLevel", -1.0e4f).set("uWetness", 0.0f).set("uMeshPaint", 0)
     .set("uReflectivity", md.reflectivity).set("uRoughness", md.roughness)
     .set("uGlass", 0).set("uDoubleSided", md.doubleSided ? 1 : 0).set("uWindowGrid", 0)
     .set("uHasOrmMap", 0).set("uEmission", md.emission).set("uEmissionStrength", md.emissionStrength)
     .set("uHasEmissionMap", 0)
     .set("uAlphaCutout", md.alphaMode == AlphaMode::Cutout ? 1 : 0).set("uAlphaCutoff", md.alphaCutoff);
    if (md.tex) m.set("uColorMode", 2).setTexture("uTexture", *md.tex, 0).set("uTint", md.tint);
    else m.set("uColorMode", 0).set("uAlbedo", md.albedo);
    if (md.normalTex)
        m.setTexture("uNormalMap", *md.normalTex, 1).set("uHasNormalMap", 1)
         .set("uNormalTopDown", md.normalTex->bottomUp() ? 0 : 1);
    else
        m.set("uHasNormalMap", 0);
    customshader::Library::applyToMaterial(*e, md.shaderValues, m,
        [&](AssetId id) { return s.assetDb.loadTexture(id); }, keep);
    static const ShaderPreview::Shape shapes[3] = {ShaderPreview::Shape::Sphere, ShaderPreview::Shape::Cube,
                                                   ShaderPreview::Shape::Plane};
    prev.renderSurface(m, shapes[std::clamp(shape, 0, 2)], px, px, yaw, 18.0f,
                       static_cast<float>(ImGui::GetTime()));
    return prev.texture();
}

void previewBox(const MaterialDef& md, const PanelState& s) {
    static MaterialPreview prev;
    static bool tried = false, spin = false;
    static int  shape = 0;
    static float yaw = 30.0f;
    if (!tried) { tried = true; prev.init(); }
    if (!prev.ready()) { ImGui::TextDisabled("(no preview: the shader did not load)"); return; }

    const float side = std::clamp(ImGui::GetContentRegionAvail().x, 120.0f, 260.0f);
    const int   px   = static_cast<int>(side * ImGui::GetIO().DisplayFramebufferScale.x);
    if (spin) yaw += ImGui::GetIO().DeltaTime * 25.0f;
    fitzel::rhi::TextureHandle tex = md.shaderId.valid()
                                   ? customPreview(md, s, std::max(px, 64), shape, yaw)
                                   : fitzel::rhi::TextureHandle{};
    if (!tex)
        tex = prev.render(md, std::max(px, 64), static_cast<MaterialPreview::Shape>(shape), yaw);
    if (tex) {
        ImGui::Image(fitzel::imTexture(tex), ImVec2(side, side),
                     ImVec2(0, 1), ImVec2(1, 0));
        if (ImGui::IsItemActive()) yaw += ImGui::GetIO().MouseDelta.x * 0.6f;
        ImGui::SetItemTooltip("Drag across to turn it.");
    }
    const char* names[3] = {"Sphere", "Cube", "Tile"};
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine();
        const bool on = shape == i;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(names[i])) shape = i;
        if (on) ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("##turnL", ImGuiDir_Left)) yaw -= 30.0f;
    ImGui::SameLine();
    if (ImGui::ArrowButton("##turnR", ImGuiDir_Right)) yaw += 30.0f;
    ImGui::SameLine();
    ImGui::Checkbox("Turn", &spin);
}

} // namespace

void drawPanel(const PanelState& s) {
    if (!s.show) return;
    if (ImGui::Begin("Materials", &s.show)) {
        if (ImGui::Button("New")) {
            s.sel = static_cast<int>(s.materials.size());
            s.document.addMaterial("Material " + std::to_string(s.materials.size()),
                                 glm::vec3(0.7f), 0.0f, 0.2f);
        }
        static std::string dupStatus;   // what the last Duplicate did
        const bool validSel = s.sel >= 0 && s.sel < static_cast<int>(s.materials.size());
        ImGui::SameLine();
        ImGui::BeginDisabled(!validSel);
        if (ImGui::Button("Duplicate") && validSel) dupStatus = duplicate(s, s.sel);
        ImGui::SetItemTooltip("A copy of the selected material, to change without touching\n"
                              "the original. A model's material becomes a library material\n"
                              "of its own; its maps are saved into the project's textures.");
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool selFromModel = s.sel >= 0 &&
            s.sel < static_cast<int>(s.materials.size()) &&
            s.materials[s.sel].fromModel;
        // Model materials are owned by their model -> not deletable here.
        ImGui::BeginDisabled(s.materials.size() <= 1 || selFromModel);
        if (ImGui::Button("Delete") && s.materials.size() > 1 && !selFromModel) {
            const AssetId removedId = s.materials[s.sel].assetId;
            s.materials.erase(s.materials.begin() + s.sel);
            // Meshes that used it fall back to the first material.
            for (Entity& e : s.entities)
                if (auto* mc = e.components.get<MaterialComponent>();
                    mc && mc->material == removedId)
                    mc->material = s.materials[0].assetId;
            s.sel = glm::clamp(s.sel, 0,
                                static_cast<int>(s.materials.size()) - 1);
        }
        ImGui::EndDisabled();
        if (!dupStatus.empty()) ImGui::TextWrapped("%s", dupStatus.c_str());

        ImGui::Separator();
        const bool matFiltering =
            ui::searchBox("##matFilter", s.filter, s.filterCap);
        // The list and the editor share the window, split by a bar the list's
        // height hangs on: a long library scrolls in its own box instead of
        // pushing the material being edited off the bottom of the window.
        // A thick bar, because it is grabbed by hand -- any drag moves it,
        // nothing has to be hit to the pixel; double-click puts it back.
        static float listH     = 0.0f;   // px; 0 = not sized yet
        static int   shownSel  = -1;     // the selection the list last scrolled to
        const float kBar  = 12.0f;
        const float avail = ImGui::GetContentRegionAvail().y;
        const float minH  = ImGui::GetFrameHeightWithSpacing() * 3.0f;
        if (listH <= 0.0f) listH = std::max(minH, avail * 0.35f);
        listH = std::clamp(listH, minH, std::max(minH, avail - minH - kBar));
        ImGui::BeginChild("##matlist", ImVec2(0.0f, listH), ImGuiChildFlags_None);
        int matShown = 0;
        for (int i = 0; i < static_cast<int>(s.materials.size()); ++i) {
            if (!ui::icontains(s.materials[i].name.c_str(), s.filter)) continue;
            ++matShown;
            const std::string lbl = s.materials[i].name + "##m" + std::to_string(i);
            if (ImGui::Selectable(lbl.c_str(), i == s.sel)) s.sel = shownSel = i;
            // Picked somewhere else (a face in the viewport, the Assets browser):
            // bring its row into view rather than leaving it below the fold.
            if (i == s.sel && s.sel != shownSel) {
                ImGui::SetScrollHereY(0.5f);
                shownSel = s.sel;
            }
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem("Duplicate")) dupStatus = duplicate(s, i);
                ImGui::EndPopup();
            }
            // Draggable, with the same GUID payload the Assets browser sends: the
            // viewport drops it onto whatever is under the cursor -- one face of a
            // modelled mesh, or the whole object. A material is a thing you point
            // at here and want over there, and this is the shortest way to say so.
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                const std::string g = s.materials[i].assetId.toString();
                ImGui::SetDragDropPayload("ASSET_GUID", g.data(), g.size());
                ImGui::TextUnformatted(s.materials[i].name.c_str());
                ImGui::EndDragDropSource();
            }
        }
        // Say what the filter is holding back rather than leaving an
        // empty list to be read as an empty library. The editor below
        // keeps showing the SELECTED material even when the filter
        // hides its row -- typing in the box must not throw away the
        // thing you were editing.
        if (matFiltering)
            ui::hint("%d of %d materials match \"%s\".", matShown,
                     static_cast<int>(s.materials.size()), s.filter);
        ImGui::EndChild();

        ImGui::InvisibleButton("##matsplit", ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x), kBar));
        const bool barHot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (ImGui::IsItemActive()) listH += ImGui::GetIO().MouseDelta.y;
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) listH = 0.0f;
        if (barHot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        ImGui::SetItemTooltip("Drag to give the list or the editor more room.\nDouble-click: back to the default.");
        {
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            const float  y = (a.y + b.y) * 0.5f;
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(a.x, y - (barHot ? 2.0f : 1.0f)), ImVec2(b.x, y + (barHot ? 2.0f : 1.0f)),
                ImGui::GetColorU32(barHot ? ImGuiCol_SeparatorActive : ImGuiCol_Separator));
        }

        ImGui::BeginChild("##matedit", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
        if (s.sel >= 0 && s.sel < static_cast<int>(s.materials.size())) {
            MaterialDef& md = s.materials[s.sel];
            char mbuf[64];
            std::snprintf(mbuf, sizeof(mbuf), "%s", md.name.c_str());
            if (ImGui::InputText("Name", mbuf, sizeof(mbuf))) md.name = mbuf;
            if (md.fromModel)
                ImGui::TextDisabled("From model (edits are saved with "
                                    "the scene, not as a .fmat)");
            previewBox(md, s);
            ImGui::Separator();
            // A textured material samples its base-colour map, so the
            // flat albedo would do nothing; it gets a tint multiplied
            // over the map instead (white = the map untouched).
            if (md.tex)
                ImGui::ColorEdit3("Tint", &md.tint.x);
            else
                ImGui::ColorEdit3("Albedo", &md.albedo.x);
            ImGui::SliderFloat("Reflectivity", &md.reflectivity, 0.0f, 1.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Metalness. 0 = paint, plastic, stone (4%% reflection,\n"
                                  "rising at grazing angles). 1 = metal: the reflection\n"
                                  "takes the colour and the diffuse goes away.");
            ImGui::SliderFloat("Roughness", &md.roughness, 0.0f, 1.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Size of every highlight and blur of every reflection.\n"
                                  "0 = polished, 0.5 = satin, 1 = chalk.");
            // Glass decides its own transmission from the index of refraction,
            // so the slider would be a second answer to a question already
            // answered -- and the one that used to have to be turned down before
            // a pane looked like glass at all.
            ImGui::BeginDisabled(md.glass);
            ImGui::SliderFloat("Opacity", &md.opacity, 0.0f, 1.0f);
            ImGui::EndDisabled();
            if (md.glass) ImGui::TextDisabled("(glass transmits by its index, not by this)");
            // Texture-alpha handling ("transparency map"). Cutout
            // masks (hard edges); Blend alpha-blends (soft/glassy).
            const char* alphaModes[] = { "Opaque", "Cutout", "Blend" };
            int am = static_cast<int>(md.alphaMode);
            if (ImGui::Combo("Alpha mode", &am, alphaModes, 3))
                md.alphaMode = static_cast<AlphaMode>(am);
            if (md.alphaMode == AlphaMode::Cutout)
                ImGui::SliderFloat("Cutoff", &md.alphaCutoff, 0.0f, 1.0f);
            if (md.alphaMode != AlphaMode::Opaque && !md.tex)
                ImGui::TextDisabled("(needs a base texture with an alpha channel)");
            // Both sides drawn and lit: leaves, gratings, fences, cloth, and
            // walls modelled as a single plane.
            ImGui::Checkbox("Double sided", &md.doubleSided);
            // Off for what only shines: a sun disc, a star dome around the
            // whole scene (which would otherwise eclipse the sun).
            ImGui::Checkbox("Casts shadows", &md.castsShadow);
            ImGui::Checkbox("Glass", &md.glass);
            if (md.glass) {
                ImGui::Indent();
                // The index of refraction is the whole material: it sets how
                // much light bounces off head-on (4% at 1.5, 17% at 2.4) and how
                // far what is behind the pane shifts. One number, both effects,
                // and it is a number real glass HAS -- which is why the presets
                // are named after the substance rather than after a look.
                ImGui::SliderFloat("Index of refraction", &md.ior, 1.0f, 3.0f, "%.3f");
                const struct { const char* name; float n; } kIor[] = {
                    {"Water 1.33", 1.333f}, {"Window 1.52", 1.52f},
                    {"Sapphire 1.77", 1.77f}, {"Diamond 2.42", 2.417f},
                };
                for (int i = 0; i < 4; ++i) {
                    if (i) ImGui::SameLine();
                    if (ImGui::SmallButton(kIor[i].name)) md.ior = kIor[i].n;
                }
                ImGui::SliderFloat("Thickness", &md.thickness, 0.0f, 1.0f, "%.3f m");
                ImGui::TextDisabled("How far the image behind it shifts. 0 is a\n"
                                    "pane you look straight through.");
                ImGui::TextDisabled("Albedo tints what comes through; white is clear.");
                ImGui::Unindent();
            }
            // Emission: self-illumination (glow). Colour + strength apply
            // to all materials; the optional emission-map slot (below,
            // file-backed materials only) restricts the glow to its texels.
            ImGui::ColorEdit3("Emission", &md.emission.x);
            ImGui::SliderFloat("Emission strength", &md.emissionStrength,
                               0.0f, 8.0f);
            if (md.emission != glm::vec3(0.0f))
                ImGui::TextDisabled("Strength >~1.5 makes the glow bloom "
                                    "into the surroundings.");
            // When it glows: a city map on a planet only at night, an
            // atmosphere only in daylight.
            {
                const char* kWhen[] = {"Always", "In the dark (night side)",
                                       "In sunlight (day side)"};
                md.emissionLight = std::clamp(md.emissionLight, 0, 2);
                ImGui::Combo("Glows", &md.emissionLight, kWhen, 3);
            }
            // Fresnel rim: the glow (and a Blend material's opacity) gathers
            // at the silhouette.
            ImGui::SliderFloat("Rim", &md.rimPower, 0.0f, 8.0f,
                               md.rimPower > 0.0f ? "%.2f" : "off");
            if (md.rimPower > 0.0f) {
                ImGui::SliderFloat("Rim soft edge", &md.rimEdge, 0.0f, 1.0f, "%.2f");
                ImGui::TextDisabled("Glow and opacity gather at the silhouette:\n"
                                    "an atmosphere, a force field, a hologram.");
            }
            // Texture slots (base colour / normal / emission). Drop a
            // Texture asset from the Assets browser on one to bind it;
            // hover the swatch for a big preview. A model material
            // starts out on the maps the model shipped -- "Model" puts
            // one back, "Clear" empties the slot. Bound textures persist
            // by GUID: into the .fmat for library materials, into the
            // scene's model-material overrides for model-owned ones.
            // Returns true on the frame a texture is dropped into the slot.
            auto mapSlot = [&](const char* label, const char* tag,
                               std::shared_ptr<Texture>& tex,
                               AssetId& texId,
                               const std::shared_ptr<Texture>& shipped) {
                bool bound = false;
                std::string slot = "(none)";
                if (texId.valid()) {
                    const AssetDatabase::Entry* te = s.assetDb.entry(texId);
                    slot = te ? te->relPath : texId.toString();
                } else if (tex) {
                    slot = "(from model)";
                }
                ImGui::Text("%s", label);
                ImGui::SameLine(140.0f);
                s.texSwatch(tex, texId);
                if (tex && tex->isValid() && ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    ImGui::Image(fitzel::imTexture(tex->id()), ImVec2(256.0f, 256.0f));
                    ImGui::Text("%d x %d", tex->width(), tex->height());
                    ImGui::EndTooltip();
                }
                ImGui::Button((slot + "##" + tag).c_str());
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* pl =
                            ImGui::AcceptDragDropPayload("ASSET_GUID")) {
                        const AssetId gid = AssetId::fromString(std::string(
                            static_cast<const char*>(pl->Data), pl->DataSize));
                        if (s.assetDb.typeForId(gid) == AssetType::Texture) {
                            texId = gid;
                            // On a model's material, the way the model's own
                            // maps are the right way up (loadTextureForModel):
                            // flipped for a primitive, it stood on its head.
                            tex   = md.fromModel ? s.assetDb.loadTextureForModel(gid)
                                                 : s.assetDb.loadTexture(gid);
                            bound = true;
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                if (texId.valid() || tex) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton(
                            (std::string("Clear##") + tag).c_str())) {
                        texId = {};
                        tex.reset();
                    }
                }
                if (shipped && tex != shipped) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton(
                            (std::string("Model##") + tag).c_str())) {
                        texId = {};
                        tex   = shipped;
                    }
                }
                return bound;
            };
            mapSlot("Base texture:", "texslot", md.tex, md.texId,
                    md.modelTex);
            // One source per slot: a texture dropped on the base slot
            // wins over a video or a camera that was bound there.
            if (md.texId.valid() && md.videoId.valid()) md.videoId = {};
            if (md.texId.valid()) md.cameraName.clear();
            // Video slot: drop a .fvid asset (an mp4 dropped on the
            // Assets panel is transcoded into one). It feeds the same
            // base-colour slot as the texture above, so binding one
            // clears the other -- the frame loop then points md.tex
            // at the playing texture and keeps it there.
            {
                std::string vslot = "(none)";
                if (md.videoId.valid()) {
                    const AssetDatabase::Entry* ve =
                        s.assetDb.entry(md.videoId);
                    vslot = ve ? ve->relPath : md.videoId.toString();
                }
                ImGui::Text("Video:");
                ImGui::SameLine(140.0f);
                ImGui::Button((vslot + "##vidslot").c_str());
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* pl =
                            ImGui::AcceptDragDropPayload("ASSET_GUID")) {
                        const AssetId gid = AssetId::fromString(std::string(
                            static_cast<const char*>(pl->Data), pl->DataSize));
                        if (s.assetDb.typeForId(gid) == AssetType::Video) {
                            md.videoId = gid;
                            md.texId   = {};   // same slot, one source
                            md.cameraName.clear();
                            md.tex.reset();    // rebound next frame
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                if (md.videoId.valid()) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Clear##vidslot")) {
                        md.videoId = {};
                        md.tex.reset();
                    }
                    if (auto v = s.videos.get(s.assetDb, md.videoId)) {
                        ui::hint("%d x %d, %d frames at %.0f fps "
                                 "(%.1f s, loops)",
                                 v->width(), v->height(),
                                 v->frameCount(), v->fps(),
                                 v->duration());
                    } else {
                        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f),
                                           "This video won't open.");
                    }
                }
            }
            // Camera slot: what a camera of the scene sees, live -- a monitor,
            // a security screen, a mirror (CameraTexture.hpp). The base-colour
            // slot once more, so picking a camera clears the texture and the
            // video; the frame loop then points md.tex at the picture.
            {
                ImGui::Text("Camera:");
                ImGui::SameLine(140.0f);
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::BeginCombo("##camslot", md.cameraName.empty() ? "(none)" : md.cameraName.c_str())) {
                    if (ImGui::Selectable("(none)", md.cameraName.empty()) && !md.cameraName.empty()) {
                        md.cameraName.clear();
                        md.tex = md.modelTex;   // what the slot had before: a model's own map, or none
                        if (!md.emissionTexId.valid()) md.emissionTex = md.modelEmissionTex;
                    }
                    for (const Entity& e : s.entities) {
                        if (!e.components.get<CameraComponent>()) continue;
                        const bool on = e.name == md.cameraName;
                        if (ImGui::Selectable((e.name + "##cam" + std::to_string(e.id)).c_str(), on) && !on) {
                            md.cameraName = e.name;
                            md.texId      = {};
                            md.videoId    = {};
                            md.tex.reset();   // the picture, from the next frame on
                            // A screen shines: white emission, unless it has a colour already.
                            if (md.cameraGlow && md.emission == glm::vec3(0.0f)) {
                                md.emission         = glm::vec3(1.0f);
                                md.emissionStrength = 1.0f;
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SetItemTooltip("Show what this camera sees on everything wearing the\n"
                                      "material: a monitor, a security screen, a mirror.");
                if (!md.cameraName.empty()) {
                    // The picture's size: its shape should be the surface's.
                    static const glm::ivec2 kSizes[] = {{640, 360}, {1280, 720}, {1920, 1080},
                                                        {640, 480}, {512, 512}, {1024, 1024}};
                    static const char* kSizeNames[] = {"640 x 360 (16:9)",  "1280 x 720 (16:9)",
                                                       "1920 x 1080 (16:9)", "640 x 480 (4:3)",
                                                       "512 x 512 (square)", "1024 x 1024 (square)"};
                    char cur[48];
                    std::snprintf(cur, sizeof cur, "%d x %d", md.cameraSize.x, md.cameraSize.y);
                    for (int k = 0; k < 6; ++k)
                        if (kSizes[k] == md.cameraSize) std::snprintf(cur, sizeof cur, "%s", kSizeNames[k]);
                    ImGui::Text("Picture:");
                    ImGui::SameLine(140.0f);
                    ImGui::SetNextItemWidth(220.0f);
                    if (ImGui::BeginCombo("##camsize", cur)) {
                        for (int k = 0; k < 6; ++k)
                            if (ImGui::Selectable(kSizeNames[k], kSizes[k] == md.cameraSize))
                                md.cameraSize = kSizes[k];
                        ImGui::EndCombo();
                    }
                    ImGui::SetItemTooltip("Pick the shape of the surface (a 16:9 screen, a square\n"
                                          "mirror); bigger is sharper and costs more.");
                    bool glow = md.cameraGlow;
                    if (ImGui::Checkbox("Shines like a screen##camglow", &glow)) {
                        md.cameraGlow = glow;
                        if (glow && md.emission == glm::vec3(0.0f)) {
                            md.emission         = glm::vec3(1.0f);
                            md.emissionStrength = 1.0f;
                        }
                    }
                    ImGui::SetItemTooltip("The picture lights the surface up (emission), so it\n"
                                          "is seen in the dark; off, it is lit like paint.");
                    bool found = false;
                    for (const Entity& e : s.entities)
                        if (e.name == md.cameraName && e.components.get<CameraComponent>()) found = true;
                    if (found)
                        ui::hint("Live, up to 30 pictures a second. The camera is found by\n"
                                 "its name, in whichever scene is open.");
                    else
                        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f),
                                           "No camera called \"%s\" in this scene.", md.cameraName.c_str());
                }
            }
            mapSlot("Normal map:", "nrmslot", md.normalTex, md.normalTexId,
                    md.modelNormalTex);
            mapSlot("Emission map:", "emslot", md.emissionTex,
                    md.emissionTexId, md.modelEmissionTex);
            // Opacity: a grey image, white solid and black gone. Dropping
            // the first one on an opaque material makes it a Cutout -- an
            // opacity map on a surface that ignores alpha does nothing,
            // and that is not what anyone dropping one wants.
            if (mapSlot("Opacity map:", "opslot", md.opacityTex,
                        md.opacityTexId, nullptr) &&
                md.alphaMode == AlphaMode::Opaque)
                md.alphaMode = AlphaMode::Cutout;
            if (md.opacityTex)
                ImGui::TextDisabled("White is solid, black is see-through. Replaces the\n"
                                    "base texture's alpha; Cutout for hard edges (hair,\n"
                                    "leaves), Blend for soft ones.");
            ImGui::TextDisabled("Reflectivity mirrors the scene (env probe).");

            // A shader of its own: the material's values above are what its
            // surface() starts from, the parameters below are this material's.
            if (s.shaders && ui::header("Shader", ImGuiTreeNodeFlags_DefaultOpen)) {
                shaderui::shaderCombo("##matshader", *s.shaders, customshader::Kind::Surface,
                                      md.shaderId, /*allowNone=*/true,
                                      ImGui::GetContentRegionAvail().x - 150.0f);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("A shader of your own: it decides per pixel what this\n"
                                      "material is (colour, normal, roughness, metal, glow,\n"
                                      "opacity). Lighting, shadows, reflections and fog stay\n"
                                      "the renderer's.");
                ImGui::SameLine();
                if (md.shaderId.valid()) {
                    if (ImGui::Button("Edit...##editshader") && s.editShader) s.editShader(md.shaderId);
                } else if (s.newShader) {
                    if (ImGui::Button("New shader...##newshader")) {
                        const fitzel::AssetId id = s.newShader(md.name);
                        if (id.valid()) {
                            md.shaderId = id;
                            if (s.editShader) s.editShader(id);
                        }
                    }
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Make a shader for this material (in the project's\n"
                                          "shaders/ folder) and open it in the Shader Editor.");
                }
                if (const customshader::Library::Entry* e =
                        md.shaderId.valid() ? s.shaders->find(md.shaderId) : nullptr) {
                    shaderui::status(e);
                    shaderui::params(e->params, md.shaderValues, s.assetDb, "matshaderparams");
                } else if (md.shaderId.valid()) {
                    ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f),
                                       "The shader file is missing: drawn as a standard material.");
                }
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

} // namespace materialsui
