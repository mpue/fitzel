#pragma once

#include <string>
#include <vector>

#include "CodeEditor.hpp"
#include "CustomShader.hpp"

// GLSL for the code editor (CodeEditor.hpp): the colouring of a custom shader
// (CustomShader.hpp) and the words the completion offers -- GLSL's own types and
// functions, the engine's fz_ library, the Surface's fields -- each with the
// line of documentation the popup shows beside it.
namespace glsl {

const CodeEditor::LanguageDefinition& language();

struct Word {
    std::string name;
    std::string signature;   // "float fz_noise(vec3 p)"
    std::string help;        // one line
    enum class Kind { Keyword, Type, Function, Field, Variable, Parameter } kind;
};

// Everything a shader of `kind` can name, for the completion: the language, the
// built-ins of its kind, the fields after "s." (`afterDot`), and the parameters
// the code declares itself.
std::vector<Word> words(customshader::Kind kind, bool afterDot,
                        const std::vector<customshader::Param>& params);

} // namespace glsl
