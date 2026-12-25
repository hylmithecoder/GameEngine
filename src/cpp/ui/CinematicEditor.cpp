#include "../../../include/ui/CinematicEditor.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include "../../../include/core_engine/AudioEngine.hpp"
#include "../../../include/core_engine/SceneFlow.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace ImGui;
using namespace ilmeee;
namespace fs = std::filesystem;

namespace {
constexpr const char *kAskPopup = "Unsaved cinematic###CinematicAsk";
constexpr const char *kNewPopup = "New Cinematic###CinematicNew";
constexpr float kSnap = 0.05f; // seconds; Alt drags freely
constexpr size_t kMaxUndo = 128;
constexpr ImVec4 kWarn(1.0f, 0.7f, 0.35f, 1.0f);
constexpr ImU32 kShotColor = IM_COL32(70, 130, 200, 255);
constexpr ImU32 kObjectColor = IM_COL32(230, 180, 70, 255);
constexpr ImU32 kAnimationColor = IM_COL32(120, 180, 90, 255);
constexpr ImU32 kAudioColor = IM_COL32(170, 110, 200, 255);
constexpr ImU32 kSubtitleColor = IM_COL32(90, 170, 170, 255);
constexpr ImU32 kFadeColor = IM_COL32(120, 120, 130, 255);
constexpr ImU32 kEventColor = IM_COL32(210, 110, 90, 255);

fs::path InProject(const std::string &project, const std::string &rel) {
  return fs::path(project) / fs::path(std::u8string(rel.begin(), rel.end()));
}
std::string Name(const std::string &path) {
  return ProjectFileName(path, kCinematicFolder, kCinematicExtension);
}
std::string Stem(const std::string &path) {
  const size_t slash = path.find_last_of('/');
  const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
  const size_t dot = file.find_last_of('.');
  return dot == std::string::npos || dot == 0 ? file : file.substr(0, dot);
}
bool TextField(const char *label, std::string &value, bool lines = false) {
  char buffer[1024];
  std::snprintf(buffer, sizeof buffer, "%s", value.c_str());
  const bool changed =
      lines ? InputTextMultiline(label, buffer, sizeof buffer, ImVec2(-1.0f, 64.0f))
            : InputText(label, buffer, sizeof buffer);
  if (changed) value = buffer;
  return changed;
}
bool Seconds(const char *label, float &value, float min = 0.0f) {
  const bool changed = DragFloat(label, &value, 0.02f, min, 3600.0f, "%.2f s",
                                 ImGuiSliderFlags_AlwaysClamp);
  return changed;
}
bool EaseCombo(const char *label, CinematicEase &ease) {
  int value = (int)ease;
  if (!Combo(label, &value, "Linear\0Smooth\0Ease In\0Ease Out\0Step\0")) return false;
  ease = (CinematicEase)value;
  return true;
}
template <class T> void EraseAt(std::vector<T> &list, int i) {
  if (i >= 0 && i < (int)list.size()) list.erase(list.begin() + i);
}
template <class T> bool Has(const std::vector<T> &list, int i) {
  return i >= 0 && i < (int)list.size();
}
} // namespace

void MainWindow::RenderCinematicWindow() {
  if (!cinematicEditor) cinematicEditor = std::make_unique<CinematicEditor>();
  cinematicEditor->Render(*this);
}
void MainWindow::OpenCinematic(const std::string &path) {
  if (!cinematicEditor) cinematicEditor = std::make_unique<CinematicEditor>();
  showCinematic = true;
  cinematicEditor->Open(path);
}

// ---- file -------------------------------------------------------------------

void CinematicEditor::Open(const std::string &path) {
  focus_ = true;
  if (path == path_) return;
  pending_ = path;
}

void CinematicEditor::CloseFile() {
  path_.clear();
  asset_ = saved_ = committed_ = {};
  undo_.clear();
  redo_.clear();
  sel_ = {};
  time_ = 0.0f;
  playing_ = false;
  changedOnDisk_ = false;
}

void CinematicEditor::Load(MainWindow &app, const std::string &path) {
  Cinematic loaded;
  std::string error;
  const fs::path file = InProject(app.projectHandler.projectPath, path);
  if (!LoadCinematic(file, loaded, &error)) {
    message_ = path + ": " + error;
    app.PushMessage("[ERROR] Cinematic " + message_);
    return;
  }
  CloseFile();
  message_.clear();
  path_ = path;
  asset_ = saved_ = committed_ = std::move(loaded);
  std::error_code ec;
  fileTime_ = fs::last_write_time(file, ec);
}

bool CinematicEditor::Save(MainWindow &app) {
  if (path_.empty()) return false;
  Cinematic sorted = asset_;
  NormalizeCinematic(sorted);
  if (!(sorted == asset_)) { // indices may have moved
    asset_ = std::move(sorted);
    sel_ = {};
  }
  std::string error;
  const fs::path file = InProject(project_, path_);
  if (!SaveCinematic(file, asset_, &error)) {
    message_ = "Not saved: " + error;
    app.PushMessage("[ERROR] Cinematic " + path_ + ": " + error);
    return false;
  }
  saved_ = asset_;
  message_.clear();
  changedOnDisk_ = false;
  std::error_code ec;
  fileTime_ = fs::last_write_time(file, ec);
  app.CollabKickFiles();
  app.PushMessage("[SUCCESS] Saved " + path_);
  return true;
}

void CinematicEditor::Undo() {
  if (undo_.empty()) return;
  redo_.push_back(asset_);
  asset_ = committed_ = undo_.back();
  undo_.pop_back();
}
void CinematicEditor::Redo() {
  if (redo_.empty()) return;
  undo_.push_back(asset_);
  asset_ = committed_ = redo_.back();
  redo_.pop_back();
}

void CinematicEditor::Contain(float end) {
  asset_.duration = std::max(asset_.duration, end);
}

// ---- scene access -----------------------------------------------------------

int CinematicEditor::FindMesh(MainWindow &app, const CinematicObjectRef &ref) const {
  const auto &meshes = app.sceneRenderer->meshes3d;
  if (ref.id)
    for (size_t i = 0; i < meshes.size(); ++i)
      if (meshes[i].objectId == ref.id) return (int)i;
  if (!ref.name.empty())
    for (size_t i = 0; i < meshes.size(); ++i)
      if (meshes[i].displayName == ref.name) return (int)i;
  return -1;
}

// The Scene view's camera as a shot pose.
CinematicPose CinematicEditor::ViewPose(MainWindow &app) const {
  SceneRenderer &r = *app.sceneRenderer;
  const EditorCamera &cam = r.camera3d;
  const glm::vec3 forward = cam.Forward();
  CinematicPose pose;
  const auto game = std::find_if(r.meshes3d.begin(), r.meshes3d.end(),
                                 [](const auto &m) { return m.isCamera; });
  if (cam.ortho && game != r.meshes3d.end() && game->camProjection == 1) {
    // 2D game: field of view stands for the zoom, 50 = as the camera is set.
    pose.position = cam.position - forward * 10.0f;
    pose.target = cam.position;
    const float zoom = cam.orthoSize / std::max(0.01f, game->camOrthoSize);
    pose.fov = std::clamp(
        glm::degrees(2.0f * std::atan(zoom * std::tan(glm::radians(25.0f)))), 5.0f, 150.0f);
    return pose;
  }
  pose.position = cam.Eye();
  pose.fov = cam.fovDeg;
  // Look-at distance: the selected object, so tracking and blending turn
  // around what the shot is about.
  float distance = 5.0f;
  if (const int i = app.SelectedMeshIndex(); i >= 0) {
    glm::vec3 lo, hi;
    const glm::vec3 center = r.GetMesh3DWorldBounds((size_t)i, lo, hi)
                                 ? (lo + hi) * 0.5f
                                 : r.GetMesh3DWorldPosition((size_t)i);
    if (const float d = glm::dot(center - pose.position, forward); d > 0.5f && d < 200.0f)
      distance = d;
  }
  pose.target = pose.position + forward * distance;
  return pose;
}

void CinematicEditor::ShowPose(MainWindow &app, const CinematicPose &pose) const {
  EditorCamera &cam = app.sceneRenderer->camera3d;
  const glm::vec3 to = pose.target - pose.position;
  if (glm::length(to) < 1e-4f) return;
  const glm::vec3 dir = glm::normalize(to);
  if (cam.ortho && app.sceneRenderer->IsContent2D()) {
    cam.position = glm::vec3(pose.target.x, pose.target.y, cam.position.z);
  } else {
    cam.Set3DPose(pose.position, glm::degrees(std::atan2(dir.z, dir.x)),
                  glm::degrees(std::asin(std::clamp(dir.y, -0.999f, 0.999f))));
  }
  app.focusSceneTab = true;
}

void CinematicEditor::AddShot(MainWindow &app) {
  CinematicShot shot;
  shot.name = "Shot " + std::to_string(asset_.shots.size() + 1);
  shot.from = shot.to = ViewPose(app);
  shot.start = time_;
  // Inside another shot: go on where that one ends.
  for (const auto &other : asset_.shots)
    if (shot.start >= other.start && shot.start < other.End() - 1e-3f)
      shot.start = other.End();
  if (shot.start < asset_.duration - 0.5f)
    shot.duration = std::min(shot.duration, asset_.duration - shot.start);
  Contain(shot.End());
  asset_.shots.push_back(shot);
  sel_ = {Track::Shot, (int)asset_.shots.size() - 1, -1};
  time_ = shot.start;
}

void CinematicEditor::AddKey(MainWindow &app, int mesh) {
  if (mesh < 0) return;
  SceneRenderer &r = *app.sceneRenderer;
  const auto &object = r.meshes3d[(size_t)mesh];
  int index = -1;
  for (size_t i = 0; i < asset_.objects.size(); ++i)
    if (FindMesh(app, asset_.objects[i].object) == mesh) index = (int)i;
  if (index < 0) {
    asset_.objects.push_back({{object.objectId, object.displayName}, {}});
    index = (int)asset_.objects.size() - 1;
  }
  CinematicKey key;
  key.time = time_;
  key.value = {r.GetMesh3DPosition((size_t)mesh), r.GetMesh3DRotation((size_t)mesh),
               r.GetMesh3DScale((size_t)mesh)};
  auto &keys = asset_.objects[(size_t)index].keys;
  auto at = std::find_if(keys.begin(), keys.end(),
                         [&](const auto &k) { return k.time >= time_ - 0.01f; });
  if (at != keys.end() && std::fabs(at->time - time_) <= 0.01f)
    at->value = key.value; // a key here already: move it
  else
    at = keys.insert(at, key);
  sel_ = {Track::Object, index, (int)(at - keys.begin())};
}

// A sound or motion dropped on the timeline.
void CinematicEditor::AddClip(MainWindow &app, const std::string &file, float time) {
  const std::string clip = ProjectMediaPath(app.projectHandler.projectPath, file);
  if (IsAudioClipPath(clip)) {
    asset_.audio.push_back({time, clip, 1.0f});
    sel_ = {Track::Audio, (int)asset_.audio.size() - 1, -1};
  } else if (IsAnimationPath(clip)) {
    CinematicAnimation cue;
    cue.time = time;
    cue.clip = clip;
    if (const int i = app.SelectedMeshIndex();
        i >= 0 && !app.sceneRenderer->meshes3d[(size_t)i].skeleton.empty()) {
      const auto &mesh = app.sceneRenderer->meshes3d[(size_t)i];
      cue.object = {mesh.objectId, mesh.displayName};
    }
    asset_.animations.push_back(cue);
    sel_ = {Track::Animation, (int)asset_.animations.size() - 1, -1};
  } else {
    message_ = "Drop a sound or an animation here";
    return;
  }
  message_.clear();
}

// ---- picture ----------------------------------------------------------------

VkDescriptorSet CinematicEditor::RenderPicture(MainWindow &app, const Cinematic &view) {
  SceneRenderer &r = *app.sceneRenderer;
  struct Before {
    size_t mesh;
    glm::vec3 position, rotation, scale;
  };
  std::vector<Before> moved;
  for (const auto &track : view.objects) {
    CinematicTransform value;
    const int i = FindMesh(app, track.object);
    if (i < 0 || !SampleCinematicTrack(track, time_, value)) continue;
    moved.push_back({(size_t)i, r.GetMesh3DPosition((size_t)i),
                     r.GetMesh3DRotation((size_t)i), r.GetMesh3DScale((size_t)i)});
    r.SetMesh3DTransform((size_t)i, value.position, value.rotation, value.scale);
  }
  std::map<int, const CinematicAnimation *> playing; // the latest cue per rig
  for (const auto &cue : view.animations)
    if (cue.time <= time_)
      if (const int i = FindMesh(app, cue.object);
          i >= 0 && !r.meshes3d[(size_t)i].skeleton.empty())
        playing[i] = &cue;
  std::vector<size_t> posed;
  for (const auto &[i, cue] : playing) {
    if (cue->clip.empty()) continue;
    const fs::path file = fs::path(cue->clip).is_absolute() ? fs::path(cue->clip)
                                                            : InProject(project_, cue->clip);
    auto [it, fresh] = clips_.try_emplace(cue->clip);
    if (fresh) {
      std::string error;
      it->second.ok = LoadAnimationClip(file.string(), it->second.clip, error);
      if (!it->second.ok)
        app.PushMessage("[WARNING] Cinematic: " + cue->clip + ": " + error);
    }
    if (!it->second.ok) continue;
    const AnimationClip &clip = it->second.clip;
    if (r.SetMesh3DAnimationPose(
            (size_t)i, clip,
            AnimationTime((time_ - cue->time) * cue->speed, clip.duration, cue->loop), 0.0f))
      posed.push_back((size_t)i);
  }
  const CinematicView camera =
      EvaluateCinematicCamera(view, time_, [&](const CinematicObjectRef &ref, glm::vec3 &at) {
        const int i = FindMesh(app, ref);
        if (i >= 0) at = r.GetMesh3DWorldPosition((size_t)i);
        return i >= 0;
      });
  r.cameraOverride = {camera.active, camera.position, camera.target,
                      camera.fov,    camera.roll,     camera.weight};
  const VkDescriptorSet picture = r.RenderCinematicPreview();
  // The scene is the user's: put everything back before anyone reads it.
  r.cameraOverride = {};
  for (const size_t i : posed) r.ResetMesh3DAnimationPose(i);
  for (auto it = moved.rbegin(); it != moved.rend(); ++it)
    r.SetMesh3DTransform(it->mesh, it->position, it->rotation, it->scale);
  return picture;
}

void CinematicEditor::Picture(MainWindow &app, ImVec2 size) {
  BeginChild("##picture", size, ImGuiChildFlags_Borders,
             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  const std::string open = app.CurrentSceneRel();
  if (!app.builder.IsStopped()) {
    TextWrapped("The game is running: watch it in the Game tab. Stop it to edit the "
                "cinematic.");
  } else if (!asset_.scene.empty() && asset_.scene != open) {
    TextWrapped("This cinematic was made for the scene '%s', but '%s' is open.",
                SceneName(asset_.scene).c_str(), SceneName(open).c_str());
    if (Button(LC_LAYERS " Open its scene")) app.RequestOpenScene(asset_.scene);
    SameLine();
    if (Button("Use it for this scene")) asset_.scene = open;
  } else {
    Cinematic view = asset_;
    NormalizeCinematic(view); // sorted, as when it plays
    const ImVec2 room = GetContentRegionAvail();
    float w = room.x, h = w * 9.0f / 16.0f;
    if (h > room.y) {
      h = room.y;
      w = h * 16.0f / 9.0f;
    }
    if (w > 16.0f && h > 9.0f) {
      if (const VkDescriptorSet picture = RenderPicture(app, view)) {
        SetCursorPosX(GetCursorPosX() + (room.x - w) * 0.5f);
        Image((ImTextureID)picture, ImVec2(w, h), ImVec2(0, 1), ImVec2(1, 0));
        const ImVec2 at = GetItemRectMin();
        DrawScreenOverlay(EvaluateCinematicOverlay(view, time_), at, ImVec2(w, h));
        if (!EvaluateCinematicCamera(view, time_).active)
          GetWindowDrawList()->AddText(ImVec2(at.x + 8, at.y + 8), IM_COL32(255, 255, 255, 170),
                                       "Game camera (no shot here)");
      } else {
        TextWrapped("Add a Camera to the scene to see the picture.");
      }
    }
  }
  EndChild();
}

// ---- pickers ----------------------------------------------------------------

bool CinematicEditor::ObjectCombo(MainWindow &app, const char *label, CinematicObjectRef &ref,
                                  bool rigged) {
  const int current = FindMesh(app, ref);
  const std::string shown = !ref.IsSet()  ? "None"
                            : current < 0 ? "Missing: " + ref.name
                                          : app.sceneRenderer->GetMesh3DName((size_t)current);
  bool changed = false;
  if (BeginCombo(label, shown.c_str())) {
    if (Selectable("None", !ref.IsSet())) {
      ref = {};
      changed = true;
    }
    for (size_t i = 0; i < app.sceneRenderer->meshes3d.size(); ++i) {
      const auto &mesh = app.sceneRenderer->meshes3d[i];
      if (rigged && mesh.skeleton.empty()) continue;
      PushID((int)i);
      if (Selectable(mesh.displayName.c_str(), (int)i == current)) {
        ref = {mesh.objectId, mesh.displayName};
        changed = true;
      }
      PopID();
    }
    EndCombo();
  }
  return changed;
}

bool CinematicEditor::FileCombo(MainWindow &app, const char *label, std::string &path,
                                bool audio) {
  bool changed = false;
  if (BeginCombo(label, path.empty() ? "None" : Stem(path).c_str(),
                 ImGuiComboFlags_HeightLarge)) {
    if (IsWindowAppearing()) {
      files_.clear();
      std::error_code ec;
      const fs::path root(project_);
      for (fs::recursive_directory_iterator
               it(root, fs::directory_options::skip_permission_denied, ec), end;
           !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        std::error_code fileEc;
        if (it->is_directory(fileEc)) {
          if (name == "build" || name.rfind(".", 0) == 0) it.disable_recursion_pending();
          continue;
        }
        const std::string full = it->path().string();
        if (audio ? IsAudioClipPath(full) : IsAnimationPath(full))
          files_.push_back(it->path().lexically_relative(root).generic_string());
      }
      std::sort(files_.begin(), files_.end());
    }
    for (const auto &file : files_)
      if (Selectable(file.c_str(), file == path)) {
        path = file;
        changed = true;
      }
    if (files_.empty())
      TextDisabled(audio ? "No sounds in this project" : "No animations in this project");
    EndCombo();
  }
  if (BeginDragDropTarget()) {
    if (const auto *payload = AcceptDragDropPayload("ASSET_PATH")) {
      const std::string file = ProjectMediaPath(app.projectHandler.projectPath,
                                                static_cast<const char *>(payload->Data));
      if (audio ? IsAudioClipPath(file) : IsAnimationPath(file)) {
        path = file;
        changed = true;
      }
    }
    EndDragDropTarget();
  }
  if (!path.empty() && IsItemHovered()) SetTooltip("%s", path.c_str());
  return changed;
}

// ---- inspector --------------------------------------------------------------

void CinematicEditor::SettingsPanel(MainWindow &app) {
  SeparatorText("Cinematic");
  Seconds("Duration", asset_.duration, 0.1f);
  const auto sceneCombo = [&](const char *label, std::string &scene, const char *none) {
    if (!BeginCombo(label, scene.empty() ? none : SceneName(scene).c_str())) return;
    if (Selectable(none, scene.empty())) scene.clear();
    for (const auto &path : ListScenes(project_))
      if (Selectable(SceneName(path).c_str(), path == scene)) scene = path;
    EndCombo();
  };
  sceneCombo("Scene", asset_.scene, "Any scene");
  BeginDisabled(asset_.scene.empty());
  Checkbox("Play when the scene starts", &asset_.playOnStart);
  EndDisabled();
  Checkbox("Can be skipped (Space / Enter / button)", &asset_.skippable);
  Checkbox("Player cannot move meanwhile", &asset_.lockPlayer);
  Checkbox("Hide the game UI", &asset_.hideUi);
  Checkbox("Black bars", &asset_.letterbox);
  SeparatorText("At the end");
  sceneCombo("Next scene", asset_.nextScene, "Stay in this scene");
  if (!asset_.nextScene.empty())
    Seconds("Fade", asset_.nextFade);
  else
    Seconds("Glide to game camera", asset_.returnBlend);
  Spacing();
  TextDisabled("Start it from a script: PlayCinematic(\"%s\")", Name(path_).c_str());
  TextDisabled("or a button action: PlayCinematic:%s", Name(path_).c_str());
  (void)app;
}

void CinematicEditor::ShotPanel(MainWindow &app, CinematicShot &shot) {
  SeparatorText("Camera shot");
  TextField("Name", shot.name);
  Seconds("Start", shot.start);
  Seconds("Duration", shot.duration, 0.05f);
  EaseCombo("Movement", shot.ease);
  Seconds("Glide in", shot.blend);
  SetItemTooltip("Seconds to move from the previous view to this shot; 0 = cut");
  DragFloat("Shake", &shot.shake, 0.002f, 0.0f, 10.0f, "%.3f");
  const int before = FindMesh(app, shot.track);
  if (ObjectCombo(app, "Look at", shot.track, false)) {
    // Targets are offsets while an object is tracked: keep the framing for
    // the way out, start at the object's middle on the way in.
    const int now = FindMesh(app, shot.track);
    SceneRenderer &r = *app.sceneRenderer;
    if (now >= 0) {
      glm::vec3 lo, hi, offset(0.0f);
      if (r.GetMesh3DWorldBounds((size_t)now, lo, hi)) {
        offset = (lo + hi) * 0.5f - r.GetMesh3DWorldPosition((size_t)now);
        if (r.IsCharacterMesh((size_t)now)) offset.y += (hi.y - lo.y) * 0.25f; // the face
      }
      shot.from.target = shot.to.target = offset;
    } else if (before >= 0) {
      const glm::vec3 at = r.GetMesh3DWorldPosition((size_t)before);
      shot.from.target += at;
      shot.to.target += at;
      if (shot.follow) {
        shot.from.position += at;
        shot.to.position += at;
      }
      shot.follow = false;
    }
  }
  SetItemTooltip("The camera keeps this object in the picture");
  glm::vec3 base(0.0f);
  const int tracked = FindMesh(app, shot.track);
  if (tracked >= 0) base = app.sceneRenderer->GetMesh3DWorldPosition((size_t)tracked);
  if (shot.track.IsSet() && Checkbox("Move along with it", &shot.follow)) {
    const glm::vec3 shift = shot.follow ? -base : base;
    shot.from.position += shift;
    shot.to.position += shift;
  }
  const auto pose = [&](const char *title, CinematicPose &p, bool end) {
    PushID(title);
    SeparatorText(title);
    if (Button(LC_CAMERA " Take Scene view")) {
      CinematicPose view = ViewPose(app);
      if (tracked >= 0) { // the tracked object stays what it looks at
        view.target = p.target;
        if (shot.follow) view.position -= base;
      }
      p = view;
      time_ = end ? std::max(shot.start, shot.End() - 0.01f) : shot.start;
    }
    SetItemTooltip("Fly the Scene view to where the camera should be, then press this");
    SameLine();
    if (Button(LC_LOCATE " Go there")) {
      CinematicPose view = p;
      if (tracked >= 0) {
        view.target += base;
        if (shot.follow) view.position += base;
      }
      ShowPose(app, view);
    }
    SetItemTooltip("Moves the Scene view to this camera position");
    if (end) {
      SameLine();
      if (Button("= Start")) p = shot.from;
      SetItemTooltip("No camera movement: the shot ends as it starts");
    }
    DragFloat3("Position", &p.position.x, 0.02f);
    DragFloat3(tracked >= 0 ? "Aim offset" : "Looks at", &p.target.x, 0.02f);
    DragFloat("Field of view", &p.fov, 0.2f, 5.0f, 150.0f, "%.1f");
    DragFloat("Roll", &p.roll, 0.2f, -180.0f, 180.0f, "%.1f");
    PopID();
  };
  pose("Start view", shot.from, false);
  pose("End view", shot.to, true);
}

void CinematicEditor::ObjectPanel(MainWindow &app, CinematicObjectTrack &track) {
  SceneRenderer &r = *app.sceneRenderer;
  SeparatorText("Moving object");
  ObjectCombo(app, "Object", track.object, false);
  const int mesh = FindMesh(app, track.object);
  BeginDisabled(mesh < 0);
  if (Button(LC_DIAMOND " Key at the playhead")) AddKey(app, mesh);
  EndDisabled();
  SetItemTooltip("Stores where the object is in the scene now, at the playhead's time.\n"
                 "Move it, set the playhead, press again; undo (Ctrl+Z in the Scene\n"
                 "view) puts the object back afterwards.");
  if (!Has(track.keys, sel_.key)) {
    TextDisabled("%d key(s). Click one on the timeline to edit it.", (int)track.keys.size());
    return;
  }
  CinematicKey &key = track.keys[(size_t)sel_.key];
  SeparatorText("Key");
  Seconds("Time", key.time);
  DragFloat3("Position", &key.value.position.x, 0.02f);
  DragFloat3("Rotation", &key.value.rotation.x, 0.5f);
  DragFloat3("Scale", &key.value.scale.x, 0.01f);
  EaseCombo("To next key", key.ease);
  BeginDisabled(mesh < 0);
  if (Button("Take from object"))
    key.value = {r.GetMesh3DPosition((size_t)mesh), r.GetMesh3DRotation((size_t)mesh),
                 r.GetMesh3DScale((size_t)mesh)};
  EndDisabled();
}

void CinematicEditor::Inspector(MainWindow &app) {
  const int i = sel_.item;
  PushItemWidth(-130.0f);
  bool known = true;
  if (sel_.track == Track::Shot && Has(asset_.shots, i)) {
    ShotPanel(app, asset_.shots[(size_t)i]);
  } else if (sel_.track == Track::Object && Has(asset_.objects, i)) {
    ObjectPanel(app, asset_.objects[(size_t)i]);
  } else if (sel_.track == Track::Animation && Has(asset_.animations, i)) {
    auto &cue = asset_.animations[(size_t)i];
    SeparatorText("Animation");
    ObjectCombo(app, "Character", cue.object, true);
    FileCombo(app, "Clip", cue.clip, false);
    Seconds("Time", cue.time);
    Checkbox("Loop", &cue.loop);
    DragFloat("Speed", &cue.speed, 0.01f, 0.0f, 10.0f, "%.2f");
    TextDisabled("Ends with the cinematic or the next cue.");
  } else if (sel_.track == Track::Audio && Has(asset_.audio, i)) {
    auto &cue = asset_.audio[(size_t)i];
    SeparatorText("Sound");
    FileCombo(app, "Clip", cue.clip, true);
    Seconds("Time", cue.time);
    SliderFloat("Volume", &cue.volume, 0.0f, 2.0f, "%.2f");
    BeginDisabled(cue.clip.empty() || !app.builder.IsStopped());
    if (Button(app.media.IsPreviewing() ? LC_SQUARE " Stop" : LC_VOLUME_2 " Listen")) {
      if (app.media.IsPreviewing()) app.media.StopPreview();
      else if (std::string error; !app.media.Preview(cue.clip, &error)) message_ = error;
    }
    EndDisabled();
  } else if (sel_.track == Track::Subtitle && Has(asset_.subtitles, i)) {
    auto &line = asset_.subtitles[(size_t)i];
    SeparatorText("Subtitle");
    TextField("Speaker", line.speaker);
    TextUnformatted("Text");
    TextField("##text", line.text, true);
    Seconds("Start", line.start);
    Seconds("Duration", line.duration, 0.1f);
  } else if (sel_.track == Track::Fade && Has(asset_.fades, i)) {
    auto &fade = asset_.fades[(size_t)i];
    SeparatorText("Fade");
    Seconds("Start", fade.start);
    Seconds("Duration", fade.duration);
    SliderFloat("From", &fade.from, 0.0f, 1.0f, "%.2f");
    SliderFloat("To", &fade.to, 0.0f, 1.0f, "%.2f");
    ColorEdit3("Color", &fade.color.x);
    TextDisabled("0 = clear picture, 1 = covered. Holds until the next fade.");
  } else if (sel_.track == Track::Event && Has(asset_.events, i)) {
    auto &event = asset_.events[(size_t)i];
    SeparatorText("Script event");
    TextField("Message", event.message);
    TextField("Argument", event.argument);
    Seconds("Time", event.time);
    TextDisabled("Every script gets OnMessage(message, argument).");
  } else {
    known = false;
    SettingsPanel(app);
  }
  if (known) {
    Spacing();
    if (Button(LC_COPY " Duplicate")) DuplicateSelection();
    SameLine();
    if (Button(LC_TRASH_2 " Delete")) DeleteSelection();
    SameLine();
    if (Button("Settings")) sel_ = {};
    SetItemTooltip("Duration, scene, skipping, what happens at the end");
  }
  PopItemWidth();
}

void CinematicEditor::DeleteSelection() {
  switch (sel_.track) {
  case Track::Shot: EraseAt(asset_.shots, sel_.item); break;
  case Track::Object:
    if (!Has(asset_.objects, sel_.item)) break;
    if (auto &keys = asset_.objects[(size_t)sel_.item].keys; Has(keys, sel_.key)) {
      EraseAt(keys, sel_.key);
      if (!keys.empty()) {
        sel_.key = -1;
        return;
      }
    }
    EraseAt(asset_.objects, sel_.item);
    break;
  case Track::Animation: EraseAt(asset_.animations, sel_.item); break;
  case Track::Audio: EraseAt(asset_.audio, sel_.item); break;
  case Track::Subtitle: EraseAt(asset_.subtitles, sel_.item); break;
  case Track::Fade: EraseAt(asset_.fades, sel_.item); break;
  case Track::Event: EraseAt(asset_.events, sel_.item); break;
  case Track::None: break;
  }
  sel_ = {};
}

void CinematicEditor::DuplicateSelection() {
  // The copy starts where the original ends (points: half a second later).
  const auto copy = [&](auto &list, auto place) {
    if (!Has(list, sel_.item)) return;
    auto item = list[(size_t)sel_.item];
    place(item);
    list.push_back(std::move(item));
    sel_.item = (int)list.size() - 1;
  };
  switch (sel_.track) {
  case Track::Shot:
    copy(asset_.shots, [&](auto &s) { s.start = s.End(); Contain(s.End()); });
    break;
  case Track::Object:
    if (Has(asset_.objects, sel_.item))
      if (auto &keys = asset_.objects[(size_t)sel_.item].keys; Has(keys, sel_.key)) {
        CinematicKey key = keys[(size_t)sel_.key];
        key.time += 0.5f;
        keys.insert(keys.begin() + sel_.key + 1, key);
        ++sel_.key;
        Contain(key.time);
      }
    break;
  case Track::Animation: copy(asset_.animations, [](auto &a) { a.time += 0.5f; }); break;
  case Track::Audio: copy(asset_.audio, [](auto &a) { a.time += 0.5f; }); break;
  case Track::Subtitle:
    copy(asset_.subtitles, [&](auto &s) {
      s.start += s.duration;
      Contain(s.start + s.duration);
    });
    break;
  case Track::Fade: copy(asset_.fades, [](auto &f) { f.start += f.duration; }); break;
  case Track::Event: copy(asset_.events, [](auto &e) { e.time += 0.5f; }); break;
  case Track::None: break;
  }
}

// ---- timeline ---------------------------------------------------------------

float *CinematicEditor::StartOf(const Selection &at) {
  switch (at.track) {
  case Track::Shot:
    return Has(asset_.shots, at.item) ? &asset_.shots[(size_t)at.item].start : nullptr;
  case Track::Object:
    return Has(asset_.objects, at.item) && Has(asset_.objects[(size_t)at.item].keys, at.key)
               ? &asset_.objects[(size_t)at.item].keys[(size_t)at.key].time
               : nullptr;
  case Track::Animation:
    return Has(asset_.animations, at.item) ? &asset_.animations[(size_t)at.item].time : nullptr;
  case Track::Audio:
    return Has(asset_.audio, at.item) ? &asset_.audio[(size_t)at.item].time : nullptr;
  case Track::Subtitle:
    return Has(asset_.subtitles, at.item) ? &asset_.subtitles[(size_t)at.item].start : nullptr;
  case Track::Fade:
    return Has(asset_.fades, at.item) ? &asset_.fades[(size_t)at.item].start : nullptr;
  case Track::Event:
    return Has(asset_.events, at.item) ? &asset_.events[(size_t)at.item].time : nullptr;
  case Track::None: break;
  }
  return nullptr;
}
float *CinematicEditor::LengthOf(const Selection &at) {
  if (at.track == Track::Shot && Has(asset_.shots, at.item))
    return &asset_.shots[(size_t)at.item].duration;
  if (at.track == Track::Subtitle && Has(asset_.subtitles, at.item))
    return &asset_.subtitles[(size_t)at.item].duration;
  if (at.track == Track::Fade && Has(asset_.fades, at.item))
    return &asset_.fades[(size_t)at.item].duration;
  return nullptr;
}

std::vector<CinematicEditor::Row> CinematicEditor::Rows() const {
  std::vector<Row> rows;
  const auto add = [&](std::string label, ImU32 color, Selection header = {}) -> Row & {
    rows.push_back({std::move(label), header, color, {}});
    return rows.back();
  };
  Row &camera = add(LC_CAMERA " Camera", kShotColor);
  for (size_t i = 0; i < asset_.shots.size(); ++i)
    camera.blocks.push_back({{Track::Shot, (int)i, -1}, asset_.shots[i].start,
                             asset_.shots[i].duration, asset_.shots[i].name});
  for (size_t i = 0; i < asset_.objects.size(); ++i) {
    Row &row = add(LC_DIAMOND " " + asset_.objects[i].object.name, kObjectColor,
                   {Track::Object, (int)i, -1});
    for (size_t k = 0; k < asset_.objects[i].keys.size(); ++k)
      row.blocks.push_back(
          {{Track::Object, (int)i, (int)k}, asset_.objects[i].keys[k].time, 0.0f, {}});
  }
  Row &animation = add(LC_PERSON_STANDING " Animation", kAnimationColor);
  for (size_t i = 0; i < asset_.animations.size(); ++i)
    animation.blocks.push_back(
        {{Track::Animation, (int)i, -1}, asset_.animations[i].time, 0.0f,
         asset_.animations[i].object.name + ": " + Stem(asset_.animations[i].clip)});
  Row &audio = add(LC_VOLUME_2 " Sound", kAudioColor);
  for (size_t i = 0; i < asset_.audio.size(); ++i)
    audio.blocks.push_back({{Track::Audio, (int)i, -1}, asset_.audio[i].time, 0.0f,
                            Stem(asset_.audio[i].clip)});
  Row &subtitle = add(LC_TYPE " Subtitles", kSubtitleColor);
  for (size_t i = 0; i < asset_.subtitles.size(); ++i)
    subtitle.blocks.push_back({{Track::Subtitle, (int)i, -1}, asset_.subtitles[i].start,
                               asset_.subtitles[i].duration, asset_.subtitles[i].text});
  Row &fade = add(LC_CONTRAST " Fades", kFadeColor);
  for (size_t i = 0; i < asset_.fades.size(); ++i)
    fade.blocks.push_back({{Track::Fade, (int)i, -1}, asset_.fades[i].start,
                           asset_.fades[i].duration,
                           asset_.fades[i].to > asset_.fades[i].from ? "Out" : "In"});
  Row &event = add(LC_CODE_XML " Events", kEventColor);
  for (size_t i = 0; i < asset_.events.size(); ++i)
    event.blocks.push_back({{Track::Event, (int)i, -1}, asset_.events[i].time, 0.0f,
                            asset_.events[i].message});
  return rows;
}

void CinematicEditor::Timeline(MainWindow &app) {
  const float em = GetFontSize();
  const float labelW = em * 9.0f, rowH = em * 1.7f, rulerH = em * 1.6f;
  BeginChild("##timeline", ImVec2(0, 0), ImGuiChildFlags_Borders,
             ImGuiWindowFlags_HorizontalScrollbar);
  const std::vector<Row> rows = Rows();
  const ImVec2 view = GetWindowPos(), viewSize = GetWindowSize();
  const float shown = std::max(asset_.duration, 0.1f) + 0.5f;
  const float room = std::max(50.0f, GetContentRegionAvail().x - labelW - em);
  const float pps = room / shown * zoom_; // pixels per second
  const ImVec2 origin = GetCursorScreenPos(); // moves with the scrolling
  const float x0 = origin.x + labelW, y0 = origin.y + rulerH;
  const float rowsH = rowH * (float)rows.size();
  const float left = view.x + labelW; // what the fixed label column leaves
  const auto xOf = [&](float t) { return x0 + t * pps; };

  InvisibleButton("##tracks",
                  ImVec2(labelW + shown * pps,
                         rulerH + std::max(rowsH, viewSize.y - rulerH - em * 2.0f)));
  const ImVec2 mouse = GetMousePos();
  const float mouseTime = std::max(0.0f, (mouse.x - x0) / pps);
  const auto snap = [&](float t) {
    if (GetIO().KeyAlt) return std::max(0.0f, t);
    return std::max(0.0f, std::round(t / kSnap) * kSnap);
  };
  const bool hovered = IsItemHovered();
  if (BeginDragDropTarget()) {
    if (const auto *payload = AcceptDragDropPayload("ASSET_PATH"))
      AddClip(app, static_cast<const char *>(payload->Data), snap(mouseTime));
    EndDragDropTarget();
  }

  // What is under the pointer: the topmost (last drawn) block of its row.
  const auto pick = [&](Drag &part) -> Selection {
    const int row = mouse.y >= y0 ? (int)((mouse.y - y0) / rowH) : -1;
    if (row < 0 || row >= (int)rows.size() || mouse.x < left) return {};
    const auto &blocks = rows[(size_t)row].blocks;
    for (size_t b = blocks.size(); b-- > 0;) {
      const float a = xOf(blocks[b].start);
      if (blocks[b].length > 0.0f) {
        const float z = xOf(blocks[b].start + blocks[b].length);
        if (mouse.x < a || mouse.x > std::max(z, a + 6.0f)) continue;
        const float grip = std::min(7.0f, (z - a) * 0.25f);
        part = mouse.x > z - grip ? Drag::End : mouse.x < a + grip ? Drag::Start : Drag::Move;
        return blocks[b].at;
      }
      if (std::fabs(mouse.x - a) <= rowH * 0.4f) {
        part = Drag::Move;
        return blocks[b].at;
      }
    }
    return {};
  };

  Drag part = Drag::None;
  const Selection under = hovered ? pick(part) : Selection{};
  if (hovered && (part == Drag::Start || part == Drag::End))
    SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  if (IsItemActivated()) {
    playing_ = false;
    if (mouse.y < std::max(y0, view.y + rulerH)) {
      drag_ = Drag::Playhead;
    } else if (mouse.x < left) {
      const int row = (int)((mouse.y - y0) / rowH);
      sel_ = row >= 0 && row < (int)rows.size() ? rows[(size_t)row].header : Selection{};
    } else if (under.track != Track::None) {
      sel_ = under;
      drag_ = part;
      if (const float *start = StartOf(under)) dragGrab_ = mouseTime - *start;
    } else {
      sel_ = {};
      drag_ = Drag::Playhead; // empty space moves the playhead too
    }
  }
  if (IsItemActive() && drag_ != Drag::None) {
    float *start = StartOf(sel_), *length = LengthOf(sel_);
    if (drag_ == Drag::Playhead) {
      time_ = std::min(snap(mouseTime), asset_.duration);
    } else if (IsMouseDragging(ImGuiMouseButton_Left, 3.0f) && start) {
      if (drag_ == Drag::Move) {
        float to = snap(mouseTime - dragGrab_);
        if (sel_.track == Track::Object) { // keys keep their order
          const auto &keys = asset_.objects[(size_t)sel_.item].keys;
          if (sel_.key > 0) to = std::max(to, keys[(size_t)sel_.key - 1].time + 0.01f);
          if (sel_.key + 1 < (int)keys.size())
            to = std::min(to, keys[(size_t)sel_.key + 1].time - 0.01f);
        }
        *start = std::max(0.0f, to);
      } else if (length && drag_ == Drag::End) {
        *length = std::max(kSnap, snap(mouseTime) - *start);
      } else if (length && drag_ == Drag::Start) {
        const float end = *start + *length;
        *start = std::clamp(snap(mouseTime), 0.0f, end - kSnap);
        *length = end - *start;
      }
    }
  }
  if (IsItemDeactivated()) {
    if (drag_ != Drag::None && drag_ != Drag::Playhead)
      if (const float *start = StartOf(sel_)) {
        const float *length = LengthOf(sel_);
        Contain(*start + (length ? *length : 0.0f));
      }
    drag_ = Drag::None;
  }
  if (hovered && GetIO().KeyCtrl && GetIO().MouseWheel != 0.0f)
    zoom_ = std::clamp(zoom_ * std::pow(1.2f, GetIO().MouseWheel), 1.0f, 40.0f);

  // ---- drawing
  ImDrawList *draw = GetWindowDrawList();
  const ImVec2 viewEnd(view.x + viewSize.x, view.y + viewSize.y);
  const ImU32 line = GetColorU32(ImGuiCol_Border), text = GetColorU32(ImGuiCol_Text),
              dim = GetColorU32(ImGuiCol_TextDisabled);
  const float rulerY = view.y; // stays on top while scrolling down
  draw->PushClipRect(ImVec2(left, view.y), viewEnd, true);
  for (size_t i = 0; i < rows.size(); ++i) {
    const float y = y0 + rowH * (float)i;
    if (i % 2)
      draw->AddRectFilled(ImVec2(left, y), ImVec2(viewEnd.x, y + rowH),
                          GetColorU32(ImGuiCol_TableRowBgAlt));
    for (const Block &block : rows[i].blocks) {
      const bool selected = block.at == sel_, over = block.at == under;
      const float a = xOf(block.start);
      if (block.length > 0.0f) {
        const ImVec2 lo(a, y + 2.0f), hi(std::max(a + 3.0f, xOf(block.start + block.length)),
                                         y + rowH - 2.0f);
        draw->AddRectFilled(lo, hi, rows[i].color, 3.0f);
        draw->AddRect(lo, hi, selected ? IM_COL32_WHITE : over ? text : line, 3.0f, 0,
                      selected ? 2.0f : 1.0f);
        draw->PushClipRect(lo, hi, true);
        draw->AddText(ImVec2(std::max(lo.x, left) + 5.0f, y + (rowH - em) * 0.5f),
                      IM_COL32_WHITE, block.label.c_str());
        draw->PopClipRect();
      } else {
        const float r = rowH * 0.28f, cy = y + rowH * 0.5f;
        const ImVec2 points[4] = {{a, cy - r}, {a + r, cy}, {a, cy + r}, {a - r, cy}};
        draw->AddConvexPolyFilled(points, 4, rows[i].color);
        draw->AddPolyline(points, 4, selected ? IM_COL32_WHITE : over ? text : line,
                          ImDrawFlags_Closed, selected ? 2.0f : 1.0f);
        if (!block.label.empty())
          draw->AddText(ImVec2(a + r + 4.0f, y + (rowH - em) * 0.5f), text,
                        block.label.c_str());
      }
    }
  }
  // Beyond the end nothing plays.
  draw->AddRectFilled(ImVec2(xOf(asset_.duration), view.y), viewEnd, IM_COL32(0, 0, 0, 90));
  draw->AddRectFilled(ImVec2(left, rulerY), ImVec2(viewEnd.x, rulerY + rulerH),
                      GetColorU32(ImGuiCol_MenuBarBg));
  float step = 0.1f;
  for (const float s : {0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 30.0f, 60.0f, 300.0f}) {
    step = s;
    if (s * pps >= em * 4.0f) break;
  }
  const int first = std::max(0, (int)((left - x0) / pps / step));
  for (int i = first; (float)i * step <= shown; ++i) {
    const float x = xOf((float)i * step);
    if (x > viewEnd.x) break;
    draw->AddLine(ImVec2(x, rulerY + rulerH * 0.6f), ImVec2(x, viewEnd.y), line);
    char label[24];
    std::snprintf(label, sizeof label, step < 1.0f ? "%.2f" : "%.0f", (float)i * step);
    draw->AddText(ImVec2(x + 3.0f, rulerY + 1.0f), dim, label);
  }
  const float px = xOf(time_);
  draw->AddLine(ImVec2(px, rulerY), ImVec2(px, viewEnd.y), IM_COL32(255, 90, 80, 255), 1.5f);
  draw->AddTriangleFilled(ImVec2(px - 6, rulerY), ImVec2(px + 6, rulerY),
                          ImVec2(px, rulerY + 9), IM_COL32(255, 90, 80, 255));
  draw->PopClipRect();
  // The names stay put while the tracks scroll sideways.
  draw->AddRectFilled(view, ImVec2(left, viewEnd.y), GetColorU32(ImGuiCol_MenuBarBg));
  draw->PushClipRect(ImVec2(view.x, view.y + rulerH), ImVec2(left - 4.0f, viewEnd.y), true);
  for (size_t i = 0; i < rows.size(); ++i) {
    const float y = y0 + rowH * (float)i;
    if (rows[i].header.track != Track::None && rows[i].header.track == sel_.track &&
        rows[i].header.item == sel_.item)
      draw->AddRectFilled(ImVec2(view.x, y), ImVec2(left, y + rowH),
                          GetColorU32(ImGuiCol_Header));
    draw->AddText(ImVec2(view.x + 6.0f, y + (rowH - em) * 0.5f), text, rows[i].label.c_str());
  }
  draw->PopClipRect();
  draw->AddLine(ImVec2(left, view.y), ImVec2(left, viewEnd.y), line);
  EndChild();
}

// ---- toolbar and dialogs ----------------------------------------------------

void CinematicEditor::AddMenu(MainWindow &app) {
  if (MenuItem(LC_CAMERA " Camera shot (from the Scene view)")) AddShot(app);
  const int mesh = app.SelectedMeshIndex();
  const std::string name = mesh >= 0 ? app.sceneRenderer->GetMesh3DName((size_t)mesh) : "";
  if (MenuItem((LC_DIAMOND " Key for " + (mesh >= 0 ? "'" + name + "'" : "the selected object"))
                   .c_str(),
               nullptr, false, mesh >= 0))
    AddKey(app, mesh);
  const bool rigged = mesh >= 0 && !app.sceneRenderer->meshes3d[(size_t)mesh].skeleton.empty();
  if (MenuItem(LC_PERSON_STANDING " Animation")) {
    CinematicAnimation cue;
    cue.time = time_;
    if (rigged) cue.object = {app.sceneRenderer->meshes3d[(size_t)mesh].objectId, name};
    asset_.animations.push_back(cue);
    sel_ = {Track::Animation, (int)asset_.animations.size() - 1, -1};
  }
  if (MenuItem(LC_VOLUME_2 " Sound")) {
    asset_.audio.push_back({time_, {}, 1.0f});
    sel_ = {Track::Audio, (int)asset_.audio.size() - 1, -1};
  }
  if (MenuItem(LC_TYPE " Subtitle")) {
    asset_.subtitles.push_back({time_, 3.0f, {}, "..."});
    Contain(time_ + 1.0f);
    sel_ = {Track::Subtitle, (int)asset_.subtitles.size() - 1, -1};
  }
  if (MenuItem(LC_CONTRAST " Fade in (from black)")) {
    asset_.fades.push_back({time_, 1.0f, 1.0f, 0.0f, glm::vec3(0.0f)});
    sel_ = {Track::Fade, (int)asset_.fades.size() - 1, -1};
  }
  if (MenuItem(LC_CONTRAST " Fade out (to black)")) {
    asset_.fades.push_back({std::max(0.0f, std::min(time_, asset_.duration - 1.0f)), 1.0f, 0.0f,
                            1.0f, glm::vec3(0.0f)});
    sel_ = {Track::Fade, (int)asset_.fades.size() - 1, -1};
  }
  if (MenuItem(LC_CODE_XML " Script event")) {
    asset_.events.push_back({time_, "MyEvent", {}});
    sel_ = {Track::Event, (int)asset_.events.size() - 1, -1};
  }
}

void CinematicEditor::Toolbar(MainWindow &app) {
  const bool open = !path_.empty();
  SetNextItemWidth(GetFontSize() * 12.0f);
  const std::string shown = open ? Name(path_) + (Dirty() ? " *" : "") : "Open a cinematic...";
  if (BeginCombo("##file", shown.c_str())) {
    for (const auto &file : ListProjectFiles(project_, kCinematicFolder, kCinematicExtension))
      if (Selectable(Name(file).c_str(), file == path_)) Open(file);
    EndCombo();
  }
  SameLine();
  if (Button(LC_FILE_PLUS " New")) newDialog_ = true;
  if (!open) return;
  SameLine();
  BeginDisabled(!Dirty());
  if (Button(LC_SAVE " Save")) Save(app);
  EndDisabled();
  SameLine();
  BeginDisabled(undo_.empty());
  if (Button(LC_UNDO_2 "##undo")) Undo();
  EndDisabled();
  SameLine();
  BeginDisabled(redo_.empty());
  if (Button(LC_REDO_2 "##redo")) Redo();
  EndDisabled();
  SameLine(0, 16.0f);
  const bool stopped = app.builder.IsStopped();
  BeginDisabled(!stopped);
  if (Button(playing_ ? LC_PAUSE "##play" : LC_PLAY "##play")) {
    playing_ = !playing_;
    if (playing_ && time_ >= asset_.duration - 1e-3f) time_ = 0.0f;
  }
  SetItemTooltip("Preview the camera, objects, animations and text (Space). Sounds and "
                 "script events only run in the game.");
  SameLine();
  if (Button("|<")) time_ = 0.0f;
  SetItemTooltip("Back to the start");
  SameLine();
  SetNextItemWidth(GetFontSize() * 5.0f);
  DragFloat("##time", &time_, 0.02f, 0.0f, asset_.duration, "%.2f s",
            ImGuiSliderFlags_AlwaysClamp);
  SameLine();
  if (Button(LC_PLUS " Add")) OpenPopup("##add");
  if (BeginPopup("##add")) {
    AddMenu(app);
    EndPopup();
  }
  EndDisabled();
  SameLine();
  SetNextItemWidth(GetFontSize() * 6.0f);
  SliderFloat("##zoom", &zoom_, 1.0f, 40.0f, "zoom %.1f", ImGuiSliderFlags_Logarithmic);
  SetItemTooltip("Timeline zoom (Ctrl + mouse wheel)");
  SameLine();
  const bool rightScene = asset_.scene.empty() || asset_.scene == app.CurrentSceneRel();
  BeginDisabled(!stopped || !rightScene || app.nativeScripts.IsCompiling());
  if (Button(LC_VIDEO " Play in Game") && (!Dirty() || Save(app))) {
    playing_ = false;
    app.playCinematic = path_;
    app.builder.Play();
    app.focusGameTab = true;
    app.PushMessage("[INFO] Game started with cinematic " + Name(path_));
  }
  EndDisabled();
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    SetTooltip(rightScene ? "Saves, starts the game and plays this cinematic, with sound"
                          : "Open the scene of this cinematic first");
}

void CinematicEditor::Dialogs(MainWindow &app) {
  if (!pending_.empty() && !ask_) {
    if (Dirty()) {
      ask_ = true;
      OpenPopup(kAskPopup);
    } else {
      Load(app, std::exchange(pending_, {}));
    }
  }
  SetNextWindowSize(ImVec2(400, 0), ImGuiCond_Appearing);
  if (BeginPopupModal(kAskPopup, nullptr, ImGuiWindowFlags_NoSavedSettings)) {
    TextWrapped("'%s' has unsaved changes.", Name(path_).c_str());
    Spacing();
    bool go = Button(LC_SAVE " Save") && Save(app);
    SameLine();
    go |= Button(LC_TRASH_2 " Don't save");
    SameLine();
    const bool cancel = Button("Cancel") || IsKeyPressed(ImGuiKey_Escape, false);
    if (go) Load(app, pending_);
    if (go || cancel) {
      pending_.clear();
      ask_ = false;
      CloseCurrentPopup();
    }
    EndPopup();
  } else {
    ask_ = false;
  }

  if (newDialog_) {
    newDialog_ = false;
    newName_[0] = '\0';
    newError_.clear();
    OpenPopup(kNewPopup);
  }
  SetNextWindowSize(ImVec2(400, 0), ImGuiCond_Appearing);
  if (BeginPopupModal(kNewPopup, nullptr, ImGuiWindowFlags_NoSavedSettings)) {
    if (IsWindowAppearing()) SetKeyboardFocusHere();
    SetNextItemWidth(-1.0f);
    const bool enter = InputTextWithHint("##name", "Name, e.g. intro", newName_,
                                         sizeof newName_, ImGuiInputTextFlags_EnterReturnsTrue);
    TextDisabled("For the scene '%s'; its first shot is the Scene view.",
                 SceneName(app.CurrentSceneRel()).c_str());
    if (!newError_.empty()) TextColored(kWarn, "%s", newError_.c_str());
    if (Button(LC_CHECK " Create") || enter) {
      const std::string rel = std::string(kCinematicFolder) + "/" + newName_ +
                              kCinematicExtension;
      std::error_code ec;
      newError_.clear();
      if (!ValidProjectFileName(newName_, &newError_)) {
        // said why
      } else if (fs::exists(InProject(project_, rel), ec)) {
        newError_ = "That name is taken";
      } else {
        Cinematic fresh;
        fresh.scene = app.CurrentSceneRel();
        CinematicShot shot;
        shot.name = "Shot 1";
        shot.duration = fresh.duration;
        shot.from = shot.to = ViewPose(app);
        fresh.shots.push_back(shot);
        if (SaveCinematic(InProject(project_, rel), fresh, &newError_)) {
          app.projectHandler.rootAsset = app.projectHandler.BuildAssetTree(project_);
          app.CollabKickFiles();
          Open(rel);
          CloseCurrentPopup();
        }
      }
    }
    SameLine();
    if (Button("Cancel") || IsKeyPressed(ImGuiKey_Escape, false)) CloseCurrentPopup();
    EndPopup();
  }
}

// ---- window -----------------------------------------------------------------

void CinematicEditor::Render(MainWindow &app) {
  focused_ = false;
  if (project_ != app.projectHandler.projectPath) {
    if (Dirty()) Save(app); // still the old project's file
    CloseFile();
    clips_.clear();
    pending_.clear();
    message_.clear();
    project_ = app.projectHandler.projectPath;
  }
  SetNextWindowSize(ImVec2(980, 620), ImGuiCond_FirstUseEver);
  if (focus_) {
    SetNextWindowFocus();
    focus_ = false;
  }
  if (!Begin(LC_VIDEO " Cinematic###Cinematic", &app.showCinematic,
             ImGuiWindowFlags_NoCollapse)) {
    End();
    return;
  }
  focused_ = IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  if (project_.empty() || !app.sceneRenderer) {
    TextDisabled("Open a project to make cinematics.");
    End();
    return;
  }

  // Someone else wrote the file (collab, the AI agent, git).
  if (!path_.empty() && (fileCheck_ += GetIO().DeltaTime) > 1.0f) {
    fileCheck_ = 0.0f;
    std::error_code ec;
    const auto now = fs::last_write_time(InProject(project_, path_), ec);
    if (!ec && now != fileTime_) {
      fileTime_ = now;
      if (Dirty()) {
        changedOnDisk_ = true;
      } else {
        const float at = time_;
        Load(app, std::string(path_));
        time_ = std::min(at, asset_.duration);
      }
    }
  }

  Toolbar(app);
  if (changedOnDisk_) {
    TextColored(kWarn, "The file was changed by someone else.");
    SameLine();
    if (SmallButton("Load theirs")) Load(app, std::string(path_));
    SameLine();
    if (SmallButton("Keep mine")) changedOnDisk_ = false;
  }
  if (!message_.empty()) TextColored(kWarn, "%s", message_.c_str());

  if (path_.empty()) {
    Spacing();
    TextWrapped("A cinematic is a cutscene on a timeline: camera shots, moving objects, "
                "character animations, sounds, subtitles and fades. It can play when a scene "
                "starts, from a script or a button, and open another scene at the end.");
  } else {
    if (playing_ && app.builder.IsStopped()) {
      time_ += GetIO().DeltaTime;
      if (time_ >= asset_.duration) {
        time_ = asset_.duration;
        playing_ = false;
      }
    } else {
      playing_ = false;
    }
    time_ = std::clamp(time_, 0.0f, asset_.duration);
    const ImVec2 room = GetContentRegionAvail();
    const float top = std::max(140.0f, room.y * 0.58f);
    const float side = std::clamp(room.x * 0.36f, 260.0f, 400.0f);
    Picture(app, ImVec2(std::max(80.0f, room.x - side - GetStyle().ItemSpacing.x), top));
    SameLine();
    BeginChild("##inspector", ImVec2(0, top), ImGuiChildFlags_Borders);
    Inspector(app);
    EndChild();
    Timeline(app);

    if (focused_ && !GetIO().WantTextInput) {
      if (IsKeyPressed(ImGuiKey_Space, false) && app.builder.IsStopped()) {
        playing_ = !playing_;
        if (playing_ && time_ >= asset_.duration - 1e-3f) time_ = 0.0f;
      }
      if (IsKeyPressed(ImGuiKey_Delete, false)) DeleteSelection();
    }
  }
  Dialogs(app);

  if (!path_.empty() && !IsAnyItemActive() && drag_ == Drag::None && !(asset_ == committed_)) {
    undo_.push_back(std::move(committed_));
    if (undo_.size() > kMaxUndo) undo_.erase(undo_.begin());
    committed_ = asset_;
    redo_.clear();
  }
  End();
}
