// Creates a game folder that shows what the part-based prop generator does:
// three school toilets and three bookshelves, one seed each, every one of them
// clean (left) and worn (right), in a generated room.
//   MakePropShowcase <empty folder> [all|toilet|shelf] [npr]
//   IlmeeePlayer --game <folder> --screenshot props.png --frames 5
// Every prop has its .ilmeeeenv.json next to the glTF, so the folder can also
// be opened as a project to change the props in the Inspector.
#include "core_engine/EnvironmentGenerator.hpp"
#include "core_engine/IlmeeeScene.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace ilmeee;
using namespace ilmeee::envgen;

int main(int argc, char **argv) {
  if (argc < 2 || argc > 4) {
    std::cerr << "MakePropShowcase <empty folder> [all|toilet|shelf] [npr]\n";
    return 2;
  }
  const fs::path root = fs::absolute(argv[1]);
  const std::string view = argc > 2 ? argv[2] : "all";
  const fs::path engine = ILMEEE_ENGINE_ROOT;
  std::error_code ec;
  if (fs::exists(root, ec) && !fs::is_empty(root, ec)) {
    std::cerr << "Folder must be empty\n";
    return 2;
  }
  fs::create_directories(root / "scenes");

  IlmeeeScene scene;
  scene.backgroundColor = {0.16f, 0.18f, 0.20f, 1.0f};
  scene.npr.enabled = argc > 3 && std::string(argv[3]) == "npr";
  uint64_t id = 1;

  // Bakes a recipe and places it with its origin at `position`. The engine
  // centres imported models and fits them into 1.5 units; undo both.
  const auto place = [&](const EnvironmentRecipe &recipe, const char *folder,
                         glm::vec3 position) {
    const auto start = std::chrono::steady_clock::now();
    const std::string stem = EnvironmentFileStem(recipe.name);
    const fs::path rel = fs::path("assets") / folder / stem;
    BakeResult baked;
    std::string error;
    BakeOptions options;
    options.projectRoot = root.string();
    if (!BakeEnvironment(recipe, (root / rel).string(), baked, error, options)) {
      std::cerr << recipe.name << ": " << error << '\n';
      std::exit(1);
    }
    const glm::vec3 size = baked.boundsMax - baked.boundsMin;
    SceneEntity e;
    e.objectId = id++;
    e.name = recipe.name;
    e.kind = PrimitiveKind::ExternalObj;
    e.externalPath = (rel / (stem + ".gltf")).generic_string();
    e.position = position + (baked.boundsMin + baked.boundsMax) * 0.5f;
    e.scale = glm::vec3(std::max({size.x, size.y, size.z}) / 1.5f);
    scene.entities.push_back(e);
    std::cout << recipe.name << ": " << baked.triangleCount << " triangles, "
              << std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - start).count()
              << " ms\n";
  };
  const auto add = [&](const char *name, PrimitiveKind kind, glm::vec3 pos) -> SceneEntity & {
    SceneEntity e;
    e.objectId = id++;
    e.name = name;
    e.kind = kind;
    e.position = pos;
    scene.entities.push_back(e);
    return scene.entities.back();
  };
  const auto label = [&](const std::string &text, glm::vec3 pos, float size) {
    SceneEntity &e = add("Label", PrimitiveKind::WorldText, pos);
    e.worldText.text = text;
    e.worldText.size = size;
    e.worldText.color = {0.96f, 0.93f, 0.84f, 1.0f};
  };

  SceneEntity &camera = add("Camera", PrimitiveKind::Camera, {0.0f, 2.0f, 4.9f});
  camera.rotationEuler = {-11.0f, 0.0f, 0.0f};
  if (view == "toilet") {
    camera.position = {0.0f, 1.15f, 2.6f};
    camera.rotationEuler = {-17.0f, 0.0f, 0.0f};
  } else if (view == "shelf") {
    camera.position = {0.0f, 1.25f, 1.6f};
    camera.rotationEuler = {-4.0f, 0.0f, 0.0f};
  }
  SceneEntity &sun = add("Light", PrimitiveKind::Light, {0.0f, 5.0f, 2.0f});
  sun.rotationEuler = {-48.0f, 28.0f, 0.0f};
  sun.lightIntensity = 0.62f;
  for (const float x : {-2.6f, 2.6f}) {
    SceneEntity &lamp = add("Lamp", PrimitiveKind::Light, {x, 2.7f, 0.9f});
    lamp.lightType = 1;
    lamp.lightRange = 7.0f;
    lamp.lightIntensity = 0.55f;
    lamp.lightColor = {1.0f, 0.90f, 0.74f};
  }

  EnvironmentRecipe room;
  room.name = "Ruang Contoh";
  room.kind = "room";
  room.width = 10.0f;
  room.length = 12.0f;
  room.height = 3.0f;
  room.ceiling = false;
  room.beams = false;
  room.propDensity = 0.0f;
  room.lightCount = 0;
  room.useDefaultOpenings = false;
  room.wear = 0.22f;
  room.seed = 5;
  room.materials["floor"] = {"tile", "#A9AAA2", "", 1.6f, 0.25f};
  room.materials["wall"] = {"plaster", "#9DB0A6", "", 2.6f, 0.25f};
  place(room, "environments", {0.0f, 0.0f, 2.4f}); // the camera is inside

  const uint32_t seeds[3] = {11, 58, 207};
  const struct { const char *name, *clean, *worn; float cleanWear, wornWear, z, spread; } rows[2] = {
      {"Rak Buku", "rak_buku_rapi", "rak_buku_berantakan", 0.05f, 0.85f, -3.1f, 1.0f},
      {"Toilet Sekolah", "toilet_sekolah_bersih", "toilet_sekolah_kotor", 0.04f, 0.85f, 0.2f, 0.62f}};
  for (const auto &row : rows)
    for (int worn = 0; worn < 2; ++worn)
      for (int i = 0; i < 3; ++i) {
        PropPreset preset;
        if (!FindPropPreset({}, worn ? row.worn : row.clean, preset)) return 1;
        EnvironmentRecipe prop;
        prop.name = std::string(row.name) + (worn ? " Kusam " : " Bersih ") + std::to_string(i + 1);
        prop.kind = "prop";
        prop.propType = preset.type;
        prop.prop = preset.spec;
        prop.seed = seeds[i];
        prop.wear = worn ? row.wornWear : row.cleanWear;
        const float x = (worn ? 0.75f : -3.35f) + 1.3f * (float)i;
        place(prop, "props", {x * row.spread, 0.0f, row.z});
      }
  label("BERSIH", {-2.45f, 2.62f, -3.3f}, 0.24f);
  label("KUSAM", {1.65f, 2.62f, -3.3f}, 0.24f);

  std::ofstream(root / "game.json")
      << R"({"name":"Prop Showcase","startScene":"scenes/main.ilmeeescene","window":{"width":1280,"height":720}})";
  fs::create_directories(root / "assets/shaders");
  fs::copy(engine / "assets/shaders/vulkan", root / "assets/shaders/vulkan", fs::copy_options::recursive);
  fs::create_directories(root / "assets/fonts");
  fs::copy_file(engine / "assets/fonts/MiSansLatin-Regular.ttf",
                root / "assets/fonts/MiSansLatin-Regular.ttf", ec);
  if (!SaveScene((root / "scenes/main.ilmeeescene").string(), scene)) return 1;
  std::cout << root.string() << '\n';
}
