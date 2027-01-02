#include "../core_engine/Builder.hpp"
#include "../core_engine/EditorSessionHistory.hpp"
#include "../core_engine/GameBuilder.hpp"
#include "../core_engine/xr/XrSimulator.hpp"
#include "../core_engine/net/MessageBus.hpp"
#include "../core_engine/DeviceMonitor.hpp"
#include "../core_engine/net/AcpClient.hpp"
#include "../core_engine/net/McpServer.hpp"
#include "../core_engine/net/CollabClient.hpp"
#include "../core_engine/net/CollabFileSync.hpp"
#include "../core_engine/Process.hpp"
#include "../core_engine/CollabCodec.hpp"
#include "../core_engine/VoiceChat.hpp"
#include "../core_engine/SceneRenderer.hpp"
#include "../core_engine/GameUI.hpp"
#include "../core_engine/DialogSystem.hpp"
#include "../core_engine/MediaSystem.hpp"
#include "../core_engine/MovementScript.hpp"
#include "../core_engine/NativeScriptScene.hpp"
#include "../core_engine/SceneRuntime.hpp"
#include "../core_engine/SceneLoader.hpp"
#include "../core_engine/core_editor/panels/PanelManager.hpp"
#include "../vulkan/vulkanhandler.hpp"
#include "HandlerProject.hpp"
#include "SvgIconManager.hpp"
#include "VideoPlayer.hpp"
#include "ViewportGizmo.hpp"
#include "assets.hpp"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#if defined(__linux__) && !defined(__ANDROID__)
#include <glib.h>
#include <gtk/gtk.h>
#endif
#include <atomic>
#include <list>
#include <memory>
#include <mutex>
#include <set>
#include <sys/types.h>
#include <thread>
#include <unordered_set>
#include <vector>
#define IMGUI_HAS_DOCK
#define IMGUI_HAS_VIEWPORT
using namespace ImGui;
using namespace Debug;

#include "../vulkan/VulkanBase.hpp"

// Asset reference as stored in the scene: relative to the project when the
// file is inside it, absolute otherwise (HandlerChildWindow.cpp).
std::string ProjectMediaPath(const std::string &project,
                             const std::string &source);

class AnimationEditor;
class CharacterCreatorPanel;
class EnvironmentCreatorPanel;
class PropInspector;
class CinematicEditor;
// Pitch / filter / reverb rows (EffectsPanel.cpp). `done` is set when an edit
// is finished and worth an Undo step.
bool AudioFxEditor(ilmeee::AudioFx &fx, bool &done);

class MainWindow : public vkhandler::VulkanBase {
  friend class AnimationEditor;
  friend class CharacterCreatorPanel;
  friend class EnvironmentCreatorPanel;
  friend class PropInspector;
  friend class CinematicEditor;
private:
  std::unique_ptr<AnimationEditor> animationEditor;
  std::unique_ptr<CharacterCreatorPanel> characterCreator;
  std::unique_ptr<EnvironmentCreatorPanel> environmentCreator;
  std::unique_ptr<PropInspector> propInspector;
  std::unique_ptr<CinematicEditor> cinematicEditor;
  bool showSecondary;

  bool showConfirmDialog(const char *message, const char *title);
  void set_window_icon();
  void setTheme(bool dark);
  bool openVideo(const char *filePath);
  bool updateVideoFrame();
  bool updateVideoFrameWithVulkan();
  bool openAudio();
  void updateAudio();
  void updateMedia();
  void updateMediaFixedGlitch();
  void renderVideoPlayer();
  void set_extension_icon();
  void renderVideoFrame();
  void LoadGameUiForProject();
  void RenderGameUiEditor();
  void EnsureSceneLoaded();
  bool BindUiImageAsset(int index, const std::string &sourcePath);
  void CreateUiImageAsset(const std::string &sourcePath, float x, float y);
  void set_mainbackground();

  VulkanHandler vulkanHandler;
  ilmeee::GameUI gameUi = ilmeee::DefaultGameUI();
  std::string gameUiScene; // project + scene path `gameUi` was loaded for
  std::string loadedSceneProject;
  bool hasGameUiCanvas = false;
  ilmeee::GameUI gameUiBeforePlay; // restored on Stop
  bool hasCanvasBeforePlay = false;

  // ---- Scenes (SceneManager.cpp) -------------------------------------------
  // Several scenes per project (<project>/scenes/*.ilmeeescene), one open at a
  // time. Opening another one goes through RequestOpenScene, which asks about
  // unsaved changes and is carried out by UpdateSceneManager between frames.
  // In a collab room it does not ask: the scene is saved and stays shared.
  // Paths are project-relative ("scenes/level2.ilmeeescene").
  ilmeee::SceneFlow sceneFlow;           // scene changes while playing
  ilmeee::CinematicPlayer cinematicPlayer;
  std::string playCinematic;             // played once Play started
  ilmeee::IlmeeeScene playScene;         // edited scene at Play start, with UI
  std::string playScenePath;
  std::string savedSceneBytes;           // what the open scene looked like saved
  std::string pendingScene;              // scene asked for, "" = none
  bool pendingSceneAsk = false;          // its save/discard dialog is up
  bool pendingSceneGo = false;           // answered: open it on the next update
  bool newSceneDialog = false, newSceneCopy = false;
  char newSceneName[65] = "";
  std::string newSceneError;
  std::string SceneRelPath(const std::string &absolute) const;
  std::string CurrentSceneRel() const;
  std::string SceneFilePath(const std::string &rel) const;
  ilmeee::IlmeeeScene CaptureEditedScene();
  bool SceneDirty();
  void MarkSceneSaved();
  void RequestOpenScene(const std::string &rel);
  // Replaces the open scene without asking. False (with `error`): unreadable,
  // the open scene stays.
  bool OpenSceneFile(const std::string &rel, std::string &error,
                     ilmeee::SceneLoadReport *report = nullptr);
  // Puts `scene` on screen as the scene file `rel`; collab is not touched.
  ilmeee::SceneLoadReport ShowScene(const std::string &rel,
                                    const ilmeee::IlmeeeScene &scene);
  // Creates scenes/<name>.ilmeeescene; `copy` = of what is open now.
  bool CreateSceneFile(const std::string &name, bool copy, std::string &rel,
                       std::string &error);
  bool SetStartScene(const std::string &rel);
  void UpdateSceneManager();
  void RenderSceneDialogs();
  void RenderScenePicker(); // combo at the top of the Hierarchy
  void RenderSceneMenuItems();
  // Play mode: what the shared scene runtime needs from the editor.
  void BeginSceneRuntime();
  void EndSceneRuntime();
  // Runs a Canvas button's action; true when it was a built-in one.
  bool RunGameUiAction(const std::string &action);
  void DrawGameOverlay(ImVec2 origin, ImVec2 size);
  ilmeee::DialogSystem dialogSystem;
  // -1 = world object/none, -2 = Canvas, >=0 = UI child index.
  int selectedUiElement = -1;
  bool focusGameTab = false;
  bool focusSceneTab = false;
  ilmeee::MovementInput gameMovementInput;
  ilmeee::MovementSystem movementSystem;
  ilmeee::PhysicsSystem physicsSystem;
  ilmeee::NativeScripts nativeScripts;
  ilmeee::NativeScriptSceneContext nativeScriptContext;
  std::string nativeScriptsProject;
  void RenderNativeScriptInspector(size_t meshIndex);
  void RenderNativeScriptAddMenu(size_t meshIndex);
  void RenderNativeScriptBindings(std::vector<ilmeee::NativeScriptBinding> &bindings);
  void RenderNativeScriptChoices(std::vector<ilmeee::NativeScriptBinding> &bindings);
  // One Inspector widget per script value; recurses into List items.
  bool RenderScriptValueField(ilmeee::ScriptValue &value, const char *label,
                              bool &finished);
  bool RenderScriptObjectField(uint64_t &object, const char *label);
  // .ilmeeeasset picker (combo + drag from Explorer) for AssetRef<T> fields;
  // `assetClass` empty accepts any ScriptableObject.
  bool RenderScriptPrefabField(std::string &path, const char *label);
  bool RenderScriptAssetField(std::string &path, const std::string &assetClass,
                              const char *label);
  // Data assets (ScriptableObject): Explorer "Create > Data Asset" menu and
  // the Inspector shown while a .ilmeeeasset is selected in the Explorer.
  void RenderCreateDataAssetMenu(const std::string &folder);
  bool UpdateInspectedDataAsset(); // true while a data asset is inspected
  void RenderDataAssetInspector();
  std::string inspectedDataAsset;          // absolute path, empty = none
  std::unordered_set<std::string> lastExplorerSelection;
  int dataAssetMeshSelection = -1, dataAssetUiSelection = -1;
  // Combo listing the Canvas elements; true when `objectId` changed.
  bool UiElementCombo(const char *label, uint64_t &objectId);
  void RenderDialogInspector(size_t meshIndex);
  // Adds the Box / Text / Name / Talk-button elements `d` is missing.
  void CreateDialogUi(ilmeee::DialogComponent &d);
  // Audio Source / Video Player playback (Play mode + editor posters).
  ilmeee::MediaSystem media;
  bool gameWasStopped = true;

  // Vulkan members are now inherited from VulkanBase (ctx, window, etc.)

  bool fullscreen;
  bool darkTheme;
  int currentTab;

  // Object properties for Inspector
  char objectName[64] = "Player";
  float position[3] = {0.0f, 0.0f, 0.0f};
  float rotation[3] = {0.0f, 0.0f, 0.0f};
  float scale[3] = {1.0f, 1.0f, 1.0f};
  // Surface (submesh) clicked in the viewport, targeted by the Inspector's
  // per-surface texture binding. -1 = none yet.
  int selectedSurface = -1;
  EditorSessionHistory editorSessionHistory;
  ilmeee::TransformGizmoState transformGizmo;
  // Press-and-drag on an object in the Scene view.
  ilmeee::ObjectDragState objectDrag;
  // Pressing a child of the selected object drags the selection; released
  // without dragging, it selects the child instead. -1 = nothing waiting.
  int clickSelectMesh = -1, clickSelectSurface = -1;
  void SelectMesh(size_t index, int surface);
  // First free name: `base`, `base 1`, ... (selection is by name). `except`
  // is the mesh that is getting the name.
  std::string UniqueMeshName(const std::string &base, int except = -1) const;
  // 2D / 3D project: work plane, default 2D plane and, with `resetView`, the
  // Scene view the project opens in.
  void ApplyProjectDimension(bool is2D, bool resetView);
  ilmeee::OrientationGizmoState orientationGizmo;
  bool viewportCameraHistoryActive = false;
  // Scene focus (Ctrl+Shift+F, Esc leaves): the mouse is captured and flies
  // the editor camera without holding the right button; WASD/QE move from
  // anywhere. Mouse motion comes from raw SDL events (relative mode keeps
  // ImGui's cursor still), summed here until the Scene window reads them.
  bool sceneFocusMode = false;
  float sceneFocusDX = 0.0f, sceneFocusDY = 0.0f, sceneFocusWheel = 0.0f;
  // Left button from raw SDL events too (ImGui has NoMouse meanwhile): held on
  // the object under the crosshair, it carries it (see ObjectCarry).
  bool sceneFocusLmbDown = false, sceneFocusLmbPressed = false;
  ilmeee::ObjectCarryState objectCarry;
  // Ends a carry where the object is now (leaving focus mode, Play...).
  void DropObjectCarry();
  void SetSceneFocusMode(bool on);
  // Script cursor mode (API 9) during Play: hidden / locked mouse look.
  // Esc releases a locked cursor; clicking the Game view locks it again.
  void ApplyGameCursor();
  int appliedGameCursor = 0;
  bool gameCursorEscaped = false;
  bool gameViewHovered = false;
  float gameLockDX = 0.0f, gameLockDY = 0.0f;
  static constexpr float MIN_PANEL_WIDTH = 100.0f;
  float explorerSplitPosition = 200.0f;

  int audioStream = -1;
  int videoStream = -1;
  AVCodecContext *audioCodecContext = nullptr;
  AVChannelLayout audioChannelLayout;
  SDL_AudioDeviceID audioDeviceID = 0;
  SDL_AudioStream *sdlAudioStream = nullptr;
  SDL_AudioSpec audioSpec;
  SDL_Texture *convertFrameToTexture(AVFrame *frame, SDL_Renderer *renderer,
                                     SwsContext *swsCtx);

  // void InitRocket();
  // void LoadDocument(const char* url);
  VideoPlayer *videoPlayer; // Assuming VideoPlayer is a class that handles
                            // video playback

public:
  MainWindow(const char *title, int width = 1280, int height = 720);
  ~MainWindow();

  SceneRenderer *sceneRenderer = nullptr;
  HandlerProject projectHandler;

  // Standalone-debug fallback selector. When true and no project is
  // loaded, RenderSceneWindow boots a 2D sprite scene (testimage.png)
  // instead of the default 3D OBJ. Set by --2d CLI flag; ignored once
  // a project is opened.
  bool debug2D = false;

  // Modular editor panels (new architecture). Existing Render*Window
  // members are still rendered directly; over time they should be
  // migrated to Panel subclasses and registered here.
  Ilmeee::PanelManager panelManager;
  Ilmeee::Builder builder;
  SvgIconManager svgIcons;
  TextureData backgroundTexture;
  Color backgroundColor;
  SwrContext *swrContext = nullptr;
  bool isOnlyAudio = false;
  bool isOnlyRenderImage = false;
  bool firstOpenProject;
  int currentBgInt = 0;
  Assets assets;
  float volume = 1.0f;
  bool isBackgroundChanged = false;
  bool isBackgroundActived = false;
  bool isLoadScene = false;
  bool showExplorer = true;
  bool showInspector = true;
  bool showScene = true;
  bool showConsole = true;
  bool focusOutputTab = false;
  bool showHierarchy = true;
  bool showAnimation = true;
  bool showCinematic = false;
  void RenderCinematicWindow(); // CinematicEditor.cpp
  void OpenCinematic(const std::string &path);
  void RenderAnimationWindow();
  void OpenAnimationEditor(size_t meshIndex);
  void OpenAnimationController(size_t meshIndex);
  void RenderAnimationInspector(size_t meshIndex);
  void RenderSpringBoneInspector(size_t meshIndex);
  // 3D Character Creator window (CharacterCreatorPanel.cpp), made on first use.
  CharacterCreatorPanel &CharacterCreator();
  // Procedural Environment & Prop Generator window (EnvironmentCreatorPanel.cpp).
  EnvironmentCreatorPanel &EnvironmentCreator();
  // Parameters of the selected generated prop, in the Inspector.
  PropInspector &PropEditor();
  void OpenMotionPreview(const std::string &path);
  void RenderMotionLibrary();
  string currentFilter = "";
  vector<string> logFromIlmeeeEditor = {
      "Welcome to Ilmeee Editor", "This is a log message",
      "You can see logs here", "Enjoy your game dev experience!"};
  std::vector<std::string> messages;
  std::mutex messagesMutex;
  static const size_t MAX_MESSAGES = 1000;
  // Owned by ApplicationManager; null until it is wired in, and again once
  // shutdown has torn the bus down. Polled once per frame in OnUpdate().
  ilmeee::net::MessageBus *ipcBus = nullptr;
  ilmeee::net::McpServer *mcpServer = nullptr;
  ilmeee::net::json HandleMcpTool(const std::string &name,
                                  const ilmeee::net::json &arguments);
  // Collider wireframes of the Scene view: shown now, remembered for this user.
  void SetColliderGizmos(const ilmeee::ColliderGizmoSettings &settings);
  void RenderColliderGizmoControls(const ImVec4 &onBg, const ImVec4 &onIcon);
  ilmeee::net::json HandleMcpEffectsTool(const std::string &name,
                                         const ilmeee::net::json &args);
  // {name: value} settings of `object` (0 = scene), all or nothing; returns
  // an error text. McpEffects.cpp.
  std::string ApplyMcpSettings(uint64_t object, const std::string &prefix,
                               const ilmeee::net::json &values, float duration,
                               int easing);
  // Parameters, randomizing and presets of generated props. McpProps.cpp.
  ilmeee::net::json HandleMcpPropTool(const std::string &name,
                                      const ilmeee::net::json &args);
  ilmeee::net::json HandleMcpCharacterTool(const std::string &name,
                                           const ilmeee::net::json &args,
                                           size_t mesh);
  void HandleMcpToolAsync(const std::string &name,
                          const ilmeee::net::json &arguments,
                          ilmeee::net::McpServer::AsyncReply reply);
  ilmeee::net::json HandleMcpResourceList();
  ilmeee::net::json HandleMcpResourceRead(const std::string &uri);
  void StepSpectatorCapture(float deltaTime);
  void CancelMcpAsyncJobs();

  struct SpectatorCaptureJob {
    bool active = false;
    ilmeee::net::McpServer::AsyncReply reply;
    std::string viewMode = "editor";
    int targetIndex = -1;
    glm::vec3 camPos{0.0f};
    glm::vec3 camForward{0.0f, 0.0f, -1.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float distance = 0.0f;
    bool hasDistance = false;
    float fov = 60.0f;
    bool overlays = true;
    bool applyBloom = false;
    bool applyPostProcess = false;
    bool drawBoxes = false;
    int width = 640;
    int height = 360;
    int totalFrames = 1;
    float duration = 1.5f;
    float fps = 6.0f;
    std::string saveAbsPath;
    std::string saveRelPath;
    std::string gifAbsPath;
    std::string gifRelPath;
    std::string visionFormat = "sheet";
    float elapsed = 0.0f;
    float nextCaptureTime = 0.0f;
    glm::vec3 lastPos{0.0f};
    glm::vec3 lastFwd{0.0f, 0.0f, -1.0f};
    float lastFov = 60.0f;
    float lastYaw = 0.0f;
    float lastPitch = 0.0f;
    glm::mat4 lastViewProj{1.0f};
    std::vector<std::vector<unsigned char>> frames;
    std::vector<float> frameTimes;
  } spectatorCapture;
  bool PrepareSpectatorJob(const ilmeee::net::json &args,
                           SpectatorCaptureJob &job, std::string &error);
  bool CaptureSpectatorFrame(SpectatorCaptureJob &job, std::string &error);
  ilmeee::net::json BuildSpectatorReport(const SpectatorCaptureJob &job);
  ilmeee::net::json FinishSpectatorCapture(SpectatorCaptureJob &job);
  void StartAnimationPreviewAsync(const ilmeee::net::json &args,
                                  ilmeee::net::McpServer::AsyncReply reply);
  std::thread mcpPreviewThread;
  std::atomic<bool> mcpPreviewRunning{false};
  // list_components / add_component / remove_component (McpTools.cpp).
  ilmeee::net::json HandleMcpComponentTool(const std::string &name,
                                           const ilmeee::net::json &arguments);
  ilmeee::net::json McpComponentList(size_t index);
  // Ask the engine process to run its scene picker (File > Load Scene).
  void RequestEngineSceneLoad();
  // list<string> currentName = {"Shiroko", "Shun_Small"};

  enum CurrentBackground {
    Shiroko,
    Shun_Small,
    Hanako_Swimsuit,
    Background_Count
  };
  CurrentBackground currentBg = static_cast<CurrentBackground>(currentBgInt);
  const char *backgroundOptions[3] = {"Shiroko", "Shun (Small)",
                                      "Hanako (Swimsuit)"};
  GLuint blurFBO, blurTexture;
  int screenWidth, screenHeight;
  int blurWidth = screenWidth / 4;
  int blurHeight = screenHeight / 4;

  bool processVideoPacket(AVPacket *pkt);
  void processAudioPacket(AVPacket *pkt);
  void HandleUpdateBackground(CurrentBackground currentBg);
  // Lifecycle overrides from VulkanBase
  void OnInit() override;
  void OnUpdate(float deltaTime) override;
  void OnRender(VkCommandBuffer cmd) override;
  void OnEvent(const SDL_Event &event) override;
  void OnCleanup() override;
  void OnFatalError(const std::string &reason) override;
  void OnResize(int width, int height) override;
  void log(const char *message);
  // Explorer draws from this copy of projectHandler.rootAsset, refreshed only
  // when the tree is rebuilt (copying the whole tree every frame was the
  // editor's biggest CPU cost). A copy, not a reference: file actions inside
  // the tree view may rebuild rootAsset while it is being drawn.
  HandlerProject::AssetFile explorerTree;
  uint64_t explorerTreeVersion = ~0ull;
  void RenderExplorerWindow(const HandlerProject::AssetFile &projectRoot,
                            const HandlerProject::AssetFile &assetFolder,
                            const std::string &assetPath, bool isOpenProject);
  void RenderInspectorWindow();
  void RenderConsoleWindow();
  void RenderMenuBar();
  void HandleBackground(const ImVec2 &windowPos, const ImVec2 &windowSize);
  void HandleSearch();
  void RenderViewportToolbar();
  void RenderGameViewport();
  void HandleViewportInteraction(ImVec2 viewportPos, ImVec2 viewportSize);
  void RenderSceneWindow();
  void RenderHierarchyWindow();

  // ---- Game build (Build menu + Console > Build tab) -------------------
  // Saves the scene, then builds <project>/build/<linux|windows|android>/<Game> on a
  // worker thread; with runWhenDone the game is started once it succeeds
  // (Android: installed on the USB device with adb, logcat streamed back).
  // vr: run it with --vr (see PlayInVr).
  void StartGameBuild(bool runWhenDone, bool vr = false);
  void LaunchBuiltGame(bool vr = false);
  // Per frame: pick up a finished build, start the game, reap it on exit.
  void PollGameBuild();
  void RenderBuildMenu();
  void RenderBuildTab();
  void PushBuildLog(const std::string &line);
  // One line of the running game's output: telemetry to the Device Monitor,
  // the rest to the Build log and Console.
  void HandleGameOutput(const std::string &line);
  // Windows > Device Monitor: live FPS/frame time/RAM of the game started
  // with Run (desktop or the phone), plus device and battery state.
  void RenderDeviceMonitorWindow();
  // ---- VR (XrPanel.cpp) ----
  // Starts the simulator if wanted, then the game in the headset; `build`
  // makes a new desktop build first.
  void PlayInVr(bool build);
  bool StartXrSimulator();
  void UpdateXr(); // per frame
  void RenderXrPanel();
  ilmeee::XR::XrSimulator xrSimulator;
  std::vector<std::string> xrLog;
  bool showXrPanel = false;
  bool vrUseSimulator = true;
  bool vrKeyboardMouse = true;
  bool vrLaunchPending = false; // the game waits for the simulator
  bool lastGameVr = false;      // the running game was started with --vr
  void RenderLightingMenu();   // LightingPanel.cpp
  void RenderLightingWindow();
  ilmeee::DeviceMonitor deviceMonitor;
  bool showDeviceMonitor = false;
  bool showLighting = false;
  void RenderAudioMixerWindow(); // EffectsPanel.cpp
  bool showAudioMixer = false;

  // ---- Character panel (CharacterPanel.cpp) ----
  // Windows > Character: blend shape sliders, expression presets and clip
  // crossfades of the selected character, shown live in the viewport. While
  // the editor is stopped this is a preview: nothing is saved with the scene
  // until "Use as Starting Face".
  struct CharacterPreview {
    uint64_t target = 0;  // object with an unsaved face / running clip
    bool body = false;    // its animation is being stepped
    bool fromPanel = false; // ends with the selection or the window
  };
  struct CharacterPanelState {
    char filter[64] = {};
    char presetName[128] = {};
    std::string clip, message;
    float faceSeconds = 0.3f, fadeSeconds = 0.3f;
    int easing = 3; // ilmeee::FaceEasing
    bool loop = true;
    std::vector<std::string> clips, presetFiles;
    std::string listedProject;
    int listedTree = -1;
  };
  CharacterPreview characterPreview;
  CharacterPanelState characterPanel;
  bool showCharacter = false;
  void RenderCharacterWindow();
  void RenderCharacterFace(size_t mesh);
  void RenderCharacterPresets(size_t mesh);
  void RenderCharacterBody(size_t mesh);
  void RefreshCharacterFileLists();
  // Also used by the MCP tools. Begin before changing the runtime face/body
  // of a mesh while stopped; no-op during Play.
  void BeginCharacterPreview(size_t mesh, bool fromPanel, bool body = false);
  void EndCharacterPreview();
  void UpdateCharacterPreview(float deltaTime);
  // Writes the presets file of a mesh; assigns a new one (recording Undo) when
  // it has none yet. `path` "" = assets/expressions/<model>.
  bool SaveCharacterExpressions(size_t mesh, const ilmeee::ExpressionSet &set,
                                std::string path, std::string &error);

  // ---- Realtime collaboration (CollabPanel.cpp) ----------------------------
  // Windows > Realtime Collab: join a room on the realtime server
  // (server/realtime) and edit the scene together. Local edits are diffed
  // against what was last sent/applied per object (objectId) and shipped as
  // ops; remote ops are applied to the scene in server order.
  struct CollabBaseline {
    std::string data; // EncodeEntityData(...).dump() as last sent/applied
    ilmeee::collab::Xform xform;
  };
  std::unique_ptr<ilmeee::net::CollabClient> collab;
  std::unordered_map<uint64_t, CollabBaseline> collabBaseline;
  std::string collabEnvBaseline;
  std::string collabUiBaseline; // Canvas, "" = the room has none
  std::unordered_map<uint64_t, ilmeee::collab::Xform> collabPendingXform; // xform before data
  std::unordered_map<uint64_t, uint64_t> collabOrphans; // child -> parent not here yet
  std::vector<ilmeee::net::CollabOp> collabQueue; // remote ops held during Play
  bool collabResetPending = false; // join state waiting for Play to stop
  bool collabDirty = false;        // an edit was recorded: diff everything
  float collabXformTimer = 0.0f, collabFullTimer = 0.0f, collabPresenceTimer = 0.0f;
  std::string collabLastPresence;
  size_t collabOpsSent = 0, collabOpsApplied = 0;
  bool showCollab = false;
  bool collabSettingsLoaded = false;
  // Joined a LAN server handed over by the Hub (ILMEEE_COLLAB_URL): its URL
  // and token are for this session only, collab.json keeps the online ones.
  bool collabSessionServer = false;
  char collabUrl[256] = {};
  char collabToken[128] = {};
  char collabRoom[64] = {};
  char collabName[64] = {};
  float collabColor[3] = {0.31f, 0.76f, 0.97f};
  bool CollabJoined() const;
  void UpdateCollab(float deltaTime);
  void RenderCollabWindow();
  void StartCollab();
  void StopCollab();
  void CollabSync(bool full);
  void CollabOnJoined(const std::vector<ilmeee::net::CollabOp> &state, bool fresh);
  void CollabApply(const ilmeee::net::CollabOp &op);
  void CollabRebaseline(size_t meshIndex);
  int CollabFindMesh(uint64_t objectId) const;
  void LoadCollabSettings();
  void SaveCollabSettings();

  // Roadmap 22: same workspace online + LAN, revision-aware join, live files.
  // Join compares three versions of every (object, slot): ours (L), the
  // room's (R) and the base (B) = what we saved last time while in a room on
  // THIS server (.ilmeee/collab-base/<server>__<room>.scene.json). The side
  // that did not move since B follows the other one; both moved = conflict,
  // decided in a dialog. No base yet + scenes differ = dialog too.
  std::unique_ptr<ilmeee::net::CollabFileSync> collabFiles;
  bool collabFilesEnabled = true; // Sync project files (saves / imports)
  std::string collabProjectId;
  struct CollabConflict {
    std::string key;
    std::string name;
    bool useRoom = true;
  };
  bool collabMergePending = false; // waiting for the merge dialog
  bool collabMergeNoBase = false;  // first join here: whole-scene choice
  bool collabStopPending = false;  // leave once the client's Poll returned
  bool collabTakeRoom = false;     // the opened scene has no file here yet
  std::vector<ilmeee::net::CollabOp> collabMergeState; // the scene in the room
  std::vector<std::string> collabMergeRoomWins;        // "key\x1fslot" taken from the room
  std::vector<CollabConflict> collabConflicts;
  std::vector<std::string> collabRecentFiles; // last synced files, for the panel
  // Remote objects / surface textures whose asset files have not finished
  // downloading yet; retried once CollabFileSync finishes a download batch.
  struct CollabPendingEntity {
    ilmeee::net::CollabOp op;
    std::string externalPath;
    bool logged = false;
  };
  std::unordered_map<uint64_t, CollabPendingEntity> collabPendingEntities;
  std::unordered_map<uint64_t, std::vector<ilmeee::SurfaceTexture>> collabPendingTextures;
  std::set<std::string> collabDownloadedBatch;
  float collabPendingRefreshTimer = 0.0f;
  // projectHandler.assetTreeVersion last seen: every import / new file
  // rebuilds the asset tree, so a change means "scan + upload now".
  uint64_t collabSeenTreeVersion = 0;
  std::map<std::string, std::string> CollabCaptureEntries();
  std::filesystem::path CollabSceneBasePath(const std::string &scene) const;
  void CollabSaveSceneBase();
  void CollabFinishJoin(const std::vector<std::string> &roomWins);
  void RenderCollabMergeDialog();
  void StartCollabFiles();
  void UpdateCollabFiles();
  void CollabProcessDownloadedFiles(const std::set<std::string> &downloaded);
  void CollabRetryPendingAssets(std::unordered_set<uint64_t> *loadedIds = nullptr);
  void CollabBeginFileWrite();
  void CollabEndFileWrite();
  void CollabKickFiles();
  void CollabOnSceneSaved(const std::string &path);
  void CollabNoteSharedSave(const std::string &path);
  // A room holds every scene of the project (CollabCodec.hpp: one key prefix
  // per scene) and each editor has one of them open. Going to another scene:
  // CollabLeaveScene sends and saves the old one, CollabEnterScene merges the
  // new one with what the room has of it (or puts it into the room).
  struct CollabSceneInfo {
    std::string path, prefix;
    size_t objects = 0;
  };
  std::string collabHomeScene;   // the scene whose keys have no prefix
  std::string collabScenePrefix; // of the open scene
  std::vector<CollabSceneInfo> collabScenes; // cache of CollabScenes()
  uint64_t collabScenesRevision = ~0ull;
  std::set<std::string> collabScenesOpened; // merged since we joined
  const std::vector<CollabSceneInfo> &CollabScenes(); // scenes in the room
  bool CollabHasScene(const std::string &scene);
  bool CollabLeaveScene(std::string &error);
  void CollabEnterScene();
  void CollabResetScene();
  // Scene a peer has open, "" when it does not say anything usable.
  std::string CollabPeerScene(const ilmeee::net::CollabPeer &peer) const;
  std::string CollabWhoIsIn(const std::string &scene) const; // "Ana, Budi"
  std::string CollabKeyPrefix(const std::string &scene) const;
  std::string CaptureCollabCanvas(); // encoded, "" = no Canvas
  void CollabNoteSceneFile(const std::string &scene); // downloaded: see .cpp
  void CollabForgetScene(const std::string &scene);   // its file was deleted
  // Edit locks + live presence (cameras, cursors, selections) of the other
  // editors in the room. The selected object is locked for us while we keep
  // it selected; others queue behind and see the inspector read-only.
  struct CollabPeerView {
    glm::vec3 cursor{0.0f}, camPos{0.0f};
    float yaw = 0.0f, pitch = 0.0f;
    bool hasCursor = false, hasCam = false, primed = false;
  };
  std::unordered_map<uint32_t, CollabPeerView> collabPeerViews;
  std::string collabWantLock;    // key of our selection, "" = none
  bool collabHeldLock = false;   // we held collabWantLock last frame
  float collabLockIdle = 0.0f;   // seconds since our last edit on it
  float collabLockAsk = 0.0f;    // seconds since we last asked for it
  glm::vec3 collabCursor{0.0f};  // our scene cursor (world), for presence
  bool collabCursorValid = false;
  bool collabAutoJoinDone = false; // --collab-room / ILMEEE_COLLAB_ROOM handled
  float collabAutoJoinWait = 0.0f;
  bool collabShowCameras = true, collabShowCursors = true, collabShowSelections = true;
  std::string CollabKeyOf(size_t meshIndex) const;
  std::string CollabPeerName(uint32_t id) const;
  bool CollabLockedByOther(size_t meshIndex) const;
  std::string CollabSubtreeHeldBy(size_t meshIndex) const;
  void UpdateCollabLock(float deltaTime);
  void SendCollabPresence();
  void CollabYieldLock();
  bool RenderCollabInspectorBanner(int meshIndex);
  void DrawCollabHierarchyTag(size_t meshIndex);
  void DrawCollabViewportOverlay(ImVec2 vpMin, ImVec2 vpSize, bool hovered);
  // Chat + voice of the room (CollabChatPanel.cpp): Windows > Collab Chat.
  // Declared after `collab` so it is destroyed first (it talks through it).
  std::unique_ptr<ilmeee::VoiceChat> collabVoice;
  ilmeee::VoiceChat::Settings collabVoiceCfg; // saved in collab.json "voice"
  bool collabVoiceMuted = false, collabVoiceDeafened = false;
  int collabPttKey = 0; // index into the push-to-talk key list
  bool showCollabChat = false;
  char collabChatInput[2048] = {};
  bool collabChatFocusInput = false;
  bool collabChatStick = true;       // log follows new messages
  uint64_t collabChatSeenId = 0;     // newest message read (unread badge)
  std::string collabChatError;
  std::vector<std::string> collabInputDevices, collabOutputDevices;
  bool collabDevicesListed = false;
  void RenderCollabChatWindow();
  void RenderCollabVoiceSection();
  void StartCollabVoice();
  void StopCollabVoice();
  void UpdateCollabVoice();
  void CollabOnChat(const ilmeee::net::CollabChatMessage &msg);
  size_t CollabUnreadChat() const;
  void LoadCollabVoiceSettings(const ilmeee::net::json &j);
  void SaveCollabVoiceSettings(ilmeee::net::json &j) const;

  // ---- AI Agent (ACP, AcpPanel.cpp): Windows > AI Agent (ACP) --------------
  std::unique_ptr<ilmeee::net::McpServer> acpOwnedMcpServer;
  std::unique_ptr<ilmeee::net::AcpClient> acpClient;
  bool showAcpAgent = false;
  bool acpSettingsLoaded = false;
  int acpProviderIndex = 0;
  bool acpAttachMcp = true;
  bool acpIncludeContext = true;
  bool acpAutoApproveSafe = false;
  bool acpAntigravityYolo = true;
  char acpCustomCommands[ilmeee::net::kAcpProviderCount][256] = {};
  char acpPromptInput[4096] = {};
  size_t acpLastDigest = 0;
  bool acpStickToBottom = true;
  bool acpScrollToBottomNext = false;
  std::string acpConnectedProjectRoot;
  ImFont *editorBoldFont = nullptr;
  void LoadAcpSettings();
  void SaveAcpSettings() const;
  ilmeee::net::AcpMcpEndpoint EnsureMcpEndpointForAcp();
  std::string BuildAcpEditorContext() const;
  void StartAcpAgent();
  void StopAcpAgent();
  void UpdateAcp();
  void RenderAcpWindow();
  std::thread gameBuildThread;
  std::atomic<bool> gameBuildRunning{false};
  std::atomic<bool> gameBuildFinished{false};
  std::mutex gameBuildLogMutex;
  std::vector<std::string> gameBuildLog;
  bool gameBuildScrollToEnd = false;
  // Written by the worker; read only after gameBuildFinished is seen.
  ilmeee::GameBuildResult gameBuildResult;
  bool gameBuildRunAfter = false;
  bool gameBuildRunVr = false;
  bool gameBuildPortable = false;
  // Ship the whole assets/ folder instead of only what the scenes use.
  bool gameBuildIncludeUnused = false;
  // Android: re-encode videos taller than this to H.264 (0 = unchanged).
  int gameBuildAndroidVideoHeight = 720;
  ilmeee::BuildTarget gameBuildTarget = ilmeee::kDesktopTarget;
  std::filesystem::path lastGameLauncher; // binary, or .apk for Android
  ilmeee::BuildTarget lastGameTarget = ilmeee::kDesktopTarget;
  std::string lastGameApplicationId;
  // The running game (or the Android log script). Its output is read on a
  // detached thread into gameOutput, so closing the editor never waits for
  // the game; PollGameBuild hands the lines to the Build tab.
  struct GameOutput {
    std::mutex mutex;
    std::vector<std::string> lines; // guarded by mutex
    std::atomic<bool> eof{false};
  };
  std::shared_ptr<ilmeee::Process> gameProc;
  std::shared_ptr<GameOutput> gameOutput;
  bool GameRunning() const { return gameProc != nullptr; }
  bool focusBuildTab = false;
  // Scene-object operations shared by the Hierarchy panel and the viewport.
  // Selection is by name (objectName), as everywhere else in the editor.
  int SelectedMeshIndex() const;
  // Hierarchy rename (F2, double-click, or right-click > Rename). Names are
  // kept unique and under 64 bytes because selection is by name.
  int renamingMesh = -1, renamingUi = -1;
  bool renameFocus = false;
  char hierarchyRename[64] = "";
  void BeginHierarchyRename(int mesh, int ui);
  void DrawHierarchyRenameField();
  bool RenameMesh(size_t index, std::string name);
  bool RenameUiElement(size_t index, std::string name);
  // kind: 0 Cube, 1 Sphere, 2 Plane, 3 Light, 4 Camera. `localPosition` is
  // relative to `parent` (-1 = scene root). Selects and records history.
  // Returns the new mesh index, or -1.
  int SpawnSceneObject(int kind, int parent, const glm::vec3 &localPosition);
  // Deletes the object and everything parented under it.
  void DeleteSceneObject(size_t index);
  // Prefabs (PrefabEditor.cpp). Saves the object + its children as
  // `<folder>/<Name>.ilmeeeprefab` (default folder: assets/prefabs).
  bool CreatePrefabFromObject(size_t index, const std::string &folder = {});
  // Spawns a copy of a prefab (absolute or project-relative path) under
  // `parent` (-1 = root); `position` overrides the prefab root's local
  // position. Names are made unique, the root is selected, history recorded.
  // Returns the root's mesh index, or -1.
  int SpawnPrefabAsset(const std::string &path, int parent,
                       const glm::vec3 *position = nullptr);
  // Editing the scene structure is blocked while playing (scripts may
  // Instantiate/Destroy then; Stop restores the edit-time scene).
  bool SceneStructureLocked() const;
  // Deleting this subtree would leave the scene without a player camera
  // (which the Hierarchy would immediately recreate).
  bool DeletingRemovesLastCamera(size_t index) const;
  bool Save3DScene();
  bool Save3DSceneToPath(const std::string &targetPath);
  bool SaveAs3DScene();
  EditorSessionHistory::Snapshot CaptureEditorSnapshot() const;
  void StartEditorSession();
  void RecordEditorHistory();
  void ApplyEditorSnapshot(const EditorSessionHistory::Snapshot &snapshot);
  void UndoEditor();
  void RedoEditor();
  void RenderSceneToolbarView(ImVec2 viewportPos, ImVec2 viewportSize);
  void RenderPlayMenu();
  void PushMessage(const std::string &message);

  const std::vector<std::string> &getMessages() const { return messages; }
  void ClearMessages();
};
