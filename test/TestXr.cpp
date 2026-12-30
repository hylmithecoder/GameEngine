// VR camera maths and finding / starting the Monado simulator.
//
//   cmake --build build --target TestXr && ./build/bin/TestXr
#include "../include/core_engine/xr/XrMath.hpp"
#include "../include/core_engine/xr/XrSimulator.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;
using namespace ilmeee::XR;

static int g_checks = 0, g_failed = 0;
#define CHECK(cond)                                                            \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(cond)) {                                                             \
      ++g_failed;                                                              \
      std::fprintf(stderr, "  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                          \
  } while (0)

static bool Near(glm::vec3 a, glm::vec3 b) { return glm::length(a - b) < 1e-4f; }
static bool Near(glm::vec2 a, glm::vec2 b) { return glm::length(a - b) < 1e-4f; }
static glm::vec3 Position(const glm::mat4 &view) {
  return glm::vec3(glm::inverse(view)[3]);
}
static glm::vec3 Forward(const glm::mat4 &view) {
  return -glm::vec3(glm::inverse(view)[2]);
}

static void TestTrackingOrigin() {
  const glm::vec3 eye(3, 2, -5), up(0, 1, 0);
  // Tilted down and rolled: position and heading stay, the tilt goes.
  const glm::mat4 tilted =
      glm::lookAt(eye, eye + glm::vec3(1, -0.7f, 0), glm::vec3(0.2f, 1, 0.3f));
  const glm::mat4 level = TrackingOriginView(tilted, false);
  CHECK(Near(Position(level), eye));
  CHECK(Near(Forward(level), {1, 0, 0}));
  CHECK(Near(glm::vec3(glm::inverse(level)[1]), up));
  CHECK(TrackingOriginView(tilted, true) == tilted);
  // Straight down and up: the top of the picture is "ahead".
  for (float y : {-1.0f, 1.0f}) {
    const glm::mat4 v = TrackingOriginView(
        glm::lookAt(eye, eye + glm::vec3(0, y, 0), glm::vec3(0, 0, -1)), false);
    CHECK(Near(Position(v), eye));
    CHECK(Near(Forward(v), {0, 0, y < 0 ? -1.0f : 1.0f}));
  }
}

static void TestStick() {
  const auto head = [](float yaw, float pitch) {
    return glm::rotate(glm::mat4(1.0f), glm::radians(yaw), glm::vec3(0, 1, 0)) *
           glm::rotate(glm::mat4(1.0f), glm::radians(pitch), glm::vec3(1, 0, 0));
  };
  const glm::vec2 ahead(0, 1), right(1, 0);
  CHECK(Near(HeadRelativeStick(ahead, head(0, 0)), ahead));
  CHECK(Near(HeadRelativeStick(right, head(0, 0)), right));
  CHECK(Near(HeadRelativeStick(ahead, head(0, -60)), ahead)); // looking down
  CHECK(Near(HeadRelativeStick(ahead, head(-90, 0)), right)); // head turned right
  CHECK(Near(HeadRelativeStick(right, head(-90, 0)), {0, -1}));
  CHECK(Near(HeadRelativeStick(ahead, head(90, 0)), {-1, 0}));
  CHECK(Near(HeadRelativeStick(ahead, head(0, 90)), ahead)); // no heading
}

static void TestClipPlanes() {
  float n = 0.05f, f = 1000.0f;
  ClipPlanes(glm::perspectiveRH_ZO(1.0f, 1.0f, 0.1f, 200.0f), n, f);
  CHECK(std::fabs(n - 0.1f) < 1e-4f && std::fabs(f - 200.0f) < 0.5f);
  n = 0.05f, f = 1000.0f;
  ClipPlanes(glm::orthoRH_ZO(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 200.0f), n, f);
  CHECK(n == 0.05f && f == 1000.0f);
}

#ifdef __linux__
static void Write(const fs::path &p, const std::string &text, bool exec) {
  fs::create_directories(p.parent_path());
  std::ofstream(p) << text;
  if (exec)
    fs::permissions(p, fs::perms::owner_all);
}

static void TestSimulator() {
  const fs::path tmp = fs::temp_directory_path() / "ilmeee-xr-test";
  fs::remove_all(tmp);
  // A stand-in service: prints its settings, "listens", then waits.
  Write(tmp / "monado/bin/monado-service",
        "#!/bin/sh\ntrap '' TERM\necho \"qwerty=$QWERTY_ENABLE sim=$SIMULATED_ENABLE\"\n"
        "echo $$ > \"$XDG_RUNTIME_DIR/pid\"\n"
        "touch \"$XDG_RUNTIME_DIR/monado_comp_ipc\"\nexec sleep 30\n", true);
  CHECK(!MonadoUnder(tmp / "monado").Found()); // no manifest yet
  Write(tmp / "monado/share/openxr/1/openxr_monado.json", "{}", false);
  CHECK(MonadoUnder(tmp / "monado").Found());
  setenv("ILMEEE_MONADO", (tmp / "monado").c_str(), 1);
  CHECK(FindMonado().service == tmp / "monado/bin/monado-service");
  // Found through a profile's symlink on PATH.
  unsetenv("ILMEEE_MONADO");
  const std::string oldPath = getenv("PATH");
  fs::create_directories(tmp / "profile");
  fs::create_symlink(tmp / "monado/bin/monado-service",
                     tmp / "profile/monado-service");
  setenv("PATH", ((tmp / "profile").string() + ":" + oldPath).c_str(), 1);
  CHECK(FindMonado().Found());

  fs::create_directories(tmp / "run");
  setenv("XDG_RUNTIME_DIR", (tmp / "run").c_str(), 1);
  Write(tmp / "run/monado_comp_ipc", "stale", false); // from a crash
  XrSimulator sim;
  std::string error;
  CHECK(sim.GameEnvironment().empty());
  CHECK(sim.Start(true, error));
  CHECK(sim.GetState() == XrSimulator::State::Starting);
  std::vector<std::string> log;
  for (int i = 0; i < 300 && (!sim.Ready() || log.empty()); ++i) {
    sim.Poll(log);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK(sim.GetState() == XrSimulator::State::Running);
  CHECK(!log.empty() && log[0] == "qwerty=1 sim=");
  const auto env = sim.GameEnvironment();
  CHECK(env.size() == 1 && env[0].first == "XR_RUNTIME_JSON" &&
        env[0].second.ends_with("openxr_monado.json"));
  long pid = 0;
  std::ifstream(tmp / "run/pid") >> pid;
  CHECK(pid > 0 && kill((pid_t)pid, 0) == 0);
  sim.Stop(); // it ignores SIGTERM, as a hanging Monado does
  CHECK(sim.GetState() == XrSimulator::State::Stopped);
  CHECK(pid > 0 && kill((pid_t)pid, 0) != 0);
  // A service that dies while starting is reported, not waited for.
  Write(tmp / "monado/bin/monado-service", "#!/bin/sh\nexit 3\n", true);
  CHECK(sim.Start(true, error));
  log.clear();
  for (int i = 0; i < 300 && sim.GetState() != XrSimulator::State::Stopped; ++i) {
    sim.Poll(log);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK(sim.GetState() == XrSimulator::State::Stopped);
  CHECK(!log.empty() && log.back().find("code 3") != std::string::npos);
  setenv("PATH", oldPath.c_str(), 1);
  fs::remove_all(tmp);
}
#endif

int main() {
  TestTrackingOrigin();
  TestStick();
  TestClipPlanes();
#ifdef __linux__
  TestSimulator();
#endif
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
