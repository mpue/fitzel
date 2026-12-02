#pragma once

#include <functional>
#include <vector>

#include "CustomShader.hpp"

namespace fitzel { class AssetDatabase; }
class Document;
struct MaterialDef;

// The controls for a custom shader's parameters (CustomShader.hpp): the one set
// of them the Materials panel, the post stack and the shader editor's preview
// all draw, so a parameter looks and behaves the same wherever it is set.
//
// Every control can be set without a steady hand: a colour opens a picker, a
// number with a range is a slider that takes a click anywhere on it (or a
// typed value: double-click), a number without one has steppers, a texture slot
// takes a drop from the Assets panel or a pick from a list. A value that
// differs from the shader's default gets a reset button; one that is reset is
// taken out of the stored values altogether, so a later change of the default
// in the shader reaches it.
namespace shaderui {

// Draw the parameters' controls; true on the frames a value changed.
bool params(const std::vector<customshader::Param>& params, customshader::Values& values,
            fitzel::AssetDatabase& db, const char* idScope);

// A combo of the library's shaders of `kind`, "(none)" first when `allowNone`.
// True when the choice changed.
bool shaderCombo(const char* label, const customshader::Library& lib, customshader::Kind kind,
                 fitzel::AssetId& id, bool allowNone, float width = 0.0f);

// One line saying whether the shader compiles: green, or the first error.
void status(const customshader::Library::Entry* e);

// A shader is worn through a material: what an object is given is always a
// material. This is the one a shader picked straight from an object's list
// arrives through -- the library's material named after the shader and wearing
// it, or, when there is none, a new one made for it (saved with the project like
// any material, its values the shader's defaults). Returns its index.
int materialFor(Document& doc, const customshader::Library::Entry& e);

// The surface shaders of the library as rows of an open material combo (an
// object's, a model part's): a heading, then one Selectable per shader that
// matches `filter`. A click makes or finds its material (materialFor) and
// returns that material's index; -1 when nothing was clicked.
int shaderRows(Document& doc, const customshader::Library& lib, const char* filter);

} // namespace shaderui
