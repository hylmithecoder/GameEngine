// IlmeeeHub — project launcher for the Ilmeee engine.
//
// Responsibilities:
//   1. Persist a list of recent projects in ~/.ilmeee/hub.json so the
//      user doesn't have to re-pick directories every time.
//   2. Surface each project's metadata (name, engine version, last
//      opened scene) read from <project>/.ilmeee/project.json.
//   3. Spawn the GameEngineSDL editor with `--project <abs_path>` so
//      the editor opens directly in the chosen project's context.
//
// The Hub deliberately keeps a small footprint: SDL3 + SDL3Renderer +
// ImGui only. Vulkan is reserved for the editor itself.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
// Use OpenGL3 as the ImGui renderer backend: the vendored imgui's
// SDLRenderer3 backend is half-migrated against a newer imgui API
// (references ImTextureData which doesn't exist in this copy).
// OpenGL3 backend is clean.
#include <glad/glad.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <core_engine/AnsiText.hpp>
#include <core_engine/CrashReporter.hpp>
#include <core_engine/Process.hpp>
#include <core_engine/ProjectIdentity.hpp>
#include <core_engine/UserDataDir.hpp>
#include <core_engine/net/LanDiscovery.hpp>
#include <core_engine/net/CollabClient.hpp>
#include <core_engine/net/ProjectSync.hpp>
#include <hub/HubIcons.hpp>
#include <ui/CrashMessageBox.hpp>
#include <ui/LucideIcons.hpp>
#include <json.hpp>
#include <nfd.hpp>

namespace fs = std::filesystem;
using json = nlohmann::json;

// ---------------------------------------------------------------------------
// Editor binary resolution
// ---------------------------------------------------------------------------
// The Hub used to exec "./GameEngineSDL", which resolves against the
// *current working directory*. Launching the Hub from anywhere other
// than the directory holding the editor binary made exec fail with
// ENOENT (child exits 127). Resolve against the Hub's own executable
// directory instead, then fall back to a few sibling layouts and
// finally to PATH.
static fs::path ExecutableDir() {
  const std::string self = ilmeee::CurrentExecutablePath();
  if (!self.empty())
    return fs::path(self).parent_path();
  std::error_code ec;
  return fs::current_path(ec);
}

static std::tm LocalTime(std::time_t t) {
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  return tm;
}

#ifdef _WIN32
static constexpr const char *kEditorExe = "GameEngineSDL.exe";
#else
static constexpr const char *kEditorExe = "GameEngineSDL";
#endif

static std::string ResolveEditorBinary() {
  const char *override_env = std::getenv("ILMEEE_EDITOR_BIN");
  if (override_env && *override_env)
    return override_env;

  const fs::path dir = ExecutableDir();
  const fs::path candidates[] = {
      dir / kEditorExe,              // installed / build bin layout
      dir / "bin" / kEditorExe,      // Hub at prefix root
      dir.parent_path() / "bin" / kEditorExe,
      fs::path("build") / "bin" / kEditorExe, // run from repo root
  };
  std::error_code ec;
  for (const auto &c : candidates) {
    if (fs::exists(c, ec) && !ec)
      return fs::absolute(c, ec).string();
  }
  // Last resort: let the OS search PATH.
  return kEditorExe;
}

// True when ResolveEditorBinary() found a real file (or an explicit override).
// The Windows build ships without the editor until the port's stage 3, so the
// Hub must say so instead of failing with a bare CreateProcess error.
static bool EditorAvailable() {
  const char *override_env = std::getenv("ILMEEE_EDITOR_BIN");
  if (override_env && *override_env)
    return true;
#ifdef _WIN32
  // Checked once: the banner asks for it every frame.
  static const bool found = [] {
    std::error_code ec;
    return fs::exists(ResolveEditorBinary(), ec);
  }();
  return found;
#else
  return true; // a PATH lookup can still succeed on Linux installs
#endif
}

static constexpr const char *kEditorMissingText =
    "The editor (GameEngineSDL) is not part of this Windows build yet. "
    "The Hub, online workspaces and the game player work; opening a project "
    "needs the editor, which comes with a later release.";

// ---------------------------------------------------------------------------
// Global debug mode flag
// ---------------------------------------------------------------------------
static bool g_DebugMode = false;

// ---------------------------------------------------------------------------
// Data model
// ---------------------------------------------------------------------------

struct ProjectEntry {
  std::string name;
  std::string path;          // absolute path to project root
  std::string engineVersion; // "0.1" if unknown
  std::string lastOpened;    // ISO date, e.g. "2026-05-17"
  std::string lastScene;     // optional, last opened scene filename
  std::string projectId;     // .ilmeee/project.json "projectId" (see ProjectIdentity.hpp)
  bool is2D = false;         // .ilmeee/project.json "dimension"
  bool mcpEnabled = false;   // Hub launch preference, stored in hub.json
};

// Hub-wide MCP settings (hub.json "mcp"). Shared by every project because
// only one editor at a time can own port 9220.
struct McpSettings {
  std::string token;      // passed as ILMEEE_MCP_TOKEN; empty = per-session
  std::string publicHost; // tunnel hostname for --mcp-public-host
};

// ---------------------------------------------------------------------------
// Log aggregator: combines Hub's own messages and captured stdout/stderr
// from every spawned editor process so the user gets a single tail for
// deep debugging.
// ---------------------------------------------------------------------------

enum class LogLevel { Info, Success, Warning, Error };

struct LogEntry {
  std::string channel; // "Hub", "LAN server" or "Editor:<pid>"
  std::string time;    // "HH:MM:SS"
  std::string text;
  LogLevel level = LogLevel::Info;
};

// Level from the line itself: the engine prints "[ERROR]" / "[WARNING]" /
// "[SUCCESS]" / "[CRASH]", the Rust server " ERROR " / " WARN ", and the Hub's
// own messages say "failed".
static LogLevel DetectLogLevel(const std::string &t) {
  auto has = [&](const char *s) { return t.find(s) != std::string::npos; };
  if (has("[ERROR]") || has("[CRASH]") || has("[FATAL]") || has(" ERROR ") ||
      has("error:") || has("panicked") || has("failed:") || has(" failed ") ||
      has("FAILED"))
    return LogLevel::Error;
  if (has("[WARNING]") || has("[WARN]") || has(" WARN ") || has("warning:") ||
      has("Warning:"))
    return LogLevel::Warning;
  if (has("[SUCCESS]"))
    return LogLevel::Success;
  return LogLevel::Info;
}

class LogStore {
public:
  void Push(std::string channel, std::string text) {
    if (text.empty())
      return;
    // Normalize trailing \r from CRLF lines.
    if (!text.empty() && text.back() == '\r')
      text.pop_back();
    char tbuf[16];
    std::time_t t = std::time(nullptr);
    const std::tm tm = LocalTime(t);
    std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min,
                  tm.tm_sec);
    std::lock_guard<std::mutex> lk(mu);
    const LogLevel level = DetectLogLevel(text);
    entries.push_back({std::move(channel), tbuf, std::move(text), level});
    while (entries.size() > kMax)
      entries.pop_front();
    bumped = true;
  }
  std::vector<LogEntry> Snapshot() {
    std::lock_guard<std::mutex> lk(mu);
    return std::vector<LogEntry>(entries.begin(), entries.end());
  }
  void Clear() {
    std::lock_guard<std::mutex> lk(mu);
    entries.clear();
  }
  bool ConsumeBump() {
    std::lock_guard<std::mutex> lk(mu);
    bool b = bumped;
    bumped = false;
    return b;
  }

  static constexpr size_t kMax = 5000;

private:
  mutable std::mutex mu;
  std::deque<LogEntry> entries;
  bool bumped = false;
};

// Banners at the top of the Hub ("the editor could not start"), posted from
// reader threads, shown and dismissed on the UI thread.
struct HubNotice {
  std::string title, detail;
  std::string channel; // console channel "Show log" jumps to ("" = none)
  bool error = true;
};

class NoticeBoard {
public:
  void Post(HubNotice n) {
    std::lock_guard<std::mutex> lk(mu);
    // One banner per channel: a newer one replaces it.
    items.erase(std::remove_if(items.begin(), items.end(),
                               [&](const HubNotice &o) {
                                 return !n.channel.empty() && o.channel == n.channel;
                               }),
                items.end());
    items.push_back(std::move(n));
    while (items.size() > 4)
      items.erase(items.begin());
  }
  std::vector<HubNotice> Snapshot() {
    std::lock_guard<std::mutex> lk(mu);
    return items;
  }
  void Dismiss(size_t i) {
    std::lock_guard<std::mutex> lk(mu);
    if (i < items.size())
      items.erase(items.begin() + (long)i);
  }

private:
  std::mutex mu;
  std::vector<HubNotice> items;
};

using ilmeee::StripAnsi;

struct ChildProc {
  std::shared_ptr<ilmeee::Process> proc;
  long pid = -1;
  std::string label;       // "Editor:<pid>"
  std::string projectPath; // for display
  bool mcpEnabled = false;
  std::mutex tokenMutex;
  std::string mcpToken;
  std::string publicHost; // --mcp-public-host given at launch
  std::string collabRoom;  // online workspace it was opened for ("" = none)
  std::string collabServer; // LAN server URL it joined ("" = the online server)
  std::thread reader;
  std::atomic<bool> alive{false};
};

// ---------------------------------------------------------------------------
// Filesystem / persistence helpers
// ---------------------------------------------------------------------------

namespace {

std::string TodayIsoDate() {
  const std::tm tm = LocalTime(std::time(nullptr));
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", tm.tm_year + 1900,
                tm.tm_mon + 1, tm.tm_mday);
  return buf;
}

std::string HomeDir() { return ilmeee::HomeDirectory(); }

std::string HubConfigPath() { return ilmeee::HubIndexPath().string(); }

bool EnsureParentDir(const std::string &filePath) {
  fs::path p = fs::path(filePath).parent_path();
  std::error_code ec;
  fs::create_directories(p, ec);
  return !ec;
}

// Read <project>/.ilmeee/project.json if present and merge into entry.
// Missing/invalid files are silently ignored — the hub's recent list
// is authoritative for path/name.
void ReadProjectMetadata(ProjectEntry &entry) {
  fs::path meta = fs::path(entry.path) / ".ilmeee" / "project.json";
  std::ifstream f(meta);
  if (!f.is_open())
    return;
  try {
    json j;
    f >> j;
    if (j.contains("name"))
      entry.name = j["name"].get<std::string>();
    if (j.contains("engineVersion"))
      entry.engineVersion = j["engineVersion"].get<std::string>();
    if (j.contains("lastScene"))
      entry.lastScene = j["lastScene"].get<std::string>();
    if (j.contains("projectId") && j["projectId"].is_string())
      entry.projectId = j["projectId"].get<std::string>();
    entry.is2D = j.contains("dimension") && j["dimension"] == "2d";
  } catch (...) {
    // Bad JSON shouldn't kill Hub startup.
  }
}

// Write/refresh <project>/.ilmeee/project.json so projects created or
// opened through Hub always carry the engine version + last scene info.
void WriteProjectMetadata(const ProjectEntry &entry) {
  fs::path metaDir = fs::path(entry.path) / ".ilmeee";
  std::error_code ec;
  fs::create_directories(metaDir, ec);
  fs::path meta = metaDir / "project.json";
  // Keep keys the Hub does not own (projectId above all: it ties the project
  // to its online / LAN workspaces).
  json j = json::object();
  if (std::ifstream in(meta, std::ios::binary); in) {
    json old = json::parse(in, nullptr, false);
    if (old.is_object())
      j = std::move(old);
  }
  j["name"] = entry.name;
  j["engineVersion"] =
      entry.engineVersion.empty() ? "0.1" : entry.engineVersion;
  j["lastScene"] = entry.lastScene;
  if (!j.contains("projectId") || !j["projectId"].is_string() ||
      !ilmeee::ValidProjectId(j["projectId"].get<std::string>()))
    j["projectId"] = ilmeee::NewProjectId();
  fs::path tmp = meta;
  tmp += ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << j.dump(2);
    if (!f) {
      fs::remove(tmp, ec);
      return;
    }
  }
  fs::rename(tmp, meta, ec);
}

// hub.json holds secrets (MCP token), so keep it private to the user.
json ReadHubJson() {
  std::ifstream f(HubConfigPath());
  json j = json::parse(f, nullptr, false);
  return j.is_object() ? j : json::object();
}

void WriteHubJson(const json &j) {
  std::string p = HubConfigPath();
  if (p.empty())
    return;
  EnsureParentDir(p);
  std::ofstream f(p);
  if (!f.is_open())
    return;
  f << j.dump(2);
  f.close();
  std::error_code ec;
  fs::permissions(p, fs::perms::owner_read | fs::perms::owner_write,
                  fs::perm_options::replace, ec);
}

McpSettings LoadMcpSettings() {
  McpSettings out;
  const json j = ReadHubJson();
  if (j.contains("mcp") && j["mcp"].is_object()) {
    out.token = j["mcp"].value("token", "");
    out.publicHost = j["mcp"].value("publicHost", "");
  }
  return out;
}

void SaveMcpSettings(const McpSettings &settings) {
  json j = ReadHubJson();
  j["mcp"] = {{"token", settings.token}, {"publicHost", settings.publicHost}};
  WriteHubJson(j);
}

// 32 random bytes as hex, same strength as the editor's session token.
std::string GenerateMcpToken() {
  std::random_device rd;
  static const char hex[] = "0123456789abcdef";
  std::string token;
  for (int i = 0; i < 32; ++i) {
    const unsigned byte = rd() & 0xFF;
    token += hex[byte >> 4];
    token += hex[byte & 0xF];
  }
  return token;
}

// ~/.ilmeeeengine/collab.json is shared with the editor's Realtime Collab
// window: server URL, token, display name, color, and rooms[<project path>].
fs::path CollabJsonPath() { return ilmeee::UserDataRoot() / "collab.json"; }

json ReadCollabJson() {
  std::ifstream f(CollabJsonPath());
  json j = f ? json::parse(f, nullptr, false) : json::object();
  return j.is_object() ? j : json::object();
}

void WriteCollabJson(const json &j) {
  std::error_code ec;
  fs::create_directories(CollabJsonPath().parent_path(), ec);
  {
    std::ofstream f(CollabJsonPath(), std::ios::trunc);
    f << j.dump(2);
  }
  // It holds the server token: private to the user.
  fs::permissions(CollabJsonPath(), fs::perms::owner_read | fs::perms::owner_write,
                  fs::perm_options::replace, ec);
}

// Same rule as the server / editor: [A-Za-z0-9_.-], max 64, no leading dot.
std::string SanitizeRoomName(const std::string &in) {
  std::string out;
  for (char c : in)
    if (std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.')
      out += c;
    else if (!out.empty() && out.back() != '-')
      out += '-';
  while (!out.empty() && (out.front() == '.' || out.front() == '-'))
    out.erase(out.begin());
  if (out.size() > 64)
    out.resize(64);
  return out;
}

std::vector<ProjectEntry> LoadRecentProjects() {
  std::vector<ProjectEntry> out;
  std::ifstream f(HubConfigPath());
  if (!f.is_open())
    return out;
  try {
    json j;
    f >> j;
    if (j.contains("projects") && j["projects"].is_array()) {
      for (auto &item : j["projects"]) {
        ProjectEntry e;
        e.name = item.value("name", "");
        e.path = item.value("path", "");
        e.engineVersion = item.value("engineVersion", "0.1");
        e.lastOpened = item.value("lastOpened", "");
        e.lastScene = item.value("lastScene", "");
        if (item.contains("mcpEnabled") && item["mcpEnabled"].is_boolean())
          e.mcpEnabled = item["mcpEnabled"].get<bool>();
        if (e.path.empty())
          continue;
        // Hub config is the index; project.json is the source of truth
        // for per-project metadata.
        ReadProjectMetadata(e);
        if (e.projectId.empty()) {
          std::error_code ec;
          if (fs::is_directory(e.path, ec))
            e.projectId = ilmeee::EnsureProjectId(e.path);
        }
        out.push_back(std::move(e));
      }
    }
  } catch (const std::exception &e) {
    std::cerr << "Hub: failed to read " << HubConfigPath() << ": " << e.what()
              << "\n";
  }
  return out;
}

void SaveRecentProjects(const std::vector<ProjectEntry> &projects) {
  json j = ReadHubJson(); // keep other keys such as "mcp"
  j["projects"] = json::array();
  for (const auto &e : projects) {
    j["projects"].push_back({{"name", e.name},
                             {"path", e.path},
                             {"engineVersion", e.engineVersion},
                             {"lastOpened", e.lastOpened},
                             {"lastScene", e.lastScene},
                             {"mcpEnabled", e.mcpEnabled}});
  }
  WriteHubJson(j);
}

} // namespace

// ---------------------------------------------------------------------------
// Hub UI
// ---------------------------------------------------------------------------

class IlmeeeHub {
public:
  IlmeeeHub() {
    projects = LoadRecentProjects();
    mcpSettings = LoadMcpSettings();
    std::snprintf(mcpTokenBuf, sizeof(mcpTokenBuf), "%s",
                  mcpSettings.token.c_str());
    std::snprintf(mcpHostBuf, sizeof(mcpHostBuf), "%s",
                  mcpSettings.publicHost.c_str());
    NFD::Init();
    logStore.Push("Hub", "IlmeeeHub started.");
  }

  // Debug screenshots (ILMEEE_HUB_PAGE): start on a page, with sample log
  // lines and a notice so every console / banner state is visible.
  void ShowPageForScreenshot(const std::string &page) {
    currentSection = page == "online"     ? Section::Online
                     : page == "settings" ? Section::Settings
                     : page == "templates" ? Section::Templates
                                           : Section::Projects;
    if (page == "new" || page == "new2d") {
      showNewProjectDialog = true;
      newProj2D = page == "new2d";
      std::snprintf(newProjLocation, sizeof(newProjLocation), "/tmp");
    }
    logStore.Push("Editor:4242", "[INFO] Initializing Application Manager...");
    logStore.Push("Editor:4242", "[WARNING] [VulkanCheck]   GPU: Intel");
    logStore.Push("Editor:4242",
                  "[ERROR] Window could not be created! SDL Error: Installed Vulkan doesn't "
                  "implement the VK_KHR_surface extension");
    logStore.Push("LAN server", "INFO ilmeee_realtime: listening on 0.0.0.0:9230");
    logStore.Push("Hub", "[SUCCESS] 'My-First-Project' is up to date: 260 files (625.8 MB)");
    notices.Post({"The editor could not start: Vulkan is not available",
                  "Your GPU driver has no working Vulkan. The log lists what was found on "
                  "this computer and what to install.",
                  "Editor:4242", true});
  }

  ~IlmeeeHub() {
    // Coupling editor lifetime to Hub keeps the log capture loop honest
    // — without termination the child's pipe would never EOF and the
    // reader thread would hang forever on shutdown.
    for (auto &c : children) {
      if (c->alive && c->proc)
        c->proc->Terminate();
    }
    if (roomFetch.joinable())
      roomFetch.join();
    StopLanServer();
    if (lanScan.joinable())
      lanScan.join();
    syncJob.cancel = true;
    if (syncJob.thread.joinable())
      syncJob.thread.join();
    for (auto &c : children) {
      if (c->reader.joinable())
        c->reader.join();
    }
    NFD::Quit();
  }

  LogStore &Logs() { return logStore; }
  const std::vector<std::shared_ptr<ChildProc>> &Children() const {
    return children;
  }

  // Launch the editor binary as a child process, redirecting its
  // stdout+stderr into a pipe whose reader thread feeds logStore. The
  // process is intentionally kept in the same process group so the
  // user can quit everything by closing Hub.
  // collabUrl/collabToken: a LAN server for this session (else the editor
  // uses the online server saved in collab.json).
  bool LaunchEditor(const std::string &projectPath, bool mcpEnabled,
                    const std::string &collabRoom = {}, const std::string &collabUrl = {},
                    const std::string &collabToken = {}) {
    if (projectPath.empty()) {
      logStore.Push("Hub", "LaunchEditor: empty project path.");
      return false;
    }
    if (mcpEnabled) {
      for (const auto &child : children) {
        if (child->alive && child->mcpEnabled) {
          logStore.Push("Hub", "MCP port 9220 is already used by an open editor. "
                                "Close it or turn off Use MCP for this project.");
          return false;
        }
      }
    }

    if (!EditorAvailable()) {
      logStore.Push("Hub", kEditorMissingText);
      return false;
    }

    ilmeee::ProcessOptions o;
    o.program = ResolveEditorBinary();
#ifdef _WIN32
    // The editor finds assets/ (shaders, icons, fonts) relative to its
    // working directory; on Windows they sit next to the installed exe.
    o.workingDir = fs::path(o.program).parent_path().string();
#endif
    o.args = {"--project", projectPath};
    if (g_DebugMode)
      o.args.push_back("--debug");
    if (mcpEnabled) {
      o.args.push_back("--mcp");
      // Token goes through the environment, not argv, so it stays out of
      // `ps` / Task Manager command lines.
      if (!mcpSettings.token.empty())
        o.env.emplace_back("ILMEEE_MCP_TOKEN", mcpSettings.token);
      if (!mcpSettings.publicHost.empty()) {
        o.args.push_back("--mcp-public-host");
        o.args.push_back(mcpSettings.publicHost);
      }
    }
    if (!collabRoom.empty()) {
      o.args.push_back("--collab-room");
      o.args.push_back(collabRoom);
      if (!collabUrl.empty()) {
        // Environment, not argv: the token stays out of process listings.
        o.env.emplace_back("ILMEEE_COLLAB_URL", collabUrl);
        o.env.emplace_back("ILMEEE_COLLAB_TOKEN", collabToken);
      }
    }

    auto proc = std::make_shared<ilmeee::Process>();
    std::string error;
    if (!proc->Start(o, error)) {
      logStore.Push("Hub", "Could not start the editor (" + o.program + "): " + error);
      return false;
    }

    auto child = std::make_shared<ChildProc>();
    child->proc = proc;
    child->pid = proc->Pid();
    child->label = "Editor:" + std::to_string(child->pid);
    child->projectPath = projectPath;
    child->mcpEnabled = mcpEnabled;
    child->collabRoom = collabRoom;
    child->collabServer = collabUrl;
    if (mcpEnabled) {
      // A configured token is never logged by the editor, so remember it.
      child->mcpToken = mcpSettings.token;
      child->publicHost = mcpSettings.publicHost;
    }
    child->alive.store(true);

    LogStore *store = &logStore;
    NoticeBoard *board = &notices;
    const std::string label = child->label;
    const std::string projName = fs::path(projectPath).filename().string();
    child->reader = std::thread([label, store, board, child, projName]() {
      bool vulkanProblem = false;
      std::string lastError;
      std::string buf;
      char chunk[4096];
      long n;
      while ((n = child->proc->Read(chunk, sizeof(chunk))) > 0) {
        buf.append(chunk, (size_t)n);
        size_t pos;
        while ((pos = buf.find('\n')) != std::string::npos) {
          std::string line = buf.substr(0, pos);
          buf.erase(0, pos + 1);
          if (!line.empty() && line.back() == '\r')
            line.pop_back();
          std::string clean = StripAnsi(line);
          if (clean.find("[VulkanCheck]") != std::string::npos)
            vulkanProblem = true;
          if (DetectLogLevel(clean) == LogLevel::Error)
            lastError = clean;
          const std::string marker = "[MCP] Session token: ";
          const size_t tokenPos = clean.find(marker);
          if (tokenPos != std::string::npos) {
            std::lock_guard<std::mutex> lock(child->tokenMutex);
            child->mcpToken = clean.substr(tokenPos + marker.size());
          }
          store->Push(label, std::move(clean));
        }
      }
      if (!buf.empty())
        store->Push(label, StripAnsi(buf));
      const int code = child->proc->Wait();
      child->alive.store(false);
      std::string exitMsg = "Editor pid=" + std::to_string(child->pid) + " exited (code " +
                            std::to_string(code) + ")";
      if (code == 127)
        exitMsg += " - editor binary not found or not runnable";
      store->Push("Hub", exitMsg);
      if (vulkanProblem)
        board->Post({"The editor could not start: Vulkan is not available",
                     "Your GPU driver has no working Vulkan. The log lists what was found "
                     "on this computer and what to install.",
                     label, true});
      else if (code != 0)
        board->Post({"The editor for '" + projName + "' closed with an error (code " +
                         std::to_string(code) + ")",
                     lastError.empty() ? "See the log for details." : lastError, label, true});
    });

    children.push_back(child);
    logStore.Push("Hub", "Launched editor pid=" + std::to_string(child->pid) +
                             " project=" + projectPath +
                             (mcpEnabled ? " MCP=on" : " MCP=off") +
                             (collabRoom.empty() ? "" : " workspace=" + collabRoom));
    return true;
  }

  // ---------------- Look & feel ----------------
  // One palette for every page: neutral buttons, one accent for the main
  // action of a block, red only for destructive things.
  struct Pal {
    static ImVec4 Accent() { return ImVec4(0.33f, 0.53f, 0.88f, 1.0f); }
    static ImVec4 AccentHover() { return ImVec4(0.40f, 0.60f, 0.94f, 1.0f); }
    static ImVec4 AccentActive() { return ImVec4(0.28f, 0.46f, 0.78f, 1.0f); }
    static ImVec4 AccentText() { return ImVec4(0.66f, 0.79f, 0.98f, 1.0f); }
    static ImVec4 Neutral() { return ImVec4(0.165f, 0.176f, 0.198f, 1.0f); }
    static ImVec4 NeutralHover() { return ImVec4(0.215f, 0.230f, 0.258f, 1.0f); }
    static ImVec4 NeutralActive() { return ImVec4(0.255f, 0.272f, 0.305f, 1.0f); }
    static ImVec4 Card() { return ImVec4(0.112f, 0.120f, 0.135f, 1.0f); }
    static ImVec4 CardBorder() { return ImVec4(0.22f, 0.245f, 0.28f, 0.70f); }
    static ImVec4 Success() { return ImVec4(0.47f, 0.84f, 0.58f, 1.0f); }
    static ImVec4 Warn() { return ImVec4(0.98f, 0.77f, 0.34f, 1.0f); }
    static ImVec4 Error() { return ImVec4(0.98f, 0.47f, 0.44f, 1.0f); }
    static ImVec4 Muted() { return ImVec4(0.56f, 0.60f, 0.66f, 1.0f); }
    static ImVec4 Lan() { return ImVec4(0.45f, 0.80f, 0.60f, 1.0f); }
  };

  enum class Btn { Primary, Secondary, Ghost, Danger };

  static void PushBtn(Btn k) {
    switch (k) {
    case Btn::Primary:
      ImGui::PushStyleColor(ImGuiCol_Button, Pal::Accent());
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Pal::AccentHover());
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, Pal::AccentActive());
      break;
    case Btn::Secondary:
      ImGui::PushStyleColor(ImGuiCol_Button, Pal::Neutral());
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Pal::NeutralHover());
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, Pal::NeutralActive());
      break;
    case Btn::Ghost:
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.07f));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1, 1, 1, 0.12f));
      break;
    case Btn::Danger:
      ImGui::PushStyleColor(ImGuiCol_Button, Pal::Neutral());
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.56f, 0.21f, 0.23f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.64f, 0.24f, 0.26f, 1.0f));
      break;
    }
  }

  // Text button; put an HICON_* in front of the label for an icon.
  static bool Button(const char *label, Btn k = Btn::Secondary, ImVec2 size = ImVec2(0, 0)) {
    PushBtn(k);
    const bool r = ImGui::Button(label, size);
    ImGui::PopStyleColor(3);
    return r;
  }

  // Compact button for secondary actions inside cards.
  static bool SmallButton(const char *label, Btn k = Btn::Secondary) {
    PushBtn(k);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 3));
    const bool r = ImGui::Button(label);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    return r;
  }

  // Square icon-only button (tooltip says what it does). `on` = toggled state.
  static bool IconButton(const char *icon, const char *id, const char *tip,
                         Btn k = Btn::Ghost, bool on = false) {
    ImGui::PushID(id);
    PushBtn(on ? Btn::Primary : k);
    if (on)
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.33f, 0.53f, 0.88f, 0.35f));
    const float h = ImGui::GetFrameHeight();
    const bool r = ImGui::Button(icon, ImVec2(h, h));
    if (on)
      ImGui::PopStyleColor();
    ImGui::PopStyleColor(3);
    ImGui::PopID();
    if (tip)
      ImGui::SetItemTooltip("%s", tip);
    return r;
  }

  // Section heading inside a page: icon + title + optional one-line help.
  static void Heading(const char *icon, const char *title, const char *help = nullptr) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, Pal::AccentText());
    ImGui::TextUnformatted(icon);
    ImGui::PopStyleColor();
    ImGui::SameLine(0, 8);
    ImGui::TextUnformatted(title);
    if (help) {
      ImGui::PushStyleColor(ImGuiCol_Text, Pal::Muted());
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextUnformatted(help);
      ImGui::PopTextWrapPos();
      ImGui::PopStyleColor();
    }
    ImGui::Spacing();
  }

  // Colored status line with a leading icon.
  static void StatusText(const char *icon, ImVec4 col, const std::string &text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextUnformatted(icon);
    ImGui::SameLine(0, 6);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
  }

  // Small rounded label (e.g. ONLINE / LAN / RUNNING).
  static void Chip(const char *text, ImVec4 col) {
    const ImVec2 pad(7, 2);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + ts.x + pad.x * 2, p.y + ts.y + pad.y * 2),
                      ImGui::GetColorU32(ImVec4(col.x, col.y, col.z, 0.16f)), 9.0f);
    dl->AddText(ImVec2(p.x + pad.x, p.y + pad.y), ImGui::GetColorU32(col), text);
    ImGui::Dummy(ImVec2(ts.x + pad.x * 2, ts.y + pad.y * 2));
  }

  static void SetupTheme() {
    ImGuiStyle &s = ImGui::GetStyle();
    ImVec4 *c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.075f, 0.080f, 0.088f, 1.0f);
    c[ImGuiCol_ChildBg] = ImVec4(0.085f, 0.090f, 0.100f, 1.0f);
    c[ImGuiCol_PopupBg] = ImVec4(0.12f, 0.128f, 0.145f, 0.99f);
    c[ImGuiCol_FrameBg] = ImVec4(0.135f, 0.145f, 0.163f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.17f, 0.185f, 0.21f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.19f, 0.24f, 0.32f, 1.0f);
    c[ImGuiCol_Button] = Pal::Neutral();
    c[ImGuiCol_ButtonHovered] = Pal::NeutralHover();
    c[ImGuiCol_ButtonActive] = Pal::NeutralActive();
    c[ImGuiCol_Header] = ImVec4(0.19f, 0.25f, 0.34f, 1.0f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.21f, 0.27f, 0.36f, 1.0f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.25f, 0.33f, 0.45f, 1.0f);
    c[ImGuiCol_Tab] = ImVec4(0.11f, 0.12f, 0.135f, 1.0f);
    c[ImGuiCol_TabHovered] = ImVec4(0.22f, 0.30f, 0.42f, 1.0f);
    c[ImGuiCol_TabSelected] = ImVec4(0.18f, 0.25f, 0.36f, 1.0f);
    c[ImGuiCol_TabSelectedOverline] = Pal::Accent();
    c[ImGuiCol_CheckMark] = Pal::AccentText();
    c[ImGuiCol_SliderGrab] = Pal::Accent();
    c[ImGuiCol_Text] = ImVec4(0.91f, 0.93f, 0.95f, 1.0f);
    c[ImGuiCol_TextDisabled] = Pal::Muted();
    c[ImGuiCol_Border] = ImVec4(0.24f, 0.27f, 0.31f, 0.55f);
    c[ImGuiCol_Separator] = ImVec4(0.22f, 0.25f, 0.29f, 0.70f);
    c[ImGuiCol_SeparatorHovered] = Pal::Accent();
    c[ImGuiCol_SeparatorActive] = Pal::AccentHover();
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.22f, 0.24f, 0.27f, 1.0f);
    c[ImGuiCol_PlotHistogram] = Pal::Accent();
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.02f, 0.02f, 0.03f, 0.60f);
    s.WindowRounding = 7.0f;
    s.ChildRounding = 8.0f;
    s.FrameRounding = 5.0f;
    s.PopupRounding = 6.0f;
    s.GrabRounding = 4.0f;
    s.TabRounding = 5.0f;
    s.ScrollbarRounding = 6.0f;
    s.ScrollbarSize = 11.0f;
    s.WindowPadding = ImVec2(14, 14);
    s.FramePadding = ImVec2(11, 7);
    s.ItemSpacing = ImVec2(9, 9);
    s.SeparatorTextBorderSize = 1.0f;
    s.SeparatorTextPadding = ImVec2(0, 4);
  }

  // Top-level render: sidebar + page on top, resizable console at the bottom.
  void Render() {
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##IlmeeeHubRoot", nullptr, flags);
    ImGui::PopStyleVar();

    const float total = ImGui::GetContentRegionAvail().y;
    const float collapsed = ImGui::GetFrameHeight() + 18.0f;
    consoleHeight = std::clamp(consoleHeight, 140.0f, std::max(140.0f, total * 0.75f));
    const float bottom = consoleVisible ? consoleHeight : collapsed;
    const float splitter = consoleVisible ? 6.0f : 0.0f;

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::BeginChild("##HubTop", ImVec2(0, -(bottom + splitter)), false);
    ImGui::PopStyleVar();
    DrawSidebar();
    ImGui::SameLine(0.0f, 0.0f);
    DrawMainPane();
    ImGui::EndChild();

    if (consoleVisible) {
      // Drag the strip above the console to resize it.
      ImGui::InvisibleButton("##ConsoleSplitter", ImVec2(-1, splitter));
      const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
      if (hot)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
      if (ImGui::IsItemActive())
        consoleHeight -= ImGui::GetIO().MouseDelta.y;
      const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
      const float mid = (a.y + b.y) * 0.5f;
      ImGui::GetWindowDrawList()->AddLine(
          ImVec2(a.x, mid), ImVec2(b.x, mid),
          ImGui::GetColorU32(hot ? Pal::Accent() : ImVec4(0.20f, 0.22f, 0.25f, 1.0f)),
          hot ? 2.0f : 1.0f);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(9, 9));
    DrawConsole();
    ImGui::PopStyleVar();

    ImGui::End();
    PollSyncJob();

    if (showNewProjectDialog)
      DrawNewProjectDialog();
  }

  // ---------------- Console (unified log feed) ----------------
  static ImVec4 ChannelColor(const std::string &ch) {
    if (ch == "Hub")
      return ImVec4(0.55f, 0.78f, 1.00f, 1.0f);
    if (ch == "LAN server")
      return Pal::Lan();
    if (ch.rfind("Editor", 0) == 0)
      return ImVec4(0.95f, 0.80f, 0.50f, 1.0f);
    return ImVec4(0.78f, 0.70f, 0.95f, 1.0f);
  }

  static const char *LevelIcon(LogLevel l) {
    switch (l) {
    case LogLevel::Error: return HICON_ERROR;
    case LogLevel::Warning: return HICON_WARN;
    case LogLevel::Success: return HICON_CHECK;
    default: return nullptr;
    }
  }

  static ImVec4 LevelColor(LogLevel l) {
    switch (l) {
    case LogLevel::Error: return Pal::Error();
    case LogLevel::Warning: return Pal::Warn();
    case LogLevel::Success: return Pal::Success();
    default: return ImVec4(0.86f, 0.88f, 0.91f, 1.0f);
    }
  }

  // Short tab name: "Editor:1234" -> "Editor 1234 (<project>)".
  std::string ChannelTitle(const std::string &ch) const {
    for (const auto &c : children)
      if (c->label == ch) {
        const std::string proj = fs::path(c->projectPath).filename().string();
        return "Editor " + std::to_string(c->pid) + (proj.empty() ? "" : " - " + proj) +
               (c->alive ? "" : " (closed)");
      }
    return ch;
  }

  void DrawConsole() {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.058f, 0.061f, 0.072f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 9));
    ImGui::BeginChild("##Console", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    const auto snap = logStore.Snapshot();
    // Channels in order of first appearance; Hub first.
    std::vector<std::string> channels{"Hub"};
    size_t errors = 0, warnings = 0;
    for (const auto &e : snap) {
      if (std::find(channels.begin(), channels.end(), e.channel) == channels.end())
        channels.push_back(e.channel);
      errors += e.level == LogLevel::Error;
      warnings += e.level == LogLevel::Warning;
    }
    for (const auto &c : children)
      if (std::find(channels.begin(), channels.end(), c->label) == channels.end())
        channels.push_back(c->label);
    if (!consoleChannel.empty() &&
        std::find(channels.begin(), channels.end(), consoleChannel) == channels.end())
      consoleChannel.clear();

    // ---- header: toggle, title, counters, channel tabs ----
    if (IconButton(consoleVisible ? HICON_CHEVRON_DOWN : HICON_CHEVRON_UP, "toggle",
                   consoleVisible ? "Hide the console" : "Show the console"))
      consoleVisible = !consoleVisible;
    ImGui::SameLine(0, 6);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, Pal::AccentText());
    ImGui::TextUnformatted(HICON_TERMINAL);
    ImGui::PopStyleColor();
    ImGui::SameLine(0, 6);
    ImGui::TextUnformatted("Console");
    ImGui::SameLine(0, 10);
    if (errors) {
      ImGui::TextColored(Pal::Error(), HICON_ERROR " %zu", errors);
      ImGui::SameLine(0, 8);
    }
    if (warnings) {
      ImGui::TextColored(Pal::Warn(), HICON_WARN " %zu", warnings);
      ImGui::SameLine(0, 8);
    }
    if (!errors && !warnings) {
      ImGui::TextDisabled("%zu lines", snap.size());
      ImGui::SameLine(0, 8);
    }
    if (!consoleVisible) {
      ImGui::EndChild();
      return;
    }

    ImGui::SameLine(0, 14);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10, 5));
    auto tab = [&](const std::string &id, const std::string &title) {
      const bool sel = consoleChannel == id;
      PushBtn(sel ? Btn::Primary : Btn::Ghost);
      if (sel)
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.33f, 0.53f, 0.88f, 0.30f));
      if (ImGui::Button((title + "##ch" + id).c_str()))
        consoleChannel = id;
      if (sel)
        ImGui::PopStyleColor();
      ImGui::PopStyleColor(3);
      ImGui::SameLine(0, 2);
    };
    tab("", "All");
    for (const auto &ch : channels)
      tab(ch, ChannelTitle(ch));
    ImGui::PopStyleVar();
    ImGui::NewLine();

    // ---- toolbar: filter, level toggles, auto-scroll, copy, clear ----
    ImGui::SetNextItemWidth(std::min(280.0f, ImGui::GetContentRegionAvail().x * 0.35f));
    ImGui::InputTextWithHint("##LogFilter", HICON_SEARCH "  Filter lines...", consoleFilter,
                             IM_ARRAYSIZE(consoleFilter));
    ImGui::SameLine(0, 10);
    if (IconButton(HICON_INFO, "lvlInfo", "Show info lines", Btn::Ghost, showInfo))
      showInfo = !showInfo;
    ImGui::SameLine(0, 2);
    if (IconButton(HICON_WARN, "lvlWarn", "Show warnings", Btn::Ghost, showWarn))
      showWarn = !showWarn;
    ImGui::SameLine(0, 2);
    if (IconButton(HICON_ERROR, "lvlErr", "Show errors", Btn::Ghost, showError))
      showError = !showError;

    // Lines that pass the filters (indices into snap).
    std::vector<size_t> rows;
    rows.reserve(snap.size());
    std::string filter = consoleFilter;
    std::transform(filter.begin(), filter.end(), filter.begin(),
                   [](unsigned char ch) { return (char)std::tolower(ch); });
    for (size_t i = 0; i < snap.size(); ++i) {
      const auto &e = snap[i];
      if (!consoleChannel.empty() && e.channel != consoleChannel)
        continue;
      const bool lvlOk = e.level == LogLevel::Error     ? showError
                         : e.level == LogLevel::Warning ? showWarn
                                                        : showInfo;
      if (!lvlOk)
        continue;
      if (!filter.empty()) {
        std::string low = e.text;
        std::transform(low.begin(), low.end(), low.begin(),
                       [](unsigned char ch) { return (char)std::tolower(ch); });
        if (low.find(filter) == std::string::npos)
          continue;
      }
      rows.push_back(i);
    }

    const float right = 3 * (ImGui::GetFrameHeight() + 2) + 8;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 10, ImGui::GetWindowWidth() - right - 12));
    if (IconButton(HICON_SCROLL_END, "autoscroll",
                   consoleAutoScroll ? "Auto-scroll is on" : "Auto-scroll is off",
                   Btn::Ghost, consoleAutoScroll))
      consoleAutoScroll = !consoleAutoScroll;
    ImGui::SameLine(0, 2);
    if (IconButton(HICON_COPY, "copy", "Copy the visible lines")) {
      std::string all;
      for (size_t i : rows)
        all += "[" + snap[i].time + "][" + snap[i].channel + "] " + snap[i].text + "\n";
      ImGui::SetClipboardText(all.c_str());
    }
    ImGui::SameLine(0, 2);
    if (IconButton(HICON_TRASH, "clear", "Clear the console"))
      logStore.Clear();

    // ---- lines ----
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.045f, 0.047f, 0.055f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 6));
    ImGui::BeginChild("##LogScroll", ImVec2(0, 0),
                      ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (rows.empty()) {
      ImGui::TextDisabled(snap.empty() ? "Nothing logged yet."
                                       : "No lines match the filters.");
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 3));
    ImGuiListClipper clip;
    clip.Begin((int)rows.size());
    while (clip.Step()) {
      for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r) {
        const auto &e = snap[rows[(size_t)r]];
        ImGui::PushID(r);
        ImGui::BeginGroup();
        ImGui::TextDisabled("%s", e.time.c_str());
        ImGui::SameLine();
        if (consoleChannel.empty()) {
          ImGui::TextColored(ChannelColor(e.channel), "%s", e.channel.c_str());
          ImGui::SameLine();
        }
        if (const char *ic = LevelIcon(e.level)) {
          ImGui::TextColored(LevelColor(e.level), "%s", ic);
          ImGui::SameLine(0, 4);
        }
        ImGui::PushStyleColor(ImGuiCol_Text, LevelColor(e.level));
        ImGui::TextUnformatted(e.text.c_str());
        ImGui::PopStyleColor();
        ImGui::EndGroup();
        if (ImGui::BeginPopupContextItem("##line")) {
          if (ImGui::MenuItem(HICON_COPY "  Copy line"))
            ImGui::SetClipboardText(e.text.c_str());
          if (ImGui::MenuItem(HICON_FILTER "  Only this source"))
            consoleChannel = e.channel;
          ImGui::EndPopup();
        }
        ImGui::PopID();
      }
    }
    ImGui::PopStyleVar();
    const bool bumped = logStore.ConsumeBump();
    if (consoleAutoScroll && bumped)
      ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();

    ImGui::EndChild();
  }

private:
  enum class Section { Projects, Online, Templates, Learn, Settings };

  std::vector<ProjectEntry> projects;
  Section currentSection = Section::Projects;
  char searchBuffer[128] = "";
  bool showNewProjectDialog = false;
  McpSettings mcpSettings;
  char mcpTokenBuf[128] = "";
  char mcpHostBuf[256] = "";
  bool showMcpToken = false;
  char newProjName[128] = "";
  char newProjLocation[512] = "";
  std::string newProjError;
  bool newProj2D = false;

  // Online workspaces (realtime collab rooms on the server).
  bool onlineLoaded = false;
  bool showOnlineToken = false;
  char onlineUrl[256] = "";
  char onlineToken[128] = "";
  char onlineName[64] = "";
  std::thread roomFetch;
  std::atomic<bool> fetching{false};
  std::mutex roomMutex;
  ilmeee::net::CollabRoomList roomList; // guarded by roomMutex
  bool roomListValid = false;           // guarded by roomMutex
  double lastFetch = -1000.0;
  struct WsTarget {
    std::string url;      // ws://... or wss://...
    std::string token;
    std::string cacheKey; // WorkspaceCacheDirForKey; "" = derive from url
    std::string label;    // shown on cards / messages
    bool lan = false;
    std::string serverId; // LAN only
    // The server keeps uploaded project files (online: ilmeee-cloud with
    // Cloudflare R2; LAN: always). From GET /rooms "file_uploads".
    bool fileUploads = false;
  };

  std::string pickForRoom; // workspace waiting for "which local project?"
  WsTarget pickTarget;     // ... and the server it is on
  int hostProjectIdx = 0;
  char hostRoom[64] = "";
  bool hostUploadFiles = true; // "Share on LAN" also publishes the project files

  // Project files going up to / coming down from the server (one at a time).
  struct SyncJob {
    std::thread thread;
    std::atomic<bool> running{false};
    std::atomic<bool> finished{false}; // result ready, not handled yet
    std::atomic<bool> cancel{false};
    std::mutex mutex;
    ilmeee::net::SyncStatus status;   // guarded by mutex
    ilmeee::net::SyncResult result;   // valid once finished
    bool upload = false;
    bool openAfter = false;
    std::string room, project;
    WsTarget target; // server the job talks to
  } syncJob;

  // LAN: the server this Hub hosts (Host on LAN) and the ones found nearby.
  struct LanHostProc {
    std::shared_ptr<ilmeee::Process> proc;
    std::thread reader;
    std::atomic<bool> alive{false};
    std::atomic<int> exitCode{0};
  };
  struct LanEntry {
    ilmeee::net::LanServer server;
    ilmeee::net::CollabRoomList rooms;
  };
  char lanPassword[64] = "";
  std::string lanServerId; // stable id of this computer's LAN server
  std::shared_ptr<LanHostProc> lanHost;
  std::string lanHostError;
  std::thread lanAnnouncer;
  std::atomic<bool> lanAnnounceStop{false};
  std::condition_variable lanCv;
  std::mutex lanMutex;                 // guards the fields below + lanCv
  std::string lanAnnounceStatus;
  std::vector<LanEntry> lanFound;
  std::string lanRendezvousError;
  bool lanScanned = false;
  std::thread lanScan;
  std::atomic<bool> lanScanning{false};
  double lastLanScan = -1000.0;
  std::string syncMessage; // last outcome, shown on the Online page
  bool syncMessageError = false;

  // Log capture state.
  LogStore logStore;
  std::vector<std::shared_ptr<ChildProc>> children;
  NoticeBoard notices;
  // Console UI state.
  bool consoleVisible = true;
  bool consoleAutoScroll = true;
  float consoleHeight = 230.0f; // drag the splitter above the console
  char consoleFilter[128] = "";
  bool showInfo = true, showWarn = true, showError = true;
  // Channel filter: "" = all, else one channel ("Hub", "LAN server", "Editor:<pid>").
  std::string consoleChannel = "";

  // ---------------- Sidebar ----------------
  void DrawSidebar() {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.066f, 0.070f, 0.079f, 1.0f));
    ImGui::BeginChild("##Sidebar", ImVec2(224, 0), false);
    ImGui::PopStyleColor();

    // Logo
    ImGui::SetCursorPos(ImVec2(22, 26));
    ImGui::PushStyleColor(ImGuiCol_Text, Pal::AccentText());
    ImGui::SetWindowFontScale(1.25f);
    ImGui::TextUnformatted("ILMEEE");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    ImGui::SetCursorPos(ImVec2(22, 54));
    ImGui::TextDisabled("Project Hub");

    ImGui::SetCursorPos(ImVec2(22, 100));
    ImGui::TextDisabled("WORKSPACE");
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2);
    SidebarButton(HICON_FOLDER, "Projects", Section::Projects);
    SidebarButton(HICON_GLOBE, "Online Workspaces", Section::Online);
    SidebarButton(HICON_TEMPLATE, "Templates", Section::Templates);
    SidebarButton(HICON_BOOK, "Learn", Section::Learn);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 10);
    ImGui::SetCursorPosX(22);
    ImGui::TextDisabled("HUB");
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2);
    SidebarButton(HICON_SETTINGS, "Settings", Section::Settings);
    if (SidebarItem(LC_BUG, "Report a Bug", false))
      OpenBugIssue();
    ImGui::SetItemTooltip("Opens a new GitHub issue in your browser");

    // Footer: what is running right now.
    int editors = 0;
    for (const auto &c : children)
      editors += c->alive ? 1 : 0;
    const float footerY = ImGui::GetWindowHeight() - 62;
    if (ImGui::GetCursorPosY() < footerY) {
      ImGui::SetCursorPos(ImVec2(22, footerY));
      ImGui::PushStyleColor(ImGuiCol_Text, editors ? Pal::Success() : Pal::Muted());
      ImGui::Text(HICON_PLAY "  %d editor%s running", editors, editors == 1 ? "" : "s");
      ImGui::PopStyleColor();
      ImGui::SetCursorPosX(22);
      ImGui::TextDisabled("Engine 0.1  -  Vulkan / SDL3");
    }
    ImGui::EndChild();
    // Thin border between sidebar and page.
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(b.x - 1, a.y), ImVec2(b.x - 1, b.y),
                                        ImGui::GetColorU32(ImGuiCol_Separator));
  }

  void SidebarButton(const char *icon, const char *label, Section sec) {
    if (SidebarItem(icon, label, currentSection == sec))
      currentSection = sec;
  }

  void OpenBugIssue(const std::string &title = "", const std::string &details = "") {
    std::string error;
    if (!ilmeee::crash::OpenInBrowser(
            ilmeee::crash::BugIssueUrl("IlmeeeHub", title, details), error))
      notices.Post({"Could not open the browser", error, "", true});
  }

  static bool SidebarItem(const char *icon, const char *label, bool active) {
    ImGui::SetCursorPosX(12);
    const float width = ImGui::GetContentRegionAvail().x - 12.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    const bool clicked = ImGui::Selectable("##nav", active, 0, ImVec2(width, 36));
    ImGui::PopID();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (active)
      dl->AddRectFilled(ImVec2(p.x, p.y + 8), ImVec2(p.x + 3, p.y + 28),
                        ImGui::GetColorU32(Pal::Accent()), 2.0f);
    const float ty = p.y + (36 - ImGui::GetTextLineHeight()) * 0.5f;
    const ImU32 col = ImGui::GetColorU32(active ? Pal::AccentText() : Pal::Muted());
    dl->AddText(ImVec2(p.x + 14, ty), col, icon);
    dl->AddText(ImVec2(p.x + 40, ty),
                ImGui::GetColorU32(active ? ImGui::GetStyleColorVec4(ImGuiCol_Text)
                                          : ImVec4(0.78f, 0.81f, 0.85f, 1.0f)),
                label);
    return clicked;
  }

  // ---------------- Main pane ----------------
  void DrawMainPane() {
    ImGui::BeginChild("##Main", ImVec2(0, 0), false);

    DrawTopBar();
    DrawNotices();

    if (!EditorAvailable()) {
      ImGui::SetCursorPosX(24);
      ImGui::BeginGroup();
      StatusText(HICON_WARN, Pal::Warn(), kEditorMissingText);
      ImGui::EndGroup();
      ImGui::Spacing();
    }

    ImGui::SetCursorPosX(24);
    ImGui::BeginChild("##Page", ImVec2(ImGui::GetContentRegionAvail().x - 16, 0), false);
    switch (currentSection) {
    case Section::Projects:
      DrawProjectList();
      break;
    case Section::Online:
      DrawOnlinePane();
      break;
    case Section::Templates:
      DrawTemplatesPlaceholder();
      break;
    case Section::Learn:
      DrawLearnPlaceholder();
      break;
    case Section::Settings:
      DrawSettingsPane();
      break;
    }
    ImGui::EndChild();

    ImGui::EndChild();
  }

  // Banners posted by background work (editor crashed, Vulkan missing).
  void DrawNotices() {
    const auto list = notices.Snapshot();
    HubNotice report; // clicked "Report"; opened after the loop
    for (size_t i = 0; i < list.size(); ++i) {
      const HubNotice &n = list[i];
      const ImVec4 col = n.error ? Pal::Error() : Pal::Warn();
      ImGui::SetCursorPosX(24);
      ImGui::PushID((int)i);
      ImGui::PushStyleColor(ImGuiCol_ChildBg, n.error ? ImVec4(0.150f, 0.085f, 0.090f, 1.0f)
                                                      : ImVec4(0.150f, 0.125f, 0.070f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(col.x, col.y, col.z, 0.40f));
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 10));
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 4));
      ImGui::BeginChild("##notice", ImVec2(ImGui::GetContentRegionAvail().x - 16, 0),
                        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                            ImGuiChildFlags_AlwaysUseWindowPadding);
      const float w = ImGui::GetWindowWidth();
      const float buttonsW = (n.channel.empty() ? 0.0f : 110.0f) +
                             (n.error ? 90.0f : 0.0f) + ImGui::GetFrameHeight() + 8;
      // Text on the left ...
      ImGui::BeginGroup();
      ImGui::TextColored(col, "%s", n.error ? HICON_ERROR : HICON_WARN);
      ImGui::SameLine(0, 8);
      ImGui::BeginGroup();
      ImGui::PushTextWrapPos(w - buttonsW - 28);
      ImGui::TextColored(col, "%s", n.title.c_str());
      ImGui::TextDisabled("%s", n.detail.c_str());
      ImGui::PopTextWrapPos();
      ImGui::EndGroup();
      ImGui::EndGroup();
      // ... actions on the right, vertically centred on the text.
      const float textH = ImGui::GetItemRectSize().y;
      const float by = 10 + std::max(0.0f, (textH - ImGui::GetFrameHeight()) * 0.5f);
      bool close = false, show = false;
      ImGui::SetCursorPos(ImVec2(w - 14 - buttonsW + 8, by));
      if (!n.channel.empty()) {
        show = SmallButton(HICON_TERMINAL "  Show log");
        ImGui::SameLine(0, 6);
      }
      if (n.error) {
        if (SmallButton(LC_BUG "  Report"))
          report = n;
        ImGui::SetItemTooltip("Opens a prefilled GitHub issue; you submit it there");
        ImGui::SameLine(0, 6);
      }
      close = IconButton(HICON_CLOSE, "close", "Dismiss");
      ImGui::EndChild();
      ImGui::PopStyleVar(2);
      ImGui::PopStyleColor(2);
      ImGui::PopID();
      if (show) {
        consoleChannel = n.channel;
        consoleVisible = true;
        showInfo = showWarn = showError = true;
        consoleFilter[0] = '\0';
      }
      if (close || show) {
        notices.Dismiss(i);
        break; // indices changed
      }
    }
    if (!report.title.empty())
      OpenBugIssue(report.title, report.title + "\n\n" + report.detail);
    if (!list.empty())
      ImGui::Spacing();
  }

  static const char *SectionSubtitle(int sec) {
    switch (sec) {
    case 0: return "Open a project, or create a new one";
    case 1: return "Edit a scene together, online or on this network";
    case 2: return "Starting points for new projects";
    case 3: return "Guides and documentation";
    default: return "Editor, MCP and Hub preferences";
    }
  }

  void DrawTopBar() {
    const float available = ImGui::GetContentRegionAvail().x;
    const bool projectsPage = currentSection == Section::Projects;
    const bool compact = projectsPage && available < 820.0f;
    ImGui::BeginChild("##Topbar", ImVec2(0, compact ? 118.0f : 78.0f), false);
    const char *title = currentSection == Section::Projects ? "Projects" :
                        currentSection == Section::Online ? "Online Workspaces" :
                        currentSection == Section::Templates ? "Templates" :
                        currentSection == Section::Learn ? "Learn" : "Settings";
    ImGui::SetCursorPos(ImVec2(24, 16));
    ImGui::SetWindowFontScale(1.22f);
    ImGui::TextUnformatted(title);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::SetCursorPos(ImVec2(24, 44));
    ImGui::TextDisabled("%s", SectionSubtitle((int)currentSection));

    // New / Open are available everywhere; search only where it searches.
    const float newW = ImGui::CalcTextSize(HICON_PLUS "  New Project").x + 24;
    const float openW = ImGui::CalcTextSize(HICON_FOLDER_OPEN "  Open Folder").x + 24;
    ImGui::SetCursorPos(ImVec2(ImGui::GetWindowWidth() - newW - openW - 32, 22));
    if (Button(HICON_FOLDER_OPEN "  Open Folder", Btn::Secondary, ImVec2(openW, 0)))
      OpenExistingProject();
    ImGui::SetItemTooltip("Add an existing project folder and open it");
    ImGui::SameLine(0, 8);
    if (Button(HICON_PLUS "  New Project", Btn::Primary, ImVec2(newW, 0))) {
      showNewProjectDialog = true;
      newProjName[0] = '\0';
      // Default location: $HOME/IlmeeeProjects
      std::string home = HomeDir();
      if (!home.empty()) {
        std::string def = home + "/IlmeeeProjects";
        std::snprintf(newProjLocation, sizeof(newProjLocation), "%s", def.c_str());
      } else {
        newProjLocation[0] = '\0';
      }
      newProjError.clear();
    }
    if (projectsPage) {
      const float searchW = compact ? ImGui::GetWindowWidth() - 48.0f : 260.0f;
      if (compact)
        ImGui::SetCursorPos(ImVec2(24, 76));
      else
        ImGui::SetCursorPos(ImVec2(ImGui::GetWindowWidth() - newW - openW - 52 - searchW, 22));
      ImGui::SetNextItemWidth(searchW);
      ImGui::InputTextWithHint("##Search", HICON_SEARCH "  Search projects...", searchBuffer,
                               IM_ARRAYSIZE(searchBuffer));
    }
    ImGui::EndChild();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, b.y - 1), ImVec2(b.x, b.y - 1),
                                        ImGui::GetColorU32(ImGuiCol_Separator));
    ImGui::Dummy(ImVec2(0, 4));
  }

  void DrawProjectList() {
    if (projects.empty()) {
      // Empty state: say what to do, with the two ways to do it.
      ImGui::Dummy(ImVec2(0, 30));
      const float w = ImGui::GetContentRegionAvail().x;
      auto centered = [&](const char *t, bool muted) {
        ImGui::SetCursorPosX(std::max(0.0f, (w - ImGui::CalcTextSize(t).x) * 0.5f));
        if (muted)
          ImGui::TextDisabled("%s", t);
        else
          ImGui::TextUnformatted(t);
      };
      ImGui::SetWindowFontScale(2.2f);
      ImGui::PushStyleColor(ImGuiCol_Text, Pal::Muted());
      centered(HICON_FOLDER, false);
      ImGui::PopStyleColor();
      ImGui::SetWindowFontScale(1.0f);
      centered("No projects yet", false);
      centered("Create a new project, or add a folder you already have.", true);
      ImGui::Spacing();
      const float bw = 150;
      ImGui::SetCursorPosX(std::max(0.0f, (w - bw * 2 - 8) * 0.5f));
      if (Button(HICON_FOLDER_OPEN "  Open Folder", Btn::Secondary, ImVec2(bw, 0)))
        OpenExistingProject();
      ImGui::SameLine(0, 8);
      if (Button(HICON_PLUS "  New Project", Btn::Primary, ImVec2(bw, 0))) {
        showNewProjectDialog = true;
        newProjName[0] = '\0';
        const std::string home = HomeDir();
        std::snprintf(newProjLocation, sizeof(newProjLocation), "%s",
                      home.empty() ? "" : (home + "/IlmeeeProjects").c_str());
        newProjError.clear();
      }
      return;
    }

    std::string filter = searchBuffer;
    std::transform(filter.begin(), filter.end(), filter.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });

    ImGui::TextDisabled("RECENT PROJECTS  -  %zu", projects.size());
    ImGui::BeginChild("##ProjectScroll", ImVec2(0, 0), false);
    size_t shown = 0;
    for (size_t i = 0; i < projects.size(); ++i) {
      auto &p = projects[i];
      if (!filter.empty()) {
        std::string lname = p.name, lpath = p.path;
        std::transform(lname.begin(), lname.end(), lname.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        std::transform(lpath.begin(), lpath.end(), lpath.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        if (lname.find(filter) == std::string::npos &&
            lpath.find(filter) == std::string::npos)
          continue;
      }
      ++shown;
      DrawProjectCard(p, i);
    }
    if (!shown)
      ImGui::TextDisabled(HICON_SEARCH "  No project matches '%s'.", searchBuffer);
    ImGui::EndChild();
  }

  void DrawProjectCard(ProjectEntry &p, size_t index) {
    ImGui::PushID((int)index);
    const bool compact = ImGui::GetContentRegionAvail().x < 640.0f;
    const float cardHeight = compact ? 150.0f : 112.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Pal::Card());
    ImGui::PushStyleColor(ImGuiCol_Border, Pal::CardBorder());
    ImGui::BeginChild("##Card", ImVec2(0, cardHeight), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float cardWidth = ImGui::GetWindowWidth();
    const ImVec2 cardMin = ImGui::GetWindowPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();

    bool running = false;
    for (const auto &c : children)
      running |= c->alive && c->projectPath == p.path;

    // Icon tile
    const ImVec2 tile(cardMin.x + 16, cardMin.y + 16);
    dl->AddRectFilled(tile, ImVec2(tile.x + 40, tile.y + 40),
                      ImGui::GetColorU32(ImVec4(0.33f, 0.53f, 0.88f, 0.16f)), 8.0f);
    ImGui::SetWindowFontScale(1.45f);
    const ImVec2 isz = ImGui::CalcTextSize(HICON_FOLDER);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                ImVec2(tile.x + (40 - isz.x) * 0.5f, tile.y + (40 - isz.y) * 0.5f),
                ImGui::GetColorU32(Pal::AccentText()), HICON_FOLDER);
    ImGui::SetWindowFontScale(1.0f);

    const float x0 = 70;
    ImGui::SetCursorPos(ImVec2(x0, 15));
    ImGui::TextUnformatted(p.name.empty() ? "(unnamed)" : p.name.c_str());
    ImGui::SameLine(0, 10);
    Chip(("v" + (p.engineVersion.empty() ? std::string("0.1") : p.engineVersion)).c_str(),
         Pal::Muted());
    ImGui::SameLine(0, 6);
    Chip(p.is2D ? HICON_IMAGE " 2D" : HICON_BOX " 3D", Pal::AccentText());
    if (running) {
      ImGui::SameLine(0, 6);
      Chip(HICON_PLAY " RUNNING", Pal::Success());
    }
    if (!p.lastOpened.empty() && !compact) {
      const std::string opened = "Opened " + p.lastOpened;
      ImGui::SameLine(cardWidth - ImGui::CalcTextSize(opened.c_str()).x - 18);
      ImGui::TextDisabled("%s", opened.c_str());
    }
    ImGui::SetCursorPos(ImVec2(x0, 41));
    ImGui::TextDisabled("%s", p.path.c_str());

    ImGui::SetCursorPos(ImVec2(x0, 72));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4, 3));
    if (ImGui::Checkbox("MCP", &p.mcpEnabled))
      SaveRecentProjects(projects);
    ImGui::PopStyleVar();
    ImGui::SetItemTooltip("Let AI tools (MCP) drive the editor. Applies the next time this "
                          "project is opened.");
    bool mcpRunning = false;
    std::string token, publicHost;
    for (const auto &child : children) {
      if (!child->alive || !child->mcpEnabled || child->projectPath != p.path)
        continue;
      mcpRunning = true;
      publicHost = child->publicHost;
      std::lock_guard<std::mutex> lock(child->tokenMutex);
      token = child->mcpToken;
      break;
    }
    ImGui::SameLine(0, 10);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled(mcpRunning ? "Active on 127.0.0.1:9220"
                        : p.mcpEnabled ? "On at next launch (127.0.0.1:9220)"
                                       : "Off");
    if (!token.empty()) {
      ImGui::SameLine(0, 8);
      if (IconButton(HICON_KEY, "copyToken", "Copy the MCP token"))
        ImGui::SetClipboardText(token.c_str());
      if (!publicHost.empty()) {
        ImGui::SameLine(0, 2);
        if (IconButton(HICON_LINK, "copyUrl",
                       "Copy the connector URL for claude.ai (contains the token)"))
          ImGui::SetClipboardText(("https://" + publicHost + "/mcp/" + token).c_str());
      }
    }

    const float openW = 112;
    const float h = ImGui::GetFrameHeight();
    ImGui::SetCursorPos(compact ? ImVec2(x0, 108) : ImVec2(cardWidth - openW - h - 26, 66));
    if (Button(HICON_PLAY "  Open", Btn::Primary, ImVec2(openW, 0)))
      LaunchAndTouch(index);
    ImGui::SetItemTooltip(running ? "Open another editor window for this project"
                                  : "Open this project in the editor");
    ImGui::SameLine(0, 6);
    const bool remove = IconButton(HICON_TRASH, "remove",
                                   "Remove from this list (the folder stays on disk)",
                                   Btn::Danger);
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopID();
    if (remove) {
      projects.erase(projects.begin() + (long)index);
      SaveRecentProjects(projects);
    }
    ImGui::Dummy(ImVec2(0, 2));
  }

  // ---------------- Online + LAN workspaces ----------------
  //
  // A workspace lives on a realtime server: the online one (Settings below)
  // or a server on this network (Host on LAN, or found by LAN discovery).
  // Everything that joins, downloads or uploads takes the WsTarget it is for.
  WsTarget OnlineTarget() const {
    WsTarget t{onlineUrl, onlineToken, "", "online server", false, ""};
    t.fileUploads = onlineFileUploads.load();
    return t;
  }
  std::atomic<bool> onlineFileUploads{false}; // last GET /rooms of the online server

  WsTarget LanTargetFor(const ilmeee::net::LanServer &s) const {
    return {s.WsUrl(), lanPassword, "lan-" + s.id,
            (s.name.empty() ? s.id : s.name) + " (" + s.host + ")", true, s.id};
  }

  // The LAN server this Hub runs (Host on LAN), reached over loopback.
  WsTarget OwnLanTarget() const {
    ilmeee::net::LanServer s;
    s.id = lanServerId;
    s.name = std::string(onlineName) + " (this computer)";
    s.host = "127.0.0.1";
    s.port = ilmeee::net::kLanServerPort;
    WsTarget t = LanTargetFor(s);
    t.label = "this computer (LAN)";
    return t;
  }

  fs::path CacheDirFor(const WsTarget &t, const std::string &room) const {
    return t.cacheKey.empty() ? ilmeee::net::WorkspaceCacheDir(t.url, room)
                              : ilmeee::net::WorkspaceCacheDirForKey(t.cacheKey, room);
  }

  void LoadOnlineSettings() {
    onlineLoaded = true;
    json j = ReadCollabJson();
    std::snprintf(onlineUrl, sizeof onlineUrl, "%s",
                  j.value("url", std::string(ilmeee::net::kCollabDefaultUrl)).c_str());
    std::snprintf(onlineToken, sizeof onlineToken, "%s", j.value("token", std::string()).c_str());
    std::string name = j.value("name", std::string());
    if (name.empty()) {
      const char *u = std::getenv("USER");
      if (!u || !*u)
        u = std::getenv("USERNAME");
      name = u && *u ? u : "editor";
    }
    std::snprintf(onlineName, sizeof onlineName, "%s", name.c_str());
    std::snprintf(lanPassword, sizeof lanPassword, "%s",
                  j.value("lanPassword", std::string()).c_str());
    lanServerId = j.value("lanServerId", std::string());
    const bool idOk = lanServerId.size() >= 8 &&
                      std::all_of(lanServerId.begin(), lanServerId.end(),
                                  [](unsigned char c) { return std::isalnum(c); });
    if (!idOk) {
      // Stable id of this computer's LAN server: copies downloaded from it
      // are found again after the router hands out a new address.
      static const char *hex = "0123456789abcdef";
      std::random_device rd;
      lanServerId = "h";
      for (int i = 0; i < 15; ++i)
        lanServerId += hex[rd() & 15];
      j["lanServerId"] = lanServerId;
      WriteCollabJson(j);
    }
  }

  void SaveOnlineSettings() {
    json j = ReadCollabJson();
    j["url"] = std::string(onlineUrl);
    j["token"] = std::string(onlineToken);
    j["name"] = std::string(onlineName);
    j["lanPassword"] = std::string(lanPassword);
    WriteCollabJson(j);
  }

  // collab.json links a local folder to a workspace: rooms[path] = room for
  // the online server (the editor uses the same map), lanRooms[path] =
  // "<server id>/<room>" for LAN servers.
  static std::string LinkValue(const WsTarget &t, const std::string &room) {
    return t.lan ? t.serverId + "/" + room : room;
  }
  static const char *LinkMap(const WsTarget &t) { return t.lan ? "lanRooms" : "rooms"; }

  // The local folder of a workspace: the one linked to it, else a project of
  // ours with the workspace's projectId — so the same project shared online
  // and on LAN opens the same folder (and stays consistent) on both.
  std::string LocalCopyOf(const std::string &room, const WsTarget &t,
                          const std::string &projectId = {}) {
    const json j = ReadCollabJson();
    const std::string want = LinkValue(t, room);
    if (auto r = j.find(LinkMap(t)); r != j.end() && r->is_object())
      for (auto it = r->begin(); it != r->end(); ++it) {
        std::error_code ec;
        if (it->is_string() && it->get<std::string>() == want && fs::is_directory(it.key(), ec))
          return it.key();
      }
    if (!projectId.empty())
      for (const auto &p : projects) {
        std::error_code ec;
        if (p.projectId == projectId && fs::is_directory(p.path, ec))
          return p.path;
      }
    return {};
  }

  void LinkLocalCopy(const std::string &path, const std::string &room, const WsTarget &t) {
    json j = ReadCollabJson();
    const char *map = LinkMap(t);
    const std::string value = LinkValue(t, room);
    if (!j.contains(map) || !j[map].is_object())
      j[map] = json::object();
    // One folder per workspace: linking a new one replaces the old link.
    for (auto it = j[map].begin(); it != j[map].end();)
      it = (it->is_string() && it->get<std::string>() == value && it.key() != path)
               ? j[map].erase(it)
               : std::next(it);
    j[map][path] = value;
    WriteCollabJson(j);
  }

  void RefreshRooms() {
    if (fetching)
      return;
    if (roomFetch.joinable())
      roomFetch.join();
    fetching = true;
    lastFetch = ImGui::GetTime();
    const std::string url = onlineUrl, token = onlineToken;
    roomFetch = std::thread([this, url, token] {
      auto list = ilmeee::net::FetchCollabRooms(url, token);
      if (list.ok)
        onlineFileUploads = list.fileUploads;
      {
        std::lock_guard<std::mutex> lock(roomMutex);
        roomList = std::move(list);
        roomListValid = true;
      }
      fetching = false;
    });
  }

  void OpenWorkspace(const std::string &projectPath, const std::string &room,
                     const WsTarget &t) {
    LinkLocalCopy(projectPath, room, t);
    AddOrUpdateProject(projectPath, "");
    const size_t idx = IndexOf(projectPath);
    const bool mcp = idx < projects.size() && projects[idx].mcpEnabled;
    hostProjectIdx = 0; // AddOrUpdateProject moved it to the top
    // The online server is the editor's saved default; a LAN server is
    // handed over for this session only.
    if (LaunchEditor(projectPath, mcp, room, t.lan ? t.url : std::string(),
                     t.lan ? t.token : std::string()) &&
        idx < projects.size()) {
      projects[idx].lastOpened = TodayIsoDate();
      SaveRecentProjects(projects);
    }
  }

  static ImVec4 Rgb(std::uint32_t c) {
    return ImVec4((float)(c >> 16 & 255) / 255.0f, (float)(c >> 8 & 255) / 255.0f,
                  (float)(c & 255) / 255.0f, 1.0f);
  }

  static std::string Ago(std::uint64_t whenUnix) {
    if (!whenUnix)
      return "never";
    const auto now = (std::uint64_t)std::time(nullptr);
    const std::uint64_t d = now > whenUnix ? now - whenUnix : 0;
    if (d < 60) return "just now";
    if (d < 3600) return std::to_string(d / 60) + " min ago";
    if (d < 86400) return std::to_string(d / 3600) + " h ago";
    return std::to_string(d / 86400) + " days ago";
  }

  static std::string HumanBytes(std::uint64_t b) {
    char buf[32];
    if (b < 1024)
      std::snprintf(buf, sizeof buf, "%llu B", (unsigned long long)b);
    else if (b < (1ull << 20))
      std::snprintf(buf, sizeof buf, "%.1f KB", (double)b / 1024.0);
    else if (b < (1ull << 30))
      std::snprintf(buf, sizeof buf, "%.1f MB", (double)b / (1024.0 * 1024.0));
    else
      std::snprintf(buf, sizeof buf, "%.2f GB", (double)b / (1024.0 * 1024.0 * 1024.0));
    return buf;
  }

  // collab.json "downloaded": {folder: link value} = folders the Hub filled
  // from a workspace, as opposed to a project the user made: only those are
  // refreshed from the server on Join. Copies from before (the old workspace
  // cache under ~/.ilmeeeengine/workspaces) still count.
  bool IsDownloadedCopy(const std::string &path, const std::string &room, const WsTarget &t) {
    const json j = ReadCollabJson();
    if (auto d = j.find("downloaded"); d != j.end() && d->is_object())
      if (auto it = d->find(path);
          it != d->end() && it->is_string() && it->get<std::string>() == LinkValue(t, room))
        return true;
    std::error_code ec;
    return fs::equivalent(fs::path(path), CacheDirFor(t, room), ec) && !ec;
  }

  void MarkDownloaded(const std::string &path, const std::string &room, const WsTarget &t) {
    json j = ReadCollabJson();
    if (!j.contains("downloaded") || !j["downloaded"].is_object())
      j["downloaded"] = json::object();
    j["downloaded"][path] = LinkValue(t, room);
    WriteCollabJson(j);
  }

  // Where a workspace goes inside the folder the user picked: the folder
  // itself when it is empty, else a new "<room>" (or "<room>-2", ...) inside
  // it, so nothing already there is overwritten. Empty path = no free name.
  static fs::path DownloadDirIn(const fs::path &picked, const std::string &room) {
    auto vacant = [](const fs::path &p) {
      std::error_code ec;
      if (!fs::exists(p, ec))
        return true;
      return fs::is_directory(p, ec) && fs::is_empty(p, ec) && !ec;
    };
    if (vacant(picked))
      return picked;
    for (int i = 1; i < 100; ++i) {
      const fs::path p = picked / ilmeee::net::PathFromUtf8(
                                      i == 1 ? room : room + "-" + std::to_string(i));
      if (vacant(p))
        return p;
    }
    return {};
  }

  // Join without a copy: download straight into a folder the user picks
  // (no hidden cache), then open it.
  void DownloadIntoPickedFolder(const std::string &room, const WsTarget &t) {
    json j = ReadCollabJson();
    const std::string last = j.value("downloadParent", std::string());
    nfdchar_t *out = nullptr;
    if (NFD::PickFolder(out, last.empty() ? nullptr : last.c_str()) != NFD_OKAY || !out)
      return;
    const fs::path picked = ilmeee::net::PathFromUtf8(out);
    NFD::FreePath(out);
    const fs::path dest = DownloadDirIn(picked, room);
    if (dest.empty()) {
      syncMessage = "No free folder name for '" + room + "' in " +
                    ilmeee::net::PathToUtf8(picked) + ": pick another folder.";
      syncMessageError = true;
      return;
    }
    // Next time, start the picker where the projects go.
    j["downloadParent"] = ilmeee::net::PathToUtf8(dest == picked ? picked.parent_path() : picked);
    WriteCollabJson(j);
    const std::string d = ilmeee::net::PathToUtf8(dest);
    // Linked before the download: if it stops halfway, Join resumes here.
    LinkLocalCopy(d, room, t);
    MarkDownloaded(d, room, t);
    StartSync(false, d, room, /*openAfter=*/true, t);
  }

  // Runs PublishProject / DownloadProject on a worker; PollSyncJob opens the
  // editor when it is done (if openAfter).
  void StartSync(bool upload, const std::string &project, const std::string &room,
                 bool openAfter, const WsTarget &t) {
    if (syncJob.running)
      return;
    // An online server that keeps no files (the old realtime-only one)
    // refuses uploads anyway; this only avoids a pointless scan.
    if (upload && !t.lan && !t.fileUploads) {
      syncMessage = "This online server does not store project files (it is not the "
                    "ilmeee-cloud server): everyone joins with their own copy.";
      syncMessageError = true;
      return;
    }
    if (syncJob.thread.joinable())
      syncJob.thread.join();
    syncJob.upload = upload;
    syncJob.openAfter = openAfter;
    syncJob.room = room;
    syncJob.project = project;
    syncJob.target = t;
    syncJob.cancel = false;
    syncJob.finished = false;
    {
      std::lock_guard<std::mutex> lock(syncJob.mutex);
      syncJob.status = {};
      syncJob.status.phase = upload ? "Preparing upload" : "Connecting";
    }
    syncMessage.clear();
    syncJob.running = true;
    const std::string url = t.url, token = t.token, by = onlineName;
    logStore.Push("Hub", std::string(upload ? "Uploading " : "Downloading ") +
                             "project files for workspace '" + room + "' (" + t.label +
                             ")...");
    // Our own LAN server reads the files from the project folder itself:
    // sharing sends only the list, never a second copy on this disk.
    const bool linked = upload && t.lan && t.serverId == lanServerId && LanHosting();
    syncJob.thread = std::thread([this, upload, linked, url, token, by, room, project] {
      auto progress = [this](const ilmeee::net::SyncStatus &st) {
        std::lock_guard<std::mutex> lock(syncJob.mutex);
        syncJob.status = st;
      };
      const fs::path dir = ilmeee::net::PathFromUtf8(project);
      auto res = linked   ? ilmeee::net::PublishProjectLinked(url, token, room, dir, by,
                                                              progress, &syncJob.cancel)
                 : upload ? ilmeee::net::PublishProject(url, token, room, dir, by, progress,
                                                        &syncJob.cancel)
                          : ilmeee::net::DownloadProject(url, token, room, dir, progress,
                                                         &syncJob.cancel);
      {
        std::lock_guard<std::mutex> lock(syncJob.mutex);
        syncJob.result = std::move(res);
      }
      syncJob.finished = true;
      syncJob.running = false;
    });
  }

  void PollSyncJob() {
    if (!syncJob.finished.exchange(false))
      return;
    ilmeee::net::SyncResult r;
    {
      std::lock_guard<std::mutex> lock(syncJob.mutex);
      r = syncJob.result;
    }
    for (const auto &f : r.failed)
      logStore.Push("Hub", "  not downloaded: " + f);
    for (const auto &w : r.warnings)
      logStore.Push("Hub", "  warning: " + w);
    if (!r.ok) {
      syncMessage = std::string(syncJob.upload ? "Upload" : "Download") + " failed: " + r.error;
      syncMessageError = true;
      logStore.Push("Hub", syncMessage);
      // Some files failed but the rest are here: open anyway, the editor
      // reports each object whose asset is missing.
      if (!syncJob.upload && !r.failed.empty() && r.failed.size() < r.files &&
          syncJob.openAfter) {
        syncMessage += " - opening with the files that did arrive (see Logs)";
        OpenWorkspace(syncJob.project, syncJob.room, syncJob.target);
      }
      return;
    }
    char buf[256];
    if (syncJob.upload && syncJob.target.lan && syncJob.target.serverId == lanServerId)
      std::snprintf(buf, sizeof buf,
                    "Shared '%s' on LAN: %zu files (%s), served from the project folder "
                    "(no copy).",
                    syncJob.room.c_str(), r.files, HumanBytes(r.bytes).c_str());
    else if (syncJob.upload)
      std::snprintf(buf, sizeof buf, "Uploaded '%s': %zu files (%s), %zu new (%s).",
                    syncJob.room.c_str(), r.files, HumanBytes(r.bytes).c_str(), r.transferred,
                    HumanBytes(r.transferredBytes).c_str());
    else
      std::snprintf(buf, sizeof buf, "'%s' is up to date: %zu files (%s), %zu downloaded (%s)%s.",
                    syncJob.room.c_str(), r.files, HumanBytes(r.bytes).c_str(), r.transferred,
                    HumanBytes(r.transferredBytes).c_str(),
                    r.removed ? ", old files removed" : "");
    syncMessage = buf;
    if (!r.warnings.empty())
      syncMessage += " " + std::to_string(r.warnings.size()) +
                     " file(s) may not download on every device (e.g. Windows) - see Logs.";
    syncMessageError = false;
    logStore.Push("Hub", syncMessage);
    lastFetch = -1000.0; // show the new file info right away
    lastLanScan = -1000.0;
    if (syncJob.openAfter)
      OpenWorkspace(syncJob.project, syncJob.room, syncJob.target);
  }

  void DrawSyncProgress() {
    if (syncJob.running) {
      ilmeee::net::SyncStatus st;
      {
        std::lock_guard<std::mutex> lock(syncJob.mutex);
        st = syncJob.status;
      }
      const float frac =
          st.totalBytes ? (float)((double)st.doneBytes / (double)st.totalBytes)
          : st.totalFiles ? (float)st.doneFiles / (float)st.totalFiles
                          : 0.0f;
      char overlay[128];
      if (st.totalBytes)
        std::snprintf(overlay, sizeof overlay, "%s  %zu/%zu  %s / %s", st.phase.c_str(),
                      st.doneFiles, st.totalFiles, HumanBytes(st.doneBytes).c_str(),
                      HumanBytes(st.totalBytes).c_str());
      else
        std::snprintf(overlay, sizeof overlay, "%s...", st.phase.c_str());
      ImGui::ProgressBar(frac, ImVec2(-100, 0), overlay);
      ImGui::SameLine();
      if (Button(HICON_CLOSE "  Cancel##sync", Btn::Secondary, ImVec2(90, 0)))
        syncJob.cancel = true;
      if (!st.file.empty())
        ImGui::TextDisabled("%s", st.file.c_str());
    } else if (!syncMessage.empty()) {
      StatusText(syncMessageError ? HICON_ERROR : HICON_CHECK,
                 syncMessageError ? Pal::Error() : Pal::Success(), syncMessage);
    }
  }

  // ---- LAN server hosted by this Hub ----------------------------------------

  // ilmeee-realtime next to the Hub (installed), else the cargo build in the
  // repo (development: build/bin -> server/realtime/target/...).
  static std::string FindRealtimeServerBinary() {
    const std::string sib = ilmeee::SiblingExecutable("ilmeee-realtime");
    std::error_code ec;
    if (fs::exists(sib, ec))
      return sib;
    const fs::path exe = ilmeee::ExecutableDir();
#ifdef _WIN32
    const char *name = "ilmeee-realtime.exe";
#else
    const char *name = "ilmeee-realtime";
#endif
    for (const char *profile : {"release", "debug"}) {
      const fs::path p = exe / ".." / ".." / "server" / "realtime" / "target" / profile / name;
      if (fs::exists(p, ec))
        return fs::weakly_canonical(p, ec).string();
    }
    return {};
  }

  bool LanHosting() const { return lanHost && lanHost->alive; }

  void StartLanServer() {
    if (LanHosting())
      return;
    StopLanServer();
    lanHostError.clear();
    const std::string bin = FindRealtimeServerBinary();
    if (bin.empty()) {
      lanHostError = "ilmeee-realtime was not found next to the Hub (or in "
                     "server/realtime/target: run `cargo build --release` there).";
      logStore.Push("Hub", lanHostError);
      return;
    }
    ilmeee::ProcessOptions o;
    o.program = bin;
    o.env = {{"HOST", "0.0.0.0"},
             {"PORT", std::to_string(ilmeee::net::kLanServerPort)},
             {"RT_DISCOVERY_PORT", std::to_string(ilmeee::net::kLanDiscoveryPort)},
             {"RT_SERVER_ID", lanServerId},
             {"RT_SERVER_NAME", std::string(onlineName)},
             {"ILMEEE_RT_TOKEN", std::string(lanPassword)},
             {"RT_DATA_DIR", ilmeee::net::PathToUtf8(ilmeee::UserDataRoot() / "lan-server")},
             // Shared projects are served from their own folders (linked
             // manifests), not copied into the server's data directory.
             {"RT_ALLOW_LINKED", "1"},
             // Other computers on the network may share onto this server.
             // The online (wss) server never stores files: RT_STORE_BLOBS
             // stays off there.
             {"RT_STORE_BLOBS", "1"}};
    auto host = std::make_shared<LanHostProc>();
    host->proc = std::make_shared<ilmeee::Process>();
    std::string error;
    if (!host->proc->Start(o, error)) {
      lanHostError = "Could not start the LAN server: " + error;
      logStore.Push("Hub", lanHostError);
      return;
    }
    host->alive = true;
    LogStore *store = &logStore;
    host->reader = std::thread([host, store] {
      // Drain the pipe (a full pipe would block the server) into the log.
      std::string buf;
      char chunk[4096];
      long n;
      while ((n = host->proc->Read(chunk, sizeof chunk)) > 0) {
        buf.append(chunk, (size_t)n);
        size_t pos;
        while ((pos = buf.find('\n')) != std::string::npos) {
          std::string line = StripAnsi(buf.substr(0, pos));
          buf.erase(0, pos + 1);
          if (!line.empty() && line.back() == '\r')
            line.pop_back();
          if (!line.empty())
            store->Push("LAN server", line);
        }
      }
      int code = 0;
      host->proc->TryWait(code);
      host->exitCode = code;
      host->alive = false;
    });
    lanHost = host;
    logStore.Push("Hub", "LAN server started on port " +
                             std::to_string(ilmeee::net::kLanServerPort) + " (" +
                             (lanPassword[0] ? "password protected" : "open to this network") +
                             ")");
    // Announce on the online server so devices on another subnet of this
    // network find it too (only when an online token is configured).
    lanAnnounceStop = false;
    const std::string url = onlineUrl, token = onlineToken;
    ilmeee::net::LanAnnouncement ann{lanServerId, onlineName, ilmeee::net::kLanServerPort,
                                     lanPassword[0] != '\0', {}};
    lanAnnouncer = std::thread([this, url, token, ann]() mutable {
      if (token.empty() || url.empty()) {
        std::lock_guard<std::mutex> lock(lanMutex);
        lanAnnounceStatus = "not announced online (no online server token)";
        return;
      }
      std::unique_lock<std::mutex> lock(lanMutex);
      while (!lanAnnounceStop) {
        ann.addrs = ilmeee::net::LocalLanAddresses(); // the address may change
        lock.unlock();
        std::string err;
        const bool ok = !ann.addrs.empty() &&
                        ilmeee::net::AnnounceLan(url, token, ann, false, err);
        lock.lock();
        lanAnnounceStatus = ok ? "also announced on the online server (other subnets)"
                          : ann.addrs.empty() ? "no LAN address on this computer"
                                              : "online announce failed: " + err;
        lanCv.wait_for(lock, std::chrono::seconds(60), [this] { return lanAnnounceStop.load(); });
      }
      lock.unlock();
      std::string err;
      ilmeee::net::AnnounceLan(url, token, ann, true, err);
    });
    lastLanScan = ImGui::GetTime() - 8.0; // rescan shortly: show it in the list
  }

  void StopLanServer() {
    {
      std::lock_guard<std::mutex> lock(lanMutex);
      lanAnnounceStop = true;
    }
    lanCv.notify_all();
    if (lanAnnouncer.joinable())
      lanAnnouncer.join();
    if (lanHost) {
      if (lanHost->alive && lanHost->proc)
        lanHost->proc->Terminate();
      if (lanHost->reader.joinable())
        lanHost->reader.join();
      lanHost.reset();
      logStore.Push("Hub", "LAN server stopped.");
    }
  }

  // ---- LAN discovery --------------------------------------------------------

  void ScanLan() {
    if (lanScanning)
      return;
    if (lanScan.joinable())
      lanScan.join();
    lanScanning = true;
    lastLanScan = ImGui::GetTime();
    const std::string url = onlineToken[0] ? std::string(onlineUrl) : std::string();
    const std::string token = onlineToken, password = lanPassword;
    lanScan = std::thread([this, url, token, password] {
      auto found = ilmeee::net::DiscoverLanServers(url, token);
      std::vector<LanEntry> entries;
      for (auto &s : found.servers) {
        LanEntry e;
        e.server = s;
        e.rooms = ilmeee::net::FetchCollabRooms(s.WsUrl(), password, 4);
        entries.push_back(std::move(e));
      }
      {
        std::lock_guard<std::mutex> lock(lanMutex);
        lanFound = std::move(entries);
        lanRendezvousError = found.rendezvousError;
        lanScanned = true;
      }
      lanScanning = false;
    });
  }

  // ---- drawing --------------------------------------------------------------

  // "ONLINE" / "LAN" chip in front of a workspace name.
  static void Badge(bool lan) {
    Chip(lan ? HICON_LAN " LAN" : HICON_GLOBE " ONLINE",
         lan ? Pal::Lan() : Pal::AccentText());
    ImGui::SameLine(0, 8);
  }

  // Project picker + workspace name + the button that puts it on `t`.
  void DrawShareProject(const char *id, const WsTarget &t, bool enabled,
                        const char *disabledWhy) {
    ImGui::PushID(id);
    if (projects.empty()) {
      ImGui::TextDisabled("Add a project on the Projects page first.");
      ImGui::PopID();
      return;
    }
    hostProjectIdx = std::clamp(hostProjectIdx, 0, (int)projects.size() - 1);
    ImGui::SetNextItemWidth(260);
    if (ImGui::BeginCombo("##hostProject", projects[(size_t)hostProjectIdx].name.c_str())) {
      for (int i = 0; i < (int)projects.size(); ++i)
        if (ImGui::Selectable(projects[(size_t)i].name.c_str(), i == hostProjectIdx)) {
          hostProjectIdx = i;
          hostRoom[0] = '\0';
        }
      ImGui::EndCombo();
    }
    const ProjectEntry &hp = projects[(size_t)hostProjectIdx];
    if (hostRoom[0] == '\0') {
      const json j = ReadCollabJson();
      std::string room = SanitizeRoomName(fs::path(hp.path).filename().string());
      if (auto r = j.find("rooms"); r != j.end() && r->is_object())
        if (auto it = r->find(hp.path); it != r->end() && it->is_string())
          room = it->get<std::string>();
      std::snprintf(hostRoom, sizeof hostRoom, "%s", room.c_str());
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220);
    ImGui::InputTextWithHint("##room", "Workspace name", hostRoom, sizeof hostRoom,
                             ImGuiInputTextFlags_CharsNoBlank);
    ImGui::SetItemTooltip("Workspace name (letters, digits, - _ .)");
    ImGui::SameLine();
    const std::string room = SanitizeRoomName(hostRoom);
    ImGui::BeginDisabled(room.empty() || !enabled || syncJob.running);
    if (Button(t.lan ? HICON_LAN "  Share on LAN" : HICON_GLOBE "  Go online", Btn::Primary)) {
      if ((t.lan || t.fileUploads) && hostUploadFiles) {
        LinkLocalCopy(hp.path, room, t);
        StartSync(true, hp.path, room, /*openAfter=*/true, t);
      } else {
        OpenWorkspace(hp.path, room, t);
      }
      lastFetch = ImGui::GetTime() - 3.0; // refresh soon to show it
      lastLanScan = ImGui::GetTime() - 8.0;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
      ImGui::SetTooltip("%s", !enabled ? disabledWhy
                                       : "Opens the project and joins the workspace. A new "
                                         "(empty) workspace takes this project's current scene.");
    if (t.lan || t.fileUploads) {
      ImGui::Checkbox("Share the project files, so people without a copy can join",
                      &hostUploadFiles);
      if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Only files the server does not have yet are sent. Skipped: "
                          "build/, .git/, compiled scripts, and anything listed in the "
                          "project's .ilmeeeignore (one folder/ or *.ext per line).");
    } else {
      StatusText(HICON_INFO, Pal::Muted(),
                 "This online server does not store project files: only the scene is "
                 "shared, everyone joins with their own copy of the project.");
    }
    ImGui::PopID();
  }

  // One workspace card (online or LAN).
  void DrawRoomCard(const ilmeee::net::CollabRoomInfo &room, const WsTarget &t) {
    ImGui::PushID((t.url + "|" + room.name).c_str());
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Pal::Card());
    ImGui::PushStyleColor(ImGuiCol_Border, t.lan ? ImVec4(0.30f, 0.55f, 0.42f, 0.45f)
                                                 : Pal::CardBorder());
    ImGui::BeginChild("##ws", ImVec2(0, 0),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
                      ImGuiWindowFlags_NoScrollbar);
    const float cardW = ImGui::GetWindowWidth();
    const float actionsW = 150;
    const float textW = cardW - actionsW - 30;

    ImGui::BeginGroup();
    Badge(t.lan);
    ImGui::TextUnformatted(room.name.c_str());
    ImGui::SameLine(0, 12);
    if (room.scenes.size() > 1)
      ImGui::TextDisabled("%zu scenes, %zu objects  -  active %s", room.scenes.size(),
                          room.objects, Ago(room.updatedUnix).c_str());
    else
      ImGui::TextDisabled("%zu objects  -  active %s", room.objects,
                          Ago(room.updatedUnix).c_str());
    if (t.lan)
      ImGui::TextDisabled(HICON_SERVER "  on %s", t.label.c_str());
    if (room.peers.empty()) {
      ImGui::TextDisabled(HICON_USER "  Nobody online");
    } else {
      ImGui::TextDisabled(HICON_USER);
      for (size_t i = 0; i < room.peers.size(); ++i) {
        ImGui::SameLine(0, i ? 10 : 6);
        ImGui::ColorButton("##pc", Rgb(room.peers[i].second), ImGuiColorEditFlags_NoTooltip,
                           ImVec2(10, 10));
        ImGui::SameLine(0, 4);
        ImGui::TextUnformatted(room.peers[i].first.c_str());
      }
    }
    if (room.hasFiles)
      ImGui::TextDisabled(HICON_BOX "  Project files: %zu (%s), shared %s", room.fileCount,
                          HumanBytes(room.fileBytes).c_str(), Ago(room.filesUpdatedUnix).c_str());
    const std::string local = LocalCopyOf(room.name, t, room.projectId);
    const bool downloaded = !local.empty() && IsDownloadedCopy(local, room.name, t);
    bool openHere = false;
    for (const auto &c : children)
      openHere |= c->alive && c->collabRoom == room.name &&
                  c->collabServer == (t.lan ? t.url : std::string());
    ImGui::PushTextWrapPos(textW);
    if (local.empty())
      ImGui::TextDisabled(HICON_FOLDER "  %s",
                          room.hasFiles ? "Not on this computer yet: Join downloads it into a "
                                          "folder you pick"
                                        : "No copy on this computer: Join asks for your copy of "
                                          "the project");
    else
      ImGui::TextDisabled(HICON_FOLDER "  %s: %s", downloaded ? "Downloaded copy" : "Your copy",
                          local.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    // Actions, right column.
    const bool busy = syncJob.running;
    const bool willDownload = local.empty() && room.hasFiles;
    ImGui::SetCursorPos(ImVec2(cardW - actionsW - 14, 12));
    ImGui::BeginGroup();
    ImGui::BeginDisabled(openHere || busy);
    if (Button(openHere ? HICON_CHECK "  Open"
               : willDownload ? HICON_DOWNLOAD "  Join"
                              : HICON_PLAY "  Join",
               Btn::Primary, ImVec2(actionsW, 0))) {
      if (!local.empty() && downloaded && room.hasFiles)
        StartSync(false, local, room.name, true, t); // fetch what changed, then open
      else if (!local.empty())
        OpenWorkspace(local, room.name, t);
      else if (room.hasFiles)
        DownloadIntoPickedFolder(room.name, t);
      else {
        pickForRoom = room.name;
        pickTarget = t;
      }
    }
    ImGui::EndDisabled();
    if (openHere)
      ImGui::SetItemTooltip("Already open in an editor started from this Hub");
    else if (!busy)
      ImGui::SetItemTooltip("%s", willDownload
                                      ? "Pick a folder: the project is downloaded straight into "
                                        "it (a new subfolder if it is not empty) and opened"
                                  : downloaded ? "Downloads what changed, then opens it"
                                  : local.empty() ? "Choose your copy of the project, then join"
                                                  : "Opens your copy and joins the workspace");
    ImGui::BeginDisabled(busy);
    if (!local.empty() && !downloaded) {
      // Servers that keep files: LAN, and the online ilmeee-cloud (R2).
      if (t.lan || t.fileUploads) {
        if (Button(HICON_UPLOAD "  Share files", Btn::Secondary, ImVec2(actionsW, 0)))
          StartSync(true, local, room.name, false, t);
        ImGui::SetItemTooltip("Send your copy's current files to this server, so people "
                              "who join get them (only changed files are sent). While the "
                              "editor is in the workspace, saves and imports sync by themselves.");
      }
    } else {
      if (Button(HICON_LINK "  Use my copy", Btn::Secondary, ImVec2(actionsW, 0))) {
        pickForRoom = room.name;
        pickTarget = t;
      }
      ImGui::SetItemTooltip("Link a project folder you already have instead of downloading");
    }
    ImGui::EndDisabled();
    ImGui::EndGroup();

    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopID();
    ImGui::Dummy(ImVec2(0, 2));
  }

  void DrawOnlinePane() {
    if (!onlineLoaded)
      LoadOnlineSettings();
    ImGui::BeginChild("##OnlineScroll", ImVec2(0, 0), false);
    ImGui::PushStyleColor(ImGuiCol_Text, Pal::Muted());
    ImGui::TextWrapped(
        "The scene is shared live. Project files (models, textures, audio, scripts) never go "
        "to the online server: everyone brings their own copy. On LAN they can be shared, and "
        "Join downloads them into a folder you pick.");
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled(HICON_USER);
    ImGui::SameLine(0, 8);
    ImGui::SetNextItemWidth(300);
    if (ImGui::InputTextWithHint("##name", "Your name", onlineName, sizeof onlineName))
      SaveOnlineSettings(); // the editor reads the same file when it joins
    ImGui::SetItemTooltip("Shown to the others in the workspace");
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Your name, shown to the others");
    DrawSyncProgress();
    ImGui::Spacing();

    if (ImGui::BeginTabBar("##wsTabs")) {
      if (ImGui::BeginTabItem(HICON_GLOBE "  Online server###online")) {
        DrawOnlineTab();
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem(HICON_LAN "  On this network (LAN)###lan")) {
        DrawLanTab();
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }
    ImGui::EndChild();
    DrawPickLocalCopyPopup();
  }

  void DrawOnlineTab() {
    Heading(HICON_SERVER, "Server");
    ImGui::SetNextItemWidth(420);
    bool changed = ImGui::InputTextWithHint("##server", "wss://...", onlineUrl, sizeof onlineUrl);
    ImGui::SetItemTooltip("Realtime server address");
    ImGui::SetNextItemWidth(420 - ImGui::GetFrameHeight() - 4);
    changed |= ImGui::InputTextWithHint("##token", HICON_KEY "  Token", onlineToken,
                                        sizeof onlineToken,
                                        showOnlineToken ? 0 : ImGuiInputTextFlags_Password);
    ImGui::SameLine(0, 4);
    if (IconButton(HICON_EYE, "showTok", showOnlineToken ? "Hide the token" : "Show the token",
                   Btn::Secondary, showOnlineToken))
      showOnlineToken = !showOnlineToken;
    if (changed)
      SaveOnlineSettings();

    const bool canFetch = onlineToken[0] != '\0' && onlineUrl[0] != '\0';
    ImGui::BeginDisabled(!canFetch || fetching);
    if (Button(fetching ? HICON_REFRESH "  Refreshing..." : HICON_REFRESH "  Refresh"))
      RefreshRooms();
    ImGui::EndDisabled();
    if (canFetch && !fetching && ImGui::GetTime() - lastFetch > 5.0)
      RefreshRooms(); // keep the list live while this page is open

    ilmeee::net::CollabRoomList list;
    bool valid;
    {
      std::lock_guard<std::mutex> lock(roomMutex);
      list = roomList;
      valid = roomListValid;
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (!canFetch)
      ImGui::TextDisabled(HICON_KEY "  Enter the server token to see the workspaces.");
    else if (valid && !list.ok)
      ImGui::TextColored(Pal::Error(), HICON_ERROR "  %s", list.error.c_str());
    else if (valid)
      ImGui::TextColored(Pal::Success(), HICON_CHECK "  Connected - %zu workspace(s)",
                         list.rooms.size());

    Heading(HICON_GLOBE, "Put a project online");
    DrawShareProject("online", OnlineTarget(), canFetch,
                     "Enter the online server token first");

    Heading(HICON_FOLDER, "Workspaces on the online server");
    if (valid && list.ok && list.rooms.empty())
      ImGui::TextDisabled("No workspaces yet. Put a project online above.");
    const WsTarget online = OnlineTarget();
    for (const auto &room : list.rooms)
      DrawRoomCard(room, online);
  }

  void DrawLanTab() {
    // ---- host ----
    Heading(HICON_SERVER, "Host a server on this computer",
            "Everyone on the same WiFi/LAN can join, without internet. Shared projects are "
            "served straight from their folders on this computer (no extra copy).");
    ImGui::SetNextItemWidth(300);
    ImGui::BeginDisabled(LanHosting());
    if (ImGui::InputTextWithHint("##lanpw", HICON_KEY "  LAN password (optional)", lanPassword,
                                 sizeof lanPassword, ImGuiInputTextFlags_Password))
      SaveOnlineSettings();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
      ImGui::SetTooltip("Empty = anyone on this network can join. Others type the same "
                        "password here to see and join its workspaces.");
    if (lanHost && !lanHost->alive) {
      // It stopped by itself: most likely the port is taken.
      lanHostError = "The LAN server stopped (exit " + std::to_string(lanHost->exitCode.load()) +
                     "). Is port " + std::to_string(ilmeee::net::kLanServerPort) +
                     " already used? See Logs.";
      StopLanServer();
    }
    if (!LanHosting()) {
      if (Button(HICON_SERVER "  Host on LAN", Btn::Primary, ImVec2(160, 0)))
        StartLanServer();
      if (!lanHostError.empty())
        StatusText(HICON_ERROR, Pal::Error(), lanHostError);
    } else {
      if (Button(HICON_STOP "  Stop hosting", Btn::Danger, ImVec2(160, 0)))
        StopLanServer();
      ImGui::SameLine();
      ImGui::AlignTextToFramePadding();
      std::string addrs;
      for (const auto &a : ilmeee::net::LocalLanAddresses())
        addrs += (addrs.empty() ? "" : ", ") + a + ":" +
                 std::to_string(ilmeee::net::kLanServerPort);
      ImGui::TextColored(Pal::Success(), HICON_CHECK "  Hosting at %s",
                         addrs.empty() ? "(no LAN address)" : addrs.c_str());
      std::string status;
      {
        std::lock_guard<std::mutex> lock(lanMutex);
        status = lanAnnounceStatus;
      }
      if (!status.empty())
        ImGui::TextDisabled("%s", status.c_str());
      ImGui::TextDisabled(HICON_INFO "  If others cannot find it: allow TCP %u and UDP %u in this "
                          "computer's firewall.",
                          (unsigned)ilmeee::net::kLanServerPort,
                          (unsigned)ilmeee::net::kLanDiscoveryPort);
    }

    Heading(HICON_LAN, "Share a project on this computer's LAN server");
    DrawShareProject("lan", OwnLanTarget(), LanHosting(), "Press 'Host on LAN' first");

    // ---- discovered ----
    Heading(HICON_SEARCH, "Workspaces on this network");
    ImGui::BeginDisabled(lanScanning);
    if (Button(lanScanning ? HICON_REFRESH "  Searching..." : HICON_REFRESH "  Search again"))
      ScanLan();
    ImGui::EndDisabled();
    if (!lanScanning && ImGui::GetTime() - lastLanScan > 10.0)
      ScanLan(); // keep it live while the tab is open

    std::vector<LanEntry> found;
    std::string rendezvousError;
    bool scanned;
    {
      std::lock_guard<std::mutex> lock(lanMutex);
      found = lanFound;
      rendezvousError = lanRendezvousError;
      scanned = lanScanned;
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (!scanned)
      ImGui::TextDisabled("Looking for servers on this network...");
    else
      ImGui::TextDisabled("%zu server(s) found", found.size());
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("Found by broadcast on this subnet%s. Only servers this computer can "
                        "actually reach are listed.",
                        onlineToken[0] ? " and through the online server (other subnets of "
                                         "the same WiFi)"
                                       : "");
    if (!onlineToken[0])
      ImGui::TextDisabled(HICON_INFO "  With an online server token set, hosts on another subnet of "
                          "this WiFi (e.g. 172.18.9.x vs 172.18.10.x) are found too.");
    else if (!rendezvousError.empty())
      ImGui::TextDisabled("Online lookup unavailable (%s): only this subnet is searched.",
                          rendezvousError.c_str());

    if (scanned && found.empty())
      ImGui::TextDisabled("No LAN server found. Someone has to press 'Host on LAN' (or the "
                          "network blocks device-to-device traffic: use the online server).");
    for (const auto &e : found) {
      const WsTarget t = LanTargetFor(e.server);
      ImGui::Spacing();
      ImGui::TextColored(Pal::Lan(), HICON_SERVER "  %s",
                         (e.server.name.empty() ? e.server.id : e.server.name).c_str());
      ImGui::SameLine();
      ImGui::TextDisabled("%s:%u%s%s", e.server.host.c_str(), (unsigned)e.server.port,
                          e.server.id == lanServerId ? "  (this computer)" : "",
                          e.server.viaRendezvous && !e.server.viaBroadcast
                              ? "  (other subnet, via online server)"
                              : "");
      if (!e.rooms.ok) {
        ImGui::TextColored(Pal::Error(), HICON_KEY "  %s",
                           e.rooms.status == 401
                               ? "Password protected: type its password in 'LAN password' above"
                               : e.rooms.error.c_str());
        continue;
      }
      if (e.rooms.rooms.empty())
        ImGui::TextDisabled("  No workspaces on it yet.");
      for (const auto &room : e.rooms.rooms)
        DrawRoomCard(room, t);
    }
  }

  // "Which folder is your copy of <workspace>?"
  void DrawPickLocalCopyPopup() {
    if (!pickForRoom.empty() && !ImGui::IsPopupOpen("Choose your copy"))
      ImGui::OpenPopup("Choose your copy");
    ImGui::SetNextWindowSize(ImVec2(520, 0));
    if (!ImGui::BeginPopupModal("Choose your copy", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
      return;
    ImGui::TextWrapped("Which folder on this computer is your copy of the project for "
                       "workspace '%s' (%s)? Its scene will be replaced by the workspace's.",
                       pickForRoom.c_str(), pickTarget.label.c_str());
    ImGui::Spacing();
    std::string chosen;
    for (const auto &p : projects)
      if (ImGui::Selectable((HICON_FOLDER "  " + p.name + "   " + p.path).c_str()))
        chosen = p.path;
    ImGui::Spacing();
    if (Button(HICON_FOLDER_OPEN "  Browse folder...", Btn::Primary)) {
      nfdchar_t *outPath = nullptr;
      if (NFD::PickFolder(outPath, nullptr) == NFD_OKAY && outPath) {
        chosen = outPath;
        NFD::FreePath(outPath);
      }
    }
    ImGui::SameLine();
    if (Button("Cancel")) {
      pickForRoom.clear();
      ImGui::CloseCurrentPopup();
    }
    if (!chosen.empty()) {
      OpenWorkspace(chosen, pickForRoom, pickTarget);
      pickForRoom.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

  // Centered empty state for pages that have no content yet.
  static void EmptyState(const char *icon, const char *title, const char *text) {
    ImGui::Dummy(ImVec2(0, 30));
    const float w = ImGui::GetContentRegionAvail().x;
    ImGui::SetWindowFontScale(2.2f);
    ImGui::SetCursorPosX(std::max(0.0f, (w - ImGui::CalcTextSize(icon).x) * 0.5f));
    ImGui::TextColored(Pal::Muted(), "%s", icon);
    ImGui::SetWindowFontScale(1.0f);
    ImGui::SetCursorPosX(std::max(0.0f, (w - ImGui::CalcTextSize(title).x) * 0.5f));
    ImGui::TextUnformatted(title);
    const float tw = std::min(w, 460.0f);
    ImGui::SetCursorPosX(std::max(0.0f, (w - tw) * 0.5f));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + tw);
    ImGui::TextDisabled("%s", text);
    ImGui::PopTextWrapPos();
  }

  void DrawTemplatesPlaceholder() {
    EmptyState(HICON_TEMPLATE, "Templates are coming",
               "Project templates (visual novel, sandbox) will land here. For now, "
               "New Project starts an empty 2D or 3D project.");
  }

  void DrawLearnPlaceholder() {
    EmptyState(HICON_BOOK, "Learn",
               "Docs and tutorials will be linked from here. The scripting API is in "
               "docs/ScriptingAPI.md, realtime collaboration in docs/RealtimeCollab.md.");
  }

  void DrawSettingsPane() {
    Heading(HICON_PLAY, "Editor");
    ImGui::TextDisabled("Binary");
    ImGui::SameLine(110);
    ImGui::TextUnformatted(ResolveEditorBinary().c_str());
    ImGui::TextDisabled("Hub config");
    ImGui::SameLine(110);
    ImGui::TextUnformatted(HubConfigPath().c_str());
    if (Button(HICON_REFRESH "  Reload project list"))
      projects = LoadRecentProjects();

    Heading(HICON_KEY, "MCP",
            "Used by projects with MCP on, applied the next time the editor is opened. An "
            "empty token makes the editor generate a new one every launch.");
    bool changed = false;
    ImGui::SetNextItemWidth(420 - ImGui::GetFrameHeight() - 4);
    changed |= ImGui::InputTextWithHint("##mcptoken", HICON_KEY "  Token", mcpTokenBuf,
                                        sizeof(mcpTokenBuf),
                                        showMcpToken ? 0 : ImGuiInputTextFlags_Password);
    ImGui::SameLine(0, 4);
    if (IconButton(HICON_EYE, "showMcp", showMcpToken ? "Hide the token" : "Show the token",
                   Btn::Secondary, showMcpToken))
      showMcpToken = !showMcpToken;
    if (Button(HICON_REFRESH "  Generate")) {
      std::snprintf(mcpTokenBuf, sizeof(mcpTokenBuf), "%s",
                    GenerateMcpToken().c_str());
      changed = true;
    }
    ImGui::SameLine();
    if (Button(HICON_COPY "  Copy") && mcpTokenBuf[0])
      ImGui::SetClipboardText(mcpTokenBuf);
    ImGui::SameLine();
    if (Button(HICON_TRASH "  Clear", Btn::Danger)) {
      mcpTokenBuf[0] = '\0';
      changed = true;
    }
    ImGui::SetNextItemWidth(420);
    changed |= ImGui::InputTextWithHint("##mcphost", HICON_GLOBE "  Public host (mcp.example.com)",
                                        mcpHostBuf, sizeof(mcpHostBuf));
    ImGui::SetItemTooltip("Tunnel / reverse-proxy hostname. Empty = local only.");
    if (changed) {
      mcpSettings.token = Trim(mcpTokenBuf);
      mcpSettings.publicHost = NormalizeHost(mcpHostBuf);
      SaveMcpSettings(mcpSettings);
    }
    if (!mcpSettings.publicHost.empty()) {
      ImGui::Spacing();
      if (mcpSettings.token.empty()) {
        StatusText(HICON_WARN, Pal::Warn(), "Set a token so the connector URL stays the same.");
      } else {
        ImGui::TextDisabled("Connector URL: https://%s/mcp/<token>",
                            mcpSettings.publicHost.c_str());
        if (Button(HICON_LINK "  Copy connector URL"))
          ImGui::SetClipboardText(ConnectorUrl(mcpSettings.token).c_str());
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(Pal::Warn(), HICON_WARN "  Anyone with this URL can edit your scene.");
      }
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Saved to %s", HubConfigPath().c_str());
  }

  std::string ConnectorUrl(const std::string &token) const {
    return "https://" + mcpSettings.publicHost + "/mcp/" + token;
  }

  static std::string Trim(const std::string &text) {
    const size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos)
      return {};
    return text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
  }

  // Accept a pasted URL ("https://host/...") and keep only the hostname.
  static std::string NormalizeHost(const std::string &text) {
    std::string host = Trim(text);
    if (const size_t scheme = host.find("://"); scheme != std::string::npos)
      host.erase(0, scheme + 3);
    host = host.substr(0, host.find('/'));
    std::transform(host.begin(), host.end(), host.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return host;
  }

  // ---------------- Project actions ----------------
  void OpenExistingProject() {
    nfdchar_t *outPath = nullptr;
    nfdresult_t r = NFD::PickFolder(outPath, nullptr);
    if (r != NFD_OKAY || !outPath)
      return;
    std::string chosen = outPath;
    NFD::FreePath(outPath);
    AddOrUpdateProject(chosen, "");
    LaunchAndTouch(IndexOf(chosen));
  }

  void AddOrUpdateProject(const std::string &absPath,
                          const std::string &nameHint) {
    fs::path p(absPath);
    std::error_code ec;
    if (!fs::is_directory(p, ec)) {
      std::cerr << "Hub: not a directory: " << absPath << "\n";
      return;
    }

    // Move to top if already present, otherwise insert.
    auto it = std::find_if(
        projects.begin(), projects.end(),
        [&](const ProjectEntry &e) { return fs::path(e.path) == p; });
    if (it != projects.end()) {
      ProjectEntry existing = *it;
      projects.erase(it);
      existing.lastOpened = TodayIsoDate();
      ReadProjectMetadata(existing);
      projects.insert(projects.begin(), existing);
      SaveRecentProjects(projects);
      return;
    }

    ProjectEntry e;
    e.path = absPath;
    e.name = nameHint.empty() ? p.filename().string() : nameHint;
    e.engineVersion = "0.1";
    e.lastOpened = TodayIsoDate();
    ReadProjectMetadata(e);
    if (e.name.empty())
      e.name = p.filename().string();
    WriteProjectMetadata(e);
    projects.insert(projects.begin(), e);
    SaveRecentProjects(projects);
  }

  size_t IndexOf(const std::string &absPath) {
    fs::path p(absPath);
    for (size_t i = 0; i < projects.size(); ++i)
      if (fs::path(projects[i].path) == p)
        return i;
    return 0;
  }

  void LaunchAndTouch(size_t index) {
    if (index >= projects.size())
      return;
    if (!LaunchEditor(projects[index].path, projects[index].mcpEnabled))
      return;
    projects[index].lastOpened = TodayIsoDate();
    WriteProjectMetadata(projects[index]);
    SaveRecentProjects(projects);
  }

  // ---------------- New-project dialog ----------------
  // One choice of the 2D / 3D picker. True when clicked.
  static bool ProjectTypeCard(const char *id, const char *icon, const char *title,
                              const char *text, bool selected, ImVec2 size) {
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b,
                      ImGui::GetColorU32(selected ? ImVec4(0.33f, 0.53f, 0.88f, 0.16f)
                                         : hovered ? Pal::NeutralHover()
                                                   : Pal::Neutral()),
                      8.0f);
    dl->AddRect(a, b, ImGui::GetColorU32(selected ? Pal::Accent() : Pal::CardBorder()),
                8.0f, 0, selected ? 2.0f : 1.0f);
    ImFont *font = ImGui::GetFont();
    const float fs = ImGui::GetFontSize();
    dl->AddText(font, fs * 1.6f, ImVec2(a.x + 14, a.y + 13),
                ImGui::GetColorU32(selected ? Pal::AccentText() : Pal::Muted()), icon);
    dl->AddText(font, fs * 1.15f, ImVec2(a.x + 14 + fs * 1.6f + 10, a.y + 16),
                ImGui::GetColorU32(ImGuiCol_Text), title);
    if (selected)
      dl->AddText(ImVec2(b.x - 14 - ImGui::CalcTextSize(HICON_CHECK).x, a.y + 16),
                  ImGui::GetColorU32(Pal::AccentText()), HICON_CHECK);
    dl->AddText(font, fs, ImVec2(a.x + 14, a.y + 46), ImGui::GetColorU32(Pal::Muted()), text,
                nullptr, size.x - 28);
    return clicked;
  }

  void DrawNewProjectDialog() {
    ImGui::OpenPopup("New Project");
    ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("New Project", &showNewProjectDialog,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
      ImGui::TextDisabled("Name");
      ImGui::SetNextItemWidth(-1);
      ImGui::InputTextWithHint("##npname", "My Awesome Game", newProjName,
                               IM_ARRAYSIZE(newProjName));
      ImGui::TextDisabled("Type");
      {
        const ImVec2 card((ImGui::GetContentRegionAvail().x - 10) * 0.5f, 100);
        if (ProjectTypeCard("##np2d", HICON_IMAGE, "2D",
                            "Sprites, flat camera. Visual novels, platformers, "
                            "puzzle games.",
                            newProj2D, card))
          newProj2D = true;
        ImGui::SameLine(0, 10);
        if (ProjectTypeCard("##np3d", HICON_BOX, "3D",
                            "Models, lights, perspective camera. Worlds you "
                            "walk around in.",
                            !newProj2D, card))
          newProj2D = false;
        ImGui::TextDisabled("Both can use sprites and models; you can change this later in "
                            "the editor.");
      }
      ImGui::TextDisabled("Location");
      const float browseW = ImGui::CalcTextSize(HICON_FOLDER_OPEN "  Browse").x + 24;
      ImGui::SetNextItemWidth(-browseW - 8);
      ImGui::InputText("##nploc", newProjLocation, IM_ARRAYSIZE(newProjLocation));
      ImGui::SameLine(0, 8);
      if (Button(HICON_FOLDER_OPEN "  Browse", Btn::Secondary, ImVec2(browseW, 0))) {
        nfdchar_t *outPath = nullptr;
        if (NFD::PickFolder(outPath, nullptr) == NFD_OKAY && outPath) {
          std::snprintf(newProjLocation, sizeof(newProjLocation), "%s",
                        outPath);
          NFD::FreePath(outPath);
        }
      }

      if (!newProjError.empty())
        StatusText(HICON_ERROR, Pal::Error(), newProjError);

      ImGui::Spacing();
      StatusText(HICON_INFO, Pal::Muted(),
                 newProjName[0] && newProjLocation[0]
                     ? "Creates " + (fs::path(newProjLocation) / newProjName).string() +
                           " with assets/, scenes/, config/ and .ilmeee/"
                     : std::string("Creates <Location>/<Name> with assets/, scenes/, config/ "
                                   "and .ilmeee/"));

      ImGui::Spacing();
      if (Button(HICON_PLUS "  Create", Btn::Primary, ImVec2(130, 0))) {
        std::string name = newProjName;
        std::string loc = newProjLocation;
        if (name.empty() || loc.empty()) {
          newProjError = "Name and Location are required.";
        } else {
          fs::path full = fs::path(loc) / name;
          std::error_code ec;
          fs::create_directories(full, ec);
          if (ec) {
            newProjError = "Failed to create directory: " + ec.message();
          } else {
            for (const char *sub :
                 {"assets", "assets/textures", "assets/audio", "assets/models",
                  "assets/scripts", "scenes", "config", ".ilmeee"}) {
              fs::create_directories(full / sub, ec);
            }
            // A folder that already is a project keeps its own type.
            if (!fs::exists(ilmeee::ProjectMetaPath(full), ec))
              ilmeee::WriteProjectIs2D(full, newProj2D);
            AddOrUpdateProject(full.string(), name);
            showNewProjectDialog = false;
            ImGui::CloseCurrentPopup();
            LaunchAndTouch(IndexOf(full.string()));
          }
        }
      }
      ImGui::SameLine();
      if (Button("Cancel", Btn::Secondary, ImVec2(100, 0))) {
        showNewProjectDialog = false;
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndPopup();
    }
  }
};

// ---------------------------------------------------------------------------
// Crash report window (`IlmeeeHub --crash-report <file>`), started by the crash
// handler of the editor or of the Hub itself.
// ---------------------------------------------------------------------------

class CrashReportView {
public:
  explicit CrashReportView(const std::string &path) : path(path) {
    // Resolving symbols of a debug build takes seconds: not on the UI thread.
    loader = std::thread([this] {
      ok = ilmeee::crash::Load(this->path, report);
      ready = true;
    });
  }
  ~CrashReportView() {
    if (loader.joinable())
      loader.join();
  }

  // False once the user closed the window.
  bool Render() {
    using H = IlmeeeHub;
    bool open = true;
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24, 20));
    ImGui::Begin("##CrashReport", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();

    const bool loaded = ready;
    const std::string app = loaded && ok ? report.app : std::string("Ilmeee Engine");
    ImGui::PushStyleColor(ImGuiCol_Text, H::Pal::Error());
    ImGui::SetWindowFontScale(1.35f);
    ImGui::TextUnformatted((std::string(LC_TRIANGLE_ALERT "  ") + app +
                            " stopped because of an error").c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();

    const float footer = ImGui::GetFrameHeightWithSpacing() * 2 + 4;
    if (!loaded) {
      ImGui::TextDisabled(LC_HISTORY "  Reading the crash report...");
      ImGui::Dummy(ImVec2(0, ImGui::GetContentRegionAvail().y - footer));
    } else if (!ok) {
      H::StatusText(HICON_WARN, H::Pal::Warn(), "The report could not be read: " + path);
      ImGui::Dummy(ImVec2(0, ImGui::GetContentRegionAvail().y - footer));
    } else {
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextUnformatted(report.reason.c_str());
      ImGui::PopTextWrapPos();
      ImGui::TextDisabled("%s (%s)  -  %s", report.version.c_str(), report.commit.c_str(),
                          report.system.c_str());
      H::Heading(LC_PENCIL, "What were you doing? (optional)");
      ImGui::InputTextMultiline("##notes", notes, sizeof notes,
                                ImVec2(-1, ImGui::GetTextLineHeight() * 3.5f));
      H::Heading(LC_BUG, "Stack trace");
      ImGui::PushStyleColor(ImGuiCol_ChildBg, H::Pal::Card());
      ImGui::BeginChild("##stack", ImVec2(0, ImGui::GetContentRegionAvail().y - footer),
                        ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
      if (report.stack.empty())
        ImGui::TextDisabled("(none)");
      for (size_t i = 0; i < report.stack.size(); ++i) {
        ImGui::TextDisabled("%2zu", i);
        ImGui::SameLine();
        ImGui::TextUnformatted(report.stack[i].c_str());
      }
      ImGui::EndChild();
      ImGui::PopStyleColor();
    }

    if (message.empty())
      ImGui::TextDisabled(LC_INFO "  Nothing is sent automatically: you review and submit the "
                                  "issue on GitHub. The log stays in the report file.");
    else
      H::StatusText(failed ? HICON_ERROR : HICON_CHECK,
                    failed ? H::Pal::Error() : H::Pal::Success(), message);

    ImGui::BeginDisabled(!loaded || !ok);
    if (H::Button(LC_EXTERNAL_LINK "  Report on GitHub", H::Btn::Primary)) {
      std::string error;
      failed = !ilmeee::crash::OpenInBrowser(ilmeee::crash::CrashIssueUrl(report, notes), error);
      message = failed ? error : "Opened in your browser. Press Submit there to send it.";
    }
    ImGui::SameLine();
    if (H::Button(LC_COPY "  Copy")) {
      ImGui::SetClipboardText((ilmeee::crash::IssueTitle(report) + "\n\n" +
                               ilmeee::crash::IssueBody(report, notes)).c_str());
      failed = false;
      message = "Copied to the clipboard.";
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (H::Button(LC_FOLDER_OPEN "  Open report folder")) {
      const std::string url = "file://" + std::string(ilmeee::crash::ReportsDir()[0] == '/' ? "" : "/") +
                              fs::path(ilmeee::crash::ReportsDir()).generic_string();
      failed = !SDL_OpenURL(url.c_str());
      message = failed ? SDL_GetError() : "Report file: " + fs::path(path).filename().string();
    }
    ImGui::SameLine();
    if (H::Button(LC_X "  Close", H::Btn::Ghost) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
      open = false;
    ImGui::End();
    return open;
  }

private:
  std::string path;
  ilmeee::crash::Report report; // written by the loader until `ready`
  std::atomic<bool> ready{false};
  bool ok = false;
  std::thread loader;
  char notes[1024] = {};
  std::string message;
  bool failed = false;
};

// ---------------------------------------------------------------------------
// SDL bootstrap
// ---------------------------------------------------------------------------

class HubApplication {
public:
  // `crashReport`: only show that report instead of the Hub.
  bool Initialize(const std::string &crashReport = "") {
    if (crashReport.empty())
      hub = std::make_unique<IlmeeeHub>();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
      std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
      return false;
    }

#ifdef __APPLE__
    // macOS only hands out a 3.2+ core context when it is forward-compatible
    // (its GL stops at 4.1, so 3.3 core is fine).
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS,
                        SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
#endif
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    if (!crashReport.empty())
      window = SDL_CreateWindow("Ilmeee crash report", 820, 600,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL);
    else
      window = SDL_CreateWindow("Ilmeee Hub", std::getenv("ILMEEE_HUB_SCREENSHOT") ? 1360 : 1100,
                              std::getenv("ILMEEE_HUB_SCREENSHOT")
                                  ? std::max(600, std::atoi(std::getenv("ILMEEE_HUB_SHOT_H")
                                                                ? std::getenv("ILMEEE_HUB_SHOT_H")
                                                                : "800"))
                                  : 680,
                              SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL);
    if (!window) {
      std::cerr << "SDL_CreateWindow failed: " << SDL_GetError() << "\n";
      return false;
    }
    glContext = SDL_GL_CreateContext(window);
    if (!glContext) {
      std::cerr << "SDL_GL_CreateContext failed: " << SDL_GetError() << "\n";
      return false;
    }
    SDL_GL_MakeCurrent(window, glContext);
    SDL_GL_SetSwapInterval(1);

    if (!gladLoadGLLoader((GLADloadproc)SDL_GL_GetProcAddress)) {
      std::cerr << "Failed to initialize GLAD\n";
      return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    static std::string imguiHubPath =
        (ilmeee::IlmeeeDir() / "imgui_hub.ini").string();
    io.IniFilename = imguiHubPath.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // Load MiSansLatin as base font, merge zh-cn.ttf for CJK support
    const std::string latinFontPath = "assets/fonts/MiSansLatin-Regular.ttf";
    const std::string cjkFontPath = "assets/fonts/zh-cn.ttf";
    if (fs::exists(latinFontPath)) {
      ImFontConfig fontCfg;
      fontCfg.MergeMode = false;
      io.Fonts->AddFontFromFileTTF(latinFontPath.c_str(), 14.0f, &fontCfg);
      if (fs::exists(cjkFontPath)) {
        fontCfg.MergeMode = true;
        fontCfg.GlyphOffset.y = 1.0f;
        io.Fonts->AddFontFromFileTTF(
            cjkFontPath.c_str(), 14.0f, &fontCfg,
            io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
      }
    } else if (fs::exists(cjkFontPath)) {
      io.Fonts->AddFontFromFileTTF(cjkFontPath.c_str(), 14.0f);
    }
    if (io.Fonts->Fonts.empty())
      io.Fonts->AddFontDefault();
    // SVG icons (assets/icons/svg) as glyphs of the base font: HICON_* in labels.
    if (hub::BakeHubIcons(io.Fonts, io.Fonts->Fonts[0], 14.0f) == 0)
      std::cerr << "Hub: no icons baked (assets/icons/svg not found)\n";

    ImGui_ImplSDL3_InitForOpenGL(window, glContext);
    ImGui_ImplOpenGL3_Init("#version 330");

    IlmeeeHub::SetupTheme();
    SetWindowIcon();
    if (!crashReport.empty())
      crash = std::make_unique<CrashReportView>(crashReport);
    return true;
  }

  void Run() {
    // ILMEEE_HUB_SCREENSHOT=<file.ppm>: render a few frames, save the
    // framebuffer and quit (UI review without driving the desktop; pair with
    // SDL_VIDEO_DRIVER=offscreen).
    const char *shot = std::getenv("ILMEEE_HUB_SCREENSHOT");
    if (shot && *shot && hub) {
      const char *page = std::getenv("ILMEEE_HUB_PAGE");
      hub->ShowPageForScreenshot(page ? page : "");
    }
    const Uint64 start = SDL_GetTicks();
    while (running) {
      HandleEvents();
      Render();
      // Wait for background fetches (workspace list) to land first.
      if (shot && *shot && SDL_GetTicks() - start > 4000) {
        SaveScreenshot(shot);
        running = false;
      }
    }
  }

  void SaveScreenshot(const char *path) {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    std::vector<unsigned char> px((size_t)w * (size_t)h * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_FRONT);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px.data());
    std::ofstream f(path, std::ios::binary);
    f << "P6\n" << w << " " << h << "\n255\n";
    for (int y = h - 1; y >= 0; --y) // GL rows are bottom-up
      f.write(reinterpret_cast<const char *>(px.data() + (size_t)y * (size_t)w * 3),
              (std::streamsize)w * 3);
    std::cerr << "Hub: screenshot " << w << "x" << h << " -> " << path << "\n";
  }

  ~HubApplication() {
    if (ImGui::GetCurrentContext()) { // false when Initialize() failed early
      ImGui_ImplOpenGL3_Shutdown();
      ImGui_ImplSDL3_Shutdown();
      ImGui::DestroyContext();
    }
    if (glContext)
      SDL_GL_DestroyContext(glContext);
    if (window)
      SDL_DestroyWindow(window);
    SDL_Quit();
  }

private:
  SDL_Window *window = nullptr;
  SDL_GLContext glContext = nullptr;
  std::unique_ptr<IlmeeeHub> hub;         // one of the two
  std::unique_ptr<CrashReportView> crash;
  bool running = true;

  void SetWindowIcon() {
    SDL_Surface *icon = SDL_LoadBMP("assets/icons/app_icon.bmp");
    if (icon) {
      SDL_SetWindowIcon(window, icon);
      SDL_DestroySurface(icon);
    }
  }

  void HandleEvents() {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      ImGui_ImplSDL3_ProcessEvent(&ev);
      if (ev.type == SDL_EVENT_QUIT)
        running = false;
    }
  }

  void Render() {
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    if (crash)
      running = crash->Render() && running;
    else
      hub->Render();

    ImGui::Render();
    int w, h;
    SDL_GetWindowSize(window, &w, &h);
    glViewport(0, 0, w, h);
    glClearColor(0.07f, 0.07f, 0.09f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    SDL_GL_SwapWindow(window);
  }
};

int main(int argc, char *argv[]) {
  // Fonts and icons load from assets/ relative to the working directory.
  ilmeee::EnterEngineDataDir();
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--debug") == 0) {
      g_DebugMode = true;
    }
  }
  // Started by a crash handler (ours or the editor's): only show the report.
  // No handler is installed here, so a crash cannot loop.
  if (argc == 3 && std::strcmp(argv[1], ilmeee::crash::kReportFlag) == 0) {
    {
      HubApplication reporter;
      if (reporter.Initialize(argv[2])) {
        reporter.Run();
        return 0;
      }
    }
    return ilmeee::crash::ShowMessageBox(argv[2]); // no OpenGL
  }
  ilmeee::crash::Install("IlmeeeHub");

  HubApplication app;
  if (!app.Initialize()) {
    std::cerr << "IlmeeeHub failed to initialize.\n";
    ilmeee::crash::ReportFatal("Startup failed: the Hub window could not be created");
    return 1;
  }
  app.Run();
  return 0;
}
