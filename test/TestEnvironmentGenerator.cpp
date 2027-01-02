// Procedural environment & prop generator unit tests.
//   nix-shell --run "cmake --build build --target TestEnvironmentGenerator && ./build/bin/TestEnvironmentGenerator"
#include "../include/core_engine/EnvironmentGenerator.hpp"
#include "../include/core_engine/GltfModel.hpp"

#undef NDEBUG
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>
#include <fstream>
#include <iostream>
#include <set>
#include <string>

namespace fs = std::filesystem;
using namespace ilmeee::envgen;
using nlohmann::json;

static EnvironmentRecipe Prop(const std::string &type, uint32_t seed, float wear = 0.3f) {
  EnvironmentRecipe r;
  r.name = type;
  r.kind = "prop";
  r.propType = type;
  r.seed = seed;
  r.wear = wear;
  return r;
}

static std::string Bytes(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

static BakeResult Bake(const EnvironmentRecipe &r, const fs::path &dir, int texture = 128,
                       const std::string &project = {}) {
  BakeResult baked;
  std::string err;
  if (!BakeEnvironment(r, dir.string(), baked, err, {project, texture})) {
    std::cerr << r.propType << ": " << err << std::endl;
    assert(false);
  }
  return baked;
}

static std::atomic<int> unsound{0};

// Finite vertices, unit normals, UVs inside the atlas, surface maps present.
static void CheckProp(const BakeResult &baked, const std::string &what) {
  ilmeee::gltf::Model m;
  std::string err;
  bool good = true; // all problems are listed before the test fails
  const auto need = [&](bool ok, const char *text) {
    if (ok || !good)
      return;
    good = false;
    ++unsound;
    std::cerr << what << ": " << text << ' ' << err << std::endl;
  };
  need(ilmeee::gltf::Load(baked.gltfPath, m, err), "does not load");
  if (!good)
    return;
  need(m.indices.size() == baked.triangleCount * 3, "triangle count");
  for (const auto &v : m.vertices) {
    need(std::isfinite(v.pos.x + v.pos.y + v.pos.z), "vertex is not finite");
    need(std::abs(glm::length(v.normal) - 1.0f) < 0.01f, "normal length");
    need(v.uv.x > -0.01f && v.uv.x < 1.01f && v.uv.y > -0.01f && v.uv.y < 1.01f, "UV outside the atlas");
  }
  need(!m.parts.empty() && m.parts[0].detailed, "no surface maps");
  need(fs::is_regular_file(m.parts[0].normalPath), "normal map");
  need(fs::is_regular_file(m.parts[0].ormPath), "orm map");
  const float height = baked.boundsMax.y - baked.boundsMin.y;
  const bool hangs = what.starts_with("sink"); // on the wall
  need(baked.boundsMin.y > -0.05f - 0.2f * height && // rocks and roots go into the ground
        (hangs || baked.boundsMin.y < 0.3f), "does not stand on the floor");
  const glm::vec3 size = baked.boundsMax - baked.boundsMin;
  need(std::max({size.x, size.y, size.z}) < 16.0f, "size");
}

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
  assert(catalog["propTypes"].is_array() && catalog["propTypes"].size() == 27);

  // 2. Bake every built-in preset and verify glTF roundtrip via ilmeee::gltf::Load
  for (const auto &preset : BuiltinPresets()) {
    const fs::path outDir = tempRoot / preset.id;
    BakeResult baked;
    std::string err;
    assert(preset.recipe.version == 2);
    assert(BakeEnvironment(preset.recipe, outDir.string(), baked, err, {{}, 256}));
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

  // 4. Test every standalone prop via kind="prop"
  for (const auto &propType : SupportedPropTypes()) {
    EnvironmentRecipe r;
    r.name = "Prop_" + propType;
    r.kind = "prop";
    r.propType = propType;
    r.seed = 99;
    BakeResult baked;
    std::string err;
    if (!BakeEnvironment(r, (tempRoot / ("prop_" + propType)).string(), baked,
                         err, {{}, 256})) {
      std::cerr << propType << ": " << err << std::endl;
      assert(false);
    }
    CheckProp(baked, propType);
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

  // 6. Every option of every choice, both states of every switch and both ends
  // of every number give a sound mesh.
  {
    std::vector<std::pair<std::string, json>> cases;
    for (const PropTypeInfo &t : PropTypes())
      for (const PropParamDef &p : t.params) {
        for (const std::string &o : p.options)
          cases.push_back({t.type, {{p.key, o}}});
        if (p.type == "bool")
          for (const bool on : {false, true})
            cases.push_back({t.type, {{p.key, on}}});
        if (p.type == "float" || p.type == "int")
          for (const float v : {p.min, p.max})
            cases.push_back({t.type, {{p.key, v}}});
      }
    // Each bake already spreads its texture work; a few at once is plenty.
    std::atomic<size_t> next{0};
    std::vector<std::future<void>> workers;
    for (int w = 0; w < 4; ++w)
      workers.push_back(std::async(std::launch::async, [&, w] {
        for (size_t i; (i = next++) < cases.size();) {
          EnvironmentRecipe r = Prop(cases[i].first, 7 + (uint32_t)i);
          std::string err;
          const std::string what = cases[i].first + " " + cases[i].second.dump();
          if (!ApplyPropSpecPatch(r.propType, r.prop, {{"params", cases[i].second}}, err)) {
            std::cerr << what << ": " << err << std::endl;
            assert(false);
          }
          CheckProp(Bake(r, tempRoot / ("case" + std::to_string(w)), 64), what);
        }
      }));
    for (auto &w : workers)
      w.get();
    std::cout << cases.size() << " parameter cases" << std::endl;
    assert(unsound == 0);
  }

  // 7. Seeds: the same one repeats every byte, another one is another specimen.
  {
    const auto a = Bake(Prop("toilet", 5), tempRoot / "s1"), b = Bake(Prop("toilet", 5), tempRoot / "s2"),
               c = Bake(Prop("toilet", 6), tempRoot / "s3");
    assert(Bytes(a.binPath) == Bytes(b.binPath));
    assert(a.texturePaths.size() == 3);
    for (size_t i = 0; i < a.texturePaths.size(); ++i)
      assert(Bytes(a.texturePaths[i]) == Bytes(b.texturePaths[i]));
    assert(Bytes(a.binPath) != Bytes(c.binPath));
    // Wear changes the surface, not the shape.
    const auto d = Bake(Prop("toilet", 5, 0.9f), tempRoot / "s4");
    assert(a.triangleCount == d.triangleCount && Bytes(a.texturePaths[0]) != Bytes(d.texturePaths[0]));
  }

  // 8. Parameters: limits, locks, randomize.
  {
    EnvironmentRecipe r = Prop("bookshelf", 3);
    std::string err;
    assert(ApplyPropSpecPatch("bookshelf", r.prop, {{"params", {{"width", 1.1}, {"fill", 0.5}}}, {"locks", {"width"}}}, err));
    const PropSpec before = r.prop;
    for (const json &bad : {json{{"params", {{"wings", 2}}}}, json{{"params", {{"width", 900}}}}, json{{"params", {{"width", "big"}}}},
                            json{{"locks", {"wings"}}}, json{{"decals", {{{"type", "ghost"}}}}}, json{{"nonsense", 1}},
                            json{{"parts", {{"sides", {{"mesh", "a.obj"}}}}}}, json{{"textureSize", 300}}}) {
      err.clear();
      assert(!ApplyPropSpecPatch("bookshelf", r.prop, bad, err) && !err.empty() && r.prop == before);
    }
    std::set<std::string> fills;
    for (uint32_t s = 100; s < 106; ++s) {
      RandomizeProp("bookshelf", r.prop, r.seed, s);
      assert(r.seed == s);
      const json p = ResolvePropParams("bookshelf", r.prop, r.seed);
      assert(std::abs(p["width"].get<float>() - 1.1f) < 1e-4f);
      fills.insert(p["fill"].dump());
    }
    assert(fills.size() > 2);
  }

  // 9. Presets: built in, saved in a project, applied over locks and parts.
  {
    const std::string project = (tempRoot / "project").string();
    for (const PropPreset &p : BuiltinPropPresets()) {
      PropSpec again;
      std::string err;
      assert(FindPropType(p.type) && ApplyPropSpecPatch(p.type, again, PropSpecToJson(p.spec), err));
      assert(again == p.spec);
    }
    EnvironmentRecipe r = Prop("toilet", 44, 0.7f);
    std::string err;
    assert(ApplyPropSpecPatch("toilet", r.prop, {{"params", {{"color", "#AABBCC"}}}, {"decals", {{{"type", "sticker"}, {"text", "TOILET 2"}}}}}, err));
    PropPreset mine;
    mine.label = "Toilet Biru Kantin";
    mine.type = "toilet";
    mine.seed = r.seed;
    mine.wear = r.wear;
    mine.spec = r.prop;
    assert(SavePropPreset(project, mine, false, err) && mine.id == "toilet_biru_kantin");
    assert(!SavePropPreset(project, mine, false, err) && SavePropPreset(project, mine, true, err));
    PropPreset found;
    assert(FindPropPreset(project, "toilet_biru_kantin", found) && !found.builtin && found.seed == 44);
    EnvironmentRecipe copy = Prop("toilet", 1);
    ApplyPropPreset(found, copy.propType, copy.prop, copy.seed, copy.wear);
    assert(ResolvePropParams("toilet", copy.prop, copy.seed) == ResolvePropParams("toilet", r.prop, r.seed));
    assert(copy.prop.decals.size() == 1 && std::abs(copy.wear - 0.7f) < 1e-3f);
    // A lock outlives a preset.
    EnvironmentRecipe own = Prop("toilet", 9);
    assert(ApplyPropSpecPatch("toilet", own.prop, {{"params", {{"color", "#102030"}}}, {"locks", {"color"}}}, err));
    ApplyPropPreset(found, own.propType, own.prop, own.seed, own.wear);
    assert(ResolvePropParams("toilet", own.prop, own.seed)["color"] == "#102030");
  }

  // 10. One part replaced by an own mesh, retextured, recoloured, hidden; the
  // rest of the prop stays.
  {
    const fs::path project = tempRoot / "project";
    const auto cube = Bake(Prop("crate", 1), project / "assets/models");
    EnvironmentRecipe r = Prop("table", 12);
    const auto plain = Bake(r, tempRoot / "o0");
    const auto names = PropPartNames("table", r.prop, r.seed);
    assert(names.size() >= 2);
    std::string err;
    const std::string image = "assets/models/" + fs::path(cube.texturePaths[0]).filename().string();
    assert(ApplyPropSpecPatch("table", r.prop,
                              {{"parts", {{names[0], {{"mesh", "assets/models/crate.gltf"}}}, {names[1], {{"color", "#FF0000"}}}}}}, err));
    const auto swapped = Bake(r, tempRoot / "o1", 128, project.string());
    assert(swapped.triangleCount != plain.triangleCount);
    // Scaled down into the part it replaces, without stretching.
    assert(glm::all(glm::lessThan(swapped.boundsMax, plain.boundsMax + 0.002f)) &&
           glm::all(glm::greaterThan(swapped.boundsMin, plain.boundsMin - 0.002f)));
    assert(ApplyPropSpecPatch("table", r.prop, {{"parts", {{names[0], {{"mesh", ""}, {"texture", image}}}}}}, err));
    assert(Bake(r, tempRoot / "o2", 128, project.string()).triangleCount == plain.triangleCount);
    assert(ApplyPropSpecPatch("table", r.prop, {{"parts", {{names[0], {{"hidden", true}}}}}}, err));
    assert(Bake(r, tempRoot / "o3", 128, project.string()).triangleCount < plain.triangleCount);
    assert(ApplyPropSpecPatch("table", r.prop, {{"parts", {{names[0], nullptr}, {names[1], nullptr}}}}, err));
    assert(r.prop.parts.empty());
    // A missing file is an error that names it, not a broken prop.
    assert(ApplyPropSpecPatch("table", r.prop, {{"parts", {{names[0], {{"mesh", "assets/none.gltf"}}}}}}, err));
    BakeResult none;
    err.clear();
    assert(!BakeEnvironment(r, (tempRoot / "o4").string(), none, err, {project.string(), 128}));
    assert(err.find("none.gltf") != std::string::npos);
  }

  // 11. Recipes of the first generator: no version in the file, same bake as
  // ever, and version 2 only when asked for.
  {
    const fs::path file = tempRoot / "old.ilmeeeenv.json";
    std::ofstream(file) << R"({"name": "Old", "kind": "prop", "propType": "table", "seed": 99, "wear": 0.3})";
    EnvironmentRecipe r;
    std::string err;
    assert(LoadEnvironmentRecipe(file.string(), r, err) && r.version == 1);
    const auto old = Bake(r, tempRoot / "v1");
    assert(old.vertexCount == 144 && old.triangleCount == 72); // counted before version 2 existed
    ilmeee::gltf::Model m;
    assert(ilmeee::gltf::Load(old.gltfPath, m, err) && !m.parts[0].detailed);
    assert(!RecipeToJson(r).contains("version") || RecipeToJson(r)["version"] == 1);
    assert(ApplyEnvironmentRecipePatch(r, {{"wear", 0.5}}, err) && r.version == 1);
    assert(ApplyEnvironmentRecipePatch(r, {{"version", 2}}, err) && r.version == 2);
    CheckProp(Bake(r, tempRoot / "v2"), "upgraded table");
    assert(!ApplyEnvironmentRecipePatch(r, {{"version", 1}}, err));
  }

  std::error_code ec;
  fs::remove_all(tempRoot, ec);
  assert(unsound == 0);
  std::cout << "TestEnvironmentGenerator: all presets, props, glTF roundtrip & "
               "recipe checks passed\n";
  return 0;
}
