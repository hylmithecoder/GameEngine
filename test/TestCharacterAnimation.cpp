// Blend shapes, expression presets and the face / body layers.
#include "core_engine/CharacterAnimation.hpp"
#include "core_engine/GltfModel.hpp"
#include "core_engine/PMXLoader.hpp"
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace ilmeee;
namespace fs = std::filesystem;
static int failures = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      std::cerr << __FILE__ << ':' << __LINE__ << ": " #x "\n";               \
      ++failures;                                                             \
    }                                                                         \
  } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::abs(a - b) < e; }
static bool Near(glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 1e-4f; }

// The smallest PMX with one triangle, two bones and the morphs under test.
struct PmxWriter {
  std::string out;
  template <class T> void Put(T v) { out.append(reinterpret_cast<const char *>(&v), sizeof v); }
  void Floats(std::initializer_list<float> v) { for (float f : v) Put(f); }
  void Text(const std::string &s) { Put<int32_t>((int32_t)s.size()); out += s; }
  void Head() {
    out = "PMX ";
    Put(2.0f);
    Put<uint8_t>(8);
    for (uint8_t g : {1, 0, 1, 1, 1, 1, 1, 1}) Put(g); // UTF-8, 1-byte indices
    for (int i = 0; i < 4; ++i) Text("m");
    Put<int32_t>(3);
    for (int i = 0; i < 3; ++i) {
      Floats({(float)i, 0, 1, 0, 0, 1, 0, 0});
      Put<uint8_t>(0); // BDEF1
      Put<int8_t>(0);
      Put(1.0f);
    }
    Put<int32_t>(3);
    for (uint8_t i : {0, 1, 2}) Put(i);
    Put<int32_t>(0); // textures
    Put<int32_t>(0); // materials
    Put<int32_t>(2); // bones
    for (int i = 0; i < 2; ++i) {
      Text(i ? "頭" : "センター");
      Text("");
      Floats({0, (float)i, 0});
      Put<int8_t>((int8_t)(i - 1));
      Put<int32_t>(0);
      Put<uint16_t>(0);
      Floats({0, 1, 0});
    }
  }
  void Morph(const std::string &jp, const std::string &en, uint8_t panel, uint8_t type, int32_t n) {
    Text(jp);
    Text(en);
    Put(panel);
    Put(type);
    Put(n);
  }
  void Save(const fs::path &p) const { std::ofstream(p, std::ios::binary) << out; }
};

static void TestPmx(const fs::path &dir) {
  PmxWriter w;
  w.Head();
  const size_t noMorphs = w.out.size();
  w.Put<int32_t>(6);
  w.Morph("グループ", "", 4, 0, 2); // before the morphs it drives
  w.Put<int8_t>(1); w.Put(0.5f);
  w.Put<int8_t>(4); w.Put(1.0f); // a material morph: nothing to drive
  w.Morph("びっくり", "Wide", 2, 1, 2);
  w.Put<uint8_t>(1); w.Floats({0, 1, 2});
  w.Put<uint8_t>(200); w.Floats({9, 9, 9}); // out of range: dropped
  w.Morph("うなずく", "Same", 1, 2, 1);
  w.Put<int8_t>(1); w.Floats({1, 0, 3});
  w.Floats({std::sin(0.5f), 0, 0, std::cos(0.5f)});
  w.Morph("まばたき", "Same", 2, 3, 1);
  w.Put<uint8_t>(0); w.Floats({0.25f, 0, 0, 0});
  w.Morph("照れ", "Blush", 4, 8, 1);
  w.Put<int8_t>(0); w.Put<uint8_t>(0); w.Floats({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
  w.Morph("あ", "", 3, 1, 1);
  w.Put<uint8_t>(2); w.Floats({0, -1, 0});
  const fs::path file = dir / "face.pmx";
  w.Save(file);

  pmx::PMXModel model;
  CHECK(pmx::LoadPMX(file.string(), model));
  CHECK(model.morphs.size() == 6);
  const auto morphs = MorphsFromPmx(model);
  CHECK(morphs.size() == 5); // no blush
  const int wide = FindMorph(morphs, "びっくり"), group = FindMorph(morphs, "グループ");
  const int nod = FindMorph(morphs, "うなずく"), blink = FindMorph(morphs, "まばたき");
  CHECK(wide >= 0 && group >= 0 && nod >= 0 && blink >= 0);
  CHECK(FindMorph(morphs, "Wide") == wide);
  CHECK(FindMorph(morphs, "Same") == -1); // ambiguous English name
  CHECK(FindMorph(morphs, "照れ") == -1 && FindMorph(morphs, "") == -1);
  if (failures) return;
  CHECK(morphs[wide].panel == MorphPanel::Eye && morphs[nod].panel == MorphPanel::Eyebrow);
  CHECK(morphs[FindMorph(morphs, "あ")].panel == MorphPanel::Mouth);
  CHECK(morphs[wide].vertices.size() == 1 && Near(morphs[wide].vertices[0].position, {0, 1, -2}));
  CHECK(morphs[group].parts.size() == 1);

  MorphOffsets offsets;
  std::vector<float> weights(morphs.size(), 0.0f);
  AccumulateMorphs(morphs, weights, 3, 2, offsets);
  CHECK(!offsets.Active());
  weights[wide] = 0.5f;
  weights[group] = 1.0f;
  AccumulateMorphs(morphs, weights, 3, 2, offsets);
  CHECK(Near(offsets.positions[1], {0, 1, -2})); // 0.5 + 1 * 0.5
  weights[wide] = weights[group] = 0;
  weights[nod] = 1;
  weights[blink] = 1;
  AccumulateMorphs(morphs, weights, 3, 2, offsets);
  CHECK(Near(offsets.positions[1], {0, 0, 0})); // the old face is gone
  CHECK(Near(offsets.uvs[0].x, 0.25f));
  CHECK(offsets.bones.size() == 2 && Near(offsets.bones[1].translation, {1, 0, -3}));
  CHECK(Near(offsets.bones[1].rotation.x, -std::sin(0.5f)));

  // Bone morphs reach the skeleton, on top of an animation.
  std::vector<SkeletonBone> bones = {{"センター", -1, {0, 0, 0}, ""}, {"頭", 0, {0, 1, 0}, ""}};
  AnimationClip clip;
  BoneTransform up;
  up.translation = {0, 2, 0};
  SetBoneKey(clip, "頭", {0, up});
  std::vector<glm::mat4> world;
  CHECK(EvaluateSkeletonPose(bones, clip, 0, world, &offsets.bones));
  CHECK(Near(glm::vec3(world[1][3]), {1, 3, -3}));

  // Damaged or missing morphs: the model still loads.
  for (const size_t size : {noMorphs, noMorphs + 20, w.out.size() - 3}) {
    PmxWriter cut;
    cut.out = w.out.substr(0, size);
    cut.Save(file);
    pmx::PMXModel broken;
    CHECK(pmx::LoadPMX(file.string(), broken));
    CHECK(broken.vertices.size() == 3 && broken.bones.size() == 2 && broken.morphs.empty());
  }
}

static std::vector<Morph> Face() {
  std::vector<Morph> morphs;
  for (const char *name : {"困る", "びっくり", "口角下げ", "お", "あ", "にこり", "笑い"}) {
    Morph m;
    m.name = name;
    m.vertices.push_back({0, {0, 1, 0}, {}, {}});
    morphs.push_back(m);
  }
  return morphs;
}

static void TestFace() {
  const auto morphs = Face();
  const auto at = [&](const char *n) { return FindMorph(morphs, n); };
  FaceLayer face;
  FaceComponent saved;
  saved.weights = {{"にこり", 0.4f}, {"missing", 1.0f}};
  face.Reset(morphs, saved);
  CHECK(face.Dirty() && Near(face.Weight(at("にこり")), 0.4f));
  face.Applied();
  face.Reset(morphs, saved);
  CHECK(!face.Dirty()); // nothing changed

  CHECK(face.Blend(at("あ"), 3.0f, 0, FaceEasing::Linear)); // clamped
  CHECK(Near(face.Weight(at("あ")), 1) && face.Dirty() && !face.Blending());
  CHECK(!face.Blend(-1, 1, 0, FaceEasing::Linear));
  CHECK(!face.Blend(0, NAN, 0, FaceEasing::Linear));

  CHECK(face.Blend(at("あ"), 0.0f, 1.0f, FaceEasing::Linear));
  CHECK(Near(face.Weight(at("あ")), 1));
  for (int i = 0; i < 5; ++i) {
    face.Blend(at("あ"), 0.0f, 1.0f, FaceEasing::Linear); // every frame: no restart
    face.Update(0.1f);
  }
  CHECK(Near(face.Weight(at("あ")), 0.5f));
  face.Update(5);
  CHECK(face.Weight(at("あ")) == 0 && !face.Blending());
  face.Applied();
  face.Update(1);
  CHECK(!face.Dirty());

  // A lip-synced mouth survives a change of expression.
  face.Blend(at("お"), 0.7f, 0, FaceEasing::Linear);
  const ExpressionPreset scared{"takut", {{"困る", 1}, {"びっくり", 0.8f}, {"nope", 1}}};
  const ExpressionPreset happy{"senang", {{"笑い", 1}, {"にこり", 1}}};
  CHECK(face.Express(morphs, scared, 0.5f, FaceEasing::EaseInOut) == 2);
  CHECK(face.Expression() == "takut");
  face.Update(0.25f);
  CHECK(Near(face.Weight(at("困る")), 0.5f) && Near(face.Weight(at("お")), 0.7f));
  face.Update(0.25f);
  CHECK(Near(face.Weight(at("困る")), 1) && Near(face.Weight(at("びっくり")), 0.8f));
  CHECK(Near(face.Weight(at("にこり")), 0.4f));
  face.Express(morphs, happy, 0, FaceEasing::Linear);
  CHECK(face.Weight(at("困る")) == 0 && Near(face.Weight(at("にこり")), 1));
  CHECK(Near(face.Weight(at("お")), 0.7f));
  face.Express(morphs, {"netral", {}}, 0, FaceEasing::Linear);
  CHECK(Near(face.Weight(at("にこり")), 0.4f) && face.Weight(at("笑い")) == 0);
  face.Clear(0, FaceEasing::Linear);
  CHECK(face.Weight(at("お")) == 0 && face.Expression().empty());

  for (const auto easing : {FaceEasing::Linear, FaceEasing::EaseIn, FaceEasing::EaseOut,
                            FaceEasing::EaseInOut})
    CHECK(ApplyFaceEasing(easing, 0) == 0 && Near(ApplyFaceEasing(easing, 1), 1));
  CHECK(ApplyFaceEasing(FaceEasing::EaseIn, 0.5f) < 0.5f &&
        ApplyFaceEasing(FaceEasing::EaseOut, 0.5f) > 0.5f);
}

static void TestPresets(const fs::path &dir) {
  const auto set = StarterExpressions(Face());
  CHECK(set.Find("takut") && set.Find("netral") && !set.Find("marah"));
  CHECK(set.Find("takut") && set.Find("takut")->morphs.size() == 4);
  CHECK(StarterExpressions({}).expressions.empty());
  const std::string path = (dir / "ekspresi/tokoh.ilmeeeexpressions").string();
  std::string error;
  CHECK(IsExpressionPath(path) && SaveExpressions(path, set, error));
  ExpressionSet back;
  CHECK(LoadExpressions(path, back, error) && back.expressions == set.expressions);
  ExpressionSet bad = set;
  bad.expressions.push_back({"takut", {}});
  CHECK(!SaveExpressions(path, bad, error) && !error.empty()); // duplicate name
  bad.expressions = {{"x", {{"困る", 2.0f}}}};
  CHECK(!ValidateExpressions(bad, error));
  CHECK(LoadExpressions(path, back, error)); // the good file is untouched
  for (const char *text : {"", "[]", "{\"format\":\"IlmeeeExpressions\",\"version\":9,\"expressions\":[]}"}) {
    std::ofstream(dir / "bad.ilmeeeexpressions") << text;
    CHECK(!LoadExpressions((dir / "bad.ilmeeeexpressions").string(), back, error) && !error.empty());
  }
  CHECK(!LoadExpressions((dir / "none.ilmeeeexpressions").string(), back, error));
}

static std::shared_ptr<AnimationClip> Slide(float from, float to, float seconds) {
  auto clip = std::make_shared<AnimationClip>();
  clip->duration = seconds;
  BoneTransform a, b;
  a.translation.x = from;
  b.translation.x = to;
  SetBoneKey(*clip, "hip", {0, a});
  SetBoneKey(*clip, "hip", {seconds, b});
  return clip;
}

static void TestBody() {
  const std::vector<SkeletonBone> bones = {{"hip", -1, {0, 0, 0}, ""}, {"head", 0, {0, 1, 0}, ""}};
  const LocalPose rest(2);
  BodyLayer body;
  bool finished = false;
  CHECK(!body.Active() && !body.Returning() && body.Update(bones, 1, finished).empty());

  body.Play(Slide(0, 1, 1), "once", false, 0, rest);
  CHECK(Near(body.Update(bones, 0.5f, finished)[0].translation.x, 0.5f) && !finished);
  body.Play(Slide(0, 1, 1), "once", false, 0, rest); // goes on
  CHECK(Near(body.Update(bones, 0.25f, finished)[0].translation.x, 0.75f) && !finished);
  CHECK(Near(body.Update(bones, 0.5f, finished)[0].translation.x, 1) && finished);
  CHECK(body.Active() && body.Finished());
  CHECK(Near(body.Update(bones, 0.5f, finished)[0].translation.x, 1) && !finished); // once
  body.Play(Slide(0, 1, 1), "once", false, 0, rest); // over: starts again
  CHECK(Near(body.Update(bones, 0.1f, finished)[0].translation.x, 0.1f));

  // Crossfade: both clips move. Half way: smoothstep(0.5) = 0.5.
  body.Reset();
  body.Play(Slide(0, 10, 10), "walk", true, 0, rest);
  body.Update(bones, 2, finished);
  body.Play(Slide(100, 100, 1), "scream", true, 2, body.Pose());
  CHECK(Near(body.Blend(), 0));
  auto pose = body.Update(bones, 1, finished);
  CHECK(Near(pose[0].translation.x, 0.5f * 3 + 0.5f * 100));
  CHECK(pose.size() == 2);
  pose = body.Update(bones, 1, finished);
  CHECK(Near(pose[0].translation.x, 100) && Near(body.Blend(), 1) && !finished);

  // An interrupted crossfade continues from the pose on screen.
  body.Play(Slide(0, 0, 1), "a", true, 1, body.Pose());
  const float shown = body.Update(bones, 0.5f, finished)[0].translation.x;
  body.Play(Slide(0, 0, 1), "b", true, 1, body.Pose());
  CHECK(Near(body.Update(bones, 0.0f, finished)[0].translation.x, shown));

  // Stop blends back to what the Animation component shows.
  body.Reset();
  body.Play(Slide(4, 4, 1), "c", true, 0, rest);
  body.Update(bones, 0.1f, finished);
  body.Stop(1, body.Pose());
  CHECK(!body.Active() && body.Returning());
  LocalPose walk(2);
  walk[0].translation.x = 2;
  CHECK(Near(body.Return(walk, 0.5f)[0].translation.x, 3));
  CHECK(Near(body.Return(walk, 0.5f)[0].translation.x, 2) && !body.Returning());
  body.Stop(1, rest); // nothing plays
  CHECK(!body.Returning());
  CHECK(MatchingTracks(bones, *Slide(0, 1, 1)) == 1);
}

static void TestGltfMorphs() {
  gltf::MorphTarget smile{"smile", std::vector<glm::vec3>(4), std::vector<glm::vec3>(4)};
  smile.positionDeltas[2] = {0, 1, 0};
  const auto morphs = MorphsFromGltf({smile, {"empty", std::vector<glm::vec3>(4), {}}});
  CHECK(morphs.size() == 1 && morphs[0].name == "smile" && morphs[0].vertices.size() == 1);
  CHECK(morphs.size() == 1 && morphs[0].vertices[0].vertex == 2);
}

int main() {
  const fs::path dir = fs::temp_directory_path() /
                       ("ilmeee-character-" + std::to_string((uintptr_t)&failures));
  fs::create_directories(dir);
  TestPmx(dir);
  TestFace();
  TestPresets(dir);
  TestBody();
  TestGltfMorphs();
  fs::remove_all(dir);
  std::cout << (failures ? "FAILED\n" : "TestCharacterAnimation passed\n");
  return failures != 0;
}
