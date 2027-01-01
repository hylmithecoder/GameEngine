// Creates the sample project for the character API: a PMX character walks up
// to the camera and, still walking, looks scared through a script.
//   MakeCharacterPreview <empty folder> [model.pmx]
//   IlmeeePlayer --game <folder>            (or --screenshot out.png --frames N)
//   GameEngineSDL --project <folder>        to open it in the editor
// The script logs CHARACTER_DEMO_OK once everything it asked for happened.
#include "core_engine/CharacterAnimation.hpp"
#include "core_engine/IlmeeeScene.hpp"
#include "core_engine/NativeScripts.hpp"
#include "core_engine/PMXLoader.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace ilmeee;

static void Write(const fs::path &path, const std::string &text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << text;
}

static const char *kScript = R"cpp(
#pragma once
#include <core_engine/core/Component.hpp>

// Jalan mendekati kamera; di tengah jalan wajahnya berubah takut, lalu
// berhenti. Tubuh (klip) dan wajah (ekspresi) berjalan sendiri-sendiri.
class WalkThenScared : public Component {
public:
  float speed = 0.8f;      // meter per detik
  float scaredAt = -1.9f;  // posisi z saat mulai takut
  float stopAt = -0.95f;   // posisi z saat berhenti

  void DescribeProperties(ScriptProperties &p) override {
    p.Field("Speed", speed);
    p.Field("Scared At Z", scaredAt);
    p.Field("Stop At Z", stopAt);
  }

  void Start() override {
    karakter = gameObject.As<CharacterGameObject>();
    if (!karakter.IsValid()) { LogError("Object ini bukan karakter"); return; }
    StartCoroutine(Adegan());
  }

  void Update(float dt) override {
    if (jalan) gameObject.Translate({0, 0, speed * dt});
  }

  void OnAnimationFinished(const std::string &clip) override {
    Log("klip selesai: " + clip);
    karakter.CrossFade("Breathing", 0.5f); // lanjut berdiri sambil bernapas
    if (karakter.GetExpression() == "takut" && karakter.GetBlendShape("びっくり") > 0.5f)
      Log("CHARACTER_DEMO_OK");
  }

private:
  CharacterGameObject karakter;
  bool jalan = false;

  Coroutine Adegan() {
    karakter.PlayAnimation("Walk");
    jalan = true;
    co_await WaitUntil([this] { return gameObject.GetPosition().z >= scaredAt; });
    karakter.SetExpression("takut", 0.6f); // masih berjalan
    Log(std::string("takut, masih berjalan: ") + (karakter.IsPlaying() ? "ya" : "tidak"));
    co_await WaitUntil([this] { return gameObject.GetPosition().z >= stopAt; });
    jalan = false;
    karakter.CrossFade("Breathing", 0.4f, false);
  }
};
)cpp";

int main(int argc, char **argv) {
  if (argc < 2 || argc > 3) return 2;
  const fs::path root = fs::absolute(argv[1]);
  const fs::path engine = ILMEEE_ENGINE_ROOT;
  const fs::path model =
      argc > 2 ? fs::absolute(argv[2]) : engine / "assets/3dmodels/wise/wise.pmx";
  fs::create_directories(root);
  if (!fs::is_empty(root)) { std::cerr << "Folder must be empty\n"; return 2; }

  // The presets the Character panel's "Starter set" makes for this model.
  pmx::PMXModel pmx;
  if (!pmx::LoadPMX(model.string(), pmx)) { std::cerr << "Cannot read " << model << '\n'; return 1; }
  const ExpressionSet presets = StarterExpressions(MorphsFromPmx(pmx));
  std::string error;
  fs::create_directories(root / "assets/expressions");
  if (!presets.Find("takut") ||
      !SaveExpressions((root / "assets/expressions/character.ilmeeeexpressions").string(), presets, error)) {
    std::cerr << "No 'takut' preset for this model " << error << '\n';
    return 1;
  }
  fs::create_directories(root / "assets/models");
  fs::copy(model.parent_path(), root / "assets/models/character", fs::copy_options::recursive);
  fs::create_directories(root / "assets/animations");
  for (const char *clip : {"Walk.vmd", "Breathing.vmd"})
    fs::copy_file(engine / "assets/motions" / clip, root / "assets/animations" / clip);

  IlmeeeScene scene;
  scene.backgroundColor = {0.10f, 0.12f, 0.15f, 1.0f};
  uint64_t id = 1;
  const auto add = [&](const char *name, PrimitiveKind kind, glm::vec3 position, glm::vec3 scale,
                       glm::vec3 tint = glm::vec3(1.0f)) -> SceneEntity & {
    SceneEntity e;
    e.objectId = id++;
    e.name = name;
    e.kind = kind;
    e.position = position;
    e.scale = scale;
    e.tint = tint;
    scene.entities.push_back(e);
    return scene.entities.back();
  };
  // A little from the side, so that the steps show as well as the face.
  add("Camera", PrimitiveKind::Camera, {0.4f, 1.25f, 0.1f}, glm::vec3(1)).rotationEuler = {-5, -14, 0};
  SceneEntity &light = add("Light", PrimitiveKind::Light, {0, 4, 0}, glm::vec3(1));
  light.rotationEuler = {-35, 200, 0};
  light.lightIntensity = 0.55f;
  add("Floor", PrimitiveKind::Cube, {0, -0.05f, -4}, {4, 0.1f, 10}, {0.45f, 0.42f, 0.40f});
  for (const float x : {-2.05f, 2.05f})
    add("Wall", PrimitiveKind::Cube, {x, 1.5f, -4}, {0.1f, 3, 10}, {0.55f, 0.56f, 0.50f});
  // Imported models are about 1.5 units tall around their centre.
  SceneEntity &character = add("Karakter", PrimitiveKind::ExternalPmx, {0, 0.75f, -3.5f}, glm::vec3(1));
  character.externalPath = (fs::path("assets/models/character") / model.filename()).generic_string();
  character.face.expressions = "assets/expressions/character.ilmeeeexpressions";
  const std::string source = "assets/scripts/WalkThenScared.cpp";
  character.scripts.push_back({source, "WalkThenScared", true, {}});

  Write(root / "game.json",
        R"({"name":"Character Demo","startScene":"scenes/main.ilmeeescene","window":{"width":960,"height":640}})");
  Write(root / "assets/scripts/WalkThenScared.hpp", kScript + 1);
  Write(root / source, "#include \"WalkThenScared.hpp\"\n");
  fs::create_directories(root / "assets/shaders");
  fs::copy(engine / "assets/shaders/vulkan", root / "assets/shaders/vulkan", fs::copy_options::recursive);
  fs::create_directories(root / "assets/fonts");
  fs::copy_file(engine / "assets/fonts/MiSansLatin-Regular.ttf",
                root / "assets/fonts/MiSansLatin-Regular.ttf");
  fs::create_directories(root / "scenes");
  if (!SaveScene((root / "scenes/main.ilmeeescene").string(), scene)) return 1;

  auto options = DefaultScriptCompileOptions(root);
  options.sdkInclude = engine / "include";
  const auto module = CompileNativeScript(options, source);
  if (!module.ok) { std::cerr << module.diagnostics; return 1; }
  fs::create_directories(root / "lib");
  fs::copy_file(module.library, root / "lib/WalkThenScared.so");
  Write(root / "native-scripts.json",
        R"([{"source":"assets/scripts/WalkThenScared.cpp","className":"WalkThenScared","library":"lib/WalkThenScared.so"}])");
  std::cout << root.string() << '\n';
}
