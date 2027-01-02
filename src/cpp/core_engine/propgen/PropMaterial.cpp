// Procedural PBR materials: every texel is evaluated from its position, its
// place on the patch and how exposed it is, so wear follows the geometry.
#include "PropInternal.hpp"

#include <atomic>
#include <cstring>
#include <thread>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <stb/stb_image_write.h>
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

namespace ilmeee::envgen::detail {

// ---- Helpers ----------------------------------------------------------------

uint32_t HashText(const std::string &text) {
  uint32_t h = 2166136261u;
  for (const unsigned char c : text)
    h = (h ^ c) * 16777619u;
  return h;
}

bool ParseColor(const std::string &hex, vec3 &out) {
  const size_t off = !hex.empty() && hex[0] == '#' ? 1 : 0;
  if (hex.size() != off + 6)
    return false;
  int v[3] = {0, 0, 0};
  for (size_t i = 0; i < 6; ++i) {
    const char c = hex[off + i];
    const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (d < 0)
      return false;
    v[i / 2] = v[i / 2] * 16 + d;
  }
  out = vec3(v[0], v[1], v[2]) / 255.0f;
  return true;
}

std::string ColorToHex(const vec3 &color) {
  static const char *digits = "0123456789ABCDEF";
  std::string out = "#";
  for (int i = 0; i < 3; ++i) {
    const int v = (int)std::lround(Saturate(color[i]) * 255.0f);
    out += digits[v >> 4];
    out += digits[v & 15];
  }
  return out;
}

vec3 ShiftColor(const vec3 &color, float hue, float saturation, float value) {
  // Rotate around the grey axis, then scale chroma and brightness.
  const float a = hue * 2.0f * kPi, c = std::cos(a), s = std::sin(a);
  const vec3 k(0.57735f);
  vec3 out = color * c + glm::cross(k, color) * s + k * glm::dot(k, color) * (1.0f - c);
  const float grey = glm::dot(out, vec3(0.299f, 0.587f, 0.114f));
  out = (vec3(grey) + (out - grey) * (1.0f + saturation)) * (1.0f + value);
  return glm::clamp(out, 0.0f, 1.0f);
}

void Parallel(int count, int grain, const std::function<void(int, int)> &fn) {
  const int threads = std::clamp((int)std::thread::hardware_concurrency() - 2, 1, 12);
  if (threads == 1 || count <= grain) {
    fn(0, count);
    return;
  }
  std::atomic<int> next{0};
  const auto work = [&] {
    for (int at; (at = next.fetch_add(grain)) < count;)
      fn(at, std::min(count, at + grain));
  };
  std::vector<std::thread> pool;
  for (int i = 1; i < std::min(threads, (count + grain - 1) / grain); ++i)
    pool.emplace_back(work);
  work();
  for (auto &t : pool)
    t.join();
}

bool WritePng(const std::string &path, const Image &image) {
  return stbi_write_png(path.c_str(), image.width, image.height, image.channels, image.pixels.data(),
                        image.width * image.channels) != 0;
}

// ---- Noise ------------------------------------------------------------------

namespace {
inline float Lattice(int x, int y, int z, uint32_t seed) {
  return Unit(Hash((uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)z * 1274126177u + seed * 1442695041u));
}
inline float Fade(float t) { return t * t * (3.0f - 2.0f * t); }
inline int Wrap(int v, int n) { return n <= 0 ? v : ((v % n) + n) % n; }
} // namespace

float Noise(vec2 p, uint32_t seed, glm::ivec2 period) {
  const int x = (int)std::floor(p.x), y = (int)std::floor(p.y);
  const float fx = Fade(p.x - (float)x), fy = Fade(p.y - (float)y);
  const int x0 = Wrap(x, period.x), x1 = Wrap(x + 1, period.x);
  const int y0 = Wrap(y, period.y), y1 = Wrap(y + 1, period.y);
  return glm::mix(glm::mix(Lattice(x0, y0, 0, seed), Lattice(x1, y0, 0, seed), fx),
                  glm::mix(Lattice(x0, y1, 0, seed), Lattice(x1, y1, 0, seed), fx), fy);
}

float Fbm(vec2 p, int octaves, uint32_t seed, glm::ivec2 period) {
  float sum = 0.0f, amp = 0.5f, norm = 0.0f;
  for (int i = 0; i < octaves; ++i) {
    sum += amp * Noise(p, seed + (uint32_t)i * 101u, period);
    norm += amp;
    amp *= 0.5f;
    p *= 2.0f;
    period *= 2;
  }
  return sum / norm;
}

float Noise(const vec3 &p, uint32_t seed) {
  const int x = (int)std::floor(p.x), y = (int)std::floor(p.y), z = (int)std::floor(p.z);
  const float fx = Fade(p.x - (float)x), fy = Fade(p.y - (float)y), fz = Fade(p.z - (float)z);
  const auto plane = [&](int k) {
    return glm::mix(glm::mix(Lattice(x, y, k, seed), Lattice(x + 1, y, k, seed), fx),
                    glm::mix(Lattice(x, y + 1, k, seed), Lattice(x + 1, y + 1, k, seed), fx), fy);
  };
  return glm::mix(plane(z), plane(z + 1), fz);
}

float Fbm(const vec3 &p, int octaves, uint32_t seed) {
  float sum = 0.0f, amp = 0.5f, norm = 0.0f, f = 1.0f;
  for (int i = 0; i < octaves; ++i) {
    sum += amp * Noise(p * f, seed + (uint32_t)i * 131u);
    norm += amp;
    amp *= 0.5f;
    f *= 2.03f;
  }
  return sum / norm;
}

// ---- Material table ---------------------------------------------------------

namespace {
struct MatInfo {
  const char *name;
  vec3 color;
  float roughness, metallic;
};
// Same order as the enum.
const MatInfo kMats[] = {
    {"wood", {0.47f, 0.31f, 0.19f}, 0.62f, 0.0f},
    {"painted_wood", {0.72f, 0.70f, 0.64f}, 0.48f, 0.0f},
    {"metal", {0.50f, 0.51f, 0.53f}, 0.42f, 0.9f},
    {"painted_metal", {0.45f, 0.53f, 0.56f}, 0.38f, 0.0f},
    {"chrome", {0.76f, 0.77f, 0.79f}, 0.14f, 1.0f},
    {"ceramic", {0.90f, 0.90f, 0.87f}, 0.12f, 0.0f},
    {"plastic", {0.60f, 0.62f, 0.64f}, 0.42f, 0.0f},
    {"paper", {0.86f, 0.82f, 0.72f}, 0.90f, 0.0f},
    {"pages", {0.88f, 0.84f, 0.73f}, 0.92f, 0.0f},
    {"cloth", {0.45f, 0.20f, 0.18f}, 0.82f, 0.0f},
    {"fabric", {0.50f, 0.48f, 0.46f}, 0.92f, 0.0f},
    {"leather", {0.34f, 0.20f, 0.13f}, 0.50f, 0.0f},
    {"stone", {0.47f, 0.47f, 0.46f}, 0.86f, 0.0f},
    {"concrete", {0.56f, 0.56f, 0.54f}, 0.90f, 0.0f},
    {"plaster", {0.76f, 0.73f, 0.66f}, 0.88f, 0.0f},
    {"brick", {0.53f, 0.27f, 0.21f}, 0.88f, 0.0f},
    {"tile", {0.72f, 0.74f, 0.72f}, 0.22f, 0.0f},
    {"bark", {0.30f, 0.23f, 0.17f}, 0.94f, 0.0f},
    {"foliage", {0.20f, 0.33f, 0.15f}, 0.78f, 0.0f},
    {"rubber", {0.13f, 0.13f, 0.13f}, 0.78f, 0.0f},
    {"glass", {0.36f, 0.44f, 0.46f}, 0.06f, 0.0f},
    {"water", {0.42f, 0.50f, 0.48f}, 0.05f, 0.0f},
    {"glow", {1.00f, 0.86f, 0.58f}, 0.50f, 0.0f},
    {"asphalt", {0.22f, 0.23f, 0.24f}, 0.90f, 0.0f},
    {"grass", {0.25f, 0.37f, 0.17f}, 0.95f, 0.0f},
    {"dirt", {0.36f, 0.28f, 0.19f}, 0.95f, 0.0f},
};
constexpr int kMatCount = (int)(sizeof(kMats) / sizeof(kMats[0]));
static_assert(kMatCount == (int)Mat::Dirt + 1);
} // namespace

bool ParseMaterial(const std::string &name, Mat &out) {
  for (int i = 0; i < kMatCount; ++i)
    if (name == kMats[i].name) {
      out = (Mat)i;
      return true;
    }
  if (name == "wood_plank") return out = Mat::Wood, true;
  if (name == "metal_rust") return out = Mat::Metal, true;
  if (name == "rock") return out = Mat::Stone, true;
  return false;
}
const char *MaterialName(Mat m) { return kMats[(int)m].name; }
vec3 DefaultColor(Mat m) { return kMats[(int)m].color; }

// ---- Evaluation -------------------------------------------------------------

namespace {
// Noise that follows the object in 3D, or repeats on tileable patches.
struct Field {
  const ShadeInput &in;
  uint32_t seed;
  vec3 offset;
  bool tiles;
  Field(const ShadeInput &input, uint32_t s)
      : in(input), seed(s), offset(Unit(Hash(s, 1)) * 37.0f, Unit(Hash(s, 2)) * 37.0f, Unit(Hash(s, 3)) * 37.0f),
        tiles(input.period.x > 0.0f) {}
  float Even(float perMetre, int octaves, uint32_t salt) const {
    if (!tiles)
      return Fbm(in.pos * perMetre + offset, octaves, seed + salt);
    return Streak(perMetre, perMetre, octaves, salt);
  }
  // Different frequency along s and t of the patch.
  float Streak(float perMetreS, float perMetreT, int octaves, uint32_t salt) const {
    if (!tiles)
      return Fbm(in.st * vec2(perMetreS, perMetreT) + vec2(offset), octaves, seed + salt);
    const glm::ivec2 n = glm::max(glm::ivec2(1), glm::ivec2(glm::round(in.period * vec2(perMetreS, perMetreT))));
    return Fbm(in.st / in.period * vec2(n), octaves, seed + salt, n);
  }
};

struct Cell {
  glm::ivec2 id;
  vec2 local; // metres from the cell's low corner
  vec2 size;
};
Cell CellAt(const ShadeInput &in, vec2 size, float stagger) {
  glm::ivec2 n(0);
  if (in.period.x > 0.0f) {
    n = glm::max(glm::ivec2(1), glm::ivec2(glm::round(in.period / size)));
    if (stagger > 0.0f)
      n.y = std::max(2, (n.y + 1) / 2 * 2);
    size = in.period / vec2(n);
  }
  Cell c;
  c.size = size;
  const float row = std::floor(in.st.y / size.y);
  float x = in.st.x;
  if (stagger > 0.0f)
    x += size.x * stagger * (float)(((int)row % 2 + 2) % 2);
  c.id = {(int)std::floor(x / size.x), (int)row};
  c.local = {x - (float)c.id.x * size.x, in.st.y - row * size.y};
  c.id = {Wrap(c.id.x, n.x), Wrap(c.id.y, n.y)};
  return c;
}
float CellEdge(const Cell &c) {
  return std::min({c.local.x, c.local.y, c.size.x - c.local.x, c.size.y - c.local.y});
}
float Ridge(float n, float width) { return 1.0f - Smooth(0.0f, width, std::abs(n - 0.5f)); }

void CleanMaterial(const Surface &s, const ShadeInput &in, const Field &f, Shade &o) {
  const vec3 base = s.color;
  const vec3 accent = s.accent.x >= 0.0f ? s.accent : base * 0.62f;
  const float k = 1.0f / std::max(0.05f, s.scale);
  o.roughness = kMats[(int)s.mat].roughness * s.roughness;
  o.metallic = kMats[(int)s.mat].metallic;
  o.albedo = base;
  const bool alongS = s.grain == 1 || (s.grain == 0 && in.size.x >= in.size.y);
  // Streaks that run along the grain.
  const auto grain = [&](float across, float along, int oct, uint32_t salt) {
    return alongS ? f.Streak(along * k, across * k, oct, salt) : f.Streak(across * k, along * k, oct, salt);
  };
  switch (s.mat) {
  case Mat::Wood: {
    float seam = 0.0f, tone = 0.0f;
    if (f.tiles) { // floor boards / panelling
      const ShadeInput turned = [&] {
        ShadeInput t = in;
        if (!alongS)
          t.st = {in.st.y, in.st.x}, t.period = {in.period.y, in.period.x};
        return t;
      }();
      const Cell c = CellAt(turned, {1.1f * s.scale, 0.145f * s.scale}, 0.5f);
      seam = 1.0f - Smooth(0.0008f, 0.0035f, CellEdge(c));
      tone = Unit(Hash((uint32_t)c.id.x * 71u + (uint32_t)c.id.y, s.seed)) - 0.5f;
    }
    // Growth rings cut lengthwise: narrow dark late wood, bent by slow noise.
    const float across = (alongS ? in.st.y : in.st.x) * k;
    const float drift = grain(5.0f, 0.9f, 3, 11) - 0.5f;
    const float ring = f.tiles ? grain(34.0f, 0.9f, 2, 13) * 6.0f : across * 44.0f + drift * 7.0f + f.offset.x;
    const float phase = ring - std::floor(ring);
    const float late = Smooth(0.35f, 0.86f, phase) * (1.0f - Smooth(0.88f, 1.0f, phase));
    const float fibre = grain(330.0f, 7.0f, 2, 23), slow = grain(9.0f, 1.3f, 2, 29);
    const float pores = Smooth(0.68f, 0.82f, grain(700.0f, 26.0f, 1, 31));
    const float figure = Saturate(0.72f - 0.42f * late + 0.5f * (slow - 0.5f) + 0.32f * (fibre - 0.5f));
    o.albedo = glm::mix(accent, base * 1.14f, 0.25f + 0.75f * figure);
    o.albedo *= (1.0f + 0.24f * tone) * (1.0f - 0.16f * pores);
    o.albedo = glm::mix(o.albedo, base * 0.22f, seam * 0.85f);
    o.roughness += 0.16f * (0.5f - figure) + 0.1f * pores;
    o.height = 0.00010f * figure - 0.00012f * pores + 0.00008f * fibre - 0.0022f * seam;
    break;
  }
  case Mat::PaintedWood: {
    const float brush = grain(150.0f, 4.0f, 2, 11), slow = f.Even(3.0f, 2, 17);
    o.albedo = base * (0.97f + 0.07f * (brush - 0.5f) + 0.07f * (slow - 0.5f) + 0.03f);
    o.roughness += 0.10f * (brush - 0.5f);
    o.height = 0.00014f * brush;
    break;
  }
  case Mat::Metal: {
    const float brush = grain(420.0f, 9.0f, 2, 11), slow = f.Even(6.0f, 3, 17);
    o.albedo = base * (0.94f + 0.12f * (brush - 0.5f) + 0.20f * (slow - 0.5f));
    o.roughness += 0.16f * (slow - 0.5f) + 0.10f * (brush - 0.5f);
    o.height = 0.00005f * brush;
    break;
  }
  case Mat::PaintedMetal: {
    const float peel = f.Even(190.0f, 2, 11), slow = f.Even(2.5f, 3, 17);
    o.albedo = base * (1.0f + 0.07f * (slow - 0.5f));
    o.roughness += 0.10f * (slow - 0.5f);
    o.height = 0.00005f * peel + 0.0007f * slow; // slightly dented sheet
    break;
  }
  case Mat::Chrome:
    o.roughness += 0.08f * (f.Even(20.0f, 3, 11) - 0.5f);
    break;
  case Mat::Ceramic: {
    const float slow = f.Even(7.0f, 2, 11);
    o.albedo = base * (0.985f + 0.03f * slow);
    o.height = 0.00035f * slow;
    break;
  }
  case Mat::Plastic: {
    const float fine = f.Even(420.0f, 1, 11), slow = f.Even(5.0f, 2, 17);
    o.albedo = base * (0.98f + 0.04f * slow);
    o.roughness += 0.08f * (slow - 0.5f);
    o.height = 0.00004f * fine;
    break;
  }
  case Mat::Paper: {
    const float fibre = f.Even(300.0f, 2, 11), slow = f.Even(12.0f, 2, 17);
    o.albedo = base * (0.95f + 0.06f * (fibre - 0.5f) + 0.10f * slow);
    o.height = 0.00006f * fibre + 0.0003f * slow;
    break;
  }
  case Mat::Pages: {
    const float line = grain(1500.0f, 3.0f, 1, 11), block = grain(260.0f, 2.0f, 2, 19);
    o.albedo = base * (0.80f + 0.20f * line + 0.16f * (block - 0.5f));
    o.height = 0.00035f * block + 0.00012f * line;
    break;
  }
  case Mat::Cloth: {
    const float u = std::sin(in.st.x * 1900.0f * k), v = std::sin(in.st.y * 1900.0f * k);
    const float weave = 0.5f + 0.25f * (u + v), slow = f.Even(9.0f, 3, 17), fibre = f.Even(260.0f, 2, 23);
    o.albedo = base * (0.90f + 0.10f * weave + 0.14f * (slow - 0.5f) + 0.12f * (fibre - 0.5f));
    o.height = 0.00010f * weave + 0.00010f * fibre;
    break;
  }
  case Mat::Fabric: {
    const float u = std::sin(in.st.x * 640.0f * k), v = std::sin(in.st.y * 640.0f * k);
    const float weave = 0.5f + 0.25f * (u + v), folds = f.Even(4.5f, 3, 17), lint = f.Even(160.0f, 2, 23);
    o.albedo = glm::mix(accent, base, 0.55f + 0.30f * weave + 0.45f * (folds - 0.35f));
    o.albedo *= 0.95f + 0.12f * (lint - 0.5f);
    o.height = 0.00022f * weave + 0.006f * folds;
    break;
  }
  case Mat::Leather: {
    const float a = f.Even(210.0f, 2, 11), b = f.Even(130.0f, 2, 13), slow = f.Even(8.0f, 2, 17);
    const float crease = std::max(Ridge(a, 0.07f), Ridge(b, 0.06f));
    o.albedo = base * (0.92f + 0.18f * (slow - 0.5f) + 0.06f - 0.24f * crease);
    o.roughness += 0.20f * crease;
    o.height = -0.00022f * crease;
    break;
  }
  case Mat::Stone: {
    const float big = f.Even(4.0f, 4, 11), mid = f.Even(22.0f, 3, 13), speck = f.Even(260.0f, 1, 17);
    o.albedo = glm::mix(accent, base * 1.16f, 0.22f + 0.50f * big + 0.36f * mid);
    o.albedo *= 1.0f + 0.16f * (Smooth(0.72f, 0.85f, speck) - Smooth(0.28f, 0.15f, speck));
    o.height = 0.0030f * mid + 0.0008f * f.Even(90.0f, 2, 19);
    break;
  }
  case Mat::Concrete: {
    const float big = f.Even(1.8f, 4, 11), fine = f.Even(160.0f, 2, 13);
    const float pit = Smooth(0.77f, 0.86f, f.Even(70.0f, 1, 17));
    o.albedo = base * (0.92f + 0.24f * (big - 0.5f) + 0.10f * (fine - 0.5f) - 0.28f * pit);
    o.height = 0.0005f * fine + 0.0018f * big - 0.0022f * pit;
    break;
  }
  case Mat::Plaster: {
    const float trowel = f.Even(5.0f, 4, 11), fine = f.Even(130.0f, 2, 13);
    o.albedo = base * (0.96f + 0.11f * (trowel - 0.5f) + 0.05f * (fine - 0.5f));
    o.height = 0.0016f * trowel + 0.00030f * fine;
    break;
  }
  case Mat::Brick: {
    const Cell c = CellAt(in, vec2(0.225f, 0.075f) * s.scale, 0.5f);
    const vec3 mortar = s.accent.x >= 0.0f ? s.accent : vec3(0.60f, 0.58f, 0.54f);
    const uint32_t id = Hash((uint32_t)c.id.x * 197u + (uint32_t)c.id.y * 7919u, s.seed);
    const float fine = f.Even(110.0f, 3, 13), wobble = f.Even(45.0f, 2, 17);
    const float face = Smooth(0.003f, 0.0075f, CellEdge(c) + 0.005f * (wobble - 0.5f));
    const vec3 brick = ShiftColor(base, 0.02f * (Unit(id) - 0.5f), 0.2f * (Unit(Hash(id)) - 0.5f),
                                  0.40f * (Unit(Hash(id, 3)) - 0.5f));
    o.albedo = glm::mix(mortar * (0.86f + 0.24f * fine), brick * (0.82f + 0.36f * fine), face);
    o.height = 0.0075f * face + 0.0016f * fine + 0.0015f * Unit(Hash(id, 5)) * face;
    break;
  }
  case Mat::Tile: {
    const Cell c = CellAt(in, vec2(0.20f) * s.scale, 0.0f);
    const vec3 grout = s.accent.x >= 0.0f ? s.accent : base * 0.55f;
    const uint32_t id = Hash((uint32_t)c.id.x * 197u + (uint32_t)c.id.y * 7919u, s.seed);
    const float face = Smooth(0.0012f, 0.0038f, CellEdge(c));
    const float slow = f.Even(8.0f, 2, 11);
    o.albedo = glm::mix(grout * (0.84f + 0.3f * f.Even(120.0f, 2, 13)),
                        base * (0.97f + 0.09f * (Unit(id) - 0.5f) + 0.05f * slow), face);
    o.roughness = glm::mix(0.9f, o.roughness, face);
    o.height = 0.0022f * Smooth(0.0f, 0.007f, CellEdge(c)) + 0.0004f * slow +
               0.0005f * (Unit(Hash(id, 9)) * c.local.x / c.size.x);
    break;
  }
  case Mat::Bark: {
    const float ridges = f.Streak(34.0f * k, 5.0f * k, 4, 11), fine = f.Even(120.0f, 2, 13);
    const float groove = Ridge(ridges, 0.10f);
    o.albedo = glm::mix(base * (0.72f + 0.6f * fine), base * 0.38f, groove * 0.8f);
    o.albedo = glm::mix(o.albedo, vec3(0.30f, 0.35f, 0.20f), 0.35f * Smooth(0.58f, 0.74f, f.Even(5.0f, 3, 17)));
    o.height = 0.010f * (1.0f - groove) * ridges + 0.0015f * fine;
    break;
  }
  case Mat::Foliage: {
    const float a = f.Even(26.0f, 2, 11), b = f.Even(62.0f, 2, 13), clump = f.Even(6.0f, 3, 17);
    const float leaf = std::max(Smooth(0.38f, 0.66f, a), Smooth(0.44f, 0.70f, b));
    o.albedo = glm::mix(base * 0.40f, glm::mix(base * 1.05f, base * vec3(1.45f, 1.35f, 0.95f), b), leaf);
    o.albedo *= 0.72f + 0.58f * clump;
    o.height = 0.014f * leaf;
    break;
  }
  case Mat::Rubber:
    o.albedo = base * (0.9f + 0.2f * f.Even(40.0f, 2, 11));
    o.height = 0.00015f * f.Even(200.0f, 1, 13);
    break;
  case Mat::Glass: {
    const float streak = Smooth(0.52f, 0.62f, f.Streak(1.6f, 0.8f, 2, 11));
    o.albedo = glm::mix(base, base * 1.35f + 0.05f, 0.35f * streak);
    break;
  }
  case Mat::Water: {
    const float d = glm::length((in.st / glm::max(in.size, vec2(1e-4f)) - 0.5f) * 2.0f);
    o.albedo = base * (0.72f + 0.34f * Smooth(0.2f, 1.0f, d));
    o.height = 0.0006f * f.Even(28.0f, 2, 11);
    break;
  }
  case Mat::Glow:
    o.albedo = glm::mix(base, vec3(1.0f), 0.25f);
    break;
  case Mat::Asphalt: {
    const float stone = f.Even(95.0f, 2, 11), big = f.Even(1.4f, 4, 13);
    o.albedo = base * (0.80f + 0.55f * Smooth(0.45f, 0.75f, stone) + 0.35f * (big - 0.5f));
    o.height = 0.0035f * Smooth(0.35f, 0.7f, stone);
    break;
  }
  case Mat::Grass: {
    const float blades = f.Streak(150.0f, 42.0f, 2, 11), clump = f.Even(3.0f, 4, 13);
    o.albedo = glm::mix(base * 0.62f, base * vec3(1.35f, 1.25f, 0.95f), 0.65f * blades + 0.55f * (clump - 0.3f));
    o.albedo = glm::mix(o.albedo, vec3(0.36f, 0.29f, 0.19f), 0.6f * Smooth(0.60f, 0.74f, f.Even(1.6f, 4, 17)));
    o.height = 0.008f * blades;
    break;
  }
  case Mat::Dirt: {
    const float big = f.Even(2.2f, 4, 11), fine = f.Even(75.0f, 3, 13);
    const float pebble = Smooth(0.70f, 0.78f, f.Even(38.0f, 1, 17));
    o.albedo = base * (0.84f + 0.40f * (big - 0.5f) + 0.30f * (fine - 0.5f));
    o.albedo = glm::mix(o.albedo, vec3(0.48f, 0.46f, 0.42f) * (0.8f + 0.4f * fine), pebble * 0.7f);
    o.height = 0.006f * big + 0.0022f * fine + 0.004f * pebble;
    break;
  }
  }
}

bool IsMetal(Mat m) { return m == Mat::Metal || m == Mat::PaintedMetal || m == Mat::Chrome; }
bool IsPainted(Mat m) { return m == Mat::PaintedWood || m == Mat::PaintedMetal; }
bool IsSoft(Mat m) {
  return m == Mat::Fabric || m == Mat::Foliage || m == Mat::Grass || m == Mat::Dirt || m == Mat::Water || m == Mat::Glow;
}

vec3 RustOf(const Field &f) {
  const float n = f.Even(55.0f, 3, 211);
  return glm::mix(vec3(0.24f, 0.11f, 0.06f), vec3(0.56f, 0.30f, 0.13f), Smooth(0.25f, 0.75f, n));
}

void Weather(const Surface &s, float w, const ShadeInput &in, const Field &f, Shade &o) {
  const bool vertical = std::abs(in.normal.y) < 0.55f;
  const float blotch = f.Even(7.0f, 4, 101), fine = f.Even(48.0f, 3, 103);
  const float cavity = Saturate((1.0f - in.occlusion) * 1.25f);

  // Sun and use dull the surface a little everywhere.
  const float grey = glm::dot(o.albedo, vec3(0.299f, 0.587f, 0.114f));
  o.albedo = glm::mix(o.albedo, vec3(grey) * vec3(1.0f, 0.97f, 0.90f), 0.20f * w) * (1.0f - 0.08f * w);
  o.roughness = glm::mix(o.roughness, std::max(o.roughness, 0.62f), 0.55f * w * Smooth(0.25f, 0.75f, blotch));

  // Edges: paint chips off, wood goes pale, enamel breaks.
  if (!IsSoft(s.mat) && s.mat != Mat::Glass) {
    const float reach = 0.0012f + 0.010f * w * w;
    const float worn = 1.0f - Smooth(0.35f * reach, reach, in.edge + 0.012f * w * (fine - 0.42f));
    const float patchy = Smooth(0.62f - 0.5f * w, 0.78f - 0.5f * w, blotch * 0.6f + fine * 0.4f);
    float chip = worn * patchy * Smooth(0.02f, 0.25f, w);
    if (IsPainted(s.mat)) // flakes away from the edges too, once it is bad
      chip = std::max(chip, Smooth(0.80f - 0.22f * w, 0.83f - 0.22f * w, f.Even(17.0f, 4, 107)) * Smooth(0.35f, 0.9f, w));
    if (s.mat == Mat::PaintedWood) {
      const vec3 wood = vec3(0.50f, 0.36f, 0.23f) * (0.75f + 0.5f * f.Streak(160.0f, 12.0f, 2, 109));
      o.albedo = glm::mix(o.albedo, wood, chip);
      o.roughness = glm::mix(o.roughness, 0.8f, chip);
      o.height -= 0.0004f * chip;
    } else if (s.mat == Mat::PaintedMetal) {
      o.albedo = glm::mix(o.albedo, glm::mix(vec3(0.46f, 0.46f, 0.47f), RustOf(f), Smooth(0.15f, 0.55f, w)), chip);
      o.roughness = glm::mix(o.roughness, 0.7f, chip);
      o.metallic = glm::mix(o.metallic, 0.45f, chip * (1.0f - w));
      o.height -= 0.0003f * chip;
    } else if (s.mat == Mat::Ceramic || s.mat == Mat::Tile) {
      chip *= Smooth(0.5f, 0.62f, blotch); // rare but deep
      o.albedo = glm::mix(o.albedo, vec3(0.62f, 0.57f, 0.49f), chip);
      o.roughness = glm::mix(o.roughness, 0.9f, chip);
      o.height -= 0.0012f * chip;
    } else if (s.mat != Mat::Chrome) {
      const float lift = s.mat == Mat::Stone || s.mat == Mat::Concrete || s.mat == Mat::Brick ? 0.16f : 0.26f;
      const vec3 pale = glm::mix(o.albedo * (1.0f + lift), vec3(0.72f, 0.66f, 0.56f), 0.18f);
      o.albedo = glm::mix(o.albedo, pale, chip * 0.85f);
      o.roughness = glm::mix(o.roughness, 0.85f, 0.6f * chip);
      o.height -= 0.0006f * chip;
    }
  }

  // Scratches on smooth materials.
  if (s.mat == Mat::Plastic || s.mat == Mat::Wood || s.mat == Mat::Leather || IsMetal(s.mat)) {
    const float a = Ridge(f.Streak(9.0f, 70.0f, 2, 113), 0.006f), b = Ridge(f.Streak(80.0f, 11.0f, 2, 127), 0.006f);
    const float scratch = std::max(a, b) * Smooth(0.45f, 0.7f, f.Even(5.0f, 2, 131)) * w;
    o.albedo = glm::mix(o.albedo, o.albedo * 1.25f + 0.04f, 0.5f * scratch);
    o.height -= 0.00015f * scratch;
  }

  // Corrosion starts in crevices, near the floor and at chipped spots.
  if (IsMetal(s.mat)) {
    const float start = cavity * 0.55f + 0.35f * Smooth(0.18f, 0.0f, in.height) + 0.25f * (1.0f - Smooth(0.0f, 0.012f, in.edge));
    const float amount = (s.mat == Mat::PaintedMetal ? 0.75f : 1.0f) * w;
    const float rust = Smooth(0.86f - 0.55f * amount, 1.0f - 0.50f * amount, 0.62f * f.Even(13.0f, 4, 137) + 0.30f * fine + 0.55f * start * amount) * Smooth(0.05f, 0.4f, w);
    o.albedo = glm::mix(o.albedo, RustOf(f), rust);
    o.roughness = glm::mix(o.roughness, 0.92f, rust);
    o.metallic *= 1.0f - 0.9f * rust;
    o.height += 0.0005f * rust * fine;
  }

  // Cracks in brittle materials.
  if (s.mat == Mat::Stone || s.mat == Mat::Concrete || s.mat == Mat::Plaster || s.mat == Mat::Ceramic || s.mat == Mat::Tile) {
    const float n = f.Even(s.mat == Mat::Ceramic ? 9.0f : 3.2f, 4, 139);
    const bool glaze = s.mat == Mat::Ceramic || s.mat == Mat::Tile;
    const float crack = Ridge(n, glaze ? 0.004f : 0.0075f) * Smooth(0.72f - 0.30f * w, 0.84f - 0.30f * w, f.Even(2.1f, 2, 149)) * Smooth(0.25f, 0.6f, w);
    o.albedo *= 1.0f - (glaze ? 0.35f : 0.55f) * crack;
    o.height -= (glaze ? 0.0003f : 0.0030f) * crack;
  }

  // Grime: thick where nothing wipes it away.
  const vec3 dirt = s.mat == Mat::Ceramic || s.mat == Mat::Tile ? vec3(0.34f, 0.27f, 0.15f)
                    : s.mat == Mat::Paper || s.mat == Mat::Pages ? vec3(0.45f, 0.34f, 0.19f) : vec3(0.15f, 0.125f, 0.095f);
  const float floorDirt = Smooth(0.30f, 0.0f, in.height + 0.16f * (blotch - 0.5f));
  float grime = std::pow(cavity, 1.2f) * (0.45f + 1.1f * blotch);
  grime += 0.55f * floorDirt * (0.35f + fine);
  grime += 0.55f * Smooth(0.52f, 0.80f, f.Even(2.6f, 4, 151)) * w;
  if (vertical && s.mat != Mat::Fabric) { // run marks down the sides
    const float run = Smooth(0.60f, 0.78f, f.Streak(34.0f, 1.3f, 3, 157));
    grime += 0.55f * run * w * (0.4f + 0.6f * blotch);
  }
  grime = Saturate(grime * (0.10f + 1.05f * w)) * Smooth(0.0f, 0.12f, w);
  o.albedo = glm::mix(o.albedo, glm::mix(o.albedo * dirt * 2.2f, dirt, 0.55f), 0.82f * grime);
  o.roughness = glm::mix(o.roughness, 0.90f, 0.85f * grime);
  o.metallic *= 1.0f - 0.7f * grime;
  o.height += 0.0002f * grime * fine;

  // Dust lies on whatever faces up.
  if (s.mat != Mat::Water && s.mat != Mat::Grass && s.mat != Mat::Dirt) {
    const float dust = Smooth(0.55f, 0.95f, in.normal.y) * w * (0.25f + 0.55f * Smooth(0.25f, 0.75f, blotch)) * (1.0f - 0.5f * grime);
    o.albedo = glm::mix(o.albedo, vec3(0.56f, 0.52f, 0.45f), 0.55f * dust);
    o.roughness = glm::mix(o.roughness, 0.95f, dust);
  }
}
} // namespace

vec3 RustColor(const vec3 &pos, uint32_t seed) {
  const float n = Fbm(pos * 55.0f, 3, seed);
  return glm::mix(vec3(0.24f, 0.11f, 0.06f), vec3(0.56f, 0.30f, 0.13f), Smooth(0.25f, 0.75f, n));
}

Shade EvaluateSurface(const Surface &surface, float wear, const ShadeInput &in,
                      const std::function<void(Shade &)> *between) {
  Shade out;
  const Field field(in, surface.seed);
  CleanMaterial(surface, in, field, out);
  if (between)
    (*between)(out);
  const float w = Saturate(wear * surface.wear);
  if (w > 0.0f && surface.mat != Mat::Glow)
    Weather(surface, w, in, field, out);
  if (surface.moss > 0.0f) {
    const float n = field.Even(5.0f, 4, 301), fine = field.Even(90.0f, 2, 303);
    const float damp = 0.55f * Saturate(in.normal.y) + 0.45f * (1.0f - in.occlusion) + 0.30f * Smooth(0.5f, 0.0f, in.height);
    const float moss = Smooth(0.98f - 0.62f * surface.moss, 1.08f - 0.50f * surface.moss, n * 0.75f + damp * 0.75f + 0.15f * fine);
    out.albedo = glm::mix(out.albedo, glm::mix(vec3(0.15f, 0.21f, 0.09f), vec3(0.37f, 0.43f, 0.19f), fine), 0.9f * moss);
    out.roughness = glm::mix(out.roughness, 0.96f, moss);
    out.height += 0.003f * moss * fine;
  }
  out.albedo = glm::clamp(out.albedo, 0.0f, 1.0f);
  out.roughness = std::clamp(out.roughness, 0.05f, 1.0f);
  out.metallic = Saturate(out.metallic);
  return out;
}

// ---- Tileable maps ----------------------------------------------------------

namespace {
uint8_t Byte(float v) { return (uint8_t)std::lround(Saturate(v) * 255.0f); }
void PutColor(Image &img, size_t pixel, const vec3 &c) {
  for (int i = 0; i < 3; ++i)
    img.pixels[pixel * 3 + (size_t)i] = Byte(c[i]);
}
} // namespace

MaterialMaps BakeTileable(const Surface &surface, float wear, vec2 size, glm::ivec2 pixels, bool verticalSpan) {
  MaterialMaps maps;
  maps.albedo.Resize(pixels.x, pixels.y, 3);
  maps.normal.Resize(pixels.x, pixels.y, 3);
  maps.orm.Resize(pixels.x, pixels.y, 3);
  std::vector<float> height((size_t)pixels.x * (size_t)pixels.y);
  const Field field(ShadeInput{{}, {}, {}, size, 1, 1, 1, size}, surface.seed + 5u);
  Parallel(pixels.y, 16, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y)
      for (int x = 0; x < pixels.x; ++x) {
        ShadeInput in;
        in.size = in.period = size;
        in.st = (vec2((float)x, (float)y) + 0.5f) / vec2(pixels) * size;
        in.normal = verticalSpan ? vec3(0, 0, 1) : vec3(0, 0.5f, 0.86f);
        in.occlusion = 0.96f;
        in.height = 1.0f;
        if (verticalSpan) {
          const float fromFloor = size.y - in.st.y;
          in.occlusion = 1.0f - 0.42f * std::exp(-fromFloor / 0.16f) - 0.30f * std::exp(-in.st.y / 0.13f);
          in.height = fromFloor;
        }
        const Shade s = EvaluateSurface(surface, wear, in);
        const size_t i = (size_t)y * (size_t)pixels.x + (size_t)x;
        PutColor(maps.albedo, i, s.albedo);
        PutColor(maps.orm, i, {in.occlusion, s.roughness, s.metallic});
        height[i] = s.height;
      }
  });
  const vec2 step = size / vec2(pixels);
  for (int y = 0; y < pixels.y; ++y)
    for (int x = 0; x < pixels.x; ++x) {
      const auto at = [&](int i, int j) {
        j = verticalSpan ? std::clamp(j, 0, pixels.y - 1) : Wrap(j, pixels.y);
        return height[(size_t)j * (size_t)pixels.x + (size_t)Wrap(i, pixels.x)];
      };
      const vec2 slope((at(x + 1, y) - at(x - 1, y)) / (2.0f * step.x), (at(x, y + 1) - at(x, y - 1)) / (2.0f * step.y));
      // glTF: +Y of the map points against increasing v.
      PutColor(maps.normal, (size_t)y * (size_t)pixels.x + (size_t)x,
               glm::normalize(vec3(-slope.x, slope.y, 1.0f)) * 0.5f + 0.5f);
    }
  return maps;
}

Image BakeDirtStrip(float wear, vec2 size, glm::ivec2 pixels, uint32_t seed) {
  Image img;
  img.Resize(pixels.x, pixels.y, 4);
  ShadeInput in;
  in.period = in.size = size;
  const Field field(in, seed);
  for (int y = 0; y < pixels.y; ++y)
    for (int x = 0; x < pixels.x; ++x) {
      in.st = (vec2((float)x, (float)y) + 0.5f) / vec2(pixels) * size;
      const float v = in.st.y / size.y;
      const float n = field.Even(9.0f, 4, 3), fine = field.Even(60.0f, 2, 5);
      const float cover = Smooth(0.55f, 0.95f, v * (0.55f + 0.45f * wear) + 0.75f * (n - 0.5f) + 0.25f * (fine - 0.5f));
      const vec3 c = glm::mix(vec3(0.14f, 0.115f, 0.085f), vec3(0.27f, 0.22f, 0.16f), fine);
      const size_t i = ((size_t)y * (size_t)pixels.x + (size_t)x) * 4;
      for (int k = 0; k < 3; ++k)
        img.pixels[i + (size_t)k] = Byte(c[k]);
      img.pixels[i + 3] = Byte(cover * Smooth(0.0f, 0.3f, v));
    }
  return img;
}

} // namespace ilmeee::envgen::detail
