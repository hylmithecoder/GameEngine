// Windows > Character: blend shapes, expression presets and clip crossfades
// of the selected character. The same layers scripts drive with
// CharacterGameObject; see core_engine/CharacterAnimation.hpp.
#include "../../../include/core_engine/CharacterAnimation.hpp"
#include "../../../include/core_engine/SceneFlow.hpp"
#include "../../../include/ui/LucideIcons.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include <algorithm>
#include <filesystem>

using namespace ImGui;
namespace fs = std::filesystem;

namespace {
const char *const kEasingLabels[] = {"Linear", "Ease In", "Ease Out", "Ease In Out"};

void Help(const char *text) {
  SameLine();
  TextDisabled("(?)");
  if (IsItemHovered())
    SetTooltip("%s", text);
}

std::vector<std::pair<std::string, float>>
ShownFace(const SceneRenderer::Mesh3D &mesh) {
  std::vector<std::pair<std::string, float>> out;
  for (size_t i = 0; i < mesh.morphs.size(); ++i)
    if (const float w = mesh.face.Weight((int)i); w > 0.001f)
      out.emplace_back(mesh.morphs[i].name, w);
  return out;
}
} // namespace

// ---- preview while the editor is stopped ------------------------------------

void MainWindow::BeginCharacterPreview(size_t mesh, bool fromPanel, bool body) {
  if (!builder.IsStopped() || !sceneRenderer || mesh >= sceneRenderer->meshes3d.size())
    return;
  const uint64_t id = sceneRenderer->meshes3d[mesh].objectId;
  if (characterPreview.target != id) {
    EndCharacterPreview();
    characterPreview.target = id;
  }
  characterPreview.fromPanel = fromPanel;
  characterPreview.body |= body;
}

void MainWindow::EndCharacterPreview() {
  const uint64_t target = characterPreview.target;
  characterPreview = {};
  if (!target || !sceneRenderer || !builder.IsStopped())
    return;
  for (size_t i = 0; i < sceneRenderer->meshes3d.size(); ++i)
    if (sceneRenderer->meshes3d[i].objectId == target)
      sceneRenderer->ResetMeshAnimation(i);
}

void MainWindow::UpdateCharacterPreview(float deltaTime) {
  if (!characterPreview.target)
    return;
  if (!builder.IsStopped() || !sceneRenderer) {
    characterPreview = {}; // Play started everything afresh
    return;
  }
  auto &meshes = sceneRenderer->meshes3d;
  size_t i = 0;
  while (i < meshes.size() && meshes[i].objectId != characterPreview.target)
    ++i;
  if (i == meshes.size()) {
    characterPreview = {};
    return;
  }
  if (characterPreview.fromPanel &&
      (!showCharacter || SelectedMeshIndex() != (int)i)) {
    EndCharacterPreview();
    return;
  }
  // A frame that took long (loading) must not skip a whole crossfade.
  deltaTime = std::min(deltaTime, 0.1f);
  if (characterPreview.body) {
    sceneRenderer->UpdateMeshAnimation(i, deltaTime);
    for (const auto &event : sceneRenderer->finishedAnimations)
      characterPanel.message = "Finished: " + event.clip + " (OnAnimationFinished)";
    sceneRenderer->finishedAnimations.clear();
  } else {
    meshes[i].face.Update(deltaTime);
    sceneRenderer->RefreshMesh3DFace(i);
  }
}

bool MainWindow::SaveCharacterExpressions(size_t mesh, const ilmeee::ExpressionSet &set,
                                          std::string path, std::string &error) {
  if (projectHandler.projectPath.empty() || !sceneRenderer ||
      mesh >= sceneRenderer->meshes3d.size()) {
    error = "No project is open";
    return false;
  }
  const auto &m = sceneRenderer->meshes3d[mesh];
  if (path.empty())
    path = m.faceSettings.expressions;
  if (path.empty()) {
    const auto stem = fs::path(std::u8string(m.path.begin(), m.path.end())).stem().u8string();
    path = std::string(ilmeee::kExpressionFolder) + "/" +
           (stem.empty() ? std::string("character") : std::string(stem.begin(), stem.end())) +
           ilmeee::kExpressionExtension;
  }
  const fs::path relative = fs::path(std::u8string(path.begin(), path.end())).lexically_normal();
  if (relative.is_absolute() || relative.empty() || *relative.begin() == ".." ||
      !ilmeee::IsExpressionPath(path)) {
    error = std::string("The presets file must be a project-relative ") +
            ilmeee::kExpressionExtension;
    return false;
  }
  const auto generic = relative.generic_u8string();
  path.assign(generic.begin(), generic.end());
  const bool assign = m.faceSettings.expressions != path;
  if (assign && SceneStructureLocked()) {
    error = "Stop the game before assigning a presets file";
    return false;
  }
  const auto file = (fs::path(projectHandler.projectPath) / relative).u8string();
  if (!ilmeee::SaveExpressions(std::string(file.begin(), file.end()), set, error))
    return false;
  sceneRenderer->ForgetCharacterAssets();
  if (assign) {
    sceneRenderer->meshes3d[mesh].faceSettings.expressions = path;
    RecordEditorHistory();
  }
  projectHandler.rootAsset = projectHandler.BuildAssetTree(projectHandler.projectPath);
  characterPanel.listedTree = -1;
  CollabKickFiles();
  return true;
}

// ---- window -----------------------------------------------------------------

void MainWindow::RefreshCharacterFileLists() {
  auto &state = characterPanel;
  const int tree = (int)projectHandler.assetTreeVersion;
  if (state.listedProject == projectHandler.projectPath && state.listedTree == tree)
    return;
  state.listedProject = projectHandler.projectPath;
  state.listedTree = tree;
  const fs::path root(projectHandler.projectPath);
  state.clips = ilmeee::ListProjectFiles(root, ilmeee::kAnimationFolder, ".ilmeeeanim");
  for (auto &vmd : ilmeee::ListProjectFiles(root, ilmeee::kAnimationFolder, ".vmd"))
    state.clips.push_back(std::move(vmd));
  state.presetFiles =
      ilmeee::ListProjectFiles(root, ilmeee::kExpressionFolder, ilmeee::kExpressionExtension);
  sceneRenderer->ForgetCharacterAssets(); // one of them may have been edited
}

void MainWindow::RenderCharacterWindow() {
  SetNextWindowSize(ImVec2(400, 640), ImGuiCond_FirstUseEver);
  if (!Begin(LC_SMILE " Character###Character", &showCharacter)) {
    End();
    return;
  }
  const int selected = sceneRenderer ? SelectedMeshIndex() : -1;
  if (selected < 0 || !sceneRenderer->IsCharacter((size_t)selected)) {
    TextWrapped("Select a character (a PMX, glTF or VRM model with bones or blend "
                "shapes) in the Scene or Hierarchy.");
    End();
    return;
  }
  const size_t i = (size_t)selected;
  RefreshCharacterFileLists();
  Text("%s", sceneRenderer->GetMesh3DName(i).c_str());
  if (builder.IsStopped()) {
    const bool previewing =
        characterPreview.target == sceneRenderer->meshes3d[i].objectId;
    BeginDisabled(!previewing);
    if (Button(LC_ROTATE_CCW " End Preview")) {
      EndCharacterPreview();
      characterPanel.message.clear();
    }
    EndDisabled();
    Help("Everything here is a live preview in the viewport. The scene keeps its\n"
         "saved face until you press 'Use as Starting Face'. The preview also ends\n"
         "when you select another object or press Play.");
  } else {
    TextDisabled("Playing: changes last until Stop.");
  }
  if (!characterPanel.message.empty())
    TextWrapped("%s", characterPanel.message.c_str());

  PushID((int)i);
  if (CollapsingHeader(LC_SMILE " Expressions", ImGuiTreeNodeFlags_DefaultOpen))
    RenderCharacterPresets(i);
  if (CollapsingHeader(ICON_UI_ANIMATION " Body Animation", ImGuiTreeNodeFlags_DefaultOpen))
    RenderCharacterBody(i);
  if (CollapsingHeader(LC_SETTINGS_2 " Blend Shapes", ImGuiTreeNodeFlags_DefaultOpen))
    RenderCharacterFace(i);
  PopID();
  End();
}

void MainWindow::RenderCharacterFace(size_t i) {
  auto &mesh = sceneRenderer->meshes3d[i];
  if (mesh.morphs.empty()) {
    TextDisabled("This model has no blend shapes.");
    return;
  }
  if (Button(LC_ROTATE_CCW " Reset Face")) {
    BeginCharacterPreview(i, true);
    mesh.face.Clear(0, ilmeee::FaceEasing::Linear);
  }
  SameLine();
  BeginDisabled(SceneStructureLocked());
  if (Button(LC_SAVE " Use as Starting Face")) {
    auto face = mesh.faceSettings;
    face.weights = ShownFace(mesh);
    mesh.faceSettings = face;
    mesh.face.Reset(mesh.morphs, face); // what is shown is now the saved face
    RecordEditorHistory();
    characterPanel.message = "Starting face set; save the scene to keep it.";
  }
  EndDisabled();
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    SetTooltip("The face the character has in the editor and when the game starts,\n"
               "and the one ClearExpression() returns to. Saved with the scene.");
  SetNextItemWidth(-1);
  InputTextWithHint("##filter", "Filter blend shapes", characterPanel.filter,
                    sizeof characterPanel.filter);
  const std::string filter = characterPanel.filter;
  using ilmeee::MorphPanel;
  for (const auto &[panel, label] :
       {std::pair{MorphPanel::Eyebrow, "Eyebrows"}, std::pair{MorphPanel::Eye, "Eyes"},
        std::pair{MorphPanel::Mouth, "Mouth"}, std::pair{MorphPanel::Other, "Other"}}) {
    std::vector<size_t> shown;
    for (size_t m = 0; m < mesh.morphs.size(); ++m) {
      const auto &morph = mesh.morphs[m];
      if (morph.panel == panel &&
          (filter.empty() || morph.name.find(filter) != std::string::npos ||
           morph.altName.find(filter) != std::string::npos ||
           std::string(ilmeee::MorphHint(morph.name)).find(filter) != std::string::npos))
        shown.push_back(m);
    }
    if (shown.empty())
      continue;
    SeparatorText(label);
    for (const size_t m : shown) {
      const auto &morph = mesh.morphs[m];
      PushID((int)m);
      float weight = mesh.face.Weight((int)m);
      SetNextItemWidth(GetContentRegionAvail().x * 0.45f);
      if (SliderFloat("##weight", &weight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
        BeginCharacterPreview(i, true);
        mesh.face.Blend((int)m, weight, 0, ilmeee::FaceEasing::Linear);
      }
      SameLine();
      TextUnformatted(morph.name.c_str());
      if (IsItemHovered())
        SetTooltip("%s%s%s\nClick to copy the name for a script",
                   morph.name.c_str(), morph.altName.empty() ? "" : "\nEnglish: ",
                   morph.altName.c_str());
      if (IsItemClicked())
        SetClipboardText(morph.name.c_str());
      if (const char *hint = ilmeee::MorphHint(morph.name); *hint) {
        SameLine();
        TextDisabled("%s", hint);
      }
      PopID();
    }
  }
}

void MainWindow::RenderCharacterPresets(size_t i) {
  auto &state = characterPanel;
  auto &mesh = sceneRenderer->meshes3d[i];
  if (mesh.morphs.empty()) {
    TextDisabled("Expressions need a model with blend shapes.");
    return;
  }
  const bool locked = SceneStructureLocked();
  const std::string current = mesh.faceSettings.expressions;
  BeginDisabled(locked);
  SetNextItemWidth(-1);
  if (BeginCombo("##presets", current.empty() ? "Choose a presets file..." : current.c_str())) {
    for (const auto &file : state.presetFiles)
      if (Selectable(file.c_str(), file == current) && file != current) {
        mesh.faceSettings.expressions = file;
        RecordEditorHistory();
      }
    if (!current.empty() && Selectable("None")) {
      mesh.faceSettings.expressions.clear();
      RecordEditorHistory();
    }
    EndCombo();
  }
  EndDisabled();
  if (current.empty()) {
    BeginDisabled(locked);
    if (Button(LC_PLUS " Create Presets for This Model")) {
      std::string error;
      if (SaveCharacterExpressions(i, ilmeee::StarterExpressions(mesh.morphs), "", error))
        state.message = "Created " + mesh.faceSettings.expressions;
      else
        state.message = error;
    }
    EndDisabled();
    Help("Makes assets/expressions/<model>.ilmeeeexpressions. Models with the usual\n"
         "MMD blend shapes start with netral, senang, sedih, marah, takut and kaget.");
    return;
  }

  std::string error;
  const ilmeee::ExpressionSet *loaded = sceneRenderer->GetExpressions(i, error);
  if (!loaded) {
    TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", error.c_str());
    return;
  }
  SetNextItemWidth(110);
  DragFloat("seconds", &state.faceSeconds, 0.01f, 0, 10, "%.2f", ImGuiSliderFlags_AlwaysClamp);
  SameLine();
  SetNextItemWidth(-1);
  Combo("##easing", &state.easing, kEasingLabels, IM_ARRAYSIZE(kEasingLabels));

  ilmeee::ExpressionSet edited = *loaded; // saving below drops `loaded`
  bool save = false;
  for (size_t e = 0; e < edited.expressions.size(); ++e) {
    auto &preset = edited.expressions[e];
    PushID((int)e);
    const bool active = mesh.face.Expression() == preset.name;
    if (active)
      PushStyleColor(ImGuiCol_Button, GetStyleColorVec4(ImGuiCol_Header));
    if (Button(preset.name.c_str(), ImVec2(GetContentRegionAvail().x - 64, 0))) {
      BeginCharacterPreview(i, true);
      if (!sceneRenderer->SetExpression(i, preset.name, state.faceSeconds,
                                        (ilmeee::FaceEasing)state.easing, error))
        state.message = error;
      std::snprintf(state.presetName, sizeof state.presetName, "%s", preset.name.c_str());
    }
    if (active)
      PopStyleColor();
    if (IsItemHovered() && !preset.morphs.empty()) {
      std::string text;
      for (const auto &[morph, weight] : preset.morphs) {
        char line[32];
        std::snprintf(line, sizeof line, "  %.2f\n", weight);
        text += morph + line;
      }
      SetTooltip("%s", text.c_str());
    }
    SameLine();
    if (SmallButton(LC_SAVE)) {
      preset.morphs = ShownFace(mesh);
      save = true;
    }
    if (IsItemHovered())
      SetTooltip("Overwrite with the face shown now");
    SameLine();
    if (SmallButton(LC_TRASH_2)) {
      edited.expressions.erase(edited.expressions.begin() + (long)e);
      PopID();
      save = true;
      break;
    }
    if (IsItemHovered())
      SetTooltip("Delete this preset");
    PopID();
  }
  SetNextItemWidth(GetContentRegionAvail().x - 150);
  InputTextWithHint("##name", "Name, e.g. takut", state.presetName, sizeof state.presetName);
  SameLine();
  BeginDisabled(!state.presetName[0]);
  if (Button(LC_PLUS " Save Face As", ImVec2(-1, 0))) {
    if (auto *existing = edited.Find(state.presetName))
      existing->morphs = ShownFace(mesh);
    else
      edited.expressions.push_back({state.presetName, ShownFace(mesh)});
    save = true;
  }
  EndDisabled();
  if (save) {
    if (SaveCharacterExpressions(i, edited, "", error))
      state.message = "Saved " + current;
    else
      state.message = error;
  }
}

void MainWindow::RenderCharacterBody(size_t i) {
  auto &state = characterPanel;
  auto &mesh = sceneRenderer->meshes3d[i];
  if (mesh.skeleton.empty()) {
    TextDisabled("This model has no bones.");
    return;
  }
  if (std::find(state.clips.begin(), state.clips.end(), state.clip) == state.clips.end())
    state.clip = state.clips.empty() ? std::string() : state.clips.front();
  SetNextItemWidth(-1);
  if (BeginCombo("##clip", state.clip.empty() ? "No clips in assets/animations"
                                              : state.clip.c_str())) {
    for (const auto &clip : state.clips)
      if (Selectable(clip.c_str(), clip == state.clip))
        state.clip = clip;
    EndCombo();
  }
  if (state.clips.empty())
    TextWrapped("Save a clip from the Animation window, or put .vmd files in "
                "assets/animations.");
  Checkbox("Loop", &state.loop);
  SameLine();
  SetNextItemWidth(-1);
  SliderFloat("##fade", &state.fadeSeconds, 0.0f, 3.0f, "CrossFade %.2f s");

  std::string error;
  const auto play = [&](float fade) {
    BeginCharacterPreview(i, true, true);
    state.message.clear();
    if (!sceneRenderer->PlayBodyClip(i, state.clip, state.loop, fade, error))
      state.message = error;
  };
  BeginDisabled(state.clip.empty());
  if (Button(LC_PLAY " Play"))
    play(0);
  SameLine();
  if (Button("CrossFade"))
    play(state.fadeSeconds);
  EndDisabled();
  SameLine();
  BeginDisabled(!mesh.body.Active());
  if (Button(LC_X " Stop"))
    sceneRenderer->StopBodyClip(i, state.fadeSeconds);
  EndDisabled();
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    SetTooltip("Blends back to the object's Animation component");

  const auto status = sceneRenderer->GetBodyStatus(i);
  if (mesh.body.Active() || characterPreview.body || !builder.IsStopped()) {
    Text("%s%s", status.clip.empty() ? "rest pose" : status.clip.c_str(),
         status.clip.empty() || status.playing ? "" : " (finished)");
    if (status.length > 0) {
      char label[48];
      std::snprintf(label, sizeof label, "%.2f / %.2f s", status.time, status.length);
      ProgressBar(status.time / status.length, ImVec2(-1, 0), label);
    }
    if (mesh.body.Blend() < 1.0f)
      ProgressBar(mesh.body.Blend(), ImVec2(-1, 0), "crossfade");
  }
}
