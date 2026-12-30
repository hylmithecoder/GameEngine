// Build menu and the Console's Build tab: turn the open project into a
// runnable game (ilmeee::BuildGame) and start it.

#include "../../../include/core_engine/AnsiText.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"
#include "../../../include/ui/FlowLayout.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include "../../../include/ui/SvgIconManager.hpp"
#include "../../../include/core_engine/Process.hpp"
#include <algorithm>
#include <cstring>
#include <cerrno>

using namespace ImGui;
namespace fs = std::filesystem;

namespace {

// scripts/bundle-deps.sh: next to the repo when running from build/bin, or
// under share/ when the engine is installed.
fs::path FindBundleScript() {
  const fs::path exe = ilmeee::ExecutableDir();
  for (const fs::path &candidate :
       {exe / ".." / ".." / "scripts" / "bundle-deps.sh",
        exe / ".." / "share" / "ilmeeeengine" / "scripts" / "bundle-deps.sh"}) {
    std::error_code ec;
    if (fs::is_regular_file(candidate, ec))
      return fs::weakly_canonical(candidate, ec);
  }
  return {};
}

// A folder of the engine checkout (build/bin/..) or of an installed engine
// (share/ilmeeeengine/), whichever exists.
fs::path FindEngineDir(const fs::path &rel) {
  const fs::path exe = ilmeee::ExecutableDir();
  for (const fs::path &candidate :
       {exe / ".." / ".." / rel, exe / ".." / "share" / "ilmeeeengine" / rel}) {
    std::error_code ec;
    if (fs::exists(candidate, ec))
      return fs::weakly_canonical(candidate, ec);
  }
  return {};
}

// Where BuildGame puts this project's game by default.
fs::path DefaultBuildDir(const std::string &project,
                         ilmeee::BuildTarget target) {
  const std::string safe =
      ilmeee::SafeGameName(fs::path(project).filename().string());
  return fs::path(project) / "build" / ilmeee::BuildTargetFolder(target) /
         safe;
}

fs::path DefaultLauncher(const std::string &project,
                         ilmeee::BuildTarget target) {
  const std::string safe =
      ilmeee::SafeGameName(fs::path(project).filename().string());
  return DefaultBuildDir(project, target) /
         (target == ilmeee::BuildTarget::Android   ? safe + ".apk"
          : target == ilmeee::BuildTarget::Windows ? safe + ".exe"
          : target == ilmeee::BuildTarget::MacOS   ? safe + ".app"
                                                   : safe);
}

// Installs the APK on the connected device, starts it with live stats on
// (debug.ilmeee.stats) and prints every log line of the game's process,
// device info and battery/thermal state (ILMEEE_* lines, read by
// DeviceMonitor) until the game exits; then any crash report.
const char *kAndroidRunScript = R"sh(
apk="$1"; app="$2"; activity="$3"
ADB=adb
command -v adb >/dev/null 2>&1 || ADB="${ANDROID_HOME:-$HOME/Android/Sdk}/platform-tools/adb"
# Several phones attached: adb needs a serial (ANDROID_SERIAL wins).
if [ -z "$ANDROID_SERIAL" ]; then
  serials="$("$ADB" devices | awk 'NR > 1 && $2 == "device" {print $1}')"
  if [ "$(printf '%s\n' "$serials" | grep -c .)" -gt 1 ]; then
    export ANDROID_SERIAL="$(printf '%s\n' "$serials" | head -n 1)"
    echo "Several devices attached; using $ANDROID_SERIAL (set ANDROID_SERIAL to choose)."
  fi
fi
if [ "$("$ADB" get-state 2>/dev/null)" != "device" ]; then
  echo "No Android device found. Connect a phone with USB debugging enabled (check: adb devices)."
  exit 1
fi
prop() { "$ADB" shell getprop "$1" | tr -d '\r"\\'; }
soc="$(prop ro.soc.model)"; [ -n "$soc" ] || soc="$(prop ro.board.platform)"
echo "ILMEEE_DEVICE_INFO {\"manufacturer\":\"$(prop ro.product.manufacturer)\",\"model\":\"$(prop ro.product.model)\",\"android\":\"$(prop ro.build.version.release)\",\"sdk\":\"$(prop ro.build.version.sdk)\",\"soc\":\"$soc\",\"abi\":\"$(prop ro.product.cpu.abi)\",\"screen\":\"$("$ADB" shell wm size | tr -d '\r' | sed -n 's/.*: //p' | tail -n 1)\"}"
echo "Installing $(basename "$apk") on $(prop ro.product.model) ..."
"$ADB" install -r "$apk" || exit 1
"$ADB" logcat -c
"$ADB" shell setprop debug.ilmeee.stats 1
"$ADB" shell am force-stop "$app"
"$ADB" shell am start -n "$app/$activity" || exit 1
pid=""
for _ in $(seq 50); do
  pid="$("$ADB" shell pidof "$app" | tr -d '\r')"
  [ -n "$pid" ] && break
  sleep 0.1
done
if [ -z "$pid" ]; then
  echo "Could not find the game process; showing its tagged log only."
  exec "$ADB" logcat -v brief -s Ilmeee:V SDL:V SDL/APP:V AndroidRuntime:E DEBUG:E
fi
echo "Game process $pid: streaming its whole log (Info and above)."
"$ADB" logcat -v brief --pid="$pid" '*:I' Ilmeee:V SDL:V SDL/APP:V &
logcat=$!
trap 'kill $logcat 2>/dev/null' EXIT
trap 'exit 0' TERM INT
# Gone only after a few misses in a row: right after the fork pidof can
# briefly miss the process while it gets its name.
misses=0
while [ $misses -lt 3 ]; do
  case " $("$ADB" shell pidof "$app" 2>/dev/null | tr -d '\r') " in
    *" $pid "*) misses=0 ;;
    *) misses=$((misses + 1)); sleep 1; continue ;;
  esac
  "$ADB" shell 'dumpsys battery; dumpsys thermalservice 2>/dev/null | grep -m1 "Thermal Status"' | tr -d '\r' | awk -F': ' 'BEGIN {thermal=-1}
    /^  level:/ {level=$2} /^  temperature:/ {temp=$2} /^  AC powered:/ {ac=$2}
    /^  USB powered:/ {usb=$2} /Thermal Status/ {thermal=$2}
    END { printf "ILMEEE_BATTERY {\"level\":%d,\"tempC\":%.1f,\"charging\":%s,\"thermal\":%d}\n",
          level, temp / 10, (ac == "true" || usb == "true") ? "true" : "false", thermal }'
  sleep 2
done
kill $logcat 2>/dev/null
echo "Game process $pid ended."
"$ADB" logcat -d -v brief -s AndroidRuntime:E DEBUG:E libc:F
)sh";

// A file:// URL for SDL_OpenURL (file manager on Linux and Windows).
std::string FileUrl(const fs::path &dir) {
  std::string path = fs::absolute(dir).generic_string();
  std::string url = "file://";
  if (!path.empty() && path[0] != '/')
    url += '/'; // C:/... -> file:///C:/...
  for (char c : path) {
    if (c == ' ')
      url += "%20";
    else if (c == '#')
      url += "%23";
    else
      url += c;
  }
  return url;
}

} // namespace

void MainWindow::PushBuildLog(const std::string &rawLine) {
  const std::string line = ilmeee::StripAnsi(rawLine);
  {
    std::lock_guard<std::mutex> lock(gameBuildLogMutex);
    gameBuildLog.push_back(line);
    if (gameBuildLog.size() > 5000)
      gameBuildLog.erase(gameBuildLog.begin(), gameBuildLog.begin() + 1000);
    gameBuildScrollToEnd = true;
  }
  ::Log("[Build] " + line);
}

void MainWindow::HandleGameOutput(const std::string &rawLine) {
  const std::string line = ilmeee::StripAnsi(rawLine);
  if (deviceMonitor.Feed(line, GetTime()))
    return;
  PushBuildLog("[GAME] " + line);
  // logcat -v brief: "E/Tag ( pid): message".
  const char *level = "[INFO]";
  if (line.size() > 2 && line[1] == '/') {
    if (line[0] == 'E' || line[0] == 'F')
      level = "[ERROR]";
    else if (line[0] == 'W')
      level = "[WARNING]";
  }
  PushMessage(std::string(level) + " [GAME] " + line);
}

void MainWindow::StartGameBuild(bool runWhenDone, bool vr) {
  if (gameBuildRunning)
    return;
  showConsole = true;
  focusBuildTab = true;

  const std::string project = projectHandler.projectPath;
  if (project.empty()) {
    PushBuildLog("Open a project before building.");
    return;
  }
  if (!builder.IsStopped()) {
    PushBuildLog("Stop the game in the editor before building.");
    return;
  }

  // The build reads the project's scenes from disk: save the open one first,
  // so the game is what the editor shows.
  Save3DScene();

  if (gameBuildThread.joinable())
    gameBuildThread.join();
  {
    std::lock_guard<std::mutex> lock(gameBuildLogMutex);
    gameBuildLog.clear();
  }

  ilmeee::GameBuildOptions options;
  options.target = gameBuildTarget;
  options.projectRoot = project;
  options.includeUnusedAssets = gameBuildIncludeUnused;
  options.androidMaxVideoHeight = gameBuildAndroidVideoHeight;
  if (gameBuildTarget == ilmeee::BuildTarget::Android) {
    options.androidPlayerDir = FindEngineDir("build-android");
    options.androidTemplateDir = FindEngineDir(fs::path("android") / "template");
    if (options.androidPlayerDir.empty())
      PushBuildLog("Android player not built yet: run "
                   "scripts/android/build-player.sh in the engine folder.");
  }
  options.playerExecutable = ilmeee::SiblingExecutable("IlmeeePlayer");
  // The very shaders this editor renders with.
  options.engineShaderDir = fs::absolute("assets/shaders/vulkan");
  if (gameBuildPortable) {
    options.bundleScript = FindBundleScript();
    if (options.bundleScript.empty())
      PushBuildLog("bundle-deps.sh not found; building for this machine "
                   "only.");
  }

  gameBuildRunAfter = runWhenDone;
  gameBuildRunVr = vr;
  gameBuildFinished = false;
  gameBuildRunning = true;
  gameBuildThread = std::thread([this, options] {
    ilmeee::GameBuildResult result = ilmeee::BuildGame(
        options, [this](const std::string &line) { PushBuildLog(line); });
    gameBuildResult = std::move(result);
    gameBuildRunning = false;
    gameBuildFinished = true; // published last: the UI reads the result now
  });
}

void MainWindow::LaunchBuiltGame(bool vr) {
  showConsole = true;
  focusBuildTab = true;
  if (lastGameLauncher.empty() && !projectHandler.projectPath.empty()) {
    lastGameTarget = gameBuildTarget;
    lastGameLauncher = DefaultLauncher(projectHandler.projectPath,
                                       gameBuildTarget);
    lastGameApplicationId = ilmeee::DefaultApplicationId(
        fs::path(projectHandler.projectPath).filename().string());
  }
  std::error_code ec;
  if (lastGameLauncher.empty() || !fs::exists(lastGameLauncher, ec)) {
    PushBuildLog("There is no build to run yet.");
    return;
  }
  if (GameRunning()) {
    PushBuildLog("The game is already running.");
    return;
  }
  if (vr && xrSimulator.GetState() ==
                ilmeee::XR::XrSimulator::State::Starting) {
    vrLaunchPending = true; // UpdateXr() comes back here
    return;
  }
  const bool android = lastGameTarget == ilmeee::BuildTarget::Android;
  lastGameVr = vr && !android;
#ifdef _WIN32
  deviceMonitor.Reset(android ? "Android" : "Windows");
#elif defined(__APPLE__)
  deviceMonitor.Reset(android ? "Android" : "macOS");
#else
  deviceMonitor.Reset(android ? "Android" : "Linux");
#endif
  showDeviceMonitor = true;

  ilmeee::ProcessOptions o;
  if (android) {
    o.program = "bash";
    o.args = {"-c", kAndroidRunScript, "ilmeee-android-run",
              lastGameLauncher.string(), lastGameApplicationId,
              ilmeee::kAndroidActivity};
  } else if (lastGameLauncher.extension() == ".app") {
    // Run the bundle's binary directly so its output reaches the log.
    o.program = (lastGameLauncher / "Contents" / "MacOS" /
                 lastGameLauncher.stem())
                    .string();
  } else {
    o.program = lastGameLauncher.string();
  }
  // Desktop games read it; on the phone the run script sets a property.
  o.env = {{"ILMEEE_STATS", "1"}};
  if (lastGameVr) {
    o.args.push_back("--vr");
    if (vrUseSimulator)
      for (const auto &variable : xrSimulator.GameEnvironment())
        o.env.push_back(variable);
  }
  auto proc = std::make_shared<ilmeee::Process>();
  std::string error;
  if (!proc->Start(o, error)) {
    PushBuildLog("Could not start " + lastGameLauncher.string() + ": " + error);
    return;
  }
  auto out = std::make_shared<GameOutput>();
  std::thread([proc, out] {
    std::string pending;
    char buffer[4096];
    long n;
    auto push = [&](std::string line) {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      std::lock_guard<std::mutex> lock(out->mutex);
      out->lines.push_back(std::move(line));
    };
    while ((n = proc->Read(buffer, sizeof buffer)) > 0) {
      pending.append(buffer, (size_t)n);
      size_t newline;
      while ((newline = pending.find('\n')) != std::string::npos) {
        push(pending.substr(0, newline));
        pending.erase(0, newline + 1);
      }
      if (pending.size() > 16384) {
        push(pending.substr(0, 16384));
        pending.clear();
      }
    }
    if (!pending.empty())
      push(pending);
    out->eof = true;
  }).detach();
  gameProc = proc;
  gameOutput = out;
  PushBuildLog("Started " + lastGameLauncher.filename().string() + " (pid " +
               std::to_string(proc->Pid()) + ")");
}

void MainWindow::PollGameBuild() {
  if (gameBuildFinished.exchange(false)) {
    if (gameBuildThread.joinable())
      gameBuildThread.join();
    if (gameBuildResult.ok) {
      lastGameLauncher = gameBuildResult.launcher;
      lastGameTarget = gameBuildTarget;
      lastGameApplicationId = gameBuildResult.applicationId;
      projectHandler.ShowNotification("Build Complete",
                                      gameBuildResult.outputDir.string(),
                                      ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
      if (gameBuildRunAfter)
        LaunchBuiltGame(gameBuildRunVr);
    } else {
      projectHandler.ShowNotification("Build Failed", gameBuildResult.error,
                                      ImVec4(1.0f, 0.3f, 0.3f, 1.0f));
    }
  }


  if (gameOutput) {
    std::vector<std::string> lines;
    {
      std::lock_guard<std::mutex> lock(gameOutput->mutex);
      lines.swap(gameOutput->lines);
    }
    for (const auto &line : lines)
      HandleGameOutput(line);
  }

  // Report the exit only after the last output line, so the log reads in order.
  if (gameProc && (!gameOutput || gameOutput->eof)) {
    int code = 0;
    if (gameProc->TryWait(code)) {
      PushBuildLog("Game exited with code " + std::to_string(code));
      gameProc.reset();
      gameOutput.reset();
      deviceMonitor.SetEnded();
    }
  }
}

void MainWindow::RenderBuildMenu() {
  if (!BeginMenu("Build"))
    return;
  const std::string &project = projectHandler.projectPath;
  const bool busy = gameBuildRunning;
  const bool hasProject = !project.empty();
  std::error_code ec;
  const fs::path launcher =
      !lastGameLauncher.empty() && lastGameTarget == gameBuildTarget
          ? lastGameLauncher
          : (hasProject ? DefaultLauncher(project, gameBuildTarget)
                        : fs::path());
  const bool hasBuild = !launcher.empty() && fs::exists(launcher, ec);

  if (MenuItem(LC_HAMMER " Build Game", "Ctrl+B", false, !busy && hasProject))
    StartGameBuild(false);
  if (MenuItem(LC_ROCKET " Build and Run", "Ctrl+Shift+B", false, !busy && hasProject))
    StartGameBuild(true);
  if (MenuItem(LC_PLAY " Run Last Build", nullptr, false,
               !busy && hasBuild && !GameRunning()))
    LaunchBuiltGame();
  if (MenuItem(LC_EYE " Build and Play in VR", nullptr, false,
               !busy && hasProject && !GameRunning() && !vrLaunchPending))
    PlayInVr(true);
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    SetTooltip("Runs the desktop game in a VR headset, or in a simulated one "
               "(Windows > VR Preview).");
  Separator();
  const std::string desktopItem =
      std::string(LC_MONITOR " Target: ") + ilmeee::BuildTargetName(ilmeee::kDesktopTarget);
  if (MenuItem(desktopItem.c_str(), nullptr,
               gameBuildTarget == ilmeee::kDesktopTarget, !busy))
    gameBuildTarget = ilmeee::kDesktopTarget;
  if (MenuItem(LC_SMARTPHONE " Target: Android (APK)", nullptr,
               gameBuildTarget == ilmeee::BuildTarget::Android, !busy))
    gameBuildTarget = ilmeee::BuildTarget::Android;
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    SetTooltip("Builds an APK; Run installs it on a USB-connected phone "
               "(USB debugging on) and shows its log here.");
  Separator();
  const bool canBundle = !FindBundleScript().empty() &&
                         gameBuildTarget == ilmeee::BuildTarget::Linux;
  MenuItem(LC_PACKAGE " Portable (bundle libraries)", nullptr, &gameBuildPortable,
           canBundle && !busy);
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    SetTooltip(canBundle ? "Copy the libraries the game needs into it, so the "
                           "folder runs on other Linux machines too."
                         : "scripts/bundle-deps.sh was not found.");
  MenuItem(LC_PACKAGE_PLUS " Include unused assets", nullptr, &gameBuildIncludeUnused, !busy);
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    SetTooltip("Off: the game gets only the files its scenes use (models with "
               "their textures, images, audio, video).\nOn: the whole "
               "assets/ folder, e.g. for files a script loads by name.");
  const fs::path folder =
      hasProject ? DefaultBuildDir(project, gameBuildTarget) : fs::path();
  if (MenuItem(LC_FOLDER_OPEN " Open Build Folder", nullptr, false,
               hasProject && fs::exists(folder, ec))) {
    if (!SDL_OpenURL(FileUrl(folder).c_str()))
      PushBuildLog("Could not open " + folder.string() + ": " + SDL_GetError());
  }
  if (!hasProject)
    TextDisabled("Open a project to build it");
  ImGui::EndMenu();
}

void MainWindow::RenderBuildTab() {
  using namespace ilmeee::ui;
  const bool busy = gameBuildRunning;
  const bool hasProject = !projectHandler.projectPath.empty();

  BeginDisabled(busy || !hasProject);
  if (Button(LC_HAMMER " Build"))
    StartGameBuild(false);
  FlowNext(ButtonWidth(LC_ROCKET " Build and Run"));
  if (Button(LC_ROCKET " Build and Run"))
    StartGameBuild(true);
  EndDisabled();
  FlowNext(ButtonWidth(LC_PLAY " Run"));
  BeginDisabled(busy || GameRunning());
  if (Button(LC_PLAY " Run"))
    LaunchBuiltGame();
  EndDisabled();
  if (GameRunning() && lastGameTarget == ilmeee::BuildTarget::Android) {
    FlowNext(ButtonWidth(LC_SQUARE " Stop Log"));
    if (Button(LC_SQUARE " Stop Log"))
      gameProc->Terminate(); // the app keeps running on the phone
  }
  FlowNext(110);
  BeginDisabled(busy);
  // 0 = this OS (desktop), 1 = Android.
  int target = gameBuildTarget == ilmeee::BuildTarget::Android ? 1 : 0;
  const char *targetLabels[] = {ilmeee::BuildTargetName(ilmeee::kDesktopTarget),
                                "Android"};
  SetNextItemWidth(110);
  if (Combo("##target", &target, targetLabels, 2))
    gameBuildTarget = target == 1 ? ilmeee::BuildTarget::Android
                                  : ilmeee::kDesktopTarget;
  EndDisabled();
  if (gameBuildTarget == ilmeee::BuildTarget::Windows ||
      gameBuildTarget == ilmeee::BuildTarget::MacOS) {
    // Always self-contained (DLLs next to the exe / dylibs in the .app).
  } else if (gameBuildTarget == ilmeee::BuildTarget::Linux) {
    FlowNext(CheckboxWidth("Portable"));
    Checkbox("Portable", &gameBuildPortable);
  } else {
    FlowNext(130);
    static const int kHeights[] = {720, 1080, 0};
    static const char *kLabels[] = {"Video 720p", "Video 1080p",
                                    "Video original"};
    int sel = gameBuildAndroidVideoHeight == 1080 ? 1
              : gameBuildAndroidVideoHeight == 0  ? 2
                                                  : 0;
    SetNextItemWidth(130);
    if (Combo("##PhoneVideo", &sel, kLabels, IM_ARRAYSIZE(kLabels)))
      gameBuildAndroidVideoHeight = kHeights[sel];
    if (IsItemHovered())
      SetTooltip("Videos taller than this, or not H.264, are re-encoded to "
                 "H.264 for the APK\n(cached, so only the first build is "
                 "slow). Your project files are not changed.");
  }
  FlowNext(CheckboxWidth("Include unused assets"));
  Checkbox("Include unused assets", &gameBuildIncludeUnused);
  if (IsItemHovered())
    SetTooltip("Off: only the files the scenes use. On: all of assets/.");
  if (busy || GameRunning()) {
    const char *status = busy ? "Building..." : "Game running";
    FlowNext(CalcTextSize(status).x);
    AlignTextToFramePadding();
    TextColored(busy ? ImVec4(0.9f, 0.8f, 0.3f, 1.0f)
                     : ImVec4(0.4f, 0.9f, 0.4f, 1.0f),
                "%s", status);
  }

  // In a very short panel keep a few lines visible; the panel scrolls instead.
  const float logHeight =
      std::max(GetContentRegionAvail().y, GetTextLineHeightWithSpacing() * 4);
  BeginChild("BuildLog", ImVec2(0, logHeight), true);
  PushTextWrapPos(0.0f);
  {
    std::lock_guard<std::mutex> lock(gameBuildLogMutex);
    if (gameBuildLog.empty())
      TextDisabled(gameBuildTarget == ilmeee::BuildTarget::Android
                       ? "Build makes an APK under build/android/; Run "
                         "installs it on a USB-connected phone."
                       : "Build > Build Game turns the open project into a "
                         "runnable game under build/linux/.");
    for (const std::string &line : gameBuildLog) {
      bool bad = line.rfind("Build failed", 0) == 0 ||
                 line.find("  ! ") == 0 || line.rfind("Warning:", 0) == 0;
      if (bad)
        TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s", line.c_str());
      else if (line.find("[ERROR]") != std::string::npos)
        TextColored(ImVec4(0.98f, 0.42f, 0.42f, 1.0f), "%s", line.c_str());
      else if (line.find("[WARNING]") != std::string::npos)
        TextColored(ImVec4(0.98f, 0.78f, 0.32f, 1.0f), "%s", line.c_str());
      else if (line.find("[SUCCESS]") != std::string::npos)
        TextColored(ImVec4(0.45f, 0.88f, 0.60f, 1.0f), "%s", line.c_str());
      else
        TextUnformatted(line.c_str());
    }
    if (gameBuildScrollToEnd) {
      SetScrollHereY(1.0f);
      gameBuildScrollToEnd = false;
    }
  }
  PopTextWrapPos();
  EndChild();
}

void MainWindow::RenderDeviceMonitorWindow() {
  if (!Begin(ICON_UI_DEVICE " Device Monitor###Device Monitor",
             &showDeviceMonitor)) {
    End();
    return;
  }
  const double now = GetTime();
  const ilmeee::DeviceMonitor &monitor = deviceMonitor;
  const auto &samples = monitor.Samples();
  const auto &device = monitor.Device();
  const auto &battery = monitor.Battery();
  const auto text = [](const nlohmann::json &j, const char *key) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null())
      return std::string();
    return it->is_string() ? it->get<std::string>() : it->dump();
  };

  if (monitor.Target().empty()) {
    TextWrapped("Build > Run (or Build and Run) a game to see its live FPS, "
                "frame times and memory here. Android: USB debugging on, "
                "target Android.");
    End();
    return;
  }
  const bool live = monitor.Live(now);
  const ImVec4 state = live                ? ImVec4(0.3f, 0.9f, 0.4f, 1.0f)
                       : monitor.Running() ? ImVec4(0.9f, 0.8f, 0.3f, 1.0f)
                                           : ImVec4(0.6f, 0.6f, 0.6f, 1.0f);
  TextColored(state, "%s",
              live                ? "LIVE"
              : monitor.Running() ? (samples.empty() ? "Waiting for the game..."
                                                     : "No stats (paused or "
                                                       "in background?)")
                                  : "Game ended");
  SameLine();
  TextDisabled("%s", monitor.Target().c_str());

  // Who: phone (from adb) and GPU (from the player).
  std::string who = text(device, "manufacturer") + " " + text(device, "model");
  if (!text(device, "android").empty())
    who += "  |  Android " + text(device, "android") + " (SDK " +
           text(device, "sdk") + ")";
  if (!text(device, "soc").empty())
    who += "  |  " + text(device, "soc");
  if (who.find_first_not_of(' ') != std::string::npos)
    TextWrapped("%s", who.c_str());
  if (!text(device, "gpu").empty())
    TextWrapped("GPU %s  |  Vulkan %s", text(device, "gpu").c_str(),
                text(device, "vulkan").c_str());
  if (!text(device, "width").empty())
    Text("Render %sx%s  |  %s objects%s", text(device, "width").c_str(),
         text(device, "height").c_str(), text(device, "objects").c_str(),
         text(device, "paused") == "true" ? "  |  paused" : "");
  if (!battery.empty()) {
    static const char *kThermal[] = {"none",   "light",     "moderate",
                                     "severe", "critical",  "emergency",
                                     "shutdown"};
    const int thermal = battery.value("thermal", -1);
    const double temp = battery.value("tempC", 0.0);
    TextColored(temp >= 42.0 || thermal >= 2 ? ImVec4(1.0f, 0.5f, 0.3f, 1.0f)
                                             : GetStyleColorVec4(ImGuiCol_Text),
                "Battery %d%%%s  |  %.1f C  |  thermal throttling: %s",
                battery.value("level", 0),
                battery.value("charging", false) ? " (charging)" : "", temp,
                thermal >= 0 && thermal <= 6 ? kThermal[thermal] : "n/a");
  }
  Separator();

  if (samples.empty()) {
    TextDisabled("No frame stats yet. They need a game built by this editor "
                 "version (rebuild the APK / player).");
  } else {
    const ilmeee::DeviceSample &last = samples.back();
    const ImVec4 fpsColor = last.fps >= 55   ? ImVec4(0.3f, 0.9f, 0.4f, 1.0f)
                            : last.fps >= 30 ? ImVec4(0.95f, 0.8f, 0.3f, 1.0f)
                                             : ImVec4(1.0f, 0.4f, 0.3f, 1.0f);
    SetWindowFontScale(2.2f);
    TextColored(fpsColor, "%.1f FPS", last.fps);
    SetWindowFontScale(1.0f);
    Text("Frame %.2f ms (worst %.1f)  |  update %.2f  media %.2f  scene %.2f",
         last.frameMs, last.worstMs, last.updateMs, last.mediaMs,
         last.sceneMs);
    if (last.rssMiB >= 0) {
      SameLine();
      Text(" |  RAM %.0f MiB", last.rssMiB);
    }
    if (last.animationMs >= 0)
      TextWrapped("Update detail (ms): movement %.2f | body physics %.2f | "
                  "scripts %.2f | animation + spring + skinning %.2f",
                  last.movementMs, last.physicsMs, last.scriptsMs, last.animationMs);
    for (double seconds : {10.0, 60.0}) {
      const auto s = monitor.Summary(now, seconds);
      if (s.value("samples", 0) > 0)
        TextDisabled("Last %.0f s: avg %.1f fps, min %.1f fps, avg frame "
                     "%.2f ms, worst frame %.1f ms",
                     seconds, s.value("avgFps", 0.0), s.value("minFps", 0.0),
                     s.value("avgFrameMs", 0.0), s.value("worstFrameMs", 0.0));
    }

    // Last minute at two samples per second.
    const size_t n = std::min<size_t>(samples.size(), 120);
    std::vector<float> fps(n), frame(n), worst(n);
    float maxFps = 60.0f, maxMs = 33.4f;
    for (size_t i = 0; i < n; ++i) {
      const auto &s = samples[samples.size() - n + i];
      fps[i] = (float)s.fps;
      frame[i] = (float)s.frameMs;
      worst[i] = (float)s.worstMs;
      maxFps = std::max(maxFps, fps[i]);
      maxMs = std::max(maxMs, worst[i]);
    }
    PlotLines("##fps", fps.data(), (int)n, 0, "FPS (last minute)", 0.0f,
              maxFps * 1.1f, ImVec2(-1, 80));
    PlotLines("##frame", frame.data(), (int)n, 0, "Frame time ms", 0.0f,
              maxMs * 1.1f, ImVec2(-1, 60));
    PlotHistogram("##worst", worst.data(), (int)n, 0,
                  "Worst frame ms per 0.5 s (spikes = stutter)", 0.0f,
                  maxMs * 1.1f, ImVec2(-1, 60));
  }

  if (CollapsingHeader(LC_SCROLL_TEXT " Game log")) {
    static char filter[128] = "";
    SetNextItemWidth(-1);
    InputTextWithHint("##devfilter", "Filter...", filter, sizeof filter);
    BeginChild("##devlog", ImVec2(0, 220), true,
               ImGuiWindowFlags_HorizontalScrollbar);
    const auto &log = monitor.Log();
    const size_t first = log.size() > 500 ? log.size() - 500 : 0;
    for (size_t i = first; i < log.size(); ++i) {
      const std::string &line = log[i];
      if (filter[0] && line.find(filter) == std::string::npos)
        continue;
      const bool bad = line.size() > 2 && line[1] == '/' &&
                       (line[0] == 'E' || line[0] == 'F');
      const bool warn = line.size() > 2 && line[1] == '/' && line[0] == 'W';
      if (bad || warn)
        TextColored(bad ? ImVec4(1.0f, 0.45f, 0.4f, 1.0f)
                        : ImVec4(1.0f, 0.8f, 0.35f, 1.0f),
                    "%s", line.c_str());
      else
        TextUnformatted(line.c_str());
    }
    if (GetScrollY() >= GetScrollMaxY() - 5.0f)
      SetScrollHereY(1.0f);
    EndChild();
  }
  End();
}
