#pragma once
// Scene-wide post-processing: desaturation, color grading, vignette, film
// grain, chromatic aberration, and VHS/CRT scanlines. Saved with the scene
// (.ilmeeescene v1.25 named settings block, prefix "post.") and applied by
// SceneRenderer to the Game view, the Game tab, the built player and VR;
// optionally to the editor's Scene view. Neutral defaults cost nothing (the
// pass is skipped completely).

#include <cmath>
#include <string_view>
#include <glm/glm.hpp>

namespace ilmeee {

struct PostProcessSettings {
  bool enabled = true;     // false mutes all effects without losing values
  bool sceneView = false;  // also apply to the editor's Scene view

  // Desaturation & color grading
  float saturation = 1.0f;  // 0 grayscale .. 1 normal .. 2 vivid
  float contrast = 1.0f;    // 0 flat .. 1 normal .. 2 high contrast
  float brightness = 0.0f;  // -1 dark .. 0 normal .. +1 bright
  float temperature = 0.0f; // -1 cold blue .. 0 neutral .. +1 warm amber
  glm::vec3 tint{1.0f};     // 0..2 colour multiplier (1,1,1 = unchanged)

  // Vignette
  float vignette = 0.0f;           // 0 off .. 1 heavy frame
  float vignetteSmoothness = 0.5f; // 0.05 hard edge .. 1 soft gradient
  glm::vec3 vignetteColor{0.0f};   // 0..1, black by default (red for hurt/horror)

  // Film grain
  float grain = 0.0f;     // 0 off .. 1 heavy animated noise
  float grainSize = 1.5f; // 0.5 fine .. 4 coarse

  // Chromatic aberration
  float chromaticAberration = 0.0f; // 0 off .. 1 radial RGB split

  // VHS / CRT
  float vhs = 0.0f;       // 0 off .. 1 wobble, tracking bar, chroma bleed, snow
  float scanlines = 0.0f; // 0 off .. 1 horizontal CRT scanlines

  // Names for scene files, undo history, MCP and script fades (SceneParams.hpp).
  template <class S, class V> static void Fields(S &s, V &&v) {
    v("enabled", s.enabled);
    v("sceneView", s.sceneView);
    v("saturation", s.saturation, 0.0f, 2.0f);
    v("contrast", s.contrast, 0.0f, 2.0f);
    v("brightness", s.brightness, -1.0f, 1.0f);
    v("temperature", s.temperature, -1.0f, 1.0f);
    v("tint", s.tint, 0.0f, 2.0f);
    v("vignette", s.vignette, 0.0f, 1.0f);
    v("vignetteSmoothness", s.vignetteSmoothness, 0.05f, 1.0f);
    v("vignetteColor", s.vignetteColor, 0.0f, 1.0f);
    v("grain", s.grain, 0.0f, 1.0f);
    v("grainSize", s.grainSize, 0.5f, 4.0f);
    v("chromaticAberration", s.chromaticAberration, 0.0f, 1.0f);
    v("vhs", s.vhs, 0.0f, 1.0f);
    v("scanlines", s.scanlines, 0.0f, 1.0f);
  }

  // True when at least one effect diverges from neutral.
  bool HasEffect() const {
    constexpr float eps = 1e-4f;
    return std::fabs(saturation - 1.0f) > eps ||
           std::fabs(contrast - 1.0f) > eps ||
           std::fabs(brightness) > eps ||
           std::fabs(temperature) > eps ||
           std::fabs(tint.r - 1.0f) > eps ||
           std::fabs(tint.g - 1.0f) > eps ||
           std::fabs(tint.b - 1.0f) > eps ||
           vignette > eps || grain > eps ||
           chromaticAberration > eps || vhs > eps || scanlines > eps;
  }
  bool Active() const { return enabled && HasEffect(); }

  void Clamp() {
    const PostProcessSettings def;
    const auto fix = [](float &v, float lo, float hi, float fallback) {
      v = std::isfinite(v) ? glm::clamp(v, lo, hi) : fallback;
    };
    fix(saturation, 0.0f, 2.0f, def.saturation);
    fix(contrast, 0.0f, 2.0f, def.contrast);
    fix(brightness, -1.0f, 1.0f, def.brightness);
    fix(temperature, -1.0f, 1.0f, def.temperature);
    for (int c = 0; c < 3; ++c) {
      fix(tint[c], 0.0f, 2.0f, def.tint[c]);
      fix(vignetteColor[c], 0.0f, 1.0f, def.vignetteColor[c]);
    }
    fix(vignette, 0.0f, 1.0f, def.vignette);
    fix(vignetteSmoothness, 0.05f, 1.0f, def.vignetteSmoothness);
    fix(grain, 0.0f, 1.0f, def.grain);
    fix(grainSize, 0.5f, 4.0f, def.grainSize);
    fix(chromaticAberration, 0.0f, 1.0f, def.chromaticAberration);
    fix(vhs, 0.0f, 1.0f, def.vhs);
    fix(scanlines, 0.0f, 1.0f, def.scanlines);
  }

  bool operator==(const PostProcessSettings &) const = default;
};

// Curated looks shared by the Lighting panel and MCP.
struct PostProcessPreset {
  const char *id;
  const char *label;
  const char *tooltip;
  PostProcessSettings settings;
};

inline constexpr PostProcessPreset kPostProcessPresets[] = {
    {"none", "None", "Reset all post-process effects to neutral", {}},
    {"cold_horror",
     "Cold Horror",
     "Desaturated, cold shadows, subtle vignette and film grain",
     {.enabled = true,
      .saturation = 0.35f,
      .contrast = 1.18f,
      .brightness = -0.04f,
      .temperature = -0.35f,
      .vignette = 0.45f,
      .vignetteSmoothness = 0.55f,
      .grain = 0.14f,
      .grainSize = 1.5f}},
    {"vhs",
     "VHS Tape",
     "Found-footage camcorder look: tracking wobble, scanlines and chroma bleed",
     {.enabled = true,
      .saturation = 0.72f,
      .contrast = 1.12f,
      .vignette = 0.35f,
      .vignetteSmoothness = 0.5f,
      .grain = 0.22f,
      .grainSize = 1.8f,
      .chromaticAberration = 0.25f,
      .vhs = 0.75f,
      .scanlines = 0.45f}},
    {"nightmare",
     "Nightmare",
     "High contrast, blood-tinted vignette, heavy grain and lens split",
     {.enabled = true,
      .saturation = 0.25f,
      .contrast = 1.35f,
      .brightness = -0.05f,
      .tint = {1.05f, 0.88f, 0.88f},
      .vignette = 0.65f,
      .vignetteSmoothness = 0.45f,
      .vignetteColor = {0.28f, 0.0f, 0.0f},
      .grain = 0.28f,
      .grainSize = 1.6f,
      .chromaticAberration = 0.45f}},
    {"noir",
     "Noir",
     "Black-and-white high contrast with classic film grain",
     {.enabled = true,
      .saturation = 0.0f,
      .contrast = 1.30f,
      .brightness = -0.03f,
      .vignette = 0.40f,
      .vignetteSmoothness = 0.55f,
      .grain = 0.18f,
      .grainSize = 1.4f}},
};

// Keeps `sceneView` as chosen by the user.
inline void ApplyPostProcessPreset(PostProcessSettings &s,
                                   const PostProcessPreset &p) {
  const bool keepSceneView = s.sceneView;
  s = p.settings;
  s.sceneView = keepSceneView;
}

inline bool ApplyPostProcessPreset(PostProcessSettings &s,
                                   std::string_view id) {
  for (const auto &p : kPostProcessPresets)
    if (id == p.id) {
      ApplyPostProcessPreset(s, p);
      return true;
    }
  return false;
}

} // namespace ilmeee
