#include "../../../include/core_engine/SceneRuntime.hpp"
#include "../../../include/core_engine/DialogSystem.hpp"
#include "../../../include/core_engine/GameUI.hpp"
#include "../../../include/core_engine/MediaSystem.hpp"
#include "../../../include/core_engine/NativeScriptScene.hpp"
#include "../../../include/core_engine/Physics.hpp"
#include "../../../include/core_engine/SceneLoader.hpp"
#include "../../../include/core_engine/SceneRenderer.hpp"
#include <algorithm>
#include <cmath>

namespace ilmeee {
namespace {
void Say(const NativeScriptSceneContext &context, const std::string &message) {
  if (context.log) context.log(message);
}
std::filesystem::path InProject(const NativeScriptSceneContext &context,
                                const std::string &relative) {
  return context.projectRoot / std::filesystem::path(
                                   std::u8string(relative.begin(), relative.end()));
}
int FindObject(const SceneRenderer &renderer, const CinematicObjectRef &ref) {
  if (ref.id)
    for (size_t i = 0; i < renderer.meshes3d.size(); ++i)
      if (renderer.meshes3d[i].objectId == ref.id) return static_cast<int>(i);
  if (!ref.name.empty())
    for (size_t i = 0; i < renderer.meshes3d.size(); ++i)
      if (renderer.meshes3d[i].displayName == ref.name) return static_cast<int>(i);
  return -1;
}
std::string CinematicName(const std::string &path) {
  return ProjectFileName(path, kCinematicFolder, kCinematicExtension);
}

// Replaces the running scene with flow->Pending().
bool SwitchScene(NativeScriptSceneContext &context) {
  SceneRenderer &renderer = *context.renderer;
  const std::string scene = context.flow->Pending();
  IlmeeeScene next;
  if (!(context.readScene && context.readScene(scene, next)) &&
      !LoadScene(InProject(context, scene).string(), next)) {
    Say(context, "[ERROR] [Scenes] Cannot read " + scene +
                     " (damaged, or made by a newer engine); staying in " +
                     context.flow->Current());
    context.flow->Finish(false);
    return false;
  }
  // The old scene goes first: scripts, dialog, media and simulation all hold
  // on to its objects.
  if (context.cinematic) context.cinematic->Reset(context);
  if (context.scripts) context.scripts->Stop();
  if (context.dialog) context.dialog->Stop();
  if (context.media) context.media->LeaveScene(renderer);
  if (context.physics) context.physics->Reset();
  if (context.movement) context.movement->Reset();
  context.pendingDestroy.clear();
  context.fader.Forget();
  // A menu opened with the game paused must not leave the next scene frozen.
  context.timeScale = 1.0f;
  context.cursorMode = 0;
  context.sceneSwitched = true;

  renderer.ClearMeshes3D();
  const SceneLoadReport report = InstantiateScene(renderer, next, context.projectRoot);
  bool canvas = false;
  if (context.ui) {
    *context.ui = GameUI{};
    canvas = GameUIFromScene(next, *context.ui);
    if (!canvas) context.ui->elements.clear();
  }
  renderer.ResetAnimations();
  renderer.ResetParticles();
  // Before the scripts start: they may ask for yet another scene.
  context.flow->Finish(true);
  if (context.onSceneSwitched) context.onSceneSwitched(scene, canvas);
  Say(context, "[INFO] [Scenes] Opened " + scene + " (" + std::to_string(report.loaded) +
                   " object(s)" +
                   (report.failed ? ", " + std::to_string(report.failed) + " missing" : "") +
                   ")");
  if (!renderer.HasPlayerCamera())
    Say(context, "[ERROR] [Scenes] " + scene + " has no Camera, so nothing is shown.");
  if (context.dialog && context.ui) context.dialog->Start(renderer, *context.ui);
  if (context.scripts)
    context.scripts->Start(ScriptSceneHost(context),
                           ScriptSceneOwners(renderer, context.ui));
  return true;
}

// The first cinematic made for `scene` that wants to play when it starts.
void PlaySceneCinematic(NativeScriptSceneContext &context, const std::string &scene) {
  if (!context.cinematic || context.cinematic->IsPlaying())
    return; // a script's Start() picked one already
  for (const std::string &path :
       ListProjectFiles(context.projectRoot, kCinematicFolder, kCinematicExtension)) {
    Cinematic c;
    std::string error;
    if (!LoadCinematic(InProject(context, path), c, &error)) {
      Say(context, "[WARNING] [Cinematic] " + path + ": " + error);
      continue;
    }
    if (c.playOnStart && c.scene == scene) {
      context.cinematic->Play(context, path);
      return;
    }
  }
}
} // namespace

// ---- CinematicPlayer --------------------------------------------------------

bool CinematicPlayer::Play(NativeScriptSceneContext &context, const std::string &ref) {
  std::string error;
  const std::string path =
      FindProjectFile(context.projectRoot, ref, kCinematicFolder, kCinematicExtension, &error);
  Cinematic next;
  if (path.empty() || !LoadCinematic(InProject(context, path), next, &error)) {
    Say(context, "[ERROR] [Cinematic] " + (path.empty() ? error : path + ": " + error));
    return false;
  }
  if (Holding()) Stop(context, false);
  asset_ = std::move(next);
  path_ = path;
  time_ = 0.0f;
  last_ = -1.0f;
  playing_ = first_ = true;
  skipRequested_ = false;
  skipHeld_ = true; // the key that started it must not skip it
  messages_.emplace_back("CinematicStarted", CinematicName(path_));
  Say(context, "[INFO] [Cinematic] Playing " + path_);
  return true;
}

void CinematicPlayer::Apply(NativeScriptSceneContext &context, bool withAudio) {
  SceneRenderer &renderer = *context.renderer;
  for (const auto &track : asset_.objects) {
    CinematicTransform value;
    if (!SampleCinematicTrack(track, time_, value)) continue;
    const int i = FindObject(renderer, track.object);
    if (i < 0) continue;
    renderer.SetMesh3DTransform((size_t)i, value.position, value.rotation, value.scale);
    // The timeline moves it: gravity must not pile up speed meanwhile.
    if (context.physics && renderer.meshes3d[(size_t)i].hasPhysics)
      context.physics->SetVelocity(renderer, (size_t)i, glm::vec3(0.0f));
  }
  const auto due = [&](float t) { return t > last_ && t <= time_; };
  for (const auto &cue : asset_.animations) {
    if (!due(cue.time)) continue;
    const int i = FindObject(renderer, cue.object);
    if (i < 0) continue;
    auto &mesh = renderer.meshes3d[(size_t)i];
    animations_.try_emplace(mesh.objectId, mesh.animation);
    mesh.body.Reset(); // the timeline wins over a clip a script plays
    mesh.animation.enabled = !cue.clip.empty();
    mesh.animation.clip = cue.clip;
    mesh.animation.controller.clear();
    mesh.animation.loop = cue.loop;
    mesh.animation.speed = cue.speed;
    mesh.loadedAnimationPath.clear(); // from the start, also the same clip
    mesh.animationTime = 0.0f;
  }
  if (withAudio && context.media)
    for (const auto &cue : asset_.audio)
      if (due(cue.time))
        if (const VoiceId voice = context.media->PlayOneShot(cue.clip, cue.volume))
          voices_.push_back(voice);
  for (const auto &event : asset_.events)
    if (due(event.time) && !event.message.empty())
      messages_.emplace_back(event.message, event.argument);
  last_ = time_;
  ApplyCamera(context);
}

void CinematicPlayer::ApplyCamera(NativeScriptSceneContext &context) {
  SceneRenderer &renderer = *context.renderer;
  const CinematicView view = EvaluateCinematicCamera(
      asset_, time_, [&](const CinematicObjectRef &ref, glm::vec3 &at) {
        const int i = FindObject(renderer, ref);
        if (i >= 0) at = renderer.GetMesh3DWorldPosition((size_t)i);
        return i >= 0;
      });
  renderer.cameraOverride = {view.active, view.position, view.target,
                             view.fov,    view.roll,     view.weight};
}

void CinematicPlayer::RestoreAnimations(NativeScriptSceneContext &context) {
  if (context.renderer)
    for (auto &mesh : context.renderer->meshes3d)
      if (const auto it = animations_.find(mesh.objectId); it != animations_.end()) {
        mesh.animation = it->second;
        mesh.loadedAnimationPath.clear();
        mesh.animationTime = 0.0f;
      }
  animations_.clear();
}

void CinematicPlayer::End(NativeScriptSceneContext &context) {
  playing_ = false;
  messages_.emplace_back("CinematicEnded", CinematicName(path_));
  if (!asset_.nextScene.empty() && context.flow) {
    const ScreenOverlay last = EvaluateCinematicOverlay(asset_, asset_.duration);
    std::string error;
    const std::string scene = FindScene(context.projectRoot, asset_.nextScene, &error);
    if (!scene.empty()) {
      // Keep the last shot on screen while it fades to the next scene.
      context.flow->Request(scene, asset_.nextFade, last.fade, last.fadeColor);
      leaving_ = true;
      return;
    }
    Say(context, "[ERROR] [Cinematic] " + path_ + ": next scene " + error);
  }
  RestoreAnimations(context);
  if (context.renderer) context.renderer->cameraOverride = {};
}

void CinematicPlayer::Stop(NativeScriptSceneContext &context, bool finish) {
  if (!playing_) {
    if (leaving_ && !finish) Reset(context);
    return;
  }
  if (context.media)
    for (const VoiceId voice : voices_) context.media->StopVoice(voice);
  voices_.clear();
  if (finish && context.renderer) {
    time_ = asset_.duration;
    Apply(context, false);
    End(context);
    return;
  }
  playing_ = false;
  messages_.emplace_back("CinematicEnded", CinematicName(path_));
  RestoreAnimations(context);
  if (context.renderer) context.renderer->cameraOverride = {};
}

void CinematicPlayer::Reset(NativeScriptSceneContext &context) {
  if (context.media)
    for (const VoiceId voice : voices_) context.media->StopVoice(voice);
  RestoreAnimations(context);
  if (context.renderer) context.renderer->cameraOverride = {};
  *this = {};
}

void CinematicPlayer::SendMessages(NativeScriptSceneContext &context) {
  // A handler may start another cinematic, which queues messages again; those
  // go out next frame.
  const auto messages = std::move(messages_);
  messages_.clear();
  if (!context.scripts) return;
  for (const auto &[text, argument] : messages) {
    context.messageText = text;
    context.messageArgument = argument;
    context.scripts->DispatchMessage(0, 0);
  }
  context.messageText.clear();
  context.messageArgument.clear();
}

void CinematicPlayer::Update(NativeScriptSceneContext &context, float deltaSeconds) {
  if (!context.renderer) return;
  if (leaving_ && (!context.flow || !context.flow->Leaving())) {
    // The next scene could not be opened: back to this one.
    leaving_ = false;
    RestoreAnimations(context);
    context.renderer->cameraOverride = {};
  }
  if (playing_) {
    const bool held = context.input && (context.input->submit || context.input->jump);
    const bool skip = asset_.skippable && (skipRequested_ || (held && !skipHeld_));
    skipHeld_ = held;
    skipRequested_ = false;
    if (skip) {
      Stop(context, true);
    } else {
      // A frame that took long (loading) must not swallow the first seconds.
      const float dt =
          std::isfinite(deltaSeconds) ? std::clamp(deltaSeconds, 0.0f, 0.1f) : 0.0f;
      if (!first_) time_ = std::min(time_ + dt, asset_.duration);
      first_ = false;
      Apply(context, true);
      if (time_ >= asset_.duration) End(context);
    }
  } else if (leaving_) {
    ApplyCamera(context); // the tracked object may still move
  }
  SendMessages(context);
}

ScreenOverlay CinematicPlayer::Overlay() const {
  if (!Holding()) return {};
  ScreenOverlay overlay = EvaluateCinematicOverlay(asset_, time_);
  overlay.showSkip = playing_ && asset_.skippable && time_ > 0.5f;
  return overlay;
}

// ---- Host entry points ------------------------------------------------------

void StartSceneRuntime(NativeScriptSceneContext &context) {
  if (context.flow) PlaySceneCinematic(context, context.flow->Current());
  if (context.cinematic) context.cinematic->Update(context, 0.0f);
}

bool UpdateSceneRuntime(NativeScriptSceneContext &context, float gameDelta,
                        float realDelta) {
  if (!context.renderer) return false;
  context.fader.Update(*context.renderer, gameDelta, realDelta);
  if (context.dialog && context.scripts) {
    for (const DialogEvent &ev : context.dialog->TakeEvents()) {
      context.messageText = ev.name;
      context.messageArgument = ev.arg;
      context.scripts->DispatchMessage(ev.sender, 0);
    }
    context.messageText.clear();
    context.messageArgument.clear();
  }
  if (context.cinematic) context.cinematic->Update(context, gameDelta);
  if (!context.flow) return false;
  context.flow->Update(realDelta);
  if (!context.flow->SwitchDue() || !SwitchScene(context)) return false;
  PlaySceneCinematic(context, context.flow->Current());
  // Its first picture is already up when the fade opens.
  if (context.cinematic) context.cinematic->Update(context, 0.0f);
  return true;
}

void StopSceneRuntime(NativeScriptSceneContext &context) {
  if (context.cinematic) context.cinematic->Reset(context);
  if (context.flow) context.flow->Reset({});
}

bool RequestScene(NativeScriptSceneContext &context, const std::string &scene,
                  float fadeSeconds) {
  if (!context.flow) return false;
  std::string error;
  const std::string path = FindScene(context.projectRoot, scene, &error);
  if (path.empty()) {
    Say(context, "[ERROR] [Scenes] LoadScene: " + error);
    return false;
  }
  context.flow->Request(path, fadeSeconds);
  return true;
}

bool RunSceneAction(NativeScriptSceneContext &context, const std::string &action) {
  const auto argument = [&](const char *prefix) -> const char * {
    const std::string p = prefix;
    return action.rfind(p, 0) == 0 ? action.c_str() + p.size() : nullptr;
  };
  constexpr float kFade = 0.4f;
  if (const char *scene = argument("LoadScene:")) {
    RequestScene(context, scene, kFade);
  } else if (action == "ReloadScene") {
    if (context.flow) RequestScene(context, context.flow->Current(), kFade);
  } else if (const char *name = argument("PlayCinematic:")) {
    if (context.cinematic) context.cinematic->Play(context, name);
  } else if (action == "QuitGame") {
    context.quitRequested = true;
  } else {
    return false;
  }
  return true;
}

MovementInput RuntimeMovementInput(const NativeScriptSceneContext &context,
                                   const MovementInput &input) {
  if (context.cinematic && context.cinematic->LocksPlayer()) return {};
  return input;
}

ScreenOverlay RuntimeOverlay(const NativeScriptSceneContext &context) {
  ScreenOverlay overlay;
  if (context.cinematic) overlay = context.cinematic->Overlay();
  if (context.flow && context.flow->Fade() > overlay.fade) {
    overlay.fade = context.flow->Fade();
    overlay.fadeColor = context.flow->Color();
  }
  if (overlay.fade >= 1.0f) overlay.showSkip = false;
  return overlay;
}

} // namespace ilmeee
