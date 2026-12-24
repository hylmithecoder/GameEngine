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

  // Opening of an eye, both sides averaged. Lids: height above the eye line at
  // kLid places from the inner to the outer corner. Empty if not found.
  static constexpr int kLid = 9;
  float eyeInner = 0.0f, eyeOuter = 0.0f; // corners, from the middle of the face
  std::vector<float> lidTop, lidBottom;
  // Closed mouth: half its width (0 = not found), its height above the chin and
  // how much the corners are raised.
  float mouthHalf = 0.0f, mouthY = 0.0f, mouthCorner = 0.0f;

  // Jaw line from the side: its height above the chin at kJaw depths, in face
  // heights behind the eye line; taken where the face has 60 % of its width.
  static constexpr int kJaw = 8;
  std::vector<float> jaw;
  static float JawDepth(int i) { return 0.3f + 0.1f * (float)i; }

  // Under the chin, on the middle line: height above its tip at kUnder depths
  // between the chin and the neck. A clean chin runs back in a straight line.
  static constexpr int kUnder = 4;
  std::vector<float> under;
  static float UnderDepth(int i) { return 0.2f + 0.1f * (float)i; }

  bool HasUnder() const { return under.size() == (size_t)kUnder; }
  bool HasJaw() const { return jaw.size() == (size_t)kJaw; }
  bool HasEyes() const { return lidTop.size() == (size_t)kLid && lidBottom.size() == (size_t)kLid; }
  bool HasMouth() const { return mouthHalf > 0.0f; }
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

// This shape with every length moved towards `goal` (scaled to it) by 0..1.
FaceShape TowardsShape(const FaceShape &shape, const FaceShape &goal, float strength);
// A shape drawn by hand, in face heights: {"width": [[level, value], ...],
// "profile": [...], "eyes": {middle, inner, outer, top: [9], bottom: [9]},
// "mouth": {half, height, corner}, "jaw" and
// "under": [[depth, level], ...]}. Throws std::runtime_error.
FaceShape FaceShapeFromSketch(const nlohmann::json &sketch);

// The reference scaled to the character, in mm: per level the half width and
// the profile of both, and the change the character needs.
nlohmann::json CompareFaceShapes(const FaceShape &reference, const FaceShape &character);
// Mean distance of the outlines in mm: {front, profile}.
glm::vec2 FaceShapeError(const FaceShape &reference, const FaceShape &character);
// Same for the corners and lids of the eyes and the mouth; 0 if not measured.
float JawError(const FaceShape &reference, const FaceShape &character);
float FaceDetailError(const FaceShape &reference, const FaceShape &character);

} // namespace ilmeee::chargen
