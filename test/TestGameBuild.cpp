// BuildGame: layout of a built game, relocation of scene references, and the
// safety rules around the output folder. Pure filesystem, no GPU.
//
//   cmake --build build --target TestGameBuild && ./build/bin/TestGameBuild

#include "../include/core_engine/GameBuilder.hpp"
#include "../include/core_engine/AnimationController.hpp"
#include "../include/core_engine/Cinematic.hpp"
#include "../include/core_engine/ProjectIdentity.hpp"
#include "../include/core_engine/IlmeeeAsset.hpp"
#include "../include/core_engine/Prefab.hpp"
#include "../include/core_engine/IlmeeeScene.hpp"
#include "../include/core_engine/NativeScripts.hpp"
#include "../include/core_engine/ScriptWorkspace.hpp"
#include "../vendor/nlohmann/json.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>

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

static void Write(const fs::path &p, const std::string &content) {
  fs::create_directories(p.parent_path());
  std::ofstream(p) << content;
}

static void RuntimeMetadata(const fs::path &player, const std::string &abi,
                            int minor = kSceneFormatMinor) {
  Write(player / ("player-runtime-" + abi + ".json"),
        nlohmann::json{{"schema", 1}, {"abi", abi},
                       {"sceneFormat", {{"major", 1}, {"minor", minor}}}}.dump());
}

static SceneEntity Model(const std::string &name, const std::string &path) {
  SceneEntity e;
  e.name = name;
  e.kind = PrimitiveKind::ExternalObj;
  e.externalPath = path;
  return e;
}

int main() {
  const fs::path tmp = fs::temp_directory_path() / "ilmeee-gamebuild-test";
  fs::remove_all(tmp);
  const fs::path project = tmp / "My First Project";
  const fs::path outside = tmp / "elsewhere";

  // ---- a project touching every kind of reference -----------------------
  Write(project / "assets/readme.txt", "hello");
  Write(project / "assets/ui/main.json",
        "{\"version\":1,\"elements\":[{\"id\":\"hp\",\"type\":\"text\","
        "\"text\":\"HP: 100\"}]}");
  Write(project / "assets/models/inside.obj", "o inside");
  Write(project / "assets/logo.png", "png");
  Write(project / "extra/thing.obj", "mtllib thing.mtl\no thing");
  Write(project / "extra/thing.mtl", "newmtl m");
  Write(project / "extra/unused.obj", "o unused");
  Write(outside / "hero/hero.obj", "mtllib hero.mtl\no hero");
  Write(outside / "hero/hero.mtl", "newmtl m\nmap_Kd -s 1 1 1 hero_tex.png");
  Write(outside / "hero/hero_tex.png", "png");
  Write(outside / "hero/not_used.png", "png");
  // Media and a model folder with textures it does not use.
  Write(project / "assets/audio/rain.ogg", "ogg");
  Write(project / "assets/animations/idle.ilmeeeanim", "animation asset");
  Write(outside / "walk.ilmeeeanim", "external animation asset");
  Write(project / "assets/audio/unused.wav", "wav");
  Write(project / "assets/videos/intro.mp4", "mp4");
  Write(project / "assets/videos/huge_unused.mp4", std::string(4096, 'x'));
  Write(project / "assets/models/inside.mtl", "map_Kd tex/inside.png");
  Write(project / "assets/models/tex/inside.png", "png");
  Write(project / "assets/models/tex/other.png", "png");
  Write(project / "assets/models/inside.obj", "mtllib inside.mtl\no inside");
  Write(outside / "skin.png", "png");
  Write(project / "model_at_root.obj", "o root");

  IlmeeeScene scene;
  scene.backgroundColor = {0.1f, 0.2f, 0.3f, 1.0f};
  SceneEntity cube;
  cube.name = "Cube";
  cube.movable = true;
  cube.movementScript = "WASD XZ";
  cube.movementSpeed = 4.5f;
  cube.animation = {true, "assets/animations/idle.ilmeeeanim", 0.8f, true};
  scene.entities.push_back(cube);
  scene.entities.push_back(Model("Inside", "assets/models/inside.obj"));
  scene.entities.push_back(Model("Hero", (outside / "hero/hero.obj").string()));
  scene.entities.back().animation = {true, (outside / "walk.ilmeeeanim").string(), 1, false};
  scene.entities.back().surfaceTextures.push_back(
      {0, (outside / "skin.png").string()});
  scene.entities.push_back(Model("Thing", "extra/thing.obj"));
  scene.entities.push_back(Model("Gone", "assets/models/missing.obj"));
  scene.entities.push_back(Model("AtRoot", "model_at_root.obj"));
  scene.entities.back().parent = 0;
  SceneEntity canvas;
  canvas.name = "Canvas";
  canvas.kind = PrimitiveKind::Canvas;
  scene.entities.push_back(canvas);
  SceneEntity uiImage;
  uiImage.name = "Logo";
  uiImage.kind = PrimitiveKind::UiImage;
  uiImage.parent = 6;
  uiImage.uiImagePath = "assets/logo.png";
  scene.entities.push_back(uiImage);
  SceneEntity speaker;
  speaker.name = "Speaker";
  speaker.kind = PrimitiveKind::AudioSource;
  speaker.audio.enabled = true;
  speaker.audio.clip = "assets/audio/rain.ogg";
  scene.entities.push_back(speaker);
  SceneEntity tv;
  tv.name = "TV";
  tv.kind = PrimitiveKind::Screen;
  tv.video.enabled = true;
  tv.video.clip = "assets/videos/intro.mp4";
  scene.entities.push_back(tv);
  SceneEntity worldText;
  worldText.name = "NPC Name";
  worldText.kind = PrimitiveKind::WorldText;
  worldText.parent = 0;
  worldText.worldText.text = "Wise";
  scene.entities.push_back(worldText);
  SceneEntity remoteMedia;
  remoteMedia.name = "Remote Stream";
  remoteMedia.kind = PrimitiveKind::Screen;
  remoteMedia.audio.enabled = true;
  remoteMedia.audio.clip = "https://cdn.example.com/audio/theme.ogg?token=1";
  remoteMedia.video.enabled = true;
  remoteMedia.video.clip = "https://cdn.example.com/video/stream.mp4?hd=1";
  scene.entities.push_back(remoteMedia);
  fs::create_directories(project / "scenes");
  CHECK(SaveScene((project / "scenes/main.ilmeeescene").string(), scene));

  const fs::path player = tmp / "IlmeeePlayer";
  Write(player, "#!/bin/sh\necho player\n");
  const fs::path shaders = tmp / "engine/assets/shaders/vulkan";
  Write(shaders / "scene_mesh.vert.spv", "spv");
  Write(tmp / "engine/assets/fonts/MiSansLatin-Regular.ttf", "font");

  GameBuildOptions o;
  o.projectRoot = project;
  o.playerExecutable = player;
  o.engineShaderDir = shaders;

  std::vector<std::string> log;
  auto logger = [&](const std::string &s) { log.push_back(s); };

  // ---- 1. a full build ---------------------------------------------------
  GameBuildResult r = BuildGame(o, logger);
  CHECK(r.ok);
  const fs::path out = project / "build/linux/My_First_Project";
  CHECK(r.outputDir == fs::weakly_canonical(out));
  CHECK(r.launcher == r.outputDir / "My_First_Project");
  CHECK(fs::is_symlink(out / "My_First_Project"));
  CHECK(fs::read_symlink(out / "My_First_Project") == "bin/My_First_Project");
  CHECK((fs::status(out / "bin/My_First_Project").permissions() &
         fs::perms::owner_exec) != fs::perms::none);
  // Only what the scenes use: no readme, no unused clips or textures.
  CHECK(!fs::exists(out / "assets/readme.txt"));
  CHECK(fs::exists(out / "assets/audio/rain.ogg"));
  CHECK(fs::exists(out / "assets/animations/idle.ilmeeeanim"));
  CHECK(!fs::exists(out / "assets/audio/unused.wav"));
  CHECK(fs::exists(out / "assets/videos/intro.mp4"));
  CHECK(!fs::exists(out / "assets/videos/huge_unused.mp4"));
  CHECK(fs::exists(out / "assets/models/inside.mtl"));
  CHECK(fs::exists(out / "assets/models/tex/inside.png"));
  CHECK(!fs::exists(out / "assets/models/tex/other.png"));
  // readme.txt, unused.wav, huge_unused.mp4, tex/other.png
  CHECK(r.unusedFilesSkipped == 4);
  CHECK(r.unusedBytesSkipped > 4096);
  {
    std::ifstream in(out / "assets/ui/main.json");
    CHECK(in.good());
    if (in) {
      const auto ui = nlohmann::json::parse(in);
      CHECK(ui["elements"][0]["text"] == "HP: 100");
    }
  }
  CHECK(fs::exists(out / "assets/shaders/vulkan/scene_mesh.vert.spv"));
  CHECK(fs::exists(out / "assets/fonts/MiSansLatin-Regular.ttf"));
  CHECK(!fs::exists(out / "build")); // the build is not copied into itself
  CHECK(!fs::exists(out.string() + ".building"));

  {
    std::ifstream in(out / "game.json");
    auto j = nlohmann::json::parse(in);
    CHECK(j["name"] == "My First Project");
    CHECK(j["startScene"] == "scenes/main.ilmeeescene");
    CHECK(j["window"]["width"] == 1280);
  }

  IlmeeeScene built;
  CHECK(LoadScene((out / "scenes/main.ilmeeescene").string(), built));
  CHECK(built.entities.size() == scene.entities.size());
  CHECK(built.backgroundColor == scene.backgroundColor);
  CHECK(built.entities[5].parent == 0);
  CHECK(built.entities[0].movable);
  CHECK(built.entities[0].movementScript == "WASD XZ");
  CHECK(built.entities[0].movementSpeed == 4.5f);
  CHECK(built.entities[0].animation.enabled && built.entities[0].animation.speed == 0.8f);
  CHECK(built.entities[0].animation.clip == "assets/animations/idle.ilmeeeanim");
  CHECK(fs::is_regular_file(out / built.entities[2].animation.clip));
  CHECK(fs::path(built.entities[2].animation.clip).is_relative());
  CHECK(!built.entities[2].animation.loop);
  CHECK(built.entities[6].kind == PrimitiveKind::Canvas);
  CHECK(built.entities[7].kind == PrimitiveKind::UiImage);
  CHECK(built.entities[7].parent == 6);
  CHECK(built.entities[7].uiImagePath == "assets/logo.png");
  CHECK(built.entities[10].kind == PrimitiveKind::WorldText);
  CHECK(built.entities[10].worldText.text == "Wise" && built.entities[10].parent == 0);
  CHECK(built.entities.back().audio.clip == "https://cdn.example.com/audio/theme.ogg?token=1");
  CHECK(built.entities.back().video.clip == "https://cdn.example.com/video/stream.mp4?hd=1");
  // Every model/texture path is now relative and exists inside the game.
  auto present = [&](const std::string &p) {
    return fs::path(p).is_relative() && fs::exists(out / p);
  };
  CHECK(built.entities[1].externalPath == "assets/models/inside.obj");
  CHECK(present(built.entities[1].externalPath));
  CHECK(present(built.entities[2].externalPath));
  CHECK(built.entities[2].externalPath == "assets/external/hero/hero.obj");
  CHECK(fs::exists(out / "assets/external/hero/hero_tex.png")); // via .mtl
  CHECK(fs::exists(out / "assets/external/hero/hero.mtl"));
  CHECK(!fs::exists(out / "assets/external/hero/not_used.png"));
  CHECK(present(built.entities[2].surfaceTextures[0].texturePath));
  CHECK(built.entities[3].externalPath == "extra/thing.obj");
  CHECK(fs::exists(out / "extra/thing.mtl"));
  CHECK(!fs::exists(out / "extra/unused.obj"));
  CHECK(present(built.entities[5].externalPath));
  CHECK(built.entities[4].externalPath == "assets/models/missing.obj");
  CHECK(r.missingReferences == 1);
  CHECK(r.relocatedReferences == 5); // hero, skin, thing, model_at_root, walk clip

  // ---- 2. rebuilding replaces the previous build -------------------------
  Write(out / "stale.txt", "old");
  r = BuildGame(o, logger);
  CHECK(r.ok);
  CHECK(!fs::exists(out / "stale.txt"));

  // ---- 2b. "Include unused assets" ships all of assets/ ------------------
  {
    GameBuildOptions all = o;
    all.includeUnusedAssets = true;
    r = BuildGame(all, logger);
    CHECK(r.ok);
    CHECK(fs::exists(out / "assets/readme.txt"));
    CHECK(fs::exists(out / "assets/videos/huge_unused.mp4"));
    CHECK(r.unusedFilesSkipped == 0);
    r = BuildGame(o, logger); // back to the lean build for what follows
    CHECK(r.ok);
  }

  // ---- 3. safety: never wipe something that is not a build ---------------
  const fs::path precious = tmp / "precious";
  Write(precious / "thesis.txt", "do not delete");
  GameBuildOptions bad = o;
  bad.outputDir = precious;
  r = BuildGame(bad, logger);
  CHECK(!r.ok);
  CHECK(fs::exists(precious / "thesis.txt"));
  CHECK(!fs::exists(tmp / "precious.building"));

  bad.outputDir = project; // the project itself
  CHECK(!BuildGame(bad, logger).ok);
  bad.outputDir = tmp; // a folder containing the project
  CHECK(!BuildGame(bad, logger).ok);
  bad.outputDir = project / "assets/out";
  CHECK(!BuildGame(bad, logger).ok);
  CHECK(fs::exists(project / "scenes/main.ilmeeescene"));

  // ---- 4. missing inputs fail early, leaving nothing behind --------------
  GameBuildOptions noPlayer = o;
  noPlayer.playerExecutable = tmp / "nope";
  noPlayer.outputDir = tmp / "out-noplayer";
  r = BuildGame(noPlayer, logger);
  CHECK(!r.ok && r.error.find("player") != std::string::npos);
  CHECK(!fs::exists(tmp / "out-noplayer.building"));

  // ---- 4b. Android: project prepared, game packed under APK assets -------
  {
    const fs::path player = tmp / "android-player";
    Write(player / "jniLibs/arm64-v8a/libmain.so", "elf");
    Write(player / "jniLibs/arm64-v8a/libSDL3.so", "elf");
    Write(player / "sdl-java/org/libsdl/app/SDLActivity.java", "class");
    RuntimeMetadata(player, "arm64-v8a");
    const fs::path tmpl = tmp / "android-template";
    Write(tmpl / "app/build.gradle",
          "id=@APPLICATION_ID@ v=@VERSION_NAME@ c=@VERSION_CODE@ a='@ABIS@'");
    Write(tmpl / "app/src/main/res/values/strings.xml", "<s>@APP_NAME@</s>");
    Write(tmpl / "settings.gradle", "include ':app'");

    GameBuildOptions a = o;
    a.target = BuildTarget::Android;
    a.outputDir.clear();
    a.playerExecutable.clear();
    a.androidPlayerDir = player;
    a.androidTemplateDir = tmpl;
    a.androidSdkDir = tmp / "sdk";
    a.gradleCommand.clear(); // prepare only
    r = BuildGame(a, logger);
    CHECK(r.ok);
    const fs::path aout = project / "build/android/My_First_Project";
    CHECK(r.outputDir == fs::weakly_canonical(aout));
    CHECK(r.applicationId == "com.ilmeee.my_first_project");
    const fs::path game = aout / "app/src/main/assets/game";
    CHECK(fs::exists(game / "scenes/main.ilmeeescene"));
    CHECK(fs::exists(game / "assets/shaders/vulkan/scene_mesh.vert.spv"));
    CHECK(fs::exists(aout / "app/src/main/jniLibs/arm64-v8a/libmain.so"));
    CHECK(fs::exists(aout / "app/src/main/java/org/libsdl/app/SDLActivity.java"));
    CHECK(!fs::exists(game / "bin"));
    auto readAll = [](const fs::path &p) {
      std::ifstream in(p);
      return std::string(std::istreambuf_iterator<char>(in), {});
    };
    CHECK(readAll(aout / "app/build.gradle") ==
          "id=com.ilmeee.my_first_project v=1.0 c=1 a='arm64-v8a'");
    CHECK(readAll(aout / "app/src/main/res/values/strings.xml") ==
          "<s>My First Project</s>");
    CHECK(readAll(aout / "local.properties").find("sdk.dir=") == 0);
    const std::string index = readAll(game / "ilmeee_files.txt");
    CHECK(index.rfind("ilmeee-files 1 ", 0) == 0);
    CHECK(index.find("\nscenes/main.ilmeeescene\n") != std::string::npos);
    CHECK(index.find("\ngame.json\n") != std::string::npos);
    CHECK(index.find("ilmeee_files.txt") == std::string::npos);
    nlohmann::json gm = nlohmann::json::parse(readAll(game / "game.json"));
    CHECK(gm["window"]["fullscreen"] == true);

    // Rebuilding replaces the previous Android build.
    CHECK(BuildGame(a, logger).ok);

    // Reject stale/missing/malformed reader metadata before staging or
    // replacing a good build. This applies even without native scripts.
    const auto metadata = player / "player-runtime-arm64-v8a.json";
    Write(aout / "keep-on-failure.txt", "previous working APK");
    const auto rejected = [&] {
      const auto failed = BuildGame(a, logger);
      CHECK(!failed.ok && failed.error.find("build-player.sh") != std::string::npos);
      CHECK(fs::exists(aout / "keep-on-failure.txt"));
      CHECK(!fs::exists(aout.string() + ".building"));
      return failed.error;
    };
    fs::remove(metadata);
    CHECK(rejected().find("metadata missing") != std::string::npos);
    RuntimeMetadata(player, "arm64-v8a", kSceneFormatMinor - 1);
    CHECK(rejected().find("incompatible") != std::string::npos);
    for (const auto &invalid : {
             "not json", "[]", "{}",
             "{\"schema\":2,\"abi\":\"arm64-v8a\",\"sceneFormat\":{\"major\":1,\"minor\":65535}}",
             "{\"schema\":1,\"abi\":\"x86_64\",\"sceneFormat\":{\"major\":1,\"minor\":65535}}",
             "{\"schema\":1,\"abi\":\"arm64-v8a\",\"sceneFormat\":{\"major\":1,\"minor\":\"17\"}}",
             "{\"schema\":1,\"abi\":\"arm64-v8a\",\"sceneFormat\":{\"major\":2,\"minor\":65535}}"}) {
      Write(metadata, invalid);
      rejected();
    }
    // A newer backwards-compatible reader can read this export.
    RuntimeMetadata(player, "arm64-v8a", kSceneFormatMinor + 1);
    CHECK(BuildGame(a, logger).ok);
    CHECK(!fs::exists(aout / "keep-on-failure.txt"));
    RuntimeMetadata(player, "arm64-v8a");
    // Every packaged ABI must be compatible, not just the first one.
    Write(player / "jniLibs/x86_64/libmain.so", "elf");
    Write(player / "jniLibs/x86_64/libSDL3.so", "elf");
    RuntimeMetadata(player, "x86_64", kSceneFormatMinor - 1);
    Write(aout / "keep-on-failure.txt", "previous working APK");
    CHECK(rejected().find("x86_64") != std::string::npos);
    RuntimeMetadata(player, "x86_64");
    CHECK(BuildGame(a, logger).ok);
    CHECK(fs::exists(aout / "app/src/main/jniLibs/x86_64/libmain.so"));

    // Phone video: an unreadable clip ships unchanged...
    setenv("HOME", (tmp / "home").c_str(), 1); // isolate ~/.ilmeeeengine
    r = BuildGame(a, logger);
    CHECK(r.ok && r.videosTranscoded == 0);
    CHECK(readAll(game / "assets/videos/intro.mp4") == "mp4");
    // ...a real 1080p clip becomes 720p H.264, cached for the next build.
    if (std::system("ffmpeg -version >/dev/null 2>&1") == 0) {
      const fs::path clip = project / "assets/videos/intro.mp4";
      const std::string gen =
          "ffmpeg -nostdin -y -v error -f lavfi -i testsrc=size=1920x1080:"
          "rate=24 -f lavfi -i sine -t 1 -c:v libx264 -pix_fmt yuv420p "
          "-c:a aac '" + clip.string() + "'";
      CHECK(std::system(gen.c_str()) == 0);
      r = BuildGame(a, logger);
      CHECK(r.ok && r.videosTranscoded == 1);
      auto probe = [](const fs::path &f) {
        std::string cmd = "ffprobe -v error -select_streams v:0 -show_entries "
                          "stream=codec_name,height -of csv=p=0 '" +
                          f.string() + "'";
        std::string out;
        if (FILE *pp = popen(cmd.c_str(), "r")) {
          char buf[128];
          while (std::fgets(buf, sizeof buf, pp)) out += buf;
          pclose(pp);
        }
        return out;
      };
      CHECK(probe(game / "assets/videos/intro.mp4") == "h264,720\n");
      CHECK(probe(clip) == "h264,1080\n"); // the project keeps its file
      IlmeeeScene androidBuiltScene;
      CHECK(LoadScene((game / "scenes/main.ilmeeescene").string(), androidBuiltScene));
      CHECK(androidBuiltScene.entities.back().audio.clip ==
            "https://cdn.example.com/audio/theme.ogg?token=1");
      CHECK(androidBuiltScene.entities.back().video.clip ==
            "https://cdn.example.com/video/stream.mp4?hd=1");
      log.clear();
      r = BuildGame(a, logger);
      CHECK(r.ok && r.videosTranscoded == 1);
      bool fromCache = false;
      for (const auto &l : log)
        fromCache |= l.find("from cache") != std::string::npos;
      CHECK(fromCache);
      // A clip that already suits phones is shipped as-is.
      const std::string gen720 =
          "ffmpeg -nostdin -y -v error -f lavfi -i testsrc=size=1280x720:"
          "rate=24 -t 1 -c:v libx264 -pix_fmt yuv420p '" + clip.string() + "'";
      CHECK(std::system(gen720.c_str()) == 0);
      r = BuildGame(a, logger);
      CHECK(r.ok && r.videosTranscoded == 0);
      CHECK(fs::file_size(game / "assets/videos/intro.mp4") ==
            fs::file_size(clip));
      CHECK(std::system(gen.c_str()) == 0); // back to the 1080p clip
      // "Video original" ships it untouched.
      GameBuildOptions orig = a;
      orig.androidMaxVideoHeight = 0;
      r = BuildGame(orig, logger);
      CHECK(r.ok && r.videosTranscoded == 0);
      CHECK(probe(game / "assets/videos/intro.mp4") == "h264,1080\n");
    } else {
      std::printf("  (ffmpeg not found: skipping the video re-encode check)\n");
    }

    GameBuildOptions badId = a;
    badId.applicationId = "NoDots";
    CHECK(!BuildGame(badId, logger).ok);
    GameBuildOptions noLibs = a;
    noLibs.androidPlayerDir = tmp / "nothing";
    r = BuildGame(noLibs, logger);
    CHECK(!r.ok && r.error.find("build-player.sh") != std::string::npos);
  }
  CHECK(DefaultApplicationId("My First Project") == "com.ilmeee.my_first_project");
  CHECK(DefaultApplicationId("3D Racer!") == "com.ilmeee.g3d_racer");
  CHECK(DefaultApplicationId("ミク") == "com.ilmeee.game");

  // ---- 5. names ----------------------------------------------------------
  CHECK(SafeGameName("My First Project") == "My_First_Project");
  CHECK(SafeGameName("  ../../etc/passwd") == "etcpasswd");
  CHECK(SafeGameName("Ilmeee: VN #1!") == "Ilmeee_VN_1");
  CHECK(SafeGameName("ミク") == "Game");

  // Data assets referenced by script values ship with their ScriptableObject
  // class, following asset -> asset references (including a cycle).
  {
    const auto project = tmp / "Asset Project";
    fs::create_directories(project / "scenes");
    std::string error;
    CHECK(CreateScriptFiles(project / "assets/scripts", "Holder", error));
    Write(project / "assets/scripts/Stats.hpp",
          "#pragma once\n#include <core_engine/core/Component.hpp>\n"
          "class Stats : public ScriptableObject {\n"
          "  ILMEEE_SCRIPTABLE_OBJECT(Stats)\npublic:\n  AssetRef<Stats> next;\n"
          "  void DescribeProperties(ScriptProperties &p) override { p.Field(\"Next\", next); }\n};\n");
    Write(project / "assets/scripts/Stats.cpp", "#include \"Stats.hpp\"\n");
    Write(project / "assets/scripts/Unused.hpp",
          "#pragma once\n#include <core_engine/core/Component.hpp>\n"
          "class Unused : public ScriptableObject { ILMEEE_SCRIPTABLE_OBJECT(Unused) };\n");
    Write(project / "assets/scripts/Unused.cpp", "#include \"Unused.hpp\"\n");
    const auto ref = [](const std::string &name, const std::string &path) {
      ScriptValue value;
      value.name = name;
      value.type = ScriptValueType::Asset;
      value.string = path;
      return value;
    };
    fs::create_directories(project / "assets/data");
    CHECK(SaveDataAsset((project / "assets/data/a.ilmeeeasset").string(),
                        {"assets/scripts/Stats.cpp", "Stats", {ref("Next", "assets/data/b.ilmeeeasset")}}));
    CHECK(SaveDataAsset((project / "assets/data/b.ilmeeeasset").string(),
                        {"assets/scripts/Stats.cpp", "Stats", {ref("Next", "assets/data/a.ilmeeeasset")}}));
    CHECK(SaveDataAsset((project / "assets/data/unused.ilmeeeasset").string(),
                        {"assets/scripts/Unused.cpp", "Unused", {}}));
    IlmeeeScene scene;
    scene.entities.push_back(SceneEntity{});
    ScriptValue list;
    list.name = "Pool";
    list.type = ScriptValueType::List;
    list.elementType = ScriptValueType::Asset;
    list.items = {ref("", "assets/data/b.ilmeeeasset"), ref("", "assets/data/missing.ilmeeeasset")};
    scene.entities[0].scripts.push_back({"assets/scripts/Holder.cpp", "Holder", true,
                                         {ref("Stats", "assets/data/a.ilmeeeasset"), list}});
    CHECK(SaveScene((project / "scenes/main.ilmeeescene").string(), scene));
    auto assetOptions = o;
    assetOptions.projectRoot = project;
    assetOptions.outputDir = tmp / "asset-game";
    assetOptions.includeUnusedAssets = false;
    const auto built = BuildGame(assetOptions, logger);
    if (!built.ok) std::fprintf(stderr, "%s\n", built.error.c_str());
    CHECK(built.ok);
    const auto game = assetOptions.outputDir;
    CHECK(fs::exists(game / "assets/data/a.ilmeeeasset"));
    CHECK(fs::exists(game / "assets/data/b.ilmeeeasset"));
    CHECK(!fs::exists(game / "assets/data/unused.ilmeeeasset"));
    DataAssetFile shipped;
    CHECK(LoadDataAsset((game / "assets/data/a.ilmeeeasset").string(), shipped));
    CHECK(shipped.values.size() == 1 && shipped.values[0].string == "assets/data/b.ilmeeeasset");
    std::ifstream manifestFile(game / "native-scripts.json");
    const auto modules = nlohmann::json::parse(manifestFile);
    std::set<std::string> classes;
    for (const auto &module : modules) classes.insert(module["className"].get<std::string>());
    CHECK(classes == std::set<std::string>({"Holder", "Stats"}));
  }

  // Prefabs referenced by PrefabRef (Asset) or string fields ship with what
  // their objects use, including prefab -> prefab cycles; unused ones don't.
  {
    const auto project = tmp / "Prefab Project";
    fs::create_directories(project / "scenes");
    std::string error;
    CHECK(CreateScriptFiles(project / "assets/scripts", "Spawner", error));
    CHECK(CreateScriptFiles(project / "assets/scripts", "Bullet", error));
    Write(project / "assets/textures/bullet.png", "png");
    const auto field = [](const std::string &name, ScriptValueType type,
                          const std::string &path) {
      ScriptValue value;
      value.name = name;
      value.type = type;
      value.string = path;
      return value;
    };
    IlmeeeScene bullet;
    bullet.entities.push_back(SceneEntity{});
    bullet.entities[0].name = "Bullet";
    bullet.entities[0].surfaceTextures.push_back({0, "assets/textures/bullet.png"});
    bullet.entities[0].scripts.push_back(
        {"assets/scripts/Bullet.cpp", "Bullet", true,
         {field("Impact", ScriptValueType::Asset, "assets/prefabs/Spark.ilmeeeprefab")}});
    IlmeeeScene spark;
    spark.entities.push_back(SceneEntity{});
    spark.entities[0].name = "Spark";
    spark.entities[0].scripts.push_back(
        {"assets/scripts/Bullet.cpp", "Bullet", true,
         {field("Impact", ScriptValueType::Asset, "assets/prefabs/Bullet.ilmeeeprefab")}});
    fs::create_directories(project / "assets/prefabs");
    CHECK(SavePrefab((project / "assets/prefabs/Bullet.ilmeeeprefab").string(), bullet));
    CHECK(SavePrefab((project / "assets/prefabs/Spark.ilmeeeprefab").string(), spark));
    CHECK(SavePrefab((project / "assets/prefabs/Unused.ilmeeeprefab").string(), spark));
    CHECK(SavePrefab((project / "assets/prefabs/ByName.ilmeeeprefab").string(), spark));
    IlmeeeScene scene;
    scene.entities.push_back(SceneEntity{});
    scene.entities[0].scripts.push_back(
        {"assets/scripts/Spawner.cpp", "Spawner", true,
         {field("Bullet", ScriptValueType::Asset, "assets/prefabs/Bullet.ilmeeeprefab"),
          field("Name", ScriptValueType::String, "assets/prefabs/ByName.ilmeeeprefab"),
          field("Gone", ScriptValueType::Asset, "assets/prefabs/Missing.ilmeeeprefab")}});
    CHECK(SaveScene((project / "scenes/main.ilmeeescene").string(), scene));
    auto prefabOptions = o;
    prefabOptions.projectRoot = project;
    prefabOptions.outputDir = tmp / "prefab-game";
    prefabOptions.includeUnusedAssets = false;
    const auto built = BuildGame(prefabOptions, logger);
    if (!built.ok) std::fprintf(stderr, "%s\n", built.error.c_str());
    CHECK(built.ok);
    CHECK(built.missingReferences >= 1); // Missing.ilmeeeprefab
    const auto game = prefabOptions.outputDir;
    CHECK(fs::exists(game / "assets/prefabs/Bullet.ilmeeeprefab"));
    CHECK(fs::exists(game / "assets/prefabs/Spark.ilmeeeprefab"));
    CHECK(fs::exists(game / "assets/prefabs/ByName.ilmeeeprefab"));
    CHECK(!fs::exists(game / "assets/prefabs/Unused.ilmeeeprefab"));
    CHECK(fs::exists(game / "assets/textures/bullet.png"));
    IlmeeeScene shipped;
    CHECK(LoadPrefab((game / "assets/prefabs/Bullet.ilmeeeprefab").string(), shipped));
    CHECK(shipped.entities.size() == 1 &&
          shipped.entities[0].scripts[0].values[0].string ==
              "assets/prefabs/Spark.ilmeeeprefab");
    std::ifstream manifestFile(game / "native-scripts.json");
    const auto modules = nlohmann::json::parse(manifestFile);
    std::set<std::string> classes;
    for (const auto &module : modules) classes.insert(module["className"].get<std::string>());
    CHECK(classes == std::set<std::string>({"Bullet", "Spawner"}));
  }

  // Expression presets, and clips only a script names, ship with the game.
  {
    const auto project = tmp / "Character Project";
    fs::create_directories(project / "scenes");
    std::string error;
    CHECK(CreateScriptFiles(project / "assets/scripts", "Scared", error));
    Write(project / "assets/scripts/Scared.cpp",
          "#include \"Scared.hpp\"\nvoid Scared::Start() {\n"
          "  auto c = gameObject.As<CharacterGameObject>();\n"
          "  c.PlayAnimation(\"walk\");\n"
          "  c.CrossFade(\"assets/motions/fall.vmd\", 0.5f, false);\n}\n"
          "void Scared::Update(float) {}\n"
          "void Scared::DescribeProperties(ScriptProperties &) {}\n");
    Write(project / "assets/animations/walk.ilmeeeanim", "clip");
    Write(project / "assets/animations/notes.txt", "no clip");
    Write(project / "assets/motions/fall.vmd", "clip");
    Write(project / "assets/motions/field.vmd", "clip");
    Write(project / "assets/motions/unused.vmd", "clip");
    Write(project / "assets/expressions/girl.ilmeeeexpressions", "{}");
    Write(project / "assets/expressions/unused.ilmeeeexpressions", "{}");
    ScriptValue clip;
    clip.name = "Clip";
    clip.type = ScriptValueType::String;
    clip.string = "assets/motions/field.vmd";
    IlmeeeScene scene;
    scene.entities.push_back(SceneEntity{});
    scene.entities[0].face.expressions = "assets/expressions/girl.ilmeeeexpressions";
    scene.entities[0].face.weights = {{"smile", 0.5f}};
    scene.entities[0].scripts.push_back({"assets/scripts/Scared.cpp", "Scared", true, {clip}});
    CHECK(SaveScene((project / "scenes/main.ilmeeescene").string(), scene));
    auto characterOptions = o;
    characterOptions.projectRoot = project;
    characterOptions.outputDir = tmp / "character-game";
    characterOptions.includeUnusedAssets = false;
    const auto built = BuildGame(characterOptions, logger);
    if (!built.ok) std::fprintf(stderr, "%s\n", built.error.c_str());
    CHECK(built.ok && built.missingReferences == 0);
    const auto game = characterOptions.outputDir;
    CHECK(fs::exists(game / "assets/animations/walk.ilmeeeanim"));
    CHECK(!fs::exists(game / "assets/animations/notes.txt"));
    CHECK(fs::exists(game / "assets/motions/fall.vmd"));
    CHECK(fs::exists(game / "assets/motions/field.vmd"));
    CHECK(!fs::exists(game / "assets/motions/unused.vmd"));
    CHECK(fs::exists(game / "assets/expressions/girl.ilmeeeexpressions"));
    CHECK(!fs::exists(game / "assets/expressions/unused.ilmeeeexpressions"));
    IlmeeeScene shipped;
    CHECK(LoadScene((game / "scenes/main.ilmeeescene").string(), shipped));
    CHECK(shipped.entities[0].face == scene.entities[0].face);
  }

  // Native bindings ship as modules; the player needs no project compiler.
  {
    const auto scripted = tmp / "Script Project";
    fs::create_directories(scripted / "scenes");
    std::string error;
    CHECK(CreateScriptFiles(scripted / "assets/scripts", "ShipComponent", error));
    IlmeeeScene scene;
    scene.entities.push_back(SceneEntity{});
    // A script attached directly to a Canvas Button is also shipped.
    scene.entities[0].objectId = 42;
    scene.entities[0].kind = PrimitiveKind::UiButton;
    scene.entities[0].scripts.push_back({"assets/scripts/ShipComponent.cpp", "ShipComponent", true, {}});
    CHECK(SaveScene((scripted / "scenes/main.ilmeeescene").string(), scene));
    auto scriptOptions = o;
    scriptOptions.projectRoot = scripted;
    scriptOptions.outputDir = tmp / "script-game";
    scriptOptions.includeUnusedAssets = false;
    const auto built = BuildGame(scriptOptions, logger);
    if (!built.ok) std::fprintf(stderr, "%s\n", built.error.c_str());
    CHECK(built.ok);
    CHECK(fs::exists(scriptOptions.outputDir / "native-scripts.json"));
    std::ifstream manifestFile(scriptOptions.outputDir / "native-scripts.json");
    const auto modules = nlohmann::json::parse(manifestFile);
    CHECK(modules.size() == 1);
    const auto library = scriptOptions.outputDir / modules[0]["library"].get<std::string>();
    CHECK(fs::exists(library));
    NativeScripts runtime;
    CHECK(runtime.Load({"assets/scripts/ShipComponent.cpp", "ShipComponent", "", library, true}, error));
    CHECK(runtime.Ready("assets/scripts/ShipComponent.cpp"));
    IlmeeeScene reloaded;
    CHECK(LoadScene((scriptOptions.outputDir / "scenes/main.ilmeeescene").string(), reloaded));
    CHECK(reloaded.entities[0].objectId == 42 && reloaded.entities[0].scripts.size() == 1);
    // Android exports cannot pretend an old player supports project modules.
    const auto androidPlayer = tmp / "android-script-player";
    Write(androidPlayer / "jniLibs/arm64-v8a/libmain.so", "elf");
    Write(androidPlayer / "jniLibs/arm64-v8a/libSDL3.so", "elf");
    Write(androidPlayer / "sdl-java/org/libsdl/app/SDLActivity.java", "class");
    RuntimeMetadata(androidPlayer, "arm64-v8a");
    const auto androidTemplate = tmp / "android-script-template";
    Write(androidTemplate / "app/build.gradle", "@ABIS@");
    Write(androidTemplate / "app/src/main/res/values/strings.xml", "@APP_NAME@");
    auto androidOptions = scriptOptions;
    androidOptions.target = BuildTarget::Android;
    androidOptions.outputDir = tmp / "android-script-game";
    androidOptions.androidPlayerDir = androidPlayer;
    androidOptions.androidTemplateDir = androidTemplate;
    androidOptions.gradleCommand.clear();
    auto androidBuilt = BuildGame(androidOptions, logger);
    CHECK(!androidBuilt.ok && androidBuilt.error.find("build-player.sh") != std::string::npos);
    CHECK(!fs::exists(tmp / "android-script-game.building"));
    if (const char *player = std::getenv("ILMEEE_TEST_ANDROID_PLAYER")) {
      androidOptions.androidPlayerDir = player;
      androidBuilt = BuildGame(androidOptions, logger);
      if (!androidBuilt.ok) std::fprintf(stderr, "%s\n", androidBuilt.error.c_str());
      CHECK(androidBuilt.ok);
      const auto game = androidOptions.outputDir / "app/src/main/assets/game";
      std::ifstream androidManifest(game / "native-scripts.json");
      const auto androidModules = nlohmann::json::parse(androidManifest);
      CHECK(androidModules.size() == 1);
      CHECK(androidModules[0].at("androidNativeLibrary").get<bool>());
      const auto name = androidModules[0].at("library").get<std::string>();
      CHECK(fs::path(name).filename() == name && name.starts_with("libilmeee_script_"));
      CHECK(!fs::exists(game / name));
      const auto lib = androidOptions.outputDir / "app/src/main/jniLibs/arm64-v8a" / name;
      CHECK(fs::exists(lib));
      unsigned char elf[20]{};
      std::ifstream(lib, std::ios::binary).read(reinterpret_cast<char *>(elf), sizeof elf);
      CHECK(elf[4] == 2 && elf[18] == 183 && elf[19] == 0);
      CHECK(fs::exists(androidOptions.outputDir / "app/src/main/jniLibs/arm64-v8a/libc++_shared.so"));
      std::ifstream index(game / "ilmeee_files.txt");
      const std::string indexText{std::istreambuf_iterator<char>(index), {}};
      CHECK(indexText.find("native-scripts.json") != std::string::npos);
      CHECK(indexText.find(name) == std::string::npos);
      IlmeeeScene androidScene;
      CHECK(LoadScene((game / "scenes/main.ilmeeescene").string(), androidScene));
      CHECK(androidScene.entities[0].scripts[0].source == "assets/scripts/ShipComponent.cpp");
      // A stale SDK is rejected before compilation and cannot replace the APK.
      fs::copy_file(fs::path(player) / "script-toolchain-arm64-v8a.json",
                    androidPlayer / "script-toolchain-arm64-v8a.json");
      fs::create_directories(androidPlayer / "script-sdk");
      fs::copy(fs::path(player) / "script-sdk/arm64-v8a",
               androidPlayer / "script-sdk/arm64-v8a", fs::copy_options::recursive);
      Write(androidPlayer / "script-sdk/arm64-v8a/core_engine/core/Component.hpp",
            "outdated player SDK");
      auto stalePlayer = androidOptions;
      stalePlayer.androidPlayerDir = androidPlayer;
      const auto stale = BuildGame(stalePlayer, logger);
      CHECK(!stale.ok && stale.error.find("outdated") != std::string::npos);
      CHECK(fs::exists(lib));
      Write(scripted / "assets/scripts/ShipComponent.cpp", "this is invalid C++");
      CHECK(!BuildGame(androidOptions, logger).ok);
      CHECK(fs::exists(lib)); // a failed NDK compile preserves the previous build
    }
    // Failed recompiles preserve the previous runnable output.
    Write(scripted / "assets/scripts/ShipComponent.cpp", "this is invalid C++");
    CHECK(!BuildGame(scriptOptions, logger).ok);
    CHECK(fs::exists(library));
  }
  // Gather an external controller and its nested clip dependencies, keeping
  // exported references relative and preserving the original source asset.
  {
    const auto p = tmp / "Controller Project";
    const auto externalController = outside / "controller/hero.ilmeeecontroller";
    AnimationClip clip; BoneTransform pose; pose.translation.y = 0.1f;
    SetBoneKey(clip, "センター", {0, pose}); std::string error;
    CHECK(SaveAnimationClip((p / "assets/idle.ilmeeeanim").string(), clip, error));
    CHECK(SaveAnimationClip((outside / "motions/walk.ilmeeeanim").string(), clip, error));
    AnimationController controller;
    controller.idle = (p / "assets/idle.ilmeeeanim").string(); controller.walk = "../motions/walk.ilmeeeanim";
    CHECK(SaveAnimationController(externalController.string(), controller, error));
    IlmeeeScene s; s.entities = {Model("Character", "")};
    s.entities[0].animation.enabled = true; s.entities[0].animation.controller = externalController.string();
    fs::create_directories(p / "scenes");
    CHECK(SaveScene((p / "scenes/main.ilmeeescene").string(), s));
    auto options = o; options.projectRoot = p;
    const auto result = BuildGame(options, logger); CHECK(result.ok);
    IlmeeeScene exported;
    CHECK(LoadScene((result.outputDir / "scenes/main.ilmeeescene").string(), exported));
    if (!exported.entities.empty()) {
      const auto path = result.outputDir / exported.entities[0].animation.controller;
      CHECK(!fs::path(exported.entities[0].animation.controller).is_absolute());
      CHECK(LoadAnimationController(path.string(), controller, error));
      CHECK(!fs::path(controller.idle).is_absolute() && !fs::path(controller.walk).is_absolute());
      std::array<AnimationClip, 3> clips;
      CHECK(LoadControllerClips(path.string(), controller, clips, error));
      CHECK(clips[0].tracks.size() == 1 && clips[1].tracks.size() == 1);
    }
    AnimationController source;
    CHECK(LoadAnimationController(externalController.string(), source, error));
    CHECK(source.walk == "../motions/walk.ilmeeeanim");
  }
  // Several scenes, a start scene that is not main, and a cinematic whose
  // files only it uses.
  {
    const fs::path p = tmp / "Scenes Game";
    CHECK(SaveScene((fs::create_directories(p / "scenes"), p / "scenes/main.ilmeeescene").string(),
                    DefaultScene()));
    CHECK(SaveScene((p / "scenes/menu.ilmeeescene").string(), DefaultScene()));
    CHECK(WriteProjectStartScene(p, "scenes/menu.ilmeeescene"));
    Write(p / "assets/audio/theme.ogg", "ogg");
    Write(outside / "wave.ilmeeeanim", "animation");
    Cinematic intro;
    intro.scene = "scenes/menu.ilmeeescene";
    intro.nextScene = "main";
    intro.audio.push_back({0.0f, "assets/audio/theme.ogg", 1.0f});
    intro.animations.push_back({0.0f, {1, "Hero"}, (outside / "wave.ilmeeeanim").string(), true, 1.0f});
    CHECK(SaveCinematic(p / "cinematics/intro.ilmeeecinematic", intro));
    Write(p / "cinematics/broken.ilmeeecinematic", "{");
    GameBuildOptions options;
    options.target = BuildTarget::Linux;
    options.projectRoot = p;
    options.playerExecutable = player;
    options.engineShaderDir = shaders;
    const auto result = BuildGame(options, logger);
    CHECK(result.ok);
    CHECK(result.missingReferences == 0);
    CHECK(fs::exists(result.outputDir / "scenes/main.ilmeeescene"));
    CHECK(fs::exists(result.outputDir / "scenes/menu.ilmeeescene"));
    std::ifstream in(result.outputDir / "game.json");
    CHECK(nlohmann::json::parse(in)["startScene"] == "scenes/menu.ilmeeescene");
    Cinematic built;
    CHECK(LoadCinematic(result.outputDir / "cinematics/intro.ilmeeecinematic", built));
    CHECK(built.audio.size() == 1 && fs::exists(result.outputDir / built.audio[0].clip));
    CHECK(built.animations.size() == 1 &&
          fs::path(built.animations[0].clip).is_relative() &&
          fs::exists(result.outputDir / built.animations[0].clip));
    CHECK(built.nextScene == "main");
    CHECK(!fs::exists(result.outputDir / "cinematics/broken.ilmeeecinematic"));
  }
  fs::remove_all(tmp);
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
