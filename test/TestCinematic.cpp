// Cinematics (Cinematic.cpp: timeline evaluation, JSON files) and scene
// changes (SceneFlow.cpp: finding scene files, fades, start scene). No GPU.
//
//   cmake --build build --target TestCinematic && ./build/bin/TestCinematic

#include "../include/core_engine/Cinematic.hpp"
#include "../include/core_engine/ProjectIdentity.hpp"
#include "../include/core_engine/SceneFlow.hpp"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>

using namespace ilmeee;
namespace fs = std::filesystem;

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

static bool Near(float a, float b, float eps = 0.001f) { return std::fabs(a - b) <= eps; }
static bool Near(const glm::vec3 &a, const glm::vec3 &b, float eps = 0.001f) {
  return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps);
}

static CinematicShot Shot(float start, float duration, glm::vec3 from, glm::vec3 to,
                          CinematicEase ease = CinematicEase::Linear) {
  CinematicShot s;
  s.start = start;
  s.duration = duration;
  s.from.position = from;
  s.to.position = to;
  s.ease = ease;
  return s;
}

static void TestCamera() {
  Cinematic c;
  c.duration = 10.0f;
  c.shots.push_back(Shot(1.0f, 2.0f, {0, 0, 0}, {10, 0, 0}));
  c.shots.push_back(Shot(3.0f, 2.0f, {0, 5, 0}, {0, 5, 0}));
  c.shots.push_back(Shot(8.0f, 2.0f, {0, 0, 9}, {0, 0, 9}));

  CHECK(!EvaluateCinematicCamera(c, 0.5f).active); // before the first shot
  CHECK(Near(EvaluateCinematicCamera(c, 2.0f).position, {5, 0, 0}));
  CHECK(Near(EvaluateCinematicCamera(c, 3.0f).position, {0, 5, 0})); // hard cut
  CHECK(!EvaluateCinematicCamera(c, 6.0f).active);                   // a gap
  CHECK(EvaluateCinematicCamera(c, 10.0f).active); // the very end keeps its shot
  CHECK(Near(EvaluateCinematicCamera(c, 2.0f).weight, 1.0f));

  // Gliding from the shot before, and from the game camera after a gap.
  c.shots[1].blend = 1.0f;
  CinematicView v = EvaluateCinematicCamera(c, 3.0f);
  CHECK(Near(v.position, {10, 0, 0}) && Near(v.weight, 1.0f));
  CHECK(Near(EvaluateCinematicCamera(c, 3.5f).position, {5, 2.5f, 0}));
  CHECK(Near(EvaluateCinematicCamera(c, 4.0f).position, {0, 5, 0}));
  c.shots[2].blend = 1.0f;
  CHECK(Near(EvaluateCinematicCamera(c, 8.0f).weight, 0.0f));
  CHECK(Near(EvaluateCinematicCamera(c, 8.5f).weight, 0.5f));
  CHECK(Near(EvaluateCinematicCamera(c, 9.0f).weight, 1.0f));
  c.returnBlend = 1.0f;
  CHECK(Near(EvaluateCinematicCamera(c, 9.5f).weight, 0.5f));
  CHECK(Near(EvaluateCinematicCamera(c, 10.0f).weight, 0.0f));

  // Overlapping shots: the later one is shown.
  Cinematic o;
  o.shots.push_back(Shot(0.0f, 4.0f, {1, 0, 0}, {1, 0, 0}));
  o.shots.push_back(Shot(2.0f, 1.0f, {2, 0, 0}, {2, 0, 0}));
  CHECK(Near(EvaluateCinematicCamera(o, 1.0f).position, {1, 0, 0}));
  CHECK(Near(EvaluateCinematicCamera(o, 2.5f).position, {2, 0, 0}));
  CHECK(Near(EvaluateCinematicCamera(o, 3.5f).position, {1, 0, 0}));

  // Tracking an object; a missing one leaves the offset as it is.
  Cinematic t;
  t.shots.push_back(Shot(0.0f, 5.0f, {0, 1, 5}, {0, 1, 5}));
  t.shots[0].from.target = t.shots[0].to.target = {0, 1, 0};
  t.shots[0].track.name = "Hero";
  const CinematicLocator hero = [](const CinematicObjectRef &r, glm::vec3 &at) {
    at = {3, 0, 0};
    return r.name == "Hero";
  };
  v = EvaluateCinematicCamera(t, 1.0f, hero);
  CHECK(Near(v.target, {3, 1, 0}) && Near(v.position, {0, 1, 5}));
  t.shots[0].follow = true;
  CHECK(Near(EvaluateCinematicCamera(t, 1.0f, hero).position, {3, 1, 5}));
  CHECK(Near(EvaluateCinematicCamera(t, 1.0f).target, {0, 1, 0}));
  // Shake moves the camera a little and is the same for the same time.
  t.shots[0].shake = 0.1f;
  const glm::vec3 shaken = EvaluateCinematicCamera(t, 1.3f).position;
  CHECK(!Near(shaken, {0, 1, 5}) && Near(shaken, {0, 1, 5}, 0.11f));
  CHECK(shaken == EvaluateCinematicCamera(t, 1.3f).position);
}

static void TestTracks() {
  CinematicObjectTrack track;
  CinematicTransform out;
  CHECK(!SampleCinematicTrack(track, 1.0f, out));
  track.keys.push_back({1.0f, {{0, 0, 0}, {0, 0, 0}, {1, 1, 1}}, CinematicEase::Linear});
  track.keys.push_back({3.0f, {{4, 0, 0}, {0, 90, 0}, {2, 2, 2}}, CinematicEase::Step});
  track.keys.push_back({5.0f, {{8, 0, 0}, {0, 0, 0}, {1, 1, 1}}, CinematicEase::Linear});
  CHECK(!SampleCinematicTrack(track, 0.9f, out)); // still where the game left it
  CHECK(SampleCinematicTrack(track, 2.0f, out));
  CHECK(Near(out.position, {2, 0, 0}) && Near(out.rotation.y, 45.0f) && Near(out.scale.x, 1.5f));
  CHECK(SampleCinematicTrack(track, 4.9f, out) && Near(out.position, {4, 0, 0}));
  CHECK(SampleCinematicTrack(track, 99.0f, out) && Near(out.position, {8, 0, 0}));

  for (const CinematicEase ease : {CinematicEase::Linear, CinematicEase::Smooth,
                                   CinematicEase::EaseIn, CinematicEase::EaseOut,
                                   CinematicEase::Step}) {
    CHECK(Near(ApplyCinematicEase(ease, -1.0f), 0.0f));
    CHECK(Near(ApplyCinematicEase(ease, 2.0f), 1.0f));
  }
}

static void TestOverlay() {
  Cinematic c;
  c.duration = 10.0f;
  c.fades = {{0.0f, 1.0f, 1.0f, 0.0f, {0, 0, 0}}, {8.0f, 2.0f, 0.0f, 1.0f, {1, 1, 1}}};
  c.subtitles = {{2.0f, 2.0f, "Raka", "Halo"}};
  CHECK(Near(EvaluateCinematicOverlay(c, 0.0f).fade, 1.0f));
  CHECK(Near(EvaluateCinematicOverlay(c, 0.5f).fade, 0.5f));
  CHECK(Near(EvaluateCinematicOverlay(c, 5.0f).fade, 0.0f));
  CHECK(Near(EvaluateCinematicOverlay(c, 10.0f).fade, 1.0f));
  CHECK(EvaluateCinematicOverlay(c, 9.0f).fadeColor == glm::vec3(1.0f));
  CHECK(EvaluateCinematicOverlay(c, 1.9f).subtitle.empty());
  CHECK(EvaluateCinematicOverlay(c, 2.0f).subtitle == "Halo");
  CHECK(EvaluateCinematicOverlay(c, 2.0f).speaker == "Raka");
  CHECK(EvaluateCinematicOverlay(c, 4.0f).subtitle.empty());
  CHECK(Near(EvaluateCinematicOverlay(c, 0.0f).letterbox, 0.0f));
  CHECK(Near(EvaluateCinematicOverlay(c, 5.0f).letterbox, 1.0f));
  CHECK(Near(EvaluateCinematicOverlay(c, 10.0f).letterbox, 0.0f));
  c.nextScene = "level2"; // the bars stay while the next scene is opened
  CHECK(Near(EvaluateCinematicOverlay(c, 10.0f).letterbox, 1.0f));
  c.letterbox = false;
  CHECK(Near(EvaluateCinematicOverlay(c, 5.0f).letterbox, 0.0f));
}

static void TestFiles(const fs::path &tmp) {
  Cinematic c;
  c.duration = 12.0f;
  c.scene = "scenes/main.ilmeeescene";
  c.playOnStart = true;
  c.nextScene = "level2";
  c.shots.push_back(Shot(0.0f, 4.0f, {1, 2, 3}, {4, 5, 6}, CinematicEase::EaseOut));
  c.shots[0].track = {0xFEDCBA9876543210ull, "Raka"}; // more than a double holds
  c.shots[0].follow = true;
  c.objects.push_back({{42, "Door"}, {{1.0f, {{1, 0, 0}, {0, 0, 0}, {1, 1, 1}},
                                       CinematicEase::Smooth}}});
  c.animations.push_back({1.5f, {7, "Raka"}, "assets/a.vmd", false, 1.25f});
  c.audio.push_back({0.5f, "assets/a.ogg", 0.8f});
  c.subtitles.push_back({1.0f, 2.0f, "Raka", "\"Ayo\"\nberangkat — 日本"});
  c.fades.push_back({0.0f, 1.0f, 1.0f, 0.0f, {0.5f, 0, 0}});
  c.events.push_back({3.0f, "OpenDoor", "north"});

  Cinematic back;
  std::string error;
  CHECK(CinematicFromJson(CinematicToJson(c), back, &error));
  CHECK(back == c);
  const fs::path file = tmp / "cinematics" / "intro.ilmeeecinematic";
  CHECK(SaveCinematic(file, c, &error)); // makes the folder
  CHECK(LoadCinematic(file, back, &error) && back == c);
  CHECK(IsCinematicPath(file.string()) && !IsCinematicPath("a.json"));
  CHECK(!LoadCinematic(tmp / "none.ilmeeecinematic", back, &error) && !error.empty());

  // Written by hand (or by an agent): short forms, any order.
  CHECK(CinematicFromJson(R"({"duration": 6, "shots": [
      {"start": 3, "from": {"position": [0,0,1]}},
      {"start": 0, "from": {"position": [0,1,2], "target": [0,0,0]}, "track": "Raka"}],
      "objects": [{"object": "Door", "keys": [
        {"time": 2, "position": [2,0,0]}, {"time": 1, "position": [1,0,0], "scale": [3,3,3]}]}]})",
                          back, &error));
  CHECK(back.shots.size() == 2 && back.shots[0].start == 0.0f);
  CHECK(back.shots[0].track.name == "Raka" && back.shots[0].track.id == 0);
  CHECK(back.shots[0].to == back.shots[0].from); // no "to": a still shot
  CHECK(back.objects[0].keys[0].time == 1.0f);

  // Broken input is refused with a reason, and leaves the target alone.
  const Cinematic before = back;
  for (const char *bad :
       {"", "[]", "{", R"({"format": "other"})", R"({"version": 2})",
        R"({"duration": "long"})", R"({"shots": {}})", R"({"shots": [3]})",
        R"({"shots": [{"from": {"position": [1,2]}}]})", R"({"shots": [{"ease": "bouncy"}]})",
        R"({"objects": [{"keys": []}]})", R"({"objects": [{"object": {"id": "12x"}}]})",
        R"({"playOnStart": 1})"}) {
    error.clear();
    CHECK(!CinematicFromJson(bad, back, &error));
    CHECK(!error.empty());
  }
  CHECK(back == before);
  CinematicFromJson(R"({"shots": [{}, {"ease": "bouncy"}]})", back, &error);
  CHECK(error.find("shots[1]") != std::string::npos);

  // Values no timeline can use are repaired.
  Cinematic odd;
  odd.duration = std::numeric_limits<float>::quiet_NaN();
  odd.shots.push_back(Shot(-3.0f, 0.0f, {INFINITY, 0, 0}, {0, 0, 0}));
  odd.shots[0].from.fov = 900.0f;
  odd.objects.push_back({{1, "A"}, {{1.0f, {}, {}}, {1.0f, {{5, 0, 0}, {}, {1, 1, 1}}, {}}}});
  NormalizeCinematic(odd);
  CHECK(std::isfinite(odd.duration) && odd.duration > 0.0f);
  CHECK(odd.shots[0].start == 0.0f && odd.shots[0].duration > 0.0f);
  CHECK(std::isfinite(odd.shots[0].from.position.x) && odd.shots[0].from.fov <= 150.0f);
  CHECK(odd.objects[0].keys.size() == 1 && Near(odd.objects[0].keys[0].value.position.x, 5.0f));
}

static void TestSceneFiles(const fs::path &tmp) {
  const fs::path root = tmp / "game";
  const auto touch = [&](const char *rel) {
    fs::create_directories((root / rel).parent_path());
    std::ofstream(root / rel) << "x";
  };
  touch("scenes/zoo.ilmeeescene");
  touch("scenes/main.ilmeeescene");
  touch("scenes/ui/menu.ilmeeescene");
  touch("scenes/notes.txt");
  std::ofstream(tmp / "secret.ilmeeescene") << "x";

  CHECK(FindScene(root, "zoo") == "scenes/zoo.ilmeeescene");
  CHECK(FindScene(root, "zoo.ilmeeescene") == "scenes/zoo.ilmeeescene");
  CHECK(FindScene(root, "scenes/zoo.ilmeeescene") == "scenes/zoo.ilmeeescene");
  CHECK(FindScene(root, "ui/menu") == "scenes/ui/menu.ilmeeescene");
  CHECK(FindScene(root, "ui\\menu") == "scenes/ui/menu.ilmeeescene");
  std::string error;
  for (const char *bad : {"", "nope", "../../secret", "scenes/../../secret", "/etc/passwd"}) {
    error.clear();
    CHECK(FindScene(root, bad, &error).empty() && !error.empty());
  }
  const auto scenes = ListScenes(root);
  CHECK(scenes.size() == 3 && scenes[0] == "scenes/main.ilmeeescene");
  CHECK(ListScenes(tmp / "nowhere").empty());
  CHECK(SceneName("scenes/ui/menu.ilmeeescene") == "ui/menu");
  CHECK(FindScene(root, SceneName(scenes[1])) == scenes[1]);
  for (const char *good : {"level2", "Level 2", "a-b_c.d"}) CHECK(ValidProjectFileName(good));
  for (const char *bad : {"", ".x", "a/b", "a\\b", " x", "x.", "a:b", ".."})
    CHECK(!ValidProjectFileName(bad));

  // Start scene of the project.
  CHECK(ReadProjectStartScene(root) == "scenes/main.ilmeeescene");
  CHECK(WriteProjectStartScene(root, "scenes/zoo.ilmeeescene"));
  CHECK(ReadProjectStartScene(root) == "scenes/zoo.ilmeeescene");
  CHECK(WriteProjectIs2D(root, true) && ReadProjectIs2D(root)); // keys are kept
  CHECK(ReadProjectStartScene(root) == "scenes/zoo.ilmeeescene");
  fs::remove(root / "scenes/zoo.ilmeeescene");
  CHECK(ReadProjectStartScene(root) == "scenes/main.ilmeeescene");
  CHECK(WriteProjectStartScene(root, "../secret.ilmeeescene"));
  CHECK(ReadProjectStartScene(root) == "scenes/main.ilmeeescene");
}

static void TestFlow() {
  SceneFlow flow;
  flow.Reset("scenes/main.ilmeeescene");
  CHECK(!flow.Busy() && flow.Current() == "scenes/main.ilmeeescene");

  flow.Request("scenes/b.ilmeeescene", 0.5f);
  CHECK(flow.Busy() && flow.Leaving() && !flow.SwitchDue());
  int frames = 0;
  float last = -1.0f;
  bool rising = true;
  while (!flow.SwitchDue() && ++frames < 200) {
    flow.Update(1.0f / 60.0f);
    rising &= flow.Fade() >= last;
    last = flow.Fade();
  }
  CHECK(rising && frames >= 30 && frames <= 34); // about half a second
  CHECK(Near(flow.Fade(), 1.0f));                // covered when it switches
  CHECK(flow.Current() == "scenes/main.ilmeeescene");
  flow.Finish(true);
  CHECK(flow.Current() == "scenes/b.ilmeeescene" && !flow.Leaving() && flow.Busy());
  flow.Update(5.0f); // the load took long: the fade-in is still seen
  CHECK(flow.Fade() > 0.5f);
  for (int i = 0; i < 60; ++i) flow.Update(1.0f / 60.0f);
  CHECK(!flow.Busy() && Near(flow.Fade(), 0.0f));

  // Without a fade: at the end of the same frame.
  flow.Request("scenes/c.ilmeeescene", 0.0f);
  flow.Update(1.0f / 60.0f);
  CHECK(flow.SwitchDue());
  flow.Finish(false); // could not be loaded
  CHECK(flow.Current() == "scenes/b.ilmeeescene" && !flow.Busy());

  // The later request wins; a covered screen goes on from its colour.
  flow.Request("scenes/c.ilmeeescene", 1.0f);
  flow.Request("scenes/d.ilmeeescene", 1.0f, 1.0f, glm::vec3(1.0f));
  CHECK(flow.Pending() == "scenes/d.ilmeeescene" && Near(flow.Fade(), 1.0f));
  flow.Update(1.0f / 60.0f);
  CHECK(flow.SwitchDue() && flow.Color() == glm::vec3(1.0f));
  flow.Reset({});
  CHECK(!flow.Busy() && Near(flow.Fade(), 0.0f));
}

int main() {
  const fs::path tmp = fs::temp_directory_path() / "ilmeee-cinematic-test";
  fs::remove_all(tmp);
  fs::create_directories(tmp);
  TestCamera();
  TestTracks();
  TestOverlay();
  TestFiles(tmp);
  TestSceneFiles(tmp);
  TestFlow();
  fs::remove_all(tmp);
  std::printf("TestCinematic: %d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
