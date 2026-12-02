#pragma once

#include <string>

#include <fitzel/world/Model.hpp>

// A rigged model written out as binary glTF: what the Retarget window takes as
// a character, and what every other tool reads.
//
// The model is whatever the loaders made of it (ModelData): its skinned
// primitives as indexed meshes with their joints and weights, one skin over
// every joint, the joints as nodes in their rest pose, the clips as glTF
// animations, the blend shapes as morph targets (sparse, named in
// extras.targetNames as Blender writes them) with their weights animated, the
// materials as metallic-roughness with their maps -- colour (JPEG when it has
// no alpha), normal, the occlusion-roughness-metalness map Fitzel already
// packs the way glTF wants it, emission -- and glass as
// KHR_materials_transmission.
//
// The joints come out in metres and Y up: a root hanging from an armature that
// scales and turns (a USD stage in centimetres, Z up) takes that into its own
// rest transform and its keys, every joint below scales its translations, and
// the inverse bind matrices follow -- the skin deforms exactly as before, and a
// retargeter sees hips at a height in metres. What no joint moves (a stage, a
// floor that came along in the file) is left out.
namespace rigglb {

// `md` as a .glb at `path`. False with `err` set when there is no skeleton or
// the file cannot be written.
bool write(const fitzel::ModelData& md, const std::string& path, std::string& err);

// The character in a USD file (UsdSkel: Character Creator, iClone, Omniverse)
// as the .glb that sits beside it: characterGlbFor(usd).
bool fromUsd(const std::string& usd, std::string& err);

// Where fromUsd writes: "Worker.usd" -> "Worker.glb" in the same folder, or
// -- that folder read-only, as Omniverse leaves a collected asset -- in the
// nearest folder above it that may be written.
std::string characterGlbFor(const std::string& usd);

} // namespace rigglb
