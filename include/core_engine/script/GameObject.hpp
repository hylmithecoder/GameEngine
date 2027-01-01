#pragma once
#include <cstdint>
#include <string>

class ScriptableObject; // script/ScriptableObject.hpp

namespace ilmeee::script {
inline constexpr uint32_t kApiVersion = 13;
struct Vec3 {
  float x = 0, y = 0, z = 0;
  Vec3 operator+(Vec3 other) const {
    return {x + other.x, y + other.y, z + other.z};
  }
  Vec3 operator-(Vec3 other) const {
    return {x - other.x, y - other.y, z - other.z};
  }
  Vec3 operator*(float value) const {
    return {x * value, y * value, z * value};
  }
};
struct Transform {
  Vec3 position, rotation, scale{1, 1, 1};
};
// Result of Component::Raycast (API 9). objectId 0 = nothing hit.
struct RaycastHit {
  uint64_t objectId = 0;
  Vec3 point;          // world position of the hit
  Vec3 normal;         // world surface normal, facing the ray
  float distance = 0;  // from the ray origin, world units
};
// Mouse cursor while the game runs (API 9).
enum class CursorMode : int {
  Visible = 0, // normal pointer; right-drag looks around
  Hidden = 1,  // pointer hidden over the game, still moves freely
  Locked = 2,  // hidden + captured: every mouse move turns the camera
};
// What an object carries; one object can be several (a video screen with
// an audio source). Bit values are part of the script ABI.
enum class ObjectKind : uint32_t {
  Light = 1u << 0,
  Camera = 1u << 1,
  Audio = 1u << 2,
  Video = 1u << 3,
  Ui = 1u << 4,     // element of the game Canvas (API 3)
  Dialog = 1u << 5, // Dialog component (API 3)
  WorldText = 1u << 6, // world-space Text (API 4)
  UiText = 1u << 7,
  UiImage = 1u << 8,
  UiButton = 1u << 9,
  Physics = 1u << 10,  // Physics Body component (API 6)
  Collider = 1u << 11, // Collider component (API 6)
  Character = 1u << 12, // bones and/or blend shapes (API 12)
  Particle = 1u << 13,  // Particle Emitter component (API 13)
};
// Component data reached through HostApi::get*/set*. Append only: the
// values are part of the script ABI.
enum class Prop : uint32_t {
  AudioEnabled,     // bool
  AudioClip,        // string, project-relative path
  AudioVolume,      // float
  AudioLoop,        // bool
  AudioPlayOnStart, // bool
  AudioSpatial,     // bool
  AudioMinDistance, // float
  AudioMaxDistance, // float
  AudioPlaying,     // bool, read-only
  VideoEnabled,     // bool
  VideoClip,        // string, project-relative path
  VideoVolume,      // float
  VideoLoop,        // bool
  VideoPlayOnStart, // bool
  VideoUnlit,       // bool
  VideoPlaying,     // bool, read-only
  LightColor,       // Vec3, 0..1
  LightIntensity,   // float
  LightRange,       // float
  LightSpotAngle,   // float, degrees
  LightType,        // float: 0 directional, 1 point, 2 spot
  CameraOrthographic, // bool
  CameraFov,          // float, degrees
  CameraOrthoSize,    // float
  CameraNear,         // float
  CameraFar,          // float
  // API 3: Canvas UI elements.
  UiText,            // string
  UiImage,           // string, project-relative path
  UiAction,          // string, button action
  UiVisible,         // bool
  UiPosition,        // Vec3: x, y in reference pixels from the anchor
  UiSize,            // Vec3: width, height in reference pixels
  UiFontSize,        // float
  UiColor,           // Vec3, 0..1
  UiAlpha,           // float, 0..1
  UiBackground,      // Vec3, 0..1
  UiBackgroundAlpha, // float, 0..1
  UiClicked,         // bool, read-only: pressed since the last Update
  // API 3: Dialog component.
  DialogEnabled,   // bool
  DialogScript,    // string, inline dialog text
  DialogTalking,   // bool, read-only
  DialogLineIndex, // float, read-only: current line, -1 when not talking
  DialogRange,     // float
  DialogSpeed,     // float, characters per second (0 = instant)
  DialogSpeaker,   // string, read-only: speaker of the current line
  DialogLine,      // string, read-only: full text of the current line
  // API 4: world-space Text, independent of Canvas properties.
  TextContent,    // string
  TextSize,       // float, line height in world units
  TextColor,      // Vec3
  TextAlpha,      // float
  TextVisible,    // bool
  TextAlignment,  // float: 0 left, 1 center, 2 right
  // API 6: Physics Body and Collider components.
  PhysicsEnabled,     // bool
  PhysicsUseGravity,  // bool
  PhysicsKinematic,   // bool
  PhysicsMass,        // float, > 0..100000
  PhysicsDrag,        // float, 0..1000
  PhysicsGravityY,    // float, -1000..1000
  PhysicsVelocity,    // Vec3
  PhysicsImpulse,     // Vec3, write-only
  PhysicsForce,       // Vec3, write-only
  PhysicsGrounded,    // bool, read-only
  ColliderEnabled,    // bool
  ColliderTrigger,    // bool
  ColliderShape,      // float: 0 box, 1 sphere, 2 capsule
  ColliderCenter,     // Vec3
  ColliderSize,       // Vec3
  ColliderRadius,     // float
  ColliderHeight,     // float
  ColliderFriction,   // float, 0..1
  ColliderBounciness, // float, 0..1
  // API 9: any scene object (not Canvas UI).
  ObjectVisible, // bool: drawn or not (hidden objects still collide/update)
  ObjectTint,    // Vec3: material colour multiplier, 1 = unchanged, 0..8
  // API 12: characters (models with bones or blend shapes).
  CharacterPlaying,    // bool, read-only: a clip or controller is moving it
  CharacterAnimation,  // string, read-only: what plays, "" = nothing
  CharacterTime,       // float, read-only: seconds into the clip
  CharacterLength,     // float, read-only: length of the clip in seconds
  CharacterSpeed,      // float, 0..10: playback speed factor
  CharacterExpression, // string, read-only: last SetExpression, "" = none
  // API 13: branching dialog choices and labels.
  DialogChoiceCount,   // float, read-only: active choice count on current line
  DialogChoice0,       // string, read-only: active choice 0 text
  DialogChoice1,       // string, read-only: active choice 1 text
  DialogChoice2,       // string, read-only: active choice 2 text
  DialogChoice3,       // string, read-only: active choice 3 text
  DialogLabel,         // string: current @label; writing jumps to @label
  DialogChoose,        // float, write-only: picks active choice 0..3
};
enum class Command : uint32_t {
  AudioPlay,
  AudioStop,
  VideoPlay,
  VideoStop,
  DialogStart, // API 3
  DialogNext,
  DialogStop,
  ColliderFit,   // API 6
  ParticleClear, // API 13: removes live particles of this emitter
};
// Only the editor/player calls these callbacks, on its scene thread.
struct HostApi {
  void *context = nullptr;
  bool (*valid)(void *, uint64_t) = nullptr;
  bool (*getTransform)(void *, uint64_t, Transform *) = nullptr;
  bool (*setTransform)(void *, uint64_t, const Transform *) = nullptr;
  uint64_t (*find)(void *, const char *) = nullptr;
  const char *(*name)(void *, uint64_t) = nullptr;
  bool (*keyDown)(void *, const char *) = nullptr;
  void (*log)(void *, const char *) = nullptr;
  // API 2: typed components.
  uint32_t (*kinds)(void *, uint64_t) = nullptr;
  bool (*getFloat)(void *, uint64_t, Prop, float *) = nullptr;
  bool (*setFloat)(void *, uint64_t, Prop, float) = nullptr;
  bool (*getBool)(void *, uint64_t, Prop, bool *) = nullptr;
  bool (*setBool)(void *, uint64_t, Prop, bool) = nullptr;
  bool (*getVec3)(void *, uint64_t, Prop, Vec3 *) = nullptr;
  bool (*setVec3)(void *, uint64_t, Prop, const Vec3 *) = nullptr;
  // The returned text stays valid until the property changes.
  const char *(*getString)(void *, uint64_t, Prop) = nullptr;
  bool (*setString)(void *, uint64_t, Prop, const char *) = nullptr;
  bool (*command)(void *, uint64_t, Command) = nullptr;
  // API 3: true only on the frame the key went down.
  bool (*keyPressed)(void *, const char *) = nullptr;
  // API 7: shared, read-only ScriptableObject loaded from a .ilmeeeasset
  // (project-relative path). Null when missing or of another class. Called
  // with assetContext, not context: assets are owned by NativeScripts.
  const ScriptableObject *(*asset)(void *, const char *path,
                                   const char *className) = nullptr;
  void *assetContext = nullptr;
  // API 8: spawn a .ilmeeeprefab (project-relative path) at `position`
  // (world, or local to `parent` when non-zero). Returns the new root's id,
  // 0 on failure. The copy's scripts Awake now and Start at the end of the
  // frame.
  uint64_t (*instantiate)(void *, const char *path, const Vec3 *position,
                          uint64_t parent) = nullptr;
  // API 8: removes the object and its children at the end of the frame;
  // their scripts get OnDisable + OnDestroy right away and stop updating.
  bool (*destroy)(void *, uint64_t) = nullptr;
  // API 9: calls OnMessage(message, argument, sender) right now on every
  // script of `target` (0 = every object). Returns how many scripts got it.
  int (*sendMessage)(void *, uint64_t sender, uint64_t target,
                     const char *message, const char *argument) = nullptr;
  // API 9: the message being delivered (part 0 text, 1 argument).
  const char *(*messageText)(void *, int part) = nullptr;
  // API 9: mouse cursor (CursorMode values).
  void (*setCursorMode)(void *, int mode) = nullptr;
  int (*cursorMode)(void *) = nullptr;
  // API 9: game clock. Update(dt) receives dt * timeScale; 0 pauses
  // movement, physics, animation and coroutine timers (scripts still run).
  void (*setTimeScale)(void *, float scale) = nullptr;
  float (*timeScale)(void *) = nullptr;
  float (*unscaledDeltaTime)(void *) = nullptr;
  // API 9: ends the game (built game: closes; editor: stops Play).
  void (*quit)(void *) = nullptr;
  // API 9: nearest visible mesh along the ray (triggers, markers and the
  // `ignore` object's subtree are skipped). Direction need not be unit.
  bool (*raycast)(void *, const Vec3 *origin, const Vec3 *direction,
                  float maxDistance, uint64_t ignore,
                  RaycastHit *hit) = nullptr;
  // API 9: saved key/value data (PlayerPrefs). getPref returns null when
  // the key is missing; setPref with a null value deletes it. Written to
  // disk by savePrefs and automatically when the game stops.
  const char *(*getPref)(void *, const char *key) = nullptr;
  bool (*setPref)(void *, const char *key, const char *value) = nullptr;
  bool (*savePrefs)(void *) = nullptr;
  // API 9: writable per-game folder (desktop: ~/.ilmeeeengine/saves/<game>,
  // Android: the app's internal files dir). Always exists.
  const char *(*dataPath)(void *) = nullptr;
  // API 10: moves the object by `delta` (world units) but stops at solid
  // colliders and slides along them (character-controller style). Returns
  // true when something blocked part of the move.
  bool (*moveAndSlide)(void *, uint64_t id, const Vec3 *delta) = nullptr;
  // API 11: opens another scene at the end of the frame, after a fade to
  // black of `fadeSeconds` (0 = at once). `scene` is its name under scenes/
  // or its project-relative path. False (logged) when there is no such scene.
  bool (*loadScene)(void *, const char *scene, float fadeSeconds) = nullptr;
  // API 11: project-relative path of the scene being played.
  const char *(*currentScene)(void *) = nullptr;
  // API 11: plays a .ilmeeecinematic by name (under cinematics/) or path,
  // replacing the one that plays. False (logged) when it cannot be loaded.
  bool (*playCinematic)(void *, const char *cinematic) = nullptr;
  // API 11: ends the cinematic; `finish` jumps to its end first (objects in
  // their final place, remaining events sent, next scene opened).
  void (*stopCinematic)(void *, bool finish) = nullptr;
  bool (*cinematicPlaying)(void *) = nullptr;
  // API 12: blend shapes of a character. The name at `index`, null past the
  // end; `expressions` lists the expression presets instead.
  const char *(*characterName)(void *, uint64_t id, bool expressions,
                               int index) = nullptr;
  bool (*getBlendShape)(void *, uint64_t id, const char *name,
                        float *weight) = nullptr;
  // `easing`: CharacterGameObject::Easing. Duration 0 = at once.
  bool (*setBlendShape)(void *, uint64_t id, const char *name, float weight,
                        float duration, int easing) = nullptr;
  // A null name returns to the saved face.
  bool (*setExpression)(void *, uint64_t id, const char *name, float duration,
                        int easing) = nullptr;
  // API 12: plays a clip over the object's Animation component, blending in
  // over `fade` seconds. A null clip stops it.
  bool (*playAnimation)(void *, uint64_t id, const char *clip, bool loop,
                        float fade) = nullptr;
  // API 13: named settings, e.g. "audio.pitch" of an object, or with id 0 a
  // scene-wide one ("audio.music.lowPass"). `values` holds 1, 3 or 4 numbers
  // (bool = 0/1). Changes fade over `duration` seconds and are undone when
  // the editor stops Play. getParam returns how many numbers it wrote, 0
  // when there is no such setting.
  bool (*setParam)(void *, uint64_t id, const char *name, const float *values,
                   int count, float duration, int easing) = nullptr;
  int (*getParam)(void *, uint64_t id, const char *name,
                  float values[4]) = nullptr;
};
// How a fade moves (API 13; the same values as CharacterGameObject::Easing).
enum class Easing { Linear = 0, EaseIn = 1, EaseOut = 2, EaseInOut = 3 };
// Reads and fades the named settings of one object or of the scene.
class Settings {
public:
  Settings() = default;
  Settings(const HostApi *host, uint64_t id) : host_(host), id_(id) {}
  float Get(const std::string &name) const {
    float v[4] = {};
    if (host_ && host_->getParam)
      host_->getParam(host_->context, id_, name.c_str(), v);
    return v[0];
  }
  Vec3 GetVec3(const std::string &name) const {
    float v[4] = {};
    if (host_ && host_->getParam)
      host_->getParam(host_->context, id_, name.c_str(), v);
    return {v[0], v[1], v[2]};
  }
  bool Set(const std::string &name, float value) const {
    return Fade(name, value, 0.0f);
  }
  bool Set(const std::string &name, Vec3 value) const {
    return Fade(name, value, 0.0f);
  }
  // False (logged once) when there is no such setting.
  bool Fade(const std::string &name, float value, float seconds,
            Easing easing = Easing::Linear) const {
    return Send(name, &value, 1, seconds, easing);
  }
  bool Fade(const std::string &name, Vec3 value, float seconds,
            Easing easing = Easing::Linear) const {
    const float v[] = {value.x, value.y, value.z};
    return Send(name, v, 3, seconds, easing);
  }

private:
  bool Send(const std::string &name, const float *v, int count, float seconds,
            Easing easing) const {
    return host_ && host_->setParam &&
           host_->setParam(host_->context, id_, name.c_str(), v, count,
                           seconds, static_cast<int>(easing));
  }
  const HostApi *host_ = nullptr;
  uint64_t id_ = 0;
};
class GameObject {
public:
  GameObject() = default;
  GameObject(uint64_t id, const HostApi *host) : id_(id), host_(host) {}
  uint64_t Id() const { return id_; }
  bool IsValid() const {
    return host_ && host_->valid && host_->valid(host_->context, id_);
  }
  std::string Name() const {
    if (!IsValid() || !host_->name)
      return {};
    const char *value = host_->name(host_->context, id_);
    return value ? value : "";
  }
  Transform GetTransform() const {
    Transform value;
    if (host_ && host_->getTransform)
      host_->getTransform(host_->context, id_, &value);
    return value;
  }
  bool SetTransform(const Transform &value) const {
    return host_ && host_->setTransform &&
           host_->setTransform(host_->context, id_, &value);
  }
  Vec3 GetPosition() const { return GetTransform().position; }
  bool SetPosition(Vec3 position) const {
    auto value = GetTransform();
    value.position = position;
    return SetTransform(value);
  }
  bool Translate(Vec3 delta) const {
    return SetPosition(GetPosition() + delta);
  }
  // API 10: Translate that cannot pass through solid colliders (walls,
  // Mesh colliders, ...). Use it for NPCs/enemies moved by scripts. Uses
  // the object's own collider, or a capsule around its mesh. A level move
  // (delta.y == 0) keeps the height. Returns true when it hit something.
  bool MoveAndSlide(Vec3 delta) const {
    return host_ && host_->moveAndSlide &&
           host_->moveAndSlide(host_->context, id_, &delta);
  }
  GameObject Find(const std::string &name) const {
    return {host_ && host_->find ? host_->find(host_->context, name.c_str())
                                 : 0,
            host_};
  }
  bool Is(ObjectKind kind) const {
    return host_ && host_->kinds &&
           (host_->kinds(host_->context, id_) & static_cast<uint32_t>(kind));
  }
  // Typed view, e.g. target.Get().As<AudioGameObject>(). Check IsValid():
  // it is false when the object lacks that component.
  template <class T> T As() const { return T(*this); }
  // API 9: hide/show the object (any scene object; it keeps colliding).
  bool IsVisible() const { return GetBool(Prop::ObjectVisible); }
  bool SetVisible(bool visible) const {
    return SetBool(Prop::ObjectVisible, visible);
  }
  // API 9: material colour multiplier, {1,1,1} = the original colours.
  Vec3 GetTint() const { return GetVec3(Prop::ObjectTint); }
  bool SetTint(Vec3 rgb) const { return SetVec3(Prop::ObjectTint, rgb); }
  // API 13: glides material tint over `seconds` (restored on Stop).
  bool TintTo(Vec3 rgb, float seconds, Easing easing = Easing::Linear) const {
    return GetSettings().Fade("tint", rgb, seconds, easing);
  }
  // API 13: this object's fadeable settings by name ("audio.pitch", ...).
  // The typed objects have a method for each; see docs/ScriptingAPI.md.
  Settings GetSettings() const { return {host_, id_}; }

protected:
  const HostApi *Host() const { return host_; }
  float GetFloat(Prop prop) const {
    float value = 0;
    if (host_ && host_->getFloat)
      host_->getFloat(host_->context, id_, prop, &value);
    return value;
  }
  bool SetFloat(Prop prop, float value) const {
    return host_ && host_->setFloat &&
           host_->setFloat(host_->context, id_, prop, value);
  }
  bool GetBool(Prop prop) const {
    bool value = false;
    if (host_ && host_->getBool)
      host_->getBool(host_->context, id_, prop, &value);
    return value;
  }
  bool SetBool(Prop prop, bool value) const {
    return host_ && host_->setBool &&
           host_->setBool(host_->context, id_, prop, value);
  }
  Vec3 GetVec3(Prop prop) const {
    Vec3 value;
    if (host_ && host_->getVec3)
      host_->getVec3(host_->context, id_, prop, &value);
    return value;
  }
  bool SetVec3(Prop prop, Vec3 value) const {
    return host_ && host_->setVec3 &&
           host_->setVec3(host_->context, id_, prop, &value);
  }
  std::string GetString(Prop prop) const {
    const char *value =
        host_ && host_->getString ? host_->getString(host_->context, id_, prop)
                                  : nullptr;
    return value ? value : "";
  }
  bool SetString(Prop prop, const std::string &value) const {
    return host_ && host_->setString &&
           host_->setString(host_->context, id_, prop, value.c_str());
  }
  bool Run(Command command) const {
    return host_ && host_->command &&
           host_->command(host_->context, id_, command);
  }

private:
  uint64_t id_ = 0;
  const HostApi *host_ = nullptr;
};
class GameObjectRef {
public:
  uint64_t id = 0; // serialized identity, never a mesh index or raw pointer
  GameObject Get() const { return {id, host_}; }
  bool IsValid() const { return Get().IsValid(); }
  void Bind(const HostApi *host) { host_ = host; }

private:
  const HostApi *host_ = nullptr;
};
// Inspector field that resolves to a typed object: ObjectRef<AudioGameObject>.
template <class T> class ObjectRef : public GameObjectRef {
public:
  T Get() const { return GameObjectRef::Get().template As<T>(); }
  bool IsValid() const { return Get().IsValid(); }
};
// Inspector field holding a .ilmeeeasset path; see AssetRef<T>.
class AssetRefBase {
public:
  std::string path; // serialized identity: project-relative asset path
  bool IsSet() const { return !path.empty(); }
  void Bind(const HostApi *host) { host_ = host; }

protected:
  const ScriptableObject *Resolve(const char *className) const {
    return host_ && host_->asset && !path.empty()
               ? host_->asset(host_->assetContext, path.c_str(), className)
               : nullptr;
  }
  // Logged once per field: `->` was used while Get() is null.
  void ReportMissing(const char *className) const {
    if (reported_ || !host_ || !host_->log)
      return;
    reported_ = true;
    const std::string message =
        "[ERROR] AssetRef<" + std::string(className) + "> " +
        (path.empty() ? std::string("is not assigned")
                      : "'" + path + "' could not be loaded") +
        "; using default values. Check IsValid() or Get() before ->.";
    host_->log(host_->context, message.c_str());
  }

private:
  const HostApi *host_ = nullptr;
  mutable bool reported_ = false;
};
// Inspector field that resolves to a shared data asset:
// AssetRef<EnemyStats> stats;  ...  if (auto *s = stats.Get()) s->maxHp;
// T must use ILMEEE_SCRIPTABLE_OBJECT(T). The asset is loaded on first Get()
// during Play and is read-only (the same instance is shared by every user).
// `stats->maxHp` never dereferences null: an unassigned or broken asset
// logs one error and reads a default-constructed T instead.
template <class T> class AssetRef : public AssetRefBase {
public:
  const T *Get() const {
    const ScriptableObject *base = Resolve(T::kAssetClass);
    return base ? static_cast<const T *>(base) : nullptr;
  }
  bool IsValid() const { return Get() != nullptr; }
  const T *operator->() const {
    if (const T *value = Get())
      return value;
    ReportMissing(T::kAssetClass);
    static const T fallback{};
    return &fallback;
  }
};
// Accepted class of a PrefabRef field (stored like an Asset value).
inline constexpr const char *kPrefabAssetClass = "ilmeee.Prefab";
// Inspector field holding a .ilmeeeprefab path (API 8), for
// Component::Instantiate(prefab, position).
class PrefabRef : public AssetRefBase {
public:
  bool IsValid() const { return IsSet(); }
};
} // namespace ilmeee::script
using GameObjectRef = ilmeee::script::GameObjectRef;
