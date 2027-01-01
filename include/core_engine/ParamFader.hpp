#pragma once
// Reads, sets and fades named settings (SceneParams.hpp) while the game runs:
// scene-wide ones (SceneEnvironment) with object 0, or those of one object.
// Values are written straight into the renderer, so everything that shows a
// setting follows a fade by itself.

#include "CharacterAnimation.hpp"
#include "SceneEnvironment.hpp"
#include <map>
#include <string>
#include <vector>

class SceneRenderer;

namespace ilmeee {

class ParamFader {
public:
  // What can be reached on an object: the settings saved by name, plus the
  // ones with a place of their own in the scene file.
  template <class Mesh, class V> static void VisitObject(Mesh &mesh, V &&v) {
    v("tint", mesh.tint, 0.0f, 8.0f);
    if (mesh.isLight) {
      v("light.color", mesh.lightColor, 0.0f, 1.0f);
      v("light.intensity", mesh.lightIntensity, 0.0f, 20.0f);
      v("light.range", mesh.lightRange, 0.1f, 500.0f);
      v("light.spotAngle", mesh.lightSpotAngle, 1.0f, 179.0f);
    }
    v("audio.volume", mesh.audio.volume, 0.0f, 2.0f);
    VisitNamedObjectFields(mesh, v);
  }
  bool Get(const SceneRenderer &renderer, uint64_t object,
           std::string_view name, ParamValue &out) const;
  // Moves the setting to `values` over `duration` seconds (0 = now),
  // replacing a fade that is running on it. False: no such setting, wrong
  // number of values, or not finite.
  bool Fade(SceneRenderer &renderer, uint64_t object, const std::string &name,
            const float *values, int count, float duration, FaceEasing easing);
  // Something else is about to set it: stop its fade, remember the value.
  void Touch(const SceneRenderer &renderer, uint64_t object,
             const std::string &name);
  bool IsFading(uint64_t object, std::string_view name) const;
  // Sound follows the real clock (music can sink into the pause menu),
  // everything else the game clock.
  void Update(SceneRenderer &renderer, float gameDelta, float realDelta);

  // The scene was replaced: nothing to fade or restore any more.
  void Forget();
  // Play stopped in the editor: every setting goes back to what it was.
  void Restore(SceneRenderer &renderer);

private:
  struct Running {
    uint64_t object = 0;
    std::string name;
    ParamValue from, to;
    float time = 0.0f, duration = 0.0f;
    FaceEasing easing = FaceEasing::Linear;
  };
  void Cancel(uint64_t object, std::string_view name);

  std::vector<Running> running_;
  std::map<std::pair<uint64_t, std::string>, ParamValue> original_;
};

} // namespace ilmeee
