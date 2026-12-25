// Sculpt strokes (core_engine/CharacterSculpt) on full bakes of the default template (or the one given), and
// picking a surface point from a picture (CharacterViewer).
//
//   cmake --build build --target TestCharacterSculpt && ./build/bin/TestCharacterSculpt
//   TestCharacterSculpt base | sharp | paint | all [template]  part of the checks, to run side by side
//   TestCharacterSculpt bake recipe.json dir  bakes a recipe and prints the warnings

#include "../include/core_engine/CharacterGenerator.hpp"
#include "../include/core_engine/CharacterReference.hpp"
#include "../include/core_engine/GltfModel.hpp"

#include <cstdio>
#include <stb/stb_image.h>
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
static fs::path kOut = "/tmp/ilmeee_test_sculpt";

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

// Triangle edges used once, by position: holes and hems. Subdividing must not
// add cracks, so the total length of open edges stays the same.
static double OpenEdges(const gltf::Model &m) {
  using P = std::tuple<int, int, int>;
  const auto key = [&](uint32_t i) {
    const glm::vec3 p = glm::round(m.vertices[i].pos * 1e5f);
    return P((int)p.x, (int)p.y, (int)p.z);
  };
  std::map<std::pair<P, P>, std::pair<int, float>> edges;
  for (size_t i = 0; i < m.indices.size(); i += 3)
    for (int k = 0; k < 3; ++k) {
      const uint32_t a = m.indices[i + k], b = m.indices[i + (k + 1) % 3];
      auto &e = edges[std::minmax(key(a), key(b))];
      ++e.first;
      e.second = glm::distance(m.vertices[a].pos, m.vertices[b].pos);
    }
  double open = 0;
  for (const auto &[k, e] : edges)
    if (e.first == 1)
      open += e.second;
  return open;
}

static BakeResult BakeOnly(const json &strokes) {
  BakeResult b;
  Bake(strokes, &b);
  return b;
}

// Paint: the texture changes where it should, and only there.
static void TestPaint(const Landmarks &marks) {
  std::string error;
  struct Picture {
    int w = 0, h = 0;
    std::vector<unsigned char> rgb;
  };
  const auto bake = [&](const json &patch, BakeResult &b, gltf::Model &m) {
    CharacterRecipe r = g_recipe, again;
    CHECK(ApplyCharacterRecipePatch(r, patch, &g_catalog, error));
    CHECK(RecipeFromJson(RecipeToJson(r), again, &error) && RecipeToJson(again) == RecipeToJson(r));
    CHECK(BakeCharacter(r, g_catalog, (kOut / "work").string(), b, error) && gltf::Load(b.gltfPath, m, error));
  };
  const auto texture = [&](const char *name) {
    Picture p;
    int n = 0;
    unsigned char *px = stbi_load((kOut / "work" / ("Sculpt_" + std::string(name) + ".png")).string().c_str(), &p.w, &p.h, &n, 3);
    CHECK(px);
    if (px)
      p.rgb.assign(px, px + (size_t)p.w * p.h * 3);
    stbi_image_free(px);
    return p;
  };
  // The color of the surface point closest to `at`.
  const auto colorAt = [](const gltf::Model &m, const Picture &p, const char *material, const glm::vec3 &at) {
    float best = INFINITY;
    glm::vec2 uv(0);
    for (const auto &part : m.parts)
      if (part.name == material)
        for (uint32_t k = part.indexOffset; k < part.indexOffset + part.indexCount; ++k) {
          const auto &v = m.vertices[m.indices[k]];
          if (const float d = glm::distance(v.pos, at); d < best)
            best = d, uv = v.uv;
        }
    const int x = std::clamp((int)(uv.x * (float)p.w), 0, p.w - 1), y = std::clamp((int)(uv.y * (float)p.h), 0, p.h - 1);
    const unsigned char *c = &p.rgb[(size_t)(y * p.w + x) * 3];
    return glm::ivec3(c[0], c[1], c[2]);
  };
  const glm::ivec3 green(0, 255, 0);
  BakeResult b;
  gltf::Model m;
  const auto on = [](const char *anchor, float x = 0, float y = 0) { return json{{"anchor", anchor}, {"offset", {x, y, 0}}}; };
  const glm::vec3 cheekL = marks.at("cheek_l"), cheekR = marks.at("cheek_r");

  bake({{"paint", json::array({{{"path", {"cheek_l"}}, {"color", "#00FF00"}, {"width", 0.02}, {"mirror", false}}})}}, b, m);
  Picture face = texture("face");
  CHECK(face.w == 2048 && b.painted.size() == 1 && b.painted[0] > 1000);
  CHECK(colorAt(m, face, "Face", cheekL) == green && colorAt(m, face, "Face", cheekR) != green);
  CHECK(colorAt(m, face, "Face", marks.at("chin")) != green);
  // About the area of that disc: ~4.3..4.8 texture widths per metre depending on midface compression.
  CHECK(std::abs((double)b.painted[0] / (3.1416 * 0.01 * 0.01 * std::pow(4.3 * 2048, 2)) - 1.0) < 0.35);

  // Mirrored, filled, following a sculpted shape; below it another surface.
  bake({{"sculpt", json::array({{{"tool", "move"}, {"anchor", "cheek_l"}, {"radius", 0.04}, {"delta", {0.012, 0, 0}}}})},
        {"paint", json::array({{{"path", {on("cheek_l", -0.012f, -0.012f), on("cheek_l", 0.012f, -0.012f), on("cheek_l", 0, 0.016f)}},
                                {"color", "#00FF00"}, {"fill", true}, {"width", 0.001}},
                               {{"path", {"belly"}}, {"surface", "skin"}, {"color", "#00FF00"}, {"width", 0.05}}})}}, b, m);
  face = texture("face");
  CHECK(colorAt(m, face, "Face", b.landmarks["cheek_l"]) == green && colorAt(m, face, "Face", b.landmarks["cheek_r"]) == green);
  CHECK(colorAt(m, texture("skin"), "Skin", b.landmarks["belly"]) == green && b.painted[1] > 100);

  // Half transparent mixes; without paint the texture is as before.
  bake({{"paint", json::array({{{"path", {"cheek_l", "cheek_r"}}, {"color", "#000000"}, {"opacity", 0.5}, {"width", 0.01}}})}}, b, m);
  const glm::ivec3 mixed = colorAt(m, texture("face"), "Face", cheekL);
  bake(json::object(), b, m);
  const Picture clean = texture("face");
  const glm::ivec3 skin = colorAt(m, clean, "Face", cheekL);
  CHECK(clean.w == 1024 && std::abs(mixed.x - skin.x / 2) < 6 && std::abs(mixed.y - skin.y / 2) < 6);

  // Eyes of two colors: each finds its own half of a double texture.
  const auto iris = [&](const char *eye) { return colorAt(m, texture("eyes"), "Eyes", b.landmarks[eye] + glm::vec3(0.009f, -0.004f, 0)); };
  const auto reach = [&](float side) { // how far right in the texture that eye goes
    float u = 0;
    for (const auto &part : m.parts)
      if (part.name == "Eyes")
        for (uint32_t k = part.indexOffset; k < part.indexOffset + part.indexCount; ++k)
          if (m.vertices[m.indices[k]].pos.x * side > 0)
            u = std::max(u, m.vertices[m.indices[k]].uv.x);
    return u;
  };
  CHECK(texture("eyes").w == 512 && reach(1) > 0.6f && reach(-1) > 0.6f);
  bake({{"colors", {{"eyePrimary", "#0000FF"}, {"eyeSecondary", "#0000FF"}, {"eyePrimaryRight", "#FF0000"}, {"eyeSecondaryRight", "#FF0000"}}},
        {"pupil", "slit"}}, b, m);
  const glm::ivec3 il = iris("eye_l"), ir = iris("eye_r");
  std::printf("  iris left %d %d %d, right %d %d %d\n", il.x, il.y, il.z, ir.x, ir.y, ir.z);
  CHECK(texture("eyes").w == 1024 && il.z > il.x + 60 && ir.x > ir.z + 60);

  for (const char *bad : {R"({"path":["chin"]})", R"({"color":"red","path":["chin"]})", R"({"color":"#112233","path":[]})",
                          R"({"color":"#112233","path":["chin","mouth"],"fill":true})", R"({"color":"#112233","path":["chin"],"width":0})",
                          R"({"color":"#112233","path":["chin"],"surface":"eyes"})", R"({"color":"#112233","path":["chin"],"typo":1})",
                          R"({"color":"#112233","path":[[0,1,0]]})"}) {
    CharacterRecipe r = g_recipe;
    error.clear();
    CHECK(!ApplyCharacterRecipePatch(r, {{"paint", json::array({json::parse(bad)})}}, &g_catalog, error) && !error.empty());
  }
  // A stroke that hardly does anything is reported.
  CharacterRecipe weak = g_recipe;
  CHECK(ApplyCharacterRecipePatch(weak, {{"sculpt", json::array({{{"tool", "move"}, {"anchor", "cheek_l"}, {"offset", {0, 0, -0.0135}}, {"radius", 0.016}, {"delta", {0, 0, 0.004}}}})}}, &g_catalog, error));
  BakeResult w;
  CHECK(BakeCharacter(weak, g_catalog, (kOut / "weak").string(), w, error));
  const auto warnings = SculptWarnings(weak, w.sculpt);
  CHECK(warnings.size() == 1 && warnings[0].find("moved the surface only") != std::string::npos);
}

static void TestSharp(const Landmarks &marks) {
  std::string error;
  BakeResult plainBake, baked;
  const gltf::Model plain = Bake(json::array(), &plainBake);
  CHECK(plainBake.landmarks == marks);

  // Subdivision: denser, no cracks, same shape, valid skin and expressions.
  const auto still = [](int levels) {
    return json{{"tool", "smooth"}, {"anchor", "jaw_l"}, {"radius", 0.03}, {"amount", 0}, {"subdivide", levels}};
  };
  gltf::Model fine = Bake(json::array({still(1)}), &baked);
  const size_t once = fine.vertices.size();
  CHECK(once > plain.vertices.size() + 100 && Healthy(fine));
  CHECK(std::abs(OpenEdges(fine) - OpenEdges(plain)) < 0.002 * OpenEdges(plain));
  CHECK(glm::distance(fine.boundsMin, plain.boundsMin) < 5e-4f && glm::distance(fine.boundsMax, plain.boundsMax) < 5e-4f);
  bool skinned = true;
  for (const auto &v : fine.vertices)
    skinned &= std::abs(v.weights.x + v.weights.y + v.weights.z + v.weights.w - 1.0f) < 1e-3f;
  CHECK(skinned && fine.morphTargets.size() == plain.morphTargets.size());
  fine = Bake(json::array({still(2)}));
  CHECK(fine.vertices.size() > once + 300 && Healthy(fine));
  CHECK(std::abs(OpenEdges(fine) - OpenEdges(plain)) < 0.002 * OpenEdges(plain));

  // Pinch gathers points around the center without leaving the surface.
  const auto near = [&](const gltf::Model &m, const glm::vec3 &c, float r) {
    int n = 0;
    for (const auto &v : m.vertices)
      n += glm::distance(v.pos, c) < r;
    return n;
  };
  gltf::Model m = Bake(json::array({{{"tool", "pinch"}, {"anchor", "chin"}, {"radius", 0.03}, {"amount", 0.8}}}));
  CHECK(Healthy(m) && Watertight(plain, m) && near(m, marks.at("chin"), 0.008f) > near(plain, marks.at("chin"), 0.008f));

  // Crease along the jaw: raises an edge near the line only, on both sides,
  // and is stronger there than a round brush of the same height.
  const json crease = {{"tool", "crease"}, {"path", {"ear_l", "jaw_l", "chin"}}, {"radius", 0.014},
                       {"amount", 0.004}, {"subdivide", 1}, {"surfaces", json::array({"face"})}};
  m = Bake(json::array({crease}), &baked);
  CHECK(Healthy(m) && baked.sculpt.touched[0] > 100);
  CHECK(std::abs(OpenEdges(m) - OpenEdges(plain)) < 0.02 * OpenEdges(plain));
  CHECK(baked.landmarks["jaw_l"].x > marks.at("jaw_l").x + 0.001f &&
        std::abs(baked.landmarks["jaw_l"].x + baked.landmarks["jaw_r"].x) < 1e-3f);
  CHECK(glm::distance(baked.landmarks["nose_tip"], marks.at("nose_tip")) < 1e-5f);

  // Flatten: the spread along the normal shrinks.
  const auto spread = [&](const gltf::Model &model) {
    float lo = INFINITY, hi = -INFINITY;
    for (size_t i = 0; i < plain.vertices.size(); ++i)
      if (const glm::vec3 &p = plain.vertices[i].pos;
          glm::distance(p, marks.at("forehead")) < 0.012f && plain.vertices[i].normal.z > 0.5f && p.z > 0.06f) {
        lo = std::min(lo, model.vertices[i].pos.z);
        hi = std::max(hi, model.vertices[i].pos.z);
      }
    return hi - lo;
  };
  m = Bake(json::array({{{"tool", "flatten"}, {"anchor", "forehead"}, {"radius", 0.03}, {"amount", 1},
                         {"normal", {0, 0, 1}}, {"falloff", "constant"}, {"surfaces", json::array({"face"})}}}));
  CHECK(Healthy(m) && Watertight(plain, m) && spread(m) < spread(plain) * 0.4f);

  // Falloff: same height at the center, narrower when sharp, wider when constant.
  const auto volume = [&](const char *falloff) {
    const gltf::Model b = Bake(json::array({{{"tool", "move"}, {"anchor", "forehead"}, {"radius", 0.04},
                                             {"delta", {0, 0, 0.006}}, {"falloff", falloff}}}));
    double sum = 0;
    for (size_t i = 0; i < b.vertices.size(); ++i)
      sum += glm::distance(b.vertices[i].pos, plain.vertices[i].pos);
    return sum;
  };
  const double sharp = volume("sharp"), smooth = volume("smooth"), constant = volume("constant");
  CHECK(sharp > 0 && sharp < smooth && smooth < constant);

  // Landmarks: strokes that follow use the moved chin, older ones do not.
  const json down = {{"tool", "move"}, {"anchor", "chin"}, {"radius", 0.05}, {"delta", {0, -0.02, 0}}};
  Landmarks after = BakeOnly(json::array({down})).landmarks;
  CHECK(std::abs(after["chin"].y - marks.at("chin").y + 0.02f) < 0.002f && after["chin"].x == 0.0f);
  json again = {{"tool", "move"}, {"anchor", "chin"}, {"radius", 0.01}, {"delta", {0, 0, 0.004}}};
  const float old = BakeOnly(json::array({down, again})).landmarks["chin"].z;
  again["follow"] = true;
  const float now = BakeOnly(json::array({down, again})).landmarks["chin"].z;
  CHECK(now - after["chin"].z > 0.003f && old - after["chin"].z < 0.001f);
  after = BakeOnly(json::array({{{"tool", "move"}, {"anchor", "hand_l"}, {"radius", 0.2}, {"delta", {0.03, 0, 0}}}})).landmarks;
  CHECK(std::abs(after["hand_l"].x - marks.at("hand_l").x - 0.03f) < 1e-4f);

  // JSON: strokes from the tool follow; everything survives a round trip.
  const auto place = [](const SculptStroke &, const json &at) {
    return glm::vec3(at[0].get<float>(), at[1].get<float>(), at[2].get<float>());
  };
  json mixed = crease;
  mixed["path"] = json::array({"ear_l", json::array({0.05, 1.39, 0.03}), {{"anchor", "chin"}, {"offset", {0, 0.002, 0}}}});
  const SculptStroke s = StrokeFromJson(mixed, &marks, place);
  CHECK(s.follow && s.path.size() == 3 && s.falloff == "sharp" && s.path[1].offset != glm::vec3(0.0f));
  CHECK(StrokeToJson(StrokeFromJson(StrokeToJson(s))) == StrokeToJson(s));
  CHECK(!StrokeFromJson(down).follow && !StrokeToJson(StrokeFromJson(down)).contains("falloff"));

  // Masks: a protected cheek stays, the jaw below still moves; `only` is the
  // opposite. Both sides, nothing torn, stored in the recipe.
  json shape = {{"tool", "move"}, {"anchor", "jaw_l"}, {"radius", 0.1}, {"delta", {-0.008, 0, 0}},
                {"surfaces", json::array({"face"})}};
  const json cheek = json::array({{{"anchor", "cheek_l"}, {"radius", 0.03}}});
  const auto moved = [&](const gltf::Model &model, const char *at) {
    float d = 0;
    for (size_t i = 0; i < plain.vertices.size(); ++i)
      if (glm::distance(plain.vertices[i].pos, marks.at(at)) < 0.01f)
        d = std::max(d, glm::distance(plain.vertices[i].pos, model.vertices[i].pos));
    return d;
  };
  m = Bake(json::array({shape}));
  CHECK(moved(m, "cheek_l") > 0.002f && moved(m, "jaw_l") > 0.007f);
  json masked = shape;
  masked["protect"] = cheek;
  m = Bake(json::array({masked}));
  CHECK(Healthy(m) && Watertight(plain, m) && moved(m, "cheek_l") < 1e-5f && moved(m, "cheek_r") < 1e-5f &&
        moved(m, "jaw_l") > 0.007f && moved(m, "jaw_r") > 0.007f);
  masked = shape;
  masked["only"] = cheek;
  m = Bake(json::array({masked}));
  CHECK(Watertight(plain, m) && moved(m, "cheek_r") > 0.002f && moved(m, "ear_l") < 1e-5f);
  masked["protect"] = json::array({{{"position", {0.0, 1.4, 0.08}}, {"radius", {0.03, 0.04, 0.05}}}});
  const SculptStroke kept = StrokeFromJson(masked, &marks, place);
  CHECK(kept.only.size() == 1 && kept.protect.size() == 1 && kept.protect[0].radius.y == 0.04f &&
        StrokeToJson(StrokeFromJson(StrokeToJson(kept))) == StrokeToJson(kept));

  // Warnings: smoothing over a crease, a slider against the stroke.
  CharacterRecipe odd = g_recipe;
  SculptReport report;
  Landmarks spots;
  const auto warnings = [&](const json &strokes, const json &sliders, size_t first = 0) {
    odd = g_recipe;
    CHECK(ApplyCharacterRecipePatch(odd, {{"sculpt", strokes}, {"face", sliders}}, &g_catalog, error));
    CHECK(CharacterLandmarks(odd, g_catalog, spots, error, &report));
    return SculptWarnings(odd, report, first);
  };
  const json over = {{"tool", "smooth"}, {"path", {"ear_l", "jaw_l", "chin"}}, {"radius", 0.02}, {"amount", 0.5}};
  CHECK(warnings(json::array({crease, over}), json::object()).size() == 1);
  CHECK(report.blunted.size() == 1 &&
        report.blunted[0].first == 1 && report.blunted[0].second == 0);
  CHECK(warnings(json::array({crease, over}), json::object(), 2).empty());
  CHECK(warnings(json::array({over, crease}), json::object()).empty()); // smooth first is fine
  const json elsewhere = {{"tool", "smooth"}, {"anchor", "forehead"}, {"radius", 0.03}, {"amount", 1}};
  CHECK(warnings(json::array({crease, elsewhere}), json::object()).empty());
  const auto fight = warnings(json::array({shape}), {{"jaw_width", 0.3}});
  CHECK(fight.size() == 1 && fight[0].find("jaw_width") != std::string::npos);
  CHECK(warnings(json::array({shape}), {{"jaw_width", -0.3}}).empty());
  CHECK(warnings(json::array({shape, shape}), {{"jaw_width", 0.3}}) ==
        std::vector<std::string>{"strokes 0, 1 make the face slimmer but the slider jaw_width is +0.30, which "
                                 "does the opposite: change it with edit_character first"});

  const auto rejects = [&](const json &base, const json &change) {
    json bad = base;
    bad.update(change);
    CharacterRecipe x = g_recipe;
    error.clear();
    CHECK(!ApplyCharacterRecipePatch(x, {{"sculpt", json::array({bad})}}, &g_catalog, error) && !error.empty());
  };
  rejects(down, {{"falloff", "sharp"}, {"delta", {0, -0.025, 0}}});
  rejects(down, {{"falloff", "spiky"}});
  rejects(down, {{"subdivide", 5}});
  rejects(down, {{"path", {"chin", "jaw_l"}}}); // and an anchor
  rejects(crease, {{"path", json::array({"chin"})}});
  rejects(crease, {{"path", {"chin", 3}}});
  rejects(crease, {{"tool", "flatten"}, {"amount", 0.5}});
  rejects(crease, {{"axis", {0, 1, 0}}});
  rejects(shape, {{"protect", json::array()}});
  rejects(shape, {{"protect", json::array({{{"anchor", "chin"}}})}});                      // no radius
  rejects(shape, {{"only", json::array({{{"anchor", "chin"}, {"radius", 0.02}}})}});       // would fold
  rejects(shape, {{"only", json::array({{{"radius", 0.05}}})}});                           // nowhere
}

int main(int argc, char **argv) {
  const std::string mode = argc > 1 && std::string(argv[1]) != "all" ? argv[1] : "";
  if (mode == "bake" && argc == 4) {
    CharacterRecipe r;
    BakeResult b;
    std::string why;
    if (LoadCharacterCatalog(ILMEEE_TEST_TEMPLATES, g_catalog, why) && LoadCharacterRecipe(argv[2], r, why) &&
        BakeCharacter(r, g_catalog, argv[3], b, why)) {
      for (const std::string &w : SculptWarnings(r, b.sculpt))
        std::puts(w.c_str());
      return 0;
    }
    std::fprintf(stderr, "%s\n", why.c_str());
    return 1;
  }
  if (argc > 2) // TestCharacterSculpt <part or all> <template>
    g_recipe.templateId = argv[2];
  kOut += mode + "_" + g_recipe.templateId;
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

  if (mode == "" || mode == "paint")
    TestPaint(marks);
  if (mode == "paint") {
    std::printf("TestCharacterSculpt paint: %d/%d checks passed\n", g_checks - g_failures, g_checks);
    return g_failures ? 1 : 0;
  }
  if (mode != "base")
    TestSharp(marks);
  if (mode == "sharp") {
    std::printf("TestCharacterSculpt sharp: %d/%d checks passed\n", g_checks - g_failures, g_checks);
    return g_failures ? 1 : 0;
  }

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
  CHECK(baked.sculpt.touched.size() == 1 && baked.sculpt.touched[0] > 20);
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
