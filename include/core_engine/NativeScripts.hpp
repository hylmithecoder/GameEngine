#pragma once
#include "NativeScriptTypes.hpp"
#include "core/Component.hpp"
#include <atomic>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <set>
#include <unordered_map>
#include <utility>

namespace ilmeee {
struct ScriptCompileOptions {
  std::filesystem::path project, sdkInclude, cache;
  std::string compiler = "c++";
  std::vector<std::string> compilerArgs; // extra args before compile flags (e.g. {"c++"} for zig)
  // Empty: desktop. Android modules use the exact NDK recorded by the player.
  std::string androidAbi;
  int androidApi = 26;
};
struct CompiledScript {
  std::string source, className, diagnostics;
  std::filesystem::path library;
  bool ok = false;
};
enum class ScriptToolchainState {
  Unknown,
  Probing,
  InstallingZig,
  Ready,
  Unavailable,
};
struct ScriptToolchainStatus {
  ScriptToolchainState state = ScriptToolchainState::Unknown;
  std::string compiler;
  std::vector<std::string> compilerArgs;
  std::string hostAbi;      // "libc++" (Zig/Clang) or "libstdc++" (GCC)
  std::string compilerKind; // "zig", "clang", "gcc", "custom"
  std::string summary;      // concise status line for Console / Inspector
  std::string error;        // actionable error when Unavailable
  bool cached = false;
  bool bundledZig = false;
  bool isZig = false;
};
bool ParseCompilerCommand(const std::string &command, std::string &program,
                          std::vector<std::string> &args);
std::string FormatCompilerCommand(const ScriptCompileOptions &options);
std::string HostScriptAbiName();
bool HostUsesLibcxx();
bool ProbeScriptCompiler(const ScriptCompileOptions &options, std::string &error,
                         std::string *summary = nullptr);
bool SetupZigToolchain(
    std::filesystem::path &outZigExe, std::string &error,
    const std::function<void(const std::string &)> &log = {});
ScriptToolchainStatus ResolveScriptToolchain(
    const std::filesystem::path &project, ScriptCompileOptions &outOptions,
    bool allowAutoSetup = false,
    const std::function<void(const std::string &)> &log = {},
    bool forceReprobe = false);
ScriptCompileOptions
DefaultScriptCompileOptions(const std::filesystem::path &project);
ScriptCompileOptions AndroidScriptCompileOptions(
    const std::filesystem::path &project,
    const std::filesystem::path &androidPlayer, const std::string &abi);
std::vector<std::string>
DiscoverNativeScripts(const std::filesystem::path &project);
CompiledScript CompileNativeScript(const ScriptCompileOptions &options,
                                   const std::string &source);
bool WriteScriptCompilationDatabase(const ScriptCompileOptions &options,
                                    std::string &error);
struct ScriptOwner {
  uint64_t id;
  std::vector<NativeScriptBinding> *scripts;
};

class NativeScripts {
public:
  NativeScripts();
  ~NativeScripts();
  bool Configure(const ScriptCompileOptions &options);
  void CompileAll();
  CompiledScript CompileAndLoad(const std::string &source);
  void Poll();
  bool IsCompiling() const;
  bool IsSettingUpToolchain() const;
  ScriptToolchainStatus ToolchainStatus() const;
  void EnsureToolchainAsync(bool allowAutoSetup = true, bool forceReprobe = false);
  bool EnsureToolchainSync(bool allowAutoSetup, std::string &error,
                           bool forceReprobe = false);
  bool Ready(const std::string &source) const;
  // The source's class is a ScriptableObject (data asset), not a Component.
  bool IsAsset(const std::string &source) const;
  // Compiled ScriptableObject sources, sorted.
  std::vector<std::string> AssetClasses() const;
  // Folder AssetRef paths are relative to; default: the configured project.
  // The player sets its game folder here.
  void SetAssetRoot(const std::filesystem::path &root);
  std::vector<std::string> Sources() const;
  std::string Diagnostics(const std::string &source) const;
  std::vector<ScriptValue> Properties(const NativeScriptBinding &binding) const;
  bool Load(const CompiledScript &script, std::string &error);
  void Start(script::HostApi host, const std::vector<ScriptOwner> &owners);
  // Objects spawned during Play: their scripts Awake + OnEnable now and
  // Start at the end of the current Update (or right away outside it).
  void Attach(const std::vector<ScriptOwner> &owners);
  // Objects destroyed during Play: their scripts get OnDisable + OnDestroy
  // now, stop receiving calls, and are freed at the end of the Update.
  void Detach(const std::vector<uint64_t> &ownerIds);
  // Live (not destroyed) script instances; for tests and diagnostics.
  size_t InstanceCount() const;
  void DispatchPhysicsEvents(
      const std::vector<std::pair<uint64_t, uint64_t>> &triggers,
      const std::vector<std::pair<uint64_t, uint64_t>> &collisions);
  // OnMessage on the scripts of `target` (0 = all); text comes from the
  // HostApi messageText callback. Returns the number of receivers.
  int DispatchMessage(uint64_t target, uint64_t sender);
  // OnAnimationFinished on the scripts of `target`; the clip comes from the
  // messageText callback, like a message.
  int DispatchAnimationFinished(uint64_t target);
  void Update(float deltaTime);
  void Stop();
  std::function<void(const std::string &)> log;

private:
  struct Module;
  struct Instance;
  struct LoadedAsset;
  bool InvokeCall(Component *component, const std::shared_ptr<Module> &module,
                  int op, float dt, uint64_t otherId, std::string &error) const;
  bool InvokeDescribe(const std::shared_ptr<Module> &module,
                      Component *component, ScriptProperties &properties,
                      std::string &error) const;
  static const ScriptableObject *ResolveAsset(void *self, const char *path,
                                              const char *className);
  std::filesystem::path assetRoot_;
  // Loaded on first AssetRef::Get() during Play; cleared by Stop().
  std::unordered_map<std::string, std::unique_ptr<LoadedAsset>> assets_;
  std::set<std::string> failedAssets_; // warned once per Play
  ScriptCompileOptions options_;
  ScriptToolchainStatus toolchain_;
  std::future<ScriptToolchainStatus> toolchainJob_;
  std::atomic<bool> installingZig_{false};
  bool compileAfterToolchain_ = false;
  std::future<std::vector<CompiledScript>> job_;
  std::string jobProject_;
  bool pending_ = false;
  bool active_ = false;
  std::string sourceRevision_;
  std::chrono::steady_clock::time_point lastScan_{};
  std::unordered_map<std::string, std::shared_ptr<Module>> modules_;
  std::unordered_map<std::string, std::string> errors_;
  std::unique_ptr<Instance> CreateInstance(uint64_t owner,
                                           const NativeScriptBinding &binding);
  void FlushLifecycle();
  int DispatchText(int op, const char *event, uint64_t target, uint64_t sender);
  std::vector<std::unique_ptr<Instance>> instances_;
  // Attached during Play, waiting for Start (instances_ may be iterating).
  std::vector<std::unique_ptr<Instance>> spawned_;
  bool updating_ = false;
  std::set<uint64_t> detached_; // destroyed this Play: never (re)created
  std::set<std::pair<uint64_t, uint64_t>> activeTriggers_;
  std::set<std::pair<uint64_t, uint64_t>> activeCollisions_;
  script::HostApi host_;
};
} // namespace ilmeee
