#pragma once
// Visual references for generated characters: pictures (concept art) or a 3D
// model (.vrm/.glb/.gltf/.fbx/.pmx/.obj) the character should end up looking like.
//
// They live next to the character, in <character folder>/reference/:
//   front.png side.png back.png face.png   the views that are available
//   reference.json                         where each one came from
// A 3D model is only rendered into those pictures, never copied.
//
// Comparisons draw the baked character with the same software rasterizer,
// camera and light as model references. No Vulkan or UI dependency.
#include <array>
#include <map>
#include <string>
#include <vector>

namespace ilmeee::chargen {

// front, side, back, face: file stems and display order.
const std::vector<std::string> &ReferenceViews();

struct ReferenceView {
  std::string kind;   // "model" | "image"
  std::string source; // file name it came from (no folder: projects are shared)
};
struct CharacterReference {
  std::map<std::string, ReferenceView> views; // only views whose picture exists
};

struct ReferenceInput {
  std::string model;                         // "" = none; fills every view
  float frontYaw = 0.0f;                     // degrees, for models not facing +Z
  std::map<std::string, std::string> images; // view -> path, wins over the model
  // x, y, width, height as 0..1 of the front image, used as the face view.
  bool hasFaceCrop = false;
  std::array<float, 4> faceCrop{};
  bool clear = false; // forget the previous reference first
};

struct ReferencePicture {
  std::string view;
  int width = 0, height = 0;
  std::vector<unsigned char> png;
};

// <folder of the character's model>/reference
std::string ReferenceDirForAsset(const std::string &modelPath);
CharacterReference LoadCharacterReference(const std::string &referenceDir);

// Everything is read and rendered before anything on disk changes.
bool SetCharacterReference(const std::string &referenceDir, const ReferenceInput &input,
                           CharacterReference &out, std::string &error);

// One picture per view: reference on the left, the character on the right.
// Empty `views` = every view that has a reference.
bool CompareCharacterReference(const std::string &modelPath, const std::string &referenceDir,
                               const std::vector<std::string> &views,
                               std::vector<ReferencePicture> &out, std::string &error);

} // namespace ilmeee::chargen
