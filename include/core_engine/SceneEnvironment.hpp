#pragma once
// Everything a scene sets besides its objects: background, sun, toon look,
// bloom, fog and the audio mixer. SceneRenderer holds the live copy.

#include "AudioFx.hpp"
#include "BloomSettings.hpp"
#include "DialogComponent.hpp"
#include "FogSettings.hpp"
#include "NprSettings.hpp"
#include "ParticleSystem.hpp"
#include "PostProcessSettings.hpp"
#include "SceneParams.hpp"

namespace ilmeee {

// Directional light used while the scene has no Light object. The direction
// points *toward* the light (shaders compute max(dot(N, direction), 0)).
struct SunSettings {
  glm::vec3 direction = glm::normalize(glm::vec3(0.55f, 0.80f, 0.30f));
  glm::vec3 color = glm::vec3(1.0f, 0.96f, 0.88f);
  float intensity = 0.90f;
  template <class S, class V> static void Fields(S &s, V &&v) {
    v("direction", s.direction, -10000.0f, 10000.0f);
    v("color", s.color, 0.0f, 10.0f);
    v("intensity", s.intensity, 0.0f, 20.0f);
  }
  void Clamp() {
    if (!(glm::dot(direction, direction) > 1e-10f)) // zero or NaN
      direction = SunSettings{}.direction;
  }
  bool operator==(const SunSettings &) const = default;
};

struct SceneEnvironment {
  // Scene v1.4. Default matches SceneRenderer's, so older files look unchanged.
  glm::vec4 backgroundColor{0.2f, 0.2f, 0.2f, 1.0f};
  NprSettings npr;     // v1.15; default off, so older files look unchanged
  BloomSettings bloom; // v1.21; default off
  FogSettings fog;     // v1.23; default off
  SunSettings sun;                 // v1.25, by name
  AudioMixSettings audioMix;       // v1.25, by name
  PostProcessSettings postProcess; // v1.25, by name

  // The settings the scene file stores by name (v1.25 block).
  template <class S, class V> static void NamedFields(S &s, V &&v) {
    SunSettings::Fields(s.sun, Prefixed("sun", v));
    AudioMixSettings::Fields(s.audioMix, Prefixed("audio", v));
    PostProcessSettings::Fields(s.postProcess, Prefixed("post", v));
  }
  // Everything scripts can read and fade.
  template <class S, class V> static void Fields(S &s, V &&v) {
    v("background", s.backgroundColor, 0.0f, 1.0f);
    NprSettings::Fields(s.npr, Prefixed("npr", v));
    BloomSettings::Fields(s.bloom, Prefixed("bloom", v));
    FogSettings::Fields(s.fog, Prefixed("fog", v));
    NamedFields(s, v);
  }
};

// The named settings that differ from the defaults (scene file, history).
inline std::vector<ParamText> ChangedNamedSettings(const SceneEnvironment &env) {
  static const SceneEnvironment kDefaults;
  return ChangedParams(
      [&](auto &&v) { SceneEnvironment::NamedFields(env, v); },
      [](auto &&v) { SceneEnvironment::NamedFields(kDefaults, v); });
}

// Per-object settings stored by name. `o` is a SceneEntity, a mesh or its
// undo snapshot: they use the same member names.
template <class Object, class V> void VisitNamedObjectFields(Object &o, V &&v) {
  std::remove_cvref_t<decltype(o.audio)>::Fields(o.audio, Prefixed("audio", v));
  ParticleEmitterComponent::Fields(o.particle, Prefixed("particle", v));
  DialogComponent::NamedFields(o.dialog, Prefixed("dialog", v));
}
template <class Object>
std::vector<ParamText> ChangedNamedObjectSettings(const Object &o) {
  static const Object kDefaults{};
  if (o.audio.bus == kDefaults.audio.bus && o.audio.fx == kDefaults.audio.fx &&
      o.particle == kDefaults.particle &&
      o.dialog.choices == kDefaults.dialog.choices)
    return {}; // most objects
  return ChangedParams([&](auto &&v) { VisitNamedObjectFields(o, v); },
                       [](auto &&v) { VisitNamedObjectFields(kDefaults, v); });
}

} // namespace ilmeee
