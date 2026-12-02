#pragma once

#include <string>

#include "ExportUsd.hpp"

struct EditorContext;

// File > Export Selection as USD / Export Scene as USD, and the Hierarchy
// row's "Export as USD...": the dialog between the menu and the file. It asks
// what the scene cannot say -- which of USD's three forms, and whether the
// thing should stand on the origin -- then the save dialog. Editor only.
namespace exportusd {

struct Dialog {
    bool        opening = false;   // begin() asks for the modal; draw() opens it
    Result      result;            // the selection as it was when it opened
    bool        wholeScene = false;
    int         format = 0;        // 0 .usdz, 1 .usdc, 2 .usda
    bool        origin = true;     // stand it on the origin (off for a whole scene)
    std::string name;              // the file name offered, without extension
    std::string dir;               // where the last one went
};

// Is there anything selected that has a surface?
bool canExport(const EditorContext& ed);
// Anything at all in the scene?
bool canExportScene(const EditorContext& ed);

// Gather the selection (or the whole scene) and open the dialog. Nothing to
// export: the status line says so and no dialog opens.
void begin(Dialog& d, EditorContext& ed, bool wholeScene);

// The modal, every frame. `projectDir` is where the save dialog starts until a
// file has been written somewhere else.
void draw(Dialog& d, EditorContext& ed, const std::string& projectDir);

// Write what begin() gathered to `path` (its extension picks the form), moved
// to the origin when `origin`. The status line text in `msg`.
bool write(const Dialog& d, const std::string& path, std::string& msg);

} // namespace exportusd
