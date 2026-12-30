// Windows > VR Preview: play the project in a headset, or in the Monado
// simulator when there is none. The game runs as its own program
// (IlmeeePlayer --vr), so the editor's Vulkan device is never touched.

#include "../../../include/ui/FlowLayout.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include "../../../include/ui/SvgIconManager.hpp"

using namespace ImGui;
using ilmeee::XR::XrSimulator;

void MainWindow::PlayInVr(bool build) {
  if (gameBuildRunning || GameRunning() || vrLaunchPending)
    return;
  showXrPanel = true;
  gameBuildTarget = ilmeee::kDesktopTarget; // no headset APK yet
#ifdef __linux__
  if (vrUseSimulator && !StartXrSimulator())
    return;
#endif
  if (build)
    StartGameBuild(true, /*vr=*/true);
  else
    LaunchBuiltGame(/*vr=*/true);
}

bool MainWindow::StartXrSimulator() {
  std::string error;
  if (xrSimulator.Start(vrKeyboardMouse, error))
    return true;
  xrLog.push_back(error);
  PushBuildLog("[VR] " + error);
  projectHandler.ShowNotification("VR Simulator", error,
                                  ImVec4(1.0f, 0.3f, 0.3f, 1.0f));
  return false;
}

void MainWindow::UpdateXr() {
  std::vector<std::string> lines;
  xrSimulator.Poll(lines);
  for (std::string &line : lines)
    if (!line.empty())
      xrLog.push_back(std::move(line));
  if (xrLog.size() > 1000)
    xrLog.erase(xrLog.begin(), xrLog.begin() + (std::ptrdiff_t)(xrLog.size() - 800));

  if (!vrLaunchPending)
    return;
  if (xrSimulator.Ready()) {
    vrLaunchPending = false;
    LaunchBuiltGame(/*vr=*/true);
  } else if (xrSimulator.GetState() == XrSimulator::State::Stopped) {
    vrLaunchPending = false;
    PushBuildLog("[VR] The simulator did not start; see Windows > VR Preview.");
  }
}

void MainWindow::RenderXrPanel() {
  using namespace ilmeee::ui;
  if (!Begin(LC_EYE " VR Preview###VR Preview", &showXrPanel)) {
    End();
    return;
  }
  const bool hasProject = !projectHandler.projectPath.empty();
  const bool busy = gameBuildRunning || vrLaunchPending;

  BeginDisabled(busy || GameRunning() || !hasProject);
  if (Button(LC_ROCKET " Build and Play in VR"))
    PlayInVr(true);
  FlowNext(ButtonWidth(LC_PLAY " Play Last Build"));
  if (Button(LC_PLAY " Play Last Build"))
    PlayInVr(false);
  EndDisabled();
  if (GameRunning() && lastGameVr) {
    FlowNext(ButtonWidth(LC_SQUARE " Stop Game"));
    if (Button(LC_SQUARE " Stop Game"))
      gameProc->Terminate();
  }
  if (!hasProject)
    TextDisabled("Open a project to play it");

#ifdef __linux__
  const XrSimulator::State state = xrSimulator.GetState();
  const bool stopped = state == XrSimulator::State::Stopped;
  SeparatorText("Simulator");
  Checkbox("Use the simulator (no headset needed)", &vrUseSimulator);
  if (IsItemHovered())
    SetTooltip("On: play in Monado's simulated headset.\nOff: use the "
               "system's OpenXR runtime (a real headset, e.g. through "
               "SteamVR, WiVRn or ALVR).");
  BeginDisabled(!stopped);
  Checkbox("Keyboard and mouse control", &vrKeyboardMouse);
  EndDisabled();
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    SetTooltip("On: move the head and two controllers yourself.\nOff: the "
               "head moves slowly by itself, without controllers.\nStop the "
               "simulator to change this.");

  if (stopped) {
    if (Button(LC_PLAY " Start Simulator"))
      StartXrSimulator();
  } else if (state != XrSimulator::State::External) {
    if (Button(LC_SQUARE " Stop Simulator"))
      xrSimulator.Stop();
  }
  const char *text = "Stopped";
  ImVec4 color(0.6f, 0.6f, 0.6f, 1.0f);
  if (state == XrSimulator::State::Starting) {
    text = "Starting...";
    color = ImVec4(0.9f, 0.8f, 0.3f, 1.0f);
  } else if (state == XrSimulator::State::Running) {
    text = "Running";
    color = ImVec4(0.3f, 0.9f, 0.4f, 1.0f);
  } else if (state == XrSimulator::State::External) {
    text = "Using the Monado that is already running";
    color = ImVec4(0.3f, 0.9f, 0.4f, 1.0f);
  }
  if (state != XrSimulator::State::External)
    FlowNext(CalcTextSize(text).x);
  AlignTextToFramePadding();
  TextColored(color, "%s", text);

  if (CollapsingHeader("Controls", ImGuiTreeNodeFlags_DefaultOpen)) {
    TextWrapped("Click Monado's debug window (\"Monado! ...\") first: it reads "
                "the keyboard and mouse.");
    if (BeginTable("##xrkeys", 2, ImGuiTableFlags_SizingFixedFit)) {
      const char *rows[][2] = {
          {"Move the head", "W A S D, Q E (down/up)"},
          {"Look around", "Hold right click, or arrow keys"},
          {"Walk", "Ctrl + T F G H (left stick)"},
          {"Turn", "F H (right stick)"},
          {"Interact (E)", "Left click (right trigger)"},
          {"Jump (Space)", "Middle click (right squeeze)"},
          {"Pause", "N (menu)"},
          {"Reset the pose", "R"},
      };
      for (const auto &row : rows) {
        TableNextColumn();
        TextUnformatted(row[0]);
        TableNextColumn();
        TextDisabled("%s", row[1]);
      }
      EndTable();
    }
  }

  if (CollapsingHeader("Simulator log")) {
    if (Button("Copy")) {
      std::string all;
      for (const std::string &line : xrLog)
        all += line + "\n";
      SetClipboardText(all.c_str());
    }
    BeginChild("##xrlog", ImVec2(0, 220), true,
               ImGuiWindowFlags_HorizontalScrollbar);
    for (const std::string &line : xrLog)
      TextUnformatted(line.c_str());
    if (GetScrollY() >= GetScrollMaxY() - 5.0f)
      SetScrollHereY(1.0f);
    EndChild();
  }
#else
  TextWrapped("The game uses the system's active OpenXR runtime. Without a "
              "headset, install the Meta XR Simulator, open it and switch it "
              "on (slider in its top left corner), then play.");
#endif
  End();
}
