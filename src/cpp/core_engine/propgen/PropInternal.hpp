#pragma once
// Internals of the part-based prop generator: geometry, materials and bake.
// See include/core_engine/PropGenerator.hpp for the public side.
#include "../../../../include/core_engine/PropGenerator.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>
#include <memory>

namespace ilmeee::envgen::detail {

using glm::mat4;
using glm::vec2;
using glm::vec3;
inline constexpr float kPi = 3.14159265358979323846f;

// ---- Random numbers ---------------------------------------------------------

inline uint32_t Hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  return x ^ (x >> 16);
}
inline uint32_t Hash(uint32_t a, uint32_t b) { return Hash(a * 0x9E3779B1u ^ Hash(b + 0x6A09E667u)); }
uint32_t HashText(const std::string &text); // FNV-1a, same on every platform
inline float Unit(uint32_t h) { return (float)(h & 0xFFFFFFu) / 16777216.0f; }

struct Random {
  uint32_t state;
  explicit Random(uint32_t seed) : state(Hash(seed, 0xB5297A4Du) | 1u) {}
  uint32_t Next() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
  }
  float operator()() { return Unit(Next() >> 4); }
  float Range(float a, float b) { return a + (b - a) * (*this)(); }
  float Signed(float amount) { return Range(-amount, amount); }
  int Int(int a, int b) { return b <= a ? a : a + (int)(Next() % (uint32_t)(b - a + 1)); }
  bool Chance(float p) { return (*this)() < p; }
};

inline float Saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
inline float Smooth(float a, float b, float v) {
  const float t = Saturate((v - a) / (b - a));
  return t * t * (3.0f - 2.0f * t);
}
bool ParseColor(const std::string &hex, vec3 &out);
std::string ColorToHex(const vec3 &color);
// Small hue / saturation / brightness shift.
vec3 ShiftColor(const vec3 &color, float hue, float saturation, float value);

// ---- Materials --------------------------------------------------------------

enum class Mat : uint8_t {
  Wood, PaintedWood, Metal, PaintedMetal, Chrome, Ceramic, Plastic, Paper, Pages,
  Cloth, Fabric, Leather, Stone, Concrete, Plaster, Brick, Tile, Bark, Foliage,
  Rubber, Glass, Water, Glow, Asphalt, Grass, Dirt,
};
bool ParseMaterial(const std::string &name, Mat &out); // also the v1 names
const char *MaterialName(Mat m);
vec3 DefaultColor(Mat m);

struct Surface {
  Mat mat = Mat::Wood;
  vec3 color{0.6f};
  vec3 accent{-1.0f}; // < 0 = derived from color
  float wear = 1.0f;  // multiplies the recipe's wear
  float roughness = 1.0f;
  float scale = 1.0f;  // pattern size
  int grain = 0;       // wood/metal/pages direction: 0 long side, 1 s, 2 t
  float density = 1.0f; // texels per metre, relative
  bool engraved = false; // text is cut into the surface
  float moss = 0.0f;     // green growth on upward and damp places
  uint32_t seed = 0;
};

// ---- Geometry ---------------------------------------------------------------

struct Vertex {
  vec3 pos;
  vec3 normal;
  vec2 st; // metres inside the chart
};

// Convex edge inside or around a chart, where paint chips first.
struct EdgeLine {
  vec2 a, b;
};

// One unwrapped patch of surface in metres.
struct Chart {
  int part = 0;
  Surface surface;
  vec2 size{0.0f};
  std::vector<EdgeLine> edges;
  vec3 facing{0.0f}; // area-weighted normal (decals pick their face with it)
  float area = 0.0f;
  bool rotated = false; // atlas placement
  vec2 origin{0.0f};    // pixels
};

struct Part {
  std::string name;
  std::vector<Vertex> verts;
  std::vector<uint32_t> tris;     // 3 per triangle
  std::vector<int> triChart;      // 1 per triangle
  std::string texture;            // colour override
  float textureTile = 0.0f;
};

struct ImportedPart {
  std::string name;
  std::string meshPath; // for messages
  struct Piece {
    std::string material, texture; // absolute source image, "" = none
    glm::vec4 color{1.0f};
    float alphaCutoff = 0.0f;
    std::vector<Vertex> verts; // st = the file's uv
    std::vector<uint32_t> tris;
  };
  std::vector<Piece> pieces;
};

struct Ring { // cross-section of a loft
  float y = 0, rx = 0, rz = 0;
  float cx = 0, cz = 0;
  float power = 2.0f; // 2 = ellipse, higher = squarer
  bool sharp = false; // crease even if the profile bends only a little
};

struct DecalPlacement {
  PropDecal decal;
  int chart = -1;
  vec2 center{0.0f};
  vec2 box{0.0f}; // text is fitted into this, 0 = from decal.size
  uint32_t seed = 0;
};

class Assembly {
public:
  std::vector<Part> parts;
  std::vector<Chart> charts;
  std::vector<ImportedPart> imported;
  std::vector<DecalPlacement> decals;
  float lod = 1.0f;     // < 1 = fewer segments, for scenery that repeats a lot
  bool grounded = true; // the floor at y = 0 occludes, so dirt gathers there
  float groundY = 0.0f;

  // Everything added afterwards belongs to this part and has this surface.
  // Calling it again with the same name continues that part, so one part can
  // hold many colours (books on a shelf).
  void Begin(const std::string &name, const Surface &surface);
  mat4 xform{1.0f};
  // Bends finished geometry (sagging shelf, curled page), before xform.
  std::function<vec3(const vec3 &)> warp;

  // `faces` leaves out sides nobody can see; see the Face bits.
  enum Face : unsigned { Front = 1, Back = 2, Right = 4, Left = 8, Top = 16, Bottom = 32, All = 63 };
  void RoundedBox(vec3 lo, vec3 hi, float bevel, int bevelSegs = 2, glm::ivec3 sub = glm::ivec3(1),
                  unsigned faces = All);
  // Centre of the bottom face + size.
  void BoxAt(const vec3 &base, const vec3 &size, float bevel, int bevelSegs = 2) {
    RoundedBox(base - vec3(size.x * 0.5f, 0, size.z * 0.5f),
               base + vec3(size.x * 0.5f, size.y, size.z * 0.5f), bevel, bevelSegs);
  }
  // Skin through the rings, in order; normals follow the direction of travel
  // (upwards = outside). Flat ends are closed when asked: the start faces
  // down, the end up.
  void Loft(const std::vector<Ring> &rings, int segments, bool capStart, bool capEnd);
  // Profile of (radius, height) turned around Y.
  void Lathe(const std::vector<vec2> &profile, int segments, bool capStart = true, bool capEnd = true);
  void Cylinder(const vec3 &base, float radius, float height, int segments, float bevel = 0.0f);
  // Closed outline in XY (either winding), pushed from z0 to z1.
  void Extrude(std::vector<vec2> outline, float z0, float z1, float bevel = 0.0f);
  void Tube(const std::vector<vec3> &path, float radius, int segments, bool caps = true,
            float endRadius = -1.0f);
  // Catmull-Clark subdivision of a closed quad cage.
  void Subdivided(std::vector<vec3> points, std::vector<std::array<int, 4>> quads, int levels);
  // Box cage with pushed-in corners: cushions, pillows, sacks.
  void Cushion(const vec3 &lo, const vec3 &hi, float puff, int levels = 3);
  void Blob(const vec3 &center, const vec3 &radii, float roughness, uint32_t seed, int detail);

  void Bounds(vec3 &lo, vec3 &hi) const;
  void PartBounds(const Part &part, vec3 &lo, vec3 &hi) const;
  size_t TriangleCount() const;
  int FindPart(const std::string &name) const;
  // Chart of `part` that faces `face` ("front" = +Z) best, or -1.
  int FindChart(const std::string &part, const std::string &face) const;
  // Adds a decal by part / face; false if there is no such face.
  bool AddDecal(const PropDecal &decal, uint32_t seed);
  // Same on a known chart.
  void AddDecalAt(int chart, const PropDecal &decal, uint32_t seed, vec2 box = vec2(0.0f));
  int ChartCount() const { return (int)charts.size(); }

private:
  int current_ = -1;
  Surface surface_;
  int NewChart(const vec2 &size);
  Part &Cur() { return parts[(size_t)current_]; }
  uint32_t Put(const vec3 &pos, const vec3 &normal, const vec2 &st);
  void Tri(uint32_t a, uint32_t b, uint32_t c, int chart); // turned to its normals
  void AddTri(uint32_t a, uint32_t b, uint32_t c, int chart);
  void Disc(const std::vector<vec3> &outline, const vec3 &normal);
  void Grid(int chart, int nu, int nv, const std::function<void(int, int, Vertex &)> &at);
};

std::vector<vec2> RectOutline(float w, float h);
std::vector<vec2> RoundedOutline(float w, float h, float r, int segs = 4); // origin bottom centre

// ---- Noise ------------------------------------------------------------------

// Value noise. A period > 0 (in lattice cells) makes that axis tile.
float Noise(vec2 p, uint32_t seed, glm::ivec2 period = glm::ivec2(0));
float Fbm(vec2 p, int octaves, uint32_t seed, glm::ivec2 period = glm::ivec2(0));
float Noise(const vec3 &p, uint32_t seed);
float Fbm(const vec3 &p, int octaves, uint32_t seed);

// ---- Shading ----------------------------------------------------------------

struct ShadeInput {
  vec3 pos{0.0f};    // object space, metres
  vec3 normal{0, 1, 0};
  vec2 st{0.0f};     // metres on the patch
  vec2 size{1.0f};   // of the patch
  float occlusion = 1.0f; // 1 = open
  float edge = 1.0f;      // metres to the nearest convex edge
  float height = 1.0f;    // metres above the floor
  vec2 period{0.0f};      // tileable patch in metres, 0 = not tiling
};
struct Shade {
  vec3 albedo{0.5f};
  float roughness = 0.6f, metallic = 0.0f;
  float height = 0.0f; // metres, for the normal map
  float alpha = 1.0f;
};
// Clean material, then `between` (prints, labels, image colours), then wear
// (0..1) on top of both.
Shade EvaluateSurface(const Surface &surface, float wear, const ShadeInput &in,
                      const std::function<void(Shade &)> *between = nullptr);
vec3 RustColor(const vec3 &pos, uint32_t seed);

struct Image {
  int width = 0, height = 0, channels = 3;
  std::vector<uint8_t> pixels;
  void Resize(int w, int h, int c) {
    width = w, height = h, channels = c;
    pixels.assign((size_t)w * (size_t)h * (size_t)c, 0);
  }
};
bool WritePng(const std::string &path, const Image &image);

struct MaterialMaps {
  Image albedo, normal, orm;
};
// Tileable maps for walls, floors and terrain. `size` = metres covered. With
// `verticalSpan` v runs from ceiling to floor once, and dirt collects there.
MaterialMaps BakeTileable(const Surface &surface, float wear, vec2 size, glm::ivec2 pixels,
                          bool verticalSpan);
// Loose dirt along a wall foot: RGBA, denser towards v = 1.
Image BakeDirtStrip(float wear, vec2 size, glm::ivec2 pixels, uint32_t seed);

struct BakedVertex {
  vec3 pos, normal;
  vec2 uv;
};
struct BakedProp {
  std::vector<BakedVertex> verts;
  std::vector<uint32_t> tris;
  MaterialMaps maps;
};
// Unwraps, ray-traces occlusion and paints the atlas. `textureSize` 0 = from
// the surface area, up to `maxTexture`.
bool BakeAssembly(Assembly &assembly, float wear, int textureSize, BakedProp &out,
                  std::string &error, int maxTexture = 2048);

// Runs fn(begin, end) on several threads.
void Parallel(int count, int grain, const std::function<void(int, int)> &fn);

// ---- Library ----------------------------------------------------------------

const std::vector<PropTypeInfo> &LibraryTypes(); // schemas, PropTypes() serves them

struct Params { // typed access to resolved values
  const nlohmann::json &values;
  float F(const char *key) const { return values.at(key).get<float>(); }
  int I(const char *key) const { return values.at(key).get<int>(); }
  bool B(const char *key) const { return values.at(key).get<bool>(); }
  std::string S(const char *key) const { return values.at(key).get<std::string>(); }
  vec3 C(const char *key) const {
    vec3 c(0.5f);
    ParseColor(S(key), c);
    return c;
  }
};
// Builds the parts of a type; wear only steers choices such as leaning books.
bool BuildProp(const std::string &type, const nlohmann::json &params, uint32_t seed, float wear,
               Assembly &out);
// BuildProp + overrides + decals of the spec.
bool AssembleProp(const std::string &type, const PropSpec &spec, uint32_t seed, float wear,
                  const std::string &projectRoot, Assembly &out, std::string &error);

} // namespace ilmeee::envgen::detail
