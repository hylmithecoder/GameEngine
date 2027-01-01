// Creates a disposable game folder with a liminal corridor (walls, a PMX
// character, cut-out hair, world text, toon outlines) to look at scene fog:
//   MakeFogPreview <empty folder> [off|linear|exp|exp2|height] [model.pmx]
//   IlmeeePlayer --game <folder> --screenshot fog.png --frames 5
// The corridor is longer than the camera's far plane on purpose: with fog on
// its end must dissolve into the background without a visible cut.
#include "core_engine/IlmeeeScene.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace ilmeee;

static bool SetFog(IlmeeeScene &scene, const std::string &preset) {
  FogSettings &fog = scene.fog;
  fog.enabled = preset != "off";
  if (preset == "linear") {
    fog.mode = FogMode::Linear;
    fog.start = 4.0f;
    fog.end = 30.0f;
  } else if (preset == "exp") {
    fog.mode = FogMode::Exponential;
    fog.density = 0.02f; // still ~15% clear at the far plane
  } else if (preset == "exp2") {
    fog.mode = FogMode::ExponentialSquared;
    fog.density = 0.05f;
  } else if (preset == "height") {
    fog.mode = FogMode::ExponentialSquared;
    fog.density = 0.02f;
    fog.heightFog = true;
    fog.heightDensity = 0.6f;
    fog.heightFalloff = 2.5f;
  } else {
    return preset == "off";
  }
  return true;
}

int main(int argc, char **argv) {
  if (argc < 2 || argc > 4) return 2;
  const fs::path root = fs::absolute(argv[1]);
  const std::string preset = argc > 2 ? argv[2] : "exp2";
  const fs::path engine = ILMEEE_ENGINE_ROOT;
  const fs::path model =
      argc > 3 ? fs::absolute(argv[3]) : engine / "assets/3dmodels/belle/belle.pmx";
  IlmeeeScene scene;
  if (!SetFog(scene, preset)) { std::cerr << "Unknown preset " << preset << '\n'; return 2; }
  fs::create_directories(root / "scenes");
  if (fs::exists(root / "game.json")) { std::cerr << "Folder must be empty\n"; return 2; }

  // Deliberately not the fog colour: any leak of it is easy to see.
  scene.backgroundColor = {0.55f, 0.10f, 0.45f, 1.0f};
  scene.npr.enabled = true;
  uint64_t id = 1;
  const auto add = [&](const char *name, PrimitiveKind kind, glm::vec3 pos,
                       glm::vec3 scale, glm::vec3 tint = glm::vec3(1.0f)) -> SceneEntity & {
    SceneEntity e;
    e.objectId = id++;
    e.name = name;
    e.kind = kind;
    e.position = pos;
    e.scale = scale;
    e.tint = tint;
    scene.entities.push_back(e);
    return scene.entities.back();
  };
  add("Camera", PrimitiveKind::Camera, {0, 1.5f, 0}, glm::vec3(1)).camFar = 100.0f;
  SceneEntity &sun = add("Light", PrimitiveKind::Light, {0, 4, 0}, glm::vec3(1));
  sun.rotationEuler = {-50, 20, 0};
  // 2 m segments; the open end is 160 m away, past the far plane.
  for (int i = 0; i < 80; ++i) {
    const float z = 1.0f - 2.0f * (float)i;
    const float shade = i % 2 ? 1.0f : 0.9f;
    add("Floor", PrimitiveKind::Cube, {0, -0.05f, z}, {4, 0.1f, 2}, glm::vec3(0.95f, 0.9f, 0.7f) * shade);
    add("Ceiling", PrimitiveKind::Cube, {0, 3.05f, z}, {4, 0.1f, 2}, glm::vec3(shade));
    add("Wall L", PrimitiveKind::Cube, {-2.05f, 1.5f, z}, {0.1f, 3, 2}, glm::vec3(shade));
    add("Wall R", PrimitiveKind::Cube, {2.05f, 1.5f, z}, {0.1f, 3, 2}, glm::vec3(shade));
  }
  for (int i = 0; i < 6; ++i) {
    const float z = -5.0f - 7.0f * (float)i;
    add("Pillar", PrimitiveKind::Cube, {1.7f, 1.5f, z}, {0.4f, 3, 0.4f}, {0.8f, 0.25f, 0.2f});
    SceneEntity &sign = add("Sign", PrimitiveKind::WorldText, {-0.9f, 2.5f, z}, glm::vec3(1));
    sign.worldText.text = "EXIT 8";
    sign.worldText.size = 0.4f;
    sign.worldText.color = {1.0f, 0.85f, 0.1f, 1.0f};
  }
  std::error_code ec;
  if (fs::is_regular_file(model)) {
    const fs::path dst = root / "assets/models/character";
    fs::create_directories(dst);
    fs::copy(model.parent_path(), dst, fs::copy_options::recursive);
    for (int i = 0; i < 3; ++i) {
      SceneEntity &npc = add("Character", PrimitiveKind::ExternalPmx,
                             {0.9f - 0.9f * (float)i, 0.75f, -3.5f - 9.0f * (float)i}, glm::vec3(1));
      npc.externalPath = (fs::path("assets/models/character") / model.filename()).generic_string();
    }
  } else {
    std::cerr << "No PMX at " << model << ", corridor only\n";
  }

  std::ofstream(root / "game.json")
      << R"({"name":"Fog Preview","startScene":"scenes/main.ilmeeescene","window":{"width":960,"height":640}})";
  fs::create_directories(root / "assets/shaders");
  fs::copy(engine / "assets/shaders/vulkan", root / "assets/shaders/vulkan", fs::copy_options::recursive);
  fs::create_directories(root / "assets/fonts");
  fs::copy_file(engine / "assets/fonts/MiSansLatin-Regular.ttf",
                root / "assets/fonts/MiSansLatin-Regular.ttf", ec);
  if (!SaveScene((root / "scenes/main.ilmeeescene").string(), scene)) return 1;
  std::cout << root.string() << '\n';
}
