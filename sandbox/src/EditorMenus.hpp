#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "Command.hpp"
#include "Document.hpp"
#include "GameSettings.hpp"
#include "SceneTypes.hpp"
#include "Selection.hpp"

namespace fitzel { class Window; class Gui; }
namespace viewnav { class Nav; }

// The editor's menu bar. Editor only. (The panel layout is Areas.hpp.)
//
// Each menu gets exactly the slice of main's state it touches, gathered once
// into a context of references and callbacks -- the same shape projectio's
// Context already uses -- and handed back every frame. That lets the menu bodies
// move out of main() unchanged, which is the point: a menu that had to be
// rewritten in order to be moved is a menu whose behaviour you can no longer
// diff against the one that worked.
namespace editormenu {

using NameAndPath = std::vector<std::pair<std::string, std::string>>;

struct FileMenuCtx {
    fitzel::Window&                 window;
    const std::string&              currentProject;
    const std::string&              prefLocation;
    const std::vector<std::string>& recentProjects;
    const std::string&              exportStatus;
    const std::string&              autosaveStatus;
    const char*                     projNameBuf;
    char*                           wizName;
    std::size_t                     wizNameCap;
    char*                           wizLocation;
    std::size_t                     wizLocationCap;
    bool&                           wizardOpen;
    bool&                           wizardIsNew;
    int&                            wizScripting;   // new project: 0 = Lua, 1 = C#
    game::Settings&                 gameSettings;
    bool&                           gameSettingsOpen;
    std::function<void()>                          saveCurrent;
    std::function<void(const std::string&)>        exportGame;
    std::function<void(const std::string&)>        exportWeb;   // the browser build
    std::function<bool(const std::string&)>        openProjectAsync;
    std::function<NameAndPath(const std::string&)> listProjectsIn;
    // In Play the scene is the game's: Save Project waits until it stops.
    const bool&                     playMode;
    // "Import Assets...": the file dialog and the copy into the project.
    std::function<void()>                          importAssets;
    // "Export Selection as 3MF...": the selection for a 3D printer
    // (Export3mfDialog). Empty = not offered.
    std::function<void()>                          export3mf    = {};
    std::function<bool()>                          canExport3mf = {};
    // "Export Selection as USD..." / "Export Scene as USD...": the selection
    // or the whole scene for Blender, Omniverse and the AR viewers
    // (ExportUsdDialog). Empty = not offered.
    std::function<void()>                          exportUsd         = {};
    std::function<bool()>                          canExportUsd      = {};
    std::function<void()>                          exportSceneUsd    = {};
    std::function<bool()>                          canExportSceneUsd = {};
    // "Test in Browser": the web export of the saved project, played in the
    // browser window beside the editor (WebTest.hpp). Empty = not offered.
    std::function<void()>                          testWeb = {};
};

struct SceneMenuCtx {
    const std::string& currentProject;
    char*              sceneNameBuf;
    std::size_t        sceneNameCap;
    bool&              sceneNewOpen;
    bool&              sceneRenameOpen;
    bool&              sceneDeleteOpen;
    std::function<void(const std::string&)>        saveSceneFile;
    std::function<bool(const std::string&)>        loadSceneAsync;
    std::function<NameAndPath(const std::string&)> listScenesIn;
};

struct EditMenuCtx {
    CommandStack&        history;
    Document&            document;
    std::vector<Entity>& entities;
    Selection&           sel;
    char*                prefabNameBuf;
    std::size_t          prefabNameCap;
    bool&                showPrefabs;
    std::function<void()>             clampRoadSel;
    std::function<void()>             clampSplineSel;
    // Also re-cuts the watercourse beds: an undo puts different PATHS back and
    // the terrain has to follow them. See main's clampRiverSel.
    std::function<void()>             clampRiverSel;
    std::function<void()>             duplicateSelection;
    std::function<void()>             deleteSelection;
    // Join the selected meshes into the active one (modelmode::joinSelected).
    std::function<void()>             joinSelection;
    std::function<bool()>             canJoin;
};

// One row per entry in the View menu: the submenu it sits under, its label
// (nullptr = a separator within that submenu), the shortcut hint, and the bool
// it toggles. A table rather than twenty-eight MenuItem calls, because "Close
// all panels" has to clear exactly the set the menu opens -- kept as two
// hand-written lists they drift apart, and a panel you cannot close is worse
// than one you cannot open. `closeAll = false` holds an entry out of that sweep.
struct PanelEntry {
    const char* group;
    const char* label;
    const char* shortcut;
    bool*       flag;
    bool        closeAll = true;
};

void drawFileMenu(const FileMenuCtx& c);
void drawSceneMenu(const SceneMenuCtx& c);
void drawEditMenu(const EditMenuCtx& c);
// `iconScale`: the viewport's object icons' size, set under Interface with the
// text size (an editor pref, like it).
void drawViewMenu(fitzel::Gui& gui, const std::vector<PanelEntry>& panels,
                  viewnav::Nav& viewNav, bool& prefsDirty, bool& requestDockRebuild,
                  float& iconScale);

// Help > About: the version, the build, and the commit it was built from.
void drawAbout(bool& show);

// The New Project / Save As wizard the File menu opens (c.wizardOpen), as a
// modal: name and location, checked before anything is written.
void drawProjectWizard(const FileMenuCtx& c, const std::function<void()>& newProject,
                       const std::function<void(const std::string&)>& saveProjectTo);

// The New / Rename / Delete Scene dialogs the Scene menu opens. The name is
// checked against the scenes already in the project; what each button does to
// the project is main's.
struct SceneDialogActions {
    // Leave the current scene for a new, empty one called `name` in `folder`.
    std::function<void(const std::string& folder, const std::string& name)> create;
    std::function<void(const std::string& name)> rename;   // the current scene
    // Switch to `next`, then delete `gone` (the scene being left).
    std::function<void(const std::string& next, const std::string& gone)> removeCurrent;
};
void drawSceneDialogs(const SceneMenuCtx& c, const SceneDialogActions& a);

} // namespace editormenu
