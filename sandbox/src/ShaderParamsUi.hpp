#pragma once

#include <functional>
#include <vector>

#include "CustomShader.hpp"

namespace fitzel { class AssetDatabase; }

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

} // namespace shaderui
