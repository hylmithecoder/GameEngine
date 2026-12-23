// Sculpt strokes (core_engine/CharacterSculpt) on full bakes of anime_v1, and
// picking a surface point from a picture (CharacterViewer).
//
//   cmake --build build --target TestCharacterSculpt && ./build/bin/TestCharacterSculpt

#include "../include/core_engine/CharacterGenerator.hpp"
#include "../include/core_engine/CharacterReference.hpp"
#include "../include/core_engine/GltfModel.hpp"

#include <cstdio>
#include <filesystem>
#include <map>
#include <tuple>

namespace fs = std::filesystem;
using namespace ilmeee;
using namespace ilmeee::chargen;
using json = nlohmann::json;

static int g_failures = 0, g_checks = 0;
#define CHECK(cond)                                                            \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(cond)) {                                                             \
      ++g_failures;                                                            \
      std::fprintf(stderr, "  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                          \
  } while (0)

static CharacterCatalog g_catalog;
static CharacterRecipe g_recipe;
static const fs::path kOut = "/tmp/ilmeee_test_sculpt";

static gltf::Model Bake(const json &strokes, BakeResult *result = nullptr) {
  CharacterRecipe r = g_recipe;
  std::string error;
  BakeResult baked;
  gltf::Model m;
  if (!ApplyCharacterRecipePatch(r, {{"sculpt", strokes}}, &g_catalog, error) ||
      !BakeCharacter(r, g_catalog, (kOut / "work").string(), baked, error) ||
      !gltf::Load(baked.gltfPath, m, error)) {
    std::fprintf(stderr, "bake: %s\n", error.c_str());
    ++g_failures;
  }
  if (result)
    *result = baked;
  return m;
}

static float Farthest(const gltf::Model &a, const gltf::Model &b, const char *material = nullptr) {
  float d = 0;
  for (const auto &p : a.parts)
    if (!material || p.name == material)
      for (uint32_t i = p.indexOffset; i < p.indexOffset + p.indexCount; ++i)
        d = std::max(d, glm::distance(a.vertices[a.indices[i]].pos, b.vertices[b.indices[i]].pos));
  return d;
}

// Vertices that shared a position still do.
static bool Watertight(const gltf::Model &a, const gltf::Model &b) {
  std::map<std::tuple<float, float, float>, glm::vec3> seen;
  for (size_t i = 0; i < a.vertices.size(); ++i) {
    const glm::vec3 &p = a.vertices[i].pos;
    const auto [it, added] = seen.try_emplace({p.x, p.y, p.z}, b.vertices[i].pos);
    if (!added && glm::distance(it->second, b.vertices[i].pos) > 2e-5f)
      return false;
  }
  return true;
}

static bool Healthy(const gltf::Model &m) {
  for (const auto &v : m.vertices)
    if (!std::isfinite(glm::length(v.pos)) || std::abs(glm::length(v.normal) - 1.0f) > 0.01f)
      return false;
  return true;
}

static glm::vec3 Bone(const gltf::Model &m, const std::string &name) {
  for (const auto &b : m.skeleton)
    if (b.name == name)
      return b.bindPosition;
  return glm::vec3(NAN);
}

int main() {
  fs::remove_all(kOut);
  std::string error;
  CHECK(LoadCharacterCatalog(ILMEEE_TEST_TEMPLATES, g_catalog, error));
  g_recipe.presetId = "heroine_school";
  g_recipe.name = "Sculpt";
  Landmarks marks;
  CHECK(CharacterLandmarks(g_recipe, g_catalog, marks, error));
  for (const char *id : {"nose_tip", "chin", "eye_l", "eye_r", "thigh_r", "belly", "hand_l"})
    CHECK(marks.count(id));
  CHECK(marks["eye_l"].x > 0 && marks["eye_r"].x == -marks["eye_l"].x);
  CHECK(marks["nose_tip"].z > marks["chin"].z && marks["nose_tip"].y > marks["mouth"].y &&
        marks["mouth"].y > marks["chin"].y && marks["knee_l"].y < marks["thigh_l"].y);

  BakeResult plainBake;
  const gltf::Model plain = Bake(json::array(), &plainBake);
  CharacterViewer viewer;
  CHECK(viewer.Load(plainBake.gltfPath, 0, error));

  // Picking: the middle of the profile view hits the character, a corner does
  // not, and a picture point maps back onto a landmark.
  glm::vec3 hit(0);
  CharacterViewer::Closeup nose{marks["nose_tip"], 0.1f, 0, 0};
  CHECK(viewer.Pick("closeup", &nose, 0.5f, 0.5f, {"Face"}, hit) &&
        glm::distance(hit, marks["nose_tip"]) < 0.004f);
  nose.yaw = 90;
  CHECK(!viewer.Pick("closeup", &nose, 0.02f, 0.5f, {"Face"}, hit)); // air in front of the nose
  CHECK(!viewer.Pick("front", nullptr, 0.01f, 0.01f, {}, hit));
  CHECK(viewer.Pick("back", nullptr, 0.5f, 0.5f, {}, hit) && hit.z < 0);
  CHECK(viewer.Render("face_quarter").size() == 640u * 640 * 4);

  // move: exact at the center, only nearby, mirrored, nothing torn.
  BakeResult baked;
  const json jaw = {{"tool", "move"}, {"anchor", "jaw_l"}, {"radius", 0.035}, {"delta", {-0.008, 0.002, 0}}};
  gltf::Model m = Bake(json::array({jaw}), &baked);
  CHECK(baked.sculptTouched.size() == 1 && baked.sculptTouched[0] > 20);
  CHECK(Healthy(m) && Watertight(plain, m));
  CHECK(Farthest(plain, m, "Face") > 0.006f && Farthest(plain, m) < 0.0084f);
  CHECK(Farthest(plain, m, "Shoes") < 1e-5f && Farthest(plain, m, "Hair") < 1e-5f);
  float left = 0, right = 0;
  for (size_t i = 0; i < plain.vertices.size(); ++i) {
    const float d = glm::distance(plain.vertices[i].pos, m.vertices[i].pos);
    (plain.vertices[i].pos.x > 0 ? left : right) =
        std::max(plain.vertices[i].pos.x > 0 ? left : right, d);
  }
  CHECK(std::abs(left - right) < 0.001f);
  json oneSide = jaw;
  oneSide["mirror"] = false;
  m = Bake(json::array({oneSide}));
  bool rightStill = true;
  for (size_t i = 0; i < plain.vertices.size(); ++i)
    if (plain.vertices[i].pos.x < -0.001f)
      rightStill &= glm::distance(plain.vertices[i].pos, m.vertices[i].pos) < 1e-5f;
  CHECK(rightStill && Farthest(plain, m) > 0.006f);

  // Center line: moves once, not twice, and stays in the middle.
  m = Bake(json::array({{{"tool", "move"}, {"anchor", "nose_tip"}, {"radius", 0.02}, {"delta", {0.004, 0, 0.006}}}}));
  CHECK(Watertight(plain, m) && Farthest(plain, m) < 0.0085f && Farthest(plain, m) > 0.003f);

  // Eyes, lids (blink) and eye joints follow a reshaped eye.
  m = Bake(json::array({{{"tool", "scale"}, {"anchor", "eye_l"}, {"radius", 0.045}, {"scale", 1.3}},
            {{"tool", "rotate"}, {"anchor", "eye_l"}, {"radius", 0.04}, {"axis", {0, 0, 1}}, {"amount", 8}}}));
  CHECK(Healthy(m) && Watertight(plain, m) && Farthest(plain, m, "Eyes") > 0.002f);
  const auto blink = [](const gltf::Model &model) {
    for (const auto &t : model.morphTargets)
      if (t.name == "blink")
        return &t;
    return (const gltf::MorphTarget *)nullptr;
  };
  CHECK(blink(plain) && blink(m));
  if (blink(plain) && blink(m)) {
    float a = 0, b = 0;
    for (size_t i = 0; i < plain.vertices.size(); ++i) {
      a = std::max(a, glm::length(blink(plain)->positionDeltas[i]));
      b = std::max(b, glm::length(blink(m)->positionDeltas[i]));
    }
    CHECK(b > a * 1.1f && b < a * 1.6f); // the lid travels across the larger eye
  }

  // Body: clothes follow the skin; moving a hand takes its joint along.
  m = Bake(json::array({{{"tool", "inflate"}, {"anchor", "belly"}, {"radius", 0.16}, {"amount", 0.03}}}));
  CHECK(Healthy(m) && Watertight(plain, m) && Farthest(plain, m, "Top") > 0.01f &&
        Farthest(plain, m, "Skin") > 0.01f);
  CHECK(Bone(m, "Spine") == Bone(plain, "Spine"));
  m = Bake(json::array({{{"tool", "move"}, {"anchor", "hand_l"}, {"radius", 0.2}, {"delta", {0.03, 0, 0}}}}));
  CHECK(std::abs(Bone(m, "LeftHand").x - Bone(plain, "LeftHand").x - 0.03f) < 1e-4f);
  CHECK(std::abs(Bone(m, "RightHand").x - Bone(plain, "RightHand").x + 0.03f) < 1e-4f);

  // Hair only when asked; feet stay on the ground when legs are reshaped.
  m = Bake(json::array({{{"tool", "scale"}, {"anchor", "head_top"}, {"radius", 0.25}, {"scale", 1.2}, {"surfaces", json::array({"hair"})}}}));
  CHECK(Farthest(plain, m, "Hair") > 0.005f && Farthest(plain, m, "Top") < 1e-5f);
  m = Bake(json::array({{{"tool", "move"}, {"anchor", "foot_l"}, {"radius", 0.3}, {"delta", {0, -0.05, 0}}}}));
  CHECK(std::abs(m.boundsMin.y) < 1e-4f);

  // smooth removes a bump.
  const json bump = {{"tool", "inflate"}, {"anchor", "forehead"}, {"radius", 0.02}, {"amount", 0.01}};
  const float rough = Farthest(plain, Bake(json::array({bump})), "Face");
  const float soft = Farthest(plain, Bake(json::array({bump, {{"tool", "smooth"}, {"anchor", "forehead"}, {"radius", 0.05}, {"amount", 1}}})), "Face");
  CHECK(rough > 0.006f && soft < rough * 0.85f);

  // Recipes: kept through JSON and part changes, dropped by a preset.
  CharacterRecipe r = g_recipe, back;
  CHECK(ApplyCharacterRecipePatch(r, {{"sculpt", json::array({jaw})}}, &g_catalog, error));
  CHECK(RecipeFromJson(RecipeToJson(r), back, &error) && RecipeToJson(back) == RecipeToJson(r) &&
        back.sculpt.size() == 1);
  CHECK(ApplyCharacterRecipePatch(r, {{"parts", {{"top", "hoodie"}}}}, &g_catalog, error) && r.sculpt.size() == 1);
  CHECK(ApplyCharacterRecipePatch(r, {{"preset", "shonen_casual"}}, &g_catalog, error) && r.sculpt.empty());

  // Placement by position is stored relative to the closest landmark.
  const auto place = [](const SculptStroke &, const json &at) {
    return glm::vec3(at[0].get<float>(), at[1].get<float>(), at[2].get<float>());
  };
  const glm::vec3 spot = marks["chin"] + glm::vec3(0.002f, 0.001f, 0);
  const SculptStroke placed = StrokeFromJson({{"tool", "smooth"}, {"radius", 0.02}, {"amount", 0.5},
                                              {"position", {spot.x, spot.y, spot.z}}}, &marks, place);
  CHECK(placed.anchor == "chin" && glm::distance(marks["chin"] + placed.offset, spot) < 1e-5f);

  // Mistakes are explained, not baked.
  const auto rejects = [&](json change) {
    json s = jaw;
    s.update(change);
    CharacterRecipe x = g_recipe;
    error.clear();
    CHECK(!ApplyCharacterRecipePatch(x, {{"sculpt", json::array({s})}}, &g_catalog, error) && !error.empty());
  };
  rejects({{"tool", "carve"}});
  rejects({{"delta", {0.05, 0, 0}}}); // would fold
  rejects({{"radius", 0}});
  rejects({{"delta", {"a", 0, 0}}});
  rejects({{"amount", 1}});
  rejects({{"surfaces", json::array({"wings"})}});
  rejects({{"typo", 1}});
  rejects({{"position", {0, 0, 0}}});
  CharacterRecipe unknown = g_recipe;
  unknown.sculpt = r.sculpt;
  json lost = jaw;
  lost["anchor"] = "tail";
  CHECK(ApplyCharacterRecipePatch(unknown, {{"sculpt", json::array({lost})}}, &g_catalog, error));
  CHECK(!BakeCharacter(unknown, g_catalog, (kOut / "bad").string(), baked, error) &&
        error.find("tail") != std::string::npos);

  std::printf("TestCharacterSculpt: %d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures ? 1 : 0;
}
