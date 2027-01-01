#pragma once
#include "IlmeeeScene.hpp"
#include "MovementScript.hpp"
#include "NativeScripts.hpp"
#include "ParamFader.hpp"
#include <filesystem>
#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>
class SceneRenderer;
namespace ilmeee {
class MediaSystem;
class DialogSystem;
class PhysicsSystem;
class SceneFlow;
class CinematicPlayer;
struct GameUI;
struct NativeScriptSceneContext {
  SceneRenderer *renderer = nullptr;
  const MovementInput *input = nullptr;
  MediaSystem *media = nullptr; // Audio/Video Play and Stop
  std::function<void(const std::string &)> log;
  GameUI *ui = nullptr;            // Canvas elements (UiGameObject)
  DialogSystem *dialog = nullptr;  // DialogGameObject commands
  PhysicsSystem *physics = nullptr; // PhysicsGameObject + trigger/collision events
  uint32_t previousKeys = 0;       // for IsKeyPressed; see ScriptSceneEndFrame
  std::bitset<256> previousKeySet; // same, for every keyboard key / mouse button

  // --- Instantiate / Destroy (API 8) ---
  NativeScripts *scripts = nullptr;    // runs the scripts of spawned copies
  MovementSystem *movement = nullptr;  // follows renumbered meshes
  std::filesystem::path projectRoot;   // prefab paths are relative to this
  // Editor: snapshot the scene at ScriptSceneBeginPlay so
  // ScriptSceneRestore can undo spawns and destroys on Stop.
  bool recordForRestore = false;
  // After meshes were removed (old -> new index, -1 removed), e.g. to fix
  // the editor's selection.
  std::function<void(const std::vector<int> &)> onMeshesRemoved;

  // Runtime state, reset by ScriptSceneBeginPlay.
  std::vector<uint64_t> pendingDestroy; // removed by ScriptSceneEndFrame
  std::unordered_map<std::string, std::shared_ptr<const IlmeeeScene>> prefabs;
  std::unordered_set<std::string> failedPrefabs; // warned once per Play
  std::unordered_set<std::string> characterWarnings; // same, clips/expressions
  std::vector<uint64_t> playOrder;               // objectIds at Play start
  IlmeeeScene playSnapshot;                      // recordForRestore only
  size_t spawnedCount = 0;                       // Instantiate calls that worked

  // --- API 9 (reset by ScriptSceneBeginPlay unless noted) ---
  // Hosts multiply the frame's dt by timeScale for movement, physics,
  // animation and scripts, and store the raw dt in unscaledDeltaTime.
  float timeScale = 1.0f;
  float unscaledDeltaTime = 0.0f;
  int cursorMode = 0;          // script::CursorMode; hosts apply it each frame
  bool quitRequested = false;  // hosts stop Play / close the game
  std::string messageText, messageArgument; // the message being delivered
  // Writable per-game folder (set by the host before Play; kept).
  std::filesystem::path dataDir;
  std::string dataDirText;
  std::map<std::string, std::string> prefs; // loaded lazily from dataDir
  bool prefsLoaded = false, prefsDirty = false;

  // --- API 11: scene changes and cinematics (see SceneRuntime.hpp) ---
  SceneFlow *flow = nullptr;
  CinematicPlayer *cinematic = nullptr;
  // After a scene change: its project-relative path and whether it has a
  // Canvas (`ui` is empty otherwise). Called before its scripts start.
  std::function<void(const std::string &scene, bool hasCanvas)> onSceneSwitched;
  // Optional: provides a scene instead of its file. The editor returns the
  // scene being edited, so a reload during Play shows unsaved changes too.
  std::function<bool(const std::string &scene, IlmeeeScene &out)> readScene;
  // Set by a scene change, cleared by ScriptSceneBeginPlay: Stop then
  // rebuilds the edited scene from the Play-start snapshot.
  bool sceneSwitched = false;

  // --- API 13: fades of named settings; see ParamFader.hpp ---
  ParamFader fader;
};
script::HostApi ScriptSceneHost(NativeScriptSceneContext &context);
// Call when Play starts, before NativeScripts::Start: clears the runtime
// state above and (recordForRestore) snapshots the scene.
void ScriptSceneBeginPlay(NativeScriptSceneContext &context);
// Dispatches OnTriggerEnter/Stay/Exit and OnCollisionEnter/Stay/Exit from
// the latest PhysicsSystem contacts to active scripts.
void ScriptSceneDispatchPhysics(NativeScriptSceneContext &context,
                                NativeScripts &scripts);
// Hands SceneRenderer::finishedAnimations to the scripts of each object
// (OnAnimationFinished). Call right after SceneRenderer::UpdateAnimations.
void ScriptSceneDispatchAnimations(NativeScriptSceneContext &context);
// Call once per frame after the scripts' Update so IsKeyPressed sees edges.
// Also removes the objects scripts destroyed this frame.
void ScriptSceneEndFrame(NativeScriptSceneContext &context);
// Removes objects destroyed during this frame now (EndFrame calls this).
void ScriptSceneFlushDestroyed(NativeScriptSceneContext &context);
// Editor, after Play stopped (scripts already stopped): removes everything
// spawned during Play, brings back destroyed scene objects, and restores
// the original object order. Returns true if the scene structure changed.
bool ScriptSceneRestore(NativeScriptSceneContext &context);
// Writes changed PlayerPrefs to dataDir/prefs.txt (hosts call it on Stop /
// exit; scripts via SavePrefs). True when nothing needed saving or it worked.
bool ScriptSceneSavePrefs(NativeScriptSceneContext &context);
std::vector<ScriptOwner> ScriptSceneOwners(SceneRenderer &renderer, GameUI *ui = nullptr);
} // namespace ilmeee
