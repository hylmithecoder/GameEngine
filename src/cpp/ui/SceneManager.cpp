// Several scenes per project: opening, creating and switching them in the
// editor, the start scene of the game, and what the shared scene runtime
// (SceneRuntime.hpp: LoadScene from scripts, cinematics) needs while playing.
#include "../../../include/ui/MainWindow.hpp"
#include "../../../include/core_engine/Debugger.hpp"
#include "../../../include/core_engine/ProjectIdentity.hpp"
#include "../../../include/core_engine/SceneLoader.hpp"

#include <algorithm>

using namespace ImGui;
namespace fs = std::filesystem;

namespace {
constexpr const char *kAskPopup = "Open another scene###SceneAsk";
constexpr const char *kNewPopup = "New Scene###SceneNew";
constexpr ImVec4 kWarn(1.0f, 0.6f, 0.3f, 1.0f);
constexpr ImVec4 kGood(0.3f, 1.0f, 0.3f, 1.0f);

std::string Utf8(const fs::path &path) {
  const std::u8string s = path.generic_u8string();
  return std::string(s.begin(), s.end());
}
fs::path FromUtf8(const std::string &s) {
  return fs::path(std::u8string(s.begin(), s.end()));
}

// A new scene: something to stand on and a camera that sees it.
ilmeee::IlmeeeScene EmptyScene(bool is2D) {
  if (is2D)
    return ilmeee::DefaultScene2D();
  ilmeee::IlmeeeScene scene;
  ilmeee::SceneEntity camera;
  camera.objectId = ilmeee::NewObjectId();
  camera.name = "Main Camera";
  camera.kind = ilmeee::PrimitiveKind::Camera;
  camera.position = glm::vec3(0.0f, 1.6f, 5.0f);
  scene.entities.push_back(std::move(camera));
  ilmeee::SceneEntity ground;
  ground.objectId = ilmeee::NewObjectId();
  ground.name = "Ground";
  ground.kind = ilmeee::PrimitiveKind::Plane;
  ground.scale = glm::vec3(10.0f, 1.0f, 10.0f);
  scene.entities.push_back(std::move(ground));
  return scene;
}
} // namespace

// ---- paths ------------------------------------------------------------------

std::string MainWindow::SceneRelPath(const std::string &absolute) const {
  if (projectHandler.projectPath.empty() || absolute.empty())
    return {};
  std::error_code ec;
  const fs::path rel =
      fs::relative(FromUtf8(absolute), FromUtf8(projectHandler.projectPath), ec);
  return ec || rel.empty() ? absolute : Utf8(rel);
}
std::string MainWindow::CurrentSceneRel() const {
  return SceneRelPath(projectHandler.currentScenePath);
}
std::string MainWindow::SceneFilePath(const std::string &rel) const {
  return (fs::path(projectHandler.projectPath) / FromUtf8(rel)).string();
}

// ---- unsaved changes --------------------------------------------------------

ilmeee::IlmeeeScene MainWindow::CaptureEditedScene() {
  if (!sceneRenderer)
    return {};
  LoadGameUiForProject();
  ilmeee::IlmeeeScene scene =
      ilmeee::CaptureScene(*sceneRenderer, projectHandler.projectPath);
  if (hasGameUiCanvas)
    ilmeee::AppendGameUIToScene(scene, gameUi);
  return scene;
}

// Compared as file contents, so it also sees edits that record no history
// and none is reported after undoing back to the saved state.
bool MainWindow::SceneDirty() {
  return sceneRenderer && !projectHandler.projectPath.empty() &&
         !SceneStructureLocked() &&
         ilmeee::SaveSceneToBytes(CaptureEditedScene()) != savedSceneBytes;
}

void MainWindow::MarkSceneSaved() {
  savedSceneBytes = projectHandler.projectPath.empty()
                        ? std::string()
                        : ilmeee::SaveSceneToBytes(CaptureEditedScene());
}

// ---- opening ----------------------------------------------------------------

void MainWindow::RequestOpenScene(const std::string &rel) {
  if (SceneStructureLocked()) {
    PushMessage("[WARNING] Stop the game before opening another scene");
    projectHandler.ShowNotification("Scenes", "Stop the game first", kWarn);
    return;
  }
  if (rel.empty() || rel == CurrentSceneRel())
    return;
  // Carried out by UpdateSceneManager: the caller is usually in the middle of
  // drawing the scene that goes away.
  pendingScene = rel;
  pendingSceneAsk = pendingSceneGo = false;
}

bool MainWindow::OpenSceneFile(const std::string &rel, std::string &error,
                               ilmeee::SceneLoadReport *report) {
  if (!sceneRenderer || projectHandler.projectPath.empty()) {
    error = "No project is open";
    return false;
  }
  if (SceneStructureLocked()) {
    error = "Stop the game first";
    return false;
  }
  ilmeee::IlmeeeScene scene;
  std::error_code ec;
  // A scene of the room whose file has not reached this computer: it is
  // filled from the room.
  const bool roomOnly = CollabJoined() &&
                        !fs::exists(FromUtf8(SceneFilePath(rel)), ec) && CollabHasScene(rel);
  if (!roomOnly && !ilmeee::LoadScene(SceneFilePath(rel), scene)) {
    error = rel + (fs::exists(FromUtf8(SceneFilePath(rel)), ec)
                       ? " cannot be read (damaged, or made by a newer engine)"
                       : " does not exist");
    return false;
  }
  // Same room, other scene. Both steps run before the next CollabSync, which
  // would otherwise take the old scene's objects for deleted ones.
  const bool joined = CollabJoined();
  if (joined && !CollabLeaveScene(error))
    return false;
  const auto loaded = ShowScene(rel, scene);
  if (report)
    *report = loaded;
  if (joined) {
    collabTakeRoom = roomOnly;
    CollabEnterScene();
  }
  return true;
}

ilmeee::SceneLoadReport MainWindow::ShowScene(const std::string &rel,
                                              const ilmeee::IlmeeeScene &scene) {
  sceneRenderer->ClearMeshes3D();
  projectHandler.currentScene.objects.clear();
  const ilmeee::SceneLoadReport report =
      ilmeee::InstantiateScene(*sceneRenderer, scene, projectHandler.projectPath);
  projectHandler.currentScenePath = SceneFilePath(rel);
  projectHandler.currentSceneName =
      Utf8(fs::path(projectHandler.currentScenePath).stem());
  loadedSceneProject = projectHandler.projectPath;
  gameUiScene.clear(); // the Canvas belongs to the scene
  LoadGameUiForProject();
  objectName[0] = '\0';
  selectedSurface = selectedUiElement = -1;
  renamingMesh = renamingUi = -1;
  if (report.failed > 0)
    PushMessage("[WARNING] " + std::to_string(report.failed) + " object(s) of " + rel +
                " could not be loaded");
  StartEditorSession(); // undo starts over: it must not mix two scenes
  MarkSceneSaved();
  ::Log("Opened scene " + rel, Debug::LogLevel::SUCCESS);
  return report;
}

void MainWindow::UpdateSceneManager() {
  if (pendingScene.empty())
    return;
  if (projectHandler.projectPath.empty() || SceneStructureLocked()) {
    pendingScene.clear();
    pendingSceneAsk = pendingSceneGo = false;
    return;
  }
  if (!pendingSceneGo) {
    if (pendingSceneAsk)
      return; // the dialog is up
    if (!CollabJoined() && SceneDirty()) { // in a room: CollabLeaveScene saves
      pendingSceneAsk = true;
      return;
    }
  }
  const std::string scene = pendingScene;
  pendingScene.clear();
  pendingSceneAsk = pendingSceneGo = false;
  if (std::string error; !OpenSceneFile(scene, error)) {
    PushMessage("[ERROR] " + error);
    projectHandler.ShowNotification("Open Scene", error, kWarn);
  }
}

// ---- creating ---------------------------------------------------------------

bool MainWindow::CreateSceneFile(const std::string &name, bool copy, std::string &rel,
                                 std::string &error) {
  if (projectHandler.projectPath.empty()) {
    error = "Open a project first";
    return false;
  }
  if (!ilmeee::ValidProjectFileName(name, &error))
    return false;
  const std::string path = std::string(ilmeee::kSceneFolder) + "/" + name +
                           ilmeee::kSceneExtension;
  const fs::path file = SceneFilePath(path);
  std::error_code ec;
  if (fs::exists(file, ec)) {
    error = "A scene named '" + name + "' already exists";
    return false;
  }
  if (copy && SceneStructureLocked()) {
    error = "Stop the game before copying the open scene";
    return false;
  }
  const ilmeee::IlmeeeScene scene =
      copy ? CaptureEditedScene()
           : EmptyScene(ilmeee::ReadProjectIs2D(projectHandler.projectPath));
  fs::create_directories(file.parent_path(), ec);
  if (!ilmeee::SaveScene(file.string(), scene)) {
    error = "Could not write " + path;
    return false;
  }
  rel = path;
  projectHandler.rootAsset = projectHandler.BuildAssetTree(projectHandler.projectPath);
  CollabKickFiles();
  PushMessage("[SUCCESS] Created scene " + path);
  return true;
}

bool MainWindow::SetStartScene(const std::string &rel) {
  if (!ilmeee::WriteProjectStartScene(projectHandler.projectPath, rel)) {
    PushMessage("[ERROR] Could not save the start scene");
    return false;
  }
  CollabKickFiles();
  PushMessage("[SUCCESS] The game now starts in " + rel);
  return true;
}

// ---- UI ---------------------------------------------------------------------

void MainWindow::RenderSceneMenuItems() {
  const bool hasProject = !projectHandler.projectPath.empty();
  const bool locked = SceneStructureLocked();
  const std::string current = CurrentSceneRel();
  const std::string start = hasProject
                                ? ilmeee::ReadProjectStartScene(projectHandler.projectPath)
                                : std::string();
  std::vector<std::string> scenes = ilmeee::ListScenes(projectHandler.projectPath);
  const size_t files = scenes.size();
  if (CollabJoined()) // scenes of the room that have no file here (yet)
    for (const auto &shared : CollabScenes())
      if (std::find(scenes.begin(), scenes.end(), shared.path) == scenes.end())
        scenes.push_back(shared.path);
  for (size_t i = 0; i < scenes.size(); ++i) {
    const std::string &scene = scenes[i];
    PushID(scene.c_str());
    std::string label = ilmeee::SceneName(scene);
    if (scene == start)
      label += "   (start)";
    if (i >= files)
      label += "   (only in the room)";
    const std::string people = CollabWhoIsIn(scene);
    if (MenuItem(label.c_str(), people.empty() ? nullptr : people.c_str(),
                 scene == current, !locked))
      RequestOpenScene(scene);
    PopID();
  }
  Separator();
  if (MenuItem(LC_FILE_PLUS " New Scene...", nullptr, false, hasProject && !locked))
    newSceneDialog = true;
  if (MenuItem(LC_PLAY " Set as Start Scene", nullptr, false,
               hasProject && !current.empty() && current != start))
    SetStartScene(current);
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    SetTooltip("The built game, and this project when opened, start in the scene "
               "that is open now");
}

void MainWindow::RenderScenePicker() {
  if (projectHandler.projectPath.empty())
    return;
  const bool playing = SceneStructureLocked();
  // While playing this follows the game from scene to scene.
  const std::string shown = playing ? sceneFlow.Current() : CurrentSceneRel();
  const std::string label = std::string(LC_LAYERS " ") + ilmeee::SceneName(shown) +
                            (playing ? "  (playing)" : "");
  SetNextItemWidth(-1.0f);
  if (BeginCombo("##ScenePicker", label.c_str(), ImGuiComboFlags_HeightLarge)) {
    RenderSceneMenuItems();
    EndCombo();
  }
  if (IsItemHovered())
    SetTooltip("Open another scene of this project, or make a new one.\n"
               "In the game: LoadScene(\"%s\"), a button with action LoadScene:%s,\n"
               "or a cinematic's Next scene.",
               ilmeee::SceneName(shown).c_str(), ilmeee::SceneName(shown).c_str());
}

void MainWindow::RenderSceneDialogs() {
  if (pendingSceneAsk && !pendingSceneGo) {
    if (!IsPopupOpen(kAskPopup))
      OpenPopup(kAskPopup);
    SetNextWindowSize(ImVec2(440, 0), ImGuiCond_Appearing);
    if (BeginPopupModal(kAskPopup, nullptr, ImGuiWindowFlags_NoSavedSettings)) {
      const std::string from = ilmeee::SceneName(CurrentSceneRel());
      const std::string to = ilmeee::SceneName(pendingScene);
      TextWrapped("'%s' has unsaved changes. Save them before opening '%s'?",
                  from.c_str(), to.c_str());
      Spacing();
      if (Button(LC_SAVE " Save and open")) {
        if (Save3DScene()) {
          pendingSceneGo = true;
          CloseCurrentPopup();
        }
      }
      SameLine();
      if (Button(LC_TRASH_2 " Don't save")) {
        pendingSceneGo = true;
        CloseCurrentPopup();
      }
      SameLine();
      if (Button("Cancel") || IsKeyPressed(ImGuiKey_Escape, false)) {
        pendingScene.clear();
        pendingSceneAsk = false;
        CloseCurrentPopup();
      }
      EndPopup();
    }
  }

  if (newSceneDialog) {
    newSceneDialog = false;
    newSceneName[0] = '\0';
    newSceneError.clear();
    newSceneCopy = false;
    if (projectHandler.projectPath.empty())
      projectHandler.ShowNotification("New Scene", "Open a project first", kWarn);
    else
      OpenPopup(kNewPopup);
  }
  SetNextWindowSize(ImVec2(400, 0), ImGuiCond_Appearing);
  if (BeginPopupModal(kNewPopup, nullptr, ImGuiWindowFlags_NoSavedSettings)) {
    if (IsWindowAppearing())
      SetKeyboardFocusHere();
    SetNextItemWidth(-1.0f);
    const bool enter =
        InputTextWithHint("##name", "Name, e.g. level2", newSceneName,
                          sizeof(newSceneName), ImGuiInputTextFlags_EnterReturnsTrue);
    if (RadioButton("Empty (camera and ground)", !newSceneCopy))
      newSceneCopy = false;
    if (RadioButton("Copy of the open scene", newSceneCopy))
      newSceneCopy = true;
    if (!newSceneError.empty())
      TextColored(kWarn, "%s", newSceneError.c_str());
    Spacing();
    if (Button(LC_CHECK " Create") || enter) {
      std::string rel;
      newSceneError.clear();
      if (CreateSceneFile(newSceneName, newSceneCopy, rel, newSceneError)) {
        projectHandler.ShowNotification("Scene Created", rel, kGood);
        RequestOpenScene(rel);
        CloseCurrentPopup();
      }
    }
    SameLine();
    if (Button("Cancel") || IsKeyPressed(ImGuiKey_Escape, false))
      CloseCurrentPopup();
    EndPopup();
  }
}

// ---- Play mode --------------------------------------------------------------

void MainWindow::BeginSceneRuntime() {
  hasCanvasBeforePlay = hasGameUiCanvas;
  playScene = CaptureEditedScene();
  playScenePath = CurrentSceneRel();
  sceneFlow.Reset(playScenePath);
  nativeScriptContext.flow = &sceneFlow;
  nativeScriptContext.cinematic = &cinematicPlayer;
  nativeScriptContext.onSceneSwitched = [this](const std::string &, bool canvas) {
    hasGameUiCanvas = canvas;
    objectName[0] = '\0';
    selectedSurface = selectedUiElement = -1;
    renamingMesh = renamingUi = -1;
  };
  nativeScriptContext.readScene = [this](const std::string &scene,
                                         ilmeee::IlmeeeScene &out) {
    if (playScenePath.empty() || scene != playScenePath)
      return false;
    out = playScene;
    return true;
  };
}

void MainWindow::EndSceneRuntime() {
  ilmeee::StopSceneRuntime(nativeScriptContext);
  hasGameUiCanvas = hasCanvasBeforePlay;
  if (nativeScriptContext.sceneSwitched) {
    objectName[0] = '\0';
    selectedSurface = selectedUiElement = -1;
  }
  playScene = {};
  playScenePath.clear();
  playCinematic.clear();
}

bool MainWindow::RunGameUiAction(const std::string &action) {
  if (action.empty() || builder.IsStopped())
    return false;
  if (action == "Interact") { // like the E key (phones)
    gameMovementInput.interact = true;
  } else if (action == "TogglePause") {
    if (builder.IsPaused())
      builder.Resume();
    else
      builder.Pause();
    PushMessage(builder.IsPaused() ? "[INFO] Game paused" : "[INFO] Game resumed");
  } else if (ilmeee::RunSceneAction(nativeScriptContext, action)) {
    if (builder.IsPaused()) // e.g. "Main Menu" in a pause menu
      builder.Resume();
  } else {
    return false;
  }
  return true;
}

void MainWindow::DrawGameOverlay(ImVec2 origin, ImVec2 size) {
  if (!builder.IsStopped() &&
      ilmeee::DrawScreenOverlay(ilmeee::RuntimeOverlay(nativeScriptContext), origin, size))
    cinematicPlayer.RequestSkip();
}
