// Character generator (core_engine/CharacterGenerator): catalog, recipes and
// full bakes of every template (or only the one given as argument), read back through the glTF importer.
//
//   cmake --build build --target TestCharacterGenerator && ./build/bin/TestCharacterGenerator

#include "../include/core_engine/AnimationAuthoring.hpp"
#include "../include/core_engine/CharacterGenerator.hpp"
#include "../include/core_engine/GltfModel.hpp"
#include "../include/core_engine/SkeletalAnimation.hpp"
#include "../include/core_engine/SpringBone.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <stb/stb_image.h>

namespace fs = std::filesystem;
using namespace ilmeee;
using namespace ilmeee::chargen;
using json = nlohmann::json;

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

static fs::path kOut = "/tmp/ilmeee_test_chargen";
static std::string g_template; // the one being tested
static const std::vector<std::string> kTextures = {"face", "eyes", "hair", "skin", "top",
                                                   "top_accent", "bottom", "shoes", "accessory"};

static bool Finite(const glm::vec3 &v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

static const gltf::MorphTarget *Target(const gltf::Model &m, const std::string &name) {
  for (const auto &t : m.morphTargets)
    if (t.name == name)
      return &t;
  return nullptr;
}

static int Bone(const gltf::Model &m, const std::string &name) {
  for (size_t i = 0; i < m.skeleton.size(); ++i)
    if (m.skeleton[i].name == name)
      return (int)i;
  return -1;
}

static const gltf::Part *FindPart(const gltf::Model &m, const std::string &name) {
  for (const auto &p : m.parts)
    if (p.name == name)
      return &p;
  return nullptr;
}

// Width of the front of the face around the height of the Head joint.
static float JawWidth(const gltf::Model &m) {
  const gltf::Part *face = FindPart(m, "Face");
  const float head = m.skeleton[(size_t)Bone(m, "Head")].bindPosition.y;
  float width = 0;
  for (uint32_t i = face->indexOffset; i < face->indexOffset + face->indexCount; ++i) {
    const gltf::Vertex &v = m.vertices[m.indices[i]];
    if (std::abs(v.pos.y - head) < 0.02f && v.pos.z > 0.0f)
      width = std::max(width, std::abs(v.pos.x) * 2);
  }
  return width;
}

// Middle of the skin loop that bends with a joint, relative to the joint.
static glm::vec3 BendOffset(const gltf::Model &m, const char *upper, const char *lower) {
  const int a = Bone(m, upper), b = Bone(m, lower);
  const gltf::Part *skin = FindPart(m, "Skin");
  glm::vec3 lo(1e9f), hi(-1e9f);
  for (uint32_t i = skin->indexOffset; i < skin->indexOffset + skin->indexCount; ++i) {
    const gltf::Vertex &v = m.vertices[m.indices[i]];
    float wa = 0, wb = 0;
    for (int k = 0; k < 4; ++k) {
      if (v.joints[k] == a) wa += v.weights[k];
      if (v.joints[k] == b) wb += v.weights[k];
    }
    if (wa > 0.2f && wb > 0.2f) {
      lo = glm::min(lo, v.pos);
      hi = glm::max(hi, v.pos);
    }
  }
  return (lo + hi) * 0.5f - m.skeleton[(size_t)b].bindPosition;
}

static gltf::Model BakeAndCheck(const CharacterCatalog &catalog, const CharacterRecipe &recipe) {
  BakeResult r;
  std::string error;
  const bool baked = BakeCharacter(recipe, catalog, kOut.string(), r, error);
  if (!baked)
    std::fprintf(stderr, "  bake %s: %s\n", recipe.name.c_str(), error.c_str());
  CHECK(baked);
  gltf::Model m;
  const bool loaded = baked && gltf::Load(r.gltfPath, m, error);
  if (!loaded) {
    std::fprintf(stderr, "  load %s: %s\n", r.gltfPath.c_str(), error.c_str());
    CHECK(loaded);
    return m;
  }
  std::printf("  %-14s %6zu tris %6zu verts %zu bones  height %.3f m  %s\n", recipe.name.c_str(),
              r.triangleCount, r.vertexCount, r.boneCount, m.boundsMax.y - m.boundsMin.y,
              r.gltfPath.c_str());

  CHECK(m.warnings.empty());
  CHECK(m.hasSkin);
  CHECK(r.triangleCount == m.indices.size() / 3);
  CHECK(r.vertexCount == m.vertices.size());
  CHECK(r.boneCount == m.skeleton.size());
  CHECK(m.skeleton.size() == catalog.FindTemplate(g_template)->bones.size());
  CHECK(r.triangleCount > 5000 && r.triangleCount < 25000);
  CHECK(std::abs(m.boundsMin.y) < 1e-4f);
  bool finite = true, unit = true, weights = true;
  for (const auto &v : m.vertices) {
    finite &= Finite(v.pos) && Finite(v.normal) && std::isfinite(v.uv.x) && std::isfinite(v.uv.y);
    unit &= std::abs(glm::length(v.normal) - 1.0f) < 1e-3f;
    weights &= std::abs(v.weights.x + v.weights.y + v.weights.z + v.weights.w - 1.0f) < 1e-3f;
  }
  CHECK(finite);
  CHECK(unit);
  CHECK(weights);

  // One part per material, each with its external texture.
  std::set<std::string> names;
  for (const auto &p : m.parts) {
    CHECK(names.insert(p.name).second);
    CHECK(fs::is_regular_file(p.texturePath));
  }
  for (const char *name : {"Face", "Eyes", "Skin", "Hair", "Top", "Bottom", "Shoes"})
    CHECK(names.count(name));

  // A skirt always has opaque shorts under it: cloth on both thighs, all the
  // way around, that ends above the skirt's hem.
  const auto bottom = recipe.parts.find("bottom");
  if (bottom != recipe.parts.end() && bottom->second == "pleated_skirt") {
    const gltf::Part *lining = FindPart(m, "TopAccent"), *cloth = FindPart(m, "Bottom");
    CHECK(lining && cloth);
    if (lining && cloth) {
      float skirtHem = 1e9f, shortsHem = 1e9f;
      for (uint32_t i = 0; i < cloth->indexCount; ++i)
        skirtHem = std::min(skirtHem, m.vertices[m.indices[cloth->indexOffset + i]].pos.y);
      std::set<int> sides[2]; // eighths of a turn around each thigh
      for (uint32_t i = 0; i < lining->indexCount; ++i) {
        const gltf::Vertex &v = m.vertices[m.indices[lining->indexOffset + i]];
        for (int leg = 0; leg < 2; ++leg) {
          const int bone = Bone(m, leg ? "RightUpLeg" : "LeftUpLeg");
          const glm::vec3 d = v.pos - m.skeleton[(size_t)bone].bindPosition;
          float w = 0;
          for (int k = 0; k < 4; ++k)
            if (v.joints[k] == bone) w += v.weights[k];
          if (w < 0.5f || d.y > -0.05f)
            continue;
          shortsHem = std::min(shortsHem, v.pos.y);
          sides[leg].insert((int)std::floor((std::atan2(d.z, d.x) / 3.14159265f + 1.0f) * 3.999f));
        }
      }
      CHECK(sides[0].size() == 8 && sides[1].size() == 8);
      CHECK(shortsHem > skirtHem + 0.02f && shortsHem < skirtHem + 0.25f);
    }
  }

  // Rig: humanoid roles and spring bones.
  const auto roles = HumanoidRoles(m.skeleton);
  for (const char *role : {"center", "upper_body", "upper_body2", "neck", "head", "arm_l", "arm_r",
                           "elbow_l", "elbow_r", "leg_l", "leg_r", "knee_l", "knee_r"})
    CHECK(roles.count(role));
  const SpringBoneComponent springs = AutoSetupSpringBones(m.skeleton);
  int hair = 0, skirt = 0;
  for (const auto &c : springs.chains) {
    hair += c.rootBone.rfind("Hair_", 0) == 0;
    skirt += c.rootBone.rfind("Skirt_", 0) == 0;
  }
  CHECK(hair == 5);
  CHECK(skirt == 4);

  // Runtime expressions survive and move something.
  CHECK(m.morphTargets.size() == 3);
  for (const char *name : {"blink", "smile", "mouth_a"}) {
    const gltf::MorphTarget *t = Target(m, name);
    CHECK(t != nullptr);
    if (!t)
      continue;
    float most = 0;
    for (const auto &d : t->positionDeltas)
      most = std::max(most, glm::length(d));
    CHECK(most > 0.003f && most < 0.08f);
  }

  // Files.
  for (const std::string &file : r.generatedFiles)
    CHECK(fs::is_regular_file(file));
  const std::string stem = CharacterFileStem(recipe.name);
  for (const std::string &t : kTextures) {
    const fs::path png = kOut / (stem + "_" + t + ".png");
    CHECK(fs::is_regular_file(png) && fs::file_size(png) > 1024);
    int w = 0, h = 0, n = 0;
    CHECK(stbi_info(png.string().c_str(), &w, &h, &n) == 1);
    CHECK(w == h && w == (t == "face" ? 1024 : 512));
  }
  std::vector<gltf::Dependency> deps;
  CHECK(gltf::ListDependencies(r.gltfPath, deps, error));
  std::set<std::string> depNames;
  for (const auto &d : deps)
    depNames.insert(d.relative.generic_string());
  CHECK(depNames.count(stem + ".bin"));
  CHECK(depNames.size() == 1 + m.parts.size());
  for (const auto &p : m.parts)
    CHECK(depNames.count(fs::path(p.texturePath).filename().string()));

  // Skinning: the bind pose reproduces the mesh, a real pose stays finite.
  std::vector<glm::mat4> skin;
  std::vector<glm::vec3> joints;
  CHECK(EvaluateSkeleton(m.skeleton, AnimationClip{}, 0.0f, skin, joints));
  float worst = 0;
  for (const auto &v : m.vertices) {
    glm::vec3 p, n;
    SkinVertex(v.pos, v.normal, v.joints, v.weights, skin, p, n);
    worst = std::max(worst, glm::length(p - v.pos));
  }
  CHECK(worst < 1e-4f);
  AnimationClip wave;
  CHECK(GenerateAnimation("wave", m.skeleton, 0, 1, wave, error));
  CHECK(EvaluateSkeleton(m.skeleton, wave, wave.duration * 0.5f, skin, joints));
  bool posed = true;
  float moved = 0;
  for (const auto &v : m.vertices) {
    glm::vec3 p, n;
    SkinVertex(v.pos, v.normal, v.joints, v.weights, skin, p, n);
    posed &= Finite(p) && Finite(n);
    moved = std::max(moved, glm::length(p - v.pos));
  }
  CHECK(posed);
  CHECK(moved > 0.1f && moved < 2.0f);

  // The sidecar is found and complete.
  const std::string sidecar = FindCharacterRecipeForAsset(r.gltfPath);
  CHECK(!sidecar.empty() && fs::equivalent(sidecar, r.recipePath));
  CharacterRecipe saved;
  CHECK(LoadCharacterRecipe(sidecar, saved, error));
  CHECK(saved.name == recipe.name && saved.presetId == recipe.presetId);
  const size_t expectedFaceMorphs = catalog.FindTemplate(g_template)->faceMorphs.size();
  CHECK(saved.bodyMorphs.size() == 8 && saved.faceMorphs.size() == expectedFaceMorphs);
  CHECK(saved.parts.size() == 7 && saved.colors.size() == 11);
  return m;
}

static void TestCatalog(CharacterCatalog &catalog) {
  std::printf("catalog\n");
  std::string error;
  CHECK(LoadCharacterCatalog(ILMEEE_TEST_TEMPLATES, catalog, error));
  CHECK(catalog.warnings.empty());
  const CharacterTemplate *t = catalog.FindTemplate(g_template);
  CHECK(t != nullptr);
  if (!t)
    return;
  CHECK(t->presets.size() == 6);
  CHECK(t->faceMorphs.size() == (g_template == "anime_v2" ? 37u : 28u));
  CHECK(t->bodyMorphs.size() == 8);
  CHECK(t->partsBySlot.size() == 7);
  for (const std::string &slot : PartSlots()) {
    CHECK(t->partsBySlot.count(slot) && !t->partsBySlot.at(slot).empty());
    for (const PartOption &p : t->partsBySlot.at(slot))
      CHECK(p.relPath.empty() || fs::is_regular_file(fs::path(t->rootDir) / p.relPath));
  }
  CHECK(fs::is_regular_file(t->baseMeshPath));
  const json j = CatalogToJson(catalog);
  int defaults = 0;
  for (const json &one : j["templates"]) {
    CHECK(one["presets"].size() == 6 && one["parts"].size() == 7);
    CHECK(one["default"] == (one["id"] == kDefaultTemplateId));
    defaults += one["default"] == true;
  }
  CHECK(defaults == 1 && catalog.DefaultTemplate()->id == kDefaultTemplateId);
  // Without the default template the first one is used.
  CharacterCatalog older = catalog;
  std::erase_if(older.templates, [](const CharacterTemplate &x) { return x.id == kDefaultTemplateId; });
  CHECK(older.DefaultTemplate() == &older.templates.front() && !CharacterCatalog{}.DefaultTemplate());
  CHECK(!DefaultTemplatesRoot().empty());
  CharacterCatalog none;
  CHECK(!LoadCharacterCatalog("/nonexistent", none, error) && !error.empty());
}

static void TestRecipes(const CharacterCatalog &catalog) {
  std::printf("recipes\n");
  std::string error;
  CharacterRecipe r = catalog.FindTemplate(g_template)->FindPreset("heroine_school")->recipe;
  r.name = "Aiko";
  const json before = RecipeToJson(r);
  CharacterRecipe copy;
  CHECK(RecipeFromJson(before, copy));
  CHECK(RecipeToJson(copy) == before);
  // New characters get the default template, a saved recipe without one keeps the older head.
  json unnamed = before;
  unnamed.erase("templateId");
  CHECK(CharacterRecipe{}.templateId == kDefaultTemplateId);
  CHECK(RecipeFromJson(unnamed, copy) && copy.templateId == "anime_v1");

  // Only the given fields change.
  CHECK(ApplyCharacterRecipePatch(r, json::parse(R"({"face":{"eye_size":0.6},"parts":{"top":"hoodie"},
      "colors":{"hairTip":"#ff8800"},"details":{"eyeStyle":"soft"},"freckles":0.5})"), error));
  json expected = before;
  expected["faceMorphs"]["eye_size"] = 0.6;
  expected["parts"]["top"] = "hoodie";
  expected["colors"]["hairTip"] = "#FF8800";
  expected["details"]["eyeStyle"] = "soft";
  expected["details"]["freckles"] = 0.5;
  CHECK(RecipeToJson(r) == expected);

  // Invalid patches change nothing, even when their first half is fine.
  for (const char *bad : {R"({"name":"X","colors":{"skin":"red"}})", R"({"name":"X","parts":{"top":"nope"}})",
                          R"({"name":"X","body":{"wings":1}})", R"({"name":"X","eyeStyle":"angry"})",
                          R"({"name":"X","height":1})", R"({"preset":"nope"})", R"({"face":{"jaw_width":"big"}})",
                          R"([1])"}) {
    error.clear();
    CHECK(!ApplyCharacterRecipePatch(r, json::parse(bad), &catalog, error) && !error.empty());
    CHECK(RecipeToJson(r) == expected);
  }

  // Optional colors come and go; the rest cannot be emptied.
  CharacterRecipe eyes = r;
  CHECK(ApplyCharacterRecipePatch(eyes, json::parse(R"({"colors":{"eyePrimaryRight":"#abc","eyelash":"#ffffff"},"pupil":"slit"})"), &catalog, error));
  CHECK(eyes.colors.at("eyePrimaryRight") == "#AABBCC" && eyes.pupil == "slit" && RecipeFromJson(RecipeToJson(eyes), copy) &&
        RecipeToJson(copy) == RecipeToJson(eyes));
  CHECK(ApplyCharacterRecipePatch(eyes, json::parse(R"({"colors":{"eyePrimaryRight":"","eyelash":null}})"), &catalog, error) &&
        eyes.colors == r.colors);
  CHECK(!ApplyCharacterRecipePatch(eyes, json::parse(R"({"colors":{"skin":""}})"), &catalog, error));

  // A preset seeds the look, overrides go on top, the name stays.
  CHECK(ApplyCharacterRecipePatch(r, json::parse(R"({"preset":"mage_fantasy","body":{"height":5}})"), &catalog, error));
  const CharacterRecipe &mage = catalog.FindTemplate(g_template)->FindPreset("mage_fantasy")->recipe;
  CHECK(r.name == "Aiko" && r.presetId == "mage_fantasy");
  CHECK(r.parts == mage.parts && r.colors == mage.colors && r.faceMorphs == mage.faceMorphs);
  CHECK(r.bodyMorphs.at("height") == 1.0f); // clamped to the catalog range
  // Without a catalog the preset id is only recorded.
  CHECK(ApplyCharacterRecipePatch(r, json::parse(R"({"presetId":"miko_shrine"})"), error));
  CHECK(r.presetId == "miko_shrine" && r.parts == mage.parts);

  CHECK(CharacterFileStem("Aiko Tan/../x") == "Aiko_Tan_x");
  CHECK(CharacterFileStem("愛子") == "Character");
  CHECK(FindCharacterRecipeForAsset((kOut / "missing.gltf").string()).empty());
}

static void TestBakes(const CharacterCatalog &catalog) {
  std::printf("bakes in %s\n", kOut.c_str());
  std::string error;
  const CharacterTemplate &t = *catalog.FindTemplate(g_template);
  const auto preset = [&](const char *id, const char *name) {
    CharacterRecipe r = t.FindPreset(id)->recipe;
    r.name = name;
    return r;
  };

  for (const CharacterPreset &p : t.presets)
    if (p.id != "shonen_casual")
      BakeAndCheck(catalog, preset(p.id.c_str(), p.id.c_str()));
  CharacterRecipe custom = preset("shonen_casual", "Shonen Custom");
  CHECK(ApplyCharacterRecipePatch(custom, json::parse(R"({"parts":{"hairBack":"wolf_cut","accessory":"none"},
      "colors":{"hairTip":"#D04A2A"},"topPattern":"stripe","bottomPattern":"plaid","freckles":0.8})"), &catalog, error));
  const gltf::Model shonen = BakeAndCheck(catalog, custom);
  CHECK(FindPart(shonen, "Accessory") == nullptr);
  CharacterRecipe sparse; // everything from the default preset
  sparse.name = "sparse";
  sparse.templateId = t.id;
  BakeAndCheck(catalog, sparse);

  // Morph extremes. A neutral bake is the reference.
  CharacterRecipe neutral = preset("heroine_school", "neutral"), tall, small;
  for (auto &[id, w] : neutral.bodyMorphs) w = 0;
  for (auto &[id, w] : neutral.faceMorphs) w = 0;
  tall = small = neutral;
  tall.name = "tall_wide";
  small.name = "short_narrow";
  CHECK(ApplyCharacterRecipePatch(tall, json::parse(R"({"body":{"height":0.8,"shoulder_width":1,"hip_width":1,
      "limb_length":1,"build_blend":1,"head_scale":0.5},"face":{"jaw_width":1,"eye_size":1,"eye_spacing":1}})"), &catalog, error));
  CHECK(ApplyCharacterRecipePatch(small, json::parse(R"({"body":{"height":-0.8,"shoulder_width":-1,"hip_width":-1,
      "limb_length":-1,"build_blend":-1,"head_scale":-0.5},"face":{"jaw_width":-1,"eye_size":-1,"eye_spacing":-1}})"), &catalog, error));
  const gltf::Model n = BakeAndCheck(catalog, neutral), a = BakeAndCheck(catalog, tall),
                    b = BakeAndCheck(catalog, small);
  if (n.vertices.empty() || a.vertices.empty() || b.vertices.empty())
    return;
  CHECK(a.boundsMax.y - b.boundsMax.y > 0.2f);
  CHECK(a.boundsMax.x - b.boundsMax.x > 0.05f);
  std::printf("  jaw width      %.4f m / %.4f m\n", JawWidth(a), JawWidth(b));
  CHECK(JawWidth(a) > JawWidth(b) * 1.15f);

  // Joints stay where the mesh bends: same place in the limb as unmorphed.
  for (const gltf::Model *m : {&a, &b})
    for (const auto &[upper, lower] : {std::pair{"LeftArm", "LeftForeArm"}, {"RightArm", "RightForeArm"},
                                       {"LeftForeArm", "LeftHand"}, {"LeftUpLeg", "LeftLeg"},
                                       {"RightUpLeg", "RightLeg"}, {"LeftLeg", "LeftFoot"}}) {
      const float drift = glm::length(BendOffset(*m, upper, lower) - BendOffset(n, upper, lower));
      if (drift >= 0.004f)
        std::fprintf(stderr, "  %s drifts %.4f m\n", lower, drift);
      CHECK(drift < 0.004f);
    }
  // Eye joints follow the eyes: x midpoint of each eye surface.
  for (const gltf::Model *m : {&n, &a, &b}) {
    const gltf::Part *eyes = FindPart(*m, "Eyes");
    float lo = 1e9f, hi = -1e9f;
    for (uint32_t i = eyes->indexOffset; i < eyes->indexOffset + eyes->indexCount; ++i) {
      const glm::vec3 &p = m->vertices[m->indices[i]].pos;
      if (p.x > 0) { lo = std::min(lo, p.x); hi = std::max(hi, p.x); }
    }
    CHECK(std::abs((lo + hi) * 0.5f - m->skeleton[(size_t)Bone(*m, "LeftEye")].bindPosition.x) < 0.003f);
  }

  // Baking again only rewrites what changed.
  CharacterRecipe again = preset("heroine_school", "rebake");
  BakeResult r;
  CHECK(BakeCharacter(again, catalog, kOut.string(), r, error));
  std::vector<fs::file_time_type> times;
  for (const auto &f : r.generatedFiles) {
    fs::last_write_time(f, fs::last_write_time(f) - std::chrono::hours(1));
    times.push_back(fs::last_write_time(f));
  }
  again.colors["hairTip"] = "#FF0000";
  BakeResult r2;
  CHECK(BakeCharacter(again, catalog, kOut.string(), r2, error));
  CHECK(r2.generatedFiles == r.generatedFiles);
  std::set<std::string> changed;
  for (size_t i = 0; i < times.size(); ++i)
    if (fs::last_write_time(r2.generatedFiles[i]) != times[i])
      changed.insert(fs::path(r2.generatedFiles[i]).filename().string());
  CHECK(changed == (std::set<std::string>{"rebake_hair.png", "rebake.ilmeeechar.json"}));

  CharacterRecipe bad = again;
  bad.parts["top"] = "nope";
  CHECK(!BakeCharacter(bad, catalog, kOut.string(), r, error));
  std::ofstream(kOut / "plain_file") << "x";
  CHECK(!BakeCharacter(again, catalog, (kOut / "plain_file").string(), r, error));
}

int main(int argc, char **argv) {
  const fs::path root = kOut;
  for (const std::string &id : argc > 1 ? std::vector<std::string>{argv[1]}
                                        : std::vector<std::string>{"anime_v1", "anime_v2"}) {
    std::error_code ec;
    g_template = id;
    kOut = root / id;
    fs::remove_all(kOut, ec);
    fs::create_directories(kOut);
    CharacterCatalog catalog;
    TestCatalog(catalog);
    if (!catalog.FindTemplate(id)) {
      std::fprintf(stderr, "no template %s, stopping\n", id.c_str());
      return 1;
    }
    TestRecipes(catalog);
    TestBakes(catalog);
  }
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures ? 1 : 0;
}
