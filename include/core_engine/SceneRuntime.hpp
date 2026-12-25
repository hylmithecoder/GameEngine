#pragma once
// Scene changes and cinematics while the game runs. Shared by the editor's
// Play mode and IlmeeePlayer, so a built game behaves like the editor.
//
// Host order per frame, after ScriptSceneEndFrame and before
// SceneRenderer::UpdateAnimations: UpdateSceneRuntime(context, gameDt, dt).
// It plays the cinematic (camera override, objects, sounds, events) and, once
// the screen is covered, replaces the scene.

#include "AudioEngine.hpp"
#include "Cinematic.hpp"
#include "MovementScript.hpp"
#include "SceneFlow.hpp"
#include "SkeletalAnimation.hpp"
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ilmeee {
struct NativeScriptSceneContext;

class CinematicPlayer {
public:
  // `ref`: name under cinematics/ or project-relative path. Replaces the
  // cinematic that plays. False (logged) when it cannot be loaded.
  bool Play(NativeScriptSceneContext &context, const std::string &ref);
  // `finish`: as if it had played to the end (final object poses, remaining
  // events, next scene). Otherwise it just ends here.
  void Stop(NativeScriptSceneContext &context, bool finish);
  // Forgets everything and gives camera and animations back (Play stopped,
  // or the scene is being replaced).
  void Reset(NativeScriptSceneContext &context);
  void Update(NativeScriptSceneContext &context, float deltaSeconds);
  // The on-screen Skip button; handled by the next Update.
  void RequestSkip() { skipRequested_ = true; }

  bool IsPlaying() const { return playing_; }
  bool LocksPlayer() const { return Holding() && asset_.lockPlayer; }
  bool HidesUi() const { return Holding() && asset_.hideUi; }
  ScreenOverlay Overlay() const;
  float Time() const { return time_; }
  const std::string &Path() const { return path_; }

private:
  // Playing, or over but keeping the last picture until the next scene is up.
  bool Holding() const { return playing_ || leaving_; }
  // Object poses at `time_` plus every cue after `last_` up to `time_`.
  void Apply(NativeScriptSceneContext &context, bool withAudio);
  void ApplyCamera(NativeScriptSceneContext &context);
  void End(NativeScriptSceneContext &context);
  void RestoreAnimations(NativeScriptSceneContext &context);
  void SendMessages(NativeScriptSceneContext &context);

  Cinematic asset_;
  std::string path_;
  float time_ = 0.0f, last_ = -1.0f;
  bool playing_ = false, leaving_ = false;
  bool first_ = false;       // shows time 0 before the clock starts
  bool skipRequested_ = false, skipHeld_ = false;
  std::vector<VoiceId> voices_;
  std::map<uint64_t, AnimationComponent> animations_; // before the cues
  std::vector<std::pair<std::string, std::string>> messages_;
};

// Play started: call after flow->Reset(scene) and the scripts' Start. Plays
// that scene's Play On Start cinematic.
void StartSceneRuntime(NativeScriptSceneContext &context);
// True when the scene was replaced during this call.
bool UpdateSceneRuntime(NativeScriptSceneContext &context, float gameDelta,
                        float realDelta);
// Play stopped; call before ScriptSceneRestore.
void StopSceneRuntime(NativeScriptSceneContext &context);

// Opens a scene by name or path after a fade. False (logged) if missing.
bool RequestScene(NativeScriptSceneContext &context, const std::string &scene,
                  float fadeSeconds);
// Button actions "LoadScene:<name>", "ReloadScene", "PlayCinematic:<name>"
// and "QuitGame". False: not one of these.
bool RunSceneAction(NativeScriptSceneContext &context, const std::string &action);
// What movement gets to see: nothing while a cinematic holds the player.
MovementInput RuntimeMovementInput(const NativeScriptSceneContext &context,
                                   const MovementInput &input);
// Cinematic bars, subtitle and fades plus the scene-change fade.
ScreenOverlay RuntimeOverlay(const NativeScriptSceneContext &context);

} // namespace ilmeee
