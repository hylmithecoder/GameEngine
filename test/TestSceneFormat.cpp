// .ilmeeescene v1.3–v1.19: round trip, reading
// older files, and rejecting parent links that would break the hierarchy.
//
//   cmake --build build --target TestSceneFormat && ./build/bin/TestSceneFormat

#include "../include/core_engine/IlmeeeScene.hpp"
#include "../include/core_engine/Prefab.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <vector>

using namespace ilmeee;
namespace fs = std::filesystem;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(cond)) {                                                             \
      ++g_failures;                                                            \
      std::fprintf(stderr, "  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                          \
  } while (0)

// Bytes the v1.8 media fields add to an entity with empty clips:
// audio u32+str+f32+u32+f32+f32, video u32+str+u32+f32+i32.
static constexpr int kMediaBytes = 22 + 18;
static constexpr int kNativeBytes = 8 + 4; // objectId + zero scripts
static constexpr int kDialogBytes = 4 + 4 + 32 + 2 + 2 + 16;
// v1.17 empty spring bones: enabled, wind, chain count, collider count.
static constexpr int kSpringBytes = 4 + 12 + 4 + 4;
// v1.18 Physics Body (flags, mass, drag, gravityY) + Collider (flags,
// shape, center, size, radius, height, friction, bounciness).
static constexpr int kPhysicsBytes = 16 + 4 + 4 + 12 + 12 + 4 * 4;
// Includes the v1.16 controller string, the v1.17 spring bones and the
// v1.18 physics after it.
static constexpr int kAnimationBytes = 4 + 2 + 4 + 4 + 2 + kSpringBytes + kPhysicsBytes;
// v1.15 scene-level NPR block after the background colour.
// v1.21 bloom after NPR: flags, threshold, softKnee, intensity, radius,
// tint, iterations. Downgrade tests strip NPR + bloom together.
static constexpr int kBloomBytes = 4 + 4 * 4 + 12 + 4;
static constexpr int kRenderOverrideBytes = 4; // v1.22, no overrides
static constexpr int kNprBytes =
    4 + 4 + 4 + 12 + 12 + 4 * 4 + 12 + 4 + kBloomBytes + kRenderOverrideBytes;

static SceneEntity Entity(const char *name, int parent) {
  SceneEntity e;
  e.name = name;
  e.kind = PrimitiveKind::Cube;
  e.parent = parent;
  return e;
}

static std::vector<char> ReadAll(const fs::path &p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}

static void WriteAll(const fs::path &p, const std::vector<char> &bytes) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f.write(bytes.data(), (std::streamsize)bytes.size());
}

int main() {
  fs::path dir = fs::temp_directory_path() / "ilmeee-scene-format-test";
  fs::create_directories(dir);
  fs::path file = dir / "scene.ilmeeescene";

  // 1. Round trip: parents (including a child listed before its parent).
  {
    IlmeeeScene s;
    s.entities = {Entity("Root", -1), Entity("Child", 2), Entity("Mid", 0),
                  Entity("Other", -1)};
    s.entities[1].position = {1, 2, 3};
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 4);
    CHECK(in.entities[0].parent == -1);
    CHECK(in.entities[1].parent == 2);
    CHECK(in.entities[2].parent == 0);
    CHECK(in.entities[3].parent == -1);
    CHECK(in.entities[1].position == glm::vec3(1, 2, 3));
  }

  // 1b. Environment (v1.4) round-trips.
  {
    IlmeeeScene s;
    s.entities = {Entity("Root", -1)};
    s.backgroundColor = {0.1f, 0.5f, 0.9f, 1.0f};
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.backgroundColor == glm::vec4(0.1f, 0.5f, 0.9f, 1.0f));
  }

  // 1c. Canvas and UI children live in the same scene hierarchy (v1.5).
  {
    IlmeeeScene s;
    SceneEntity canvas;
    canvas.name = "Canvas";
    canvas.kind = PrimitiveKind::Canvas;
    canvas.uiWidth = 1920;
    canvas.uiHeight = 1080;
    SceneEntity button;
    button.name = "Pause";
    button.kind = PrimitiveKind::UiButton;
    button.parent = 0;
    button.uiAnchor = 1;
    button.uiText = "Pause";
    button.uiAction = "TogglePause";
    button.uiColor = {0.2f, 0.4f, 0.8f, 1.0f};
    s.entities = {canvas, button};
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 2);
    CHECK(in.entities[0].kind == PrimitiveKind::Canvas);
    CHECK(in.entities[0].uiWidth == 1920);
    CHECK(in.entities[1].parent == 0);
    CHECK(in.entities[1].kind == PrimitiveKind::UiButton);
    CHECK(in.entities[1].uiAnchor == 1);
    CHECK(in.entities[1].uiAction == "TogglePause");
    CHECK(in.entities[1].uiColor == glm::vec4(0.2f, 0.4f, 0.8f, 1.0f));
  }

  // 1d. Movement component survives a scene round trip (v1.6).
  {
    IlmeeeScene s;
    s.entities = {Entity("Mover", -1)};
    s.entities[0].movable = true;
    s.entities[0].movementScript = "WASD XZ";
    s.entities[0].movementSpeed = 7.5f;
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 1);
    CHECK(in.entities[0].movable);
    CHECK(in.entities[0].movementScript == "WASD XZ");
    CHECK(in.entities[0].movementSpeed == 7.5f);
  }

  // 1e. Camera rig + joystick links and a UiJoystick survive (v1.7).
  {
    IlmeeeScene s;
    s.entities = {Entity("Player", -1), Entity("Cam", -1),
                  Entity("Canvas", -1), Entity("Stick", 2)};
    s.entities[0].movable = true;
    s.entities[0].movementScript = "Camera Relative";
    s.entities[0].movementRig.camera = 1;
    s.entities[0].movementRig.style = CameraStyle::ThirdPerson;
    s.entities[0].movementRig.distance = 6.0f;
    s.entities[0].movementRig.height = 1.25f;
    s.entities[0].movementRig.moveJoystick = "Stick";
    s.entities[0].movementRig.lookJoystick = "LookStick";
    s.entities[1].kind = PrimitiveKind::Camera;
    s.entities[2].kind = PrimitiveKind::Canvas;
    s.entities[3].kind = PrimitiveKind::UiJoystick;
    s.entities[3].uiWidth = 180.0f;
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 4);
    const MovementRig &rig = in.entities[0].movementRig;
    CHECK(rig.camera == 1);
    CHECK(rig.style == CameraStyle::ThirdPerson);
    CHECK(rig.distance == 6.0f);
    CHECK(rig.height == 1.25f);
    CHECK(rig.moveJoystick == "Stick");
    CHECK(rig.lookJoystick == "LookStick");
    CHECK(in.entities[3].kind == PrimitiveKind::UiJoystick);
    CHECK(in.entities[3].uiWidth == 180.0f);
    CHECK(in.entities[1].movementRig.camera == -1);
  }

  // 1f. An out-of-range camera link falls back to the Game view camera.
  {
    IlmeeeScene s;
    s.entities = {Entity("Player", -1)};
    s.entities[0].movementRig.camera = 9;
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities[0].movementRig.camera == -1);
  }

  // 1g. Audio Source / Video Player components and media kinds (v1.8).
  {
    IlmeeeScene s;
    s.entities = {Entity("Speaker", -1), Entity("TV", -1), Entity("Box", -1)};
    s.entities[0].kind = PrimitiveKind::AudioSource;
    s.entities[0].audio.enabled = true;
    s.entities[0].audio.clip = "assets/audio/rain.ogg";
    s.entities[0].audio.volume = 0.5f;
    s.entities[0].audio.loop = true;
    s.entities[0].audio.playOnStart = false;
    s.entities[0].audio.spatial = true;
    s.entities[0].audio.minDistance = 2.0f;
    s.entities[0].audio.maxDistance = 30.0f;
    s.entities[1].kind = PrimitiveKind::Screen;
    s.entities[1].video.enabled = true;
    s.entities[1].video.clip = "assets/video/intro.mp4";
    s.entities[1].video.loop = false;
    s.entities[1].video.unlit = false;
    s.entities[1].video.volume = 0.8f;
    s.entities[2].video.enabled = true;
    s.entities[2].video.surface = 3;
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 3);
    const AudioSourceComponent &a = in.entities[0].audio;
    CHECK(in.entities[0].kind == PrimitiveKind::AudioSource);
    CHECK(a.enabled && a.clip == "assets/audio/rain.ogg");
    CHECK(a.volume == 0.5f && a.loop && !a.playOnStart && a.spatial);
    CHECK(a.minDistance == 2.0f && a.maxDistance == 30.0f);
    const VideoPlayerComponent &v = in.entities[1].video;
    CHECK(in.entities[1].kind == PrimitiveKind::Screen);
    CHECK(v.enabled && v.clip == "assets/video/intro.mp4");
    CHECK(!v.loop && v.playOnStart && !v.unlit && v.volume == 0.8f);
    CHECK(v.surface == -1);
    CHECK(in.entities[2].video.surface == 3);
    CHECK(!in.entities[2].audio.enabled);
  }

  // 1h. A v1.7 scene (no media fields) loads with components off.
  {
    IlmeeeScene s;
    s.entities = {Entity("Old", -1)};
    CHECK(SaveScene(file.string(), s));
    std::vector<char> bytes = ReadAll(file);
    bytes[6] = 7; bytes.resize(bytes.size() - kNprBytes);
    bytes[7] = 0;
    bytes.erase(bytes.end() - 16 - kMediaBytes - kNativeBytes - kDialogBytes - kAnimationBytes, bytes.end() - 16);
    WriteAll(file, bytes);
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 1);
    CHECK(!in.entities[0].audio.enabled && !in.entities[0].video.enabled);
  }

  // 1h2. Physics Body + Collider survive (v1.18); bad values are repaired.
  {
    IlmeeeScene s;
    s.entities = {Entity("Crate", -1), Entity("Floor", -1)};
    RigidBodyComponent &body = s.entities[0].rigidBody;
    body.enabled = true;
    body.useGravity = false;
    body.isKinematic = true;
    body.mass = 2.5f;
    body.drag = 0.25f;
    body.gravityY = -20.0f;
    ColliderComponent &c = s.entities[0].collider;
    c.enabled = true;
    c.shape = ColliderShape::Capsule;
    c.center = {0, 1, 0};
    c.radius = 0.3f;
    c.height = 1.8f;
    c.isTrigger = true;
    c.friction = 0.1f;
    c.bounciness = 0.7f;
    s.entities[1].collider.enabled = true;
    s.entities[1].collider.size = {10, 0.1f, 10};
    s.entities[1].collider.friction = 5.0f; // clamped on load
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 2);
    const RigidBodyComponent &b = in.entities[0].rigidBody;
    CHECK(b.enabled && !b.useGravity && b.isKinematic);
    CHECK(b.mass == 2.5f && b.drag == 0.25f && b.gravityY == -20.0f);
    const ColliderComponent &cc = in.entities[0].collider;
    CHECK(cc.enabled && cc.isTrigger && cc.shape == ColliderShape::Capsule);
    CHECK(cc.center == glm::vec3(0, 1, 0));
    CHECK(cc.radius == 0.3f && cc.height == 1.8f);
    CHECK(cc.friction == 0.1f && cc.bounciness == 0.7f);
    CHECK(!in.entities[1].rigidBody.enabled);
    CHECK(in.entities[1].collider.enabled);
    CHECK(in.entities[1].collider.size == glm::vec3(10, 0.1f, 10));
    CHECK(in.entities[1].collider.friction == 1.0f);
  }

  // 1h3. A v1.17 scene (no physics) loads with physics off.
  {
    IlmeeeScene s;
    s.entities = {Entity("Old", -1)};
    s.entities[0].collider.enabled = true;
    CHECK(SaveScene(file.string(), s));
    std::vector<char> bytes = ReadAll(file);
    bytes[6] = 17;
    bytes[7] = 0;
    bytes.erase(bytes.end() - 16 - kNprBytes - kPhysicsBytes, bytes.end() - 16 - kNprBytes);
    WriteAll(file, bytes);
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 1);
    CHECK(!in.entities[0].collider.enabled && !in.entities[0].rigidBody.enabled);
  }

  // 1i. A newer minor than this code knows is refused, not misread.
  {
    IlmeeeScene s;
    s.entities = {Entity("Future", -1)};
    CHECK(SaveScene(file.string(), s));
    std::vector<char> bytes = ReadAll(file);
    bytes[6] = (char)(kSceneFormatMinor + 1);
    bytes[7] = 0;
    WriteAll(file, bytes);
    IlmeeeScene in;
    CHECK(!LoadScene(file.string(), in));
  }

  // 2. A v1.2 file (no parent field) still loads, everything at the root.
  {
    IlmeeeScene s;
    s.entities = {Entity("Only", -1)};
    s.entities[0].name = "Only";
    CHECK(SaveScene(file.string(), s));
    std::vector<char> bytes = ReadAll(file);
    bytes[6] = 2; bytes.resize(bytes.size() - kNprBytes); // minor version (little-endian u16 after the magic + major)
    bytes[7] = 0;
    // Drop v1.4 environment, v1.3 parent, v1.6 movement, v1.7 rig and v1.8
    // media.
    bytes.resize(bytes.size() - 16 - 4 - 10 - 20 - kMediaBytes - kNativeBytes - kDialogBytes - kAnimationBytes);
    WriteAll(file, bytes);
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 1);
    CHECK(in.entities[0].name == "Only");
    CHECK(in.entities[0].parent == -1);
    CHECK(in.backgroundColor == IlmeeeScene().backgroundColor);
  }

  // 2b. A v1.5 scene without movement fields remains readable.
  {
    IlmeeeScene s;
    s.entities = {Entity("Old", -1)};
    CHECK(SaveScene(file.string(), s));
    std::vector<char> bytes = ReadAll(file);
    bytes[6] = 5; bytes.resize(bytes.size() - kNprBytes);
    bytes[7] = 0;
    bytes.erase(bytes.end() - 16 - 10 - 20 - kMediaBytes - kNativeBytes - kDialogBytes - kAnimationBytes, bytes.end() - 16);
    WriteAll(file, bytes);
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 1);
    CHECK(!in.entities[0].movable);
    CHECK(in.entities[0].movementScript.empty());
  }

  // 2c. A v1.6 scene without rig fields keeps the default rig.
  {
    IlmeeeScene s;
    s.entities = {Entity("Mover", -1)};
    s.entities[0].movable = true;
    s.entities[0].movementScript = "WASD XZ";
    CHECK(SaveScene(file.string(), s));
    std::vector<char> bytes = ReadAll(file);
    bytes[6] = 6; bytes.resize(bytes.size() - kNprBytes);
    bytes[7] = 0;
    bytes.erase(bytes.end() - 16 - 20 - kMediaBytes - kNativeBytes - kDialogBytes - kAnimationBytes, bytes.end() - 16);
    WriteAll(file, bytes);
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 1);
    CHECK(in.entities[0].movementScript == "WASD XZ");
    CHECK(in.entities[0].movementRig.camera == -1);
    CHECK(in.entities[0].movementRig.style == CameraStyle::None);
  }

  // 3. Broken links are demoted to roots instead of trusted.
  {
    IlmeeeScene s;
    s.entities = {Entity("Self", 0),   // points at itself
                  Entity("Out", 99),   // out of range
                  Entity("LoopA", 3),  // A -> B -> A
                  Entity("LoopB", 2),
                  Entity("Neg", -7),   // nonsense negative
                  Entity("Fine", 2)};
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities[0].parent == -1);
    CHECK(in.entities[1].parent == -1);
    // Exactly one side of the loop is cut; the result must be acyclic.
    CHECK((in.entities[2].parent == -1) != (in.entities[3].parent == -1));
    CHECK(in.entities[4].parent == -1);
    CHECK(in.entities[5].parent == 2);
  }

  // Native bindings and target identities survive save/reload and ordering.
  {
    IlmeeeScene scene;
    scene.entities = {Entity("Owner", -1), Entity("Target", -1)};
    scene.entities[0].objectId = 42;
    scene.entities[1].objectId = 84;
    NativeScriptBinding binding{"assets/scripts/Probe.cpp", "Probe", false, {}};
    binding.values = {{"Speed", ScriptValueType::Float, 7.5f, false, 0},
                      {"Target", ScriptValueType::Object, 0, false, 84},
                      {"Active", ScriptValueType::Bool, 0, true, 0},
                      {"Offset", ScriptValueType::Vec3, 0, false, 0, {1, -2, 3}}};
    scene.entities[0].scripts.push_back(binding);
    CHECK(SaveScene(file.string(), scene));
    IlmeeeScene loaded;
    CHECK(LoadScene(file.string(), loaded));
    CHECK(loaded.entities[0].objectId == 42 && loaded.entities[1].objectId == 84);
    CHECK(loaded.entities[0].scripts.size() == 1);
    const auto &script = loaded.entities[0].scripts[0];
    CHECK(script.source == binding.source && script.className == "Probe" && !script.enabled);
    CHECK(script.values[0].number == 7.5f);
    CHECK(script.values[1].object == 84);
    CHECK(script.values[2].boolean);
    CHECK(script.values[3].type == ScriptValueType::Vec3 &&
          script.values[3].vec3[0] == 1 && script.values[3].vec3[1] == -2 &&
          script.values[3].vec3[2] == 3);
    // v1.14: strings and lists.
    ScriptValue title{"Title", ScriptValueType::String};
    title.string = "Halo dunia";
    ScriptValue lines{"Lines", ScriptValueType::List};
    lines.elementType = ScriptValueType::String;
    for (const char *text : {"satu", "", "tiga"}) {
      ScriptValue item{"", ScriptValueType::String};
      item.string = text;
      lines.items.push_back(item);
    }
    ScriptValue points{"Points", ScriptValueType::List};
    points.elementType = ScriptValueType::Vec3;
    points.items.push_back({"", ScriptValueType::Vec3, 0, false, 0, {4, 5, 6}});
    ScriptValue empty{"Targets", ScriptValueType::List};
    empty.elementType = ScriptValueType::Object;
    scene.entities[0].scripts[0].values = {title, lines, points, empty};
    CHECK(SaveScene(file.string(), scene));
    CHECK(LoadScene(file.string(), loaded));
    const auto &extra = loaded.entities[0].scripts[0].values;
    CHECK(extra.size() == 4 && extra[0].string == "Halo dunia");
    CHECK(extra[1].type == ScriptValueType::List &&
          extra[1].elementType == ScriptValueType::String &&
          extra[1].items.size() == 3 && extra[1].items[0].string == "satu" &&
          extra[1].items[1].string.empty() && extra[1].items[2].string == "tiga");
    CHECK(extra[2].items.size() == 1 && extra[2].items[0].vec3[2] == 6);
    CHECK(extra[3].elementType == ScriptValueType::Object && extra[3].items.empty());
    // Duplicate/legacy identities are repaired during load.
    scene.entities[1].objectId = 42;
    CHECK(SaveScene(file.string(), scene)); CHECK(LoadScene(file.string(), loaded));
    CHECK(loaded.entities[1].objectId != 42 && loaded.entities[1].objectId != 0);
  }
  // v1.11: UI visibility and the Dialog component.
  {
    IlmeeeScene scene;
    scene.entities = {Entity("Npc", -1), Entity("Box", -1)};
    DialogComponent &d = scene.entities[0].dialog;
    d.enabled = true;
    d.box = 11;
    d.text = 22;
    d.speaker = 33;
    d.prompt = 44;
    d.lines = "Sakura: Halo!\n: angin";
    d.file = "assets/dialog/sakura.txt";
    d.trigger = DialogTrigger::ScriptOnly;
    d.range = 4.5f;
    d.charsPerSecond = 0;
    d.repeatable = false;
    d.freezePlayer = true;
    scene.entities[1].kind = PrimitiveKind::UiText;
    scene.entities[1].uiVisible = false;
    CHECK(SaveScene(file.string(), scene));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    const DialogComponent &l = in.entities[0].dialog;
    CHECK(l.enabled && l.box == 11 && l.text == 22 && l.speaker == 33 &&
          l.prompt == 44);
    CHECK(l.lines == d.lines && l.file == d.file);
    CHECK(l.trigger == DialogTrigger::ScriptOnly && l.range == 4.5f &&
          l.charsPerSecond == 0 && !l.repeatable && l.freezePlayer);
    CHECK(in.entities[0].uiVisible && !in.entities[1].uiVisible);
    CHECK(!in.entities[1].dialog.enabled);

    // A v1.10 file (no v1.11 block) loads with defaults.
    IlmeeeScene old;
    old.entities = {Entity("Old", -1)};
    CHECK(SaveScene(file.string(), old));
    std::vector<char> bytes = ReadAll(file);
    bytes[6] = 10; bytes.resize(bytes.size() - kNprBytes);
    bytes[7] = 0;
    // uiVisible + dialog with empty strings: 4 + 4 + 32 + 2 + 2 + 4*4.
    constexpr int kV11Bytes = 4 + 4 + 32 + 2 + 2 + 16;
    bytes.erase(bytes.end() - 16 - kV11Bytes - kAnimationBytes, bytes.end() - 16);
    WriteAll(file, bytes);
    CHECK(LoadScene(file.string(), in));
    CHECK(in.entities.size() == 1 && in.entities[0].uiVisible &&
          !in.entities[0].dialog.enabled);
    CHECK(in.backgroundColor == IlmeeeScene().backgroundColor);
  }

  // v1.12: animation binding and defaults when loading a real v1.11 layout.
  {
    IlmeeeScene scene;
    scene.entities = {Entity("Animated", -1), Entity("Static", -1)};
    scene.entities[0].animation = {true, "assets/animations/idle.ilmeeeanim", 0.75f, false};
    scene.entities[0].animation.controller = "assets/controllers/Wise.ilmeeecontroller";
    CHECK(SaveScene(file.string(), scene));
    IlmeeeScene loaded;
    CHECK(LoadScene(file.string(), loaded));
    const auto &a = loaded.entities[0].animation;
    CHECK(a.enabled && a.clip == scene.entities[0].animation.clip);
    CHECK(a.speed == 0.75f && !a.loop);
    CHECK(a.controller == scene.entities[0].animation.controller);
    CHECK(!loaded.entities[1].animation.enabled);
    scene.entities = {Entity("Legacy", -1)};
    CHECK(SaveScene(file.string(), scene));
    auto bytes = ReadAll(file);
    bytes[6] = 11; bytes.resize(bytes.size() - kNprBytes); bytes[7] = 0;
    bytes.erase(bytes.end() - 16 - kAnimationBytes, bytes.end() - 16);
    WriteAll(file, bytes);
    CHECK(LoadScene(file.string(), loaded));
    CHECK(!loaded.entities[0].animation.enabled && loaded.entities[0].animation.clip.empty());
    CHECK(loaded.entities[0].animation.controller.empty());
    CHECK(loaded.backgroundColor == scene.backgroundColor);
  }

  // World Text is not a Canvas element; all its appearance and transform
  // fields survive, including a parent link and native script bindings.
  {
    IlmeeeScene s;
    s.entities = {Entity("NPC", -1), Entity("Name", 0), Entity("After", -1)};
    auto &e = s.entities[1];
    e.kind = PrimitiveKind::WorldText;
    e.position = {0, 2, 0};
    e.worldText = {"Wise\nNPC", 0.35f, {0.2f, 0.5f, 0.8f, 0.7f}, 2, false};
    e.scripts.push_back({"assets/scripts/Name.cpp", "Name", true, {}});
    CHECK(!IsUiElementKind(e.kind));
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene loaded;
    CHECK(LoadScene(file.string(), loaded));
    CHECK(loaded.entities.size() == 3);
    const auto &back = loaded.entities[1];
    CHECK(back.kind == PrimitiveKind::WorldText && back.parent == 0);
    CHECK(back.position == e.position && back.worldText.text == e.worldText.text);
    CHECK(back.worldText.size == 0.35f && back.worldText.color == e.worldText.color);
    CHECK(back.worldText.alignment == 2 && !back.worldText.visible);
    CHECK(back.scripts.size() == 1 && back.scripts[0].className == "Name");
    CHECK(loaded.entities[2].name == "After");
    // Older players must reject, not misread WorldText data as an entity.
    auto bytes = ReadAll(file);
    bytes[6] = 12; bytes.resize(bytes.size() - kNprBytes);
    WriteAll(file, bytes);
    CHECK(!LoadScene(file.string(), loaded));
  }

  // v1.12 world entities are unchanged; malformed Text fields get safe
  // defaults/clamps before the renderer consumes them.
  {
    IlmeeeScene s;
    s.entities = {Entity("Legacy", -1)};
    CHECK(SaveScene(file.string(), s));
    auto bytes = ReadAll(file);
    bytes[6] = 12; bytes.resize(bytes.size() - kNprBytes);
    bytes.erase(bytes.end() - 18 - kSpringBytes - kPhysicsBytes, bytes.end() - 16); // remove v1.16 controller, v1.17 springs and v1.18 physics
    WriteAll(file, bytes);
    IlmeeeScene loaded;
    CHECK(LoadScene(file.string(), loaded));
    CHECK(loaded.entities[0].name == "Legacy");
    s.entities[0].kind = PrimitiveKind::WorldText;
    s.entities[0].worldText.size = -100;
    s.entities[0].worldText.color = {-2, 3, 0.5f, 4};
    s.entities[0].worldText.alignment = 99;
    CHECK(SaveScene(file.string(), s));
    CHECK(LoadScene(file.string(), loaded));
    CHECK(loaded.entities[0].worldText.size == 0.5f);
    CHECK(loaded.entities[0].worldText.color == glm::vec4(0, 1, 0.5f, 1));
    CHECK(loaded.entities[0].worldText.alignment == 1);
  }

  // Dialog script parsing and UTF-8 typing.
  {
    const auto lines = ParseDialogScript(
        "# intro\r\nSakura: Halo!\n\n  Apa kabar?  \n: Angin bertiup.\n"
        "Jam 10:30 sudah lewat\nBaris\\npanjang\nKosong: \n", "Npc");
    CHECK(lines.size() == 6);
    CHECK(lines[0].speaker == "Sakura" && lines[0].text == "Halo!");
    CHECK(lines[1].speaker == "Npc" && lines[1].text == "Apa kabar?");
    CHECK(lines[2].speaker.empty() && lines[2].text == "Angin bertiup.");
    CHECK(lines[3].speaker == "Npc" && lines[3].text == "Jam 10:30 sudah lewat");
    CHECK(lines[4].text == "Baris\npanjang");
    // "Name:" without text after it is plain text, not an empty line.
    CHECK(lines[5].speaker == "Npc" && lines[5].text == "Kosong:");
    CHECK(Utf8Length("héllo") == 5);
    CHECK(Utf8Prefix("héllo", 2) == "hé" && Utf8Prefix("héllo", 0).empty());
    CHECK(Utf8Prefix("héllo", 99) == "héllo");
  }
  // v1.15 NPR lighting round-trips; out-of-range values are clamped and a
  // v1.14 file (no NPR block) loads with NPR off.
  {
    IlmeeeScene s;
    s.entities = {Entity("Toon", -1)};
    s.npr.enabled = true;
    s.npr.bands = 3;
    s.npr.softness = 0.2f;
    s.npr.shadowColor = {0.5f, 0.4f, 0.6f};
    s.npr.rim = false;
    s.npr.specular = true;
    s.npr.specularSize = 0.9f; // clamped to 0.5
    s.npr.outlineColor = {0.1f, 0.2f, 0.3f};
    s.npr.outlineWidth = 2.5f;
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in;
    CHECK(LoadScene(file.string(), in));
    CHECK(in.npr.enabled && !in.npr.rim && in.npr.specular && in.npr.outline);
    CHECK(in.npr.bands == 3 && in.npr.softness == 0.2f);
    CHECK(in.npr.shadowColor == glm::vec3(0.5f, 0.4f, 0.6f));
    CHECK(in.npr.specularSize == 0.5f);
    CHECK(in.npr.outlineColor == glm::vec3(0.1f, 0.2f, 0.3f));
    CHECK(in.npr.outlineWidth == 2.5f);

    auto bytes = ReadAll(file);
    bytes[6] = 14; bytes.resize(bytes.size() - kNprBytes);
    bytes.erase(bytes.end() - 18 - kSpringBytes - kPhysicsBytes, bytes.end() - 16); // remove v1.16 controller, v1.17 springs and v1.18 physics
    WriteAll(file, bytes);
    CHECK(LoadScene(file.string(), in));
    CHECK(!in.npr.enabled && in.npr.bands == NprSettings().bands);
  }

  // A real v1.15 layout retains NPR and defaults to single-clip playback.
  {
    IlmeeeScene s; s.entities = {Entity("Legacy15", -1)}; s.npr.enabled = true;
    CHECK(SaveScene(file.string(), s));
    auto bytes = ReadAll(file); bytes[6] = 15;
    bytes.erase(bytes.end() - kNprBytes - 18 - kSpringBytes - kPhysicsBytes, bytes.end() - kNprBytes - 16);
    WriteAll(file, bytes);
    IlmeeeScene loaded; CHECK(LoadScene(file.string(), loaded));
    CHECK(loaded.entities[0].animation.controller.empty() && loaded.npr.enabled);
  }
  // v1.17 spring bones round-trip; a v1.16 file loads them disabled.
  {
    IlmeeeScene s; s.entities = {Entity("Hair", -1)};
    auto &spring = s.entities[0].springBones;
    spring.enabled = true; spring.wind = {0.5f, 0, 0};
    SpringBoneChain chain; chain.rootBone = "前髪1"; chain.stiffness = 4;
    chain.drag = 0.2f; chain.gravity = 2; chain.hitRadius = 0.1f; chain.useColliders = false;
    spring.chains = {chain};
    SpringCollider collider; collider.bone = "頭"; collider.offset = {0, 1, 0};
    collider.tailOffset = {0, 2, 0}; collider.radius = 0.7f;
    spring.colliders = {collider};
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene in; CHECK(LoadScene(file.string(), in));
    const auto &got = in.entities[0].springBones;
    CHECK(got.enabled && got.wind == glm::vec3(0.5f, 0, 0));
    CHECK(got.chains.size() == 1 && got.chains[0].rootBone == "前髪1");
    CHECK(got.chains[0].stiffness == 4 && got.chains[0].drag == 0.2f);
    CHECK(got.chains[0].gravity == 2 && got.chains[0].hitRadius == 0.1f);
    CHECK(!got.chains[0].useColliders);
    CHECK(got.colliders.size() == 1 && got.colliders[0].bone == "頭");
    CHECK(got.colliders[0].tailOffset == glm::vec3(0, 2, 0) && got.colliders[0].radius == 0.7f);

    s.entities[0].springBones = {};
    CHECK(SaveScene(file.string(), s));
    auto bytes = ReadAll(file); bytes[6] = 16;
    bytes.erase(bytes.end() - kNprBytes - 16 - kSpringBytes - kPhysicsBytes, bytes.end() - kNprBytes - 16);
    WriteAll(file, bytes);
    IlmeeeScene legacy; CHECK(LoadScene(file.string(), legacy));
    CHECK(!legacy.entities[0].springBones.enabled && legacy.entities[0].springBones.chains.empty());
  }
  // v1.21 bloom: round trip, clamping, and v1.20 files load with bloom off.
  {
    const fs::path file = dir / "bloom.ilmeeescene";
    IlmeeeScene s;
    s.entities.push_back(SceneEntity{});
    s.bloom.enabled = true;
    s.bloom.sceneView = true;
    s.bloom.threshold = 0.6f;
    s.bloom.softKnee = 0.3f;
    s.bloom.intensity = 2.5f;
    s.bloom.radius = 0.75f;
    s.bloom.tint = {1.0f, 0.5f, 0.25f};
    s.bloom.iterations = 7;
    CHECK(SaveScene(file.string(), s));
    IlmeeeScene got;
    CHECK(LoadScene(file.string(), got));
    CHECK(got.bloom.enabled && got.bloom.sceneView);
    CHECK(got.bloom.threshold == 0.6f && got.bloom.softKnee == 0.3f);
    CHECK(got.bloom.intensity == 2.5f && got.bloom.radius == 0.75f);
    CHECK(got.bloom.tint == glm::vec3(1.0f, 0.5f, 0.25f));
    CHECK(got.bloom.iterations == 7);
    CHECK(got.npr.enabled == s.npr.enabled); // NPR still read before it

    s.bloom.intensity = 99.0f;
    s.bloom.iterations = 40;
    s.bloom.radius = 0.0f;
    CHECK(SaveScene(file.string(), s));
    CHECK(LoadScene(file.string(), got));
    CHECK(got.bloom.intensity == 10.0f && got.bloom.iterations == 8 &&
          got.bloom.radius == 0.1f);

    auto bytes = ReadAll(file);
    bytes[6] = 20; // v1.20: no bloom block
    bytes.resize(bytes.size() - kBloomBytes - kRenderOverrideBytes);
    WriteAll(file, bytes);
    IlmeeeScene legacy;
    legacy.bloom.enabled = true; // must be reset by the loader
    CHECK(LoadScene(file.string(), legacy));
    CHECK(!legacy.bloom.enabled && legacy.bloom.iterations == 6);

    // v1.22: hidden objects and tints round-trip, sparse.
    {
      IlmeeeScene r = DefaultScene();
      r.entities[0].visible = false;
      r.entities[0].tint = glm::vec3(1.0f, 0.2f, 0.2f);
      CHECK(SaveScene(file.string(), r));
      IlmeeeScene back;
      CHECK(LoadScene(file.string(), back));
      CHECK(!back.entities[0].visible &&
            back.entities[0].tint == glm::vec3(1.0f, 0.2f, 0.2f));
    }

    BloomSettings preset;
    CHECK(ApplyBloomPreset(preset, "neon_night") && preset.enabled &&
          preset.iterations == 7);
    CHECK(!ApplyBloomPreset(preset, "nope"));
  }
  // .ilmeeeprefab: subtree extraction, own magic, fresh ids + remapping.
  {
    IlmeeeScene world;
    auto add = [&](const char *name, int parent, uint64_t id) {
      SceneEntity e;
      e.name = name;
      e.parent = parent;
      e.objectId = id;
      world.entities.push_back(e);
      return (int)world.entities.size() - 1;
    };
    add("Player", -1, 10);                      // 0
    const int npc = add("Npc", -1, 20);         // 1
    add("Hat", npc, 21);                        // 2
    add("Other", -1, 30);                       // 3
    const int cam = add("NpcCam", npc, 22);     // 4
    add("Badge", 2, 23);                        // 5 (grandchild)
    SceneEntity ui;
    ui.kind = PrimitiveKind::UiText;
    ui.objectId = 40;
    world.entities.push_back(ui);               // 6
    world.entities[(size_t)npc].position = {5, 0, 1};
    world.entities[(size_t)npc].movementRig.camera = cam;
    world.entities[2].movementRig.camera = 0;   // camera outside the prefab
    // Script refs: internal (Hat), external (Player), list with both.
    ScriptValue toHat;
    toHat.name = "Hat";
    toHat.type = ScriptValueType::Object;
    toHat.object = 21;
    ScriptValue toPlayer = toHat;
    toPlayer.name = "Player";
    toPlayer.object = 10;
    ScriptValue list;
    list.name = "Friends";
    list.type = ScriptValueType::List;
    list.elementType = ScriptValueType::Object;
    list.items = {toHat, toPlayer};
    ScriptValue prefabField;
    prefabField.name = "Bullet";
    prefabField.type = ScriptValueType::Asset;
    prefabField.string = "assets/prefabs/Bullet.ilmeeeprefab";
    world.entities[(size_t)npc].scripts.push_back(
        {"assets/scripts/PartyMember.cpp", "PartyMember", true,
         {toHat, toPlayer, list, prefabField}});
    world.entities[(size_t)npc].dialog.box = 40; // scene UI element

    IlmeeeScene prefab = ExtractSubtree(world, npc);
    CHECK(prefab.entities.size() == 4);
    CHECK(prefab.entities[0].name == "Npc" && prefab.entities[0].parent == -1);
    CHECK(prefab.entities[0].position == glm::vec3(5, 0, 1));
    CHECK(prefab.entities[1].name == "Hat" && prefab.entities[1].parent == 0);
    CHECK(prefab.entities[2].name == "NpcCam" && prefab.entities[2].parent == 0);
    CHECK(prefab.entities[3].name == "Badge" && prefab.entities[3].parent == 1);
    CHECK(prefab.entities[0].movementRig.camera == 2); // rebased
    CHECK(prefab.entities[1].movementRig.camera == -1); // outside → Game view
    CHECK(ValidPrefab(prefab));
    CHECK(ExtractSubtree(world, 6).entities.empty()); // UI root
    CHECK(ExtractSubtree(world, 99).entities.empty());
    const auto external = ExternalReferences(prefab);
    CHECK(external.size() == 2); // Player + Friends (has Player)
    CHECK(external[0] == "Npc/PartyMember.Player");

    const fs::path prefabFile = dir / "Npc.ilmeeeprefab";
    CHECK(SavePrefab(prefabFile.string(), prefab));
    CHECK(!fs::exists(prefabFile.string() + ".tmp"));
    IlmeeeScene loaded;
    CHECK(LoadPrefab(prefabFile.string(), loaded));
    CHECK(loaded.entities.size() == 4 && loaded.entities[3].parent == 1);
    CHECK(loaded.entities[0].scripts.size() == 1 &&
          loaded.entities[0].scripts[0].values[3].string ==
              "assets/prefabs/Bullet.ilmeeeprefab");
    IlmeeeScene asScene;
    CHECK(!LoadScene(prefabFile.string(), asScene)); // magic differs
    const fs::path sceneFile = dir / "world.ilmeeescene";
    CHECK(SaveScene(sceneFile.string(), world));
    CHECK(!LoadPrefab(sceneFile.string(), asScene));
    IlmeeeScene broken = prefab;
    broken.entities[2].parent = 3; // parent after child
    CHECK(!ValidPrefab(broken) && !SavePrefab((dir / "bad.ilmeeeprefab").string(), broken));
    broken = prefab;
    broken.entities.push_back(ui);
    CHECK(!ValidPrefab(broken));
    CHECK(!ValidPrefab(IlmeeeScene{}));
    CHECK(IsPrefabPath("a/B.IlmeeePrefab") && !IsPrefabPath("a/b.ilmeeescene"));

    // Two copies: new ids, internal refs follow their own copy, external
    // refs (Player, the dialog's UI box) are kept.
    IlmeeeScene a = loaded, b = loaded;
    const auto idsA = AssignFreshObjectIds(a);
    AssignFreshObjectIds(b);
    CHECK(idsA.size() == 4 && idsA.at(21) == a.entities[1].objectId);
    std::set<uint64_t> all;
    for (const auto *copy : {&a, &b})
      for (const auto &e : copy->entities) all.insert(e.objectId);
    CHECK(all.size() == 8 && !all.contains(20) && !all.contains(21));
    const auto &va = a.entities[0].scripts[0].values;
    const auto &vb = b.entities[0].scripts[0].values;
    CHECK(va[0].object == a.entities[1].objectId);
    CHECK(vb[0].object == b.entities[1].objectId);
    CHECK(va[0].object != vb[0].object);
    CHECK(va[1].object == 10 && vb[1].object == 10);
    CHECK(va[2].items[0].object == a.entities[1].objectId);
    CHECK(va[2].items[1].object == 10);
    CHECK(a.entities[0].dialog.box == 40);
    CHECK(ExternalReferences(a).size() == 2);
  }
  // Sprites and the first scene of a 2D project.
  {
    IlmeeeScene s = DefaultScene2D();
    CHECK(s.entities.size() == 2);
    s.entities[1].surfaceTextures.push_back({0, "assets/textures/hero.png"});
    IlmeeeScene in;
    CHECK(LoadSceneFromBytes(SaveSceneToBytes(s), in));
    CHECK(in.entities.size() == 2);
    CHECK(in.entities[0].kind == PrimitiveKind::Camera &&
          in.entities[0].camProjection == 1 &&
          in.entities[0].camOrthoSize == 5.4f && in.entities[0].position.z == 10.0f);
    CHECK(in.entities[1].kind == PrimitiveKind::Sprite &&
          in.entities[1].surfaceTextures.size() == 1 &&
          in.entities[1].surfaceTextures[0].texturePath ==
              "assets/textures/hero.png");
  }
  fs::remove_all(dir);
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
