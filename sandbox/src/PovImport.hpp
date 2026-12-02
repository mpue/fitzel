#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "Strahl.hpp"

// POV-Ray scenes into Strahl: a .pov file (or an .inc of its own) read the way
// POV-Ray reads it and written out as a Strahl script.
//
// POV-Ray's language does all its work while it parses: #declare, #macro,
// #while, #if and #include are directives on the token stream, evaluated as
// they are met, and what reaches the renderer is the scene they leave behind.
// So that is what this does too -- a parser that runs the directives exactly
// so (macros spliced into the stream, includes read where they stand, even in
// the middle of an object) -- and what it writes is that scene: objects,
// textures and lights, with the names they were declared under where the
// scene uses them by name, so the script stays something to read and edit.
//
// What does not carry over one to one is said in the script's header and in
// ImportResult::warnings: POV-Ray's lighting model (ambient, phong, diffuse
// as a dial) becomes physically based materials, its patterns are rebuilt from
// Strahl's noise (the shapes of marble or crackle, not POV-Ray's exact
// numbers), and a few rare objects are left out.
//
// The script imports "povray" (strahl-lib/povray.strahl): POV-Ray's patterns,
// waves, turbulence and the f_* functions of functions.inc, written in Strahl.
namespace strahl::pov {

struct ImportOptions {
    // Where #include looks after the scene's own folder: these, then the
    // standard places a POV-Ray installation keeps its include files in
    // (standardIncludeDirs()).
    std::vector<std::filesystem::path> includeDirs;
    // The picture's size: image_width / image_height in the scene, and the
    // render { } written. 0: from the camera's right/up, 1024 wide.
    int width = 0, height = 0;
    // POV-Ray's clock, for animated scenes.
    double clock = 0.0;
    // Where the script will be saved: the files it names (image maps, height
    // fields) are written relative to it. Empty: absolute paths.
    std::filesystem::path outputDir;
    // With a name: long lists (a big mesh's corners, the places of thousands
    // of copies) go into a file of that name beside the script, which imports
    // it (ImportResult::data), so the script stays something to read.
    std::string dataName;
    // Include files read before the scene, as far as they are found: what an
    // .inc imported on its own may count on.
    std::vector<std::string> before;
    // Where import "povray" finds the library (strahl-lib): a scene that asks
    // its objects where a ray meets them (trace()) needs them built.
    std::vector<std::filesystem::path> libraryDirs;
    // Checked now and then; true stops the import with an error.
    std::function<bool()> cancelled;
};

struct ImportResult {
    bool        ok = false;
    std::string strahl;                    // the scene as a Strahl script
    std::string data;                      // dataName.strahl, when there is enough for one
    std::vector<Diagnostic> errors;        // the first one stopped the import
    std::vector<std::string> warnings;     // what was approximated or left out, once each
    std::vector<std::filesystem::path> files;   // every file read: the scene, then its includes
    int objects = 0, lights = 0, textures = 0;  // what the scene came to
};

ImportResult importFile(const std::filesystem::path& file, const ImportOptions& options = {});
ImportResult importSource(const std::string& source, const std::filesystem::path& file,
                          const ImportOptions& options = {});

// Where POV-Ray keeps its include files (colors.inc, textures.inc ...) on this
// machine: the folders that exist, the usual installation places first.
std::vector<std::filesystem::path> standardIncludeDirs();

// .pov or .inc: a file the importer is for.
bool isPovFile(const std::filesystem::path& file);

} // namespace strahl::pov
