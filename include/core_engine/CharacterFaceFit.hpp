#pragma once
// Large-scale shape of a face as two curves over its height: how far the
// outline moves out (front) and the middle line forward (profile). Used by the
// contour sliders (temple_width, chin_sharpness, ...) and to match a reference
// that has been measured. The curves bend the space around the head, so eyes,
// lashes, hair and accessories come along.
#include "../../vendor/nlohmann/json.hpp"
#include "CharacterFaceShape.hpp"
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace ilmeee::chargen {

// Everything in face heights (chin to eye line), so it scales with the head.
struct FaceFit {
  static constexpr int kKnots = 31; // levels -0.1 .. 1.4 of FaceShape
  static constexpr float kStep = 0.05f, kMost = 0.25f;
  static float Level(int i) { return FaceShape::kLowest + kStep * (float)i; }

  std::vector<float> width, profile; // kKnots each, or both empty
  float eyes = 0.0f;                 // each eye outwards
  std::vector<float> jaw;            // jaw line up, FaceShape::kJaw or empty
  float under = NAN;                 // height above the chin where its underside meets the neck
  // Changes of the eye opening (as in FaceShape) and the mouth.
  float inner = 0.0f, outer = 0.0f;
  std::vector<float> lidTop, lidBottom; // FaceShape::kLid each, or both empty
  float mouthHalf = 0.0f, mouthY = 0.0f, mouthCorner = 0.0f;

  bool Empty() const { return width.empty(); }
  bool HasUnder() const { return std::isfinite(under); }
};
nlohmann::json FaceFitToJson(const FaceFit &fit);
FaceFit FaceFitFromJson(const nlohmann::json &json); // throws std::runtime_error

// Whether a face slider is one of the curves here instead of a morph target.
bool HasContour(const std::map<std::string, float> &faceMorphs);
// Whether eyes or mouth change their shape: DetailField has something to do.
bool HasDetail(const FaceFit &fit, const std::map<std::string, float> &faceMorphs);

// The curves a head is built from (scripts/anime_template_head_v2.py): outline
// from the front, jaw line, middle line. Templates without them are bent by
// FaceField.
class Curve { // monotone cubic: no overshoot between two keys
public:
  Curve() = default;
  explicit Curve(std::vector<glm::vec2> keys);
  float operator()(float x) const;
  const std::vector<glm::vec2> &Keys() const { return keys_; }

private:
  std::vector<glm::vec2> keys_;
  std::vector<float> slope_;
};
struct HeadCurves {
  float eye = 0.0f;                                      // height of the eye line, metres
  float skullY = 0.0f, skullRise = 0.0f, skullX = 0.0f, skullFront = 0.0f, skullBack = 0.0f;
  float tipLevel = 0.0f, tipWidth = 0.0f;                // below: a rounded tip
  float chinZ = 0.0f, jawY = 0.0f, jawBow = 1.0f;
  float ball = 0.0f, jawRow = 0.0f, neckRow = 0.0f, bend[2] = {0.0f, 0.0f};
  Curve outline, behind, front, back, power;             // outline over levels, behind over degrees
  std::vector<std::vector<float>> neck;                  // height front, side, back, half width, front, back
  std::vector<glm::vec2> jaw;                            // angle, height; see Prepare

  bool Valid() const { return eye > 0.0f; }
  void Prepare(); // after a change
  // The surface without its relief; at = (angle around the head, row).
  glm::vec3 Point(glm::vec2 at) const;
  float Outline(float y) const;

private:
  struct Section {
    float half, front, back, power;
  };
  Section At(float y) const;
  float JawZ(float y) const;
  float JawHeight(float angle) const;
  glm::vec3 Shell(float angle, float y) const;
  glm::vec3 Neck(float angle, size_t ring) const;
  glm::vec3 Row(glm::vec2 at) const;
};
HeadCurves HeadCurvesFromJson(const nlohmann::json &json); // throws std::runtime_error

// Rebuilds a head from changed curves. Every point of face and eyes knows its
// place on the surface; hair and accessories follow the width of the skull.
class HeadField {
public:
  HeadField(const HeadCurves &curves, const FaceShape &now, const FaceFit &fit,
            const std::map<std::string, float> &faceMorphs);
  glm::vec3 Offset(const glm::vec3 &p, glm::vec2 at) const;
  glm::vec3 Around(const glm::vec3 &p) const;

private:
  FaceShape now_;
  HeadCurves was_, is_;
  Curve fine_;
  float unit_ = 1.0f, eyes_ = 0.0f;
};

class FaceField {
public:
  // `now`: the face before it is bent.
  FaceField(const FaceShape &now, const FaceFit &fit, const std::map<std::string, float> &faceMorphs);
  glm::vec3 Offset(const glm::vec3 &p) const;
  const std::vector<float> &Width() const { return width_; }
  const std::vector<float> &Broad() const { return broad_; }
  const std::vector<float> &Fine() const { return fine_; }

private:
  FaceShape now_;
  std::vector<float> width_, broad_, fine_; // the profile split by detail
  std::vector<float> jaw_; // empty = as it is
  float eyes_ = 0.0f;
};

// Lids and lips, after FaceField. For the skin of the face with its lashes; the
// eyes behind it only grow if the opening would show their edge.
class DetailField {
public:
  // `now`: the face before this change, `skin`: its triangles.
  DetailField(const FaceShape &now, const FaceFit &fit, const std::map<std::string, float> &faceMorphs,
              const std::vector<glm::vec3> &skin);
  // `lips`: how much of the mouth's movement reaches the point.
  glm::vec3 Offset(const glm::vec3 &p, float lips = 1.0f) const;
  glm::vec3 EyeOffset(const glm::vec3 &p) const;
  float EyeScale() const { return eyeScale_; }
  float LidDrop() const { return lidDrop_; } // metres the highest point of the upper lid comes down

private:
  float Depth(float x, float y) const; // the skin without its openings
  glm::vec3 Along(const glm::vec3 &p, glm::vec2 move) const;

  FaceShape now_;
  float inner_ = 0.0f, outer_ = 0.0f, half_ = 0.0f, height_ = 0.0f, corner_ = 0.0f; // metres
  std::vector<float> top_, bottom_;
  float eyeScale_ = 1.0f, lidDrop_ = 0.0f, cell_ = 0.0f;
  std::vector<float> depth_;
};

// One step towards `target`, which has the size of `now`.
// `curves`: for a head with HeadCurves.
void ImproveFit(FaceFit &fit, const FaceShape &target, const FaceShape &now, bool curves = false);

} // namespace ilmeee::chargen
