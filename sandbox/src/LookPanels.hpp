#pragma once

#include <functional>
#include <string>

#include <glm/glm.hpp>

#include "Ocean.hpp"
#include "PostLook.hpp"
#include "ShaderValues.hpp"
#include "VolumetricFog.hpp"
#include "WeatherPreset.hpp"

namespace customshader { class Library; }

namespace fitzel { class AssetDatabase; class EnvironmentIBL; class Renderer; }

// The panels that set how the picture looks: "Sky & atmosphere" (time of day,
// the cloud deck and its layers, the height haze and the world's volumetric
// fog), "Post processing" (the post chain, one section per effect, each with
// its own switch) and "Shadows & reflections" (the renderer's cascade split,
// contact shadows, SSR and the reflection probe). Out of main() with the
// settings they edit. Editor only; each draws nothing while its `show` is false.
namespace lookui {

struct SkyPanelState {
    bool&  show;
    float& timeOfDay;
    bool&  timePaused;
    float& dayLength;
    weather::Sky&            sky;
    VolumetricFog::Settings& volFog;
    glm::vec3                cameraPos;         // "Centre on camera"
    std::function<float(float, float)> groundAt; // "Sit on ground"
};
void drawSkyPanel(const SkyPanelState& s);

struct PostPanelState {
    bool&     show;
    PostLook& look;
    bool&     postFx;            // the viewport's Post FX switch (Toolbar)
    bool      playMode = false;  // Play always shows the look: the switch is off
    float     autoExposureScale = 1.0f; // what auto exposure is doing now (PostChain)
    // The scene's custom post stack (CustomShader.hpp): its entries, the
    // library they name, the asset database for their textures, and the shader
    // editor to open one in / a new post shader to make (returns its id).
    std::vector<customshader::PostEntry>* postShaders = nullptr;
    const customshader::Library*          shaders     = nullptr;
    fitzel::AssetDatabase*                assetDb     = nullptr;
    std::function<void(fitzel::AssetId)>  editShader;
    std::function<fitzel::AssetId(const std::string&)> newShader;
};
void drawPostPanel(const PostPanelState& s);

struct ShadowsPanelState {
    bool&             show;
    PostLook&         look;      // contact shadows, SSR, the probe's size and rate
    fitzel::Renderer& renderer;  // cascade split, the probe's cubes
};
void drawShadowsPanel(const ShadowsPanelState& s);

// "Environment": image-based lighting from an HDRI panorama picked from the
// asset library (.hdr / .exr textures that are not a material's maps).
struct EnvironmentPanelState {
    bool&                   show;
    fitzel::EnvironmentIBL& environment;
    fitzel::AssetDatabase&  assetDb;
    std::string&            hdriLoaded;    // the panorama's library path ("" = none)
    std::string&            hdriAbsPath;   // ...and its file (the offline renderer's)
    bool&                   iblEnabled;
    bool&                   iblSkybox;     // draw it as the sky background
    float&                  iblIntensity;
    bool&                   iblAbsolute;   // its own brightness, not normalised
    // The sky light (Renderer::setSkyLight): the live sky lights the ambient
    // when no HDRI does -- by day as bright as it really is (skyLightReal) or
    // as the scene's tuned ambient -- times the strength.
    bool&                   skyLight;
    bool&                   skyLightReal;
    float&                  skyLightStrength;
};
void drawEnvironmentPanel(const EnvironmentPanelState& s);

// "Water": the open water -- the wind that raises its sea, the waves things
// make on it, and how it looks.
struct WaterPanelState {
    bool&            show;
    float&           level;
    ocean::Settings& sea;          // wind, direction, fetch, swell, detail
    float&           choppiness;
    float&           whitecaps;
    float&           wakeStrength;
    float&           wakeSpeed;
    float&           distortion;   // how far waves bend what is seen in and through them
    float&           foamWidth;
    float&           reflectivity; // max mirror strength (Fresnel cap)
    float&           clarity;      // higher = clearer (less depth tint)
    float&           ior;          // index of refraction (Fresnel + bend)
    glm::vec3&       tint;
    float&           reflScale;    // reflection/refraction resolution, fraction of the view
    float&           breakers;     // surf on the shores: 0 = none, 1 = what the sea sends
    float&           spray;        // spray off breakers, crests, splashes and bows
    // What the settings come to, for the readout (from the ocean itself).
    float            waveHeight;   // significant, m
    float            waveLength;   // of the biggest waves, m
};
void drawWaterPanel(const WaterPanelState& s);

} // namespace lookui
