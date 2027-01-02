#include "../../../include/core_engine/EnvironmentGenerator.hpp"
#include "propgen/PropPackage.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace ilmeee::envgen {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kTexSize = 256;

// ---- Deterministic RNG & Noise ----------------------------------------------

struct Rng {
  uint32_t state;
  explicit Rng(uint32_t seed) : state(seed ? seed : 0x9E3779B9u) {}
  uint32_t NextU32() {
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
  }
  float Next01() { return (float)(NextU32() & 0x00FFFFFFu) / 16777216.0f; }
  float Range(float a, float b) { return a + (b - a) * Next01(); }
  int RangeInt(int a, int b) {
    if (b <= a)
      return a;
    return a + (int)(NextU32() % (uint32_t)(b - a + 1));
  }
};

inline uint32_t HashU32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

inline float Hash2D(int x, int y, uint32_t seed) {
  uint32_t h = HashU32((uint32_t)x * 374761393u + (uint32_t)y * 668265263u +
                       seed * 1442695041u);
  return (float)(h & 0x00FFFFFFu) / 16777216.0f;
}

inline float Hash3D(int x, int y, int z, uint32_t seed) {
  uint32_t h = HashU32((uint32_t)x * 374761393u + (uint32_t)y * 668265263u +
                       (uint32_t)z * 2147483647u + seed * 1442695041u);
  return (float)(h & 0x00FFFFFFu) / 16777216.0f;
}

inline float SmoothStep(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// Seamless periodic 2D value noise on [0,1)^2 with integer period `freq`.
float TileNoise(float u, float v, int freq, uint32_t seed) {
  if (freq < 1)
    freq = 1;
  float x = u * (float)freq;
  float y = v * (float)freq;
  int x0 = (int)std::floor(x);
  int y0 = (int)std::floor(y);
  float fx = SmoothStep(x - (float)x0);
  float fy = SmoothStep(y - (float)y0);
  auto wrap = [&](int k) {
    int m = k % freq;
    return m < 0 ? m + freq : m;
  };
  int wx0 = wrap(x0), wx1 = wrap(x0 + 1);
  int wy0 = wrap(y0), wy1 = wrap(y0 + 1);
  float n00 = Hash2D(wx0, wy0, seed);
  float n10 = Hash2D(wx1, wy0, seed);
  float n01 = Hash2D(wx0, wy1, seed);
  float n11 = Hash2D(wx1, wy1, seed);
  float nx0 = n00 + (n10 - n00) * fx;
  float nx1 = n01 + (n11 - n01) * fx;
  return nx0 + (nx1 - nx0) * fy;
}

float TileFbm(float u, float v, int baseFreq, int octaves, uint32_t seed) {
  float sum = 0.0f, amp = 0.5f, norm = 0.0f;
  int freq = std::max(1, baseFreq);
  for (int i = 0; i < octaves; ++i) {
    sum += amp * TileNoise(u, v, freq, seed + (uint32_t)i * 97u);
    norm += amp;
    amp *= 0.5f;
    freq *= 2;
  }
  return norm > 0.0f ? sum / norm : 0.5f;
}

float ValueNoise2D(float x, float z, uint32_t seed) {
  int x0 = (int)std::floor(x);
  int z0 = (int)std::floor(z);
  float fx = SmoothStep(x - (float)x0);
  float fz = SmoothStep(z - (float)z0);
  float n00 = Hash2D(x0, z0, seed);
  float n10 = Hash2D(x0 + 1, z0, seed);
  float n01 = Hash2D(x0, z0 + 1, seed);
  float n11 = Hash2D(x0 + 1, z0 + 1, seed);
  float nx0 = n00 + (n10 - n00) * fx;
  float nx1 = n01 + (n11 - n01) * fx;
  return nx0 + (nx1 - nx0) * fz;
}

float Fbm2D(float x, float z, int octaves, uint32_t seed) {
  float sum = 0.0f, amp = 0.5f, norm = 0.0f, freq = 1.0f;
  for (int i = 0; i < octaves; ++i) {
    sum += amp * ValueNoise2D(x * freq, z * freq, seed + (uint32_t)i * 131u);
    norm += amp;
    amp *= 0.5f;
    freq *= 2.0f;
  }
  return norm > 0.0f ? sum / norm : 0.5f;
}

float ValueNoise3D(const glm::vec3 &p, uint32_t seed) {
  int x0 = (int)std::floor(p.x), y0 = (int)std::floor(p.y),
      z0 = (int)std::floor(p.z);
  float fx = SmoothStep(p.x - (float)x0);
  float fy = SmoothStep(p.y - (float)y0);
  float fz = SmoothStep(p.z - (float)z0);
  auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
  float c00 = lerp(Hash3D(x0, y0, z0, seed), Hash3D(x0 + 1, y0, z0, seed), fx);
  float c10 =
      lerp(Hash3D(x0, y0 + 1, z0, seed), Hash3D(x0 + 1, y0 + 1, z0, seed), fx);
  float c01 =
      lerp(Hash3D(x0, y0, z0 + 1, seed), Hash3D(x0 + 1, y0, z0 + 1, seed), fx);
  float c11 = lerp(Hash3D(x0, y0 + 1, z0 + 1, seed),
                   Hash3D(x0 + 1, y0 + 1, z0 + 1, seed), fx);
  return lerp(lerp(c00, c10, fy), lerp(c01, c11, fy), fz);
}

// ---- Color Helpers ----------------------------------------------------------

bool ParseHexColor(const std::string &hex, glm::vec3 &out) {
  if (hex.empty())
    return false;
  size_t off = (hex[0] == '#') ? 1 : 0;
  if (hex.size() - off != 6)
    return false;
  auto digit = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F')
      return 10 + (c - 'A');
    return -1;
  };
  int vals[6];
  for (int i = 0; i < 6; ++i) {
    vals[i] = digit(hex[off + (size_t)i]);
    if (vals[i] < 0)
      return false;
  }
  out.r = (float)(vals[0] * 16 + vals[1]) / 255.0f;
  out.g = (float)(vals[2] * 16 + vals[3]) / 255.0f;
  out.b = (float)(vals[4] * 16 + vals[5]) / 255.0f;
  return true;
}

glm::vec3 DefaultMaterialBaseColor(const std::string &type) {
  if (type == "concrete")
    return {0.50f, 0.51f, 0.50f};
  if (type == "plaster")
    return {0.72f, 0.69f, 0.63f};
  if (type == "brick")
    return {0.52f, 0.24f, 0.19f};
  if (type == "wood_plank")
    return {0.42f, 0.28f, 0.17f};
  if (type == "tile")
    return {0.66f, 0.67f, 0.65f};
  if (type == "metal_rust")
    return {0.36f, 0.38f, 0.40f};
  if (type == "asphalt")
    return {0.20f, 0.21f, 0.22f};
  if (type == "grass")
    return {0.22f, 0.36f, 0.17f};
  if (type == "dirt")
    return {0.34f, 0.25f, 0.17f};
  if (type == "rock")
    return {0.40f, 0.41f, 0.42f};
  if (type == "bark")
    return {0.27f, 0.20f, 0.14f};
  if (type == "foliage")
    return {0.16f, 0.31f, 0.15f};
  if (type == "fabric")
    return {0.46f, 0.36f, 0.34f};
  return {0.55f, 0.55f, 0.55f};
}

glm::vec3 DefaultMaterialAccentColor(const std::string &type,
                                     const glm::vec3 &base) {
  if (type == "brick")
    return {0.62f, 0.60f, 0.56f}; // mortar
  if (type == "tile")
    return base * 0.52f; // grout
  if (type == "metal_rust")
    return {0.46f, 0.22f, 0.11f}; // rust
  if (type == "wood_plank")
    return base * 0.58f; // grain/seam
  if (type == "plaster")
    return {0.38f, 0.35f, 0.31f}; // exposed underlayer
  if (type == "grass")
    return {0.30f, 0.42f, 0.19f};
  if (type == "foliage")
    return base * 1.35f;
  return base * 0.68f;
}

float MaterialRoughness(const std::string &type) {
  if (type == "tile")
    return 0.42f;
  if (type == "metal_rust")
    return 0.58f;
  if (type == "wood_plank")
    return 0.72f;
  if (type == "asphalt")
    return 0.85f;
  if (type == "concrete" || type == "plaster" || type == "brick" ||
      type == "rock" || type == "dirt" || type == "bark")
    return 0.90f;
  return 0.84f;
}

float MaterialMetallic(const std::string &type) {
  return type == "metal_rust" ? 0.55f : 0.0f;
}

// ---- Procedural Tileable Texture Synthesizer --------------------------------

struct ImageRGB {
  int width = 0, height = 0;
  std::vector<uint8_t> pixels;
};

ImageRGB SynthesizeMaterialTexture(const MaterialSpec &spec, uint32_t seed) {
  ImageRGB img;
  img.width = kTexSize;
  img.height = kTexSize;
  img.pixels.resize((size_t)kTexSize * (size_t)kTexSize * 3u);

  glm::vec3 base = DefaultMaterialBaseColor(spec.type);
  ParseHexColor(spec.color, base);
  glm::vec3 accent = DefaultMaterialAccentColor(spec.type, base);
  ParseHexColor(spec.accentColor, accent);
  const float wear = std::clamp(spec.wear, 0.0f, 1.0f);

  uint8_t *out = img.pixels.data();
  for (int py = 0; py < kTexSize; ++py) {
    const float v = ((float)py + 0.5f) / (float)kTexSize;
    for (int px = 0; px < kTexSize; ++px) {
      const float u = ((float)px + 0.5f) / (float)kTexSize;
      const float fbmLow = TileFbm(u, v, 4, 4, seed);
      const float fbmHi = TileFbm(u, v, 16, 3, seed + 51u);
      const float grime = TileFbm(u, v, 3, 4, seed + 211u);

      glm::vec3 c = base;

      if (spec.type == "concrete") {
        c *= 0.84f + 0.30f * fbmLow;
        c += (fbmHi - 0.5f) * 0.08f;
        // Subtle form-work seam grid
        float gx = std::min(std::fmod(u * 2.0f, 1.0f),
                            1.0f - std::fmod(u * 2.0f, 1.0f));
        float gy = std::min(std::fmod(v * 2.0f, 1.0f),
                            1.0f - std::fmod(v * 2.0f, 1.0f));
        if (gx < 0.012f || gy < 0.012f)
          c *= 0.78f;
        // Cracks when worn
        if (wear > 0.15f) {
          float ridge = std::abs(TileFbm(u, v, 6, 3, seed + 401u) - 0.5f);
          float crack = 1.0f - SmoothStep(ridge / (0.018f + 0.016f * wear));
          c = glm::mix(c, c * 0.42f, crack * wear * 0.85f);
        }
      } else if (spec.type == "plaster") {
        c *= 0.90f + 0.18f * fbmLow;
        c += (fbmHi - 0.5f) * 0.04f;
        if (wear > 0.12f) {
          float peel = SmoothStep((grime - (0.72f - 0.35f * wear)) * 8.0f);
          c = glm::mix(c, accent * (0.85f + 0.25f * fbmHi), peel * 0.92f);
        }
      } else if (spec.type == "brick") {
        const float rows = 8.0f, cols = 4.0f;
        int row = (int)std::floor(v * rows);
        float rowFrac = v * rows - (float)row;
        float uShift = u * cols + ((row & 1) ? 0.5f : 0.0f);
        int col = (int)std::floor(uShift);
        float colFrac = uShift - (float)col;
        bool mortar = rowFrac < 0.11f || colFrac < 0.06f;
        if (mortar) {
          c = accent * (0.85f + 0.25f * fbmHi);
        } else {
          float var = Hash2D(col % (int)cols, row % (int)rows, seed + 77u);
          c = base * (0.80f + 0.38f * var) * (0.88f + 0.22f * fbmHi);
          float edgeBevel =
              std::min({rowFrac - 0.11f, 1.0f - rowFrac, colFrac - 0.06f,
                        1.0f - colFrac});
          if (edgeBevel < 0.05f)
            c *= 0.86f;
        }
      } else if (spec.type == "wood_plank") {
        const float planks = 6.0f;
        int plank = (int)std::floor(v * planks);
        float pv = v * planks - (float)plank;
        float grain = TileFbm(u * 1.0f, v * 5.0f, 8, 3, seed + 33u);
        float ring = 0.5f + 0.5f * std::sin((pv * 14.0f + grain * 6.0f) * kPi);
        float plankVar = Hash2D(plank, 3, seed + 19u);
        c = glm::mix(accent, base * (0.85f + 0.28f * plankVar),
                     0.45f + 0.55f * ring);
        if (pv < 0.055f || pv > 0.945f)
          c *= 0.42f;
        // Vertical plank butt joint staggered per row
        float jointU = std::fmod(u + 0.37f * (float)plank, 1.0f);
        if (jointU < 0.010f)
          c *= 0.48f;
      } else if (spec.type == "tile") {
        const float grid = 4.0f;
        int gx = (int)std::floor(u * grid);
        int gy = (int)std::floor(v * grid);
        float fx = u * grid - (float)gx;
        float fy = v * grid - (float)gy;
        bool grout = fx < 0.045f || fy < 0.045f;
        if (grout) {
          c = accent * (0.80f + 0.20f * fbmHi);
        } else {
          float checker = ((gx + gy) & 1) ? 0.93f : 1.04f;
          c = base * checker * (0.93f + 0.14f * fbmLow);
          float rim = std::min({fx - 0.045f, 1.0f - fx, fy - 0.045f, 1.0f - fy});
          if (rim < 0.04f)
            c *= 0.92f;
        }
      } else if (spec.type == "metal_rust") {
        float brush = TileFbm(u * 0.5f, v * 4.0f, 8, 3, seed + 11u);
        c = base * (0.82f + 0.32f * brush);
        // Plate border + rivets
        float bx = std::min(u, 1.0f - u), by = std::min(v, 1.0f - v);
        if (bx < 0.018f || by < 0.018f)
          c *= 0.65f;
        float rustMask = SmoothStep((grime - (0.68f - 0.45f * wear)) * 5.0f);
        c = glm::mix(c, accent * (0.75f + 0.45f * fbmHi),
                     rustMask * (0.25f + 0.75f * wear));
      } else if (spec.type == "asphalt") {
        float speckle = TileNoise(u, v, 64, seed + 91u);
        c = base * (0.72f + 0.48f * speckle) * (0.85f + 0.28f * fbmLow);
        if (wear > 0.2f) {
          float ridge = std::abs(TileFbm(u, v, 5, 3, seed + 313u) - 0.5f);
          if (ridge < 0.014f * wear)
            c *= 0.45f;
        }
      } else if (spec.type == "grass") {
        float blades = TileFbm(u * 2.0f, v * 2.0f, 24, 3, seed + 7u);
        c = glm::mix(base * 0.72f, accent, blades);
        c *= 0.84f + 0.30f * fbmLow;
      } else if (spec.type == "dirt") {
        float grit = TileNoise(u, v, 48, seed + 109u);
        c = glm::mix(accent, base, fbmLow);
        c *= 0.78f + 0.36f * grit;
      } else if (spec.type == "rock") {
        float strata =
            0.5f + 0.5f * std::sin((v * 5.0f + fbmLow * 2.8f) * 2.0f * kPi);
        c = glm::mix(accent, base * 1.15f, 0.35f + 0.65f * strata);
        c *= 0.82f + 0.32f * fbmHi;
      } else if (spec.type == "bark") {
        float furrow = TileFbm(u * 4.0f, v * 0.5f, 8, 4, seed + 61u);
        float ridge = SmoothStep(furrow);
        c = glm::mix(accent * 0.65f, base * 1.18f, ridge);
        c *= 0.86f + 0.24f * fbmHi;
      } else if (spec.type == "foliage") {
        float leaf = TileFbm(u, v, 12, 4, seed + 83u);
        c = glm::mix(base * 0.52f, accent, SmoothStep(leaf));
      } else if (spec.type == "fabric") {
        float warp = 0.5f + 0.5f * std::sin(u * 64.0f * kPi);
        float weft = 0.5f + 0.5f * std::sin(v * 64.0f * kPi);
        c = base * (0.86f + 0.14f * (warp * 0.5f + weft * 0.5f));
        c *= 0.90f + 0.18f * fbmLow;
      }

      // Global subtle wear/grime modulation
      if (wear > 0.01f && spec.type != "foliage" && spec.type != "grass") {
        float stain = SmoothStep((grime - 0.45f) * 2.5f) * wear * 0.38f;
        c = glm::mix(c, c * glm::vec3(0.42f, 0.40f, 0.36f), stain);
      }

      c = glm::clamp(c, glm::vec3(0.0f), glm::vec3(1.0f));
      *out++ = (uint8_t)(c.r * 255.0f + 0.5f);
      *out++ = (uint8_t)(c.g * 255.0f + 0.5f);
      *out++ = (uint8_t)(c.b * 255.0f + 0.5f);
    }
  }
  return img;
}

// ---- Geometry Builder -------------------------------------------------------

struct Vertex {
  glm::vec3 pos;
  glm::vec3 normal;
  glm::vec2 uv;
};

struct SubMesh {
  std::string slotName;
  MaterialSpec material;
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
};

struct MeshBuilder {
  std::map<std::string, size_t> slotIndex;
  std::vector<SubMesh> submeshes;
  std::map<std::string, MaterialSpec> slotSpecs;
  float defaultWear = 0.30f;

  // ---- Version 2 ----
  int version = 1;
  float wallSpan = 0.0f; // wall textures run from ceiling to floor exactly once
  struct QueuedProp {
    std::string type;
    glm::mat4 xform{1.0f};
    uint32_t seed = 0;
    float wear = 0.0f;
    PropSpec spec;
    float lod = 1.0f;
  };
  std::vector<QueuedProp> props; // baked separately, one atlas per variation
  struct WallFoot {
    glm::vec3 from, to, inward;
  };
  std::vector<WallFoot> wallFeet; // dirt gathers here

  void RegisterSlot(const std::string &slot, const MaterialSpec &spec) {
    slotSpecs[slot] = spec;
  }

  SubMesh &GetSubMesh(const std::string &slot) {
    auto it = slotIndex.find(slot);
    if (it != slotIndex.end())
      return submeshes[it->second];
    size_t idx = submeshes.size();
    slotIndex[slot] = idx;
    SubMesh sm;
    sm.slotName = slot;
    auto sit = slotSpecs.find(slot);
    if (sit != slotSpecs.end()) {
      sm.material = sit->second;
    } else {
      sm.material.type = "concrete";
      sm.material.wear = defaultWear;
    }
    submeshes.push_back(std::move(sm));
    return submeshes[idx];
  }

  // Metres covered by one texture of a version 2 slot.
  static float PatchSize(const std::string &slot) {
    return slot == "floor" || slot == "wall" || slot == "ceiling" ||
                   slot == "ground" || slot == "path"
               ? 3.2f
               : 1.6f;
  }

  float TileScale(const std::string &slot) const {
    if (version >= 2)
      return PatchSize(slot);
    auto it = slotSpecs.find(slot);
    if (it != slotSpecs.end() && it->second.tileScale > 0.05f)
      return it->second.tileScale;
    return 2.0f;
  }

  // Adds a counter-clockwise quad (v0, v1, v2, v3) viewed from the front.
  void AddQuad(const std::string &slot, const glm::vec3 &p0,
               const glm::vec3 &p1, const glm::vec3 &p2, const glm::vec3 &p3,
               const glm::vec2 &uv0, const glm::vec2 &uv1, const glm::vec2 &uv2,
               const glm::vec2 &uv3) {
    glm::vec3 n = glm::cross(p1 - p0, p2 - p0);
    float len = glm::length(n);
    if (len < 1e-7f)
      return;
    n /= len;
    SubMesh &sm = GetSubMesh(slot);
    uint32_t base = (uint32_t)sm.vertices.size();
    sm.vertices.push_back({p0, n, uv0});
    sm.vertices.push_back({p1, n, uv1});
    sm.vertices.push_back({p2, n, uv2});
    sm.vertices.push_back({p3, n, uv3});
    sm.indices.push_back(base + 0);
    sm.indices.push_back(base + 1);
    sm.indices.push_back(base + 2);
    sm.indices.push_back(base + 0);
    sm.indices.push_back(base + 2);
    sm.indices.push_back(base + 3);
  }

  void AddTriangle(const std::string &slot, const glm::vec3 &p0,
                   const glm::vec3 &p1, const glm::vec3 &p2,
                   const glm::vec2 &uv0, const glm::vec2 &uv1,
                   const glm::vec2 &uv2, const glm::vec3 *smooth = nullptr) {
    glm::vec3 n = glm::cross(p1 - p0, p2 - p0);
    float len = glm::length(n);
    if (len < 1e-7f)
      return;
    n /= len;
    SubMesh &sm = GetSubMesh(slot);
    uint32_t base = (uint32_t)sm.vertices.size();
    sm.vertices.push_back({p0, smooth ? smooth[0] : n, uv0});
    sm.vertices.push_back({p1, smooth ? smooth[1] : n, uv1});
    sm.vertices.push_back({p2, smooth ? smooth[2] : n, uv2});
    sm.indices.push_back(base + 0);
    sm.indices.push_back(base + 1);
    sm.indices.push_back(base + 2);
  }

  // Axis-aligned box transformed by `xform`, with real-meter face UVs.
  void AddBoxXform(const std::string &slot, const glm::vec3 &minLocal,
                   const glm::vec3 &maxLocal, const glm::mat4 &xform) {
    const glm::vec3 sz = maxLocal - minLocal;
    if (sz.x <= 1e-5f || sz.y <= 1e-5f || sz.z <= 1e-5f)
      return;
    if (version >= 2)
      return AddSurfaceBox(slot, minLocal, maxLocal, xform);
    const float invTile = 1.0f / TileScale(slot);
    auto tp = [&](float x, float y, float z) {
      return glm::vec3(xform * glm::vec4(x, y, z, 1.0f));
    };
    const float x0 = minLocal.x, x1 = maxLocal.x;
    const float y0 = minLocal.y, y1 = maxLocal.y;
    const float z0 = minLocal.z, z1 = maxLocal.z;
    const float ux = sz.x * invTile, uy = sz.y * invTile, uz = sz.z * invTile;

    // +Z front (CCW looking from +Z)
    AddQuad(slot, tp(x0, y0, z1), tp(x1, y0, z1), tp(x1, y1, z1),
            tp(x0, y1, z1), {0, uy}, {ux, uy}, {ux, 0}, {0, 0});
    // -Z back (CCW looking from -Z)
    AddQuad(slot, tp(x1, y0, z0), tp(x0, y0, z0), tp(x0, y1, z0),
            tp(x1, y1, z0), {0, uy}, {ux, uy}, {ux, 0}, {0, 0});
    // +X right
    AddQuad(slot, tp(x1, y0, z1), tp(x1, y0, z0), tp(x1, y1, z0),
            tp(x1, y1, z1), {0, uy}, {uz, uy}, {uz, 0}, {0, 0});
    // -X left
    AddQuad(slot, tp(x0, y0, z0), tp(x0, y0, z1), tp(x0, y1, z1),
            tp(x0, y1, z0), {0, uy}, {uz, uy}, {uz, 0}, {0, 0});
    // +Y top
    AddQuad(slot, tp(x0, y1, z1), tp(x1, y1, z1), tp(x1, y1, z0),
            tp(x0, y1, z0), {0, uz}, {ux, uz}, {ux, 0}, {0, 0});
    // -Y bottom
    AddQuad(slot, tp(x0, y0, z0), tp(x1, y0, z0), tp(x1, y0, z1),
            tp(x0, y0, z1), {0, uz}, {ux, uz}, {ux, 0}, {0, 0});
  }

  // Version 2 box: trims get real bevels, walls a texture that knows where
  // the floor is.
  void AddSurfaceBox(const std::string &slot, const glm::vec3 &lo,
                     const glm::vec3 &hi, const glm::mat4 &xform) {
    const bool flat = slot == "wall" || slot == "floor" || slot == "ceiling";
    detail::Assembly a;
    a.xform = xform;
    a.Begin(slot, {});
    a.RoundedBox(lo, hi, flat ? 0.0f : 0.008f, 2);
    const float inv = 1.0f / PatchSize(slot);
    const bool spanned = slot == "wall" && wallSpan > 0.0f;
    const glm::mat4 local = glm::inverse(xform);
    SubMesh &sm = GetSubMesh(slot);
    const detail::Part &part = a.parts.front();
    const uint32_t base = (uint32_t)sm.vertices.size();
    for (const detail::Vertex &v : part.verts) {
      glm::vec2 uv = v.st * inv;
      if (flat) { // continuous across neighbouring pieces
        const glm::vec3 p(local * glm::vec4(v.pos, 1.0f));
        const glm::vec3 n = glm::abs(glm::mat3(local) * v.normal);
        if (n.y > 0.7f)
          uv = glm::vec2(p.x, p.z) * inv;
        else
          uv = {(n.z > n.x ? p.x : p.z) * inv,
                spanned ? (wallSpan - p.y) / wallSpan : -p.y * inv};
      }
      sm.vertices.push_back({v.pos, v.normal, uv});
    }
    for (const uint32_t i : part.tris)
      sm.indices.push_back(base + i);
  }

  void AddBox(const std::string &slot, const glm::vec3 &minP,
              const glm::vec3 &maxP) {
    AddBoxXform(slot, minP, maxP, glm::mat4(1.0f));
  }

  void AddTaperedCylinderXform(const std::string &slot, float rBottom,
                               float rTop, float height, int segs,
                               const glm::mat4 &xform, bool capBottom = true,
                               bool capTop = true) {
    if (height <= 1e-5f || segs < 3)
      return;
    const float invTile = 1.0f / TileScale(slot);
    const float circ = kPi * (rBottom + rTop);
    const float uMax = std::max(1.0f, std::round(circ * invTile));
    const float vMax = height * invTile;
    auto tp = [&](const glm::vec3 &p) {
      return glm::vec3(xform * glm::vec4(p, 1.0f));
    };
    const glm::mat3 nmat = glm::transpose(glm::inverse(glm::mat3(xform)));
    SubMesh &sm = GetSubMesh(slot);

    // Side faces with smooth horizontal normals
    const float slopeY = (rBottom - rTop) / height;
    const uint32_t sideBase = (uint32_t)sm.vertices.size();
    for (int i = 0; i <= segs; ++i) {
      const float frac = (float)i / (float)segs;
      const float ang = frac * 2.0f * kPi;
      const float ca = std::cos(ang), sa = std::sin(ang);
      // Right-handed Y-up: increasing angle around +Y goes from +X toward -Z
      glm::vec3 pb(rBottom * ca, 0.0f, -rBottom * sa);
      glm::vec3 pt(rTop * ca, height, -rTop * sa);
      glm::vec3 nLocal = glm::normalize(glm::vec3(ca, slopeY, -sa));
      glm::vec3 nWorld = glm::normalize(nmat * nLocal);
      sm.vertices.push_back({tp(pb), nWorld, {frac * uMax, vMax}});
      sm.vertices.push_back({tp(pt), nWorld, {frac * uMax, 0.0f}});
    }
    for (int i = 0; i < segs; ++i) {
      uint32_t b0 = sideBase + (uint32_t)(i * 2);
      uint32_t t0 = b0 + 1;
      uint32_t b1 = b0 + 2;
      uint32_t t1 = b0 + 3;
      sm.indices.push_back(b0);
      sm.indices.push_back(b1);
      sm.indices.push_back(t1);
      sm.indices.push_back(b0);
      sm.indices.push_back(t1);
      sm.indices.push_back(t0);
    }

    if (capTop && rTop > 1e-5f) {
      glm::vec3 center = tp({0.0f, height, 0.0f});
      for (int i = 0; i < segs; ++i) {
        float a0 = (float)i / (float)segs * 2.0f * kPi;
        float a1 = (float)(i + 1) / (float)segs * 2.0f * kPi;
        glm::vec3 p0 = tp({rTop * std::cos(a0), height, -rTop * std::sin(a0)});
        glm::vec3 p1 = tp({rTop * std::cos(a1), height, -rTop * std::sin(a1)});
        AddTriangle(slot, center, p0, p1, {0.5f, 0.5f},
                    {0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0)},
                    {0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1)});
      }
    }
    if (capBottom && rBottom > 1e-5f) {
      glm::vec3 center = tp({0.0f, 0.0f, 0.0f});
      for (int i = 0; i < segs; ++i) {
        float a0 = (float)i / (float)segs * 2.0f * kPi;
        float a1 = (float)(i + 1) / (float)segs * 2.0f * kPi;
        glm::vec3 p0 =
            tp({rBottom * std::cos(a0), 0.0f, -rBottom * std::sin(a0)});
        glm::vec3 p1 =
            tp({rBottom * std::cos(a1), 0.0f, -rBottom * std::sin(a1)});
        AddTriangle(slot, center, p1, p0, {0.5f, 0.5f},
                    {0.5f + 0.5f * std::cos(a1), 0.5f + 0.5f * std::sin(a1)},
                    {0.5f + 0.5f * std::cos(a0), 0.5f + 0.5f * std::sin(a0)});
      }
    }
  }

  // Displaced organic blob (rocks, tree crowns) with deterministic 3D noise.
  void AddOrganicBlobXform(const std::string &slot, const glm::vec3 &radii,
                           int stacks, int slices, float roughness,
                           uint32_t seed, const glm::mat4 &xform) {
    auto evalPos = [&](int st, int sl) {
      float phi = kPi * (float)st / (float)stacks;
      float theta = 2.0f * kPi * (float)sl / (float)slices;
      glm::vec3 dir(std::sin(phi) * std::cos(theta), std::cos(phi),
                    -std::sin(phi) * std::sin(theta));
      float n = ValueNoise3D(dir * 2.2f + glm::vec3(3.1f), seed);
      float n2 = ValueNoise3D(dir * 4.5f + glm::vec3(7.3f), seed + 17u);
      float disp = 1.0f + roughness * ((n - 0.5f) * 0.9f + (n2 - 0.5f) * 0.35f);
      glm::vec3 local = dir * radii * disp;
      return glm::vec3(xform * glm::vec4(local, 1.0f));
    };

    for (int st = 0; st < stacks; ++st) {
      for (int sl = 0; sl < slices; ++sl) {
        glm::vec3 p00 = evalPos(st, sl);
        glm::vec3 p10 = evalPos(st + 1, sl);
        glm::vec3 p11 = evalPos(st + 1, (sl + 1) % slices);
        glm::vec3 p01 = evalPos(st, (sl + 1) % slices);
        glm::vec2 uv00((float)sl / (float)slices, (float)st / (float)stacks);
        glm::vec2 uv10((float)sl / (float)slices,
                       (float)(st + 1) / (float)stacks);
        glm::vec2 uv11((float)(sl + 1) / (float)slices,
                       (float)(st + 1) / (float)stacks);
        glm::vec2 uv01((float)(sl + 1) / (float)slices,
                       (float)st / (float)stacks);
        if (st > 0)
          AddTriangle(slot, p00, p10, p11, uv00, uv10, uv11);
        if (st < stacks - 1)
          AddTriangle(slot, p00, p11, p01, uv00, uv11, uv01);
      }
    }
  }
};

// ---- Wall With Real Cutout Openings -----------------------------------------

// Builds a solid wall centered at `center`, running along `rightDir` for
// `wallLen`, thickness `thickness` along `normalDir`, height `wallHeight` on Y.
void AddWallWithOpenings(MeshBuilder &mb, const std::string &wallSlot,
                         const std::string &trimSlot, const glm::vec3 &center,
                         const glm::vec3 &rightDir, const glm::vec3 &normalDir,
                         float wallLen, float wallHeight, float thickness,
                         bool baseboards,
                         const std::vector<OpeningSpec> &openings) {
  glm::mat4 basis(1.0f);
  basis[0] = glm::vec4(rightDir, 0.0f);
  basis[1] = glm::vec4(0.0f, 1.0f, 0.0f, 0.0f);
  basis[2] = glm::vec4(normalDir, 0.0f);
  basis[3] = glm::vec4(center, 1.0f);

  const float halfL = wallLen * 0.5f;
  const float halfT = thickness * 0.5f;
  if (mb.version >= 2)
    mb.wallSpan = wallHeight;
  const auto foot = [&](float u0, float u1) {
    if (mb.version >= 2 && u1 > u0 + 0.05f)
      mb.wallFeet.push_back({center + rightDir * u0 + normalDir * halfT,
                             center + rightDir * u1 + normalDir * halfT,
                             normalDir});
  };

  struct Span {
    float u0, u1, v0, v1;
    std::string type;
  };
  std::vector<Span> cuts;
  for (const auto &op : openings) {
    float w = std::clamp(op.width, 0.4f, std::max(0.4f, wallLen - 0.5f));
    float u0 = std::clamp(op.offset - w * 0.5f, -halfL + 0.25f,
                          halfL - 0.25f - w);
    float u1 = u0 + w;
    float v0 = (op.type == "window")
                   ? std::clamp(op.sillHeight > 0.05f ? op.sillHeight : 0.95f,
                                0.3f, wallHeight - 0.6f)
                   : std::clamp(op.sillHeight, 0.0f, wallHeight - 0.8f);
    float v1 = std::clamp(v0 + op.height, v0 + 0.45f, wallHeight - 0.15f);
    cuts.push_back({u0, u1, v0, v1, op.type});
  }
  std::sort(cuts.begin(), cuts.end(),
            [](const Span &a, const Span &b) { return a.u0 < b.u0; });

  // Remove overlapping cuts cleanly
  std::vector<Span> clean;
  for (const auto &c : cuts) {
    if (!clean.empty() && c.u0 < clean.back().u1 + 0.12f)
      continue;
    clean.push_back(c);
  }

  float cursor = -halfL;
  const float frameT = 0.07f;
  const float frameDepth = halfT + 0.025f;

  for (const auto &c : clean) {
    // Solid full-height wall segment before this opening
    if (c.u0 > cursor + 1e-3f) {
      foot(cursor, c.u0);
      mb.AddBoxXform(wallSlot, {cursor, 0.0f, -halfT},
                     {c.u0, wallHeight, halfT}, basis);
      if (baseboards) {
        mb.AddBoxXform(trimSlot, {cursor, 0.0f, -halfT - 0.02f},
                       {c.u0, 0.12f, halfT + 0.02f}, basis);
      }
    }
    // Sill below opening
    if (c.v0 > 0.01f) {
      foot(c.u0, c.u1);
      mb.AddBoxXform(wallSlot, {c.u0, 0.0f, -halfT}, {c.u1, c.v0, halfT},
                     basis);
      if (baseboards) {
        mb.AddBoxXform(trimSlot, {c.u0, 0.0f, -halfT - 0.02f},
                       {c.u1, 0.12f, halfT + 0.02f}, basis);
      }
    }
    // Header above opening
    if (c.v1 < wallHeight - 0.01f) {
      mb.AddBoxXform(wallSlot, {c.u0, c.v1, -halfT},
                     {c.u1, wallHeight, halfT}, basis);
    }

    // Opening frame (jambs + lintel + optional window sill/mullion)
    mb.AddBoxXform(trimSlot, {c.u0, c.v0, -frameDepth},
                   {c.u0 + frameT, c.v1, frameDepth}, basis);
    mb.AddBoxXform(trimSlot, {c.u1 - frameT, c.v0, -frameDepth},
                   {c.u1, c.v1, frameDepth}, basis);
    mb.AddBoxXform(trimSlot, {c.u0, c.v1 - frameT, -frameDepth},
                   {c.u1, c.v1, frameDepth}, basis);
    if (c.type == "window") {
      // Protruding window sill + center mullion cross
      mb.AddBoxXform(trimSlot, {c.u0 - 0.04f, c.v0 - 0.04f, -frameDepth - 0.03f},
                     {c.u1 + 0.04f, c.v0 + 0.03f, frameDepth + 0.03f}, basis);
      float midU = 0.5f * (c.u0 + c.u1);
      float midV = 0.5f * (c.v0 + c.v1);
      mb.AddBoxXform(trimSlot, {midU - 0.022f, c.v0 + 0.03f, -0.025f},
                     {midU + 0.022f, c.v1 - frameT, 0.025f}, basis);
      mb.AddBoxXform(trimSlot, {c.u0 + frameT, midV - 0.022f, -0.025f},
                     {c.u1 - frameT, midV + 0.022f, 0.025f}, basis);
    } else if (c.type == "archway") {
      // Chamfered corner spandrels for archway silhouette
      float sp = std::min(0.28f, (c.u1 - c.u0) * 0.25f);
      mb.AddBoxXform(trimSlot, {c.u0 + frameT, c.v1 - frameT - sp, -frameDepth},
                     {c.u0 + frameT + sp * 0.55f, c.v1 - frameT, frameDepth},
                     basis);
      mb.AddBoxXform(trimSlot,
                     {c.u1 - frameT - sp * 0.55f, c.v1 - frameT - sp,
                      -frameDepth},
                     {c.u1 - frameT, c.v1 - frameT, frameDepth}, basis);
    }
    cursor = c.u1;
  }

  // Remaining solid wall after last opening
  if (halfL > cursor + 1e-3f) {
    foot(cursor, halfL);
    mb.AddBoxXform(wallSlot, {cursor, 0.0f, -halfT},
                   {halfL, wallHeight, halfT}, basis);
    if (baseboards) {
      mb.AddBoxXform(trimSlot, {cursor, 0.0f, -halfT - 0.02f},
                     {halfL, 0.12f, halfT + 0.02f}, basis);
    }
  }
}

// ---- Procedural Props Builder -----------------------------------------------

// Version 2 scenery: a few variations of every type share their textures.
uint32_t VariantSeed(const std::string &type, uint32_t seed, int variants) {
  return detail::Hash(detail::HashText(type), HashU32(seed) % (uint32_t)variants) % 1000000u + 1u;
}

void QueueProp(MeshBuilder &mb, const std::string &type, const glm::mat4 &xform,
               uint32_t seed, const json &params = json::object()) {
  const bool outdoor = type == "tree" || type == "rock" || type == "lamp_post";
  const bool single = type == "pillar" || type == "stairs" || type == "lamp_post" || type == "bookshelf";
  MeshBuilder::QueuedProp q;
  q.type = type;
  q.xform = xform;
  q.seed = VariantSeed(type, seed, single ? 1 : 3);
  q.wear = mb.defaultWear;
  q.spec.params = params;
  q.lod = outdoor ? 0.5f : 0.75f;
  mb.props.push_back(std::move(q));
}

void AddPropGeometry(MeshBuilder &mb, const std::string &type,
                     const glm::mat4 &xform, uint32_t seed,
                     const std::string &woodSlot = "prop_wood",
                     const std::string &metalSlot = "prop_metal",
                     const std::string &stoneSlot = "prop_stone",
                     const std::string &barkSlot = "bark",
                     const std::string &foliageSlot = "foliage") {
  if (mb.version >= 2) {
    QueueProp(mb, type, xform, seed);
    return;
  }
  if (type == "table") {
    // 1.4m x 0.8m x 0.76m sturdy table
    mb.AddBoxXform(woodSlot, {-0.70f, 0.70f, -0.40f}, {0.70f, 0.76f, 0.40f},
                   xform);
    mb.AddBoxXform(woodSlot, {-0.62f, 0.62f, -0.34f}, {0.62f, 0.70f, 0.34f},
                   xform);
    const float lx[2] = {-0.62f, 0.56f};
    const float lz[2] = {-0.34f, 0.28f};
    for (float x : lx)
      for (float z : lz)
        mb.AddBoxXform(woodSlot, {x, 0.0f, z}, {x + 0.06f, 0.70f, z + 0.06f},
                       xform);
  } else if (type == "chair") {
    mb.AddBoxXform(woodSlot, {-0.23f, 0.44f, -0.23f}, {0.23f, 0.48f, 0.23f},
                   xform);
    const float lx[2] = {-0.21f, 0.17f};
    const float lz[2] = {-0.21f, 0.17f};
    for (float x : lx)
      for (float z : lz)
        mb.AddBoxXform(woodSlot, {x, 0.0f, z}, {x + 0.04f, 0.44f, z + 0.04f},
                       xform);
    // Backrest posts + 2 slats
    mb.AddBoxXform(woodSlot, {-0.21f, 0.48f, -0.21f}, {-0.17f, 0.92f, -0.17f},
                   xform);
    mb.AddBoxXform(woodSlot, {0.17f, 0.48f, -0.21f}, {0.21f, 0.92f, -0.17f},
                   xform);
    mb.AddBoxXform(woodSlot, {-0.17f, 0.64f, -0.205f}, {0.17f, 0.72f, -0.175f},
                   xform);
    mb.AddBoxXform(woodSlot, {-0.17f, 0.80f, -0.205f}, {0.17f, 0.89f, -0.175f},
                   xform);
  } else if (type == "crate") {
    mb.AddBoxXform(woodSlot, {-0.42f, 0.0f, -0.42f}, {0.42f, 0.84f, 0.42f},
                   xform);
    // Raised corner posts & rim battens
    const float s = 0.45f, b = 0.07f;
    mb.AddBoxXform(woodSlot, {-s, 0.0f, -s}, {s, b, s}, xform);
    mb.AddBoxXform(woodSlot, {-s, 0.84f - b, -s}, {s, 0.84f, s}, xform);
    const float c[2] = {-s, s - b};
    for (float x : c)
      for (float z : c)
        mb.AddBoxXform(woodSlot, {x, 0.0f, z}, {x + b, 0.84f, z + b}, xform);
  } else if (type == "barrel") {
    mb.AddTaperedCylinderXform(woodSlot, 0.27f, 0.31f, 0.46f, 12, xform, true,
                               false);
    glm::mat4 topM = glm::translate(xform, {0.0f, 0.46f, 0.0f});
    mb.AddTaperedCylinderXform(woodSlot, 0.31f, 0.27f, 0.46f, 12, topM, false,
                               true);
    // 3 metal hoops
    for (float hy : {0.12f, 0.44f, 0.76f}) {
      float hr = (std::abs(hy - 0.44f) < 0.05f) ? 0.322f : 0.295f;
      glm::mat4 hm = glm::translate(xform, {0.0f, hy, 0.0f});
      mb.AddTaperedCylinderXform(metalSlot, hr, hr, 0.045f, 12, hm, false,
                                 false);
    }
  } else if (type == "shelf") {
    // 1.5m wide, 0.42m deep, 2.0m tall shelving rack
    mb.AddBoxXform(woodSlot, {-0.75f, 0.0f, -0.21f}, {-0.70f, 2.0f, 0.21f},
                   xform);
    mb.AddBoxXform(woodSlot, {0.70f, 0.0f, -0.21f}, {0.75f, 2.0f, 0.21f},
                   xform);
    mb.AddBoxXform(woodSlot, {-0.70f, 0.05f, -0.21f}, {0.70f, 1.98f, -0.18f},
                   xform);
    for (float sy : {0.12f, 0.62f, 1.12f, 1.60f, 1.96f}) {
      mb.AddBoxXform(woodSlot, {-0.70f, sy, -0.19f}, {0.70f, sy + 0.04f, 0.20f},
                     xform);
    }
  } else if (type == "cabinet") {
    // Locker / cabinet: 0.8m x 0.5m x 1.85m
    mb.AddBoxXform(metalSlot, {-0.40f, 0.0f, -0.25f}, {0.40f, 1.85f, 0.22f},
                   xform);
    mb.AddBoxXform(metalSlot, {-0.38f, 0.06f, 0.22f}, {-0.015f, 1.79f, 0.25f},
                   xform);
    mb.AddBoxXform(metalSlot, {0.015f, 0.06f, 0.22f}, {0.38f, 1.79f, 0.25f},
                   xform);
    mb.AddBoxXform(woodSlot, {-0.07f, 0.90f, 0.25f}, {-0.04f, 1.06f, 0.28f},
                   xform);
    mb.AddBoxXform(woodSlot, {0.04f, 0.90f, 0.25f}, {0.07f, 1.06f, 0.28f},
                   xform);
  } else if (type == "door") {
    // Frame + recessed paneled door leaf + handle
    mb.AddBoxXform(woodSlot, {-0.54f, 0.0f, -0.08f}, {-0.46f, 2.22f, 0.08f},
                   xform);
    mb.AddBoxXform(woodSlot, {0.46f, 0.0f, -0.08f}, {0.54f, 2.22f, 0.08f},
                   xform);
    mb.AddBoxXform(woodSlot, {-0.54f, 2.14f, -0.08f}, {0.54f, 2.22f, 0.08f},
                   xform);
    mb.AddBoxXform(woodSlot, {-0.46f, 0.0f, -0.03f}, {0.46f, 2.14f, 0.03f},
                   xform);
    mb.AddBoxXform(metalSlot, {0.32f, 0.98f, -0.08f}, {0.38f, 1.04f, 0.08f},
                   xform);
  } else if (type == "lamp_post") {
    mb.AddTaperedCylinderXform(metalSlot, 0.20f, 0.14f, 0.55f, 8, xform);
    glm::mat4 poleM = glm::translate(xform, {0.0f, 0.55f, 0.0f});
    mb.AddTaperedCylinderXform(metalSlot, 0.085f, 0.055f, 3.10f, 8, poleM);
    // Crossbar & lantern housing
    mb.AddBoxXform(metalSlot, {-0.05f, 3.55f, -0.05f}, {0.65f, 3.63f, 0.05f},
                   xform);
    mb.AddBoxXform(metalSlot, {0.46f, 3.45f, -0.14f}, {0.74f, 3.55f, 0.14f},
                   xform);
    mb.AddBoxXform("accent", {0.50f, 3.15f, -0.10f}, {0.70f, 3.45f, 0.10f},
                   xform);
    mb.AddBoxXform(metalSlot, {0.48f, 3.11f, -0.12f}, {0.72f, 3.15f, 0.12f},
                   xform);
  } else if (type == "pillar") {
    mb.AddBoxXform(stoneSlot, {-0.34f, 0.0f, -0.34f}, {0.34f, 0.28f, 0.34f},
                   xform);
    glm::mat4 shaftM = glm::translate(xform, {0.0f, 0.28f, 0.0f});
    mb.AddTaperedCylinderXform(stoneSlot, 0.24f, 0.22f, 2.84f, 12, shaftM);
    mb.AddBoxXform(stoneSlot, {-0.34f, 3.12f, -0.34f}, {0.34f, 3.40f, 0.34f},
                   xform);
  } else if (type == "stairs") {
    const int steps = 12;
    const float w = 1.6f, totalH = 3.0f, totalL = 3.6f;
    const float sh = totalH / (float)steps;
    const float sd = totalL / (float)steps;
    for (int i = 0; i < steps; ++i) {
      float y0 = (float)i * sh;
      float y1 = (float)(i + 1) * sh;
      float z0 = -totalL * 0.5f + (float)i * sd;
      float z1 = totalL * 0.5f;
      mb.AddBoxXform(stoneSlot, {-w * 0.5f, y0, z0}, {w * 0.5f, y1, z1}, xform);
    }
    // Handrail posts on both sides
    for (float sx : {-w * 0.5f + 0.05f, w * 0.5f - 0.05f}) {
      for (int p = 0; p <= 4; ++p) {
        float t = (float)p / 4.0f;
        float pz = -totalL * 0.5f + t * totalL;
        float py = t * totalH;
        mb.AddBoxXform(metalSlot, {sx - 0.03f, py, pz - 0.03f},
                       {sx + 0.03f, py + 0.92f, pz + 0.03f}, xform);
      }
      // Stepped rail segments
      for (int p = 0; p < 4; ++p) {
        float t0 = (float)p / 4.0f, t1 = (float)(p + 1) / 4.0f;
        float z0 = -totalL * 0.5f + t0 * totalL;
        float z1 = -totalL * 0.5f + t1 * totalL;
        float y0 = t0 * totalH + 0.90f, y1 = t1 * totalH + 0.90f;
        glm::vec3 d(0.0f, y1 - y0, z1 - z0);
        float len = glm::length(d);
        float pitch = std::atan2(d.y, d.z);
        glm::mat4 rm = glm::translate(xform, {sx, y0, z0});
        rm = glm::rotate(rm, -pitch, {1.0f, 0.0f, 0.0f});
        mb.AddBoxXform(metalSlot, {-0.035f, -0.025f, 0.0f},
                       {0.035f, 0.025f, len}, rm);
      }
    }
  } else if (type == "tree") {
    Rng rng(seed ^ 0x517CC1B7u);
    const float trunkH = rng.Range(2.8f, 4.2f);
    const float baseR = rng.Range(0.20f, 0.30f);
    mb.AddTaperedCylinderXform(barkSlot, baseR, baseR * 0.45f, trunkH, 8,
                               xform);
    // 3 angled limbs + organic foliage clusters
    const int clusters = 4;
    for (int i = 0; i < clusters; ++i) {
      float ang = (float)i / (float)clusters * 2.0f * kPi + rng.Range(-0.3f, 0.3f);
      float bh = trunkH * rng.Range(0.58f, 0.92f);
      float blen = rng.Range(0.85f, 1.45f);
      glm::vec3 tip(std::cos(ang) * blen * 0.72f, bh + blen * 0.58f,
                    std::sin(ang) * blen * 0.72f);
      glm::mat4 bm = glm::translate(xform, {0.0f, bh, 0.0f});
      bm = glm::rotate(bm, -ang, {0.0f, 1.0f, 0.0f});
      bm = glm::rotate(bm, -0.82f, {0.0f, 0.0f, 1.0f});
      mb.AddTaperedCylinderXform(barkSlot, baseR * 0.35f, baseR * 0.14f, blen,
                                 6, bm, false, true);
      glm::mat4 cm = glm::translate(xform, tip);
      float rad = rng.Range(0.95f, 1.45f);
      mb.AddOrganicBlobXform(foliageSlot, {rad, rad * 0.78f, rad}, 5, 7, 0.34f,
                             seed + (uint32_t)i * 41u, cm);
    }
    // Top crown
    glm::mat4 topM = glm::translate(xform, {0.0f, trunkH + 0.65f, 0.0f});
    mb.AddOrganicBlobXform(foliageSlot, {1.35f, 1.15f, 1.35f}, 6, 8, 0.32f,
                           seed + 999u, topM);
  } else if (type == "rock") {
    Rng rng(seed ^ 0xA24BAED5u);
    glm::vec3 rad(rng.Range(0.55f, 0.95f), rng.Range(0.38f, 0.72f),
                  rng.Range(0.50f, 0.90f));
    glm::mat4 rm = glm::translate(xform, {0.0f, rad.y * 0.55f, 0.0f});
    mb.AddOrganicBlobXform(stoneSlot, rad, 5, 7, 0.42f, seed + 13u, rm);
  } else if (type == "fence") {
    // 2.6m fence section
    for (float px : {-1.25f, 0.0f, 1.25f})
      mb.AddBoxXform(woodSlot, {px - 0.055f, 0.0f, -0.055f},
                     {px + 0.055f, 1.35f, 0.055f}, xform);
    mb.AddBoxXform(woodSlot, {-1.30f, 0.34f, -0.03f}, {1.30f, 0.42f, 0.03f},
                   xform);
    mb.AddBoxXform(woodSlot, {-1.30f, 1.02f, -0.03f}, {1.30f, 1.10f, 0.03f},
                   xform);
    for (int i = -6; i <= 6; ++i) {
      float x = (float)i * 0.20f;
      mb.AddBoxXform(woodSlot, {x - 0.045f, 0.06f, 0.025f},
                     {x + 0.045f, 1.26f, 0.055f}, xform);
    }
  } else if (type == "bench") {
    mb.AddBoxXform(stoneSlot, {-0.75f, 0.0f, -0.22f}, {-0.62f, 0.44f, 0.22f},
                   xform);
    mb.AddBoxXform(stoneSlot, {0.62f, 0.0f, -0.22f}, {0.75f, 0.44f, 0.22f},
                   xform);
    mb.AddBoxXform(woodSlot, {-0.88f, 0.44f, -0.24f}, {0.88f, 0.50f, 0.24f},
                   xform);
    mb.AddBoxXform(woodSlot, {-0.88f, 0.66f, -0.24f}, {0.88f, 0.90f, -0.18f},
                   xform);
  } else if (type == "tombstone") {
    mb.AddBoxXform(stoneSlot, {-0.42f, 0.0f, -0.22f}, {0.42f, 0.16f, 0.22f},
                   xform);
    mb.AddBoxXform(stoneSlot, {-0.32f, 0.16f, -0.10f}, {0.32f, 1.10f, 0.10f},
                   xform);
    mb.AddBoxXform(stoneSlot, {-0.24f, 1.10f, -0.095f}, {0.24f, 1.22f, 0.095f},
                   xform);
  } else if (type == "archway") {
    mb.AddBoxXform(stoneSlot, {-1.40f, 0.0f, -0.35f}, {-0.95f, 2.50f, 0.35f},
                   xform);
    mb.AddBoxXform(stoneSlot, {0.95f, 0.0f, -0.35f}, {1.40f, 2.50f, 0.35f},
                   xform);
    mb.AddBoxXform(stoneSlot, {-1.48f, 2.50f, -0.40f}, {1.48f, 2.95f, 0.40f},
                   xform);
    // Arch inner corners
    mb.AddBoxXform(stoneSlot, {-0.95f, 2.15f, -0.34f}, {-0.65f, 2.50f, 0.34f},
                   xform);
    mb.AddBoxXform(stoneSlot, {0.65f, 2.15f, -0.34f}, {0.95f, 2.50f, 0.34f},
                   xform);
  } else {
    // Fallback box prop
    mb.AddBoxXform(woodSlot, {-0.4f, 0.0f, -0.4f}, {0.4f, 0.8f, 0.4f}, xform);
  }
}

glm::mat4 MakePropTransform(const PropPlacement &p) {
  glm::mat4 m(1.0f);
  m = glm::translate(m, p.position);
  m = glm::rotate(m, glm::radians(p.yaw), {0.0f, 1.0f, 0.0f});
  m = glm::scale(m, p.scale);
  return m;
}

// ---- Version 2 furnishing ---------------------------------------------------

// Size of a prop variation without baking it.
glm::vec3 PropSize(const std::string &type, uint32_t seed) {
  static std::mutex lock;
  static std::map<std::pair<std::string, uint32_t>, glm::vec3> sizes;
  const std::lock_guard<std::mutex> hold(lock);
  const auto [it, added] = sizes.try_emplace({type, seed}, glm::vec3(0.5f));
  if (added) {
    detail::Assembly a;
    a.lod = 0.5f;
    if (detail::BuildProp(type, ResolvePropParams(type, {}, seed), seed, 0.0f, a)) {
      glm::vec3 lo, hi;
      a.Bounds(lo, hi);
      it->second = glm::max(glm::abs(lo), glm::abs(hi)) * 2.0f; // around the origin
      it->second.y = hi.y;
    }
  }
  return it->second;
}

// Lines furniture up along the side walls the way people do: backs to the
// wall but never quite straight, clear of doors and windows, with uneven gaps,
// and puts small things on and around it.
void FurnishInterior(MeshBuilder &mb, const EnvironmentRecipe &r, float W,
                     float L, const std::vector<OpeningSpec> &eastOps,
                     const std::vector<OpeningSpec> &westOps) {
  detail::Random rng(r.seed ^ 0x2F6E2B1u);
  const float halfW = W * 0.5f, halfL = L * 0.5f;
  struct Kind {
    const char *type;
    float weight;
    float turn;  // degrees it may stand askew
    bool stacks; // another one may sit on top
  };
  const std::vector<Kind> palette =
      r.presetId == "warehouse"
          ? std::vector<Kind>{{"crate", 3, 14, true}, {"barrel", 2, 180, false}, {"shelf", 1.5f, 1.5f, false}}
      : r.presetId == "school_hallway"
          ? std::vector<Kind>{{"cabinet", 4, 0.8f, false}, {"bench", 1.5f, 2, false}, {"trash_bin", 1, 40, false}, {"school_desk", 0.6f, 12, false}}
      : r.presetId == "horror_corridor"
          ? std::vector<Kind>{{"cabinet", 2, 2.5f, false}, {"crate", 1, 25, true}, {"chair", 2, 60, false}, {"wardrobe", 1, 2, false}, {"trash_bin", 1, 180, false}}
          : std::vector<Kind>{{"bookshelf", 1.4f, 1, false}, {"wardrobe", 1, 1, false}, {"table", 1, 2, false}, {"chair", 1, 18, false}, {"cabinet", 0.7f, 1, false}, {"shelf", 0.8f, 1, false}, {"crate", 0.6f, 20, true}};
  float totalWeight = 0.0f;
  for (const Kind &k : palette)
    totalWeight += k.weight;
  const auto put = [&](const std::string &type, uint32_t seed, const glm::vec3 &at, float yaw, float scale = 1.0f) {
    glm::mat4 m = glm::rotate(glm::translate(glm::mat4(1.0f), at), glm::radians(yaw), {0.0f, 1.0f, 0.0f});
    MeshBuilder::QueuedProp q;
    q.type = type;
    q.seed = seed;
    q.xform = glm::scale(m, glm::vec3(scale));
    q.wear = mb.defaultWear;
    q.lod = 0.75f;
    mb.props.push_back(std::move(q));
  };
  // Two books, one cup... on a surface.
  const auto clutter = [&](const glm::vec3 &at, float w, float d, int count) {
    static const char *const small[] = {"book", "cup", "book_stack", "vase", "book"};
    for (int i = 0; i < count; ++i) {
      const char *type = small[rng.Int(0, 4)];
      put(type, VariantSeed(type, rng.Next(), 2), at + glm::vec3(rng.Signed(w * 0.34f), 0.0005f, rng.Signed(d * 0.30f)), rng.Range(0, 360));
    }
  };

  const int target = std::clamp((int)std::round(r.propDensity * L * 0.85f), 1, 22);
  const float lane = std::min(1.1f, W * 0.27f);
  int placed = 0;
  for (const float side : {-1.0f, 1.0f}) {
    const auto &openings = side > 0.0f ? eastOps : westOps;
    float z = -halfL + rng.Range(0.35f, 1.3f);
    const float gap = std::clamp(0.9f / std::max(0.15f, r.propDensity) - 0.7f, 0.15f, 4.0f);
    while (z < halfL - 0.6f && placed < target) {
      float pick = rng() * totalWeight;
      const Kind *kind = &palette.back();
      for (const Kind &k : palette)
        if ((pick -= k.weight) <= 0.0f) {
          kind = &k;
          break;
        }
      const std::string type = kind->type;
      const uint32_t seed = VariantSeed(type, rng.Next(), type == "bookshelf" ? 2 : 3);
      const glm::vec3 size = PropSize(type, seed);
      const float swing = glm::radians(std::min(kind->turn, 45.0f));
      const float along = size.x * std::cos(swing) + size.z * std::sin(swing);
      const float across = size.z * std::cos(swing) + size.x * std::sin(swing);
      const float mid = z + along * 0.5f;
      if (mid + along * 0.5f > halfL - 0.35f || halfW - across - 0.05f < lane) {
        z += 0.5f;
        continue;
      }
      bool blocked = false;
      for (const OpeningSpec &o : openings) {
        const bool door = o.type != "window";
        const float sill = o.sillHeight > 0.05f ? o.sillHeight : door ? 0.0f : 0.95f;
        const float half = o.width * 0.5f + (door ? 0.25f : 0.05f);
        if (size.y > sill && mid + along * 0.5f > o.offset - half && mid - along * 0.5f < o.offset + half) {
          z = o.offset + half + rng.Range(0.02f, 0.3f);
          blocked = true;
          break;
        }
      }
      if (blocked)
        continue;
      const float x = side * (halfW - across * 0.5f - 0.03f - rng.Range(0.0f, 0.06f));
      const float yaw = (side > 0.0f ? -90.0f : 90.0f) + rng.Signed(kind->turn);
      put(type, seed, {x, 0.0f, mid}, yaw);
      ++placed;
      if (kind->stacks && rng.Chance(0.35f))
        put(type, VariantSeed(type, rng.Next(), 3), {x + rng.Signed(0.05f), size.y, mid + rng.Signed(0.06f)}, yaw + rng.Signed(20), 0.72f);
      if (type == "table") {
        clutter({x, size.y, mid}, size.z, size.x, rng.Int(1, 3));
        if (halfW - across - 0.75f > lane * 0.6f) { // a chair pulled out of it
          const uint32_t chair = VariantSeed("chair", rng.Next(), 2);
          put("chair", chair, {x - side * (size.z * 0.5f + rng.Range(0.16f, 0.40f)), 0.0f, mid + rng.Signed(size.x * 0.25f)}, (side > 0.0f ? 90.0f : -90.0f) + rng.Signed(24));
        }
      }
      z = mid + along * 0.5f + (rng.Chance(0.35f) ? rng.Range(0.02f, 0.10f) : rng.Range(0.2f, 1.0f) * gap);
    }
  }
  // Things that have been dropped and never picked up.
  const int litter = (int)std::lround(r.wear * r.propDensity * std::min(10.0f, W * L * 0.14f));
  for (int i = 0; i < litter; ++i) {
    const float side = rng.Chance(0.5f) ? 1.0f : -1.0f;
    const char *type = rng.Chance(0.75f) ? "book" : "cup";
    put(type, VariantSeed(type, rng.Next(), 2), {side * rng.Range(lane * 0.7f, std::max(lane * 0.8f, halfW - 0.75f)), 0.001f, rng.Signed(halfL - 0.9f)}, rng.Range(0, 360));
  }
}

// ---- Environment Builders ---------------------------------------------------

MaterialSpec ResolveSlot(const EnvironmentRecipe &r, const std::string &slot,
                         const std::string &fallbackType,
                         const std::string &fallbackColor = "",
                         float fallbackTile = 2.0f) {
  auto it = r.materials.find(slot);
  if (it != r.materials.end()) {
    MaterialSpec m = it->second;
    if (m.type.empty())
      m.type = fallbackType;
    if (m.tileScale <= 0.05f)
      m.tileScale = fallbackTile;
    return m;
  }
  MaterialSpec m;
  m.type = fallbackType;
  m.color = fallbackColor;
  m.tileScale = fallbackTile;
  m.wear = r.wear;
  return m;
}

void RegisterDefaultSlots(MeshBuilder &mb, const EnvironmentRecipe &r) {
  mb.defaultWear = r.wear;
  mb.RegisterSlot("floor", ResolveSlot(r, "floor", "wood_plank", "", 2.0f));
  mb.RegisterSlot("wall", ResolveSlot(r, "wall", "plaster", "", 2.5f));
  mb.RegisterSlot("ceiling", ResolveSlot(r, "ceiling", "concrete", "", 2.5f));
  mb.RegisterSlot("trim", ResolveSlot(r, "trim", "wood_plank", "#3b2c22", 1.5f));
  mb.RegisterSlot("accent", ResolveSlot(r, "accent", "tile", "#e8dfc5", 1.0f));
  mb.RegisterSlot("ground", ResolveSlot(r, "ground", "grass", "", 3.5f));
  mb.RegisterSlot("path", ResolveSlot(r, "path", "dirt", "", 2.5f));
  mb.RegisterSlot("bark", ResolveSlot(r, "bark", "bark", "", 1.5f));
  mb.RegisterSlot("foliage", ResolveSlot(r, "foliage", "foliage", "", 2.0f));
  mb.RegisterSlot("rock", ResolveSlot(r, "rock", "rock", "", 2.0f));
  mb.RegisterSlot("prop_wood",
                  ResolveSlot(r, "prop_wood", "wood_plank", "#5a3d28", 1.4f));
  mb.RegisterSlot("prop_metal",
                  ResolveSlot(r, "prop_metal", "metal_rust", "#484d52", 1.5f));
  mb.RegisterSlot("prop_stone",
                  ResolveSlot(r, "prop_stone", "rock", "#686a6b", 1.8f));
  if (r.version >= 2)
    mb.version = 2;
}

void AddCeilingFixture(MeshBuilder &mb, const glm::vec3 &pos,
                       BakeResult &result, int idx, const glm::vec3 &color,
                       float intensity, float range) {
  if (mb.version >= 2) { // tray with a glowing diffuser
    mb.AddBox("prop_metal", pos + glm::vec3(-0.14f, -0.05f, -0.62f),
              pos + glm::vec3(0.14f, 0.0f, 0.62f));
    mb.AddBox("lamp", pos + glm::vec3(-0.105f, -0.085f, -0.58f),
              pos + glm::vec3(0.105f, -0.045f, 0.58f));
  } else
  mb.AddBox("prop_metal", pos + glm::vec3(-0.22f, -0.08f, -0.22f),
            pos + glm::vec3(0.22f, 0.0f, 0.22f));
  if (mb.version < 2)
  mb.AddBox("accent", pos + glm::vec3(-0.16f, -0.13f, -0.16f),
            pos + glm::vec3(0.16f, -0.08f, 0.16f));
  LightAnchor la;
  la.name = "EnvLight_" + std::to_string(idx + 1);
  la.lightType = "point";
  la.position = pos + glm::vec3(0.0f, -0.24f, 0.0f);
  la.color = color;
  la.intensity = intensity;
  la.range = range;
  result.lights.push_back(la);
  result.anchors.emplace_back("light_" + std::to_string(idx + 1), la.position);
}

void BuildInterior(MeshBuilder &mb, const EnvironmentRecipe &r,
                   BakeResult &result) {
  const float W = std::clamp(r.width, 2.0f, 80.0f);
  const float L = std::clamp(r.length, 2.0f, 120.0f);
  const float H = std::clamp(r.height, 2.2f, 18.0f);
  const float T = std::clamp(r.wallThickness, 0.12f, 1.2f);
  const float halfW = W * 0.5f, halfL = L * 0.5f;
  const float floorT = 0.22f;

  // Floor slab (top at y = 0)
  mb.AddBox("floor", {-halfW - T, -floorT, -halfL - T},
            {halfW + T, 0.0f, halfL + T});
  // Ceiling slab
  if (r.ceiling) {
    mb.AddBox("ceiling", {-halfW - T, H, -halfL - T},
              {halfW + T, H + floorT, halfL + T});
  }

  // Gather openings per wall (plus sensible defaults when none specified)
  std::vector<OpeningSpec> ops = r.openings;
  if (ops.empty() && r.useDefaultOpenings) {
    if (r.kind == "corridor" || r.kind == "l_corridor") {
      ops.push_back({"north", "doorway", 0.0f, std::min(1.5f, W * 0.55f),
                     std::min(2.35f, H - 0.35f), 0.0f});
      ops.push_back({"south", "doorway", 0.0f, std::min(1.5f, W * 0.55f),
                     std::min(2.35f, H - 0.35f), 0.0f});
      if (L >= 10.0f) {
        ops.push_back({"east", "doorway", -L * 0.22f, 1.15f,
                       std::min(2.2f, H - 0.4f), 0.0f});
        ops.push_back({"west", "window", L * 0.20f, 1.6f,
                       std::min(1.3f, H - 1.3f), 0.95f});
      }
    } else if (r.kind == "hall") {
      ops.push_back({"south", "archway", 0.0f, std::min(2.4f, W * 0.4f),
                     std::min(2.8f, H - 0.5f), 0.0f});
      ops.push_back({"north", "doorway", 0.0f, 1.6f, std::min(2.4f, H - 0.4f),
                     0.0f});
      int winCount = std::max(1, (int)(L / 5.5f));
      for (int i = 0; i < winCount; ++i) {
        float off = -halfL + ((float)i + 0.5f) * (L / (float)winCount);
        ops.push_back({"west", "window", off, 1.8f, std::min(1.6f, H - 1.5f),
                       1.0f});
      }
    } else { // room / stairwell
      ops.push_back({"south", "doorway", 0.0f, std::min(1.25f, W * 0.45f),
                     std::min(2.25f, H - 0.35f), 0.0f});
      ops.push_back({"east", "window", 0.0f, std::min(1.8f, L * 0.45f),
                     std::min(1.35f, H - 1.3f), 0.95f});
    }
  }

  std::vector<OpeningSpec> northOps, southOps, eastOps, westOps;
  for (const auto &o : ops) {
    if (o.wall == "north")
      northOps.push_back(o);
    else if (o.wall == "south")
      southOps.push_back(o);
    else if (o.wall == "east")
      eastOps.push_back(o);
    else if (o.wall == "west")
      westOps.push_back(o);
  }

  AddWallWithOpenings(mb, "wall", "trim", {0.0f, 0.0f, -halfL - T * 0.5f},
                      {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, W + T * 2.0f, H,
                      T, r.baseboards, northOps);
  AddWallWithOpenings(mb, "wall", "trim", {0.0f, 0.0f, halfL + T * 0.5f},
                      {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, W + T * 2.0f, H,
                      T, r.baseboards, southOps);
  AddWallWithOpenings(mb, "wall", "trim", {halfW + T * 0.5f, 0.0f, 0.0f},
                      {0.0f, 0.0f, 1.0f}, {-1.0f, 0.0f, 0.0f}, L, H, T,
                      r.baseboards, eastOps);
  AddWallWithOpenings(mb, "wall", "trim", {-halfW - T * 0.5f, 0.0f, 0.0f},
                      {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, L, H, T,
                      r.baseboards, westOps);

  // Record opening anchors
  auto recordOpeningAnchors = [&](const std::vector<OpeningSpec> &list,
                                  const std::string &wname,
                                  const glm::vec3 &basePos,
                                  const glm::vec3 &dir) {
    for (size_t i = 0; i < list.size(); ++i) {
      std::string key = list[i].type + "_" + wname;
      if (i > 0)
        key += "_" + std::to_string(i + 1);
      result.anchors.emplace_back(
          key, basePos + dir * list[i].offset +
                   glm::vec3(0.0f, list[i].sillHeight, 0.0f));
    }
  };
  recordOpeningAnchors(northOps, "north", {0, 0, -halfL}, {1, 0, 0});
  recordOpeningAnchors(southOps, "south", {0, 0, halfL}, {1, 0, 0});
  recordOpeningAnchors(eastOps, "east", {halfW, 0, 0}, {0, 0, 1});
  recordOpeningAnchors(westOps, "west", {-halfW, 0, 0}, {0, 0, 1});

  // L-corridor side wing extending +X near north end
  if (r.kind == "l_corridor") {
    const float wingL = std::max(4.0f, W * 2.2f);
    const float wingW = W;
    const float wingZ = -halfL + wingW * 0.5f;
    mb.AddBox("floor", {halfW, -floorT, wingZ - wingW * 0.5f - T},
              {halfW + wingL + T, 0.0f, wingZ + wingW * 0.5f + T});
    if (r.ceiling) {
      mb.AddBox("ceiling", {halfW, H, wingZ - wingW * 0.5f - T},
                {halfW + wingL + T, H + floorT, wingZ + wingW * 0.5f + T});
    }
    AddWallWithOpenings(mb, "wall", "trim",
                        {halfW + wingL * 0.5f, 0.0f,
                         wingZ - wingW * 0.5f - T * 0.5f},
                        {1, 0, 0}, {0, 0, 1}, wingL + T, H, T, r.baseboards,
                        {});
    AddWallWithOpenings(mb, "wall", "trim",
                        {halfW + wingL * 0.5f, 0.0f,
                         wingZ + wingW * 0.5f + T * 0.5f},
                        {1, 0, 0}, {0, 0, -1}, wingL + T, H, T, r.baseboards,
                        {});
    AddWallWithOpenings(mb, "wall", "trim",
                        {halfW + wingL + T * 0.5f, 0.0f, wingZ}, {0, 0, 1},
                        {-1, 0, 0}, wingW, H, T, r.baseboards,
                        {{"east", "doorway", 0.0f, 1.3f,
                          std::min(2.25f, H - 0.4f), 0.0f}});
    result.anchors.emplace_back("wing_end",
                                glm::vec3(halfW + wingL - 1.0f, 0.0f, wingZ));
  }

  // Ceiling beams
  if (r.beams && r.ceiling) {
    int beamCount = std::max(2, (int)std::round(L / 3.2f));
    for (int i = 0; i < beamCount; ++i) {
      float z = -halfL + ((float)i + 0.5f) * (L / (float)beamCount);
      mb.AddBox("trim", {-halfW, H - 0.24f, z - 0.11f},
                {halfW, H, z + 0.11f});
    }
  }

  // Interior pillars along sides for wide halls/warehouses
  if (r.pillars && W >= 6.0f) {
    int rows = std::max(2, (int)std::round(L / 4.8f));
    float px = halfW - std::min(1.6f, W * 0.22f);
    for (int i = 0; i < rows; ++i) {
      float z = -halfL + ((float)i + 0.5f) * (L / (float)rows);
      for (float sx : {-px, px}) {
        glm::mat4 pm = glm::translate(glm::mat4(1.0f), {sx, 0.0f, z});
        if (mb.version >= 2) { // real height instead of a stretched column
          QueueProp(mb, "pillar", pm, r.seed, {{"height", std::min(H, 8.0f)}});
          continue;
        }
        pm = glm::scale(pm, {1.0f, H / 3.4f, 1.0f});
        AddPropGeometry(mb, "pillar", pm, r.seed + (uint32_t)i);
      }
    }
  }

  // Stairwell stairs + upper landing
  if (r.kind == "stairwell") {
    const float riseH = std::min(H - 0.4f, 3.0f);
    const float runL = std::min(L * 0.55f, 4.2f);
    glm::mat4 sm = glm::translate(glm::mat4(1.0f), {0.0f, 0.0f, -0.4f});
    if (mb.version >= 2) {
      QueueProp(mb, "stairs", sm, r.seed,
                {{"width", std::min(W * 0.45f, 2.2f)},
                 {"rise", riseH},
                 {"run", runL},
                 {"steps", std::max(3, (int)std::lround(riseH / 0.18f))}});
    } else {
      sm = glm::scale(sm, {std::min(W * 0.45f, 2.2f) / 1.6f, riseH / 3.0f,
                           runL / 3.6f});
      AddPropGeometry(mb, "stairs", sm, r.seed);
    }
    // Upper landing platform
    mb.AddBox("floor", {-halfW, riseH - 0.20f, runL * 0.5f - 0.4f},
              {halfW, riseH, halfL});
    result.anchors.emplace_back(
        "upper_landing", glm::vec3(0.0f, riseH, halfL - 0.9f));
  }

  // Ceiling light fixtures
  const int nLights = std::clamp(r.lightCount, 0, 12);
  const bool horrorTone = (r.presetId == "horror_corridor" ||
                           r.atmosphere.postPreset == "cold_horror" ||
                           r.atmosphere.postPreset == "nightmare");
  const glm::vec3 lCol = horrorTone ? glm::vec3(0.84f, 0.92f, 0.86f)
                                    : glm::vec3(1.0f, 0.93f, 0.80f);
  const float lInt = horrorTone ? 1.55f : 2.35f;
  const float lRange = std::max(7.0f, std::min(W, L) * 1.4f);
  for (int i = 0; i < nLights; ++i) {
    float z =
        (nLights == 1)
            ? 0.0f
            : -halfL + ((float)i + 0.5f) * (L / (float)nLights);
    AddCeilingFixture(mb, {0.0f, H, z}, result, i, lCol, lInt, lRange);
  }

  // Auto-placed interior props (respecting central walk lane)
  if (mb.version >= 2) {
    if (r.propDensity > 0.01f && r.kind != "stairwell")
      FurnishInterior(mb, r, W, L, eastOps, westOps);
  } else if (r.propDensity > 0.01f && r.kind != "stairwell") {
    Rng rng(r.seed ^ 0x13579BDFu);
    const std::vector<std::string> palette =
        (r.presetId == "warehouse")
            ? std::vector<std::string>{"crate", "crate", "barrel", "shelf"}
        : (r.presetId == "school_hallway")
            ? std::vector<std::string>{"cabinet", "cabinet", "bench"}
        : (r.presetId == "horror_corridor")
            ? std::vector<std::string>{"cabinet", "crate", "chair"}
            : std::vector<std::string>{"table", "chair", "shelf", "crate",
                                       "cabinet"};

    const int targetCount = std::clamp(
        (int)std::round(r.propDensity * (L * 0.65f)), 0, 18);
    const float walkClearX = std::min(1.15f, W * 0.28f);
    for (int i = 0; i < targetCount; ++i) {
      const float side = (i & 1) ? 1.0f : -1.0f;
      const float px = side * std::max(walkClearX, halfW - 0.72f);
      const float pz =
          -halfL + 1.4f +
          ((float)i + 0.5f) * std::max(0.5f, (L - 2.8f) / (float)targetCount);
      if (std::abs(pz) > halfL - 1.1f)
        continue;
      const std::string &pt =
          palette[(size_t)rng.RangeInt(0, (int)palette.size() - 1)];
      PropPlacement pp;
      pp.type = pt;
      pp.position = {px, 0.0f, pz};
      pp.yaw = (side > 0.0f ? -90.0f : 90.0f) + rng.Range(-10.0f, 10.0f);
      pp.scale = glm::vec3(rng.Range(0.92f, 1.06f));
      AddPropGeometry(mb, pp.type, MakePropTransform(pp),
                      r.seed + (uint32_t)i * 29u);
    }
  }

  // Dust particle volume
  if (r.wear >= 0.20f || horrorTone) {
    ParticleAnchor pa;
    pa.name = "EnvDust";
    pa.preset = "dust";
    pa.position = {0.0f, H * 0.5f, 0.0f};
    pa.emitterSize = {std::max(1.0f, W - 0.8f), std::max(1.0f, H - 0.8f),
                      std::max(1.0f, L - 0.8f)};
    result.particles.push_back(pa);
  }

  result.playerSpawn = {0.0f, 0.0f, std::max(-halfL + 1.2f, halfL - 1.5f)};
  result.anchors.emplace_back("player_spawn", result.playerSpawn);
  result.anchors.emplace_back("center", glm::vec3(0.0f, 0.0f, 0.0f));
  result.anchors.emplace_back("far_end", glm::vec3(0.0f, 0.0f, -halfL + 1.4f));
}

void BuildOutdoor(MeshBuilder &mb, const EnvironmentRecipe &r,
                  BakeResult &result) {
  const float W = std::clamp(r.width, 6.0f, 160.0f);
  const float L = std::clamp(r.length, 6.0f, 160.0f);
  const float halfW = W * 0.5f, halfL = L * 0.5f;
  const float pathHalf = std::clamp(r.pathWidth * 0.5f, 0.8f, halfW * 0.45f);
  const float hillH = (r.kind == "alley" || r.kind == "courtyard")
                          ? 0.0f
                          : std::clamp(r.hillHeight, 0.0f, 14.0f);
  const int res = (r.kind == "alley" || r.kind == "courtyard")
                      ? 8
                      : std::clamp(r.terrainResolution, 8, 96);

  auto pathCenterX = [&](float z) -> float {
    if (r.kind == "alley" || r.kind == "courtyard")
      return 0.0f;
    return std::sin(z * 0.14f + (float)(r.seed % 100) * 0.1f) *
           std::min(3.0f, W * 0.12f);
  };

  auto heightAt = [&](float x, float z) -> float {
    if (hillH <= 0.01f)
      return 0.0f;
    float dPath = std::abs(x - pathCenterX(z));
    float pathMask = SmoothStep((dPath - pathHalf) / std::max(1.8f, pathHalf));
    float spawnMask =
        SmoothStep((glm::length(glm::vec2(x, z - (halfL - 3.0f))) - 2.5f) / 3.0f);
    float n = Fbm2D(x * 0.075f, z * 0.075f, 4, r.seed);
    return (n - 0.38f) * 2.0f * hillH * pathMask * spawnMask;
  };

  // Build terrain grid (CCW upward-facing triangles)
  const float dx = W / (float)res;
  const float dz = L / (float)res;
  const float invGround = 1.0f / mb.TileScale("ground");
  const float invPath = 1.0f / mb.TileScale("path");

  if (mb.version >= 2) {
    // Same ground, but the grid follows the edges of the path instead of
    // stepping around it, the hills are shaded smoothly and only real cliffs
    // are bare rock.
    const auto columnX = [&](int gx, float z) {
      const float x = -halfW + (float)gx * dx;
      if (r.kind == "alley" || gx == 0 || gx == res)
        return x;
      for (const float edge : {pathCenterX(z) - pathHalf, pathCenterX(z) + pathHalf})
        if (std::abs(x - edge) <= dx * 0.5f)
          return edge;
      return x;
    };
    const auto normalAt = [&](const glm::vec3 &p) {
      const float e = 0.25f;
      return glm::normalize(glm::vec3(heightAt(p.x - e, p.z) - heightAt(p.x + e, p.z), 2.0f * e,
                                      heightAt(p.x, p.z - e) - heightAt(p.x, p.z + e)));
    };
    for (int gz = 0; gz < res; ++gz)
      for (int gx = 0; gx < res; ++gx) {
        const float z0 = -halfL + (float)gz * dz, z1 = z0 + dz;
        glm::vec3 p[4] = {{columnX(gx, z0), 0, z0}, {columnX(gx, z1), 0, z1},
                          {columnX(gx + 1, z1), 0, z1}, {columnX(gx + 1, z0), 0, z0}};
        glm::vec3 n[4];
        glm::vec3 mid(0.0f);
        float lo = 1e9f, hi = -1e9f;
        for (int k = 0; k < 4; ++k) {
          p[k].y = heightAt(p[k].x, p[k].z);
          n[k] = normalAt(p[k]);
          mid += p[k] * 0.25f;
          lo = std::min(lo, p[k].y);
          hi = std::max(hi, p[k].y);
        }
        const bool onPath = std::abs(mid.x - pathCenterX(mid.z)) <= pathHalf;
        const std::string slot = r.kind == "alley" ? "floor"
                                 : onPath          ? "path"
                                 : (hi - lo) / std::min(dx, dz) > 2.2f ? "rock" : "ground";
        const float inv = slot == "path" ? invPath : invGround;
        glm::vec2 uv[4];
        for (int k = 0; k < 4; ++k)
          uv[k] = glm::vec2(p[k].x, p[k].z) * inv;
        const glm::vec3 first[3] = {n[0], n[1], n[2]}, second[3] = {n[0], n[2], n[3]};
        mb.AddTriangle(slot, p[0], p[1], p[2], uv[0], uv[1], uv[2], first);
        mb.AddTriangle(slot, p[0], p[2], p[3], uv[0], uv[2], uv[3], second);
      }
  }

  for (int gz = 0; mb.version < 2 && gz < res; ++gz) {
    for (int gx = 0; gx < res; ++gx) {
      float x0 = -halfW + (float)gx * dx, x1 = x0 + dx;
      float z0 = -halfL + (float)gz * dz, z1 = z0 + dz;
      glm::vec3 p00(x0, heightAt(x0, z0), z0);
      glm::vec3 p10(x1, heightAt(x1, z0), z0);
      glm::vec3 p01(x0, heightAt(x0, z1), z1);
      glm::vec3 p11(x1, heightAt(x1, z1), z1);

      float cx = 0.5f * (x0 + x1), cz = 0.5f * (z0 + z1);
      bool onPath = std::abs(cx - pathCenterX(cz)) <= pathHalf;
      float slope =
          std::max(std::abs(p10.y - p00.y) / dx, std::abs(p01.y - p00.y) / dz);
      const std::string slot = (r.kind == "alley")
                                   ? "floor"
                                   : (onPath ? "path"
                                             : (slope > 0.62f ? "rock" : "ground"));
      const float inv = (slot == "path") ? invPath : invGround;
      glm::vec2 uv00(x0 * inv, z0 * inv);
      glm::vec2 uv10(x1 * inv, z0 * inv);
      glm::vec2 uv01(x0 * inv, z1 * inv);
      glm::vec2 uv11(x1 * inv, z1 * inv);

      // CCW viewed from +Y: (x0,z0) -> (x0,z1) -> (x1,z1) and (x0,z0) -> (x1,z1) -> (x1,z0)
      mb.AddTriangle(slot, p00, p01, p11, uv00, uv01, uv11);
      mb.AddTriangle(slot, p00, p11, p10, uv00, uv11, uv10);
    }
  }

  Rng rng(r.seed ^ 0xCAFEBABEu);

  if (r.kind == "alley") {
    const float H = std::clamp(r.height, 4.0f, 16.0f);
    const float T = 0.45f;
    // Sidewalks + tall brick/concrete facades on left and right
    mb.AddBox("prop_stone", {-halfW, 0.0f, -halfL},
              {-halfW + 1.1f, 0.14f, halfL});
    mb.AddBox("prop_stone", {halfW - 1.1f, 0.0f, -halfL},
              {halfW, 0.14f, halfL});
    std::vector<OpeningSpec> sideWins;
    int bays = std::max(2, (int)(L / 4.5f));
    for (int i = 0; i < bays; ++i) {
      float off = -halfL + ((float)i + 0.5f) * (L / (float)bays);
      sideWins.push_back({"east", "window", off, 1.3f, 1.5f, 2.8f});
    }
    AddWallWithOpenings(mb, "wall", "trim", {halfW + T * 0.5f, 0.0f, 0.0f},
                        {0, 0, 1}, {-1, 0, 0}, L, H, T, false, sideWins);
    AddWallWithOpenings(mb, "wall", "trim", {-halfW - T * 0.5f, 0.0f, 0.0f},
                        {0, 0, 1}, {1, 0, 0}, L, H, T, false, sideWins);

    // Streetlamps & alley props
    int lamps = std::clamp(r.lightCount, 1, 8);
    for (int i = 0; i < lamps; ++i) {
      float z = -halfL + ((float)i + 0.5f) * (L / (float)lamps);
      float side = (i & 1) ? 1.0f : -1.0f;
      PropPlacement lp;
      lp.type = "lamp_post";
      lp.position = {side * (halfW - 0.65f), 0.14f, z};
      lp.yaw = side > 0 ? 180.0f : 0.0f;
      AddPropGeometry(mb, lp.type, MakePropTransform(lp), r.seed + (uint32_t)i);

      LightAnchor la;
      la.name = "StreetLight_" + std::to_string(i + 1);
      la.lightType = "point";
      la.position = lp.position + glm::vec3(-side * 0.55f, 3.0f, 0.0f);
      la.color = {1.0f, 0.82f, 0.54f};
      la.intensity = 2.6f;
      la.range = 13.0f;
      result.lights.push_back(la);
      result.anchors.emplace_back("light_" + std::to_string(i + 1), la.position);
    }

    int clutter = std::clamp((int)std::round(r.propDensity * 10.0f), 0, 16);
    for (int i = 0; i < clutter; ++i) {
      float side = (i & 1) ? 1.0f : -1.0f;
      PropPlacement p;
      p.type = (i % 3 == 0) ? "barrel" : "crate";
      p.position = {side * (halfW - 0.65f), 0.14f,
                    rng.Range(-halfL + 1.5f, halfL - 1.5f)};
      p.yaw = rng.Range(0.0f, 360.0f);
      p.scale = glm::vec3(rng.Range(0.85f, 1.15f));
      AddPropGeometry(mb, p.type, MakePropTransform(p),
                      r.seed + 200u + (uint32_t)i);
    }
  } else if (r.kind == "courtyard") {
    const float H = std::clamp(r.height, 2.2f, 6.0f);
    const float T = 0.42f;
    AddWallWithOpenings(mb, "wall", "trim", {0, 0, -halfL - T * 0.5f},
                        {1, 0, 0}, {0, 0, 1}, W + T * 2.0f, H, T, false,
                        {{"north", "archway", 0.0f, 2.6f, std::min(2.6f, H - 0.3f),
                          0.0f}});
    AddWallWithOpenings(mb, "wall", "trim", {0, 0, halfL + T * 0.5f},
                        {1, 0, 0}, {0, 0, -1}, W + T * 2.0f, H, T, false,
                        {{"south", "archway", 0.0f, 2.6f, std::min(2.6f, H - 0.3f),
                          0.0f}});
    AddWallWithOpenings(mb, "wall", "trim", {halfW + T * 0.5f, 0, 0},
                        {0, 0, 1}, {-1, 0, 0}, L, H, T, false, {});
    AddWallWithOpenings(mb, "wall", "trim", {-halfW - T * 0.5f, 0, 0},
                        {0, 0, 1}, {1, 0, 0}, L, H, T, false, {});
    // Corner trees & benches + 4 corner lamp posts
    for (int i = 0; i < 4; ++i) {
      float sx = (i & 1) ? 1.0f : -1.0f;
      float sz = (i & 2) ? 1.0f : -1.0f;
      PropPlacement tr;
      tr.type = "tree";
      tr.position = {sx * (halfW - 2.6f), 0.0f, sz * (halfL - 2.6f)};
      tr.yaw = rng.Range(0.0f, 360.0f);
      AddPropGeometry(mb, "tree", MakePropTransform(tr), r.seed + (uint32_t)i);

      if (i < std::clamp(r.lightCount, 0, 4)) {
        PropPlacement lp;
        lp.type = "lamp_post";
        lp.position = {sx * (pathHalf + 1.2f), 0.0f, sz * (halfL * 0.45f)};
        lp.yaw = sx > 0 ? 180.0f : 0.0f;
        AddPropGeometry(mb, "lamp_post", MakePropTransform(lp),
                        r.seed + 50u + (uint32_t)i);
        LightAnchor la;
        la.name = "CourtyardLight_" + std::to_string(i + 1);
        la.lightType = "point";
        la.position = lp.position + glm::vec3(-sx * 0.55f, 3.0f, 0.0f);
        la.color = {1.0f, 0.88f, 0.65f};
        la.intensity = 2.4f;
        la.range = 14.0f;
        result.lights.push_back(la);
      }
    }
    PropPlacement b1{"bench", {-(pathHalf + 1.3f), 0.0f, 0.0f}, 90.0f, {1, 1, 1}, ""};
    PropPlacement b2{"bench", {pathHalf + 1.3f, 0.0f, 0.0f}, -90.0f, {1, 1, 1}, ""};
    AddPropGeometry(mb, "bench", MakePropTransform(b1), r.seed + 81u);
    AddPropGeometry(mb, "bench", MakePropTransform(b2), r.seed + 82u);
  } else {
    // Terrain / Forest scatter: trees, rocks, optional trail lamps
    const float area = W * L;
    const float mult = (r.kind == "forest") ? 1.0f : 0.35f;
    const int treeCount = std::clamp(
        (int)std::round(r.propDensity * mult * (area / 28.0f)), 0, 48);
    const int rockCount = std::clamp(
        (int)std::round(r.propDensity * (area / 45.0f)), 0, 32);

    for (int i = 0; i < treeCount; ++i) {
      float x = rng.Range(-halfW + 1.5f, halfW - 1.5f);
      float z = rng.Range(-halfL + 1.5f, halfL - 1.5f);
      if (std::abs(x - pathCenterX(z)) < pathHalf + 1.4f)
        continue;
      PropPlacement tr;
      tr.type = "tree";
      tr.position = {x, heightAt(x, z) - 0.1f, z};
      tr.yaw = rng.Range(0.0f, 360.0f);
      tr.scale = glm::vec3(rng.Range(0.8f, 1.35f));
      AddPropGeometry(mb, "tree", MakePropTransform(tr),
                      r.seed + 1000u + (uint32_t)i * 37u);
    }
    for (int i = 0; i < rockCount; ++i) {
      float x = rng.Range(-halfW + 1.0f, halfW - 1.0f);
      float z = rng.Range(-halfL + 1.0f, halfL - 1.0f);
      if (std::abs(x - pathCenterX(z)) < pathHalf + 0.7f)
        continue;
      PropPlacement rk;
      rk.type = "rock";
      rk.position = {x, heightAt(x, z) - 0.08f, z};
      rk.yaw = rng.Range(0.0f, 360.0f);
      rk.scale = glm::vec3(rng.Range(0.65f, 1.6f));
      AddPropGeometry(mb, "rock", MakePropTransform(rk),
                      r.seed + 2000u + (uint32_t)i * 53u);
    }

    int lamps = std::clamp(r.lightCount, 0, 6);
    for (int i = 0; i < lamps; ++i) {
      float z = -halfL + ((float)i + 0.5f) * (L / (float)lamps);
      float side = (i & 1) ? 1.0f : -1.0f;
      float x = pathCenterX(z) + side * (pathHalf + 0.65f);
      PropPlacement lp;
      lp.type = "lamp_post";
      lp.position = {x, heightAt(x, z), z};
      lp.yaw = side > 0 ? 180.0f : 0.0f;
      AddPropGeometry(mb, "lamp_post", MakePropTransform(lp),
                      r.seed + 3000u + (uint32_t)i);
      LightAnchor la;
      la.name = "TrailLight_" + std::to_string(i + 1);
      la.lightType = "point";
      la.position = lp.position + glm::vec3(-side * 0.55f, 3.0f, 0.0f);
      la.color = {1.0f, 0.85f, 0.60f};
      la.intensity = 2.4f;
      la.range = 15.0f;
      result.lights.push_back(la);
      result.anchors.emplace_back("light_" + std::to_string(i + 1), la.position);
    }

    if (r.kind == "forest" || r.atmosphere.heightFog) {
      ParticleAnchor pa;
      pa.name = "EnvMist";
      pa.preset = "mist";
      pa.position = {0.0f, 1.1f, 0.0f};
      pa.emitterSize = {std::min(W, 24.0f), 1.8f, std::min(L, 24.0f)};
      result.particles.push_back(pa);
    }
  }

  float spawnZ = halfL - std::min(2.5f, L * 0.15f);
  float spawnX = pathCenterX(spawnZ);
  result.playerSpawn = {spawnX, heightAt(spawnX, spawnZ), spawnZ};
  result.anchors.emplace_back("player_spawn", result.playerSpawn);
  result.anchors.emplace_back("center",
                              glm::vec3(pathCenterX(0.0f),
                                        heightAt(pathCenterX(0.0f), 0.0f),
                                        0.0f));
  float endZ = -halfL + std::min(2.5f, L * 0.15f);
  float endX = pathCenterX(endZ);
  result.anchors.emplace_back("far_end",
                              glm::vec3(endX, heightAt(endX, endZ), endZ));
}

// ---- glTF 2.0 + .bin + .png Writer ------------------------------------------

bool WriteGltfPackage(const MeshBuilder &mb, const EnvironmentRecipe &recipe,
                      const fs::path &dir, const std::string &stem,
                      BakeResult &out, std::string &error) {
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    error = "Failed to create output directory: " + dir.string();
    return false;
  }

  // Write textures & build binary buffer
  std::vector<uint8_t> bin;
  auto appendBytes = [&](const void *data, size_t bytes) -> size_t {
    while (bin.size() % 4 != 0)
      bin.push_back(0);
    const size_t offset = bin.size();
    bin.resize(offset + bytes);
    if (bytes > 0)
      std::memcpy(bin.data() + offset, data, bytes);
    return offset;
  };

  json bufferViews = json::array();
  json accessors = json::array();
  json images = json::array();
  json textures = json::array();
  json materials = json::array();
  json primitives = json::array();

  glm::vec3 boundsMin(std::numeric_limits<float>::max());
  glm::vec3 boundsMax(std::numeric_limits<float>::lowest());
  size_t totalVerts = 0, totalTris = 0;

  for (size_t s = 0; s < mb.submeshes.size(); ++s) {
    const SubMesh &sm = mb.submeshes[s];
    if (sm.vertices.empty() || sm.indices.empty())
      continue;

    const int matIdx = (int)materials.size();
    const std::string texFile = stem + "_" + sm.slotName + ".png";
    const fs::path texPath = dir / texFile;

    const ImageRGB tex = SynthesizeMaterialTexture(
        sm.material, recipe.seed + (uint32_t)s * 997u);
    if (!stbi_write_png(texPath.string().c_str(), tex.width, tex.height, 3,
                        tex.pixels.data(), tex.width * 3)) {
      error = "Failed to write procedural texture: " + texPath.string();
      return false;
    }
    out.texturePaths.push_back(texPath.string());

    const int imgIdx = (int)images.size();
    images.push_back({{"uri", texFile}});
    const int texIdx = (int)textures.size();
    textures.push_back({{"sampler", 0}, {"source", imgIdx}});
    materials.push_back({
        {"name", sm.slotName},
        {"doubleSided", false},
        {"pbrMetallicRoughness",
         {
             {"baseColorTexture", {{"index", texIdx}}},
             {"baseColorFactor", {1.0, 1.0, 1.0, 1.0}},
             {"metallicFactor", MaterialMetallic(sm.material.type)},
             {"roughnessFactor", MaterialRoughness(sm.material.type)},
         }},
    });

    std::vector<float> posBuf, normBuf, uvBuf;
    posBuf.reserve(sm.vertices.size() * 3);
    normBuf.reserve(sm.vertices.size() * 3);
    uvBuf.reserve(sm.vertices.size() * 2);

    glm::vec3 subMin(std::numeric_limits<float>::max());
    glm::vec3 subMax(std::numeric_limits<float>::lowest());
    for (const auto &v : sm.vertices) {
      subMin = glm::min(subMin, v.pos);
      subMax = glm::max(subMax, v.pos);
      posBuf.push_back(v.pos.x);
      posBuf.push_back(v.pos.y);
      posBuf.push_back(v.pos.z);
      normBuf.push_back(v.normal.x);
      normBuf.push_back(v.normal.y);
      normBuf.push_back(v.normal.z);
      uvBuf.push_back(v.uv.x);
      uvBuf.push_back(v.uv.y);
    }
    boundsMin = glm::min(boundsMin, subMin);
    boundsMax = glm::max(boundsMax, subMax);

    auto addView = [&](const void *data, size_t bytes, int target) -> int {
      size_t off = appendBytes(data, bytes);
      int idx = (int)bufferViews.size();
      bufferViews.push_back({{"buffer", 0},
                             {"byteOffset", off},
                             {"byteLength", bytes},
                             {"target", target}});
      return idx;
    };

    const int posBv =
        addView(posBuf.data(), posBuf.size() * sizeof(float), 34962);
    const int normBv =
        addView(normBuf.data(), normBuf.size() * sizeof(float), 34962);
    const int uvBv = addView(uvBuf.data(), uvBuf.size() * sizeof(float), 34962);
    const int idxBv = addView(sm.indices.data(),
                              sm.indices.size() * sizeof(uint32_t), 34963);

    const int posAcc = (int)accessors.size();
    accessors.push_back({{"bufferView", posBv},
                         {"componentType", 5126},
                         {"count", sm.vertices.size()},
                         {"type", "VEC3"},
                         {"min", {subMin.x, subMin.y, subMin.z}},
                         {"max", {subMax.x, subMax.y, subMax.z}}});
    const int normAcc = (int)accessors.size();
    accessors.push_back({{"bufferView", normBv},
                         {"componentType", 5126},
                         {"count", sm.vertices.size()},
                         {"type", "VEC3"}});
    const int uvAcc = (int)accessors.size();
    accessors.push_back({{"bufferView", uvBv},
                         {"componentType", 5126},
                         {"count", sm.vertices.size()},
                         {"type", "VEC2"}});
    const int idxAcc = (int)accessors.size();
    accessors.push_back({{"bufferView", idxBv},
                         {"componentType", 5125},
                         {"count", sm.indices.size()},
                         {"type", "SCALAR"}});

    primitives.push_back({
        {"attributes",
         {{"POSITION", posAcc}, {"NORMAL", normAcc}, {"TEXCOORD_0", uvAcc}}},
        {"indices", idxAcc},
        {"material", matIdx},
    });

    totalVerts += sm.vertices.size();
    totalTris += sm.indices.size() / 3;
  }

  if (primitives.empty()) {
    error = "Generated environment produced no triangles";
    return false;
  }

  const std::string binFile = stem + ".bin";
  const fs::path binPath = dir / binFile;
  {
    std::ofstream bf(binPath, std::ios::binary | std::ios::trunc);
    if (!bf) {
      error = "Failed to open binary buffer for writing: " + binPath.string();
      return false;
    }
    bf.write(reinterpret_cast<const char *>(bin.data()),
             (std::streamsize)bin.size());
    if (!bf) {
      error = "Failed to write binary buffer: " + binPath.string();
      return false;
    }
  }

  const json gltf = {
      {"asset",
       {{"version", "2.0"}, {"generator", "IlmeeeEngine EnvironmentGenerator"}}},
      {"scene", 0},
      {"scenes", {{{"nodes", {0}}}}},
      {"nodes", {{{"mesh", 0}, {"name", recipe.name}}}},
      {"meshes", {{{"name", recipe.name}, {"primitives", primitives}}}},
      {"samplers",
       {{{"magFilter", 9729},
         {"minFilter", 9987},
         {"wrapS", 10497},
         {"wrapT", 10497}}}},
      {"images", images},
      {"textures", textures},
      {"materials", materials},
      {"buffers", {{{"uri", binFile}, {"byteLength", bin.size()}}}},
      {"bufferViews", bufferViews},
      {"accessors", accessors},
  };

  const fs::path gltfPath = dir / (stem + ".gltf");
  {
    std::ofstream gf(gltfPath, std::ios::trunc);
    if (!gf) {
      error = "Failed to open glTF file for writing: " + gltfPath.string();
      return false;
    }
    gf << gltf.dump(2) << '\n';
    if (!gf) {
      error = "Failed to write glTF file: " + gltfPath.string();
      return false;
    }
  }

  const fs::path recipePath = dir / (stem + std::string(kRecipeSuffix));
  if (!SaveEnvironmentRecipe(recipePath.string(), recipe, error))
    return false;

  out.gltfPath = gltfPath.string();
  out.binPath = binPath.string();
  out.recipePath = recipePath.string();
  out.boundsMin = boundsMin;
  out.boundsMax = boundsMax;
  out.vertexCount = totalVerts;
  out.triangleCount = totalTris;
  out.materialCount = materials.size();
  return true;
}

// ---- Version 2 baking -------------------------------------------------------

detail::Surface SurfaceOf(const std::string &slot, const MaterialSpec &m,
                          uint32_t seed) {
  detail::Surface s;
  if (slot == "lamp") {
    s.mat = detail::Mat::Glow;
    s.color = {1.0f, 0.95f, 0.84f};
    return s;
  }
  detail::ParseMaterial(m.type, s.mat);
  s.color = detail::DefaultColor(s.mat);
  detail::ParseColor(m.color, s.color);
  detail::ParseColor(m.accentColor, s.accent);
  s.scale = std::clamp(m.tileScale / 2.2f, 0.5f, 2.0f);
  s.seed = seed;
  return s;
}

bool BakeVersion2(MeshBuilder &mb, const EnvironmentRecipe &r,
                  const std::string &dir, const std::string &stem,
                  const BakeOptions &options, BakeResult &out,
                  std::string &error) {
  std::vector<detail::PackagePrimitive> list;
  const int cap = options.maxTextureSize > 0 ? options.maxTextureSize : 2048;
  for (size_t i = 0; i < mb.submeshes.size(); ++i) {
    const SubMesh &sm = mb.submeshes[i];
    if (sm.indices.empty())
      continue;
    detail::PackagePrimitive p;
    p.name = sm.slotName;
    for (const Vertex &v : sm.vertices)
      p.verts.push_back({v.pos, v.normal, v.uv});
    p.tris = sm.indices;
    const float patch = MeshBuilder::PatchSize(sm.slotName);
    const bool big = patch > 2.0f, wall = sm.slotName == "wall" && mb.wallSpan > 0.0f;
    const int px = std::min(cap, sm.slotName == "lamp" ? 64 : big ? 1024 : 512);
    p.maps = detail::BakeTileable(
        SurfaceOf(sm.slotName, sm.material, r.seed + (uint32_t)i * 997u),
        sm.material.wear, {patch, wall ? mb.wallSpan : patch}, {px, px}, wall);
    list.push_back(std::move(p));
  }

  // Dirt along the foot of indoor walls.
  const bool indoor = r.kind != "prop" && r.kind != "terrain" && r.kind != "forest" &&
                      r.kind != "alley" && r.kind != "courtyard";
  if (indoor && r.wear > 0.12f && !mb.wallFeet.empty()) {
    detail::PackagePrimitive p;
    p.name = "foot_dirt";
    p.alphaCutoff = 0.5f;
    const float reach = 0.16f + 0.30f * r.wear, length = 2.4f;
    for (const auto &f : mb.wallFeet) {
      const uint32_t base = (uint32_t)p.verts.size();
      const glm::vec3 up(0, 1, 0), lift(0, 0.003f, 0);
      const float u = glm::length(f.to - f.from) / length, u0 = f.from.x * 0.37f + f.from.z * 0.41f;
      p.verts.push_back({f.from + lift, up, {u0, 0.995f}});
      p.verts.push_back({f.to + lift, up, {u0 + u, 0.995f}});
      p.verts.push_back({f.to + f.inward * reach + lift, up, {u0 + u, 0.005f}});
      p.verts.push_back({f.from + f.inward * reach + lift, up, {u0, 0.005f}});
      const bool flip = glm::cross(f.to - f.from, f.inward).y < 0.0f;
      for (const uint32_t k : flip ? std::array<uint32_t, 6>{0, 2, 1, 0, 3, 2} : std::array<uint32_t, 6>{0, 1, 2, 0, 2, 3})
        p.tris.push_back(base + k);
    }
    p.maps.albedo = detail::BakeDirtStrip(r.wear, {length, reach}, {std::min(cap, 1024), std::min(cap, 256)}, r.seed + 77u);
    list.push_back(std::move(p));
  }

  // Every variation is baked once and copied to all its places.
  std::map<std::string, std::vector<const MeshBuilder::QueuedProp *>> groups;
  for (const auto &q : mb.props)
    groups[q.type + "|" + std::to_string(q.seed) + "|" + std::to_string(q.wear) + "|" + PropSpecToJson(q.spec).dump()].push_back(&q);
  std::map<std::string, int> numbers;
  for (const auto &[key, members] : groups) {
    const MeshBuilder::QueuedProp &q = *members.front();
    std::vector<detail::PackagePrimitive> baked;
    detail::PropQuality quality;
    quality.textureSize = q.spec.textureSize;
    quality.maxTexture = std::min(cap, q.spec.textureSize > 0 ? 2048 : 1024);
    quality.lod = q.lod;
    if (!detail::BakePropPrimitives(q.type, q.spec, q.seed, q.wear, options.projectRoot, quality, baked, error))
      return false;
    const std::string name = q.type + "_" + std::to_string(++numbers[q.type]);
    for (detail::PackagePrimitive &p : baked) {
      detail::PackagePrimitive all;
      all.name = p.name.empty() ? name : name + "_" + p.name;
      all.maps = std::move(p.maps);
      all.sourceTexture = p.sourceTexture;
      all.color = p.color;
      all.alphaCutoff = p.alphaCutoff;
      for (const auto *m : members) {
        const uint32_t base = (uint32_t)all.verts.size();
        const glm::mat3 n = glm::transpose(glm::inverse(glm::mat3(m->xform)));
        const bool mirrored = glm::determinant(glm::mat3(m->xform)) < 0.0f;
        for (const detail::BakedVertex &v : p.verts)
          all.verts.push_back({glm::vec3(m->xform * glm::vec4(v.pos, 1.0f)), glm::normalize(n * v.normal), v.uv});
        for (size_t t = 0; t + 2 < p.tris.size(); t += 3) {
          all.tris.push_back(base + p.tris[t]);
          all.tris.push_back(base + p.tris[t + (mirrored ? 2 : 1)]);
          all.tris.push_back(base + p.tris[t + (mirrored ? 1 : 2)]);
        }
      }
      list.push_back(std::move(all));
    }
  }
  return detail::WritePackage(dir, stem, r.name, list, out, error);
}

// ---- JSON Helpers -----------------------------------------------------------

json Vec3ToJson(const glm::vec3 &v) { return json::array({v.x, v.y, v.z}); }

bool JsonToVec3(const json &j, glm::vec3 &out) {
  if (!j.is_array() || j.size() != 3)
    return false;
  for (int i = 0; i < 3; ++i) {
    if (!j[i].is_number())
      return false;
    out[i] = j[i].get<float>();
  }
  return true;
}

bool ContainsString(const std::vector<std::string> &list,
                    const std::string &v) {
  return std::find(list.begin(), list.end(), v) != list.end();
}

} // namespace

// ---- Public Catalog ---------------------------------------------------------

const std::vector<std::string> &SupportedKinds() {
  static const std::vector<std::string> k = {
      "room",    "corridor", "hall",  "stairwell", "l_corridor",
      "terrain", "forest",   "alley", "courtyard", "prop"};
  return k;
}

const std::vector<std::string> &SupportedMaterialTypes() {
  static const std::vector<std::string> k = {
      "concrete", "plaster", "brick", "wood_plank", "tile",
      "metal_rust", "asphalt", "grass", "dirt", "rock",
      "bark", "foliage", "fabric"};
  return k;
}

const std::vector<std::string> &SupportedPropTypes() {
  static const std::vector<std::string> k = [] {
    std::vector<std::string> out;
    for (const PropTypeInfo &t : PropTypes())
      out.push_back(t.type);
    return out;
  }();
  return k;
}

static const std::vector<std::string> &PropTypesOf(int version) {
  static const std::vector<std::string> first = {
      "table",   "chair", "crate",  "barrel",   "shelf",     "door",
      "lamp_post", "pillar", "stairs", "tree",    "rock",      "fence",
      "cabinet", "bench", "tombstone", "archway"};
  return version >= 2 ? SupportedPropTypes() : first;
}

const std::vector<EnvironmentPreset> &BuiltinPresets() {
  static const std::vector<EnvironmentPreset> presets = [] {
    std::vector<EnvironmentPreset> list;

    // 1. horror_corridor
    {
      EnvironmentPreset p;
      p.id = "horror_corridor";
      p.label = "Horror Corridor";
      p.category = "interior";
      p.description =
          "Dim weathered concrete corridor with doorways, ceiling beams, "
          "flickering green-tinted lights, floating dust and cold horror fog.";
      auto &r = p.recipe;
      r.presetId = p.id;
      r.name = "HorrorCorridor";
      r.kind = "corridor";
      r.seed = 404;
      r.width = 3.4f;
      r.length = 18.0f;
      r.height = 3.2f;
      r.beams = true;
      r.baseboards = true;
      r.lightCount = 4;
      r.propDensity = 0.45f;
      r.wear = 0.72f;
      r.materials["floor"] = {"tile", "#464a47", "#1e211f", 1.8f, 0.75f};
      r.materials["wall"] = {"concrete", "#555956", "#2a2d2b", 2.4f, 0.78f};
      r.materials["ceiling"] = {"concrete", "#3b3e3d", "", 2.4f, 0.75f};
      r.materials["trim"] = {"metal_rust", "#3a3d3b", "#4f2a16", 1.4f, 0.72f};
      r.atmosphere.valid = true;
      r.atmosphere.background = {0.03f, 0.04f, 0.05f};
      r.atmosphere.sunIntensity = 0.12f;
      r.atmosphere.fogEnabled = true;
      r.atmosphere.fogMode = "exp2";
      r.atmosphere.fogColor = {0.04f, 0.06f, 0.06f};
      r.atmosphere.fogDensity = 0.085f;
      r.atmosphere.postPreset = "cold_horror";
      list.push_back(std::move(p));
    }

    // 2. abandoned_room
    {
      EnvironmentPreset p;
      p.id = "abandoned_room";
      p.label = "Abandoned Room";
      p.category = "interior";
      p.description =
          "Weathered interior room with peeling plaster walls, old wooden "
          "floor, window + doorway cutouts and scattered furniture.";
      auto &r = p.recipe;
      r.presetId = p.id;
      r.name = "AbandonedRoom";
      r.kind = "room";
      r.seed = 777;
      r.width = 7.5f;
      r.length = 8.5f;
      r.height = 3.3f;
      r.beams = true;
      r.baseboards = true;
      r.lightCount = 2;
      r.propDensity = 0.65f;
      r.wear = 0.68f;
      r.materials["floor"] = {"wood_plank", "#463121", "#23170e", 2.0f, 0.70f};
      r.materials["wall"] = {"plaster", "#6c675b", "#3a352e", 2.4f, 0.72f};
      r.materials["ceiling"] = {"plaster", "#56534b", "#2f2c27", 2.4f, 0.65f};
      r.materials["trim"] = {"wood_plank", "#352418", "", 1.5f, 0.65f};
      r.atmosphere.valid = true;
      r.atmosphere.background = {0.05f, 0.06f, 0.09f};
      r.atmosphere.sunDirection = {-0.7f, -0.45f, -0.35f};
      r.atmosphere.sunColor = {0.65f, 0.76f, 0.96f};
      r.atmosphere.sunIntensity = 0.35f;
      r.atmosphere.fogEnabled = true;
      r.atmosphere.fogColor = {0.06f, 0.07f, 0.09f};
      r.atmosphere.fogDensity = 0.05f;
      r.atmosphere.postPreset = "cold_horror";
      list.push_back(std::move(p));
    }

    // 3. school_hallway
    {
      EnvironmentPreset p;
      p.id = "school_hallway";
      p.label = "School Hallway";
      p.category = "interior";
      p.description =
          "Bright-or-dusk tiled school corridor with classroom doorways, "
          "window bays along one wall and lockers.";
      auto &r = p.recipe;
      r.presetId = p.id;
      r.name = "SchoolHallway";
      r.kind = "corridor";
      r.seed = 2027;
      r.width = 4.2f;
      r.length = 20.0f;
      r.height = 3.4f;
      r.beams = true;
      r.baseboards = true;
      r.lightCount = 4;
      r.propDensity = 0.55f;
      r.wear = 0.22f;
      r.materials["floor"] = {"tile", "#84827a", "#58564f", 1.8f, 0.22f};
      r.materials["wall"] = {"plaster", "#c6c0b2", "#8e887a", 2.5f, 0.22f};
      r.materials["ceiling"] = {"tile", "#b8b6ae", "", 2.0f, 0.18f};
      r.materials["trim"] = {"wood_plank", "#65472f", "", 1.5f, 0.20f};
      r.useDefaultOpenings = false;
      r.openings = {
          {"north", "doorway", 0.0f, 1.8f, 2.35f, 0.0f},
          {"south", "doorway", 0.0f, 1.8f, 2.35f, 0.0f},
          {"east", "doorway", -5.0f, 1.2f, 2.25f, 0.0f},
          {"east", "doorway", 4.5f, 1.2f, 2.25f, 0.0f},
          {"west", "window", -6.0f, 2.2f, 1.45f, 0.95f},
          {"west", "window", 0.0f, 2.2f, 1.45f, 0.95f},
          {"west", "window", 6.0f, 2.2f, 1.45f, 0.95f},
      };
      r.atmosphere.valid = true;
      r.atmosphere.background = {0.72f, 0.48f, 0.34f};
      r.atmosphere.sunDirection = {0.75f, -0.35f, -0.25f};
      r.atmosphere.sunColor = {1.0f, 0.72f, 0.48f};
      r.atmosphere.sunIntensity = 1.15f;
      r.atmosphere.fogEnabled = true;
      r.atmosphere.fogColor = {0.42f, 0.30f, 0.24f};
      r.atmosphere.fogDensity = 0.022f;
      r.atmosphere.postPreset = "none";
      list.push_back(std::move(p));
    }

    // 4. warehouse
    {
      EnvironmentPreset p;
      p.id = "warehouse";
      p.label = "Industrial Warehouse";
      p.category = "interior";
      p.description =
          "Large concrete warehouse with pillars, overhead beams, racks, "
          "crates and barrels.";
      auto &r = p.recipe;
      r.presetId = p.id;
      r.name = "Warehouse";
      r.kind = "hall";
      r.seed = 909;
      r.width = 14.0f;
      r.length = 18.0f;
      r.height = 5.4f;
      r.beams = true;
      r.pillars = true;
      r.baseboards = false;
      r.lightCount = 4;
      r.propDensity = 0.65f;
      r.wear = 0.45f;
      r.materials["floor"] = {"concrete", "#4c4e50", "", 3.0f, 0.45f};
      r.materials["wall"] = {"brick", "#5c3b30", "#76726a", 2.4f, 0.45f};
      r.materials["ceiling"] = {"metal_rust", "#3b3f44", "#593018", 3.0f, 0.48f};
      r.materials["trim"] = {"metal_rust", "#34393f", "", 2.0f, 0.45f};
      r.atmosphere.valid = true;
      r.atmosphere.background = {0.09f, 0.10f, 0.12f};
      r.atmosphere.sunIntensity = 0.45f;
      r.atmosphere.fogEnabled = true;
      r.atmosphere.fogColor = {0.10f, 0.11f, 0.13f};
      r.atmosphere.fogDensity = 0.032f;
      r.atmosphere.postPreset = "none";
      list.push_back(std::move(p));
    }

    // 5. dark_forest
    {
      EnvironmentPreset p;
      p.id = "dark_forest";
      p.label = "Dark Forest";
      p.category = "outdoor";
      p.description =
          "Moonlit rolling terrain with a carved walking trail, scattered "
          "trees, boulders, trail lamps and low ground mist.";
      auto &r = p.recipe;
      r.presetId = p.id;
      r.name = "DarkForest";
      r.kind = "forest";
      r.seed = 666;
      r.width = 36.0f;
      r.length = 40.0f;
      r.hillHeight = 2.8f;
      r.pathWidth = 3.0f;
      r.terrainResolution = 36;
      r.lightCount = 3;
      r.propDensity = 0.65f;
      r.wear = 0.40f;
      r.materials["ground"] = {"grass", "#1e3019", "#283c1f", 4.0f, 0.35f};
      r.materials["path"] = {"dirt", "#3a2d21", "#251c14", 2.8f, 0.40f};
      r.materials["bark"] = {"bark", "#292018", "#17110c", 1.5f, 0.45f};
      r.materials["foliage"] = {"foliage", "#142615", "#243b22", 2.0f, 0.30f};
      r.atmosphere.valid = true;
      r.atmosphere.background = {0.04f, 0.06f, 0.10f};
      r.atmosphere.sunDirection = {-0.35f, -0.70f, -0.55f};
      r.atmosphere.sunColor = {0.62f, 0.74f, 0.96f};
      r.atmosphere.sunIntensity = 0.42f;
      r.atmosphere.fogEnabled = true;
      r.atmosphere.fogMode = "exp2";
      r.atmosphere.fogColor = {0.05f, 0.07f, 0.10f};
      r.atmosphere.fogDensity = 0.048f;
      r.atmosphere.heightFog = true;
      r.atmosphere.heightDensity = 0.24f;
      r.atmosphere.heightBase = 0.2f;
      r.atmosphere.heightFalloff = 0.55f;
      r.atmosphere.postPreset = "cold_horror";
      list.push_back(std::move(p));
    }

    // 6. city_alley
    {
      EnvironmentPreset p;
      p.id = "city_alley";
      p.label = "City Alley";
      p.category = "outdoor";
      p.description =
          "Narrow urban asphalt alley with sidewalks, windowed brick "
          "facades, streetlamps, crates and barrels.";
      auto &r = p.recipe;
      r.presetId = p.id;
      r.name = "CityAlley";
      r.kind = "alley";
      r.seed = 808;
      r.width = 6.5f;
      r.length = 24.0f;
      r.height = 8.5f;
      r.lightCount = 4;
      r.propDensity = 0.60f;
      r.wear = 0.50f;
      r.materials["floor"] = {"asphalt", "#222427", "", 3.0f, 0.52f};
      r.materials["wall"] = {"brick", "#5b3228", "#6d6a64", 2.4f, 0.52f};
      r.materials["trim"] = {"concrete", "#56585b", "", 1.8f, 0.48f};
      r.atmosphere.valid = true;
      r.atmosphere.background = {0.05f, 0.06f, 0.09f};
      r.atmosphere.sunDirection = {-0.25f, -0.82f, -0.40f};
      r.atmosphere.sunColor = {0.70f, 0.78f, 0.95f};
      r.atmosphere.sunIntensity = 0.32f;
      r.atmosphere.fogEnabled = true;
      r.atmosphere.fogColor = {0.07f, 0.08f, 0.11f};
      r.atmosphere.fogDensity = 0.042f;
      r.atmosphere.postPreset = "noir";
      list.push_back(std::move(p));
    }

    // 7. courtyard
    {
      EnvironmentPreset p;
      p.id = "courtyard";
      p.label = "Stone Courtyard";
      p.category = "outdoor";
      p.description =
          "Open walled courtyard with stone archways, paved path, corner "
          "trees, benches and warm lanterns.";
      auto &r = p.recipe;
      r.presetId = p.id;
      r.name = "StoneCourtyard";
      r.kind = "courtyard";
      r.seed = 1234;
      r.width = 16.0f;
      r.length = 18.0f;
      r.height = 3.6f;
      r.pathWidth = 3.4f;
      r.lightCount = 4;
      r.propDensity = 0.50f;
      r.wear = 0.35f;
      r.materials["ground"] = {"grass", "#2b4322", "#3a5428", 3.5f, 0.25f};
      r.materials["path"] = {"tile", "#6c6960", "#42403a", 2.0f, 0.38f};
      r.materials["wall"] = {"rock", "#5c5d5c", "#3c3d3c", 2.5f, 0.40f};
      r.materials["trim"] = {"concrete", "#74736c", "", 2.0f, 0.35f};
      r.atmosphere.valid = true;
      r.atmosphere.background = {0.16f, 0.22f, 0.34f};
      r.atmosphere.sunDirection = {-0.45f, -0.68f, -0.45f};
      r.atmosphere.sunColor = {0.95f, 0.90f, 0.80f};
      r.atmosphere.sunIntensity = 0.95f;
      r.atmosphere.fogEnabled = true;
      r.atmosphere.fogColor = {0.15f, 0.19f, 0.26f};
      r.atmosphere.fogDensity = 0.020f;
      r.atmosphere.postPreset = "none";
      list.push_back(std::move(p));
    }

    return list;
  }();
  return presets;
}

const EnvironmentPreset *FindPreset(const std::string &id) {
  for (const auto &p : BuiltinPresets())
    if (p.id == id)
      return &p;
  return nullptr;
}

std::string EnvironmentFileStem(const std::string &name) {
  std::string out;
  out.reserve(name.size());
  for (unsigned char c : name) {
    if (std::isalnum(c) || c == '-' || c == '_')
      out.push_back((char)c);
    else if (c == ' ' && !out.empty() && out.back() != '_')
      out.push_back('_');
  }
  while (!out.empty() && out.back() == '_')
    out.pop_back();
  return out.empty() ? "Environment" : out;
}

std::string FindEnvironmentRecipeForAsset(const std::string &modelPath) {
  if (modelPath.empty())
    return {};
  fs::path p(modelPath);
  if (p.extension() != ".gltf")
    return {};
  fs::path candidate =
      p.parent_path() / (p.stem().string() + std::string(kRecipeSuffix));
  std::error_code ec;
  return fs::is_regular_file(candidate, ec) ? candidate.string() : std::string{};
}

// ---- Serialization & Patching -----------------------------------------------

json RecipeToJson(const EnvironmentRecipe &r) {
  if (r.version >= 2 && r.kind == "prop") { // nothing but the prop
    json j = {{"version", 2},   {"name", r.name}, {"kind", r.kind},
              {"propType", r.propType}, {"seed", r.seed}, {"wear", r.wear},
              {"prop", PropSpecToJson(r.prop)}};
    return j;
  }
  json mats = json::object();
  for (const auto &[slot, m] : r.materials) {
    mats[slot] = {{"type", m.type},
                  {"color", m.color},
                  {"accentColor", m.accentColor},
                  {"tileScale", m.tileScale},
                  {"wear", m.wear}};
  }
  json ops = json::array();
  for (const auto &o : r.openings) {
    ops.push_back({{"wall", o.wall},
                   {"type", o.type},
                   {"offset", o.offset},
                   {"width", o.width},
                   {"height", o.height},
                   {"sillHeight", o.sillHeight}});
  }
  json props = json::array();
  for (const auto &p : r.props) {
    props.push_back({{"type", p.type},
                     {"position", Vec3ToJson(p.position)},
                     {"yaw", p.yaw},
                     {"scale", Vec3ToJson(p.scale)},
                     {"material", p.material}});
    if (r.version >= 2) {
      if (p.seed)
        props.back()["seed"] = p.seed;
      if (p.wear >= 0.0f)
        props.back()["wear"] = p.wear;
      if (const json spec = PropSpecToJson(p.prop); !spec.empty())
        props.back()["prop"] = spec;
    }
  }
  json j = {
      {"presetId", r.presetId},
      {"name", r.name},
      {"kind", r.kind},
      {"propType", r.propType},
      {"seed", r.seed},
      {"width", r.width},
      {"length", r.length},
      {"height", r.height},
      {"wallThickness", r.wallThickness},
      {"hillHeight", r.hillHeight},
      {"pathWidth", r.pathWidth},
      {"terrainResolution", r.terrainResolution},
      {"ceiling", r.ceiling},
      {"beams", r.beams},
      {"baseboards", r.baseboards},
      {"pillars", r.pillars},
      {"lightCount", r.lightCount},
      {"propDensity", r.propDensity},
      {"wear", r.wear},
      {"useDefaultOpenings", r.useDefaultOpenings},
      {"materials", mats},
      {"openings", ops},
      {"props", props},
  };
  if (r.version >= 2)
    j["version"] = r.version;
  if (r.atmosphere.valid) {
    j["atmosphere"] = {
        {"valid", true},
        {"background", Vec3ToJson(r.atmosphere.background)},
        {"sunDirection", Vec3ToJson(r.atmosphere.sunDirection)},
        {"sunColor", Vec3ToJson(r.atmosphere.sunColor)},
        {"sunIntensity", r.atmosphere.sunIntensity},
        {"fogEnabled", r.atmosphere.fogEnabled},
        {"fogMode", r.atmosphere.fogMode},
        {"fogColor", Vec3ToJson(r.atmosphere.fogColor)},
        {"fogDensity", r.atmosphere.fogDensity},
        {"fogStart", r.atmosphere.fogStart},
        {"fogEnd", r.atmosphere.fogEnd},
        {"heightFog", r.atmosphere.heightFog},
        {"heightDensity", r.atmosphere.heightDensity},
        {"heightBase", r.atmosphere.heightBase},
        {"heightFalloff", r.atmosphere.heightFalloff},
        {"postPreset", r.atmosphere.postPreset},
    };
  }
  return j;
}

bool ApplyEnvironmentRecipePatch(EnvironmentRecipe &recipe, const json &patch,
                                 std::string &error) {
  if (!patch.is_object()) {
    error = "Environment recipe patch must be a JSON object";
    return false;
  }

  EnvironmentRecipe r = recipe;
  const std::string keptName = r.name;
  if (patch.contains("version")) {
    const json &v = patch["version"];
    if (!v.is_number_integer() || v.get<int>() < 1 || v.get<int>() > 2) {
      error = "version must be 1 or 2; this recipe was made by a newer engine?";
      return false;
    }
    if (v.get<int>() < r.version) {
      error = "A version 2 recipe cannot go back to version 1";
      return false;
    }
    if (v.get<int>() > r.version)
      UpgradeEnvironmentRecipe(r);
  }

  // Apply preset first if supplied
  std::string presetKey;
  if (patch.contains("preset") && patch["preset"].is_string())
    presetKey = patch["preset"].get<std::string>();
  else if (patch.contains("presetId") && patch["presetId"].is_string())
    presetKey = patch["presetId"].get<std::string>();

  if (!presetKey.empty()) {
    const auto *preset = FindPreset(presetKey);
    if (!preset) {
      error = "Unknown environment preset: '" + presetKey + "'";
      return false;
    }
    const int version = r.version;
    r = preset->recipe;
    r.version = version;
    if (!keptName.empty())
      r.name = keptName;
  }

  auto optStr = [&](const char *k, std::string &dst) {
    if (!patch.contains(k))
      return true;
    if (!patch[k].is_string()) {
      error = std::string(k) + " must be a string";
      return false;
    }
    dst = patch[k].get<std::string>();
    return true;
  };
  auto optFloat = [&](const char *k, float &dst, float lo, float hi) {
    if (!patch.contains(k))
      return true;
    if (!patch[k].is_number()) {
      error = std::string(k) + " must be a number";
      return false;
    }
    dst = std::clamp(patch[k].get<float>(), lo, hi);
    return true;
  };
  auto optInt = [&](const char *k, int &dst, int lo, int hi) {
    if (!patch.contains(k))
      return true;
    if (!patch[k].is_number_integer()) {
      error = std::string(k) + " must be an integer";
      return false;
    }
    dst = std::clamp(patch[k].get<int>(), lo, hi);
    return true;
  };
  auto optBool = [&](const char *k, bool &dst) {
    if (!patch.contains(k))
      return true;
    if (!patch[k].is_boolean()) {
      error = std::string(k) + " must be a boolean";
      return false;
    }
    dst = patch[k].get<bool>();
    return true;
  };

  const std::string oldType = r.propType;
  if (!optStr("name", r.name) || !optStr("kind", r.kind) ||
      !optStr("propType", r.propType))
    return false;
  if (!ContainsString(SupportedKinds(), r.kind)) {
    error = "Unknown environment kind: '" + r.kind + "'";
    return false;
  }
  const auto knownProp = [&](const std::string &type) {
    if (ContainsString(PropTypesOf(r.version), type))
      return true;
    error = "Unknown prop type '" + type + "'";
    if (r.version < 2 && ContainsString(SupportedPropTypes(), type))
      error += " in a version 1 recipe; send \"version\": 2 to upgrade it (its look changes)";
    return false;
  };
  if (r.kind == "prop" && !knownProp(r.propType))
    return false;
  if (r.propType != oldType)
    r.prop = {}; // parameters belong to one type
  if (patch.contains("prop")) {
    if (r.version < 2 || r.kind != "prop") {
      error = r.version < 2 ? "'prop' needs a version 2 recipe; send \"version\": 2 to upgrade it (its look changes)"
                            : "'prop' only belongs to recipes of kind 'prop'; use props[] entries here";
      return false;
    }
    if (!ApplyPropSpecPatch(r.propType, r.prop, patch["prop"], error))
      return false;
  }

  if (patch.contains("seed")) {
    if (!patch["seed"].is_number_integer()) {
      error = "seed must be an integer";
      return false;
    }
    r.seed = (uint32_t)patch["seed"].get<int64_t>();
  }

  if (!optFloat("width", r.width, 1.0f, 160.0f) ||
      !optFloat("length", r.length, 1.0f, 160.0f) ||
      !optFloat("height", r.height, 1.0f, 24.0f) ||
      !optFloat("wallThickness", r.wallThickness, 0.10f, 1.5f) ||
      !optFloat("hillHeight", r.hillHeight, 0.0f, 14.0f) ||
      !optFloat("pathWidth", r.pathWidth, 0.8f, 24.0f) ||
      !optInt("terrainResolution", r.terrainResolution, 8, 96) ||
      !optBool("ceiling", r.ceiling) || !optBool("beams", r.beams) ||
      !optBool("baseboards", r.baseboards) || !optBool("pillars", r.pillars) ||
      !optInt("lightCount", r.lightCount, 0, 12) ||
      !optFloat("propDensity", r.propDensity, 0.0f, 1.0f) ||
      !optFloat("wear", r.wear, 0.0f, 1.0f) ||
      !optBool("useDefaultOpenings", r.useDefaultOpenings))
    return false;

  if (patch.contains("materials")) {
    if (!patch["materials"].is_object()) {
      error = "materials must be an object mapping slot -> material spec";
      return false;
    }
    for (const auto &[slot, val] : patch["materials"].items()) {
      MaterialSpec ms = r.materials.count(slot) ? r.materials[slot]
                                                : MaterialSpec{};
      if (val.is_string()) {
        ms.type = val.get<std::string>();
      } else if (val.is_object()) {
        if (val.contains("type") && val["type"].is_string())
          ms.type = val["type"].get<std::string>();
        if (val.contains("color") && val["color"].is_string())
          ms.color = val["color"].get<std::string>();
        if (val.contains("accentColor") && val["accentColor"].is_string())
          ms.accentColor = val["accentColor"].get<std::string>();
        if (val.contains("tileScale") && val["tileScale"].is_number())
          ms.tileScale = std::clamp(val["tileScale"].get<float>(), 0.1f, 20.0f);
        if (val.contains("wear") && val["wear"].is_number())
          ms.wear = std::clamp(val["wear"].get<float>(), 0.0f, 1.0f);
      } else {
        error = "materials." + slot + " must be a string or object";
        return false;
      }
      if (!ContainsString(SupportedMaterialTypes(), ms.type)) {
        error = "Unknown material type '" + ms.type + "' for slot '" + slot + "'";
        return false;
      }
      r.materials[slot] = ms;
    }
  }

  if (patch.contains("openings")) {
    if (!patch["openings"].is_array()) {
      error = "openings must be an array";
      return false;
    }
    r.openings.clear();
    r.useDefaultOpenings = false;
    for (const auto &o : patch["openings"]) {
      if (!o.is_object()) {
        error = "Each opening must be an object";
        return false;
      }
      OpeningSpec sp;
      sp.wall = o.value("wall", "north");
      sp.type = o.value("type", "doorway");
      sp.offset = o.value("offset", 0.0f);
      sp.width = o.value("width", 1.25f);
      sp.height = o.value("height", 2.25f);
      sp.sillHeight = o.value("sillHeight", sp.type == "window" ? 0.95f : 0.0f);
      if (sp.wall != "north" && sp.wall != "south" && sp.wall != "east" &&
          sp.wall != "west") {
        error = "opening.wall must be north, south, east or west";
        return false;
      }
      if (sp.type != "doorway" && sp.type != "window" && sp.type != "archway") {
        error = "opening.type must be doorway, window or archway";
        return false;
      }
      r.openings.push_back(sp);
    }
  }

  if (patch.contains("props")) {
    if (!patch["props"].is_array()) {
      error = "props must be an array";
      return false;
    }
    r.props.clear();
    for (const auto &p : patch["props"]) {
      if (!p.is_object()) {
        error = "Each prop placement must be an object";
        return false;
      }
      PropPlacement pp;
      pp.type = p.value("type", "crate");
      if (!knownProp(pp.type)) {
        error = "props[]: " + error;
        return false;
      }
      if (p.contains("position") && !JsonToVec3(p["position"], pp.position)) {
        error = "prop.position must be [x,y,z]";
        return false;
      }
      pp.yaw = p.value("yaw", 0.0f);
      if (p.contains("scale") && !JsonToVec3(p["scale"], pp.scale)) {
        error = "prop.scale must be [x,y,z]";
        return false;
      }
      pp.material = p.value("material", "");
      if (r.version >= 2) {
        if (p.contains("seed") && p["seed"].is_number_integer())
          pp.seed = (uint32_t)p["seed"].get<int64_t>();
        if (p.contains("wear") && p["wear"].is_number())
          pp.wear = std::clamp(p["wear"].get<float>(), 0.0f, 1.0f);
        if (p.contains("prop") && !ApplyPropSpecPatch(pp.type, pp.prop, p["prop"], error)) {
          error = "props[]: " + error;
          return false;
        }
      }
      r.props.push_back(pp);
    }
  }

  if (patch.contains("atmosphere") && patch["atmosphere"].is_object()) {
    const auto &a = patch["atmosphere"];
    r.atmosphere.valid = a.value("valid", true);
    if (a.contains("background"))
      JsonToVec3(a["background"], r.atmosphere.background);
    if (a.contains("sunDirection"))
      JsonToVec3(a["sunDirection"], r.atmosphere.sunDirection);
    if (a.contains("sunColor"))
      JsonToVec3(a["sunColor"], r.atmosphere.sunColor);
    if (a.contains("sunIntensity") && a["sunIntensity"].is_number())
      r.atmosphere.sunIntensity = a["sunIntensity"].get<float>();
    if (a.contains("fogEnabled") && a["fogEnabled"].is_boolean())
      r.atmosphere.fogEnabled = a["fogEnabled"].get<bool>();
    if (a.contains("fogMode") && a["fogMode"].is_string())
      r.atmosphere.fogMode = a["fogMode"].get<std::string>();
    if (a.contains("fogColor"))
      JsonToVec3(a["fogColor"], r.atmosphere.fogColor);
    if (a.contains("fogDensity") && a["fogDensity"].is_number())
      r.atmosphere.fogDensity = a["fogDensity"].get<float>();
    if (a.contains("fogStart") && a["fogStart"].is_number())
      r.atmosphere.fogStart = a["fogStart"].get<float>();
    if (a.contains("fogEnd") && a["fogEnd"].is_number())
      r.atmosphere.fogEnd = a["fogEnd"].get<float>();
    if (a.contains("heightFog") && a["heightFog"].is_boolean())
      r.atmosphere.heightFog = a["heightFog"].get<bool>();
    if (a.contains("heightDensity") && a["heightDensity"].is_number())
      r.atmosphere.heightDensity = a["heightDensity"].get<float>();
    if (a.contains("heightBase") && a["heightBase"].is_number())
      r.atmosphere.heightBase = a["heightBase"].get<float>();
    if (a.contains("heightFalloff") && a["heightFalloff"].is_number())
      r.atmosphere.heightFalloff = a["heightFalloff"].get<float>();
    if (a.contains("postPreset") && a["postPreset"].is_string())
      r.atmosphere.postPreset = a["postPreset"].get<std::string>();
  }

  recipe = std::move(r);
  return true;
}

bool RecipeFromJson(const json &j, EnvironmentRecipe &recipe,
                    std::string *error) {
  EnvironmentRecipe fresh;
  fresh.version = 1; // files from before versions existed
  if (j.is_object() && j.contains("version") && j["version"].is_number_integer() && j["version"].get<int>() == 2)
    fresh.version = 2;
  std::string err;
  if (!ApplyEnvironmentRecipePatch(fresh, j, err)) {
    if (error)
      *error = err;
    return false;
  }
  recipe = std::move(fresh);
  return true;
}

bool LoadEnvironmentRecipe(const std::string &path, EnvironmentRecipe &recipe,
                           std::string &error) {
  std::ifstream in(path);
  if (!in) {
    error = "Could not open environment recipe: " + path;
    return false;
  }
  json j = json::parse(in, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    error = "Invalid JSON in environment recipe: " + path;
    return false;
  }
  return RecipeFromJson(j, recipe, &error);
}

bool SaveEnvironmentRecipe(const std::string &path,
                           const EnvironmentRecipe &recipe,
                           std::string &error) {
  std::ofstream out(path, std::ios::trunc);
  if (!out) {
    error = "Could not write environment recipe: " + path;
    return false;
  }
  out << RecipeToJson(recipe).dump(2) << '\n';
  if (!out) {
    error = "I/O error writing environment recipe: " + path;
    return false;
  }
  return true;
}

bool UpgradeEnvironmentRecipe(EnvironmentRecipe &r) {
  if (r.version >= 2)
    return false;
  r.version = 2;
  const auto carry = [](const std::string &type, const MaterialSpec &m, PropSpec &spec, const char *colorKey) {
    const PropTypeInfo *info = FindPropType(type);
    for (const PropParamDef &p : info ? info->params : std::vector<PropParamDef>{}) {
      detail::Mat mat;
      glm::vec3 color;
      if (p.key == "material" && detail::ParseMaterial(m.type, mat) &&
          ContainsString(p.options, detail::MaterialName(mat)))
        spec.params["material"] = detail::MaterialName(mat);
      if (p.key == colorKey && detail::ParseColor(m.color, color))
        spec.params[colorKey] = detail::ColorToHex(color);
    }
  };
  if (r.kind == "prop") {
    const bool tree = r.propType == "tree";
    if (const auto it = r.materials.find("primary"); it != r.materials.end()) {
      carry(r.propType, it->second, r.prop, tree ? "bark_color" : "color");
      r.wear = it->second.wear;
    }
    if (const auto it = r.materials.find("secondary"); tree && it != r.materials.end())
      carry(r.propType, it->second, r.prop, "color");
    r.materials.clear();
  }
  for (PropPlacement &p : r.props)
    if (!p.material.empty()) {
      MaterialSpec m;
      m.type = p.material;
      carry(p.type, m, p.prop, "color");
    }
  return true;
}

json CatalogToJson() {
  json presets = json::array();
  for (const auto &p : BuiltinPresets()) {
    presets.push_back({{"id", p.id},
                       {"label", p.label},
                       {"category", p.category},
                       {"description", p.description},
                       {"kind", p.recipe.kind},
                       {"width", p.recipe.width},
                       {"length", p.recipe.length},
                       {"height", p.recipe.height}});
  }
  return {
      {"kinds", SupportedKinds()},
      {"presets", presets},
      {"materialTypes", SupportedMaterialTypes()},
      {"materialSlots",
       {"floor", "wall", "ceiling", "trim", "accent", "ground", "path", "bark",
        "foliage", "rock", "prop_wood", "prop_metal", "prop_stone"}},
      {"propTypes", SupportedPropTypes()},
      {"openingTypes", {"doorway", "window", "archway"}},
      {"openingWalls", {"north", "south", "east", "west"}},
  };
}

// ---- Main Entry: BakeEnvironment --------------------------------------------

bool BakeEnvironment(const EnvironmentRecipe &recipe,
                     const std::string &outputDir, BakeResult &outResult,
                     std::string &error, const BakeOptions &options) {
  try {
    outResult = {};
    outResult.atmosphere = recipe.atmosphere;
    if (recipe.version >= 2 && recipe.kind == "prop") {
      std::vector<detail::PackagePrimitive> primitives;
      detail::PropQuality quality;
      quality.textureSize = recipe.prop.textureSize;
      if (options.maxTextureSize > 0) {
        quality.maxTexture = options.maxTextureSize;
        quality.textureSize = std::min(quality.textureSize, options.maxTextureSize);
      }
      const std::string stem = EnvironmentFileStem(recipe.name);
      if (!detail::BakePropPrimitives(recipe.propType, recipe.prop, recipe.seed, recipe.wear,
                                      options.projectRoot, quality, primitives, error) ||
          !detail::WritePackage(outputDir, stem, recipe.name, primitives, outResult, error))
        return false;
      outResult.recipePath = (fs::path(outputDir) / (stem + std::string(kRecipeSuffix))).string();
      outResult.anchors.emplace_back("base", glm::vec3(0.0f));
      return SaveEnvironmentRecipe(outResult.recipePath, recipe, error);
    }

    MeshBuilder mb;
    RegisterDefaultSlots(mb, recipe);

    if (recipe.kind == "prop") {
      std::string wood = "prop_wood", metal = "prop_metal",
                  stone = "prop_stone", bark = "bark", foliage = "foliage";
      if (recipe.materials.count("primary")) {
        mb.RegisterSlot("primary", recipe.materials.at("primary"));
        wood = metal = stone = bark = "primary";
      }
      if (recipe.materials.count("secondary")) {
        mb.RegisterSlot("secondary", recipe.materials.at("secondary"));
        foliage = "secondary";
      }
      AddPropGeometry(mb, recipe.propType, glm::mat4(1.0f), recipe.seed, wood,
                      metal, stone, bark, foliage);
      outResult.anchors.emplace_back("base", glm::vec3(0.0f));
    } else if (recipe.kind == "terrain" || recipe.kind == "forest" ||
               recipe.kind == "alley" || recipe.kind == "courtyard") {
      BuildOutdoor(mb, recipe, outResult);
    } else {
      BuildInterior(mb, recipe, outResult);
    }

    // Explicit user/AI props on top of generated environment
    for (size_t i = 0; i < recipe.props.size(); ++i) {
      const auto &pp = recipe.props[i];
      if (mb.version >= 2) {
        MeshBuilder::QueuedProp q;
        q.type = pp.type;
        q.xform = MakePropTransform(pp);
        q.seed = pp.seed ? pp.seed : recipe.seed + 5000u + (uint32_t)i * 17u;
        q.wear = pp.wear >= 0.0f ? pp.wear : recipe.wear;
        q.spec = pp.prop;
        detail::Mat mat;
        const PropTypeInfo *info = FindPropType(pp.type);
        if (info && detail::ParseMaterial(pp.material, mat) && !q.spec.params.contains("material"))
          for (const PropParamDef &d : info->params)
            if (d.key == "material" && ContainsString(d.options, detail::MaterialName(mat)))
              q.spec.params["material"] = detail::MaterialName(mat);
        mb.props.push_back(std::move(q));
        continue;
      }
      std::string wood = "prop_wood", metal = "prop_metal",
                  stone = "prop_stone";
      if (!pp.material.empty() &&
          ContainsString(SupportedMaterialTypes(), pp.material)) {
        const std::string customSlot = "prop_" + pp.material;
        MaterialSpec ms;
        ms.type = pp.material;
        ms.wear = recipe.wear;
        mb.RegisterSlot(customSlot, ms);
        wood = metal = stone = customSlot;
      }
      AddPropGeometry(mb, pp.type, MakePropTransform(pp),
                      recipe.seed + 5000u + (uint32_t)i * 17u, wood, metal,
                      stone);
    }

    const std::string stem = EnvironmentFileStem(recipe.name);
    if (mb.version >= 2) {
      if (!BakeVersion2(mb, recipe, outputDir, stem, options, outResult, error))
        return false;
      outResult.recipePath = (fs::path(outputDir) / (stem + std::string(kRecipeSuffix))).string();
      return SaveEnvironmentRecipe(outResult.recipePath, recipe, error);
    }
    return WriteGltfPackage(mb, recipe, fs::path(outputDir), stem, outResult,
                            error);
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

} // namespace ilmeee::envgen
