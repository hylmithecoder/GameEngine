#pragma once
#include "../NativeScriptTypes.hpp"
#include "../script/Coroutine.hpp"
#include "../script/SceneObjects.hpp"
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <vector>

namespace ilmeee::script {
// Maps a C++ field type to its Inspector type. Storage is what the host reads
// and writes (ObjectRef<T> is stored through its GameObjectRef base).
template <class T, class = void> struct FieldType {};
template <> struct FieldType<float> {
  static constexpr auto type = ScriptValueType::Float;
  using Storage = float;
};
template <> struct FieldType<bool> {
  static constexpr auto type = ScriptValueType::Bool;
  using Storage = bool;
};
template <> struct FieldType<std::string> {
  static constexpr auto type = ScriptValueType::String;
  using Storage = std::string;
};
template <> struct FieldType<Vec3> {
  static constexpr auto type = ScriptValueType::Vec3;
  using Storage = Vec3;
};
template <class T>
struct FieldType<T, std::enable_if_t<std::is_base_of_v<GameObjectRef, T>>> {
  static constexpr auto type = ScriptValueType::Object;
  using Storage = GameObjectRef;
};
template <class T>
struct FieldType<T, std::enable_if_t<std::is_base_of_v<AssetRefBase, T>>> {
  static constexpr auto type = ScriptValueType::Asset;
  using Storage = AssetRefBase;
};
template <class T>
concept InspectorScalar = requires { FieldType<T>::type; };
template <class T> struct AssetRefTarget {};
template <class T> struct AssetRefTarget<AssetRef<T>> { using Type = T; };
// Class an AssetRef<T> field accepts (T::kAssetClass), else null.
template <class T> constexpr const char *AssetClassOf() {
  if constexpr (std::is_same_v<T, PrefabRef>) {
    return kPrefabAssetClass;
  } else if constexpr (requires { typename AssetRefTarget<T>::Type; }) {
    using Target = typename AssetRefTarget<T>::Type;
    static_assert(requires { Target::kAssetClass; },
                  "AssetRef<T>: include T's header; T must declare "
                  "ILMEEE_SCRIPTABLE_OBJECT(T)");
    return Target::kAssetClass;
  } else {
    return nullptr;
  }
}

// Type-erased std::vector<T>, built inside the script so the host never
// needs T. Elements travel as FieldType<T>::Storage.
struct ListAccess {
  size_t (*size)(const void *list);
  void (*resize)(void *list, size_t count);
  void (*get)(const void *list, size_t index, void *out);
  void (*set)(void *list, size_t index, const void *in);
};
template <InspectorScalar T> inline constexpr ListAccess kListAccess{
    [](const void *list) { return static_cast<const std::vector<T> *>(list)->size(); },
    [](void *list, size_t count) { static_cast<std::vector<T> *>(list)->resize(count); },
    [](const void *list, size_t index, void *out) {
      using Storage = typename FieldType<T>::Storage;
      *static_cast<Storage *>(out) = (*static_cast<const std::vector<T> *>(list))[index];
    },
    [](void *list, size_t index, const void *in) {
      using Storage = typename FieldType<T>::Storage;
      auto &&item = (*static_cast<std::vector<T> *>(list))[index];
      if constexpr (std::is_same_v<T, bool>) // vector<bool> hands out proxies
        item = *static_cast<const bool *>(in);
      else
        static_cast<Storage &>(item) = *static_cast<const Storage *>(in);
    }};
} // namespace ilmeee::script

struct ScriptProperty {
  std::string name;
  ilmeee::ScriptValueType type;
  void *value;
  // List only.
  ilmeee::ScriptValueType elementType = ilmeee::ScriptValueType::Float;
  const ilmeee::script::ListAccess *list = nullptr;
  // Asset fields / Asset lists (API 7): accepted ScriptableObject class.
  const char *assetClass = nullptr;
};
// Field(name, member) exposes a member in the Inspector: float, bool,
// std::string, Vec3, GameObjectRef, ObjectRef<T>, AssetRef<T>, PrefabRef,
// or a std::vector of any of those.
class ScriptProperties {
public:
  std::vector<ScriptProperty> fields;
  template <ilmeee::script::InspectorScalar T>
  void Field(const char *name, T &value) {
    using Traits = ilmeee::script::FieldType<T>;
    fields.push_back({name, Traits::type,
                      static_cast<typename Traits::Storage *>(&value),
                      ilmeee::ScriptValueType::Float, nullptr,
                      ilmeee::script::AssetClassOf<T>()});
  }
  template <ilmeee::script::InspectorScalar T>
  void Field(const char *name, std::vector<T> &list) {
    fields.push_back({name, ilmeee::ScriptValueType::List, &list,
                      ilmeee::script::FieldType<T>::type,
                      &ilmeee::script::kListAccess<T>,
                      ilmeee::script::AssetClassOf<T>()});
  }
};

class Component {
public:
  ilmeee::script::GameObject gameObject;
  void Bind(const ilmeee::script::HostApi *host, uint64_t owner) {
    host_ = host;
    gameObject = {owner, host};
  }
  // Any keyboard key by name, case-insensitive: "A".."Z", "0".."9",
  // "F1".."F12", "Space", "Enter", "Escape"/"Esc", "Tab", "Backspace",
  // "Shift"/"LeftShift"/"RightShift", "Ctrl", "Alt", "Up"/"Down"/"Left"/
  // "Right", "Keypad0".., "Minus", "Equal", ... plus mouse buttons "Mouse0"
  // (left), "Mouse1" (right), "Mouse2" (middle). "Interact" = E or the
  // on-screen Interact button; W/A/S/D/Space also follow on-screen sticks.
  bool IsKeyDown(const char *key) const {
    return host_ && host_->keyDown && host_->keyDown(host_->context, key);
  }
  bool IsKeyDown(const std::string &key) const { return IsKeyDown(key.c_str()); }
  // Only on the first frame the key is held (menus, dialog, interaction).
  bool IsKeyPressed(const char *key) const {
    return host_ && host_->keyPressed && host_->keyPressed(host_->context, key);
  }
  bool IsKeyPressed(const std::string &key) const {
    return IsKeyPressed(key.c_str());
  }
  void Log(const std::string &message) const {
    if (host_ && host_->log)
      host_->log(host_->context, message.c_str());
  }
  void LogWarning(const std::string &message) const {
    Log("[WARNING] " + message);
  }
  // Also brings the Console to the front in the editor.
  void LogError(const std::string &message) const {
    Log("[ERROR] " + message);
  }
  // Spawns a copy of a prefab (API 8). `position` is world space, or local
  // to `parent` when it is valid. Returns the new root; check IsValid().
  ilmeee::script::GameObject
  Instantiate(const std::string &prefabPath,
              ilmeee::script::Vec3 position = {},
              ilmeee::script::GameObject parent = {}) const {
    const uint64_t id =
        host_ && host_->instantiate && !prefabPath.empty()
            ? host_->instantiate(host_->context, prefabPath.c_str(),
                                 &position, parent.Id())
            : 0;
    return {id, host_};
  }
  ilmeee::script::GameObject
  Instantiate(const ilmeee::script::PrefabRef &prefab,
              ilmeee::script::Vec3 position = {},
              ilmeee::script::GameObject parent = {}) const {
    if (!prefab.IsSet()) {
      LogError("Instantiate: PrefabRef is not assigned.");
      return {};
    }
    return Instantiate(prefab.path, position, parent);
  }
  // --- API 9 -------------------------------------------------------------
  // Messaging between scripts: calls OnMessage on every script of `target`
  // immediately (nested sends are fine). Returns the number of receivers.
  int SendMessage(ilmeee::script::GameObject target, const std::string &message,
                  const std::string &argument = {}) const {
    return host_ && host_->sendMessage && target.Id()
               ? host_->sendMessage(host_->context, gameObject.Id(),
                                    target.Id(), message.c_str(),
                                    argument.c_str())
               : 0;
  }
  // Same, to every scripted object in the scene (an "event bus").
  int Broadcast(const std::string &message,
                const std::string &argument = {}) const {
    return host_ && host_->sendMessage
               ? host_->sendMessage(host_->context, gameObject.Id(), 0,
                                    message.c_str(), argument.c_str())
               : 0;
  }
  // Mouse cursor: Visible (default), Hidden, or Locked for first-person
  // mouse look. In the editor, Esc releases a locked cursor.
  void SetCursorMode(ilmeee::script::CursorMode mode) const {
    if (host_ && host_->setCursorMode)
      host_->setCursorMode(host_->context, static_cast<int>(mode));
  }
  ilmeee::script::CursorMode GetCursorMode() const {
    return static_cast<ilmeee::script::CursorMode>(
        host_ && host_->cursorMode ? host_->cursorMode(host_->context) : 0);
  }
  // Time scale: 1 normal, 0 paused (Update still runs; use
  // UnscaledDeltaTime() for menus), 0.5 slow motion. Range 0..10.
  void SetTimeScale(float scale) const {
    if (host_ && host_->setTimeScale)
      host_->setTimeScale(host_->context, scale);
  }
  float GetTimeScale() const {
    return host_ && host_->timeScale ? host_->timeScale(host_->context) : 1.0f;
  }
  void PauseGame() const { SetTimeScale(0.0f); }
  void ResumeGame() const { SetTimeScale(1.0f); }
  bool IsGamePaused() const { return GetTimeScale() <= 0.0f; }
  float UnscaledDeltaTime() const {
    return host_ && host_->unscaledDeltaTime
               ? host_->unscaledDeltaTime(host_->context)
               : 0.0f;
  }
  // Built game: closes the window. Editor: stops Play.
  void QuitGame() const {
    if (host_ && host_->quit)
      host_->quit(host_->context);
  }
  // Nearest visible geometry hit by the ray, ignoring this object (and its
  // children) unless `ignoreSelf` is false. Line of sight:
  //   RaycastHit hit; if (!Raycast(eye, toPlayer, dist, hit) || hit.objectId == player.Id()) ...
  bool Raycast(ilmeee::script::Vec3 origin, ilmeee::script::Vec3 direction,
               float maxDistance, ilmeee::script::RaycastHit &hit,
               bool ignoreSelf = true) const {
    hit = {};
    return host_ && host_->raycast &&
           host_->raycast(host_->context, &origin, &direction, maxDistance,
                          ignoreSelf ? gameObject.Id() : 0, &hit);
  }
  // True when nothing blocks the straight line from `from` to `to`.
  bool LineCast(ilmeee::script::Vec3 from, ilmeee::script::Vec3 to,
                ilmeee::script::RaycastHit &hit, bool ignoreSelf = true) const {
    const ilmeee::script::Vec3 d = to - from;
    const float length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    return length > 0.0f && Raycast(from, d, length, hit, ignoreSelf);
  }
  // PlayerPrefs-style saved data, kept between runs of the game.
  bool HasPref(const std::string &key) const {
    return host_ && host_->getPref && host_->getPref(host_->context, key.c_str());
  }
  std::string GetPref(const std::string &key,
                      const std::string &fallback = {}) const {
    const char *value = host_ && host_->getPref
                            ? host_->getPref(host_->context, key.c_str())
                            : nullptr;
    return value ? value : fallback;
  }
  float GetPrefFloat(const std::string &key, float fallback = 0.0f) const {
    const std::string text = GetPref(key);
    if (text.empty()) return fallback;
    char *end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    return end && *end == '\0' ? value : fallback;
  }
  bool SetPref(const std::string &key, const std::string &value) const {
    return host_ && host_->setPref &&
           host_->setPref(host_->context, key.c_str(), value.c_str());
  }
  bool SetPrefFloat(const std::string &key, float value) const {
    return SetPref(key, std::to_string(value));
  }
  bool DeletePref(const std::string &key) const {
    return host_ && host_->setPref &&
           host_->setPref(host_->context, key.c_str(), nullptr);
  }
  // Writes prefs to disk now (they are also saved when the game stops).
  bool SavePrefs() const {
    return host_ && host_->savePrefs && host_->savePrefs(host_->context);
  }
  // Writable folder for your own save files (per game, per platform).
  std::string DataPath() const {
    const char *path =
        host_ && host_->dataPath ? host_->dataPath(host_->context) : nullptr;
    return path ? path : "";
  }
  // --- API 11 ------------------------------------------------------------
  // Opens another scene: LoadScene("level2") for scenes/level2.ilmeeescene.
  // The change happens after this frame's Updates and a fade to black of
  // `fadeSeconds`; every object and script of this scene goes away. Carry
  // data over with SetPref/GetPref. False when there is no such scene.
  bool LoadScene(const std::string &scene, float fadeSeconds = 0.4f) const {
    return host_ && host_->loadScene &&
           host_->loadScene(host_->context, scene.c_str(), fadeSeconds);
  }
  // Starts this scene over (e.g. after a game over).
  bool ReloadScene(float fadeSeconds = 0.4f) const {
    return LoadScene(CurrentScene(), fadeSeconds);
  }
  // Project-relative path, e.g. "scenes/main.ilmeeescene".
  std::string CurrentScene() const {
    const char *path = host_ && host_->currentScene
                           ? host_->currentScene(host_->context)
                           : nullptr;
    return path ? path : "";
  }
  // Plays cinematics/<name>.ilmeeecinematic (made in the Cinematic window).
  // Scripts get OnMessage("CinematicStarted", name) and, when it is over or
  // skipped, OnMessage("CinematicEnded", name).
  bool PlayCinematic(const std::string &name) const {
    return host_ && host_->playCinematic &&
           host_->playCinematic(host_->context, name.c_str());
  }
  // Ends it here, or with `finish` as if it had played to the end.
  void StopCinematic(bool finish = false) const {
    if (host_ && host_->stopCinematic)
      host_->stopCinematic(host_->context, finish);
  }
  bool IsCinematicPlaying() const {
    return host_ && host_->cinematicPlaying &&
           host_->cinematicPlaying(host_->context);
  }
  // --- API 13 ------------------------------------------------------------
  // Scene-wide settings by name, e.g. Fade("fog.density", 0.2f, 3). All
  // names are listed in docs/ScriptingAPI.md.
  ilmeee::script::Settings SceneSettings() const { return {host_, 0}; }
  // Mixer bus "Master", "Music", "Sfx", "Voice" or "Ambience":
  //   GetAudioBus("Music").PitchTo(0.6f, 2); GetAudioBus("Music").SetLowPass(500, 2);
  ilmeee::script::AudioBus GetAudioBus(const std::string &name) const {
    return {host_, name};
  }
  // Scene-wide post-processing (desaturation, grading, vignette, grain,
  // chromatic aberration, VHS):
  //   GetPostProcess().SetVignette(0.6f, 2); GetPostProcess().SetVhs(0.8f, 1);
  ilmeee::script::PostProcess GetPostProcess() const {
    return ilmeee::script::PostProcess(host_);
  }
  // Scene-wide environment (background, sun, fog, bloom, NPR toon shading):
  //   GetEnvironment().SetBackground({0.02f, 0.02f, 0.05f}, 3);
  //   GetEnvironment().SetFogDensity(0.15f, 3);
  ilmeee::script::Environment GetEnvironment() const {
    return ilmeee::script::Environment(host_);
  }
  // Removes `object` and its children at the end of this frame (safe inside
  // Update, also for this component's own gameObject).
  bool Destroy(ilmeee::script::GameObject object) const {
    return host_ && host_->destroy && object.Id() &&
           host_->destroy(host_->context, object.Id());
  }
  virtual ~Component() = default;
  virtual void Awake() {}
  virtual void Start() {}
  virtual void Update(float deltaTime) { (void)deltaTime; }
  virtual void OnEnable() {}
  virtual void OnDisable() {}
  // Once, when the object is destroyed during Play (not when Play stops).
  virtual void OnDestroy() {}
  virtual void OnTriggerEnter(ilmeee::script::GameObject other) { (void)other; }
  virtual void OnTriggerStay(ilmeee::script::GameObject other) { (void)other; }
  virtual void OnTriggerExit(ilmeee::script::GameObject other) { (void)other; }
  virtual void OnCollisionEnter(ilmeee::script::GameObject other) {
    (void)other;
  }
  virtual void OnCollisionStay(ilmeee::script::GameObject other) {
    (void)other;
  }
  virtual void OnCollisionExit(ilmeee::script::GameObject other) {
    (void)other;
  }
  virtual void DescribeProperties(ScriptProperties &) {}

  // Coroutines (see script/Coroutine.hpp): run until the first co_await now,
  // then advance once per frame after Update.
  ilmeee::script::CoroutineId StartCoroutine(ilmeee::script::Coroutine coroutine) {
    return coroutines_.Start(std::move(coroutine));
  }
  void StopCoroutine(ilmeee::script::CoroutineId id) { coroutines_.Stop(id); }
  void StopAllCoroutines() { coroutines_.StopAll(); }
  bool IsCoroutineRunning(ilmeee::script::CoroutineId id) const {
    return coroutines_.IsRunning(id);
  }
  // Called by the engine after Update; virtual so it runs in the script
  // module. Do not override.
  virtual void TickCoroutines(float deltaTime) { coroutines_.Tick(deltaTime); }
  // API 9: SendMessage / Broadcast arrived. `sender` is the sending
  // script's object.
  virtual void OnMessage(const std::string &message, const std::string &argument,
                         ilmeee::script::GameObject sender) {
    (void)message;
    (void)argument;
    (void)sender;
  }
  // API 12: an animation without loop reached its end on this object: the
  // clip as given to PlayAnimation/CrossFade, or the path in the Animation
  // component. Scripts on other objects can co_await
  // WaitWhile([=] { return character.IsPlaying(); }) instead.
  virtual void OnAnimationFinished(const std::string &clip) { (void)clip; }

private:
  const ilmeee::script::HostApi *host_ = nullptr;
  ilmeee::script::CoroutineRunner coroutines_;
};

namespace ilmeee::script {
// Check the standard-library and SDK layouts before exchanging properties.
inline constexpr uint64_t kComponentAbi =
#if defined(_LIBCPP_VERSION)
    (uint64_t{2} << 56) |
#elif defined(__GLIBCXX__)
    (uint64_t{1} << 56) |
#if defined(_GLIBCXX_USE_CXX11_ABI)
    (static_cast<uint64_t>(_GLIBCXX_USE_CXX11_ABI) << 55) |
#endif
#endif
    (static_cast<uint64_t>(sizeof(Component)) << 32) |
    (static_cast<uint64_t>(sizeof(HostApi)) << 24) |
    (static_cast<uint64_t>(sizeof(std::string)) << 16) |
    (static_cast<uint64_t>(sizeof(std::vector<ScriptProperty>)) << 8) |
    static_cast<uint64_t>(sizeof(ScriptProperty));
} // namespace ilmeee::script

// ScriptableObject lives in its own header but is part of the SDK: scripts
// only need to include this file.
#include "../script/ScriptableObject.hpp"
