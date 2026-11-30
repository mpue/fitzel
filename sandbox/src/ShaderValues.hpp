#pragma once

#include <map>
#include <string>

#include <glm/glm.hpp>

#include <fitzel/asset/AssetId.hpp>

namespace customshader {

// What a material, or an entry of the post stack, gives a custom shader's
// parameters (CustomShader.hpp): numbers (every type but textures, as a vec4)
// and textures (asset GUIDs), by the uniform's name. A parameter with no value
// takes its @default. Apart from CustomShader.hpp so the scene's types can hold
// it without the JSON and the compiler coming along.
struct Values {
    std::map<std::string, glm::vec4>       num;
    std::map<std::string, fitzel::AssetId> tex;
    bool empty() const { return num.empty() && tex.empty(); }
};

// One entry of a scene's post stack: a post shader, whether it runs, and this
// scene's values for it. The stack runs in its order (PostChain::setUserPasses).
struct PostEntry {
    fitzel::AssetId shader;
    bool            enabled = true;
    Values          values;
};

} // namespace customshader
