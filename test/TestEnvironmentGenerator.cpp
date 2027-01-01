// Procedural environment & prop generator unit tests.
//   nix-shell --run "cmake --build build --target TestEnvironmentGenerator && ./build/bin/TestEnvironmentGenerator"
#include "../include/core_engine/EnvironmentGenerator.hpp"
#include "../include/core_engine/GltfModel.hpp"

#include <cassert>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
using namespace ilmeee::envgen;

int main() {
  const fs::path tempRoot =
      fs::temp_directory_path() /
      ("ilmeee_envgen_test_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(tempRoot);

  // 1. Catalog sanity
  const auto catalog = CatalogToJson();
  assert(catalog["presets"].is_array() && catalog["presets"].size() == 7);
  assert(catalog["kinds"].is_array() && catalog["kinds"].size() == 10);
  assert(catalog["materialTypes"].is_array() &&
         catalog["materialTypes"].size() == 13);
  assert(catalog["propTypes"].is_array() && catalog["propTypes"].size() == 16);

  // 2. Bake every built-in preset and verify glTF roundtrip via ilmeee::gltf::Load
  for (const auto &preset : BuiltinPresets()) {
    const fs::path outDir = tempRoot / preset.id;
    BakeResult baked;
    std::string err;
    assert(BakeEnvironment(preset.recipe, outDir.string(), baked, err));
    assert(fs::is_regular_file(baked.gltfPath));
    assert(fs::is_regular_file(baked.binPath));
    assert(fs::is_regular_file(baked.recipePath));
    assert(!baked.texturePaths.empty());
    for (const auto &tp : baked.texturePaths)
      assert(fs::is_regular_file(tp));
    assert(baked.triangleCount > 20);
    assert(baked.vertexCount > 40);
    assert(baked.materialCount >= 2);
    assert(!baked.anchors.empty());
    assert(!baked.lights.empty());

    // Roundtrip load with engine's real glTF loader
    ilmeee::gltf::Model loaded;
    assert(ilmeee::gltf::Load(baked.gltfPath, loaded, err));
    assert(loaded.vertices.size() == baked.vertexCount);
    assert(loaded.indices.size() == baked.triangleCount * 3);
    assert(loaded.parts.size() == baked.materialCount);
    for (const auto &part : loaded.parts) {
      assert(!part.texturePath.empty());
      assert(fs::is_regular_file(part.texturePath));
      assert(part.indexCount > 0);
    }
    for (const auto &v : loaded.vertices) {
      assert(std::isfinite(v.pos.x) && std::isfinite(v.pos.y) &&
             std::isfinite(v.pos.z));
      assert(std::isfinite(v.normal.x) && std::isfinite(v.normal.y) &&
             std::isfinite(v.normal.z));
      assert(glm::length(v.normal) > 0.9f);
    }

    // Sibling recipe discovery
    assert(FindEnvironmentRecipeForAsset(baked.gltfPath) == baked.recipePath);
  }

  // 3. Test additional interior kinds (l_corridor, stairwell) & explicit openings
  {
    EnvironmentRecipe r;
    r.name = "CustomStairs";
    r.kind = "stairwell";
    r.width = 6.0f;
    r.length = 8.0f;
    r.height = 3.6f;
    BakeResult baked;
    std::string err;
    assert(BakeEnvironment(r, (tempRoot / "stairwell").string(), baked, err));
    bool hasLanding = false;
    for (const auto &[k, p] : baked.anchors) {
      if (k == "upper_landing" && p.y > 2.0f)
        hasLanding = true;
    }
    assert(hasLanding);
  }
  {
    EnvironmentRecipe r;
    r.name = "LHall";
    r.kind = "l_corridor";
    r.width = 3.5f;
    r.length = 12.0f;
    r.height = 3.2f;
    BakeResult baked;
    std::string err;
    assert(BakeEnvironment(r, (tempRoot / "l_corridor").string(), baked, err));
    assert(baked.boundsMax.x > r.width * 0.5f + 4.0f);
  }

  // 4. Test all 16 standalone props via kind="prop"
  for (const auto &propType : SupportedPropTypes()) {
    EnvironmentRecipe r;
    r.name = "Prop_" + propType;
    r.kind = "prop";
    r.propType = propType;
    r.seed = 99;
    BakeResult baked;
    std::string err;
    assert(BakeEnvironment(r, (tempRoot / ("prop_" + propType)).string(), baked,
                           err));
    assert(baked.triangleCount >= 12);
    ilmeee::gltf::Model loaded;
    assert(ilmeee::gltf::Load(baked.gltfPath, loaded, err));
    assert(!loaded.vertices.empty());
  }

  // 5. Determinism & recipe patch/roundtrip
  {
    EnvironmentRecipe r;
    std::string err;
    const nlohmann::json patch = {
        {"preset", "abandoned_room"},
        {"name", "PatchedRoom"},
        {"width", 9.5},
        {"wear", 0.85},
        {"materials", {{"floor", {{"type", "brick"}, {"color", "#553322"}}}}},
        {"openings",
         {{{"wall", "north"}, {"type", "archway"}, {"width", 2.0}, {"height", 2.5}}}},
        {"props",
         {{{"type", "table"}, {"position", {0.0, 0.0, 0.0}}, {"yaw", 45.0}}}}};
    assert(ApplyEnvironmentRecipePatch(r, patch, err));
    assert(r.name == "PatchedRoom");
    assert(std::abs(r.width - 9.5f) < 1e-4f);
    assert(r.materials.at("floor").type == "brick");
    assert(r.openings.size() == 1 && r.openings[0].type == "archway");
    assert(r.props.size() == 1 && r.props[0].type == "table");

    BakeResult b1, b2;
    assert(BakeEnvironment(r, (tempRoot / "det1").string(), b1, err));
    assert(BakeEnvironment(r, (tempRoot / "det2").string(), b2, err));
    assert(b1.vertexCount == b2.vertexCount);
    assert(b1.triangleCount == b2.triangleCount);
    assert(glm::length(b1.boundsMin - b2.boundsMin) < 1e-5f);
    assert(glm::length(b1.boundsMax - b2.boundsMax) < 1e-5f);

    EnvironmentRecipe reloaded;
    assert(LoadEnvironmentRecipe(b1.recipePath, reloaded, err));
    assert(reloaded.name == r.name);
    assert(reloaded.kind == r.kind);
    assert(reloaded.materials.at("floor").type == "brick");
    assert(reloaded.openings.size() == 1);
    assert(reloaded.props.size() == 1);

    // Invalid patch must fail cleanly without mutating recipe
    std::string badErr;
    assert(!ApplyEnvironmentRecipePatch(reloaded, {{"kind", "spaceship"}},
                                        badErr));
    assert(!badErr.empty());
    assert(reloaded.kind == r.kind);
  }

  std::error_code ec;
  fs::remove_all(tempRoot, ec);
  std::cout << "TestEnvironmentGenerator: all presets, props, glTF roundtrip & "
               "recipe checks passed\n";
  return 0;
}
