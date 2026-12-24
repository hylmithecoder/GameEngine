#pragma once
// Free drawing on the surface of a generated character: tattoos, scars, face
// paint, logos. Like sculpt strokes, paint is kept in the recipe, placed
// relative to landmarks and redone by every bake, on top of the textures.
#include "CharacterSculpt.hpp"

namespace ilmeee::chargen {

struct PaintStroke {
  std::string surface = "face";
  std::vector<SculptPoint> path; // laid onto the surface; a single point is a dot
  std::string color;             // "#RRGGBB"
  float width = 0.002f;          // metres
  float opacity = 1.0f, softness = 0.0f; // 0..1
  bool closed = false;           // connect the end to the start
  bool fill = false;             // color the inside too (closed)
  bool curve = false;            // round the corners
  bool mirror = true;            // same on the other side
};
constexpr size_t kMaxPaintStrokes = 128;

nlohmann::json PaintToJson(const PaintStroke &stroke);
// Throws std::runtime_error; `landmarks` and `place` as in StrokeFromJson.
PaintStroke PaintFromJson(const nlohmann::json &json, const Landmarks *landmarks = nullptr,
                          const StrokePlacer &place = {});

struct Image {
  int width = 0, height = 0;
  std::vector<unsigned char> rgb;
};
// Draws the strokes meant for `surface` into its texture. Returns how many
// pixels each stroke colored (0 for those of other surfaces).
std::vector<size_t> ApplyPaint(const std::vector<PaintStroke> &strokes, const std::string &surface,
                               const std::vector<gltf::Vertex> &vertices,
                               const std::vector<uint32_t> &indices, const Landmarks &landmarks,
                               Image &image);

} // namespace ilmeee::chargen
