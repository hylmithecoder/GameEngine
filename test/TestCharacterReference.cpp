// Character references (core_engine/CharacterReference) and .vrm import.
//
//   cmake --build build --target TestCharacterReference && ./build/bin/TestCharacterReference
//   ./build/bin/TestCharacterReference model.vrm outDir   writes the comparisons to look at

#include "../include/core_engine/CharacterGenerator.hpp"
#include "../include/core_engine/CharacterReference.hpp"
#include "../include/core_engine/GltfModel.hpp"
#include "../include/core_engine/ModelFormats.hpp"
#include "../include/core_engine/SoftwareRaster.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stb/stb_image.h>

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

static std::string Bake(const CharacterCatalog &catalog, const std::string &preset, const fs::path &dir) {
  CharacterRecipe recipe;
  recipe.presetId = preset;
  recipe.name = preset;
  BakeResult baked;
  std::string error;
  if (!BakeCharacter(recipe, catalog, dir.string(), baked, error))
    std::fprintf(stderr, "bake: %s\n", error.c_str());
  return baked.gltfPath;
}

// Mean difference (0..255) between the two halves of a comparison.
static double HalfDifference(const ReferencePicture &p) {
  int w = 0, h = 0, n = 0;
  unsigned char *px = stbi_load_from_memory(p.png.data(), (int)p.png.size(), &w, &h, &n, 3);
  if (!px || w != p.width || h != p.height)
    return -1;
  double sum = 0;
  size_t count = 0;
  const int cell = h - 4; // the sheet has 2 px gaps around its two cells
  for (int y = 40; y < h; ++y) // below the labels
    for (int x = 2; x < 2 + cell; ++x)
      for (int k = 0; k < 3; ++k, ++count)
        sum += std::abs(px[(y * w + x) * 3 + k] - px[(y * w + x + cell + 2) * 3 + k]);
  stbi_image_free(px);
  return sum / (double)count;
}

int main(int argc, char **argv) {
  const fs::path out = "/tmp/ilmeee_test_charref";
  fs::remove_all(out);
  CharacterCatalog catalog;
  std::string error;
  CHECK(LoadCharacterCatalog(ILMEEE_TEST_TEMPLATES, catalog, error));
  const std::string girl = Bake(catalog, "heroine_school", out / "girl");
  const std::string boy = Bake(catalog, "shonen_casual", out / "boy");
  const std::string dir = ReferenceDirForAsset(girl);
  CharacterReference ref;
  std::vector<ReferencePicture> pics;

  if (argc == 3) {
    ReferenceInput in;
    in.model = argv[1];
    if (!SetCharacterReference(dir, in, ref, error) ||
        !CompareCharacterReference(girl, dir, {}, pics, error)) {
      std::fprintf(stderr, "%s\n", error.c_str());
      return 1;
    }
    fs::create_directories(argv[2]);
    for (const auto &p : pics)
      std::ofstream(fs::path(argv[2]) / (p.view + ".png"), std::ios::binary)
          .write((const char *)p.png.data(), (std::streamsize)p.png.size());
    return 0;
  }

  // Nothing set yet.
  CHECK(dir == (out / "girl" / "reference").string());
  CHECK(!CompareCharacterReference(girl, dir, {}, pics, error) && !error.empty());
  CHECK(!SetCharacterReference(dir, {}, ref, error));

  // A model fills all views; compared with itself it is the same picture.
  ReferenceInput self;
  self.model = girl;
  CHECK(SetCharacterReference(dir, self, ref, error) && ref.views.size() == 4);
  CHECK(CompareCharacterReference(girl, dir, {}, pics, error) && pics.size() == 4);
  for (const auto &p : pics)
    CHECK(p.width == 2 * p.height - 2 && HalfDifference(p) >= 0 && HalfDifference(p) < 0.5);
  // Turned around, the front no longer matches.
  self.frontYaw = 180;
  CHECK(SetCharacterReference(dir, self, ref, error));
  CHECK(CompareCharacterReference(girl, dir, {"face"}, pics, error) && pics.size() == 1 &&
        HalfDifference(pics[0]) > 3);

  // Another character differs, and views can be picked.
  ReferenceInput other;
  other.model = boy;
  CHECK(SetCharacterReference(dir, other, ref, error));
  CHECK(LoadCharacterReference(dir).views["front"].source == "shonen_casual.gltf");
  CHECK(CompareCharacterReference(girl, dir, {"front"}, pics, error) && pics.size() == 1 &&
        pics[0].view == "front" && HalfDifference(pics[0]) > 3);

  // Images: wide, left half red, right half blue; the crop is the blue half.
  std::vector<unsigned char> art(400 * 100 * 4, 255);
  for (int y = 0; y < 100; ++y)
    for (int x = 0; x < 400; ++x) {
      unsigned char *p = &art[(size_t)(y * 400 + x) * 4];
      p[0] = x < 200 ? 255 : 0, p[1] = 0, p[2] = x < 200 ? 0 : 255;
    }
  const std::string artFile = (out / "art.png").string();
  CHECK(raster::WritePng(artFile, art, 400, 100));
  ReferenceInput image;
  image.images["front"] = artFile;
  image.hasFaceCrop = true;
  image.faceCrop = {0.5f, 0, 0.5f, 1};
  image.clear = true;
  CHECK(SetCharacterReference(dir, image, ref, error) && ref.views.size() == 2);
  CHECK(!fs::exists(fs::path(dir) / "side.png") && !fs::exists(fs::path(dir) / "back.png"));
  raster::Texture face;
  CHECK(raster::LoadTexture((fs::path(dir) / "face.png").string(), face) && face.width == 200 &&
        face.height == 100 && face.rgba[0] == 0 && face.rgba[2] == 255);
  CHECK(!CompareCharacterReference(girl, dir, {"back"}, pics, error));

  // Failures leave the stored reference alone.
  const auto fails = [&](auto change) {
    ReferenceInput in;
    in.clear = true;
    change(in);
    CharacterReference r;
    error.clear();
    CHECK(!SetCharacterReference(dir, in, r, error) && !error.empty());
    CHECK(LoadCharacterReference(dir).views.size() == 2);
  };
  fails([&](ReferenceInput &i) { i.model = (out / "missing.vrm").string(); });
  fails([&](ReferenceInput &i) { i.model = artFile; });
  fails([&](ReferenceInput &i) { i.images["front"] = girl; });
  fails([&](ReferenceInput &i) { i.images["../x"] = artFile; });
  fails([&](ReferenceInput &i) { i.hasFaceCrop = true, i.faceCrop = {0, 0, 1, 1}; });
  fails([&](ReferenceInput &i) {
    i.images["front"] = artFile, i.hasFaceCrop = true, i.faceCrop = {0.5f, 0, 0.9f, 1};
  });

  // Clearing keeps files that are not ours, and the character itself.
  std::ofstream(fs::path(dir) / "notes.txt") << "mine";
  ReferenceInput clear;
  clear.clear = true;
  CHECK(SetCharacterReference(dir, clear, ref, error) && ref.views.empty());
  CHECK(!fs::exists(fs::path(dir) / "front.png") && !fs::exists(fs::path(dir) / "reference.json"));
  CHECK(fs::exists(fs::path(dir) / "notes.txt") && fs::exists(girl));

  // VRM: 0.x is turned to face +Z, 1.0 already does.
  CHECK(IsModelPath("A.VRM") && gltf::IsGltfPath("a.vrm"));
  json doc = json::parse(std::ifstream(girl));
  const auto saveVrm = [&](const char *name, const char *extension) {
    json j = doc;
    j["extensionsUsed"] = {extension};
    j["extensions"] = {{extension, json::object()}};
    const fs::path file = out / "girl" / name;
    std::ofstream(file) << j.dump();
    return file.string();
  };
  gltf::Model plain, vrm0, vrm1;
  CHECK(gltf::Load(girl, plain, error));
  CHECK(gltf::Load(saveVrm("old.vrm", "VRM"), vrm0, error));
  CHECK(gltf::Load(saveVrm("new.vrm", "VRMC_vrm"), vrm1, error));
  CHECK(vrm0.vertices.size() == plain.vertices.size() && vrm1.vertices.size() == plain.vertices.size());
  bool turned = true, same = true;
  const auto turnedBy = [](const glm::vec3 &a, const glm::vec3 &b) {
    return a.x == -b.x && a.y == b.y && a.z == -b.z;
  };
  for (size_t i = 0; i < plain.vertices.size(); ++i) {
    turned &= turnedBy(vrm0.vertices[i].pos, plain.vertices[i].pos) &&
              turnedBy(vrm0.vertices[i].normal, plain.vertices[i].normal);
    same &= vrm1.vertices[i].pos == plain.vertices[i].pos;
  }
  for (size_t i = 0; i < plain.skeleton.size(); ++i)
    turned &= turnedBy(vrm0.skeleton[i].bindPosition, plain.skeleton[i].bindPosition);
  for (size_t t = 0; t < plain.morphTargets.size(); ++t)
    for (size_t i = 0; i < plain.vertices.size(); ++i)
      turned &= turnedBy(vrm0.morphTargets[t].positionDeltas[i], plain.morphTargets[t].positionDeltas[i]);
  CHECK(turned && same && !plain.morphTargets.empty());
  CHECK(turnedBy(vrm0.boundsMin, {plain.boundsMax.x, plain.boundsMin.y, plain.boundsMax.z}));

  std::printf("TestCharacterReference: %d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures ? 1 : 0;
}
