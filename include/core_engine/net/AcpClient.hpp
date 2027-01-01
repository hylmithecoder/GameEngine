#pragma once

#include "Message.hpp"
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace acp {
class Transport;
class ClientConnection;
} // namespace acp

namespace ilmeee::net {

enum class AcpProvider {
  ClaudeCode = 0,
  Antigravity = 1,
  Codex = 2,
  OpenCode = 3,
};

constexpr int kAcpProviderCount = 4;

const char *AcpProviderId(AcpProvider provider);
const char *AcpProviderDisplayName(AcpProvider provider);
std::optional<AcpProvider> AcpProviderFromId(const std::string &id);

struct AcpProviderConfig {
  // Optional override: if non-empty, replaces the default executable/package.
  // Parsed as whitespace-separated tokens (respecting quotes) into argv.
  std::string customCommand;
  // Additional environment variables set when spawning the agent.
  std::vector<std::pair<std::string, std::string>> extraEnv;
  // When true for providers that support a CLI YOLO / skip-permissions flag
  // (e.g. Antigravity `agy acp --dangerously-skip-permissions`), append it
  // automatically to the resolved command (ignored when customCommand is set).
  bool yoloMode = false;
};

struct AcpLaunchSpec {
  std::vector<std::string> argv;
  std::vector<std::pair<std::string, std::string>> env;
  std::vector<std::string> dropEnv;
  std::string description;
};

// Resolve argv + env for one of the 4 supported providers (Claude Code,
// Antigravity, Codex, OpenCode), respecting any user override in `config`.
// Searches the inherited PATH plus common platform install locations (Homebrew,
// official Node.js pkg, nvm/fnm/volta/mise/asdf, Bun, etc.) and augments the
// child process PATH so wrapper scripts (e.g. `#!/usr/bin/env node`) work even
// when launched from a macOS `.app` bundle with a minimal launchd PATH.
AcpLaunchSpec ResolveAcpProviderLaunch(AcpProvider provider,
                                       const AcpProviderConfig &config = {});

// Same as ResolveAcpProviderLaunch, but searches only `searchDirs` instead of
// inspecting host PATH + fallback directories (exposed for deterministic tests).
AcpLaunchSpec
ResolveAcpProviderLaunchInDirs(AcpProvider provider,
                               const AcpProviderConfig &config,
                               const std::vector<std::string> &searchDirs);

// Parse a command line string into argv tokens (supports single/double quotes).
std::vector<std::string> SplitCommandLine(const std::string &commandLine);

struct AcpMcpEndpoint {
  std::string name = "ilmeee-engine";
  std::string url;   // e.g. http://127.0.0.1:9220/mcp
  std::string token; // Bearer token
};

struct AcpConnectOptions {
  AcpProvider provider = AcpProvider::ClaudeCode;
  AcpProviderConfig providerConfig;
  std::string projectRoot;
  AcpMcpEndpoint mcpEndpoint;
  bool attachMcp = true;
  bool enableFsTools = true;
  bool autoApproveSafeTools = false;
  bool autoApproveAllTools = false;
  std::function<void(const std::string &relPath)> onProjectFileWritten;
};

enum class AcpState {
  Disconnected,
  Connecting,
  Ready,
  Prompting,
  Error,
};

struct AcpToolCallState {
  std::string id;
  std::string title;
  std::string kind;
  std::string status; // pending / in_progress / completed / failed
  std::string outputPreview;
};

struct AcpPlanItem {
  std::string content;
  std::string priority;
  std::string status;
};

struct AcpPermissionOptionInfo {
  std::string optionId;
  std::string name;
  std::string kind; // allow_once / allow_always / reject_once / reject_always
};

struct AcpPendingPermission {
  json rpcId;
  std::string sessionId;
  AcpToolCallState toolCall;
  std::vector<AcpPermissionOptionInfo> options;
};

struct AcpModeInfo {
  std::string id;
  std::string name;
  std::string description;
};

struct AcpConfigOptionChoice {
  std::string value;
  std::string name;
  std::string description;
};

struct AcpConfigOptionInfo {
  std::string id;
  std::string name;
  std::string description;
  std::string category; // mode / model / thought_level / ...
  std::string type;     // select / boolean
  json currentValue;
  std::vector<AcpConfigOptionChoice> options;
};

struct AcpSlashCommandInfo {
  std::string name;
  std::string description;
  std::string inputHint;
};

struct AcpRemoteSessionInfo {
  std::string sessionId;
  std::string title;
  std::string cwd;
  std::string updatedAt;
};

struct AcpMessageEntry {
  enum class Role { User, Assistant, System, Error };
  Role role = Role::Assistant;
  std::string text;
  std::string thought;
  std::vector<AcpToolCallState> toolCalls;
};

struct AcpSessionSnapshot {
  AcpState state = AcpState::Disconnected;
  AcpProvider provider = AcpProvider::ClaudeCode;
  std::string agentName;
  std::string agentVersion;
  std::string sessionId;
  std::string sessionTitle;
  std::string lastError;
  bool mcpAttached = false;
  bool agentAdvertisedMcpHttp = false;
  bool canListSessions = false;
  bool canLoadSession = false;
  bool canResumeSession = false;
  bool canDeleteSession = false;
  std::string currentModeId;
  std::vector<AcpModeInfo> availableModes;
  std::vector<AcpConfigOptionInfo> configOptions;
  std::vector<AcpSlashCommandInfo> availableCommands;
  std::vector<AcpRemoteSessionInfo> remoteSessions;
  long long contextUsed = 0;
  long long contextSize = 0;
  std::vector<AcpMessageEntry> messages;
  std::vector<AcpPlanItem> plan;
  std::vector<AcpPendingPermission> pendingPermissions;
  std::vector<std::string> stderrLines;
};

// High-level ACP v1 client for IlmeeeEditor wrapping dunkbing/acpp.
// Background reader/worker threads push updates into an internal mutex-guarded
// state; the Editor main thread reads Snapshot() or invokes Poll().
class AcpClient {
public:
  AcpClient();
  ~AcpClient();
  AcpClient(const AcpClient &) = delete;
  AcpClient &operator=(const AcpClient &) = delete;

  // Spawn the selected provider and perform initialize + newSession on a
  // background thread. Non-blocking; state moves Connecting -> Ready/Error.
  bool Connect(const AcpConnectOptions &options, std::string &error);

  // Connect over a pre-built transport (e.g. acp::pipePair() for tests).
  // Runs initialize + newSession on a background thread.
  bool ConnectTransport(std::unique_ptr<acp::Transport> transport,
                        const AcpConnectOptions &options, std::string &error);

  // Terminate the agent process (if spawned) and reset the connection.
  void Disconnect();

  // Start a fresh session on the existing agent connection.
  bool NewSession(std::string &error);

  // Fetch remote sessions from the agent (session/list), scoped to projectRoot.
  bool ListSessions(std::string &error);

  // Switch active session to `sessionId` via session/load or session/resume.
  // If `fallbackMessages` is non-empty and the agent does not replay history,
  // it is restored into the local transcript.
  bool LoadOrResumeSession(const std::string &sessionId,
                           const std::vector<AcpMessageEntry> &fallbackMessages,
                           std::string &error);

  // Delete a remote session on the agent (session/delete).
  bool DeleteRemoteSession(const std::string &sessionId, std::string &error);

  // Replace local UI transcript (e.g., viewing a locally saved project session).
  void RestoreLocalTranscript(const std::vector<AcpMessageEntry> &messages,
                              const std::string &title = {});

  // Change session mode (session/set_mode) asynchronously on the active session.
  bool SetSessionMode(const std::string &modeId, std::string &error);

  // Change a session config option (session/set_config_option) asynchronously.
  bool SetConfigOption(const std::string &configId, const json &value,
                       std::string &error);

  // Send a user prompt (optionally with an editor context preamble).
  bool SendPrompt(const std::string &userPrompt,
                  const std::string &editorContext, std::string &error);

  // Cancel the currently running prompt turn.
  void CancelTurn();

  // Reply to a pending permission request (empty optionId = cancelled).
  void RespondPermission(const json &rpcId, const std::string &optionId);

  void SetAutoApproveSafeTools(bool enabled);
  bool AutoApproveSafeTools() const { return autoApproveSafeTools_.load(); }

  void SetAutoApproveAllTools(bool enabled);
  bool AutoApproveAllTools() const { return autoApproveAllTools_.load(); }

  // Drain any main-thread callbacks (e.g. onProjectFileWritten).
  void Poll();

  // Thread-safe copy of current conversation, tool calls, plan, permissions.
  AcpSessionSnapshot Snapshot() const;
  AcpState State() const;
  bool IsConnected() const;

  // Clear local UI transcript/plan without disconnecting the session.
  void ClearTranscript();

  // Resolve and validate `requestedPath` inside `projectRoot`.
  // Exposed for unit testing sandbox guarantees.
  static bool ResolveSandboxedPath(const std::string &projectRoot,
                                   const std::string &requestedPath,
                                   std::string &resolvedAbsPath,
                                   std::string &relativePath,
                                   std::string &error);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::atomic<bool> autoApproveSafeTools_{false};
  std::atomic<bool> autoApproveAllTools_{false};
};

} // namespace ilmeee::net
