#pragma once
// Scene-wide distance fog with an optional floor-hugging height layer. Saved
// with the scene (.ilmeeescene v1.23) and evaluated per pixel by every mesh
// shader (assets/shaders/vulkan/fog.glsl), in the editor, the player and VR.
// While it is on, the views are also cleared to the fog colour.

#include <cstdint>
#include <string_view>
#include <glm/glm.hpp>

namespace ilmeee {

enum class FogMode : uint32_t {
  Linear = 0,             // clear until `start`, solid from `end`
  Exponential = 1,        // exp(-density * depth)
  ExponentialSquared = 2, // exp(-(density * depth)^2): clearer up close
};
inline constexpr int kFogModeCount = 3;
struct FogModeInfo {
  const char *id;    // MCP name
  const char *label; // UI name
};
inline constexpr FogModeInfo kFogModes[kFogModeCount] = {
    {"linear", "Linear"},
    {"exponential", "Exponential"},
    {"exponential_squared", "Exponential Squared"},
};
inline const char *FogModeId(FogMode mode) {
  return kFogModes[(uint32_t)mode].id;
}
inline bool ParseFogMode(std::string_view id, FogMode &out) {
  for (int i = 0; i < kFogModeCount; ++i)
    if (id == kFogModes[i].id) {
      out = (FogMode)i;
      return true;
    }
  return false;
}

struct FogSettings {
  bool enabled = false;
  FogMode mode = FogMode::ExponentialSquared;
  glm::vec3 color{0.62f, 0.64f, 0.62f}; // also the clear colour
  float density = 0.05f; // per world unit; Exponential modes
  float start = 5.0f;    // view depth; Linear mode
  float end = 40.0f;

  // Extra layer, added to any mode: `heightDensity` at and below `heightBase`
  // (world Y), thinning out above it by exp(-heightFalloff * height).
  bool heightFog = false;
  float heightDensity = 0.15f;
  float heightBase = 0.0f;
  float heightFalloff = 1.0f;

  // Names for scripts and MCP; see SceneParams.hpp. `mode` switches at once.
  template <class S, class V> static void Fields(S &s, V &&v) {
    v("enabled", s.enabled);
    v("mode", s.mode, 0.0f, 2.0f);
    v("color", s.color, 0.0f, 1.0f);
    v("density", s.density, 0.0f, 10.0f);
    v("start", s.start, 0.0f, 100000.0f);
    v("end", s.end, 0.0f, 100001.0f);
    v("heightFog", s.heightFog);
    v("heightDensity", s.heightDensity, 0.0f, 10.0f);
    v("heightBase", s.heightBase, -100000.0f, 100000.0f);
    v("heightFalloff", s.heightFalloff, 0.01f, 20.0f);
  }

  enum Flags : uint32_t { Enabled = 1, HeightFog = 2 };
  uint32_t PackFlags() const {
    return (enabled ? Enabled : 0) | (heightFog ? HeightFog : 0);
  }
  void UnpackFlags(uint32_t flags) {
    enabled = flags & Enabled;
    heightFog = flags & HeightFog;
  }
  // Keep values from files, MCP or the UI inside what the shaders expect.
  void Clamp() {
    const FogSettings def;
    // NaN passes through glm::clamp; treat it as "not set".
    const auto fix = [](float &v, float lo, float hi, float fallback) {
      v = v == v ? glm::clamp(v, lo, hi) : fallback;
    };
    if ((uint32_t)mode >= (uint32_t)kFogModeCount)
      mode = def.mode;
    for (int c = 0; c < 3; ++c)
      fix(color[c], 0.0f, 1.0f, def.color[c]);
    fix(density, 0.0f, 10.0f, def.density);
    fix(start, 0.0f, 100000.0f, def.start);
    fix(end, 0.0f, 100001.0f, def.end);
    end = glm::max(end, start + 0.01f); // never a division by zero
    fix(heightDensity, 0.0f, 10.0f, def.heightDensity);
    fix(heightBase, -100000.0f, 100000.0f, def.heightBase);
    fix(heightFalloff, 0.01f, 20.0f, def.heightFalloff);
  }
  bool operator==(const FogSettings &) const = default;
};

} // namespace ilmeee
