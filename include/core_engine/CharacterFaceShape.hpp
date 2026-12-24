#pragma once
// The bare shape of a head, measured on the mesh: hair, lashes and shading do
// not count. Faces of different size are compared by lining up the eye line
// and the chin, so the numbers say how the shape differs, not the scale.
#include "../../vendor/nlohmann/json.hpp"
#include "ModelThumbnail.hpp"
#include <string>
#include <vector>

namespace ilmeee::chargen {

// Metres; x to the model's left, y up, z forward (after its frontYaw).
struct FaceShape {
  // Heights are levels: 0 = tip of the chin, 1 = middle of the eyes.
  static constexpr float kLowest = -0.1f, kStep = 0.025f;
  static constexpr int kLevels = 61; // up to 1.4, the forehead

  float eyeY = 0.0f, chinY = 0.0f;
  float eyeZ = 0.0f;            // surface of the middle line at the eyes
  float eyeDistance = 0.0f;     // between the middles of both eyes
  float noseLevel = 0.0f;       // height of the nose tip
  std::vector<float> halfWidth; // outline from the front, without the ears; 0 = nothing there
  std::vector<float> profile;   // z of the middle line; relative to the eye line

  bool Valid() const { return halfWidth.size() == (size_t)kLevels; }
  float Height() const { return eyeY - chinY; }
  float Y(float level) const { return chinY + level * Height(); }
  static float Level(int i) { return kLowest + kStep * (float)i; }
  // Linear between the measured levels.
  static float At(const std::vector<float> &values, float level);
};

// False with a reason when the model has no recognizable face and eyes.
bool MeasureFace(const PreviewMesh &mesh, float frontYaw, FaceShape &out, std::string &why);

nlohmann::json FaceShapeToJson(const FaceShape &shape);
FaceShape FaceShapeFromJson(const nlohmann::json &json); // invalid shape if malformed

// The reference scaled to the character, in mm: per level the half width and
// the profile of both, and the change the character needs.
nlohmann::json CompareFaceShapes(const FaceShape &reference, const FaceShape &character);
// Mean distance of the outlines in mm: {front, profile}.
glm::vec2 FaceShapeError(const FaceShape &reference, const FaceShape &character);

} // namespace ilmeee::chargen
