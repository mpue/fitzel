#include "InspectorPanel.hpp"

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <imgui.h>

#include <fitzel/asset/AssetTypes.hpp>

#include "CameraSystem.hpp"
#include "Command.hpp"
#include "Component.hpp"
#include "Behaviour.hpp"
#include "Document.hpp"
#include "GliderTool.hpp"
#include "ModelLibrary.hpp"
#include "ModifierPanel.hpp"
#include "MultiShot.hpp"
#include "ParticleSystem.hpp"
#include "PrefabSystem.hpp"
#include "ProcGraph.hpp"
#include "Pictogram.hpp"
#include "PropertyMeta.hpp"
#include "RaceGrid.hpp"
#include "RoadSet.hpp"
#include "ScriptSystem.hpp"
#include "SongSystem.hpp"
#include "SynthSystem.hpp"
#include "TimelinePanel.hpp"   // the key diamond, shared with the Timeline
#include <fitzel/world/Terrain.hpp>
#include "CustomShader.hpp"
#include "ShaderParamsUi.hpp"
#include "UiStyle.hpp"
#include "VehicleTool.hpp"

namespace inspectorui {

namespace {

// A script's text parameter whose default names a sound file (by its
// extension) -- decided on the default, so picking "(none)" keeps the picker.
bool isSoundParam(const std::vector<ScriptParam>& defs, const std::string& name) {
    for (const ScriptParam& d : defs)
        if (d.name == name && d.type == ScriptParam::Type::String)
            return fitzel::assetTypeForExtension(std::filesystem::path(d.str).extension().string()) ==
                   fitzel::AssetType::Sound;
    return false;
}

// The number parameter called `name`, or `fallback`.
float paramNumber(const std::vector<ScriptParam>& params, const std::string& name, double fallback) {
    for (const ScriptParam& p : params)
        if (p.name == name && p.type == ScriptParam::Type::Number) return static_cast<float>(p.num);
    return static_cast<float>(fallback);
}

// What a sound parameter's Volume and Pitch are named after: DoorSound -> Door.
std::string soundStem(const std::string& name) {
    const std::string tail = "Sound";
    if (name.size() > tail.size() && name.compare(name.size() - tail.size(), tail.size(), tail) == 0)
        return name.substr(0, name.size() - tail.size());
    return name;
}

// One metadata-driven field, with its keyframe diamond in front of it.
//
// The diamond leads rather than trails because it is a column: down the length
// of a component card the marks line up, and which properties are animated is
// one glance rather than a read. `comp` is the component's typeId, or "" when
// the field belongs to the entity itself.
// The clip the diamonds write into: whichever the Timeline is showing.
anim::Clip& editedClip(const PanelState& s) {
    if (s.clips.empty()) s.clips.push_back(anim::Clip{});
    s.editClip = std::clamp(s.editClip, 0, static_cast<int>(s.clips.size()) - 1);
    return s.clips[s.editClip];
}

void animProp(const PanelState& s, const Property& pr, void* owner, const char* comp) {
    anim::Clip& clip = editedClip(s);
    const bool keyable = anim::isAnimatable(pr.kind) && s.sel.valid();
    int eid = -1;
    if (keyable) {
        eid = s.entities[s.sel.index()].id;
        const bool animated = anim::isAnimated(clip, eid, comp, pr);
        const bool keyed    = animated &&
                              anim::isKeyedAt(clip, eid, comp, pr, s.animPlayer.time);
        if (timelineui::keyDiamond(pr.key.c_str(), animated, keyed)) {
            if (keyed) anim::unkeyProperty(clip, eid, comp, pr, s.animPlayer.time);
            else       anim::keyProperty(clip, eid, comp, pr, owner, s.animPlayer.time);
            s.history.touch();
        }
        ImGui::SameLine();
    } else {
        // Text has no in-between value and so cannot be keyed. It still gets the
        // gutter: a field that shifted left by twenty pixels would read as a
        // different kind of field rather than as one you cannot animate.
        ImGui::Dummy(ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
        ImGui::SameLine();
    }

    const bool edited = drawProperty(pr, owner);

    // Auto-key: an edit to an ALREADY ANIMATED property is the keyframe.
    //
    // Both halves of that matter. Recording the edit is what makes posing work
    // at all: with the timeline previewing, the clip owns the property and would
    // otherwise overwrite the drag before it was drawn -- the object springing
    // back to its keyed pose with nothing on screen to explain it. And limiting
    // it to properties that are already animated is what makes it safe to leave
    // on: nudging a slider can re-pose a move that exists, never start one by
    // accident. Beginning an animation stays a deliberate press of the diamond.
    if (edited && keyable && s.autoKey && anim::isAnimated(clip, eid, comp, pr)) {
        anim::keyProperty(clip, eid, comp, pr, owner, s.animPlayer.time);
        s.history.touch();
    }
}

// --- The Synth card -------------------------------------------------------------

// The project's files of one kind under content/<folder>/, by name -- what the
// Synth panel saves patches as and where songs are put. Read from disk only
// while the combo is open.
std::vector<std::string> projectFiles(const std::string& projectFile, const char* folder,
                                      std::initializer_list<const char*> exts) {
    std::vector<std::string> out;
    if (projectFile.empty()) return out;
    const std::filesystem::path dir =
        std::filesystem::path(projectFile).parent_path() / "content" / folder;
    std::error_code ec;
    for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
        if (!de.is_regular_file(ec)) continue;
        std::string ext = de.path().extension().string();
        for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        for (const char* e : exts)
            if (ext == e) out.push_back(de.path().filename().string());
    }
    std::sort(out.begin(), out.end());
    return out;
}

// A combo over those files. A name that is not there is said so, the same
// way the sound pickers do it: a missing file looks like a working one until
// Play, and then it is silence.
void fileCombo(const char* label, std::string& field, const std::string& projectFile,
               const char* folder, std::initializer_list<const char*> exts) {
    if (ImGui::BeginCombo(label, field.empty() ? "(none)" : field.c_str())) {
        if (ImGui::Selectable("(none)", field.empty())) field.clear();
        const std::vector<std::string> names = projectFiles(projectFile, folder, exts);
        for (const std::string& n : names)
            if (ImGui::Selectable(n.c_str(), field == n)) field = n;
        if (names.empty())
            ImGui::TextDisabled("Nothing in content/%s yet", folder);
        ImGui::EndCombo();
    }
    if (!field.empty() && !projectFile.empty()) {
        std::filesystem::path f = std::filesystem::path(projectFile).parent_path() /
                                  "content" / folder / field;
        std::error_code ec;
        if (!std::filesystem::exists(f, ec) && !f.has_extension()) {
            f += *exts.begin();
        }
        if (!std::filesystem::exists(f, ec))
            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f), "Missing: content/%s/%s",
                               folder, field.c_str());
    }
}

void synthCard(const PanelState& s, SynthComponent& sy, int id) {
    fileCombo("Patch", sy.patch, s.currentProject, "patches", {".json"});
    fileCombo("MIDI song", sy.midi, s.currentProject, "midi", {".mid", ".midi"});
    for (const Property& pr : sy.props())
        if (pr.key != "patch" && pr.key != "midi" && pr.key != "voices" && pr.key != "channel")
            animProp(s, pr, &sy, sy.typeId());

    // Whole numbers with a plus and a minus, never a drag (UiStyle.hpp).
    float voices = static_cast<float>(sy.voices);
    if (ui::stepper("##synthVoices", voices, 1.0f, 1.0f, 32.0f, "%.0f voices"))
        sy.voices = static_cast<int>(voices);
    float channel = static_cast<float>(sy.channel);
    if (ui::stepper("##synthChannel", channel, 1.0f, 0.0f, 16.0f,
                    sy.channel == 0 ? "all channels" : "channel %.0f"))
        sy.channel = static_cast<int>(channel);

    // Hear it here, without entering Play. Reloads the files, so an edit saved
    // from the Synth panel is what plays.
    if (!s.synths) return;
    const bool running = s.synths->running(id);
    if (picto::button("##synthPreview", picto::Icon::Play, "Play it here",
                      !sy.patch.empty(), running))
        s.synths->play(id, true);
    ImGui::SameLine();
    if (picto::button("##synthStop", picto::Icon::Stop, "Stop", running))
        s.synths->stop(id);
    if (!s.synths->lastError().empty() && !running) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f), "%s",
                           s.synths->lastError().c_str());
    }
}


void songCard(const PanelState& s, SongPlayerComponent& sp, int id) {
    fileCombo("Song", sp.song, s.currentProject, "songs", {".json"});
    for (const Property& pr : sp.props())
        if (pr.key != "song") animProp(s, pr, &sp, sp.typeId());
    if (s.openSong) {
        ImGui::BeginDisabled(sp.song.empty());
        if (ImGui::Button("Edit in the Song Sequencer")) s.openSong(sp.song);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Open this song in View > Assets > Song Sequencer");
    }
    // Hear it here, without entering Play. Reads the file again, so what the
    // sequencer saved last is what plays.
    if (!s.songs) return;
    const bool running = s.songs->playing(id);
    if (picto::button("##songPreview", picto::Icon::Play, "Play it here", !sp.song.empty(), running))
        s.songs->play(id, true);
    ImGui::SameLine();
    if (picto::button("##songStop", picto::Icon::Stop, "Stop", running)) s.songs->stop(id);
    if (running) {
        int bar = 0, beat = 0;
        s.songs->barBeat(id, bar, beat);
        ImGui::SameLine();
        ImGui::TextDisabled("bar %d, beat %d", bar, beat);
    } else if (!s.songs->lastError().empty()) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f), "%s", s.songs->lastError().c_str());
    }
}

} // namespace

void drawPanel(const PanelState& s) {
    if (!ImGui::Begin("Inspector")) { ImGui::End(); return; }

    if (s.sel.valid()) {
        Entity& b = s.entities[s.sel.index()];
        // Undo transaction: snapshot this entity's subtree before any
        // widget below mutates it (committed at the block's end).
        const std::vector<int> inspFrameIds   = s.collectSubtreeIds(b.id);
        std::vector<Entity>    inspFrameStart = s.snapshotEntities(inspFrameIds);
        // Set true when the Camera branch below sets the Main Camera via
        // setMainCamera(): that pushes its own multi-camera undo step, so
        // the per-entity edit wrapper must not also log this frame.
        bool                   mainCamJustSet = false;
        ui::sectionText(entityTypeName(b.type));

        // Auto-generated fields: the property table (PropertyMeta.hpp)
        // declares each field once -> the right widget, range and
        // visibility fall out here. Adding a field is a table entry.
        for (const Property& pr : entityProperties()) {
            if (!(pr.typeMask & typeBit(b.type))) continue;
            if (pr.visible && !pr.visible(&b)) continue;
            // Children follow center/rotation edits automatically
            // (resolveHierarchy); no per-field side effects left.
            animProp(s, pr, &b, "");
        }

        if (b.type == EntityType::Sun) {
            ImGui::SliderFloat("Time of day", &s.timeOfDay, 0.0f, 24.0f, "%.1f h");
            ImGui::SameLine();
            ImGui::Checkbox("Pause", &s.timePaused);
            ImGui::TextDisabled("The sun drives the sky and casts shadows.");
        } else {
            // --- Bespoke fields (enumerate project state) ------------
            if (auto* mdl = b.components.get<ModelComponent>()) {
                LoadedModel* lm = s.models.byId(mdl->modelId);
                ImGui::Text("Model: %s", lm ? lm->name.c_str() : "(missing)");
            }
            ImGui::Text("Parent: %s",
                        b.parent < 0 ? "(root)" : ("id " + std::to_string(b.parent)).c_str());
            if (ImGui::Button("Drop to ground"))
            {
                const glm::mat4 pw = s.parentWorldMat(b);
                s.setWorld(b, glm::vec3(b.center.x,
                    s.streamer.heightAt(b.center.x, b.center.z) + b.half.y,
                    b.center.z), b.rotation, b.parent >= 0 ? &pw : nullptr);
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(b.parent < 0);
            if (ImGui::Button("Unparent")) { b.parent = -1; s.rebaseLocal(b, nullptr); }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Delete##insp")) s.deleteEntity(s.sel.index());
        }
        // Components: optional attached capabilities. Each renders from
        // its own metadata; add/remove is open via the type registry.
        // (Re-fetch: Delete##insp above may have cleared the selection.)
        int unpackReq = -1;   // done after the cards: it removes one of them
        int bakeReq   = -1;   // the same: baking takes the Procedural card away
        // A parameter of the Procedural card changed: the Procedural window
        // banked that step (with the prefabs it placed), not this wrapper.
        bool procOwned = false;
        if (s.sel.valid()) {
            Entity& be = s.entities[s.sel.index()];
            ui::sectionText("Components");
            for (std::size_t ci = 0; ci < be.components.items.size(); ++ci) {
                ComponentBase* c = be.components.items[ci].get();
                ImGui::PushID(static_cast<int>(ci));
                // Each component is a collapsible card: a semibold
                // header bar you can fold away (its background makes the
                // component's extent obvious), with a right-aligned X to
                // detach it. Folding keeps a busy inspector readable.
                bool addable = true;
                for (const auto& t : components::registry())
                    if (t.typeId == c->typeId()) { addable = t.addable; break; }
                const bool open = ui::header(c->displayName(),
                    ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
                // X (detach) sitting on the right of the header bar.
                // Engine-managed components (Sun) can't be removed.
                bool remove = false;
                if (addable) {
                    const float xW = ImGui::GetFrameHeight();
                    ImGui::SameLine(ImGui::GetContentRegionMax().x - xW);
                    remove = ImGui::SmallButton("X");
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Remove this component");
                }
                if (open) {
                    ImGui::Indent();
                if (dynamic_cast<PrefabComponent*>(c)) {
                    ImGui::TextWrapped("Placed from a prefab. Unpacking makes the whole "
                                       "instance ordinary objects, no longer counted as "
                                       "copies of it.");
                    if (s.unpackPrefab && ImGui::Button("Unpack Prefab")) unpackReq = be.id;
                }
                if (s.cadCard && (std::strcmp(c->typeId(), "cad_design") == 0 ||
                                  std::strcmp(c->typeId(), "cad_body") == 0)) {
                    // A parametric part's: its parameters, set right here.
                    s.cadCard(be.id);
                } else if (dynamic_cast<ProcMadeComponent*>(c)) {
                    ui::hint("Placed here by the procedural graph of its parent (a\n"
                             "Prefab node). The next change to that graph puts it\n"
                             "down afresh: changes belong in the graph.");
                } else if (auto* pgc = dynamic_cast<ProcGraphComponent*>(c)) {
                    // A graph is edited in its own window; the card shows the
                    // controls its author laid out (its parameters), says what
                    // it is and opens that window.
                    if (s.procParams && s.procParams(be.id)) procOwned = true;
                    const proc::Node* out = pgc->graph.find(pgc->graph.output);
                    ui::hint("A node graph with %zu nodes; the mesh is cooked from\n"
                             "\"%s\". Removing this keeps the mesh as it is now.",
                             pgc->graph.nodes.size(), out ? out->name.c_str() : "(nothing)");
                    if (s.showProcedural && ImGui::Button("Open node graph"))
                        *s.showProcedural = true;
                    if (s.bakeProcedural) {
                        if (s.showProcedural) ImGui::SameLine();
                        if (ImGui::Button("Bake to mesh")) bakeReq = be.id;
                        ImGui::SetItemTooltip("Fix the object as it is now: it keeps this mesh and\n"
                                              "loses the graph. Prefabs the graph placed stay as\n"
                                              "ordinary objects. Undo brings the graph back.");
                    }
                } else if (auto* msc = dynamic_cast<ModifierStackComponent*>(c)) {
                    // The stack is a list, not a property list: its own card.
                    modifierui::card(*msc, be, s.entities);
                } else if (auto* sc = dynamic_cast<ScriptComponent*>(c)) {
                    // Bespoke picker: enumerate the project's .lua and .cs files.
                    std::vector<std::string> luaFiles = s.listScripts();
                    const std::string cur = sc->file.empty() ? "(none)" : sc->file;
                    ImGui::SetNextItemWidth(-60.0f);
                    if (ImGui::BeginCombo("##scriptfile", cur.c_str())) {
                        if (ImGui::Selectable("(none)", sc->file.empty())) sc->file.clear();
                        for (const std::string& f : luaFiles)
                            if (ImGui::Selectable(f.c_str(), sc->file == f)) sc->file = f;
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(sc->file.empty());
                    if (ImGui::Button("Edit##scr")) s.openScript(sc->file);
                    ImGui::EndDisabled();
                    const bool scriptMissing = !sc->file.empty() &&
                        std::find(luaFiles.begin(), luaFiles.end(), sc->file) == luaFiles.end();
                    if (scriptMissing)
                        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f),
                            "Missing: s.scripts/%s", sc->file.c_str());
                    else {
                        const bool cs = std::filesystem::path(sc->file).extension() == ".cs";
                        std::string err = cs ? (s.csharpError ? s.csharpError() : std::string())
                                             : s.scripts.lastError();
                        // The card has room for the message, not the stack trace.
                        if (const std::size_t nl = err.find('\n'); nl != std::string::npos)
                            err.resize(nl);
                        if (!err.empty())
                            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f),
                                               "Script error: %s", err.c_str());
                    }
                    // --- Exported parameters: the script's module-level
                    // globals (see ScriptParam). Each is a persisted,
                    // editable field whose value overrides the script's
                    // default when Play starts.
                    if (!sc->file.empty() && !scriptMissing) {
                        const ScriptParamScan& scan = s.scanScriptParams(sc->file);
                        if (!scan.ok) {
                            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f),
                                "Parameters unavailable: %s", scan.err.c_str());
                        } else if (!scan.defs.empty()) {
                            ImGui::Separator();
                            ImGui::TextDisabled("Script parameters");
                            // Reconcile the stored overrides with the
                            // current globals: keep a matching value, seed
                            // a new one from its default, drop the gone.
                            // (Idempotent, so it doesn't churn undo.)
                            std::vector<ScriptParam> merged;
                            merged.reserve(scan.defs.size());
                            for (const ScriptParam& def : scan.defs) {
                                const ScriptParam* prev = nullptr;
                                for (const ScriptParam& sp : sc->params)
                                    if (sp.sameShape(def)) { prev = &sp; break; }
                                merged.push_back(prev ? *prev : def);
                            }
                            sc->params = std::move(merged);
                            for (ScriptParam& sp : sc->params) {
                                ImGui::PushID(sp.name.c_str());
                                switch (sp.type) {
                                    case ScriptParam::Type::Number: {
                                        float v = static_cast<float>(sp.num);
                                        if (ImGui::DragFloat(sp.name.c_str(), &v, 0.1f))
                                            sp.num = v;
                                        break;
                                    }
                                    case ScriptParam::Type::Bool:
                                        ImGui::Checkbox(sp.name.c_str(), &sp.b);
                                        break;
                                    case ScriptParam::Type::String: {
                                        // A text whose default in the script
                                        // names a sound file is a sound: the
                                        // picker every sound field has, and a
                                        // Preview at the numbers named like it
                                        // (DoorSound -> DoorVolume, DoorPitch).
                                        // Preview leads, as the keyframe
                                        // diamonds do, and the picker gives up
                                        // its width: the row stays as wide as
                                        // the others.
                                        if (isSoundParam(scan.defs, sp.name)) {
                                            ImGui::BeginDisabled(sp.str.empty() || !s.playCue);
                                            if (ImGui::Button("Preview")) {
                                                const std::string stem = soundStem(sp.name);
                                                s.playCue(sp.str, paramNumber(sc->params, stem + "Volume", 1.0),
                                                          paramNumber(sc->params, stem + "Pitch", 1.0));
                                            }
                                            ImGui::EndDisabled();
                                            const float used = ImGui::GetItemRectSize().x +
                                                               ImGui::GetStyle().ItemSpacing.x;
                                            ImGui::SameLine();
                                            ImGui::SetNextItemWidth(std::max(60.0f, ImGui::CalcItemWidth() - used));
                                            s.soundPickerCombo(sp.name.c_str(), sp.str);
                                            break;
                                        }
                                        char buf[128];
                                        std::snprintf(buf, sizeof(buf), "%s", sp.str.c_str());
                                        if (ImGui::InputText(sp.name.c_str(), buf, sizeof(buf)))
                                            sp.str = buf;
                                        break;
                                    }
                                    case ScriptParam::Type::Vec3:
                                        ImGui::DragFloat3(sp.name.c_str(), &sp.vec.x, 0.1f);
                                        break;
                                    case ScriptParam::Type::Color:
                                        ImGui::ColorEdit3(sp.name.c_str(), &sp.vec.x);
                                        break;
                                }
                                ImGui::PopID();
                            }
                            if (ImGui::SmallButton("Reset to defaults"))
                                sc->params = scan.defs;
                        }
                    }
                } else if (auto* mc = dynamic_cast<MaterialComponent*>(c)) {
                    // Bespoke picker: pick from the material library.
                    const int mi = s.document.materialIndex(mc->material);
                    // "##pick": the component header above is also
                    // labelled "Material" -> same ID stack, same hash.
                    if (ImGui::BeginCombo("Material##pick", s.materials[mi].name.c_str())) {
                        // A search box at the top of the popup, focused
                        // as it opens: on a library of dozens, typing
                        // three letters beats scrolling to the right
                        // row. One shared buffer across the pickers is
                        // enough -- only one popup is open at a time --
                        // and it starts empty every time so a popup
                        // never opens already hiding most of the list.
                        if (ImGui::IsWindowAppearing()) {
                            s.matPickFilter[0] = 0;
                            ImGui::SetKeyboardFocusHere();
                        }
                        ui::searchBox("##matpickf", s.matPickFilter,
                                      s.matPickFilterCap);
                        for (int i = 0; i < static_cast<int>(s.materials.size()); ++i) {
                            if (!ui::icontains(s.materials[i].name.c_str(),
                                               s.matPickFilter)) continue;
                            const bool sel = (i == mi);
                            if (ImGui::Selectable(s.materials[i].name.c_str(), sel)) {
                                mc->material = s.materials[i].assetId;
                                s.matSel = i;
                            }
                            if (sel) ImGui::SetItemDefaultFocus();
                            // A material with a shader of its own says which.
                            if (const customshader::Library::Entry* se =
                                    s.shaders && s.materials[i].shaderId.valid()
                                        ? s.shaders->find(s.materials[i].shaderId) : nullptr) {
                                ImGui::SameLine();
                                ImGui::TextDisabled("(%s)", se->asset.name.c_str());
                            }
                        }
                        // The shaders themselves: a pick gives the object a
                        // material wearing it.
                        if (s.shaders) {
                            const int made = shaderui::shaderRows(s.document, *s.shaders, s.matPickFilter);
                            if (made >= 0) {
                                mc->material = s.materials[static_cast<std::size_t>(made)].assetId;
                                s.matSel = made;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Edit##mat")) { s.matSel = mi; s.showMaterials = true; }
                } else if (auto* mdl = dynamic_cast<ModelComponent*>(c)) {
                    // Scale drives the pick box (half) for the model.
                    if (ImGui::SliderFloat("Scale", &mdl->scale, 0.05f, 20.0f, "%.2f"))
                        if (LoadedModel* lm = s.models.byId(mdl->modelId))
                            be.half = s.modelHalf(*lm, mdl->scale);
                    // Which material each part of the model uses, and a
                    // picker to point it somewhere else. An imported
                    // model brings its own materials and nothing in the
                    // editor ever said so: the Materials panel lists
                    // them among all the others with no clue which mesh
                    // they belong to, and there was no way to put a part
                    // on a material of your own at all.
                    //
                    // Per MODEL, not per instance: primMaterialId lives
                    // on the LoadedModel, so this repoints every entity
                    // instancing it. Said out loud below rather than
                    // discovered by editing one lamppost and watching
                    // forty others change.
                    if (LoadedModel* lm = s.models.byId(mdl->modelId)) {
                        const int nParts =
                            static_cast<int>(lm->primMaterialId.size());
                        char hdr[64];
                        std::snprintf(hdr, sizeof(hdr),
                                      "Materials (%d)###modelmats", nParts);
                        if (nParts > 0 && ui::header(hdr)) {
                            ImGui::TextDisabled(
                                "Applies to every instance of this model.");
                            for (int pi = 0; pi < nParts; ++pi) {
                                const int pm = s.document.materialIndex(
                                    lm->primMaterialId[pi]);
                                char lbl[48], btn[32];
                                std::snprintf(lbl, sizeof(lbl), "Part %d##pm%d",
                                              pi + 1, pi);
                                std::snprintf(btn, sizeof(btn), "Edit##pmb%d", pi);
                                ImGui::SetNextItemWidth(-72.0f);
                                if (ImGui::BeginCombo(
                                        lbl, pm >= 0 ? s.materials[pm].name.c_str()
                                                     : "(missing)")) {
                                    if (ImGui::IsWindowAppearing()) {
                                        s.matPickFilter[0] = 0;
                                        ImGui::SetKeyboardFocusHere();
                                    }
                                    ui::searchBox("##pmpickf", s.matPickFilter,
                                                  s.matPickFilterCap);
                                    for (int i = 0;
                                         i < static_cast<int>(s.materials.size());
                                         ++i) {
                                        if (!ui::icontains(
                                                s.materials[i].name.c_str(),
                                                s.matPickFilter)) continue;
                                        const bool sel = (i == pm);
                                        // Names repeat across a library, and
                                        // two Selectables sharing a label are
                                        // one widget to ImGui -- hence the ##.
                                        char it[160];
                                        std::snprintf(it, sizeof(it), "%s##pm%d_%d",
                                                      s.materials[i].name.c_str(),
                                                      pi, i);
                                        if (ImGui::Selectable(it, sel))
                                            lm->primMaterialId[pi] =
                                                s.materials[i].assetId;
                                        if (sel) ImGui::SetItemDefaultFocus();
                                    }
                                    if (s.shaders) {
                                        ImGui::PushID(pi);
                                        const int made = shaderui::shaderRows(
                                            s.document, *s.shaders, s.matPickFilter);
                                        ImGui::PopID();
                                        if (made >= 0)
                                            lm->primMaterialId[pi] =
                                                s.materials[static_cast<std::size_t>(made)].assetId;
                                    }
                                    ImGui::EndCombo();
                                }
                                ImGui::SameLine();
                                if (ImGui::SmallButton(btn) && pm >= 0) {
                                    s.matSel = pm; s.showMaterials = true;
                                }
                            }
                        }
                    }
                } else if (auto* col = dynamic_cast<CollectibleComponent*>(c)) {
                    // Points + radius from metadata; Sound is a picker
                    // over the Sound assets (chosen, not typed), and so is
                    // an inventory item's Icon over the Texture assets.
                    for (const Property& pr : col->props()) {
                        if (pr.visible && !pr.visible(col)) continue;
                        if (pr.key != "sound" && pr.key != "icon")
                            animProp(s, pr, col, c->typeId());
                    }
                    if (col->inventory && s.imagePickerCombo)
                        s.imagePickerCombo("Icon", col->icon);
                    s.soundPickerCombo("Sound", col->sound);
                } else if (auto* sw = dynamic_cast<SwingComponent*>(c)) {
                    // Everything from metadata but the knock's sound, which
                    // is chosen from the Sound assets rather than typed.
                    for (const Property& pr : sw->props()) {
                        if (pr.visible && !pr.visible(sw)) continue;
                        if (pr.key != "knockSound") animProp(s, pr, sw, c->typeId());
                    }
                    if (sw->knocks) s.soundPickerCombo("Knock sound", sw->knockSound);
                } else if (auto* mp = dynamic_cast<MissilePickupComponent*>(c)) {
                    // Same deal as the Collectible: rounds, radius and
                    // respawn from metadata, the pickup cue chosen from
                    // the Sound assets rather than typed.
                    for (const Property& pr : mp->props())
                        if (pr.key != "sound") animProp(s, pr, mp, c->typeId());
                    s.soundPickerCombo("Sound", mp->sound);
                } else if (auto* ep = dynamic_cast<EnergyPickupComponent*>(c)) {
                    // Same deal again: energy, radius and respawn from
                    // metadata, the pickup cue chosen from the Sound
                    // assets rather than typed.
                    for (const Property& pr : ep->props())
                        if (pr.key != "sound") animProp(s, pr, ep, c->typeId());
                    s.soundPickerCombo("Sound", ep->sound);
                } else if (auto* pa = dynamic_cast<ParticleComponent*>(c)) {
                    // Everything from metadata except the sprite, which
                    // gets a Texture picker instead of a raw filename.
                    for (const Property& pr : pa->props())
                        if (pr.key != "sprite") animProp(s, pr, pa, c->typeId());
                    s.texturePickerCombo("Sprite", pa->sprite);
                    // Where the speed glow gets its speed from. Shown
                    // because the link is invisible otherwise: the
                    // craft is usually an ANCESTOR, and an emitter
                    // parented to the wrong thing would just never
                    // flare, with nothing on screen to say why.
                    if (pa->speedGlowMin != pa->speedGlowMax) {
                        float top = 0.0f;
                        std::string src;
                        if (ParticleSystem::speedSource(s.entities, be, top, src))
                            ImGui::TextDisabled("Speed from %s (top %.0f m/s)",
                                                src.c_str(), top);
                        else
                            ImGui::TextColored(
                                ImVec4(1.0f, 0.72f, 0.25f, 1.0f),
                                "No Glider or Opponent here or above -- "
                                "the speed glow does nothing.");
                    }
                    if (ImGui::Button("Restart burst")) {
                        s.particles.restart(be.id);
                        pa->playing = true;
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled("%d live / %d emitters",
                                        s.particles.liveCount(),
                                        s.particles.emitterCount());
                } else if (auto* bp = dynamic_cast<BoostPadComponent*>(c)) {
                    // Speed/accel/direction from metadata; the punch SFX
                    // is a Sound picker (with volume/pitch already drawn
                    // as sliders above), plus a Preview to audition it.
                    for (const Property& pr : bp->props())
                        if (pr.key != "sound") animProp(s, pr, bp, c->typeId());
                    s.soundPickerCombo("Punch sound", bp->sound);
                    ImGui::BeginDisabled(bp->sound.empty());
                    if (ImGui::Button("Preview punch")) s.playBoostPunch(*bp);
                    ImGui::EndDisabled();
                } else if (auto* fl = dynamic_cast<FinishLineComponent*>(c)) {
                    // Laps + gate size from metadata; the three start
                    // samples are Sound pickers with one Preview each,
                    // so the sequence can be auditioned while placing it.
                    for (const Property& pr : fl->props())
                        if (pr.key != "soundReady" && pr.key != "soundSet" &&
                            pr.key != "soundGo")
                            animProp(s, pr, fl, c->typeId());
                    auto startCue = [&](const char* label, const char* btn,
                                        std::string& field) {
                        s.soundPickerCombo(label, field);
                        ImGui::BeginDisabled(field.empty());
                        if (ImGui::Button(btn)) s.playCue(field, fl->soundGain, 1.0f);
                        ImGui::EndDisabled();
                    };
                    startCue("Ready sound", "Preview##ready", fl->soundReady);
                    startCue("Set sound",   "Preview##set",   fl->soundSet);
                    startCue("Go sound",    "Preview##go",    fl->soundGo);
                    // Session type, the roster of who is in it, and the
                    // grid (see RaceGrid). Folded into THIS branch
                    // rather than added as another `else if` further
                    // down -- the chain stops at the first match, so a
                    // second branch for the same component type would
                    // never run.
                    racegrid::inspector(*fl, s.entities, s.roads.active());
                } else if (auto* cp = dynamic_cast<CheckpointComponent*>(c)) {
                    // Gate size from metadata; the pass SFX is a picker
                    // with volume/pitch sliders and a Preview, like the
                    // boost pad's punch.
                    for (const Property& pr : cp->props())
                        if (pr.key != "sound") animProp(s, pr, cp, c->typeId());
                    s.soundPickerCombo("Gate sound", cp->sound);
                    ImGui::BeginDisabled(cp->sound.empty());
                    if (ImGui::Button("Preview gate"))
                        s.playCue(cp->sound, cp->soundGain, cp->soundPitch);
                    ImGui::EndDisabled();
                } else if (auto* tr = dynamic_cast<TriggerComponent*>(c)) {
                    // Radius/once/message from metadata; Sound is a picker.
                    for (const Property& pr : tr->props())
                        if (pr.key != "sound" && !pr.visible) animProp(s, pr, tr, c->typeId());
                    s.soundPickerCombo("Sound", tr->sound);
                    // Synth gate: the object whose Synth it plays, then the
                    // note (named, not just numbered) and how hard.
                    const Entity* syn = s.document.find(tr->synthTarget);
                    const std::string synLabel = syn ? syn->name : "(none)";
                    if (ImGui::BeginCombo("Synth", synLabel.c_str())) {
                        if (ImGui::Selectable("(none)", tr->synthTarget < 0))
                            tr->synthTarget = -1;
                        for (const Entity& te : s.entities)
                            if (te.components.get<SynthComponent>())
                                if (ImGui::Selectable(te.name.c_str(), tr->synthTarget == te.id))
                                    tr->synthTarget = te.id;
                        ImGui::EndCombo();
                    }
                    if (tr->synthTarget >= 0) {
                        for (const Property& pr : tr->props())
                            if (pr.visible) animProp(s, pr, tr, c->typeId());
                        static const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F",
                                                         "F#", "G", "G#", "A", "A#", "B"};
                        const int n = std::clamp(tr->synthNote, 0, 127);
                        const char* who = tr->reactsTo == TriggerComponent::Physics ? "a physics object is"
                                        : tr->reactsTo == TriggerComponent::PlayerAndPhysics
                                            ? "the player or a physics object is"
                                            : "the player is";
                        ImGui::TextDisabled("Gate on %s%d while %s inside",
                                            kNames[n % 12], n / 12 - 1, who);
                    }
                } else if (auto* stc = dynamic_cast<SceneTriggerComponent*>(c)) {
                    // Radius/once from metadata; Scene is a picker over the
                    // project's other scenes (chosen, not typed).
                    for (const Property& pr : stc->props())
                        if (pr.key != "scene") animProp(s, pr, stc, c->typeId());
                    const std::string folder =
                        std::filesystem::path(s.currentProject).parent_path().string();
                    const std::string label = stc->scene.empty() ? "(none)" : stc->scene;
                    if (ImGui::BeginCombo("Scene", label.c_str())) {
                        if (ImGui::Selectable("(none)", stc->scene.empty()))
                            stc->scene.clear();
                        for (const auto& [n, path] : s.listScenesIn(folder)) {
                            (void)path;
                            if (ImGui::Selectable(n.c_str(), stc->scene == n))
                                stc->scene = n;
                        }
                        ImGui::EndCombo();
                    }
                } else if (auto* sr = dynamic_cast<ShowroomComponent*>(c)) {
                    // Stage + camera from metadata; the three cues are
                    // Sound pickers with a Preview each, so the picker's
                    // feel can be tuned while it is being built.
                    for (const Property& pr : sr->props())
                        if (pr.key != "soundMove" && pr.key != "soundSelect" &&
                            pr.key != "soundStart")
                            animProp(s, pr, sr, c->typeId());
                    auto shCue = [&](const char* label, const char* btn,
                                     std::string& field) {
                        s.soundPickerCombo(label, field);
                        ImGui::BeginDisabled(field.empty());
                        if (ImGui::Button(btn)) s.playCue(field, sr->soundGain, 1.0f);
                        ImGui::EndDisabled();
                    };
                    shCue("Move sound",   "Preview##shmove", sr->soundMove);
                    shCue("Select sound", "Preview##shsel",  sr->soundSelect);
                    shCue("Start sound",  "Preview##shgo",   sr->soundStart);
                } else if (auto* tec = dynamic_cast<TrackEntryComponent*>(c)) {
                    // Everything from metadata except the scene, which is
                    // a picker over the project's scenes (chosen, not
                    // typed) -- same rule as the Scene Trigger's.
                    for (const Property& pr : tec->props())
                        if (pr.key != "scene") animProp(s, pr, tec, c->typeId());
                    const std::string tfolder =
                        std::filesystem::path(s.currentProject).parent_path().string();
                    const std::string tlabel =
                        tec->scene.empty() ? "(none)" : tec->scene;
                    if (ImGui::BeginCombo("Scene", tlabel.c_str())) {
                        if (ImGui::Selectable("(none)", tec->scene.empty()))
                            tec->scene.clear();
                        for (const auto& [n, path] : s.listScenesIn(tfolder)) {
                            (void)path;
                            if (ImGui::Selectable(n.c_str(), tec->scene == n))
                                tec->scene = n;
                        }
                        ImGui::EndCombo();
                    }
                } else if (auto* sw = dynamic_cast<SpawnerComponent*>(c)) {
                    // Prefab is a picker over the project's prefabs
                    // (chosen, not typed); picking one hides the
                    // primitive "Spawns" enum -- a prefab brings its
                    // own shape. Everything else from metadata.
                    const std::string pdir = s.currentProject.empty()
                        ? std::string()
                        : prefab::prefabsDirIn(
                              std::filesystem::path(s.currentProject)
                                  .parent_path().generic_string());
                    const auto prefabs = prefab::list(pdir);
                    const char* kNoPrefab = "(none - spawn a solid)";
                    const std::string plabel =
                        sw->prefab.empty() ? kNoPrefab : sw->prefab;
                    if (ImGui::BeginCombo("Prefab", plabel.c_str())) {
                        if (ImGui::Selectable(kNoPrefab, sw->prefab.empty()))
                            sw->prefab.clear();
                        for (const auto& [pn, ppath] : prefabs) {
                            (void)ppath;
                            if (ImGui::Selectable(pn.c_str(), sw->prefab == pn))
                                sw->prefab = pn;
                        }
                        ImGui::EndCombo();
                    }
                    // A renamed/deleted prefab would silently spawn
                    // nothing, so say so where it's authored.
                    if (!sw->prefab.empty() &&
                        std::none_of(prefabs.begin(), prefabs.end(),
                                     [&](const auto& np) {
                                         return np.first == sw->prefab;
                                     }))
                        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f),
                                           "Missing: %s", sw->prefab.c_str());
                    for (const Property& pr : sw->props()) {
                        if (pr.key == "prefab") continue;
                        if (pr.visible && !pr.visible(sw)) continue;
                        animProp(s, pr, sw, c->typeId());
                    }
                    if (!sw->prefab.empty())
                        ImGui::TextDisabled("Launch speed only moves the\n"
                                            "instance if its root has a\n"
                                            "dynamic Physics component.");
                } else if (auto* gp = dynamic_cast<GridPositionComponent*>(c)) {
                    // Same picker as the Spawner's, for the same reason: a prefab
                    // name that is typed is a prefab name that is mistyped, and a
                    // grid that quietly builds nothing looks exactly like a grid
                    // whose rivals have not been authored yet.
                    for (const Property& pr : gp->props())
                        if (pr.key != "prefab") animProp(s, pr, gp, c->typeId());
                    const std::string pdir = s.currentProject.empty()
                        ? std::string()
                        : prefab::prefabsDirIn(
                              std::filesystem::path(s.currentProject)
                                  .parent_path().generic_string());
                    const auto prefabs = prefab::list(pdir);
                    const char* kNoRival = "(none - a craft from the scene)";
                    const std::string plabel =
                        gp->prefab.empty() ? kNoRival : gp->prefab;
                    if (ImGui::BeginCombo("Rival prefab", plabel.c_str())) {
                        if (ImGui::Selectable(kNoRival, gp->prefab.empty()))
                            gp->prefab.clear();
                        for (const auto& [pn, ppath] : prefabs) {
                            (void)ppath;
                            if (ImGui::Selectable(pn.c_str(), gp->prefab == pn))
                                gp->prefab = pn;
                        }
                        ImGui::EndCombo();
                    }
                    if (!gp->prefab.empty() &&
                        std::none_of(prefabs.begin(), prefabs.end(),
                                     [&](const auto& np) {
                                         return np.first == gp->prefab;
                                     }))
                        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f),
                                           "Missing: %s", gp->prefab.c_str());
                    ImGui::TextDisabled(
                        gp->prefab.empty()
                            ? "Empty: this slot waits for a craft the\n"
                              "scene already holds."
                        : gp->player
                            ? "This slot is the player's, so this is the\n"
                              "craft YOU fly -- built here when the scene\n"
                              "holds no glider of its own."
                            : "A rival, built at the start of a race -- as\n"
                              "many as the start screen's field asks for.");
                } else if (auto* ts = dynamic_cast<TriggerSoundComponent*>(c)) {
                    // Radius/volume/loop/once from metadata; Sound picker.
                    for (const Property& pr : ts->props()) animProp(s, pr, ts, c->typeId());
                    s.soundPickerCombo("Sound", ts->sound);
                } else if (auto* as = dynamic_cast<AudioSourceComponent*>(c)) {
                    // Volume/loop/play-on-start/spatial from metadata;
                    // Sound is a picker over the project's Sound assets.
                    for (const Property& pr : as->props())
                        if (pr.key != "sound") animProp(s, pr, as, c->typeId());
                    s.soundPickerCombo("Sound", as->sound);
                    // Editor preview: audition the sound right here
                    // without entering Play (uses the same voice path).
                    ImGui::BeginDisabled(as->sound.empty());
                    if (ImGui::Button("Preview")) s.startAudioSource(be.id);
                    ImGui::SameLine();
                    if (ImGui::Button("Stop##audiosrc")) s.stopAudioSource(be.id);
                    ImGui::EndDisabled();
                } else if (auto* sy = dynamic_cast<SynthComponent*>(c)) {
                    synthCard(s, *sy, be.id);
                } else if (auto* sp = dynamic_cast<SongPlayerComponent*>(c)) {
                    songCard(s, *sp, be.id);
                } else if (auto* cam = dynamic_cast<CameraComponent*>(c)) {
                    // FOV from metadata; the Main Camera button marks this
                    // the view Play and the exported game start from,
                    // clearing the flag on every other camera. (The raw
                    // activeOnStart bool is hidden: set it here so exactly
                    // one camera can ever be the main one.)
                    for (const Property& pr : cam->props())
                        if (pr.key != "activeOnStart") animProp(s, pr, cam, c->typeId());
                    // What the keys do is not something a field can say.
                    if (cam->mode == CameraComponent::Rts)
                        ImGui::TextDisabled("In Play: WASD / arrows / screen edge pan (Shift faster),\n"
                                            "wheel zooms, Q/E or middle mouse turn and tilt,\n"
                                            "Home goes back to where it opens. It opens\n"
                                            "where its view meets the ground (Align to view).");
                    if (cam->activeOnStart) {
                        ImGui::TextColored(ImVec4(0.5f, 0.85f, 1.0f, 1.0f),
                                           "* Main Camera");
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Clear")) {
                            s.setMainCamera(-1); mainCamJustSet = true;
                        }
                    } else if (ImGui::Button("Set as Main Camera")) {
                        s.setMainCamera(be.id); mainCamJustSet = true;
                    }
                    // Aiming a camera is done with the view, not with numbers:
                    // fly to where the shot should be, press Align. Look
                    // through checks it -- the frame IS the judgement.
                    if (cam->mode != CameraComponent::Multishot) {
                        const bool looking = (s.activeCam == be.id);
                        ImGui::BeginDisabled(looking || !s.alignToView);
                        if (ImGui::Button("Align to view")) s.alignToView(s.sel.index());
                        ImGui::EndDisabled();
                        ImGui::SetItemTooltip(looking
                            ? "You are looking through this camera -- leave it to align it"
                            : "Put this camera where the viewport's view is, looking the same\n"
                              "way, with the same field of view  (Ctrl+Alt+0)");
                        ImGui::SameLine();
                        if (looking) {
                            if (ImGui::Button("Stop looking through")) s.activeCam = -1;
                        } else if (ImGui::Button("Look through")) {
                            s.activeCam = be.id;
                        }
                        ImGui::SetItemTooltip("Show the viewport from this camera");
                    }
                    // --- Multishot -------------------------------
                    // The two things the property metadata cannot
                    // carry: WHAT is being shot (an entity
                    // reference) and WHICH MOVES are in the rotation
                    // (a bool per shot, which as thirteen inspector
                    // rows would bury every number above it).
                    if (cam->mode == CameraComponent::Multishot) {
                        ImGui::Separator();
                        const Entity* subj = s.document.find(
                            cam->shotTarget >= 0 ? cam->shotTarget : be.parent);
                        const std::string slabel =
                            subj ? subj->name
                                 : (cam->shotTarget < 0 ? "(parent -- none)"
                                                        : "(missing)");
                        if (ImGui::BeginCombo("Subject", slabel.c_str())) {
                            if (ImGui::Selectable("(parent)", cam->shotTarget < 0))
                                cam->shotTarget = -1;
                            for (const Entity& se : s.entities) {
                                if (se.id == be.id) continue;   // not itself
                                if (ImGui::Selectable(se.name.c_str(),
                                                      cam->shotTarget == se.id))
                                    cam->shotTarget = se.id;
                            }
                            ImGui::EndCombo();
                        }
                        if (!subj)
                            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f),
                                               "Pick an object to shoot.");

                        // What is on screen right now, and the speed
                        // the shot list is choosing against -- the two
                        // numbers that explain why it picked what it
                        // picked. Without them a rotation that leans
                        // on travelling shots looks like a bug rather
                        // than a parked car.
                        if (auto* dir = s.cams.director(be.id)) {
                            ImGui::Text("Now: %s  %.1fs left  (%.0f km/h)",
                                        multishot::shotName(dir->shot()),
                                        dir->remaining(), dir->speed() * 3.6f);
                            if (ImGui::Button("Cut")) dir->cut();
                            ImGui::SameLine();
                        } else {
                            ImGui::TextDisabled("Not running -- preview or play.");
                        }
                        // Preview drives the viewport from this camera
                        // without entering Play, which is the only way
                        // to judge a shot: framing is not a number, it
                        // is a picture.
                        if (s.activeCam == be.id) {
                            if (ImGui::Button("Stop preview")) s.activeCam = -1;
                        } else if (ImGui::Button("Preview")) {
                            s.activeCam = be.id;
                        }

                        if (ImGui::TreeNodeEx("Shots",
                                              ImGuiTreeNodeFlags_DefaultOpen)) {
                            if (ImGui::SmallButton("All"))
                                for (bool& u : cam->shots.use) u = true;
                            ImGui::SameLine();
                            if (ImGui::SmallButton("None"))
                                for (bool& u : cam->shots.use) u = false;
                            ImGui::SameLine();
                            ImGui::TextDisabled("(? per shot)");
                            for (int i = 0; i < multishot::ShotCount; ++i) {
                                ImGui::PushID(i);
                                ImGui::Checkbox(multishot::shotName(i),
                                                &cam->shots.use[i]);
                                if (ImGui::IsItemHovered())
                                    ImGui::SetTooltip("%s", multishot::shotHint(i));
                                // Audition one move now, instead of
                                // waiting for the rotation to offer it.
                                if (auto* dir = s.cams.director(be.id)) {
                                    ImGui::SameLine(ImGui::GetWindowWidth() - 40.0f);
                                    if (ImGui::SmallButton(">")) dir->play(i);
                                    if (ImGui::IsItemHovered())
                                        ImGui::SetTooltip("Play this shot now");
                                }
                                ImGui::PopID();
                            }
                            ImGui::TreePop();
                        }
                    }
                } else if (auto* cs = dynamic_cast<CameraSwitcherComponent*>(c)) {
                    // Radius from metadata; Target is a picker over the
                    // scene's Camera entities (plus the player view).
                    for (const Property& pr : cs->props()) animProp(s, pr, cs, c->typeId());
                    const Entity* cur = s.document.find(cs->target);
                    const std::string label = cur ? cur->name : "(Player view)";
                    if (ImGui::BeginCombo("Target", label.c_str())) {
                        if (ImGui::Selectable("(Player view)", cs->target < 0))
                            cs->target = -1;
                        for (const Entity& ce : s.entities)
                            if (ce.components.get<CameraComponent>())
                                if (ImGui::Selectable(ce.name.c_str(), cs->target == ce.id))
                                    cs->target = ce.id;
                        ImGui::EndCombo();
                    }
                } else if (auto* an = dynamic_cast<AnimationComponent*>(c)) {
                    // Speed/playing/loop from metadata; Clip is a picker
                    // over the model's animation clip names.
                    for (const Property& pr : an->props()) animProp(s, pr, an, c->typeId());
                    const auto* mc = be.components.get<ModelComponent>();
                    LoadedModel* lm = mc ? s.models.byId(mc->modelId) : nullptr;
                    if (lm && lm->animData && !lm->animData->animations.empty()) {
                        const auto& clips = lm->animData->animations;
                        an->clip = glm::clamp(an->clip, 0,
                                              static_cast<int>(clips.size()) - 1);
                        if (ImGui::BeginCombo("Clip", clips[an->clip].name.c_str())) {
                            for (int i = 0; i < static_cast<int>(clips.size()); ++i)
                                if (ImGui::Selectable(clips[i].name.c_str(), an->clip == i))
                                    { an->clip = i; an->time = 0.0f; }
                            ImGui::EndCombo();
                        }
                    } else {
                        ImGui::TextDisabled("No animated model on this entity.");
                    }
                } else if (auto* at = dynamic_cast<AnimationTriggerComponent*>(c)) {
                    // Radius/once from metadata; Target = a picker over
                    // the scene's entities that have an Animation.
                    for (const Property& pr : at->props()) animProp(s, pr, at, c->typeId());
                    const Entity* cur = s.document.find(at->target);
                    const std::string label = cur ? cur->name : "(none)";
                    if (ImGui::BeginCombo("Target", label.c_str())) {
                        if (ImGui::Selectable("(none)", at->target < 0))
                            at->target = -1;
                        for (const Entity& te : s.entities)
                            if (te.components.get<AnimationComponent>())
                                if (ImGui::Selectable(te.name.c_str(), at->target == te.id))
                                    at->target = te.id;
                        ImGui::EndCombo();
                    }
                } else if (auto* dop = dynamic_cast<DoorOpenerComponent*>(c)) {
                    // Radius/stayOpen from metadata; Target = a Door
                    // entity ((self) for the door this is attached to).
                    for (const Property& pr : dop->props()) animProp(s, pr, dop, c->typeId());
                    const Entity* cur = s.document.find(dop->target);
                    const std::string label = cur ? cur->name : "(self)";
                    if (ImGui::BeginCombo("Target door", label.c_str())) {
                        if (ImGui::Selectable("(self)", dop->target < 0))
                            dop->target = -1;
                        for (const Entity& te : s.entities)
                            if (te.components.get<DoorComponent>())
                                if (ImGui::Selectable(te.name.c_str(), dop->target == te.id))
                                    dop->target = te.id;
                        ImGui::EndCombo();
                    }
                } else if (auto* vh = dynamic_cast<VehicleComponent*>(c)) {
                    // Props + wheel-slot pickers + re-detect
                    // (see VehicleTool).
                    vehicleui::inspector(*vh, be, s.document);
                } else if (auto* gl = dynamic_cast<GliderComponent*>(c)) {
                    // Grouped flight tuning + drive hint (see GliderTool).
                    // The crash/alarm samples get the same Sound picker
                    // every other sound field in the editor uses.
                    gliderui::inspector(*gl, be, s.document,
                                        [&](const char* lbl, std::string& f) {
                                            s.soundPickerCombo(lbl, f);
                                        });
                } else if (auto* bh = dynamic_cast<BehaviourComponent*>(c)) {
                    // The graph is drawn in its own window; the card says how big
                    // it is and opens it.
                    std::size_t events = 0;
                    for (const behaviour::Node& n : bh->graph.nodes)
                        if (const behaviour::NodeDef* d = behaviour::findDef(n.type);
                            d && d->cat == behaviour::Category::Event)
                            ++events;
                    ui::hint("%d node%s, %d event%s, %d variable%s", static_cast<int>(bh->graph.nodes.size()),
                             bh->graph.nodes.size() == 1 ? "" : "s", static_cast<int>(events), events == 1 ? "" : "s",
                             static_cast<int>(bh->graph.vars.size()), bh->graph.vars.size() == 1 ? "" : "s");
                    if (s.showBehaviour && ImGui::Button("Edit behaviour...")) *s.showBehaviour = true;
                } else if (auto* ag = dynamic_cast<AnimGraphComponent*>(c)) {
                    // A picker over the scene's graphs, plus a readout of where
                    // this object's machine actually IS while the game runs --
                    // which is the one thing about a state machine you cannot
                    // work out by looking at the scene.
                    const std::string cur = ag->graph.empty() ? "(none)" : ag->graph;
                    if (ImGui::BeginCombo("Graph", cur.c_str())) {
                        if (ImGui::Selectable("(none)", ag->graph.empty())) ag->graph.clear();
                        for (const animgraph::Graph& g : s.graphs)
                            if (ImGui::Selectable(g.name.c_str(), ag->graph == g.name))
                                ag->graph = g.name;
                        ImGui::EndCombo();
                    }
                    const int gi = animgraph::findGraph(s.graphs, ag->graph);
                    if (!ag->graph.empty() && gi < 0)
                        ImGui::TextDisabled("This scene has no graph called \"%s\".",
                                            ag->graph.c_str());
                    if (gi >= 0 && ag->runtime.state >= 0 &&
                        ag->runtime.state < static_cast<int>(s.graphs[gi].states.size()))
                        ui::hint("Now in: %s  (%.2f s)",
                                 s.graphs[gi].states[ag->runtime.state].name.c_str(),
                                 ag->runtime.time);
                    else
                        ui::hint("Not running -- the machine starts with the game.");
                    if (gi >= 0 && ImGui::Button("Edit graph...")) s.showGraphEditor = true;
                } else if (auto* am = dynamic_cast<AnimatorComponent*>(c)) {
                    // Bespoke because the clip is chosen from the scene's own
                    // animations, which metadata cannot enumerate. Everything
                    // else on the card is ordinary property metadata.
                    const std::string cur = am->clip.empty() ? "(none)" : am->clip;
                    if (ImGui::BeginCombo("Clip", cur.c_str())) {
                        if (ImGui::Selectable("(none)", am->clip.empty())) am->clip.clear();
                        for (const anim::Clip& ac : s.clips)
                            if (ImGui::Selectable(ac.name.c_str(), am->clip == ac.name))
                                am->clip = ac.name;
                        ImGui::EndCombo();
                    }
                    // A clip named here that the scene no longer has is the one
                    // failure of this component that is otherwise invisible: the
                    // game simply plays nothing.
                    if (!am->clip.empty() && anim::findClip(s.clips, am->clip) < 0)
                        ImGui::TextDisabled("This scene has no clip called \"%s\".",
                                            am->clip.c_str());
                    for (const Property& pr : am->props())
                        if (pr.key != "clip") animProp(s, pr, am, c->typeId());
                    ui::hint("Keyframe animation from the Timeline panel, not a "
                             "model's own animation.");
                } else if (auto* ph = dynamic_cast<PhysicsComponent*>(c)) {
                    for (const Property& pr : ph->props()) animProp(s, pr, ph, c->typeId());
                    // Which collider Play builds depends on more than this card
                    // (what kind of object it sits on, the parts below it), so it
                    // is said here rather than found out by walking into it.
                    const bool group = be.type == EntityType::Model &&
                                       !be.components.get<ModelComponent>();
                    if (ph->dynamic)
                        ui::hint(group ? "Moves as one box around the whole group."
                                       : "Collides as its outer shell (convex hull).");
                    else if (group)
                        ui::hint("Every part below collides as its own triangles --\n"
                                 "not parts with their own Physics, and not leaves,\n"
                                 "grass or decals.");
                    else if (be.components.get<ModelComponent>())
                        ui::hint("Collides as its own triangles (leaves, grass and\n"
                                 "decals left out).");
                    else if (be.components.get<MeshComponent>())
                        ui::hint("Collides as its own triangles.");
                } else {
                    for (const Property& pr : c->props()) animProp(s, pr, c, c->typeId());
                }
                    ImGui::Unindent();
                } // if (open): collapsed cards render just their header
                ImGui::PopID();
                ImGui::Spacing();        // gap between cards
                if (remove) {
                    be.components.items.erase(be.components.items.begin() + ci);
                    break;
                }
            }
            if (ImGui::Button("Add Component")) ImGui::OpenPopup("addcomp");
            if (ImGui::BeginPopup("addcomp")) {
                for (const components::TypeInfo& t : components::registry())
                    if (t.addable && ImGui::Selectable(t.displayName.c_str()))
                        be.components.items.push_back(t.make());
                ImGui::EndPopup();
            }
        }
        // Commit the inspector interaction as one undoable step. Begin
        // when a field is first touched, commit when nothing is active.
        // (Re-check selection: Delete##insp above may have cleared it.)
        if (s.sel.valid()) {
            const int  selId      = s.entities[s.sel.index()].id;
            const bool inspActive = ImGui::IsAnyItemActive();
            if (mainCamJustSet || procOwned) {
                // setMainCamera() already pushed its own undo step (over
                // all cameras); don't let this wrapper log a duplicate.
                s.inspEditId = -1;
            } else if (inspActive && s.inspEditId != selId) {
                s.inspEditId     = selId;
                s.inspEditIds    = inspFrameIds;
                s.inspEditBefore = inspFrameStart;
            } else if (!inspActive && s.inspEditId == selId) {
                s.inspEditId = -1;
                auto cmd = std::make_unique<ModifyEntitiesCmd>(
                    s.inspEditBefore, s.snapshotEntities(s.inspEditIds));
                if (!cmd->trivial()) s.history.pushApplied(std::move(cmd));
            }
        }
        // After the cards and after the edit above is committed: unpacking
        // removes the card it was asked from, and is its own undo step.
        if (unpackReq >= 0 && s.unpackPrefab) s.unpackPrefab(unpackReq);
        if (bakeReq >= 0 && s.bakeProcedural) s.bakeProcedural(bakeReq);
    } else {
        ImGui::TextDisabled("Select an object in the Hierarchy or viewport.");
    }
    ui::sectionText("New block defaults");
    ImGui::SliderFloat3("Size", &s.entityNewHalf.x, 0.25f, 12.0f, "%.2f m");
    if (ImGui::Button("Materials...")) s.showMaterials = true;
    ImGui::SameLine();
    if (ImGui::Button("Models...")) s.showModels = true;
    ImGui::TextDisabled("Walk into blocks in FPS mode (F).");
    ImGui::End();
}

} // namespace inspectorui
