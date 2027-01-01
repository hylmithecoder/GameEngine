#include "../../../include/core_engine/NativeScriptScene.hpp"
#include "../../../include/core_engine/DialogSystem.hpp"
#include "../../../include/core_engine/GameUI.hpp"
#include "../../../include/core_engine/MediaSystem.hpp"
#include "../../../include/core_engine/Physics.hpp"
#include "../../../include/core_engine/SceneRenderer.hpp"
#include "../../../include/core_engine/SceneLoader.hpp"
#include "../../../include/core_engine/SceneRuntime.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

namespace ilmeee {
namespace {
int Find(void *opaque, uint64_t id) {
  const auto *renderer =
      static_cast<NativeScriptSceneContext *>(opaque)->renderer;
  if (!renderer || !id)
    return -1;
  for (size_t i = 0; i < renderer->meshes3d.size(); ++i)
    if (renderer->meshes3d[i].objectId == id)
      return static_cast<int>(i);
  return -1;
}
// Mesh indices of `root` and everything below it.
std::vector<size_t> Subtree(const SceneRenderer &renderer, size_t root) {
  std::vector<size_t> out;
  for (size_t i = 0; i < renderer.meshes3d.size(); ++i)
    if (renderer.IsMesh3DInSubtree(i, root))
      out.push_back(i);
  return out;
}
void SceneLog(NativeScriptSceneContext &context, const std::string &message) {
  if (context.log)
    context.log(message);
}
// Loaded once per path per Play; null (warned once) when unusable.
std::shared_ptr<const IlmeeeScene> LoadPrefabCached(
    NativeScriptSceneContext &context, const std::string &path) {
  namespace fs = std::filesystem;
  const std::string key = fs::path(path).lexically_normal().generic_string();
  if (const auto it = context.prefabs.find(key); it != context.prefabs.end())
    return it->second;
  const auto fail = [&](const std::string &why) {
    if (context.failedPrefabs.insert(key).second)
      SceneLog(context, "[ERROR] [Scripts] Instantiate '" + key + "': " + why);
    return nullptr;
  };
  if (context.failedPrefabs.contains(key))
    return nullptr;
  if (!IsPrefabPath(key))
    return fail("not a " + std::string(kPrefabExtension) + " file");
  std::error_code ec;
  const fs::path root = fs::weakly_canonical(context.projectRoot, ec);
  const fs::path file = fs::weakly_canonical(context.projectRoot / key, ec);
  const auto rel = file.lexically_relative(root).generic_string();
  if (ec || fs::path(key).is_absolute() || rel.empty() ||
      rel.rfind("..", 0) == 0)
    return fail("path must be inside the project");
  auto prefab = std::make_shared<IlmeeeScene>();
  if (!LoadPrefab(file.string(), *prefab))
    return fail("missing or not a valid prefab");
  context.prefabs.emplace(key, prefab);
  return prefab;
}
// prefs.txt: one "key<TAB>value" per line; \\, \t and \n escaped.
std::string EscapePref(const std::string &text) {
  std::string out;
  for (const char c : text) {
    if (c == '\\') out += "\\\\";
    else if (c == '\t') out += "\\t";
    else if (c == '\n') out += "\\n";
    else if (c != '\r') out += c;
  }
  return out;
}
std::string UnescapePref(const std::string &text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\\' && i + 1 < text.size()) {
      const char n = text[++i];
      out += n == 't' ? '\t' : n == 'n' ? '\n' : n;
    } else {
      out += text[i];
    }
  }
  return out;
}
void LoadPrefs(NativeScriptSceneContext &context) {
  if (context.prefsLoaded)
    return;
  context.prefsLoaded = true;
  context.prefs.clear();
  if (context.dataDir.empty())
    return;
  std::ifstream in(context.dataDir / "prefs.txt", std::ios::binary);
  std::string line;
  while (std::getline(in, line)) {
    const auto tab = line.find('\t');
    if (tab == std::string::npos)
      continue;
    context.prefs[UnescapePref(line.substr(0, tab))] =
        UnescapePref(line.substr(tab + 1));
  }
}
UiElement *FindUi(void *opaque, uint64_t id) {
  auto *ui = static_cast<NativeScriptSceneContext *>(opaque)->ui;
  return ui ? FindUiElement(*ui, id) : nullptr;
}
// IsKeyDown / IsKeyPressed names, as bits so the previous frame fits in a word.
bool SameName(const char *a, const char *b) { // ASCII case-insensitive
  for (; *a && *b; ++a, ++b)
    if (std::tolower((unsigned char)*a) != std::tolower((unsigned char)*b))
      return false;
  return *a == *b;
}
uint32_t KeyBit(const char *key) {
  static const char *const names[] = {"W", "S", "A", "D", "Space", "E", "Enter"};
  for (uint32_t i = 0; i < std::size(names); ++i)
    if (SameName(key, names[i]))
      return 1u << i;
  return SameName(key, "Interact") ? 1u << 5 : 0u;
}
uint32_t KeyBits(const MovementInput *input) {
  if (!input)
    return 0;
  return (input->forward ? 1u : 0u) | (input->backward ? 2u : 0u) |
         (input->left ? 4u : 0u) | (input->right ? 8u : 0u) |
         (input->jump ? 16u : 0u) | (input->interact ? 32u : 0u) |
         (input->submit ? 64u : 0u);
}
script::Vec3 ToScript(glm::vec3 value) { return {value.x, value.y, value.z}; }
glm::vec3 ToEngine(script::Vec3 value) { return {value.x, value.y, value.z}; }
bool Finite(script::Vec3 value) {
  return std::isfinite(value.x) && std::isfinite(value.y) &&
         std::isfinite(value.z);
}
using script::ObjectKind;
using script::Prop;
uint32_t Kinds(const SceneRenderer::Mesh3D &mesh) {
  uint32_t kinds = 0;
  if (mesh.isWorldText) kinds |= static_cast<uint32_t>(ObjectKind::WorldText);
  if (mesh.isLight)
    kinds |= static_cast<uint32_t>(ObjectKind::Light);
  if (mesh.isCamera)
    kinds |= static_cast<uint32_t>(ObjectKind::Camera);
  // A disabled component still counts, so scripts can enable it again.
  if (mesh.isAudioEmitter || mesh.audio.enabled || !mesh.audio.clip.empty())
    kinds |= static_cast<uint32_t>(ObjectKind::Audio);
  if (mesh.video.enabled || !mesh.video.clip.empty())
    kinds |= static_cast<uint32_t>(ObjectKind::Video);
  if (mesh.dialog.enabled || !mesh.dialog.lines.empty() ||
      !mesh.dialog.file.empty())
    kinds |= static_cast<uint32_t>(ObjectKind::Dialog);
  if (!mesh.isLight && !mesh.isCamera) {
    if (mesh.hasPhysics || (mesh.movable && !mesh.movementScript.empty()))
      kinds |= static_cast<uint32_t>(ObjectKind::Physics);
    if (mesh.collider.enabled)
      kinds |= static_cast<uint32_t>(ObjectKind::Collider);
  }
  if (!mesh.skeleton.empty() || !mesh.morphs.empty())
    kinds |= static_cast<uint32_t>(ObjectKind::Character);
  if (mesh.particle.enabled ||
      !(mesh.particle == ParticleEmitterComponent{}))
    kinds |= static_cast<uint32_t>(ObjectKind::Particle);
  return kinds;
}
ObjectKind KindOf(Prop prop) {
  if (prop <= Prop::AudioPlaying)
    return ObjectKind::Audio;
  if (prop <= Prop::VideoPlaying)
    return ObjectKind::Video;
  if (prop <= Prop::LightType)
    return ObjectKind::Light;
  if (prop <= Prop::CameraFar)
    return ObjectKind::Camera;
  if (prop <= Prop::UiClicked)
    return ObjectKind::Ui;
  if (prop <= Prop::DialogLine) return ObjectKind::Dialog;
  if (prop <= Prop::TextAlignment) return ObjectKind::WorldText;
  if (prop <= Prop::PhysicsGrounded) return ObjectKind::Physics;
  if (prop <= Prop::ObjectTint) return ObjectKind::Collider;
  if (prop <= Prop::CharacterExpression) return ObjectKind::Character;
  return ObjectKind::Dialog;
}
bool IsUi(Prop prop) { return KindOf(prop) == ObjectKind::Ui; }
// The Dialog line/speaker, only while `mesh` owns the open dialog.
const DialogLine *OpenLine(void *ctx, const SceneRenderer::Mesh3D &mesh) {
  const auto *dialog = static_cast<NativeScriptSceneContext *>(ctx)->dialog;
  return dialog && dialog->Owner() == mesh.objectId ? dialog->CurrentLine()
                                                    : nullptr;
}
glm::vec3 Rgb(const ImVec4 &color) { return {color.x, color.y, color.z}; }
// The mesh owning `id` when it carries the component `prop` belongs to.
SceneRenderer::Mesh3D *Owner(void *ctx, uint64_t id, Prop prop) {
  const int index = Find(ctx, id);
  if (index < 0)
    return nullptr;
  auto &mesh =
      static_cast<NativeScriptSceneContext *>(ctx)->renderer->meshes3d[index];
  if ((prop == Prop::PhysicsEnabled || prop == Prop::ColliderEnabled) &&
      !mesh.isLight && !mesh.isCamera)
    return &mesh;
  return Kinds(mesh) & static_cast<uint32_t>(KindOf(prop)) ? &mesh : nullptr;
}
float *FloatField(SceneRenderer::Mesh3D &mesh, Prop prop) {
  switch (prop) {
  case Prop::AudioVolume:
    return &mesh.audio.volume;
  case Prop::AudioMinDistance:
    return &mesh.audio.minDistance;
  case Prop::AudioMaxDistance:
    return &mesh.audio.maxDistance;
  case Prop::VideoVolume:
    return &mesh.video.volume;
  case Prop::LightIntensity:
    return &mesh.lightIntensity;
  case Prop::LightRange:
    return &mesh.lightRange;
  case Prop::LightSpotAngle:
    return &mesh.lightSpotAngle;
  case Prop::CameraFov:
    return &mesh.camFov;
  case Prop::CameraOrthoSize:
    return &mesh.camOrthoSize;
  case Prop::CameraNear:
    return &mesh.camNear;
  case Prop::CameraFar:
    return &mesh.camFar;
  case Prop::DialogRange:
    return &mesh.dialog.range;
  case Prop::DialogSpeed:
    return &mesh.dialog.charsPerSecond;
  case Prop::TextSize:
    return &mesh.worldText.size;
  case Prop::TextAlpha:
    return &mesh.worldText.color.a;
  case Prop::PhysicsMass:
    return &mesh.mass;
  case Prop::PhysicsDrag:
    return &mesh.drag;
  case Prop::PhysicsGravityY:
    return &mesh.gravityY;
  case Prop::ColliderRadius:
    return &mesh.collider.radius;
  case Prop::ColliderHeight:
    return &mesh.collider.height;
  case Prop::ColliderFriction:
    return &mesh.collider.friction;
  case Prop::ColliderBounciness:
    return &mesh.collider.bounciness;
  case Prop::CharacterSpeed:
    return &mesh.bodySpeed;
  default:
    return nullptr;
  }
}
bool *BoolField(SceneRenderer::Mesh3D &mesh, Prop prop) {
  switch (prop) {
  case Prop::AudioEnabled:
    return &mesh.audio.enabled;
  case Prop::AudioLoop:
    return &mesh.audio.loop;
  case Prop::AudioPlayOnStart:
    return &mesh.audio.playOnStart;
  case Prop::AudioSpatial:
    return &mesh.audio.spatial;
  case Prop::VideoEnabled:
    return &mesh.video.enabled;
  case Prop::VideoLoop:
    return &mesh.video.loop;
  case Prop::VideoPlayOnStart:
    return &mesh.video.playOnStart;
  case Prop::VideoUnlit:
    return &mesh.video.unlit;
  case Prop::DialogEnabled:
    return &mesh.dialog.enabled;
  case Prop::TextVisible:
    return &mesh.worldText.visible;
  case Prop::PhysicsEnabled:
    return &mesh.hasPhysics;
  case Prop::PhysicsUseGravity:
    return &mesh.useGravity;
  case Prop::PhysicsKinematic:
    return &mesh.isKinematic;
  case Prop::ColliderEnabled:
    return &mesh.collider.enabled;
  case Prop::ColliderTrigger:
    return &mesh.collider.isTrigger;
  default:
    return nullptr;
  }
}
std::string *StringField(SceneRenderer::Mesh3D &mesh, Prop prop) {
  if (prop == Prop::AudioClip)
    return &mesh.audio.clip;
  if (prop == Prop::VideoClip)
    return &mesh.video.clip;
  if (prop == Prop::DialogScript)
    return &mesh.dialog.lines;
  if (prop == Prop::TextContent)
    return &mesh.worldText.text;
  return nullptr;
}
std::string *UiStringField(UiElement &e, Prop prop) {
  switch (prop) {
  case Prop::UiText:
    return &e.text;
  case Prop::UiImage:
    return &e.imagePath;
  case Prop::UiAction:
    return &e.action;
  default:
    return nullptr;
  }
}
// Mesh index of a character (bones or blend shapes), else -1.
int FindCharacter(void *ctx, uint64_t id) {
  const int index = Find(ctx, id);
  return index >= 0 && static_cast<NativeScriptSceneContext *>(ctx)
                           ->renderer->IsCharacter((size_t)index)
             ? index : -1;
}
SceneRenderer::BodyStatus CharacterStatus(void *ctx, const SceneRenderer::Mesh3D &mesh) {
  const auto *renderer = static_cast<NativeScriptSceneContext *>(ctx)->renderer;
  return renderer->GetBodyStatus((size_t)(&mesh - renderer->meshes3d.data()));
}
FaceEasing ToEasing(int easing) {
  return easing >= 0 && easing <= 3 ? static_cast<FaceEasing>(easing)
                                    : FaceEasing::EaseInOut;
}
// Once per Play: scripts often call these every frame.
void CharacterWarning(NativeScriptSceneContext &context, const std::string &object,
                      const char *call, const std::string &why) {
  const std::string text = object + ": " + call + ": " + why;
  if (context.characterWarnings.insert(text).second)
    SceneLog(context, "[WARNING] [Scripts] " + text);
}
} // namespace
script::HostApi ScriptSceneHost(NativeScriptSceneContext &context) {
  script::HostApi host;
  host.context = &context;
  host.valid = [](void *ctx, uint64_t id) {
    return Find(ctx, id) >= 0 || FindUi(ctx, id) != nullptr;
  };
  host.getTransform = [](void *ctx, uint64_t id, script::Transform *out) {
    const int index = Find(ctx, id);
    if (index < 0) {
      // UI elements: position is x, y from the anchor in reference pixels.
      const UiElement *e = FindUi(ctx, id);
      if (e)
        *out = {{e->x, e->y, 0}, {}, {1, 1, 1}};
      return e != nullptr;
    }
    const auto *renderer =
        static_cast<NativeScriptSceneContext *>(ctx)->renderer;
    *out = {ToScript(renderer->GetMesh3DPosition(index)),
            ToScript(renderer->GetMesh3DRotation(index)),
            ToScript(renderer->GetMesh3DScale(index))};
    return true;
  };
  host.setTransform = [](void *ctx, uint64_t id,
                         const script::Transform *value) {
    const int index = Find(ctx, id);
    if (!Finite(value->position) || !Finite(value->rotation) ||
        !Finite(value->scale))
      return false;
    if (index < 0) {
      UiElement *e = FindUi(ctx, id);
      if (e) {
        e->x = value->position.x;
        e->y = value->position.y;
      }
      return e != nullptr;
    }
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    auto *renderer = context.renderer;
    const glm::vec3 before = renderer->GetMesh3DPosition((size_t)index);
    renderer->SetMesh3DTransform(index, ToEngine(value->position),
                                 ToEngine(value->rotation),
                                 ToEngine(value->scale));
    // Moving a Movement Script character (e.g. into a hiding spot) is a
    // teleport: forget its fall speed / ground height so the controller
    // does not pull it back.
    const auto &mesh = renderer->meshes3d[(size_t)index];
    if (context.movement && mesh.movable && !mesh.movementScript.empty() &&
        before != ToEngine(value->position))
      context.movement->Teleport((size_t)index, value->position.y);
    return true;
  };
  host.find = [](void *ctx, const char *name) -> uint64_t {
    const auto *renderer =
        static_cast<NativeScriptSceneContext *>(ctx)->renderer;
    if (renderer)
      for (const auto &mesh : renderer->meshes3d)
        if (mesh.displayName == name)
          return mesh.objectId;
    if (const auto *ui = static_cast<NativeScriptSceneContext *>(ctx)->ui)
      for (const auto &element : ui->elements)
        if (element.id == name)
          return element.objectId;
    return 0;
  };
  host.name = [](void *ctx, uint64_t id) -> const char * {
    const int index = Find(ctx, id);
    const auto *renderer =
        static_cast<NativeScriptSceneContext *>(ctx)->renderer;
    if (index >= 0)
      return renderer->meshes3d[index].displayName.c_str();
    const UiElement *e = FindUi(ctx, id);
    return e ? e->id.c_str() : "";
  };
  // Any keyboard key / mouse button by name (InputKeySlots), plus the
  // legacy action names that also follow on-screen sticks and buttons
  // (W/A/S/D, Space, E/Interact, Enter).
  host.keyDown = [](void *ctx, const char *key) {
    const auto *input = static_cast<NativeScriptSceneContext *>(ctx)->input;
    if (!key || !input)
      return false;
    if (KeyBits(input) & KeyBit(key))
      return true;
    for (const int slot : InputKeySlots(key))
      if (input->keys.test((size_t)slot))
        return true;
    return false;
  };
  host.keyPressed = [](void *ctx, const char *key) {
    const auto *context = static_cast<NativeScriptSceneContext *>(ctx);
    if (!key || !context->input)
      return false;
    const uint32_t bit = KeyBit(key);
    if ((KeyBits(context->input) & bit) && !(context->previousKeys & bit))
      return true;
    for (const int slot : InputKeySlots(key))
      if (context->input->keys.test((size_t)slot) &&
          !context->previousKeySet.test((size_t)slot))
        return true;
    return false;
  };
  host.log = [](void *ctx, const char *message) {
    const auto &log = static_cast<NativeScriptSceneContext *>(ctx)->log;
    if (log)
      log(std::string("[Script] ") + message);
  };
  host.kinds = [](void *ctx, uint64_t id) -> uint32_t {
    const int index = Find(ctx, id);
    if (index < 0) {
      const auto *element = FindUi(ctx, id);
      if (!element) return 0u;
      uint32_t kinds = static_cast<uint32_t>(ObjectKind::Ui);
      if (element->kind == UiKind::Text) kinds |= static_cast<uint32_t>(ObjectKind::UiText);
      if (element->kind == UiKind::Image) kinds |= static_cast<uint32_t>(ObjectKind::UiImage);
      if (element->kind == UiKind::Button) kinds |= static_cast<uint32_t>(ObjectKind::UiButton);
      return kinds;
    }
    return Kinds(static_cast<NativeScriptSceneContext *>(ctx)
                                 ->renderer->meshes3d[index]);
  };
  host.getFloat = [](void *ctx, uint64_t id, Prop prop, float *out) {
    if (IsUi(prop)) {
      const UiElement *e = FindUi(ctx, id);
      if (!e)
        return false;
      if (prop == Prop::UiFontSize)
        *out = e->fontSize;
      else if (prop == Prop::UiAlpha)
        *out = e->color.w;
      else if (prop == Prop::UiBackgroundAlpha)
        *out = e->background.w;
      else
        return false;
      return true;
    }
    auto *mesh = Owner(ctx, id, prop);
    if (!mesh)
      return false;
    if (prop == Prop::DialogLineIndex) {
      const auto *dialog = static_cast<NativeScriptSceneContext *>(ctx)->dialog;
      *out = dialog && dialog->Owner() == mesh->objectId
                 ? static_cast<float>(dialog->LineIndex())
                 : -1.0f;
      return true;
    }
    if (prop == Prop::LightType) {
      *out = static_cast<float>(mesh->lightType);
      return true;
    }
    if (prop == Prop::TextAlignment) {
      *out = static_cast<float>(mesh->worldText.alignment);
      return true;
    }
    if (prop == Prop::ColliderShape) {
      *out = static_cast<float>(mesh->collider.shape);
      return true;
    }
    if (prop == Prop::CharacterTime || prop == Prop::CharacterLength) {
      const auto status = CharacterStatus(ctx, *mesh);
      *out = prop == Prop::CharacterTime ? status.time : status.length;
      return true;
    }
    if (prop == Prop::DialogChoiceCount) {
      const auto *dialog = static_cast<NativeScriptSceneContext *>(ctx)->dialog;
      *out = dialog && dialog->Owner() == mesh->objectId
                 ? static_cast<float>(dialog->ActiveChoices().size())
                 : 0.0f;
      return true;
    }
    const float *field = FloatField(*mesh, prop);
    if (field)
      *out = *field;
    return field != nullptr;
  };
  host.setFloat = [](void *ctx, uint64_t id, Prop prop, float value) {
    if (!std::isfinite(value))
      return false;
    if (IsUi(prop)) {
      UiElement *e = FindUi(ctx, id);
      if (!e)
        return false;
      if (prop == Prop::UiFontSize)
        e->fontSize = std::clamp(value, 1.0f, 512.0f);
      else if (prop == Prop::UiAlpha)
        e->color.w = std::clamp(value, 0.0f, 1.0f);
      else if (prop == Prop::UiBackgroundAlpha)
        e->background.w = std::clamp(value, 0.0f, 1.0f);
      else
        return false;
      return true;
    }
    auto *mesh = Owner(ctx, id, prop);
    if (!mesh)
      return false;
    if (prop == Prop::LightType) {
      if (value < 0 || value > 2)
        return false;
      mesh->lightType = static_cast<int>(value);
      return true;
    }
    if (prop == Prop::DialogChoose) {
      auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
      if (!context.dialog || !context.renderer || !context.ui ||
          context.dialog->Owner() != mesh->objectId)
        return false;
      return context.dialog->Choose(*context.renderer, *context.ui,
                                    static_cast<int>(std::lround(value)));
    }
    float *field = FloatField(*mesh, prop);
    if (prop == Prop::AudioVolume || prop == Prop::LightIntensity ||
        prop == Prop::LightRange || prop == Prop::LightSpotAngle) {
      // The newest call wins over a fade that is still running.
      auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
      const char *param =
          prop == Prop::AudioVolume      ? "audio.volume"
          : prop == Prop::LightIntensity ? "light.intensity"
          : prop == Prop::LightRange     ? "light.range"
                                         : "light.spotAngle";
      context.fader.Touch(*context.renderer, id, param);
    }
    if (prop == Prop::TextAlignment) {
      if (value < 0 || value > 2 || std::floor(value) != value) return false;
      mesh->worldText.alignment = static_cast<int>(value);
      return true;
    }
    if (prop == Prop::ColliderShape) {
      if (value < 0 || value > 3 || std::floor(value) != value) return false;
      mesh->collider.shape =
          static_cast<ColliderShape>(static_cast<uint32_t>(value));
      return true;
    }
    if (!field)
      return false;
    if (prop == Prop::PhysicsMass) {
      if (value <= 0.0f) return false;
      value = std::clamp(value, 0.001f, 100000.0f);
    } else if (prop == Prop::PhysicsDrag) {
      if (value < 0.0f) return false;
      value = std::clamp(value, 0.0f, 1000.0f);
    } else if (prop == Prop::PhysicsGravityY) {
      value = std::clamp(value, -1000.0f, 1000.0f);
    } else if (prop == Prop::ColliderRadius || prop == Prop::ColliderHeight) {
      if (value < 0.0f) return false;
      value = std::clamp(value, 0.0f, 10000.0f);
    } else if (prop == Prop::ColliderFriction ||
               prop == Prop::ColliderBounciness) {
      if (value < 0.0f || value > 1.0f) return false;
      value = std::clamp(value, 0.0f, 1.0f);
    } else if (prop == Prop::CharacterSpeed) {
      value = std::clamp(value, 0.0f, 10.0f);
    } else if (prop == Prop::TextSize)
      value = std::clamp(value, 0.001f, 100.0f);
    else if (prop == Prop::TextAlpha)
      value = std::clamp(value, 0.0f, 1.0f);
    else if (prop == Prop::CameraFov)
      value = std::clamp(value, 1.0f, 179.0f);
    else if (prop == Prop::CameraNear)
      value = std::max(value, 0.001f);
    else if (prop == Prop::LightSpotAngle)
      value = std::clamp(value, 0.0f, 179.0f);
    else
      value = std::max(value, 0.0f);
    *field = value;
    return true;
  };
  host.getBool = [](void *ctx, uint64_t id, Prop prop, bool *out) {
    const auto *context = static_cast<NativeScriptSceneContext *>(ctx);
    if (prop == Prop::ObjectVisible) {
      const int index = Find(ctx, id);
      if (index < 0) return false;
      *out = context->renderer->meshes3d[index].visible;
      return true;
    }
    if (IsUi(prop)) {
      const UiElement *e = FindUi(ctx, id);
      if (!e)
        return false;
      if (prop == Prop::UiVisible) {
        *out = e->visible;
      } else if (prop == Prop::UiClicked) {
        const auto *input = context->input;
        *out = input && std::find(input->uiPressed.begin(),
                                  input->uiPressed.end(),
                                  id) != input->uiPressed.end();
      } else {
        return false;
      }
      return true;
    }
    auto *mesh = Owner(ctx, id, prop);
    if (!mesh)
      return false;
    if (prop == Prop::DialogTalking) {
      *out = context->dialog && context->dialog->Owner() == mesh->objectId;
      return true;
    }
    if (prop == Prop::CharacterPlaying) {
      *out = CharacterStatus(ctx, *mesh).playing;
      return true;
    }
    const auto index =
        static_cast<size_t>(mesh - context->renderer->meshes3d.data());
    if (prop == Prop::AudioPlaying || prop == Prop::VideoPlaying) {
      *out = context->media && (prop == Prop::AudioPlaying
                                    ? context->media->IsAudioPlaying(
                                          *context->renderer, index)
                                    : context->media->IsVideoPlaying(
                                          *context->renderer, index));
      return true;
    }
    if (prop == Prop::PhysicsGrounded) {
      *out = context->physics && context->physics->IsGrounded(index);
      return true;
    }
    if (prop == Prop::CameraOrthographic) {
      *out = mesh->camProjection == 1;
      return true;
    }
    const bool *field = BoolField(*mesh, prop);
    if (field)
      *out = *field;
    return field != nullptr;
  };
  host.setBool = [](void *ctx, uint64_t id, Prop prop, bool value) {
    if (prop == Prop::ObjectVisible) {
      const int index = Find(ctx, id);
      if (index < 0) return false;
      static_cast<NativeScriptSceneContext *>(ctx)
          ->renderer->meshes3d[index].visible = value;
      return true;
    }
    if (prop == Prop::UiVisible) {
      UiElement *e = FindUi(ctx, id);
      if (e)
        e->visible = value;
      return e != nullptr;
    }
    auto *mesh = Owner(ctx, id, prop);
    if (!mesh)
      return false;
    if (prop == Prop::CameraOrthographic) {
      mesh->camProjection = value ? 1 : 0;
      return true;
    }
    bool *field = BoolField(*mesh, prop);
    if (field)
      *field = value;
    return field != nullptr;
  };
  host.getVec3 = [](void *ctx, uint64_t id, Prop prop, script::Vec3 *out) {
    if (prop == Prop::ObjectTint) {
      const int index = Find(ctx, id);
      if (index < 0) return false;
      *out = ToScript(static_cast<NativeScriptSceneContext *>(ctx)
                          ->renderer->meshes3d[index].tint);
      return true;
    }
    if (IsUi(prop)) {
      const UiElement *e = FindUi(ctx, id);
      if (!e)
        return false;
      if (prop == Prop::UiPosition)
        *out = {e->x, e->y, 0};
      else if (prop == Prop::UiSize)
        *out = {e->width, e->height, 0};
      else if (prop == Prop::UiColor)
        *out = ToScript(Rgb(e->color));
      else if (prop == Prop::UiBackground)
        *out = ToScript(Rgb(e->background));
      else
        return false;
      return true;
    }
    auto *mesh = Owner(ctx, id, prop);
    if (!mesh)
      return false;
    if (prop == Prop::PhysicsVelocity) {
      const auto *context = static_cast<NativeScriptSceneContext *>(ctx);
      const auto index =
          static_cast<size_t>(mesh - context->renderer->meshes3d.data());
      *out = ToScript(context->physics ? context->physics->GetVelocity(index)
                                       : mesh->velocity);
      return true;
    }
    if (prop == Prop::ColliderCenter) {
      *out = ToScript(mesh->collider.center);
      return true;
    }
    if (prop == Prop::ColliderSize) {
      *out = ToScript(mesh->collider.size);
      return true;
    }
    if (prop != Prop::LightColor && prop != Prop::TextColor)
      return false;
    *out = ToScript(prop == Prop::TextColor ? glm::vec3(mesh->worldText.color) : mesh->lightColor);
    return true;
  };
  host.setVec3 = [](void *ctx, uint64_t id, Prop prop,
                    const script::Vec3 *value) {
    if (prop == Prop::ObjectTint) {
      const int index = Find(ctx, id);
      if (index < 0 || !Finite(*value)) return false;
      auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
      context.fader.Touch(*context.renderer, id, "tint");
      context.renderer->meshes3d[index].tint =
          glm::clamp(ToEngine(*value), 0.0f, 8.0f);
      return true;
    }
    if (IsUi(prop)) {
      UiElement *e = FindUi(ctx, id);
      if (!e || !Finite(*value))
        return false;
      const glm::vec3 rgb = glm::clamp(ToEngine(*value), 0.0f, 1.0f);
      if (prop == Prop::UiPosition) {
        e->x = value->x;
        e->y = value->y;
      } else if (prop == Prop::UiSize) {
        e->width = std::clamp(value->x, 1.0f, 8192.0f);
        e->height = std::clamp(value->y, 1.0f, 8192.0f);
      } else if (prop == Prop::UiColor) {
        e->color = ImVec4(rgb.x, rgb.y, rgb.z, e->color.w);
      } else if (prop == Prop::UiBackground) {
        e->background = ImVec4(rgb.x, rgb.y, rgb.z, e->background.w);
      } else {
        return false;
      }
      return true;
    }
    auto *mesh = Owner(ctx, id, prop);
    if (!mesh || !Finite(*value))
      return false;
    auto *context = static_cast<NativeScriptSceneContext *>(ctx);
    const auto index =
        static_cast<size_t>(mesh - context->renderer->meshes3d.data());
    if (prop == Prop::PhysicsVelocity) {
      if (context->physics)
        return context->physics->SetVelocity(*context->renderer, index,
                                             ToEngine(*value));
      if (!mesh->hasPhysics)
        return false;
      mesh->velocity = ToEngine(*value);
      return true;
    }
    if (prop == Prop::PhysicsImpulse) {
      return context->physics &&
             context->physics->AddImpulse(*context->renderer, index,
                                          ToEngine(*value));
    }
    if (prop == Prop::PhysicsForce) {
      return context->physics &&
             context->physics->AddForce(*context->renderer, index,
                                        ToEngine(*value));
    }
    if (prop == Prop::ColliderCenter) {
      mesh->collider.center =
          glm::clamp(ToEngine(*value), -100000.0f, 100000.0f);
      return true;
    }
    if (prop == Prop::ColliderSize) {
      const glm::vec3 s = ToEngine(*value);
      if (glm::any(glm::lessThan(s, glm::vec3(0.0f))))
        return false;
      mesh->collider.size = glm::clamp(s, 0.0f, 10000.0f);
      return true;
    }
    if (prop != Prop::LightColor && prop != Prop::TextColor)
      return false;
    const auto color = glm::clamp(ToEngine(*value), 0.0f, 1.0f);
    if (prop == Prop::TextColor) mesh->worldText.color = glm::vec4(color, mesh->worldText.color.a);
    else {
      auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
      context.fader.Touch(*context.renderer, id, "light.color");
      mesh->lightColor = color;
    }
    return true;
  };
  host.getString = [](void *ctx, uint64_t id, Prop prop) -> const char * {
    if (IsUi(prop)) {
      UiElement *e = FindUi(ctx, id);
      const std::string *field = e ? UiStringField(*e, prop) : nullptr;
      return field ? field->c_str() : "";
    }
    auto *mesh = Owner(ctx, id, prop);
    if (mesh && (prop == Prop::DialogSpeaker || prop == Prop::DialogLine)) {
      const DialogLine *line = OpenLine(ctx, *mesh);
      return !line ? ""
             : prop == Prop::DialogSpeaker ? line->speaker.c_str()
                                           : line->text.c_str();
    }
    if (mesh && prop == Prop::DialogLabel) {
      const auto *dialog = static_cast<NativeScriptSceneContext *>(ctx)->dialog;
      return dialog && dialog->Owner() == mesh->objectId
                 ? dialog->CurrentLabel().c_str()
                 : "";
    }
    if (mesh && prop >= Prop::DialogChoice0 && prop <= Prop::DialogChoice3) {
      const auto *dialog = static_cast<NativeScriptSceneContext *>(ctx)->dialog;
      const size_t idx =
          static_cast<size_t>(prop) - static_cast<size_t>(Prop::DialogChoice0);
      return dialog && dialog->Owner() == mesh->objectId &&
                     idx < dialog->ActiveChoices().size()
                 ? dialog->ActiveChoices()[idx].text.c_str()
                 : "";
    }
    if (mesh && prop == Prop::CharacterExpression)
      return mesh->face.Expression().c_str();
    if (mesh && prop == Prop::CharacterAnimation) {
      if (mesh->body.Active()) return mesh->body.Clip().c_str();
      if (!mesh->animation.enabled) return "";
      return mesh->animation.controller.empty() ? mesh->animation.clip.c_str()
                                                : mesh->animation.controller.c_str();
    }
    const std::string *field = mesh ? StringField(*mesh, prop) : nullptr;
    return field ? field->c_str() : "";
  };
  host.setString = [](void *ctx, uint64_t id, Prop prop, const char *value) {
    if (IsUi(prop)) {
      UiElement *e = FindUi(ctx, id);
      std::string *field = e ? UiStringField(*e, prop) : nullptr;
      if (!field || !value)
        return false;
      *field = value;
      return true;
    }
    auto *mesh = Owner(ctx, id, prop);
    if (mesh && prop == Prop::DialogLabel) {
      auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
      return value && context.dialog && context.renderer && context.ui &&
             context.dialog->Owner() == mesh->objectId &&
             context.dialog->JumpTo(*context.renderer, *context.ui, value);
    }
    std::string *field = mesh ? StringField(*mesh, prop) : nullptr;
    if (!field || !value)
      return false;
    *field = value;
    return true;
  };
  host.command = [](void *ctx, uint64_t id, script::Command command) {
    auto *context = static_cast<NativeScriptSceneContext *>(ctx);
    if (command == script::Command::ParticleClear) {
      const int index = Find(ctx, id);
      if (index < 0 || !context->renderer)
        return false;
      context->renderer->ClearParticles((size_t)index);
      return true;
    }
    if (command == script::Command::ColliderFit) {
      auto *mesh = Owner(ctx, id, Prop::ColliderEnabled);
      if (!mesh || !mesh->collider.enabled || !context->renderer)
        return false;
      auto &renderer = *context->renderer;
      const auto index = static_cast<size_t>(mesh - renderer.meshes3d.data());
      renderer.FitColliderToMesh(index, mesh->collider);
      return true;
    }
    if (command >= script::Command::DialogStart) {
      auto *mesh = Owner(ctx, id, Prop::DialogEnabled);
      auto *dialog = context->dialog;
      if (!mesh || !dialog || !context->ui)
        return false;
      auto &renderer = *context->renderer;
      if (command == script::Command::DialogStart)
        return dialog->Begin(
            renderer, *context->ui,
            static_cast<size_t>(mesh - renderer.meshes3d.data()));
      if (dialog->Owner() != mesh->objectId)
        return false;
      if (command == script::Command::DialogNext)
        return dialog->Next(renderer, *context->ui);
      dialog->End(renderer, *context->ui);
      return true;
    }
    const bool audio = command == script::Command::AudioPlay ||
                       command == script::Command::AudioStop;
    auto *mesh = Owner(ctx, id, audio ? Prop::AudioEnabled : Prop::VideoEnabled);
    if (!mesh || !context->media)
      return false;
    const auto index =
        static_cast<size_t>(mesh - context->renderer->meshes3d.data());
    switch (command) {
    case script::Command::AudioPlay:
      return context->media->PlayAudio(*context->renderer, index);
    case script::Command::AudioStop:
      context->media->StopAudio(index);
      return true;
    case script::Command::VideoPlay:
      return context->media->PlayVideo(*context->renderer, index);
    case script::Command::VideoStop:
      context->media->StopVideo(index);
      return true;
    default:
      break;
    }
    return false;
  };
  host.instantiate = [](void *ctx, const char *path, const script::Vec3 *position,
                        uint64_t parent) -> uint64_t {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    if (!context.renderer || !path || !*path)
      return 0;
    const auto prefab = LoadPrefabCached(context, path);
    if (!prefab)
      return 0;
    PrefabSpawnOptions options;
    if (parent) {
      options.parent = Find(ctx, parent);
      if (options.parent < 0) {
        SceneLog(context, std::string("[WARNING] [Scripts] Instantiate '") +
                              path + "': parent is not a scene object; "
                                     "spawned at the root.");
      }
    }
    if (position && Finite(*position)) {
      options.overridePosition = true;
      options.position = ToEngine(*position);
    }
    auto &renderer = *context.renderer;
    const auto result =
        InstantiatePrefab(renderer, *prefab, context.projectRoot, options);
    if (!result.ok()) {
      SceneLog(context, std::string("[ERROR] [Scripts] Instantiate '") + path +
                            "': the root object could not be loaded.");
      return 0;
    }
    if (result.failed)
      SceneLog(context, std::string("[WARNING] [Scripts] Instantiate '") +
                            path + "': " + std::to_string(result.failed) +
                            " object(s) could not be loaded.");
    ++context.spawnedCount;
    const uint64_t rootId = renderer.meshes3d[result.meshes[0]].objectId;
    if (context.media)
      context.media->OnMeshesSpawned(renderer, result.meshes);
    if (context.scripts) {
      // Copies: an Awake that spawns again may reallocate meshes3d.
      std::vector<std::vector<NativeScriptBinding>> bindings;
      std::vector<uint64_t> ids;
      for (const size_t mesh : result.meshes) {
        bindings.push_back(renderer.meshes3d[mesh].scripts);
        ids.push_back(renderer.meshes3d[mesh].objectId);
      }
      std::vector<ScriptOwner> owners;
      for (size_t i = 0; i < ids.size(); ++i)
        owners.push_back({ids[i], &bindings[i]});
      context.scripts->Attach(owners);
    }
    return rootId;
  };
  host.destroy = [](void *ctx, uint64_t id) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    const int index = Find(ctx, id);
    if (index < 0)
      return false; // UI elements are not destroyable (yet)
    if (std::find(context.pendingDestroy.begin(), context.pendingDestroy.end(),
                  id) != context.pendingDestroy.end())
      return true;
    context.pendingDestroy.push_back(id);
    if (context.scripts) {
      std::vector<uint64_t> ids;
      for (const size_t mesh : Subtree(*context.renderer, (size_t)index))
        ids.push_back(context.renderer->meshes3d[mesh].objectId);
      context.scripts->Detach(ids);
    }
    return true;
  };
  host.sendMessage = [](void *ctx, uint64_t sender, uint64_t target,
                        const char *message, const char *argument) -> int {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    if (!context.scripts || !message)
      return 0;
    // Nested sends restore the outer message for the rest of its handler.
    std::string prevText = std::move(context.messageText);
    std::string prevArg = std::move(context.messageArgument);
    context.messageText = message;
    context.messageArgument = argument ? argument : "";
    const int received = context.scripts->DispatchMessage(target, sender);
    context.messageText = std::move(prevText);
    context.messageArgument = std::move(prevArg);
    return received;
  };
  host.messageText = [](void *ctx, int part) -> const char * {
    const auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    return part == 0 ? context.messageText.c_str()
                     : context.messageArgument.c_str();
  };
  host.setCursorMode = [](void *ctx, int mode) {
    if (mode >= 0 && mode <= 2)
      static_cast<NativeScriptSceneContext *>(ctx)->cursorMode = mode;
  };
  host.cursorMode = [](void *ctx) {
    return static_cast<NativeScriptSceneContext *>(ctx)->cursorMode;
  };
  host.setTimeScale = [](void *ctx, float scale) {
    if (std::isfinite(scale))
      static_cast<NativeScriptSceneContext *>(ctx)->timeScale =
          std::clamp(scale, 0.0f, 10.0f);
  };
  host.timeScale = [](void *ctx) {
    return static_cast<NativeScriptSceneContext *>(ctx)->timeScale;
  };
  host.unscaledDeltaTime = [](void *ctx) {
    return static_cast<NativeScriptSceneContext *>(ctx)->unscaledDeltaTime;
  };
  host.quit = [](void *ctx) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    if (!context.quitRequested)
      SceneLog(context, "[Scripts] QuitGame() requested.");
    context.quitRequested = true;
  };
  host.raycast = [](void *ctx, const script::Vec3 *origin,
                    const script::Vec3 *direction, float maxDistance,
                    uint64_t ignore, script::RaycastHit *hit) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    if (hit) *hit = {};
    if (!context.renderer || !origin || !direction || !hit ||
        !Finite(*origin) || !Finite(*direction) || !std::isfinite(maxDistance))
      return false;
    int index = -1;
    glm::vec3 point, normal;
    float distance = 0.0f;
    if (!context.renderer->RaycastMeshes(ToEngine(*origin), ToEngine(*direction),
                                         maxDistance, ignore ? Find(ctx, ignore) : -1,
                                         index, point, normal, distance))
      return false;
    hit->objectId = context.renderer->meshes3d[(size_t)index].objectId;
    hit->point = ToScript(point);
    hit->normal = ToScript(normal);
    hit->distance = distance;
    return true;
  };
  host.moveAndSlide = [](void *ctx, uint64_t id, const script::Vec3 *delta) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    const int index = Find(ctx, id);
    if (index < 0 || !delta || !Finite(*delta) || !context.renderer)
      return false;
    if (!context.physics) {
      // No physics (tests): plain move.
      auto &r = *context.renderer;
      r.SetMesh3DTransform((size_t)index,
                           r.GetMesh3DPosition((size_t)index) + ToEngine(*delta),
                           r.GetMesh3DRotation((size_t)index),
                           r.GetMesh3DScale((size_t)index));
      return false;
    }
    return context.physics->MoveAndSlide(*context.renderer, (size_t)index,
                                         ToEngine(*delta));
  };
  host.getPref = [](void *ctx, const char *key) -> const char * {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    if (!key) return nullptr;
    LoadPrefs(context);
    const auto it = context.prefs.find(key);
    return it == context.prefs.end() ? nullptr : it->second.c_str();
  };
  host.setPref = [](void *ctx, const char *key, const char *value) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    if (!key || !*key) return false;
    LoadPrefs(context);
    if (value) context.prefs[key] = value;
    else context.prefs.erase(key);
    context.prefsDirty = true;
    return true;
  };
  host.savePrefs = [](void *ctx) {
    return ScriptSceneSavePrefs(*static_cast<NativeScriptSceneContext *>(ctx));
  };
  host.dataPath = [](void *ctx) -> const char * {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    if (context.dataDir.empty()) return "";
    std::error_code ec;
    std::filesystem::create_directories(context.dataDir, ec);
    context.dataDirText = context.dataDir.string();
    return context.dataDirText.c_str();
  };
  host.loadScene = [](void *ctx, const char *scene, float fadeSeconds) {
    return scene && RequestScene(*static_cast<NativeScriptSceneContext *>(ctx),
                                 scene, fadeSeconds);
  };
  host.currentScene = [](void *ctx) -> const char * {
    const auto *flow = static_cast<NativeScriptSceneContext *>(ctx)->flow;
    return flow ? flow->Current().c_str() : "";
  };
  host.playCinematic = [](void *ctx, const char *name) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    return name && context.cinematic && context.cinematic->Play(context, name);
  };
  host.stopCinematic = [](void *ctx, bool finish) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    if (context.cinematic) context.cinematic->Stop(context, finish);
  };
  host.cinematicPlaying = [](void *ctx) {
    const auto *cinematic = static_cast<NativeScriptSceneContext *>(ctx)->cinematic;
    return cinematic && cinematic->IsPlaying();
  };
  host.characterName = [](void *ctx, uint64_t id, bool expressions,
                          int i) -> const char * {
    const int index = FindCharacter(ctx, id);
    if (index < 0 || i < 0) return nullptr;
    auto &renderer = *static_cast<NativeScriptSceneContext *>(ctx)->renderer;
    if (!expressions) {
      const auto &morphs = renderer.meshes3d[index].morphs;
      return (size_t)i < morphs.size() ? morphs[i].name.c_str() : nullptr;
    }
    std::string error;
    const auto *set = renderer.GetExpressions((size_t)index, error);
    return set && (size_t)i < set->expressions.size()
               ? set->expressions[i].name.c_str() : nullptr;
  };
  host.getBlendShape = [](void *ctx, uint64_t id, const char *name, float *weight) {
    const int index = FindCharacter(ctx, id);
    if (index < 0 || !name || !weight) return false;
    const auto &mesh =
        static_cast<NativeScriptSceneContext *>(ctx)->renderer->meshes3d[index];
    const int morph = FindMorph(mesh.morphs, name);
    if (morph < 0) return false;
    *weight = mesh.face.Weight(morph);
    return true;
  };
  host.setBlendShape = [](void *ctx, uint64_t id, const char *name, float weight,
                          float duration, int easing) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    const int index = FindCharacter(ctx, id);
    if (index < 0 || !name) return false;
    auto &mesh = context.renderer->meshes3d[index];
    const int morph = FindMorph(mesh.morphs, name);
    if (morph < 0) {
      CharacterWarning(context, mesh.displayName, "SetBlendShape",
                       std::string("the model has no blend shape '") + name + "'");
      return false;
    }
    if (!mesh.face.Blend(morph, weight, duration, ToEasing(easing))) return false;
    // A paused game does not update animations; show it anyway.
    if (context.timeScale <= 0.0f) context.renderer->RefreshMesh3DFace((size_t)index);
    return true;
  };
  host.setExpression = [](void *ctx, uint64_t id, const char *name, float duration,
                          int easing) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    const int index = FindCharacter(ctx, id);
    if (index < 0) return false;
    auto &renderer = *context.renderer;
    std::string error;
    if (!name) {
      renderer.meshes3d[index].face.Clear(duration, ToEasing(easing));
    } else if (!renderer.SetExpression((size_t)index, name, duration, ToEasing(easing),
                                       error)) {
      CharacterWarning(context, renderer.meshes3d[index].displayName, "SetExpression", error);
      return false;
    }
    if (context.timeScale <= 0.0f) renderer.RefreshMesh3DFace((size_t)index);
    return true;
  };
  host.playAnimation = [](void *ctx, uint64_t id, const char *clip, bool loop, float fade) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    const int index = FindCharacter(ctx, id);
    if (index < 0) return false;
    if (!clip) {
      context.renderer->StopBodyClip((size_t)index, fade);
      return true;
    }
    std::string error;
    if (context.renderer->PlayBodyClip((size_t)index, clip, loop, fade, error)) return true;
    CharacterWarning(context, context.renderer->meshes3d[index].displayName,
                     "PlayAnimation", error);
    return false;
  };
  host.setParam = [](void *ctx, uint64_t id, const char *name,
                     const float *values, int count, float duration, int easing) {
    auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    if (!context.renderer || !name) return false;
    if (id && std::string_view(name) == "particle.burst" && values &&
        count == 1 && std::isfinite(values[0])) {
      const int index = Find(ctx, id);
      if (index < 0) return false;
      context.renderer->BurstParticles(
          (size_t)index,
          std::clamp(static_cast<int>(std::lround(values[0])), 0, 2048));
      return true;
    }
    constexpr std::string_view kFlagPrefix = "dialog.flag.";
    if (std::string_view(name).starts_with(kFlagPrefix) && values &&
        count == 1 && std::isfinite(values[0]) && context.dialog) {
      const std::string flag(std::string_view(name).substr(kFlagPrefix.size()));
      if (values[0] >= 0.5f)
        context.dialog->SetFlag(flag);
      else
        context.dialog->ClearFlag(flag);
      return true;
    }
    // A colour without alpha keeps the alpha it has.
    ParamValue now;
    std::array<float, 4> rgba{};
    if (values && count == 3 && context.fader.Get(*context.renderer, id, name, now) &&
        now.count == 4) {
      rgba = {values[0], values[1], values[2], now.v[3]};
      values = rgba.data();
      count = 4;
    }
    if (context.fader.Fade(*context.renderer, id, name, values, count, duration,
                           ToEasing(easing)))
      return true;
    const int index = id ? Find(ctx, id) : -1;
    CharacterWarning(context,
                     index >= 0 ? context.renderer->meshes3d[(size_t)index].displayName
                                : std::string("Scene"),
                     "Settings", std::string("cannot set '") + name + "'");
    return false;
  };
  host.getParam = [](void *ctx, uint64_t id, const char *name, float values[4]) {
    const auto &context = *static_cast<NativeScriptSceneContext *>(ctx);
    constexpr std::string_view kFlagPrefix = "dialog.flag.";
    if (name && values && context.dialog &&
        std::string_view(name).starts_with(kFlagPrefix)) {
      const std::string flag(std::string_view(name).substr(kFlagPrefix.size()));
      values[0] = context.dialog->HasFlag(flag) ? 1.0f : 0.0f;
      return 1;
    }
    ParamValue now;
    if (!context.renderer || !name || !values ||
        !context.fader.Get(*context.renderer, id, name, now))
      return 0;
    std::copy(now.v.begin(), now.v.end(), values);
    return now.count;
  };
  return host;
}
bool ScriptSceneSavePrefs(NativeScriptSceneContext &context) {
  if (!context.prefsDirty)
    return true;
  if (context.dataDir.empty())
    return false;
  std::error_code ec;
  std::filesystem::create_directories(context.dataDir, ec);
  const auto file = context.dataDir / "prefs.txt";
  const auto tmp = context.dataDir / "prefs.txt.tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    for (const auto &[key, value] : context.prefs)
      out << EscapePref(key) << '\t' << EscapePref(value) << '\n';
    if (!out.flush()) {
      SceneLog(context, "[ERROR] [Scripts] Could not write " + tmp.string());
      return false;
    }
  }
  std::filesystem::rename(tmp, file, ec); // atomic: never a half-written file
  if (ec) {
    SceneLog(context, "[ERROR] [Scripts] Could not save prefs: " + ec.message());
    return false;
  }
  context.prefsDirty = false;
  return true;
}
void ScriptSceneBeginPlay(NativeScriptSceneContext &context) {
  context.timeScale = 1.0f;
  context.unscaledDeltaTime = 0.0f;
  context.cursorMode = 0;
  context.quitRequested = false;
  context.messageText.clear();
  context.messageArgument.clear();
  context.prefsLoaded = false; // re-read: the file may have changed
  context.prefsDirty = false;
  context.pendingDestroy.clear();
  context.prefabs.clear();
  context.failedPrefabs.clear();
  context.characterWarnings.clear();
  context.fader.Forget();
  context.playOrder.clear();
  context.playSnapshot = {};
  context.sceneSwitched = false;
  context.spawnedCount = 0;
  if (!context.renderer)
    return;
  for (const auto &mesh : context.renderer->meshes3d)
    context.playOrder.push_back(mesh.objectId);
  if (context.recordForRestore)
    context.playSnapshot = CaptureScene(*context.renderer, context.projectRoot);
}
void ScriptSceneFlushDestroyed(NativeScriptSceneContext &context) {
  if (context.pendingDestroy.empty() || !context.renderer)
    return;
  auto &renderer = *context.renderer;
  const auto pending = std::move(context.pendingDestroy);
  context.pendingDestroy.clear();
  for (const uint64_t id : pending) {
    const int index = Find(&context, id);
    if (index < 0)
      continue; // already gone with a destroyed parent
    if (context.dialog && context.ui && context.dialog->IsTalking())
      for (const size_t mesh : Subtree(renderer, (size_t)index))
        if (renderer.meshes3d[mesh].objectId == context.dialog->Owner()) {
          context.dialog->End(renderer, *context.ui);
          break;
        }
    std::vector<int> remap;
    renderer.RemoveMesh3D((size_t)index, &remap);
    if (context.media)
      context.media->RemapMeshes(renderer, remap);
    if (context.physics)
      context.physics->RemapMeshes(remap);
    if (context.movement)
      context.movement->RemapMeshes(remap);
    if (context.onMeshesRemoved)
      context.onMeshesRemoved(remap);
  }
}
bool ScriptSceneRestore(NativeScriptSceneContext &context) {
  context.pendingDestroy.clear();
  if (!context.renderer || !context.recordForRestore)
    return false;
  auto &renderer = *context.renderer;
  if (context.sceneSwitched) {
    context.fader.Forget();
    // Another scene is loaded (or this one again, from disk): the edited
    // scene, unsaved changes included, comes back as a whole.
    context.sceneSwitched = false;
    renderer.ClearMeshes3D();
    const auto report =
        InstantiateScene(renderer, context.playSnapshot, context.projectRoot);
    if (report.failed)
      SceneLog(context, "[WARNING] Could not fully restore the scene after Stop: " +
                            std::to_string(report.failed) + " object(s) missing.");
    context.playSnapshot = {};
    return true;
  }
  bool changed = false;
  const std::unordered_set<uint64_t> original(context.playOrder.begin(),
                                              context.playOrder.end());
  // 1. Everything spawned during Play goes away.
  for (size_t i = 0; i < renderer.meshes3d.size();) {
    if (original.contains(renderer.meshes3d[i].objectId)) {
      ++i;
      continue;
    }
    std::vector<int> remap;
    renderer.RemoveMesh3D(i, &remap);
    if (context.onMeshesRemoved)
      context.onMeshesRemoved(remap);
    changed = true;
  }
  // 2. Destroyed scene objects come back from the Play-start snapshot,
  // with their original ids (references to them stay valid).
  std::unordered_set<uint64_t> present;
  for (const auto &mesh : renderer.meshes3d)
    present.insert(mesh.objectId);
  const auto &entities = context.playSnapshot.entities;
  for (size_t ei = 0; ei < entities.size(); ++ei) {
    if (present.contains(entities[ei].objectId))
      continue;
    const int p = entities[ei].parent;
    if (p >= 0 && !present.contains(entities[(size_t)p].objectId))
      continue; // restored together with its missing ancestor
    PrefabSpawnOptions options;
    options.freshIds = false;
    options.parent = p >= 0 ? Find(&context, entities[(size_t)p].objectId) : -1;
    const auto result = InstantiatePrefab(
        renderer, ExtractSubtree(context.playSnapshot, (int)ei),
        context.projectRoot, options);
    for (const size_t mesh : result.meshes)
      present.insert(renderer.meshes3d[mesh].objectId);
    if (!result.ok() || result.failed)
      SceneLog(context, "[WARNING] Could not fully restore '" +
                            entities[ei].name + "' after Stop.");
    changed |= result.ok();
  }
  // 3. Original order (Hierarchy order and the saved file depend on it).
  if (changed) {
    std::unordered_map<uint64_t, size_t> indexOf;
    for (size_t i = 0; i < renderer.meshes3d.size(); ++i)
      indexOf[renderer.meshes3d[i].objectId] = i;
    std::vector<size_t> order;
    std::vector<bool> used(renderer.meshes3d.size(), false);
    for (const uint64_t id : context.playOrder)
      if (const auto it = indexOf.find(id); it != indexOf.end()) {
        order.push_back(it->second);
        used[it->second] = true;
      }
    for (size_t i = 0; i < used.size(); ++i)
      if (!used[i])
        order.push_back(i);
    renderer.ReorderMeshes3D(order);
  }
  context.fader.Restore(renderer);
  context.playSnapshot = {};
  return changed;
}
void ScriptSceneDispatchPhysics(NativeScriptSceneContext &context,
                                NativeScripts &scripts) {
  if (!context.renderer || !context.physics)
    return;
  const auto &meshes = context.renderer->meshes3d;
  const auto toIds = [&](const std::vector<std::pair<size_t, size_t>> &pairs) {
    std::vector<std::pair<uint64_t, uint64_t>> out;
    out.reserve(pairs.size());
    for (const auto &[a, b] : pairs)
      if (a < meshes.size() && b < meshes.size())
        out.emplace_back(meshes[a].objectId, meshes[b].objectId);
    return out;
  };
  scripts.DispatchPhysicsEvents(toIds(context.physics->Triggers()),
                                toIds(context.physics->Collisions()));
}
void ScriptSceneDispatchAnimations(NativeScriptSceneContext &context) {
  if (!context.renderer || context.renderer->finishedAnimations.empty()) return;
  // Moved out first: a handler may play the next clip.
  const auto finished = std::move(context.renderer->finishedAnimations);
  context.renderer->finishedAnimations.clear();
  if (!context.scripts) return;
  for (const auto &event : finished) {
    context.messageText = event.clip;
    context.messageArgument.clear();
    context.scripts->DispatchAnimationFinished(event.objectId);
  }
  context.messageText.clear();
}
void ScriptSceneEndFrame(NativeScriptSceneContext &context) {
  context.previousKeys = KeyBits(context.input);
  context.previousKeySet = context.input ? context.input->keys : std::bitset<256>{};
  ScriptSceneFlushDestroyed(context);
}
std::vector<ScriptOwner> ScriptSceneOwners(SceneRenderer &renderer, GameUI *ui) {
  std::vector<ScriptOwner> owners;
  for (auto &mesh : renderer.meshes3d)
    owners.push_back({mesh.objectId, &mesh.scripts});
  if (ui) for (auto &element : ui->elements)
    owners.push_back({element.objectId, &element.scripts});
  return owners;
}
} // namespace ilmeee
