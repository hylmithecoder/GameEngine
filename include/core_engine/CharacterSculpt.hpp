#pragma once
// Freeform sculpting of generated characters. A recipe holds a list of brush
// strokes that every bake applies, in order, after the morphs: they survive
// changes of parts, colors and sliders, and each one can be removed again.
//
// Strokes are placed relative to a named landmark ("nose_tip", "thigh_l"), so
// they follow when a slider moves that spot. Space: metres, feet at y = 0,
// facing +Z; the character's left (_l) is +X.
#include "../../vendor/nlohmann/json.hpp"
#include "GltfModel.hpp"
#include <functional>
#include <glm/glm.hpp>
#include <map>
#include <string>
#include <vector>

namespace ilmeee::chargen {

struct SculptPoint {
  std::string anchor;     // landmark
  glm::vec3 offset{0.0f}; // from the landmark
};

struct SculptArea {
  SculptPoint center;
  glm::vec3 radius{0.03f}; // full effect in the inner 40%, fading out to the edge
};

struct SculptStroke {
  // move | inflate | scale | rotate | smooth | pinch | crease | flatten
  std::string tool;
  std::string anchor;               // landmark
  glm::vec3 offset{0.0f};           // from the landmark to the brush center
  glm::vec3 radius{0.03f};          // ellipsoid; the effect fades out to its edge
  glm::vec3 value{0.0f};            // move: delta; scale: factors; rotate, pinch: axis;
                                    // flatten: normal (0 = none given)
  float amount = 0.0f;              // inflate, crease: metres; rotate: degrees; others: 0..1
  std::string falloff = "smooth";   // smooth | linear | sharp | constant
  // Instead of anchor + offset: the brush runs along a curve through these
  // points, on the surface where both ends of a section lie on it.
  std::vector<SculptPoint> path;
  int subdivide = 0;                // refine the mesh under the brush first, 0..2 times
  // Landmarks as the strokes before this one left them. False (their place
  // before any stroke) in recipes from before this field existed.
  bool follow = false;
  bool mirror = true;               // same on the other side
  // Masks: works only inside `only` (if any) and not inside `protect`.
  std::vector<SculptArea> only, protect;
  std::vector<std::string> surfaces; // empty = everything but hair and accessory
};

constexpr size_t kMaxSculptStrokes = 256;

// Surface ids: face, eyes, skin, hair, top, top_accent, bottom, shoes, accessory.
const std::vector<std::string> &SculptSurfaces();
// The glTF material a surface id stands for.
std::string SurfaceMaterial(const std::string &surface);
bool StrokeTouchesSurface(const SculptStroke &stroke, const std::string &surface);

nlohmann::json StrokeToJson(const SculptStroke &stroke);
// Both throw std::runtime_error with a message that says what to change.
// `place` gets the stroke (surfaces already set) and a [x, y, z] position or a
// pick object and returns that point in model space; without it only "anchor"
// (+ "offset") is accepted, as stored in recipes. Strokes made with it follow
// the landmarks.
using Landmarks = std::map<std::string, glm::vec3>;
using StrokePlacer = std::function<glm::vec3(const SculptStroke &, const nlohmann::json &)>;
SculptStroke StrokeFromJson(const nlohmann::json &json, const Landmarks *landmarks = nullptr,
                            const StrokePlacer &place = {});

struct SculptTarget {
  std::string surface;
  std::vector<gltf::Vertex> *vertices = nullptr;
  std::vector<uint32_t> *indices = nullptr;
  // Expression offsets, each aligned with `vertices` (or empty).
  std::vector<std::vector<glm::vec3> *> expressions;
};
struct SculptReport {
  // Per stroke, how many distinct points it reached (0 when its part is not
  // worn, for example).
  std::vector<size_t> touched;
  // {smooth stroke, earlier crease or pinch it softens again}
  std::vector<std::pair<size_t, size_t>> blunted;
};
// Deforms the targets and the joints that move them, and moves the landmarks
// along.
SculptReport ApplySculpt(const std::vector<SculptStroke> &strokes,
                                Landmarks &landmarks, std::vector<SculptTarget> &targets,
                                std::vector<SkeletonBone> &skeleton);

} // namespace ilmeee::chargen
