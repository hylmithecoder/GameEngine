// Display settings of collider wireframes: defaults, MCP patches, and the
// shared preferences file.
#include "../src/cpp/ui/ColliderGizmoPrefs.hpp"

#include <cstdio>
#include <fstream>

using namespace ilmeee;
using nlohmann::json;
namespace fs = std::filesystem;

static int failed = 0;
#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                         \
      ++failed;                                                                \
    }                                                                          \
  } while (0)

int main() {
  const fs::path dir = fs::temp_directory_path() / "ilmeee_test_collider_gizmo";
  fs::remove_all(dir);
  const fs::path file = dir / "editor-preferences.json";
  const auto write = [&](const std::string &text) { std::ofstream(file) << text; };
  const auto read = [&] { std::ifstream in(file); return json::parse(in); };
  std::string error;

  // Hidden until the user asks.
  ColliderGizmoSettings s = LoadColliderGizmo(file);
  CHECK(!s.show && !s.selectedOnly && s.opacity == 1.0f);
  CHECK(s.color != s.triggerColor);

  CHECK(PatchColliderGizmo(s, {{"show", true}, {"opacity", 0.25}, {"triggerColor", "#ff0000"}}, error));
  CHECK(s.show && s.opacity == 0.25f && s.triggerColor == glm::vec3(1, 0, 0));
  CHECK(PatchColliderGizmo(s, json::object(), error));

  // Bad values change nothing, also when another key is fine.
  const ColliderGizmoSettings before = s;
  for (const json &bad : {json{{"opacity", 1.5}}, json{{"opacity", -0.1}}, json{{"opacity", "1"}},
                          json{{"show", 1}}, json{{"color", "green"}}, json{{"color", "#12345"}},
                          json{{"color", "#12345G"}}, json{{"show", false}, {"nope", 1}}, json::array()}) {
    error.clear();
    CHECK(!PatchColliderGizmo(s, bad, error));
    CHECK(!error.empty() && s == before);
  }

  // Remembered, without touching the other preferences.
  fs::create_directories(dir);
  write(R"({"codeEditor":"vscode","codeEditorExecutable":"code"})");
  CHECK(SaveColliderGizmo(file, s, error));
  CHECK(LoadColliderGizmo(file) == s);
  CHECK(read()["codeEditor"] == "vscode" && read()["codeEditorExecutable"] == "code");
  s.show = false;
  CHECK(SaveColliderGizmo(file, s, error) && LoadColliderGizmo(file) == s);

  // A damaged entry costs only itself; a damaged file gives the defaults.
  write(R"({"colliderGizmos":{"show":true,"opacity":7,"selectedOnly":true,"later":1}})");
  s = LoadColliderGizmo(file);
  CHECK(s.show && s.selectedOnly && s.opacity == 1.0f);
  write("{broken");
  CHECK(LoadColliderGizmo(file) == ColliderGizmoSettings{});
  CHECK(SaveColliderGizmo(dir / "new" / "prefs.json", s, error));

  fs::remove_all(dir);
  std::printf(failed ? "%d failed\n" : "TestColliderGizmo: all checks passed\n", failed);
  return failed != 0;
}
