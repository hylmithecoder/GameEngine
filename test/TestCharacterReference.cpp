// Character references (core_engine/CharacterReference) and .vrm import.
//
//   cmake --build build --target TestCharacterReference && ./build/bin/TestCharacterReference
//   ./build/bin/TestCharacterReference ref.vrm outDir [model.gltf]   writes the comparisons to look at
//   ./build/bin/TestCharacterReference fit ref.vrm recipe.json outDir [strength]   matches the face, bakes, compares
//   ./build/bin/TestCharacterReference faces templateDir   remakes the pictures and presets.json in its faces/
//   ./build/bin/TestCharacterReference look out.png yaw pitch model...   their jaws from one angle
//   ./build/bin/TestCharacterReference measure ref.vrm model.gltf   prints their face shapes

#include "../include/core_engine/CharacterFaceShape.hpp"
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

// Most checks run on the older head; the "head built from curves" block has anime_v2.
static CharacterRecipe V1() {
  CharacterRecipe r;
  r.templateId = "anime_v1";
  return r;
}

static std::string Bake(const CharacterCatalog &catalog, const std::string &preset, const fs::path &dir) {
  CharacterRecipe recipe = V1();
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

static int RedPixels(const ReferencePicture &p) {
  int w = 0, h = 0, n = 0, count = 0;
  unsigned char *px = stbi_load_from_memory(p.png.data(), (int)p.png.size(), &w, &h, &n, 3);
  for (int i = 0; px && i < w * h; ++i)
    count += px[i * 3] == 235 && px[i * 3 + 1] == 20 && px[i * 3 + 2] == 40;
  stbi_image_free(px);
  return count;
}

static bool Measure(const std::string &path, FaceShape &out, float yaw = 0) {
  PreviewMesh mesh;
  std::string error;
  if (LoadPreviewMesh(path, mesh, error) && MeasureFace(mesh, yaw, out, error))
    return true;
  std::fprintf(stderr, "%s: %s\n", path.c_str(), error.c_str());
  return false;
}

// The example pictures of the built-in face styles, and the presets with the
// style each of them uses already fitted.
static int MakeFaces(const fs::path &templateDir) {
  CharacterCatalog catalog;
  std::string error;
  if (!LoadCharacterCatalog(templateDir.parent_path().string(), catalog, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return 1;
  }
  const CharacterTemplate &tpl = *catalog.FindTemplate(templateDir.filename().string());
  const fs::path faces = templateDir / "faces", work = "/tmp/ilmeee_faces";
  const auto fail = [&](const std::string &what) {
    std::fprintf(stderr, "%s: %s\n", what.c_str(), error.c_str());
    return 1;
  };
  json fits = json::object();
  for (const CharacterPreset &p : tpl.presets) {
    const FaceStyle *style = tpl.FindFaceStyle(p.faceStyle);
    CharacterRecipe r = p.recipe;
    if (!style)
      continue;
    if (!FitFaceToReference(r, catalog, style->shape, 1.0f, error))
      return fail(p.id);
    fits[p.id] = FaceFitToJson(r.faceFit);
  }
  std::ofstream(faces / "presets.json") << fits.dump() << "\n";
  std::vector<std::vector<unsigned char>> all;
  std::vector<std::string> labels;
  int w = 0, h = 0;
  for (const FaceStyle &s : tpl.faceStyles) {
    CharacterRecipe r = tpl.presets.front().recipe;
    r.name = s.id;
    r.bodyMorphs.clear();
    for (const MorphSpec &m : tpl.bodyMorphs)
      r.bodyMorphs[m.id] = 0.0f;
    for (const MorphSpec &m : tpl.faceMorphs)
      r.faceMorphs[m.id] = 0.0f;
    for (const auto &[slot, part] : s.parts)
      r.parts[slot] = part;
    for (const auto &[id, color] : s.colors)
      r.colors[id] = color;
    BakeResult baked;
    CharacterViewer viewer;
    if (!ApplyFaceStyle(r, catalog, s.id, 1.0f, error) || !BakeCharacter(r, catalog, (work / s.id).string(), baked, error) ||
        !viewer.Load(baked.gltfPath, 0.0f, error))
      return fail(s.id);
    const glm::vec2 off = FaceShapeError(s.shape, viewer.Face());
    std::printf("%-8s front %.2f, profile %.2f, jaw %.2f, eyes and mouth %.2f mm off\n", s.id.c_str(), off.x, off.y,
                JawError(s.shape, viewer.Face()), FaceDetailError(s.shape, viewer.Face()));
    constexpr int size = CharacterViewer::kSize;
    for (const char *view : {"face", "face_side"})
      raster::WritePng((faces / (s.id + "_" + view + ".png")).string(), viewer.Render(view, nullptr, true, true), size, size);
    const auto sheet = raster::BuildContactSheet(
        {viewer.RenderProportions("face"), viewer.RenderProportions("face_side"), viewer.Render("face"),
         viewer.Render("face_quarter")}, size, size, 2,
        {s.id + " FRONT", s.id + " SIDE", s.id + " WITH HAIR", s.id + " QUARTER"}, w, h);
    raster::WritePng((faces / (s.id + ".png")).string(), sheet, w, h);
    all.push_back(viewer.Render("face", nullptr, true));
    labels.push_back(s.id);
  }
  const auto overview = raster::BuildContactSheet(all, CharacterViewer::kSize, CharacterViewer::kSize, 3, labels, w, h);
  raster::WritePng((faces / "overview.png").string(), overview, w, h);
  return 0;
}

// Models side by side from one angle: "look" at their jaw, "head" and "hair" at the whole head.
static int Look(int argc, char **argv) {
  const std::string mode = argv[1];
  const float level = mode == "look" ? 0.3f : 1.2f, high = mode == "look" ? 2.2f : 4.2f;
  std::vector<std::pair<std::string, std::vector<unsigned char>>> cells;
  for (int i = 5; i < argc; ++i) {
    CharacterViewer v;
    std::string error;
    if (!v.Load(argv[i], 0.0f, error) || !v.Face().Valid())
      return std::fprintf(stderr, "%s %s\n", argv[i], error.c_str()), 1;
    const FaceShape &f = v.Face();
    const CharacterViewer::Closeup c{{0.0f, f.Y(level), f.eyeZ - 0.6f * f.Height()}, high * f.Height(), std::stof(argv[3]), std::stof(argv[4])};
    cells.push_back({fs::path(argv[i]).stem().string(), v.Render("closeup", &c, mode != "hair")});
  }
  const auto pic = JoinPictures(mode, cells);
  std::ofstream(argv[2], std::ios::binary).write((const char *)pic.png.data(), (std::streamsize)pic.png.size());
  return 0;
}

int main(int argc, char **argv) {
  if (argc >= 6 && (std::string(argv[1]) == "look" || std::string(argv[1]) == "head" || std::string(argv[1]) == "hair"))
    return Look(argc, argv);
  if (argc == 3 && std::string(argv[1]) == "faces")
    return MakeFaces(fs::canonical(argv[2]));
  if (argc == 4 && std::string(argv[1]) == "measure") {
    FaceShape a, b;
    if (!Measure(argv[2], a) || !Measure(argv[3], b))
      return 1;
    for (const FaceShape *s : {&a, &b}) {
      std::printf("eyes %.4f chin %.4f apart %.4f nose %.3f\n", s->eyeY, s->chinY, s->eyeDistance, s->noseLevel);
      for (int i = 0; i < FaceShape::kLevels; i += 2)
        std::printf("  %5.2f  %6.1f  %6.1f\n", FaceShape::Level(i), s->halfWidth[i] * 1000, s->profile[i] * 1000);
      for (const auto &[name, line] : {std::pair{"jaw", &s->jaw}, std::pair{"under", &s->under}}) {
        std::printf("  %s, face heights:", name);
        for (float v : *line)
          std::printf(" %.3f", v / s->Height());
        std::puts("");
      }
    }
    std::puts(CompareFaceShapes(a, b).dump(1).c_str());
    return 0;
  }
  CharacterCatalog catalog;
  std::string error;
  CHECK(LoadCharacterCatalog(ILMEEE_TEST_TEMPLATES, catalog, error));
  if (argc >= 5 && std::string(argv[1]) == "fit") {
    CharacterRecipe r;
    FaceShape target;
    BakeResult b;
    CharacterReference stored;
    ReferenceComparison shown;
    ReferenceInput in;
    in.model = argv[2];
    const float strength = argc > 5 ? std::stof(argv[5]) : 1.0f;
    if (!LoadCharacterRecipe(argv[3], r, error) || !Measure(argv[2], target) ||
        (strength > 0 && !FitFaceToReference(r, catalog, target, strength, error)) ||
        !BakeCharacter(r, catalog, argv[4], b, error) ||
        !SetCharacterReference(ReferenceDirForAsset(b.gltfPath), in, stored, error) ||
        !CompareCharacterReference(b.gltfPath, ReferenceDirForAsset(b.gltfPath), {}, shown, error)) {
      std::fprintf(stderr, "%s\n", error.c_str());
      return 1;
    }
    for (const auto &p : shown.pictures)
      std::ofstream(fs::path(argv[4]) / ("cmp_" + p.view + ".png"), std::ios::binary)
          .write((const char *)p.png.data(), (std::streamsize)p.png.size());
    CharacterViewer viewer;
    CHECK(viewer.Load(b.gltfPath, 0, error));
    const auto pic = JoinPictures("face_quarter", {{"QUARTER", viewer.Render("face_quarter")},
                                                   {"BARE", viewer.Render("face_quarter", nullptr, true)}});
    std::ofstream(fs::path(argv[4]) / "cmp_quarter.png", std::ios::binary)
        .write((const char *)pic.png.data(), (std::streamsize)pic.png.size());
    for (const json &row : shown.faceShape["rows"])
      std::printf("%-12s width %5.1f -> %5.1f   profile %s\n", row["at"].get<std::string>().c_str(),
                  row["halfWidth"]["character"].get<double>(), row["halfWidth"]["reference"].get<double>(),
                  row.contains("profile") ? row["profile"].dump().c_str() : "-");
    std::printf("%s %s\n", shown.faceShape["eyeFromMiddle"].dump().c_str(),
                shown.faceShape["meanDifference"].dump().c_str());
    for (const char *part : {"eyes", "mouth", "jawLine"})
      if (shown.faceShape.contains(part))
        for (const auto &[what, v] : shown.faceShape[part].items())
          std::printf("%-6s %-22s %s\n", part, what.c_str(), v.dump().c_str());
    for (const std::string &w : SculptWarnings(r, b.sculpt))
      std::puts(w.c_str());
    return 0;
  }
  const fs::path out = "/tmp/ilmeee_test_charref";
  fs::remove_all(out);
  const std::string girl = Bake(catalog, "heroine_school", out / "girl");
  const std::string boy = Bake(catalog, "shonen_casual", out / "boy");
  const std::string dir = ReferenceDirForAsset(girl);
  CharacterReference ref;
  ReferenceComparison cmp;
  std::vector<ReferencePicture> &pics = cmp.pictures;
  CompareOptions two; // reference | character
  two.overlay = false;
  const auto only = [&](const char *view) {
    CompareOptions o = two;
    o.views = {view};
    return o;
  };

  if (argc >= 3) {
    ReferenceInput in;
    in.model = argv[1];
    if (!SetCharacterReference(dir, in, ref, error) ||
        !CompareCharacterReference(argc > 3 ? argv[3] : girl, dir, {}, cmp, error)) {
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
  CHECK(!CompareCharacterReference(girl, dir, two, cmp, error) && !error.empty());
  CHECK(!SetCharacterReference(dir, {}, ref, error));

  // A model fills all views; compared with itself it is the same picture.
  ReferenceInput self;
  self.model = girl;
  CHECK(SetCharacterReference(dir, self, ref, error) && ref.views.size() == 5);
  CHECK(CompareCharacterReference(girl, dir, two, cmp, error) && pics.size() == 5);
  for (const auto &p : pics)
    CHECK(p.width == 2 * p.height - 2 && HalfDifference(p) >= 0 && HalfDifference(p) < 0.5);
  // Turned around, the front no longer matches.
  self.frontYaw = 180;
  CHECK(SetCharacterReference(dir, self, ref, error));
  CHECK(CompareCharacterReference(girl, dir, only("face"), cmp, error) && pics.size() == 1 &&
        HalfDifference(pics[0]) > 3);

  // Overlay and numbers: a face compared with itself has no difference.
  self.frontYaw = 0;
  CHECK(SetCharacterReference(dir, self, ref, error) && ref.face.Valid());
  CHECK(CompareCharacterReference(girl, dir, {}, cmp, error) && pics.size() == 5 && cmp.note.empty());
  for (const auto &p : pics) // the bare face has no outline from behind, the body does
    CHECK(p.width == 3 * p.height - 4 && RedPixels(p) > 300);
  CHECK(cmp.faceShape["meanDifference"]["front"] == 0.0 && cmp.faceShape["meanDifference"]["profile"] == 0.0);
  CHECK(LoadCharacterReference(dir).face.halfWidth == ref.face.halfWidth);
  CHECK(!FaceShapeFromJson(json{{"eyeY", 1}}).Valid() && !FaceShapeFromJson(nullptr).Valid());

  // The landmarks agree with what is measured, and turning or resizing the
  // model does not matter.
  FaceShape plainFace, turnedFace;
  Landmarks marks;
  CharacterRecipe wide = V1();
  wide.presetId = "heroine_school";
  CHECK(Measure(girl, plainFace) && CharacterLandmarks(wide, catalog, marks, error));
  CHECK(std::abs(plainFace.eyeY - marks["eye_l"].y) < 0.004f && std::abs(plainFace.chinY - marks["chin"].y) < 0.004f);
  CHECK(std::abs(plainFace.eyeDistance * 0.5f - marks["eye_l"].x) < 0.003f);
  CHECK(std::abs(plainFace.Y(plainFace.noseLevel) - marks["nose_tip"].y) < 0.004f);
  CHECK(FaceShape::At(plainFace.halfWidth, 0.0f) < 0.02f && FaceShape::At(plainFace.halfWidth, 1.0f) > 0.06f);
  PreviewMesh mesh;
  CHECK(LoadPreviewMesh(girl, mesh, error));
  for (glm::vec3 &p : mesh.positions)
    p = glm::vec3(-p.x, p.y, -p.z) * 1.7f;
  CHECK(MeasureFace(mesh, 180, turnedFace, error));
  CHECK(FaceShapeError(turnedFace, plainFace).x < 0.05f && FaceShapeError(turnedFace, plainFace).y < 0.05f);
  for (std::string &n : mesh.partNames)
    n = "Material";
  error.clear();
  CHECK(!MeasureFace(mesh, 0, turnedFace, error) && !error.empty());

  // A wider jaw reads as: the character has to come in there, by that much.
  // (Bold strokes: the sliders are too gentle to tell apart from rounding.)
  BakeResult wideBake;
  CHECK(ApplyCharacterRecipePatch(wide, {{"sculpt", json::array({{{"tool", "move"}, {"anchor", "jaw_l"}, {"radius", 0.04}, {"delta", {0.01, 0, 0}}}})}}, &catalog, error));
  CHECK(BakeCharacter(wide, catalog, (out / "wide").string(), wideBake, error));
  CHECK(CompareCharacterReference(wideBake.gltfPath, dir, only("face"), cmp, error));
  bool inwards = false;
  for (const json &row : cmp.faceShape["rows"])
    if (row["at"] == "mouth")
      inwards = row["halfWidth"]["change"].get<double>() < -3 && row["halfWidth"]["change"].get<double>() > -11;
  CHECK(inwards && cmp.faceShape["meanDifference"]["front"].get<double>() > 1);
  // Matching the face: another character gets the measured shape, by its own
  // mesh, with calm normals, its blink and a way back.
  {
    FaceShape goal, got, half;
    CharacterRecipe fit = V1();
    fit.presetId = "heroine_school", fit.name = "fit";
    CHECK(Measure(boy, goal));
    for (size_t i = 0; i < goal.halfWidth.size(); ++i) // further away than any preset
      goal.halfWidth[i] *= 1.14f, goal.profile[i] *= 1.3f;
    goal.eyeDistance *= 1.12f;
    const auto bakeFit = [&](const char *folder, FaceShape &shape) {
      BakeResult b;
      CHECK(BakeCharacter(fit, catalog, (out / folder).string(), b, error) && Measure(b.gltfPath, shape));
      return b;
    };
    const glm::vec2 far = FaceShapeError(goal, plainFace);
    CHECK(FitFaceToReference(fit, catalog, goal, 1.0f, error) && !fit.faceFit.Empty());
    const BakeResult fitted = bakeFit("fit", got);
    const glm::vec2 near = FaceShapeError(goal, got);
    std::printf("  matched: front %.1f -> %.1f mm, profile %.1f -> %.1f mm\n", far.x, near.x, far.y, near.y);
    CHECK(far.x > 3 && near.x < 1.0f && near.y < 1.0f && near.y < far.y);
    const float size = got.Height() / goal.Height();
    CHECK(std::abs(got.eyeDistance - goal.eyeDistance * size) < 0.002f);
    gltf::Model a, b;
    CHECK(gltf::Load(girl, a, error) && gltf::Load(fitted.gltfPath, b, error) && a.vertices.size() == b.vertices.size());
    float body = 0, asym = 0, bent = 1;
    for (size_t p = 0; p < a.parts.size(); ++p)
      for (uint32_t k = a.parts[p].indexOffset; k < a.parts[p].indexOffset + a.parts[p].indexCount; ++k) {
        const auto &va = a.vertices[a.indices[k]], &vb = b.vertices[b.indices[k]];
        const std::string &m = a.parts[p].name;
        if (m == "Skin" || m == "Top" || m == "Shoes")
          body = std::max(body, glm::distance(va.pos, vb.pos));
        if (va.pos.x == 0.0f)
          asym = std::max(asym, std::abs(vb.pos.x));
        if (m == "Face")
          bent = std::min(bent, glm::dot(va.normal, vb.normal));
      }
    CHECK(body < 1e-5f && asym < 1e-5f && bent > 0.6f);
    // No triangle of the face was turned inside out.
    int flipped = 0, faces = 0;
    for (const auto &p : a.parts)
      if (p.name == "Face")
        for (uint32_t k = p.indexOffset; k < p.indexOffset + p.indexCount; k += 3) {
          const auto n = [&](const gltf::Model &m) {
            const glm::vec3 &o = m.vertices[m.indices[k]].pos;
            return glm::cross(m.vertices[m.indices[k + 1]].pos - o, m.vertices[m.indices[k + 2]].pos - o);
          };
          const glm::vec3 na = n(a), nb = n(b);
          if (glm::length(na) > 1e-9f)
            ++faces, flipped += glm::dot(na, nb) <= 0;
        }
    std::printf("  flipped triangles %d of %d\n", flipped, faces);
    CHECK(flipped == 0);
    const json saved = RecipeToJson(fit);
    CharacterRecipe back;
    CHECK(RecipeFromJson(saved, back, &error) && RecipeToJson(back) == saved && back.faceFit.width.size() == 31);
    CHECK(FitFaceToReference(fit, catalog, goal, 0.5f, error));
    bakeFit("half", half);
    CHECK(FaceShapeError(goal, half).x > near.x + 0.5f && FaceShapeError(goal, half).x < far.x);
    CHECK(FitFaceToReference(fit, catalog, goal, 0.0f, error) && fit.faceFit.Empty());
    CHECK(!ApplyCharacterRecipePatch(back, json::parse(R"({"faceFit":{"width":[1],"profile":[1]}})"), error));
    CHECK(ApplyCharacterRecipePatch(back, {{"preset", "shonen_casual"}}, &catalog, error) && !back.faceFit.Empty() &&
          RecipeToJson(back)["faceFit"] != saved["faceFit"]); // the face of that preset

    // The contour sliders do what their names say, at both ends and unfolded.
    const auto slide = [&](const char *id, float v) {
      fit = V1();
      fit.presetId = "heroine_school", fit.name = "slide";
      CHECK(ApplyCharacterRecipePatch(fit, {{"face", {{id, v}}}}, &catalog, error));
      FaceShape s;
      bakeFit("slide", s);
      return s;
    };
    const auto width = [](const FaceShape &s, float l) { return FaceShape::At(s.halfWidth, l) * 1000; };
    const auto depth = [](const FaceShape &s, float l) { return FaceShape::At(s.profile, l) * 1000; };
    CHECK(width(slide("temple_width", 1), 1.3f) > width(plainFace, 1.3f) + 6);
    CHECK(width(slide("temple_width", -1), 1.3f) < width(plainFace, 1.3f) - 6);
    CHECK(width(slide("cheekbone_width", 1), 0.75f) > width(plainFace, 0.75f) + 5);
    const float sharp = width(slide("chin_sharpness", 1), 0.08f), round = width(slide("chin_sharpness", -1), 0.08f);
    std::printf("  chin half width: sharp %.1f, plain %.1f, round %.1f mm\n", sharp, width(plainFace, 0.08f), round);
    CHECK(sharp < width(plainFace, 0.08f) - 6 && round > width(plainFace, 0.08f) + 6);
    CHECK(FaceShape::At(slide("chin_sharpness", 1).halfWidth, 0.6f) * 1000 > width(plainFace, 0.6f) - 1);
    CHECK(depth(slide("mouth_forward", 1), 0.42f) > depth(plainFace, 0.42f) + 4);
    CHECK(depth(slide("chin_forward", -1), 0.05f) < depth(plainFace, 0.05f) - 5);
  }

  CompareOptions bald = only("face");
  bald.hideHair = true;
  const auto withHair = pics[0].png;
  CHECK(CompareCharacterReference(wideBake.gltfPath, dir, bald, cmp, error) && pics[0].png != withHair);

  // Eyes and mouth: measured on our own mesh, matched, moved by their sliders.
  {
    CHECK(plainFace.HasEyes() && plainFace.HasMouth());
    CHECK(plainFace.eyeInner < plainFace.eyeDistance * 0.5f && plainFace.eyeOuter > plainFace.eyeDistance * 0.5f);
    CHECK(plainFace.lidTop[4] > 0.008f && plainFace.lidBottom[4] < -0.008f);
    CHECK(std::abs(plainFace.chinY + plainFace.mouthY - marks["mouth"].y) < 0.004f && plainFace.mouthHalf > 0.010f);
    const FaceShape stored = FaceShapeFromJson(FaceShapeToJson(plainFace));
    CHECK(stored.lidTop == plainFace.lidTop && stored.mouthHalf == plainFace.mouthHalf);
    json old = FaceShapeToJson(plainFace); // a reference stored before eyes were measured
    old.erase("eyes"), old.erase("mouth");
    CHECK(FaceShapeFromJson(old).Valid() && !FaceShapeFromJson(old).HasEyes() && !FaceShapeFromJson(old).HasMouth());
    const auto shape = [&](const char *id, float v) {
      CharacterRecipe r = V1();
      r.name = "detail";
      BakeResult b;
      FaceShape s;
      CHECK(ApplyCharacterRecipePatch(r, {{"face", {{id, v}}}}, &catalog, error));
      CHECK(BakeCharacter(r, catalog, (out / "detail").string(), b, error) && Measure(b.gltfPath, s));
      return s;
    };
    const auto open = [](const FaceShape &s) { return s.lidTop[4] - s.lidBottom[4]; };
    CHECK(shape("eye_width", 1).eyeOuter > plainFace.eyeOuter + 0.003f && shape("eye_width", -1).eyeOuter < plainFace.eyeOuter - 0.003f);
    CHECK(open(shape("eye_open", 1)) > open(plainFace) + 0.004f && open(shape("eye_open", -1)) < open(plainFace) - 0.004f);
    const auto arch = [](const FaceShape &s) { return s.lidTop[4] - (s.lidTop[1] + s.lidTop[7]) * 0.5f; };
    CHECK(arch(shape("eye_lid_flat", 1)) < arch(plainFace) * 0.6f && arch(shape("eye_lid_flat", -1)) > arch(plainFace) * 1.2f);
    CHECK(plainFace.HasJaw() && stored.jaw == plainFace.jaw);
    CHECK(shape("jaw_rise", 1).jaw[6] > plainFace.jaw[6] + 0.005f && shape("jaw_rise", -1).jaw[6] < plainFace.jaw[6] - 0.004f);
    CHECK(shape("mouth_height", 1).mouthY > plainFace.mouthY + 0.003f);
    CHECK(shape("mouth_smile", 1).mouthCorner > plainFace.mouthCorner + 0.002f);
    CHECK(FaceDetailError(plainFace, shape("eye_iris", 1)) < 0.01f); // only painted
  }

  // Built-in faces: symmetric, reachable from any preset, usable as reference.
  const CharacterTemplate &tpl = *catalog.FindTemplate("anime_v1");
  CHECK(tpl.faceStyles.size() == 6 && tpl.facePrinciples.size() >= 5 && !tpl.FindFaceStyle("nope"));
  for (const CharacterPreset &p : tpl.presets) {
    const FaceStyle *style = tpl.FindFaceStyle(p.faceStyle);
    FaceShape s;
    CHECK(style && !p.recipe.faceFit.Empty() && Measure(Bake(catalog, p.id, out / "preset"), s));
    if (!style)
      continue;
    // presets.json is up to date: a preset has the face of its style.
    CHECK(FaceShapeError(style->shape, s).x > 0.5f); // a bare recipe keeps the old plain face
    CharacterRecipe r = p.recipe;
    r.name = p.id;
    BakeResult b;
    CHECK(BakeCharacter(r, catalog, (out / "preset").string(), b, error) && Measure(b.gltfPath, s));
    CHECK(JawError(style->shape, s) < 1.0f && s.jaw[6] > s.jaw[0] + 0.005f); // rises to the ear
    for (float level = 0.02f; level < 0.6f; level += 0.02f) // a clean chin: only ever wider going up
      CHECK(FaceShape::At(s.halfWidth, level + 0.02f) > FaceShape::At(s.halfWidth, level));
    CHECK(FaceShapeError(style->shape, s).x < 0.4f && FaceShapeError(style->shape, s).y < 0.4f &&
          FaceDetailError(style->shape, s) < 0.4f);
  }
  for (const FaceStyle &style : tpl.faceStyles) {
    raster::Texture pic, sheet;
    const auto file = [&](const std::string &end) { return (fs::path(style.folder) / (style.id + end)).string(); };
    CHECK(raster::LoadTexture(file("_face.png"), pic, 4096) && raster::LoadTexture(file("_face_side.png"), sheet, 4096) &&
          raster::LoadTexture(file(".png"), sheet, 4096));
    int uneven = 0, solid = 0; // the outline, left against right
    for (int y = 0; y < pic.height * 85 / 100; ++y)
      for (int x = 0; x < pic.width; ++x) {
        const auto at = [&](int px) { return pic.rgba[(size_t)(y * pic.width + px) * 4 + 3] > 127; };
        solid += at(x);
        uneven += at(x) != at(pic.width - 1 - x);
      }
    CHECK(solid > 50000 && uneven < solid / 50);
  }
  {
    const FaceStyle &style = *tpl.FindFaceStyle("sharp");
    ReferenceInput in;
    in.styleId = style.id, in.styleFolder = style.folder, in.styleShape = style.shape, in.clear = true;
    CHECK(SetCharacterReference(dir, in, ref, error) && ref.views.size() == 2 && ref.views["face"].kind == "style");
    CHECK(LoadCharacterReference(dir).face.HasEyes());
    CHECK(CompareCharacterReference(girl, dir, {}, cmp, error) && pics.size() == 2 && cmp.note.empty() &&
          cmp.faceShape.contains("eyes") && cmp.faceShape.contains("mouth") && RedPixels(pics[0]) > 300);
    in.model = girl; // one or the other
    CHECK(!SetCharacterReference(dir, in, ref, error));
    CharacterRecipe r = V1();
    const float before = FaceShapeError(style.shape, plainFace).x;
    CHECK(ApplyFaceStyle(r, catalog, "sharp", 1.0f, error) && !r.faceFit.lidTop.empty() && before > 1.0f);
    CHECK(RecipeToJson(r)["faceFit"].contains("eyeShape"));
    CharacterRecipe back;
    CHECK(RecipeFromJson(RecipeToJson(r), back, &error) && RecipeToJson(back) == RecipeToJson(r));
    CHECK(!ApplyFaceStyle(r, catalog, "nope", 1.0f, error) && error.find("sharp") != std::string::npos);
    CHECK(ApplyFaceStyle(r, catalog, "", 1.0f, error) && r.faceFit.Empty());
  }

  // The head built from curves: whatever changes it, the jaw stays one clean line.
  {
    const CharacterTemplate &v2 = *catalog.FindTemplate("anime_v2");
    CHECK(v2.head.Valid() && !tpl.head.Valid() && v2.faceStyles.size() == 6 && v2.presets.size() == tpl.presets.size());
    const auto clean = [&](CharacterRecipe r, const std::string &name, FaceShape &s) {
      BakeResult b;
      gltf::Model m;
      r.name = name;
      if (!BakeCharacter(r, catalog, (out / "v2").string(), b, error) || !Measure(b.gltfPath, s) ||
          !gltf::Load(b.gltfPath, m, error))
        return false;
      bool ok = s.HasJaw() && s.HasUnder() && std::none_of(m.morphTargets.begin(), m.morphTargets.end(),
                                                         [](const gltf::MorphTarget &t) { return t.name == "_head"; });
      // From the front: wider going up, and never bent inwards by more than 0.7 mm.
      for (float level = 0.08f; level < 0.9f; level += 0.04f) {
        const float a = FaceShape::At(s.halfWidth, level - 0.04f), mid = FaceShape::At(s.halfWidth, level),
                    c = FaceShape::At(s.halfWidth, level + 0.04f);
        ok = ok && c > mid && mid > 0.5f * (a + c) - 0.0007f;
      }
      return ok;
    };
    CharacterRecipe bare;
    bare.templateId = "anime_v2", bare.presetId = "heroine_school";
    FaceShape plain, s;
    CHECK(clean(bare, "plain", plain));
    CHECK(plain.jaw[7] > plain.jaw[3] + 0.010f);
    for (const FaceStyle &style : v2.faceStyles) {
      CharacterRecipe r = bare;
      CHECK(ApplyFaceStyle(r, catalog, style.id, 1.0f, error) && clean(r, style.id, s));
      CHECK(FaceShapeError(style.shape, s).x < 0.9f && FaceShapeError(style.shape, s).y < 0.4f &&
            FaceDetailError(style.shape, s) < 0.4f);
    }
    for (const CharacterPreset &p : v2.presets) {
      const FaceStyle *style = v2.FindFaceStyle(p.faceStyle);
      CHECK(style && clean(p.recipe, p.id, s) && FaceShapeError(style->shape, s).x < 0.9f);
    }
    const auto slide = [&](const char *id, float v) {
      CharacterRecipe r = bare;
      r.faceMorphs[id] = v;
      CHECK(clean(r, id, s));
      return s;
    };
    CHECK(slide("jaw_rise", 1).jaw[7] > plain.jaw[7] + 0.002f && slide("jaw_rise", -1).jaw[7] < plain.jaw[7] - 0.002f);
    slide("mouth_height", -0.6f);
    CHECK(s.mouthY < plain.mouthY - 0.002f && std::abs(s.jaw[2] - plain.jaw[2]) < 0.0003f);
    CHECK(FaceShape::At(slide("jaw_width", 0.6f).halfWidth, 0.25f) > FaceShape::At(plain.halfWidth, 0.25f) + 0.002f);
    CHECK(FaceShape::At(slide("cheekbone_width", 0.6f).halfWidth, 0.75f) > FaceShape::At(plain.halfWidth, 0.75f) + 0.002f);
    CharacterRecipe r = bare; // any other face as reference
    CHECK(FitFaceToReference(r, catalog, plainFace, 1.0f, error) && clean(r, "fitted", s));
    CHECK(FaceShapeError(plainFace, s).x < 0.25f * FaceShapeError(plainFace, plain).x);
    nlohmann::json broken = {{"eye", 0.097}, {"skull", {1, 2}}};
    bool refused = false;
    try {
      HeadCurvesFromJson(broken);
    } catch (const std::exception &) {
      refused = true;
    }
    CHECK(refused);
  }

  // Another character differs, and views can be picked.
  ReferenceInput other;
  other.model = boy;
  CHECK(SetCharacterReference(dir, other, ref, error));
  CHECK(LoadCharacterReference(dir).views["front"].source == "shonen_casual.gltf");
  CHECK(CompareCharacterReference(girl, dir, only("front"), cmp, error) && pics.size() == 1 &&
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
  CHECK(!CompareCharacterReference(girl, dir, only("back"), cmp, error));
  // Pictures cannot be measured: said so, no overlay.
  CHECK(!ref.face.Valid() && CompareCharacterReference(girl, dir, {}, cmp, error) &&
        cmp.faceShape.is_null() && cmp.note.find("3D model") != std::string::npos);
  CHECK(pics.size() == 2 && pics[0].width == 2 * pics[0].height - 2);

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
