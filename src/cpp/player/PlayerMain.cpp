// IlmeeePlayer — runs a built game: opens the game folder, loads its start
// scene and shows it through the scene's camera, filling the window.
//
// A built game looks like
//
//   <Game>/
//     <Game> -> bin/<Game>     (this program, renamed)
//     bin/  lib/               (lib/ only when libraries were bundled)
//     game.json                {"name", "version", "startScene", "window": {...}}
//     scenes/  assets/         (project data + engine shaders)
//
// On Android the same folder is packed into the APK (assets/game/) and
// extracted to internal storage on first start; see AndroidAssets.hpp.
//
// Usage: <Game> [--game <dir>] [--vr] [--screenshot <out.png> [--frames N]]
//   --game        game folder (default: the folder holding game.json next to
//                 or one above this binary)
//   --screenshot  render N frames (default 5), write the last one as PNG and
//                 exit — used by the build tests to check what a game shows.
//                 With --vr: both eyes side by side.
//   --vr          show the game in the headset of the active OpenXR runtime
//                 (XR_RUNTIME_JSON picks another one, e.g. Monado's
//                 simulator); the window mirrors the left eye. Without a
//                 headset the game runs on the desktop as usual.

#include "../../../include/core_engine/IlmeeeScene.hpp"
#include "../../../include/core_engine/MovementScript.hpp"
#include "../../../include/core_engine/NativeScriptScene.hpp"
#include "../../../include/core_engine/DialogSystem.hpp"
#include "../../../include/core_engine/GameUI.hpp"
#include "../../../include/core_engine/MediaSystem.hpp"
#include "../../../include/core_engine/SceneLoader.hpp"
#include "../../../include/core_engine/SceneRenderer.hpp"
#include "../../../include/core_engine/SceneRuntime.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"
#include "../../../include/vulkan/VulkanBase.hpp"
#ifdef ILMEEE_HAS_OPENXR
#include "../../../include/core_engine/xr/XrContext.hpp"
#include "../../../include/core_engine/xr/XrMath.hpp"
#endif
#include "../../../vendor/nlohmann/json.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#if defined(__ANDROID__)
#include "AndroidAssets.hpp"
#include <SDL3/SDL_main.h> // turns main() into SDL_main for SDLActivity
#include <sys/system_properties.h>
#endif
#if defined(__linux__)
#include <unistd.h>
#endif
#if defined(_WIN32)
#include "../../../include/core_engine/Platform.hpp"
#include <psapi.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h> // task_info: resident memory for the Device Monitor
#endif

using namespace ImGui;

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

// Live stats for the editor's Device Monitor, on only when the editor runs
// the game: it sets ILMEEE_STATS=1 (desktop) or the debug.ilmeee.stats
// property over adb (Android).
bool LiveStatsRequested() {
#if defined(__ANDROID__)
  char value[PROP_VALUE_MAX] = {};
  return __system_property_get("debug.ilmeee.stats", value) > 0 &&
         value[0] == '1';
#else
  const char *value = std::getenv("ILMEEE_STATS");
  return value && value[0] == '1';
#endif
}

// Resident memory of this process in MiB, -1 when unknown.
double ResidentMiB() {
#if defined(__linux__)
  long pages = 0, resident = 0;
  if (FILE *f = std::fopen("/proc/self/statm", "r")) {
    const int read = std::fscanf(f, "%ld %ld", &pages, &resident);
    std::fclose(f);
    if (read == 2)
      return resident * (double)sysconf(_SC_PAGESIZE) / (1024.0 * 1024.0);
  }
#elif defined(_WIN32)
  // K32*: in kernel32 since Windows 7, no psapi.lib needed.
  PROCESS_MEMORY_COUNTERS pmc{};
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc))
    return pmc.WorkingSetSize / (1024.0 * 1024.0);
#elif defined(__APPLE__)
  mach_task_basic_info_data_t info{};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
  if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
    return info.resident_size / (1024.0 * 1024.0);
#endif
  return -1.0;
}

struct GameManifest {
  std::string name = "Ilmeee Game";
  std::string startScene = "scenes/main.ilmeeescene";
  int width = 1280;
  int height = 720;
  bool fullscreen = false;
};

bool ReadManifest(const fs::path &file, GameManifest &out, std::string &error) {
  std::ifstream in(file);
  if (!in) {
    error = "cannot open " + file.string();
    return false;
  }
  json j = json::parse(in, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    error = file.string() + " is not valid JSON";
    return false;
  }
  out.name = j.value("name", out.name);
  out.startScene = j.value("startScene", out.startScene);
  if (auto w = j.find("window"); w != j.end() && w->is_object()) {
    out.width = w->value("width", out.width);
    out.height = w->value("height", out.height);
    out.fullscreen = w->value("fullscreen", out.fullscreen);
  }
  return true;
}

// The folder with game.json: next to the binary, one up (bin/<Game>), or
// in a macOS bundle's Contents/Resources/game (binary in Contents/MacOS).
fs::path FindGameRoot() {
  fs::path exe = ilmeee::ExecutableDir();
  for (const fs::path &candidate :
       {exe, exe.parent_path(), exe.parent_path() / "Resources" / "game"}) {
    std::error_code ec;
    if (fs::exists(candidate / "game.json", ec))
      return candidate;
  }
  return {};
}

class GamePlayer : public vkhandler::VulkanBase {
public:
  GamePlayer(fs::path root, GameManifest manifest, std::string screenshotPath,
             int screenshotFrames)
      : root_(std::move(root)), manifest_(std::move(manifest)),
        screenshotPath_(std::move(screenshotPath)),
        screenshotFrames_(screenshotFrames) {}

  int ExitCode() const { return exitCode_; }

#ifdef ILMEEE_HAS_OPENXR
  // Before Init(). `xr` is already connected to a runtime and must outlive
  // this object.
  void SetXr(ilmeee::XR::XrContext *xr) {
    xr_ = xr;
    SetVulkanProvider(xr);
  }
#endif

protected:
  void OnInit() override {
    ilmeee::RegisterUserMovementScripts();
    // The player has no UI layout to remember; don't touch the editor's.
    GetIO().IniFilename = nullptr;

    renderer_ = std::make_unique<SceneRenderer>(windowWidth, windowHeight);
    renderer_->SetVulkanContext(ctx.device, ctx.physicalDevice,
                                ctx.graphicsQueue, ctx.commandPool,
                                ctx.descriptorPool);
    // Mid-frame creation/destruction waits for the device itself (video
    // textures, Instantiate/Destroy via RemoveMesh3D), so let CPU and GPU
    // overlap.
    waitIdleEachFrame = false;
    renderer_->SetAsyncSubmit(true);
    liveStats_ = LiveStatsRequested();
    if (liveStats_)
      ReportDeviceInfo();
#ifdef ILMEEE_HAS_OPENXR
    if (xr_) {
      if (xr_->CreateSession(ctx.instance, ctx.physicalDevice, ctx.device,
                             ctx.graphicsQueueFamily))
        ::Log("VR session created (" + std::to_string(xr_->Eye(0).width) + "x" +
                  std::to_string(xr_->Eye(0).height) + " per eye)",
              Debug::LogLevel::SUCCESS);
      else
        ::Log("VR session failed, playing on the desktop: " + xr_->Error(),
              Debug::LogLevel::ERROR);
    }
#endif

    fs::path scenePath = root_ / manifest_.startScene;
    ilmeee::IlmeeeScene scene;
    if (!ilmeee::LoadScene(scenePath.string(), scene)) {
      error_ = "Cannot load scene " + scenePath.string() +
               " (missing, damaged, or made by a newer engine than this "
               "player; rebuild the player)";
      ::Log(error_, Debug::LogLevel::ERROR);
      return;
    }
    ilmeee::SceneLoadReport report =
        ilmeee::InstantiateScene(*renderer_, scene, root_);
    media_.SetProjectRoot(root_);
    native_.log = [](const std::string &line) { SDL_Log("%s", line.c_str()); };
    nativeContext_ = {renderer_.get(), &input_, &media_, native_.log,
                      &gameUi_, &dialog_, &physics_};
    nativeContext_.scripts = &native_;
    nativeContext_.movement = &movement_;
    nativeContext_.projectRoot = root_; // Instantiate paths are game-relative
    nativeContext_.flow = &flow_;
    nativeContext_.cinematic = &cinematic_;
    flow_.Reset(manifest_.startScene);
    // The Canvas is loaded before scripts so their Start() can use it.
    gameUi_ = ilmeee::GameUI{};
    if (!ilmeee::GameUIFromScene(scene, gameUi_)) {
      // Older projects stored the canvas as a separate asset.
      const fs::path uiPath = root_ / "assets/ui/main.json";
      std::error_code uiEc;
      if (fs::exists(uiPath, uiEc)) {
        std::string uiError;
        if (!ilmeee::LoadGameUI(uiPath.string(), gameUi_, &uiError))
          ::Log("Game UI: " + uiError, Debug::LogLevel::WARNING);
      }
    }
    dialog_.log = native_.log;
    dialog_.SetProjectRoot(root_);
    dialog_.Start(*renderer_, gameUi_);
    try {
      std::ifstream modulesFile(root_ / "native-scripts.json");
      if (modulesFile) {
        const auto modules = json::parse(modulesFile);
        for (const auto &entry : modules) {
          ilmeee::CompiledScript compiled;
          compiled.ok = true;
          compiled.source = entry.at("source").get<std::string>();
          compiled.className = entry.at("className").get<std::string>();
          const auto library = entry.at("library").get<std::string>();
#ifdef __ANDROID__
          if (!entry.value("androidNativeLibrary", false) ||
              fs::path(library).filename().string() != library ||
              !library.starts_with("libilmeee_script_") ||
              !library.ends_with(".so"))
            throw std::runtime_error("Invalid Android script module; rebuild this game for Android.");
          // dlopen resolves the packaged library in libmain's Android namespace.
          compiled.library = library;
#else
          compiled.library = root_ / library;
#endif
          std::string error;
          if (!native_.Load(compiled, error)) throw std::runtime_error(error);
        }
      }
      for (const auto &mesh : renderer_->meshes3d)
        for (const auto &binding : mesh.scripts)
          if (binding.enabled && !native_.Ready(binding.source))
            throw std::runtime_error("Native script module missing: " + binding.source + "; rebuild this game.");
      native_.SetAssetRoot(root_); // AssetRef paths are game-relative
      // PlayerPrefs / DataPath(): SDL's per-app folder (Android: internal
      // storage; desktop: the OS app-data dir), shared with editor Play.
      if (char *pref = SDL_GetPrefPath("Ilmeee", manifest_.name.c_str())) {
        nativeContext_.dataDir = pref;
        SDL_free(pref);
      }
      ilmeee::ScriptSceneBeginPlay(nativeContext_);
      native_.Start(ilmeee::ScriptSceneHost(nativeContext_), ilmeee::ScriptSceneOwners(*renderer_, &gameUi_));
      ilmeee::StartSceneRuntime(nativeContext_);
    } catch (const std::exception &e) {
      error_ = std::string("Script loading failed: ") + e.what();
      ::Log(error_, Debug::LogLevel::ERROR);
      return;
    }
    ::Log("Loaded " + std::to_string(report.loaded) + " object(s) from " +
              scenePath.string(),
          Debug::LogLevel::SUCCESS);
    if (report.failed > 0)
      ::Log(std::to_string(report.failed) + " object(s) could not be loaded",
            Debug::LogLevel::WARNING);
    if (!renderer_->HasPlayerCamera()) {
      error_ = "This scene has no camera. Add a Camera in the editor.";
      ::Log(error_, Debug::LogLevel::ERROR);
    }

    if (manifest_.fullscreen)
      SDL_SetWindowFullscreen(window, true);
  }

  void OnEvent(const SDL_Event &event) override {
    if (event.type == SDL_EVENT_MOUSE_MOTION && appliedCursor_ == 2)
      lockedLook_ += glm::vec2(event.motion.xrel, event.motion.yrel);
    // Multi-touch: DrawGameUI hands fingers to joysticks/buttons; the rest
    // swipe the camera like right-drag does with a mouse.
    const ImVec2 display = GetIO().DisplaySize;
    switch (event.type) {
    case SDL_EVENT_FINGER_DOWN:
      fingers_[(int64_t)event.tfinger.fingerID] = {
          ImVec2(event.tfinger.x * display.x, event.tfinger.y * display.y)};
      break;
    case SDL_EVENT_FINGER_MOTION: {
      auto it = fingers_.find((int64_t)event.tfinger.fingerID);
      if (it == fingers_.end() || it->second.released) break;
      it->second.pos =
          ImVec2(event.tfinger.x * display.x, event.tfinger.y * display.y);
      if (!it->second.fresh && it->second.element.empty())
        touchLook_ += glm::vec2(event.tfinger.dx * display.x,
                                event.tfinger.dy * display.y);
      break;
    }
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED: {
      auto it = fingers_.find((int64_t)event.tfinger.fingerID);
      if (it != fingers_.end()) {
        if (it->second.fresh)
          it->second.released = true; // let DrawGameUI deliver a quick tap once
        else
          fingers_.erase(it);
      }
      break;
    }
    default:
      break;
    }
  }

  // Frame timing, logged every few seconds (logcat on Android): where a
  // slow frame goes — game logic, the scene pass (CPU record + GPU, since it
  // waits for the GPU) or everything else (UI, present, vsync).
  struct FrameStats {
    using Clock = std::chrono::steady_clock;
    Clock::time_point windowStart = Clock::now();
    int frames = 0;
    double updateMs = 0.0, mediaMs = 0.0, sceneMs = 0.0, worstMs = 0.0;
    double movementMs = 0.0, physicsMs = 0.0, scriptsMs = 0.0, animationMs = 0.0;
    Clock::time_point lastFrame = Clock::now();
  } stats_, live_;
  bool liveStats_ = false;
  bool liveWarm_ = false; // first window measured scene loading, not play

  void AddTiming(double FrameStats::*field, FrameStats::Clock::time_point start) {
    const double ms = std::chrono::duration<double, std::milli>(
                          FrameStats::Clock::now() - start)
                          .count();
    stats_.*field += ms;
    live_.*field += ms;
  }

  // Twice a second, one machine-readable line the editor parses (and keeps
  // out of its Console): ILMEEE_STATS {json}.
  void ReportLiveStats(double frameMs, FrameStats::Clock::time_point now) {
    live_.worstMs = std::max(live_.worstMs, frameMs);
    ++live_.frames;
    const double windowS =
        std::chrono::duration<double>(now - live_.windowStart).count();
    if (windowS < 0.5)
      return;
    if (!liveWarm_) {
      liveWarm_ = true;
      live_ = FrameStats{};
      return;
    }
    const double n = live_.frames;
    char line[512];
    std::snprintf(line, sizeof line,
                  "ILMEEE_STATS {\"fps\":%.2f,\"frameMs\":%.2f,"
                  "\"worstMs\":%.2f,\"updateMs\":%.2f,\"mediaMs\":%.2f,"
                  "\"movementMs\":%.2f,\"physicsMs\":%.2f,"
                  "\"scriptsMs\":%.2f,\"animationMs\":%.2f,"
                  "\"sceneMs\":%.2f,\"rssMiB\":%.1f,\"width\":%u,"
                  "\"height\":%u,\"objects\":%zu,\"paused\":%s}",
                  n / windowS, windowS * 1000.0 / n, live_.worstMs,
                  live_.updateMs / n, live_.mediaMs / n,
                  live_.movementMs / n, live_.physicsMs / n,
                  live_.scriptsMs / n, live_.animationMs / n, live_.sceneMs / n,
                  ResidentMiB(),
                  lastRenderWidth_ > 0 ? (unsigned)lastRenderWidth_
                                       : swapChainExtent.width,
                  lastRenderHeight_ > 0 ? (unsigned)lastRenderHeight_
                                        : swapChainExtent.height,
                  renderer_ ? renderer_->GetMesh3DCount() : size_t{0},
                  paused_ ? "true" : "false");
    SDL_Log("%s", line);
    live_ = FrameStats{};
  }

  void ReportDeviceInfo() {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(ctx.physicalDevice, &props);
    json info = {{"gpu", props.deviceName},
                 {"vulkan", std::to_string(VK_API_VERSION_MAJOR(props.apiVersion)) +
                                "." +
                                std::to_string(VK_API_VERSION_MINOR(props.apiVersion)) +
                                "." +
                                std::to_string(VK_API_VERSION_PATCH(props.apiVersion))},
                 {"driver", props.driverVersion},
                 {"game", manifest_.name}};
    SDL_Log("ILMEEE_GAME_INFO %s", info.dump().c_str());
  }

  void ReportFrameStats() {
    using namespace std::chrono;
    const auto now = FrameStats::Clock::now();
    const double frameMs =
        duration<double, std::milli>(now - stats_.lastFrame).count();
    stats_.lastFrame = now;
    if (liveStats_)
      ReportLiveStats(frameMs, now);
    stats_.worstMs = std::max(stats_.worstMs, frameMs);
    ++stats_.frames;
    const double windowS =
        duration<double>(now - stats_.windowStart).count();
    if (windowS < 5.0)
      return;
    char line[384];
    std::snprintf(line, sizeof line,
                  "[Perf] %.1f fps | per frame: update %.1f ms (media %.1f), "
                  "movement %.1f, physics %.1f, scripts %.1f, animation %.1f, "
                  "scene %.1f ms (drawn %zu, culled %zu, %dx%d), worst frame %.1f ms",
                  stats_.frames / windowS, stats_.updateMs / stats_.frames,
                  stats_.mediaMs / stats_.frames,
                  stats_.movementMs / stats_.frames, stats_.physicsMs / stats_.frames,
                  stats_.scriptsMs / stats_.frames, stats_.animationMs / stats_.frames,
                  stats_.sceneMs / stats_.frames,
                  renderer_ ? renderer_->GetLastDrawnMeshCount() : size_t{0},
                  renderer_ ? renderer_->GetLastCulledMeshCount() : size_t{0},
                  lastRenderWidth_, lastRenderHeight_, stats_.worstMs);
    SDL_Log("%s", line); // straight to logcat / stderr, unbuffered
    stats_ = FrameStats{};
  }

  void OnUpdate(float deltaTime) override {
    const auto updateStart = FrameStats::Clock::now();
#ifdef ILMEEE_HAS_OPENXR
    if (VrActive()) {
      xr_->PollEvents();
      if (xr_->ExitRequested()) {
        ::Log("The VR session ended", Debug::LogLevel::WARNING);
        isRunning = false;
        return;
      }
      vrInput_ = xr_->ReadInput();
      if (vrInput_.menu) paused_ = !paused_;
    }
#endif
    if (IsKeyPressed(ImGuiKey_F11, false)) {
      bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
      SDL_SetWindowFullscreen(window, !fs);
    }
    // Script time scale (API 9): 0 pauses the world, scripts keep running.
    const float gameDt = std::max(0.0f, deltaTime) *
                         std::max(0.0f, nativeContext_.timeScale);
    nativeContext_.unscaledDeltaTime = std::max(0.0f, deltaTime);
    // Input gathered while drawing the previous frame (keyboard + sticks).
    if (renderer_ && !paused_ && error_.empty()) {
      const auto movementStart = FrameStats::Clock::now();
      const ilmeee::MovementInput input =
          ilmeee::RuntimeMovementInput(nativeContext_, input_);
      if (gameDt > 0.0f)
        movement_.Update(*renderer_,
                         dialog_.FreezesPlayer()
                             ? ilmeee::FrozenMovementInput(input)
                             : input,
                         gameDt);
      AddTiming(&FrameStats::movementMs, movementStart);
      const auto physicsStart = FrameStats::Clock::now();
      if (gameDt > 0.0f)
        physics_.Update(*renderer_, gameDt, &movement_);
      AddTiming(&FrameStats::physicsMs, physicsStart);
      // An open dialog goes on during a cinematic; none is started by E.
      dialog_.Update(*renderer_, gameUi_, dialog_.IsTalking() ? input_ : input,
                     deltaTime);
    }
    if (!paused_ && error_.empty()) {
      const auto scriptsStart = FrameStats::Clock::now();
      ilmeee::ScriptSceneDispatchPhysics(nativeContext_, native_);
      native_.Update(gameDt);
      ilmeee::ScriptSceneEndFrame(nativeContext_);
      ilmeee::UpdateSceneRuntime(nativeContext_, gameDt, deltaTime);
      AddTiming(&FrameStats::scriptsMs, scriptsStart);
      const auto animationStart = FrameStats::Clock::now();
      if (renderer_ && gameDt > 0.0f) {
        renderer_->UpdateAnimations(gameDt);
        renderer_->UpdateParticles(gameDt);
      }
      ilmeee::ScriptSceneDispatchAnimations(nativeContext_);
      AddTiming(&FrameStats::animationMs, animationStart);
    }
    ApplyCursor();
    if (nativeContext_.quitRequested) {
      ilmeee::ScriptSceneSavePrefs(nativeContext_);
      isRunning = false; // QuitGame()
    }
    // A game is always playing; sounds and videos start on the first frame.
    const auto mediaStart = FrameStats::Clock::now();
    if (renderer_ && error_.empty())
      media_.Update(*renderer_,
                    paused_ ? ilmeee::MediaSystem::State::Paused
                            : ilmeee::MediaSystem::State::Playing,
                    deltaTime);
    AddTiming(&FrameStats::mediaMs, mediaStart);
    AddTiming(&FrameStats::updateMs, updateStart);
  }

  void OnRender(VkCommandBuffer) override {
    ImGuiViewport *vp = GetMainViewport();
    SetNextWindowPos(vp->Pos);
    SetNextWindowSize(vp->Size);
    PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    Begin("##game", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoBackground);

    bool rendered = false;
    if (renderer_ && error_.empty()) {
      int w = (int)swapChainExtent.width, h = (int)swapChainExtent.height;
#ifdef __ANDROID__
      // Render the 3D scene at 75% resolution on mobile (~56% pixel count) and
      // let the linear sampler upscale into the fullscreen ImGui image, while
      // Game UI stays crisp at native screen resolution.
      if (screenshotPath_.empty() && w > 320 && h > 180) {
        constexpr float kAndroidRenderScale = 0.75f;
        w = std::max(320, ((int)std::lround(w * kAndroidRenderScale)) & ~1);
        h = std::max(180, ((int)std::lround(h * kAndroidRenderScale)) & ~1);
      }
#endif
      if (VrActive()) {
        const auto sceneStart = FrameStats::Clock::now();
        RenderVrFrame(true);
        AddTiming(&FrameStats::sceneMs, sceneStart);
        rendered = hasFrame_;
      } else if (w > 0 && h > 0) {
        renderer_->SetViewportSize(w, h);
        if (!paused_ || !hasFrame_ || w != lastRenderWidth_ ||
            h != lastRenderHeight_) {
          const auto sceneStart = FrameStats::Clock::now();
          hasFrame_ = renderer_->RenderGameView();
          AddTiming(&FrameStats::sceneMs, sceneStart);
          lastRenderWidth_ = w;
          lastRenderHeight_ = h;
        }
        rendered = hasFrame_;
      }
      if (rendered) {
        // V flipped exactly like the editor's viewport.
        ImVec2 uv0(0, 1), uv1(1, 0);
        if (VrActive()) { // an eye is about square: fill the window, crop
          const float crop = (vp->Size.x / std::max(vp->Size.y, 1.0f)) /
                             ((float)lastRenderWidth_ / (float)lastRenderHeight_);
          const float u = crop < 1.0f ? (1.0f - crop) * 0.5f : 0.0f;
          const float v = crop > 1.0f ? (1.0f - 1.0f / crop) * 0.5f : 0.0f;
          uv0 = {u, 1.0f - v};
          uv1 = {1.0f - u, v};
        }
        Image((ImTextureID)(VrActive() ? renderer_->GetXrEyeDescriptorSet(0)
                                       : renderer_->GetViewportDescriptorSet()),
                     vp->Size, uv0, uv1);
        const ImVec2 imagePos = GetItemRectMin();
        const auto texture = [&](const std::string &asset) -> ImTextureID {
          if (asset.empty()) return ImTextureID{};
          return (ImTextureID)renderer_->GetUiTextureDescriptor(
              (root_ / asset).string());
        };
        input_ = paused_ ? ilmeee::MovementInput{}
                         : ilmeee::ReadKeyboardMouseInput();
        if (!paused_ && appliedCursor_ == 2) // locked: every move looks
          input_.lookDelta = lockedLook_;
        lockedLook_ = glm::vec2(0.0f);
        if (!paused_) input_.lookDelta += touchLook_;
        touchLook_ = glm::vec2(0.0f);
        ApplyVrInput();
        // Same flow as the editor's Game tab: sticks mirror the keyboard,
        // a held stick overrides it.
        ilmeee::EchoKeyboardOnJoysticks(*renderer_, input_);
        // SDL's safe area is in window coordinates, while ImGui may use a
        // scaled display. Map it once for drawing and touch hit testing.
        ImVec2 uiOrigin = imagePos, uiSize = vp->Size;
        SDL_Rect safe{};
        int windowW = 0, windowH = 0;
        if (SDL_GetWindowSize(window, &windowW, &windowH) &&
            windowW > 0 && windowH > 0 && SDL_GetWindowSafeArea(window, &safe) &&
            safe.w > 0 && safe.h > 0) {
          const float sx = vp->Size.x / windowW, sy = vp->Size.y / windowH;
          const int left = std::clamp(safe.x, 0, windowW);
          const int top = std::clamp(safe.y, 0, windowH);
          const int right = std::clamp(safe.x + safe.w, left, windowW);
          const int bottom = std::clamp(safe.y + safe.h, top, windowH);
          uiOrigin = {imagePos.x + left * sx, imagePos.y + top * sy};
          uiSize = {(right - left) * sx, (bottom - top) * sy};
        }
        // Full-screen layers (Stretch Full) ignore the safe area so menus,
        // vignette and fades reach the screen edges around a notch.
        const ilmeee::UiRect fullView{imagePos, ImVec2(imagePos.x + vp->Size.x,
                                                       imagePos.y + vp->Size.y)};
        const std::string action =
            ilmeee::DrawGameUI(cinematic_.HidesUi() ? hiddenUi_ : gameUi_,
                               uiOrigin, uiSize, texture, true,
                               paused_, &input_.axes, &fingers_,
                               &input_.uiPressed, &fullView);
        if (action == "TogglePause")
          paused_ = !paused_;
        else if (action == "Interact" && !paused_)
          input_.interact = true;
        else if (ilmeee::RunSceneAction(nativeContext_, action) &&
                 (flow_.Leaving() || cinematic_.IsPlaying()))
          paused_ = false; // e.g. "Main Menu" in the pause menu
        if (ilmeee::DrawScreenOverlay(ilmeee::RuntimeOverlay(nativeContext_),
                                      imagePos, vp->Size))
          cinematic_.RequestSkip();
        if (paused_)
          GetWindowDrawList()->AddText(
              ImVec2(imagePos.x + vp->Size.x * 0.5f - 35,
                     imagePos.y + vp->Size.y * 0.5f),
              IM_COL32(255, 255, 255, 255), "PAUSED");
      }
    }
    if (!error_.empty()) {
      if (VrActive()) RenderVrFrame(false); // keep the headset responsive
      ImVec2 ts = CalcTextSize(error_.c_str());
      SetCursorPos(
          ImVec2((vp->Size.x - ts.x) * 0.5f, (vp->Size.y - ts.y) * 0.5f));
      TextUnformatted(error_.c_str());
    }
    End();
    PopStyleVar(2);

    ReportFrameStats();
    // In VR the headset needs a moment before it shows (and counts) frames.
    if (!screenshotPath_.empty() && (!VrActive() || hasFrame_) &&
        ++frame_ >= screenshotFrames_) {
      exitCode_ = rendered && WriteScreenshot() ? 0 : 1;
      isRunning = false;
    }
  }

  void OnCleanup() override {
    native_.Stop();
    ilmeee::ScriptSceneSavePrefs(nativeContext_);
    if (renderer_)
      media_.Shutdown(*renderer_);
    renderer_.reset();
#ifdef ILMEEE_HAS_OPENXR
    if (xr_) xr_->DestroySession(); // before the device it draws with
#endif
  }

private:
#ifdef ILMEEE_HAS_OPENXR
  ilmeee::XR::XrContext *xr_ = nullptr;
  ilmeee::XR::XrInput vrInput_;
  bool VrActive() const { return xr_ && xr_->HasSession(); }

  // How the followed camera sits in the world decides what the head controls.
  ilmeee::CameraStyle VrCameraStyle() const {
    for (const auto &mesh : renderer_->meshes3d)
      if (mesh.movable && mesh.movementRig.style != ilmeee::CameraStyle::None)
        return mesh.movementRig.style;
    return ilmeee::CameraStyle::None;
  }

  // One headset frame: wait for the runtime's pace, draw both eyes from the
  // game camera plus the head pose, hand them over. Sets hasFrame_.
  void RenderVrFrame(bool draw) {
    if (!xr_->BeginFrame()) {
      SDL_Delay(5); // the headset is not showing us yet; nothing paces the loop
      return;
    }
    glm::mat4 view, proj;
    if (draw && xr_->ShouldRender() &&
        renderer_->ComputePlayerCameraMatrices(1.0f, view, proj)) {
      float nearP = 0.05f, farP = 1000.0f;
      ilmeee::XR::ClipPlanes(proj, nearP, farP);
      const glm::mat4 origin = ilmeee::XR::TrackingOriginView(
          view, VrCameraStyle() == ilmeee::CameraStyle::TopDown);
      bool both = true;
      for (uint32_t i = 0; i < ilmeee::XR::XrContext::kEyes; ++i) {
        if (!xr_->AcquireEye(i)) {
          both = false;
          break;
        }
        const ilmeee::XR::XrEye &eye = xr_->Eye(i);
        const bool drawn = renderer_->RenderXrEye(
            i, glm::inverse(eye.pose) * origin,
            ilmeee::XR::XrContext::Projection(eye.fov, nearP, farP),
            (int)eye.width, (int)eye.height, eye.image);
        xr_->ReleaseEye(i, drawn);
        both = both && drawn;
      }
      if (both) {
        hasFrame_ = true;
        lastRenderWidth_ = (int)xr_->Eye(0).width;
        lastRenderHeight_ = (int)xr_->Eye(0).height;
      }
    }
    xr_->EndFrame(); // every begun frame, drawn or not
  }

  // Controllers on top of keyboard and mouse.
  void ApplyVrInput() {
    if (!VrActive() || paused_) return;
    // The head looks up and down; a tilting camera would fight it.
    input_.look.y = 0.0f;
    input_.lookDelta.y = 0.0f;
    if (!vrInput_.active) return;
    input_.look.x = std::clamp(input_.look.x + vrInput_.turn.x, -1.0f, 1.0f);
    const ilmeee::CameraStyle style = VrCameraStyle();
    input_.stick = style == ilmeee::CameraStyle::FirstPerson ||
                           style == ilmeee::CameraStyle::ThirdPerson
                       ? ilmeee::XR::HeadRelativeStick(vrInput_.move,
                                                       xr_->Eye(0).pose)
                       : vrInput_.move;
    // Scripts read keys by name, so press those as well.
    const auto press = [&](const char *key) {
      for (int slot : ilmeee::InputKeySlots(key)) input_.keys.set((size_t)slot);
    };
    if (vrInput_.jump) {
      input_.jump = true;
      press("Space");
    }
    if (vrInput_.interact) {
      input_.interact = true;
      press("E");
    }
  }
#else
  bool VrActive() const { return false; }
  void RenderVrFrame(bool) {}
  void ApplyVrInput() {}
#endif

  // Script cursor mode (API 9). Desktop only; phones have no cursor.
  int appliedCursor_ = 0;
  glm::vec2 lockedLook_{0.0f};
  void ApplyCursor() {
    const int want = paused_ ? 0 : nativeContext_.cursorMode;
    if (want == appliedCursor_)
      return;
    if (appliedCursor_ == 2)
      SDL_SetWindowRelativeMouseMode(window, false);
    if (appliedCursor_ == 1)
      SDL_ShowCursor();
    if (want == 1)
      SDL_HideCursor();
    if (want == 2)
      SDL_SetWindowRelativeMouseMode(window, true);
    if (want != 2)
      lockedLook_ = glm::vec2(0.0f);
    appliedCursor_ = want;
  }
  bool WriteScreenshot() {
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    if (VrActive()) {
      std::vector<uint8_t> left, right;
      if (!renderer_->ReadbackXrEye(0, left, w, h) ||
          !renderer_->ReadbackXrEye(1, right, w, h))
        return false;
      const size_t eyeRow = (size_t)w * 4;
      for (int y = 0; y < h; ++y)
        for (const auto *eye : {&left, &right})
          rgba.insert(rgba.end(), eye->begin() + (std::ptrdiff_t)(y * eyeRow),
                      eye->begin() + (std::ptrdiff_t)((y + 1) * eyeRow));
      w *= 2;
    } else if (!renderer_->ReadbackViewport(rgba, w, h)) {
      return false;
    }
    // The target is stored bottom-up relative to what the window shows (the
    // display flips V); flip rows so the PNG matches the screen.
    std::vector<uint8_t> flipped(rgba.size());
    const size_t row = (size_t)w * 4;
    for (int y = 0; y < h; ++y)
      std::copy_n(rgba.data() + (size_t)(h - 1 - y) * row, row,
                  flipped.data() + (size_t)y * row);
    bool ok = stbi_write_png(screenshotPath_.c_str(), w, h, 4, flipped.data(),
                             (int)row) != 0;
    ::Log(ok ? "Screenshot written to " + screenshotPath_
             : "Failed to write " + screenshotPath_,
          ok ? Debug::LogLevel::SUCCESS : Debug::LogLevel::ERROR);
    return ok;
  }

  fs::path root_;
  GameManifest manifest_;
  ilmeee::GameUI gameUi_;
  const ilmeee::GameUI hiddenUi_; // drawn instead while a cinematic hides it
  ilmeee::SceneFlow flow_;
  ilmeee::CinematicPlayer cinematic_;
  ilmeee::DialogSystem dialog_;
  bool paused_ = false;
  ilmeee::MovementSystem movement_;
  ilmeee::PhysicsSystem physics_;
  ilmeee::NativeScripts native_;
  ilmeee::NativeScriptSceneContext nativeContext_;
  ilmeee::MediaSystem media_;
  ilmeee::MovementInput input_;
  ilmeee::UiFingers fingers_;
  glm::vec2 touchLook_{0.0f};
  bool hasFrame_ = false;
  int lastRenderWidth_ = 0;
  int lastRenderHeight_ = 0;
  std::unique_ptr<SceneRenderer> renderer_;
  std::string error_;
  std::string screenshotPath_;
  int screenshotFrames_ = 5;
  int frame_ = 0;
  int exitCode_ = 0;
};

} // namespace

int main(int argc, char *argv[]) {
#if defined(__ANDROID__)
  // No command line or game folder next to a binary: the game comes out of
  // the APK, always fullscreen landscape.
  ilmeee::android::RedirectStdioToLogcat();
  std::string androidError;
  fs::path androidRoot = ilmeee::android::PrepareGameFiles(androidError);
  if (androidRoot.empty()) {
    std::fprintf(stderr, "%s\n", androidError.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ilmeee",
                             androidError.c_str(), nullptr);
    return 2;
  }
  SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
  argc = 1; // ignore whatever the activity passed
#endif
  fs::path root;
  std::string screenshot;
  int frames = 5;
  bool vr = false;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--game" && i + 1 < argc)
      root = argv[++i];
    else if (a == "--screenshot" && i + 1 < argc)
      screenshot = argv[++i];
    else if (a == "--frames" && i + 1 < argc)
      frames = std::max(1, std::atoi(argv[++i]));
    else if (a == "--vr")
      vr = true;
  }
#if defined(__ANDROID__)
  root = androidRoot;
#endif
  if (root.empty())
    root = FindGameRoot();
  if (root.empty()) {
    std::fprintf(stderr, "No game.json found next to this program; pass "
                         "--game <folder>\n");
    return 2;
  }
  std::error_code ec;
  root = fs::absolute(root, ec);
  if (!screenshot.empty())
    screenshot = fs::absolute(screenshot, ec).string();

  GameManifest manifest;
  std::string error;
  if (!ReadManifest(root / "game.json", manifest, error)) {
    std::fprintf(stderr, "%s\n", error.c_str());
    return 2;
  }

  // Engine resources (shaders) are looked up relative to the working
  // directory, and the build puts them under <game>/assets/.
  fs::current_path(root, ec);
  if (ec) {
    std::fprintf(stderr, "Cannot enter %s: %s\n", root.string().c_str(),
                 ec.message().c_str());
    return 2;
  }

#if defined(__ANDROID__)
  manifest.fullscreen = true;
#endif
#ifdef ILMEEE_HAS_OPENXR
  ilmeee::XR::XrContext xr; // before the player: it must be destroyed last
#endif
  GamePlayer player(root, manifest, screenshot, frames);
  if (vr) {
#ifdef ILMEEE_HAS_OPENXR
    if (xr.Init(manifest.name))
      player.SetXr(&xr);
    else
      ::Log("No VR headset or OpenXR runtime, playing on the desktop: " +
                xr.Error(),
            Debug::LogLevel::ERROR);
#else
    ::Log("--vr ignored: this player was built without OpenXR",
          Debug::LogLevel::ERROR);
#endif
  }
  if (!player.Init(manifest.name, manifest.width, manifest.height))
    return 1;
  int code = 1;
  try {
    player.Run();
    code = player.ExitCode();
  } catch (const std::exception &e) {
    ::Log(std::string("The game has to close: ") + e.what(),
          Debug::LogLevel::CRASH);
    const char *quiet = std::getenv("ILMEEE_NO_DIALOGS");
    if (!quiet || !*quiet)
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, manifest.name.c_str(),
                               e.what(), nullptr);
  }
  player.Cleanup();
  return code;
}
