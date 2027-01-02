#include "../../../../include/core_engine/net/AcpClient.hpp"

#include <acp/client.hpp>
#include <acp/connection.hpp>
#include <acp/transport.hpp>
#include <acp/types.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <tuple>
#include <unordered_set>

#ifndef _WIN32
#include <pwd.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace ilmeee::net {

namespace {

constexpr size_t kMaxStderrLines = 400;
constexpr size_t kMaxMessages = 200;

#ifdef _WIN32
constexpr char kPathListSep = ';';
#else
constexpr char kPathListSep = ':';
#endif

std::string GetEnvString(const char *name) {
  const char *val = std::getenv(name);
  return (val && *val) ? std::string(val) : std::string{};
}

std::string TrimWhitespace(std::string s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a])))
    ++a;
  size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
    --b;
  return s.substr(a, b - a);
}

bool HasPathSeparator(const std::string &s) {
  return s.find('/') != std::string::npos || s.find('\\') != std::string::npos;
}

bool IsPathEnvKey(const std::string &key) {
#ifdef _WIN32
  if (key.size() != 4)
    return false;
  return std::toupper(static_cast<unsigned char>(key[0])) == 'P' &&
         std::toupper(static_cast<unsigned char>(key[1])) == 'A' &&
         std::toupper(static_cast<unsigned char>(key[2])) == 'T' &&
         std::toupper(static_cast<unsigned char>(key[3])) == 'H';
#else
  return key == "PATH";
#endif
}

bool IsExecutableFile(const fs::path &p) {
  std::error_code ec;
  if (!fs::is_regular_file(p, ec))
    return false;
#ifdef _WIN32
  return true;
#else
  return ::access(p.c_str(), X_OK) == 0;
#endif
}

std::string NormalizeDirKey(const fs::path &dir) {
  std::string s = dir.lexically_normal().string();
  while (s.size() > 1 && (s.back() == '/' || s.back() == '\\'))
    s.pop_back();
#ifdef _WIN32
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
  return s;
}

void AppendUniqueDir(std::vector<std::string> &dirs,
                     std::unordered_set<std::string> &seen,
                     const fs::path &dir, bool requireExisting = true) {
  if (dir.empty())
    return;
  if (requireExisting) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
      return;
  }
  const std::string key = NormalizeDirKey(dir);
  if (key.empty() || !seen.insert(key).second)
    return;
  dirs.push_back(dir.lexically_normal().string());
}

void AppendPathEntries(std::vector<std::string> &dirs,
                       std::unordered_set<std::string> &seen,
                       const std::string &pathStr, bool requireExisting) {
  if (pathStr.empty())
    return;
  size_t start = 0;
  while (start <= pathStr.size()) {
    size_t end = pathStr.find(kPathListSep, start);
    if (end == std::string::npos)
      end = pathStr.size();
    const std::string entry = pathStr.substr(start, end - start);
    if (!entry.empty())
      AppendUniqueDir(dirs, seen, fs::path(entry), requireExisting);
    if (end == pathStr.size())
      break;
    start = end + 1;
  }
}

std::optional<std::tuple<int, int, int>>
ParseSemverTuple(const std::string &raw) {
  size_t i = 0;
  if (i < raw.size() && (raw[i] == 'v' || raw[i] == 'V'))
    ++i;
  if (i >= raw.size() || !std::isdigit(static_cast<unsigned char>(raw[i])))
    return std::nullopt;

  auto parsePart = [&](int &out) -> bool {
    if (i >= raw.size() || !std::isdigit(static_cast<unsigned char>(raw[i])))
      return false;
    long long val = 0;
    while (i < raw.size() && std::isdigit(static_cast<unsigned char>(raw[i]))) {
      val = std::min<long long>(val * 10 + (raw[i] - '0'), 1000000000LL);
      ++i;
    }
    out = static_cast<int>(val);
    return true;
  };

  int major = 0, minor = 0, patch = 0;
  if (!parsePart(major))
    return std::nullopt;
  if (i < raw.size() && raw[i] == '.') {
    ++i;
    parsePart(minor);
  }
  if (i < raw.size() && raw[i] == '.') {
    ++i;
    parsePart(patch);
  }
  return std::make_tuple(major, minor, patch);
}

std::string GetHomeDir() {
#ifdef _WIN32
  if (std::string up = GetEnvString("USERPROFILE"); !up.empty())
    return up;
  const std::string drive = GetEnvString("HOMEDRIVE");
  const std::string hpath = GetEnvString("HOMEPATH");
  if (!drive.empty() && !hpath.empty())
    return drive + hpath;
  return {};
#else
  if (std::string home = GetEnvString("HOME"); !home.empty())
    return home;
  if (struct passwd *pw = ::getpwuid(::getuid()); pw && pw->pw_dir && *pw->pw_dir)
    return pw->pw_dir;
  return {};
#endif
}

#ifndef _WIN32
void AppendNvmDirs(std::vector<std::string> &dirs,
                   std::unordered_set<std::string> &seen,
                   const fs::path &nvmRoot) {
  std::error_code ec;
  const fs::path versionsDir = nvmRoot / "versions" / "node";
  if (!fs::is_directory(versionsDir, ec))
    return;

  struct VersionEntry {
    std::string name;
    std::tuple<int, int, int> ver;
    bool hasVer = false;
    fs::path binDir;
  };
  std::vector<VersionEntry> versions;
  for (const auto &it : fs::directory_iterator(versionsDir, ec)) {
    if (ec)
      break;
    const fs::path binDir = it.path() / "bin";
    if (!fs::is_directory(binDir, ec))
      continue;
    VersionEntry entry;
    entry.name = it.path().filename().string();
    if (auto parsed = ParseSemverTuple(entry.name)) {
      entry.ver = *parsed;
      entry.hasVer = true;
    }
    entry.binDir = binDir;
    versions.push_back(std::move(entry));
  }
  if (versions.empty())
    return;

  std::sort(versions.begin(), versions.end(),
            [](const VersionEntry &a, const VersionEntry &b) {
              if (a.hasVer != b.hasVer)
                return a.hasVer;
              if (a.hasVer && a.ver != b.ver)
                return a.ver > b.ver;
              return a.name > b.name;
            });

  // Respect nvm's default alias when it points to a concrete version/prefix.
  std::ifstream aliasIn(nvmRoot / "alias" / "default");
  if (aliasIn) {
    std::string aliasLine;
    if (std::getline(aliasIn, aliasLine)) {
      aliasLine = TrimWhitespace(aliasLine);
      if (!aliasLine.empty()) {
        const std::string aliasWithV =
            (aliasLine[0] == 'v' || aliasLine[0] == 'V') ? aliasLine
                                                         : ("v" + aliasLine);
        for (const auto &v : versions) {
          if (v.name == aliasLine || v.name == aliasWithV ||
              v.name.rfind(aliasWithV + ".", 0) == 0) {
            AppendUniqueDir(dirs, seen, v.binDir, true);
            break;
          }
        }
      }
    }
  }

  for (const auto &v : versions)
    AppendUniqueDir(dirs, seen, v.binDir, true);
}

void AppendFnmDirs(std::vector<std::string> &dirs,
                   std::unordered_set<std::string> &seen,
                   const fs::path &fnmRoot) {
  std::error_code ec;
  if (!fs::is_directory(fnmRoot, ec))
    return;
  AppendUniqueDir(dirs, seen, fnmRoot / "aliases" / "default" / "bin", true);
  AppendUniqueDir(dirs, seen, fnmRoot / "current" / "bin", true);

  const fs::path versionsDir = fnmRoot / "node-versions";
  if (!fs::is_directory(versionsDir, ec))
    return;

  struct VersionEntry {
    std::string name;
    std::tuple<int, int, int> ver;
    bool hasVer = false;
    fs::path binDir;
  };
  std::vector<VersionEntry> versions;
  for (const auto &it : fs::directory_iterator(versionsDir, ec)) {
    if (ec)
      break;
    const fs::path binDir = it.path() / "installation" / "bin";
    if (!fs::is_directory(binDir, ec))
      continue;
    VersionEntry entry;
    entry.name = it.path().filename().string();
    if (auto parsed = ParseSemverTuple(entry.name)) {
      entry.ver = *parsed;
      entry.hasVer = true;
    }
    entry.binDir = binDir;
    versions.push_back(std::move(entry));
  }
  std::sort(versions.begin(), versions.end(),
            [](const VersionEntry &a, const VersionEntry &b) {
              if (a.hasVer != b.hasVer)
                return a.hasVer;
              if (a.hasVer && a.ver != b.ver)
                return a.ver > b.ver;
              return a.name > b.name;
            });
  for (const auto &v : versions)
    AppendUniqueDir(dirs, seen, v.binDir, true);
}
#endif

#ifdef __APPLE__
void AppendLinesFromPathFile(std::vector<std::string> &dirs,
                             std::unordered_set<std::string> &seen,
                             const fs::path &filePath) {
  std::ifstream in(filePath);
  if (!in)
    return;
  std::string line;
  while (std::getline(in, line)) {
    line = TrimWhitespace(line);
    if (line.empty() || line[0] == '#')
      continue;
    AppendUniqueDir(dirs, seen, fs::path(line), true);
  }
}

void AppendHomebrewNodeOptDirs(std::vector<std::string> &dirs,
                               std::unordered_set<std::string> &seen,
                               const fs::path &prefix) {
  std::error_code ec;
  const fs::path optDir = prefix / "opt";
  if (!fs::is_directory(optDir, ec))
    return;
  AppendUniqueDir(dirs, seen, optDir / "node" / "bin", true);

  struct NodeOptEntry {
    std::string name;
    std::tuple<int, int, int> ver;
    bool hasVer = false;
    fs::path binDir;
  };
  std::vector<NodeOptEntry> kegs;
  for (const auto &it : fs::directory_iterator(optDir, ec)) {
    if (ec)
      break;
    const std::string name = it.path().filename().string();
    if (name.rfind("node@", 0) != 0)
      continue;
    const fs::path binDir = it.path() / "bin";
    if (!fs::is_directory(binDir, ec))
      continue;
    NodeOptEntry entry;
    entry.name = name;
    if (auto parsed = ParseSemverTuple(name.substr(5))) {
      entry.ver = *parsed;
      entry.hasVer = true;
    }
    entry.binDir = binDir;
    kegs.push_back(std::move(entry));
  }
  std::sort(kegs.begin(), kegs.end(),
            [](const NodeOptEntry &a, const NodeOptEntry &b) {
              if (a.hasVer != b.hasVer)
                return a.hasVer;
              if (a.hasVer && a.ver != b.ver)
                return a.ver > b.ver;
              return a.name > b.name;
            });
  for (const auto &k : kegs)
    AppendUniqueDir(dirs, seen, k.binDir, true);
}
#endif

std::vector<std::string> CollectToolSearchDirs() {
  std::vector<std::string> dirs;
  std::unordered_set<std::string> seen;

  // 1. Always search the caller's inherited PATH first.
  AppendPathEntries(dirs, seen, GetEnvString("PATH"), false);

  const std::string homeStr = GetHomeDir();
  const fs::path home = homeStr.empty() ? fs::path{} : fs::path(homeStr);

#ifdef _WIN32
  if (std::string bunInstall = GetEnvString("BUN_INSTALL"); !bunInstall.empty())
    AppendUniqueDir(dirs, seen, fs::path(bunInstall) / "bin", true);
  if (!home.empty()) {
    AppendUniqueDir(dirs, seen, home / ".bun" / "bin", true);
    AppendUniqueDir(dirs, seen, home / ".local" / "bin", true);
    AppendUniqueDir(dirs, seen, home / ".volta" / "bin", true);
  }
  if (std::string appData = GetEnvString("APPDATA"); !appData.empty())
    AppendUniqueDir(dirs, seen, fs::path(appData) / "npm", true);
  if (std::string localAppData = GetEnvString("LOCALAPPDATA");
      !localAppData.empty()) {
    AppendUniqueDir(dirs, seen, fs::path(localAppData) / "Volta" / "bin", true);
    AppendUniqueDir(dirs, seen, fs::path(localAppData) / "pnpm", true);
  }
  if (std::string pnpmHome = GetEnvString("PNPM_HOME"); !pnpmHome.empty())
    AppendUniqueDir(dirs, seen, fs::path(pnpmHome), true);
  if (std::string nvmSym = GetEnvString("NVM_SYMLINK"); !nvmSym.empty())
    AppendUniqueDir(dirs, seen, fs::path(nvmSym), true);
  if (std::string pf = GetEnvString("ProgramFiles"); !pf.empty())
    AppendUniqueDir(dirs, seen, fs::path(pf) / "nodejs", true);
  if (std::string pf86 = GetEnvString("ProgramFiles(x86)"); !pf86.empty())
    AppendUniqueDir(dirs, seen, fs::path(pf86) / "nodejs", true);
#else
  // 2. User-level runtimes, version managers, and global CLI directories.
  if (!home.empty()) {
    AppendUniqueDir(dirs, seen, home / ".local" / "bin", true);
    AppendUniqueDir(dirs, seen, home / ".opencode" / "bin", true);
    AppendUniqueDir(dirs, seen, home / ".antigravity" / "antigravity" / "bin",
                    true);
  }

  if (std::string voltaHome = GetEnvString("VOLTA_HOME"); !voltaHome.empty())
    AppendUniqueDir(dirs, seen, fs::path(voltaHome) / "bin", true);
  if (!home.empty())
    AppendUniqueDir(dirs, seen, home / ".volta" / "bin", true);

  if (std::string fnmDir = GetEnvString("FNM_DIR"); !fnmDir.empty())
    AppendFnmDirs(dirs, seen, fs::path(fnmDir));
  if (!home.empty()) {
#ifdef __APPLE__
    AppendFnmDirs(dirs, seen, home / "Library" / "Application Support" / "fnm");
#endif
    AppendFnmDirs(dirs, seen, home / ".local" / "share" / "fnm");
    AppendFnmDirs(dirs, seen, home / ".fnm");
    AppendUniqueDir(dirs, seen, home / ".local" / "share" / "mise" / "shims",
                    true);
    AppendUniqueDir(dirs, seen, home / ".asdf" / "shims", true);
  }

  if (std::string nvmDir = GetEnvString("NVM_DIR"); !nvmDir.empty())
    AppendNvmDirs(dirs, seen, fs::path(nvmDir));
  if (!home.empty())
    AppendNvmDirs(dirs, seen, home / ".nvm");

  if (std::string bunInstall = GetEnvString("BUN_INSTALL"); !bunInstall.empty())
    AppendUniqueDir(dirs, seen, fs::path(bunInstall) / "bin", true);
  if (!home.empty())
    AppendUniqueDir(dirs, seen, home / ".bun" / "bin", true);

  if (std::string pnpmHome = GetEnvString("PNPM_HOME"); !pnpmHome.empty())
    AppendUniqueDir(dirs, seen, fs::path(pnpmHome), true);
  if (!home.empty()) {
#ifdef __APPLE__
    AppendUniqueDir(dirs, seen, home / "Library" / "pnpm", true);
#endif
    AppendUniqueDir(dirs, seen, home / ".local" / "share" / "pnpm", true);
    AppendUniqueDir(dirs, seen, home / ".pnpm", true);
    AppendUniqueDir(dirs, seen, home / ".npm-global" / "bin", true);
    AppendUniqueDir(dirs, seen, home / ".npm" / "bin", true);
    AppendUniqueDir(dirs, seen, home / ".npm-packages" / "bin", true);
    AppendUniqueDir(dirs, seen, home / ".yarn" / "bin", true);
    AppendUniqueDir(dirs, seen,
                    home / ".config" / "yarn" / "global" / "node_modules" /
                        ".bin",
                    true);
  }

  if (std::string nPrefix = GetEnvString("N_PREFIX"); !nPrefix.empty())
    AppendUniqueDir(dirs, seen, fs::path(nPrefix) / "bin", true);
  if (!home.empty()) {
    AppendUniqueDir(dirs, seen, home / "n" / "bin", true);
    AppendUniqueDir(dirs, seen, home / ".nix-profile" / "bin", true);
  }
  if (std::string user = GetEnvString("USER"); !user.empty())
    AppendUniqueDir(dirs, seen, fs::path("/etc/profiles/per-user") / user / "bin",
                    true);

  // 3. System / package-manager locations (crucial for macOS .app bundles
  // launched from Finder/Dock where launchd sets PATH=/usr/bin:/bin:...).
#ifdef __APPLE__
  AppendUniqueDir(dirs, seen, "/opt/homebrew/bin", true);
  AppendUniqueDir(dirs, seen, "/opt/homebrew/sbin", true);
  AppendUniqueDir(dirs, seen, "/usr/local/bin", true);
  AppendUniqueDir(dirs, seen, "/usr/local/sbin", true);
  AppendHomebrewNodeOptDirs(dirs, seen, "/opt/homebrew");
  AppendHomebrewNodeOptDirs(dirs, seen, "/usr/local");
  AppendUniqueDir(dirs, seen, "/opt/local/bin", true);
  AppendUniqueDir(dirs, seen, "/opt/local/sbin", true);
  AppendLinesFromPathFile(dirs, seen, "/etc/paths");
  {
    std::error_code ec;
    const fs::path pathsD("/etc/paths.d");
    if (fs::is_directory(pathsD, ec)) {
      std::vector<fs::path> entries;
      for (const auto &it : fs::directory_iterator(pathsD, ec)) {
        if (ec)
          break;
        if (fs::is_regular_file(it.path(), ec))
          entries.push_back(it.path());
      }
      std::sort(entries.begin(), entries.end());
      for (const auto &entry : entries)
        AppendLinesFromPathFile(dirs, seen, entry);
    }
  }
#endif
  AppendUniqueDir(dirs, seen, "/nix/var/nix/profiles/default/bin", true);
  AppendUniqueDir(dirs, seen, "/run/current-system/sw/bin", true);
  AppendUniqueDir(dirs, seen, "/usr/local/bin", true);
  AppendUniqueDir(dirs, seen, "/usr/bin", true);
  AppendUniqueDir(dirs, seen, "/bin", true);
  AppendUniqueDir(dirs, seen, "/usr/sbin", true);
  AppendUniqueDir(dirs, seen, "/sbin", true);
#endif

  return dirs;
}

std::optional<std::string>
FindBinaryInDirs(const std::string &name,
                 const std::vector<std::string> &dirs) {
  if (name.empty())
    return std::nullopt;

#ifdef _WIN32
  auto hasWinExecExt = [](const std::string &s) {
    const std::string ext = fs::path(s).extension().string();
    std::string lower = ext;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower == ".exe" || lower == ".cmd" || lower == ".bat" ||
           lower == ".com";
  };
  const std::vector<std::string> exts =
      hasWinExecExt(name) ? std::vector<std::string>{""}
                          : std::vector<std::string>{".exe", ".cmd", ".bat"};
#else
  const std::vector<std::string> exts = {""};
#endif

  if (HasPathSeparator(name)) {
    for (const auto &ext : exts) {
      fs::path candidate(name + ext);
      if (IsExecutableFile(candidate))
        return candidate.lexically_normal().string();
    }
    return std::nullopt;
  }

  for (const auto &dir : dirs) {
    if (dir.empty())
      continue;
    for (const auto &ext : exts) {
      fs::path candidate = fs::path(dir) / (name + ext);
      if (IsExecutableFile(candidate))
        return candidate.lexically_normal().string();
    }
  }
  return std::nullopt;
}

std::string JoinArgsSuffix(const std::vector<std::string> &args) {
  std::string out;
  for (const auto &a : args) {
    out.push_back(' ');
    out += a;
  }
  return out;
}

void AugmentSpecPathEnv(AcpLaunchSpec &spec,
                        const std::vector<std::string> &priorityDirs,
                        const std::vector<std::string> &searchDirs) {
  // Respect any explicit PATH override provided by the user in extraEnv.
  for (const auto &[k, v] : spec.env) {
    if (IsPathEnvKey(k))
      return;
  }

  const std::string inheritedPath = GetEnvString("PATH");
  std::vector<std::string> merged;
  std::unordered_set<std::string> seen;

  AppendPathEntries(merged, seen, inheritedPath, false);
  for (const auto &dir : priorityDirs)
    AppendUniqueDir(merged, seen, fs::path(dir), false);
  for (const auto &dir : searchDirs)
    AppendUniqueDir(merged, seen, fs::path(dir), false);

  if (merged.empty())
    return;

  std::string joined;
  for (size_t i = 0; i < merged.size(); ++i) {
    if (i > 0)
      joined.push_back(kPathListSep);
    joined += merged[i];
  }

  if (joined != inheritedPath)
    spec.env.emplace_back("PATH", std::move(joined));
}

void ResolveJsPackageProvider(const std::string &nativeBin,
                              const std::vector<std::string> &nativeArgs,
                              const std::string &packageName,
                              const std::vector<std::string> &packageArgs,
                              const std::vector<std::string> &searchDirs,
                              AcpLaunchSpec &spec,
                              std::vector<std::string> &priorityDirs) {
  // 1. Prefer a directly installed native/global CLI binary when present.
  if (auto nativePath = FindBinaryInDirs(nativeBin, searchDirs)) {
    spec.argv.push_back(*nativePath);
    spec.argv.insert(spec.argv.end(), nativeArgs.begin(), nativeArgs.end());
    spec.description = *nativePath + JoinArgsSuffix(nativeArgs);
    const std::string parentDir = fs::path(*nativePath).parent_path().string();
    if (!parentDir.empty())
      priorityDirs.push_back(parentDir);
    return;
  }

  // 2. Try Node.js (`npx` + `node`). Require `node` alongside or in searchDirs
  // so a broken/orphan `npx` shim falls through cleanly to Bun.
  if (auto npxPath = FindBinaryInDirs("npx", searchDirs)) {
    const std::string npxDir = fs::path(*npxPath).parent_path().string();
    std::optional<std::string> nodePath;
    if (!npxDir.empty())
      nodePath = FindBinaryInDirs("node", {npxDir});
    if (!nodePath)
      nodePath = FindBinaryInDirs("node", searchDirs);

    if (nodePath) {
      spec.argv = {*npxPath, "-y", packageName};
      spec.argv.insert(spec.argv.end(), packageArgs.begin(), packageArgs.end());
      spec.description =
          *npxPath + " -y " + packageName + JoinArgsSuffix(packageArgs);
      if (!npxDir.empty())
        priorityDirs.push_back(npxDir);
      const std::string nodeDir = fs::path(*nodePath).parent_path().string();
      if (!nodeDir.empty())
        priorityDirs.push_back(nodeDir);
      return;
    }
  }

  // 3. Fallback to Bun (`bunx --bun` or `bun x --bun`). `--bun` overrides
  // `#!/usr/bin/env node` shebangs so packages run even without Node.js.
  if (auto bunxPath = FindBinaryInDirs("bunx", searchDirs)) {
    spec.argv = {*bunxPath, "--bun", packageName};
    spec.argv.insert(spec.argv.end(), packageArgs.begin(), packageArgs.end());
    spec.description =
        *bunxPath + " --bun " + packageName + JoinArgsSuffix(packageArgs);
    const std::string bunDir = fs::path(*bunxPath).parent_path().string();
    if (!bunDir.empty())
      priorityDirs.push_back(bunDir);
    return;
  }

  if (auto bunPath = FindBinaryInDirs("bun", searchDirs)) {
    spec.argv = {*bunPath, "x", "--bun", packageName};
    spec.argv.insert(spec.argv.end(), packageArgs.begin(), packageArgs.end());
    spec.description =
        *bunPath + " x --bun " + packageName + JoinArgsSuffix(packageArgs);
    const std::string bunDir = fs::path(*bunPath).parent_path().string();
    if (!bunDir.empty())
      priorityDirs.push_back(bunDir);
    return;
  }

  // 4. Nothing found: keep a deterministic fallback argv for diagnostics.
  spec.argv = {"npx", "-y", packageName};
  spec.argv.insert(spec.argv.end(), packageArgs.begin(), packageArgs.end());
  spec.description = "npx -y " + packageName + JoinArgsSuffix(packageArgs) +
                     " (neither npx/node nor bunx/bun found)";
}

bool IsSafeReadOnlyTool(const acp::ToolCall &tc) {
  const std::string &kind = tc.kind;
  if (kind == "read" || kind == "search" || kind == "fetch" || kind == "think")
    return true;
  // Engine MCP tools that are strictly read-only inspection / viewport vision.
  // Claude Code & Codex often emit MCP tool calls with kind="other" or empty.
  std::string lower = tc.title;
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  static constexpr const char *kSafeEngineTools[] = {
      "get_scene",         "get_object",       "get_selection",
      "get_compile_status","get_editor_log",   "get_game_log",
      "get_device_stats",  "get_scene_environment",
      "get_scene_fog",     "get_audio_mixer",  "list_settings",
      "get_scripting_api", "get_script",       "get_skeleton",
      "get_character_state",
      "get_animation",     "list_assets",      "list_prefabs",
      "list_components",   "list_scripts",     "list_scenes",
      "list_cinematics",   "get_cinematic",
      "list_environment_catalog", "list_character_catalog",
      "list_prop_types",   "get_prop",
      "get_collider_display",
      "spectate_world",    "preview_animation","sample_animation",
  };
  for (const char *tool : kSafeEngineTools) {
    if (lower.find(tool) != std::string::npos)
      return true;
  }
  return false;
}

std::string PickAllowOption(const std::vector<acp::PermissionOption> &options) {
  for (const auto &o : options) {
    if (o.kind == "allow_once")
      return o.optionId;
  }
  for (const auto &o : options) {
    if (o.kind == "allow_always")
      return o.optionId;
  }
  return options.empty() ? std::string{} : options.front().optionId;
}

AcpToolCallState ConvertToolCall(const acp::ToolCall &tc) {
  AcpToolCallState s;
  s.id = tc.id;
  s.title = tc.title;
  s.kind = tc.kind;
  s.status = tc.status;
  s.outputPreview = tc.contentText();
  if (s.outputPreview.empty() && !tc.rawOutput.is_null() &&
      !tc.rawOutput.empty()) {
    s.outputPreview = tc.rawOutput.dump(2);
  }
  if (s.outputPreview.size() > 1200) {
    s.outputPreview.resize(1200);
    s.outputPreview += "...";
  }
  return s;
}

std::vector<AcpModeInfo> ConvertModes(const std::vector<acp::SessionMode> &in) {
  std::vector<AcpModeInfo> out;
  out.reserve(in.size());
  for (const auto &m : in) {
    out.push_back({m.id, m.name.empty() ? m.id : m.name, m.description});
  }
  return out;
}

std::vector<AcpConfigOptionInfo>
ConvertConfigOptions(const std::vector<acp::ConfigOption> &in) {
  std::vector<AcpConfigOptionInfo> out;
  out.reserve(in.size());
  for (const auto &c : in) {
    AcpConfigOptionInfo info;
    info.id = c.id;
    info.name = c.name.empty() ? c.id : c.name;
    info.description = c.description;
    info.category = c.category;
    info.type = c.type;
    info.currentValue = c.currentValue;
    for (const auto &opt : c.options) {
      info.options.push_back(
          {opt.value, opt.name.empty() ? opt.value : opt.name, opt.description});
    }
    out.push_back(std::move(info));
  }
  return out;
}

std::vector<AcpSlashCommandInfo>
ConvertCommands(const std::vector<acp::AvailableCommand> &in) {
  std::vector<AcpSlashCommandInfo> out;
  out.reserve(in.size());
  for (const auto &cmd : in) {
    out.push_back({cmd.name, cmd.description, cmd.inputHint});
  }
  return out;
}

std::vector<AcpRemoteSessionInfo>
ConvertSessions(const std::vector<acp::SessionInfo> &in) {
  std::vector<AcpRemoteSessionInfo> out;
  out.reserve(in.size());
  for (const auto &s : in) {
    out.push_back({s.sessionId, s.title, s.cwd, s.updatedAt});
  }
  return out;
}

std::string MakeSessionTitleSnippet(const std::string &prompt) {
  std::string out;
  out.reserve(64);
  bool prevSpace = false;
  for (char c : prompt) {
    if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
      if (!out.empty() && !prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
    } else {
      out.push_back(c);
      prevSpace = false;
    }
    if (out.size() >= 56) {
      out += "...";
      break;
    }
  }
  while (!out.empty() && out.back() == ' ')
    out.pop_back();
  return out;
}

} // namespace

const char *AcpProviderId(AcpProvider provider) {
  switch (provider) {
  case AcpProvider::ClaudeCode:
    return "claude-code";
  case AcpProvider::Antigravity:
    return "antigravity";
  case AcpProvider::Codex:
    return "codex";
  case AcpProvider::OpenCode:
    return "opencode";
  }
  return "claude-code";
}

const char *AcpProviderDisplayName(AcpProvider provider) {
  switch (provider) {
  case AcpProvider::ClaudeCode:
    return "Claude Code";
  case AcpProvider::Antigravity:
    return "Antigravity";
  case AcpProvider::Codex:
    return "Codex";
  case AcpProvider::OpenCode:
    return "OpenCode";
  }
  return "Claude Code";
}

std::optional<AcpProvider> AcpProviderFromId(const std::string &id) {
  if (id == "claude-code")
    return AcpProvider::ClaudeCode;
  if (id == "antigravity")
    return AcpProvider::Antigravity;
  if (id == "codex")
    return AcpProvider::Codex;
  if (id == "opencode")
    return AcpProvider::OpenCode;
  return std::nullopt;
}

std::vector<std::string> SplitCommandLine(const std::string &commandLine) {
  std::vector<std::string> out;
  std::string cur;
  bool inSingle = false;
  bool inDouble = false;
  bool hasToken = false;

  for (size_t i = 0; i < commandLine.size(); ++i) {
    const char c = commandLine[i];
    if (inSingle) {
      if (c == '\'') {
        inSingle = false;
      } else {
        cur.push_back(c);
      }
      continue;
    }
    if (inDouble) {
      if (c == '"') {
        inDouble = false;
      } else if (c == '\\' && i + 1 < commandLine.size() &&
                 (commandLine[i + 1] == '"' || commandLine[i + 1] == '\\')) {
        cur.push_back(commandLine[++i]);
      } else {
        cur.push_back(c);
      }
      continue;
    }
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (hasToken) {
        out.push_back(std::move(cur));
        cur.clear();
        hasToken = false;
      }
      continue;
    }
    if (c == '\'') {
      inSingle = true;
      hasToken = true;
    } else if (c == '"') {
      inDouble = true;
      hasToken = true;
    } else if (c == '\\' && i + 1 < commandLine.size()) {
      cur.push_back(commandLine[++i]);
      hasToken = true;
    } else {
      cur.push_back(c);
      hasToken = true;
    }
  }
  if (hasToken)
    out.push_back(std::move(cur));
  return out;
}

AcpLaunchSpec
ResolveAcpProviderLaunchInDirs(AcpProvider provider,
                               const AcpProviderConfig &config,
                               const std::vector<std::string> &searchDirs) {
  AcpLaunchSpec spec;
  spec.env = config.extraEnv;
  std::vector<std::string> priorityDirs;

  if (provider == AcpProvider::ClaudeCode) {
    // Prevent Claude Code from refusing to start if the Editor itself was
    // launched from inside a Claude Code session.
    spec.dropEnv.push_back("CLAUDECODE");
  }

  if (!config.customCommand.empty()) {
    spec.argv = SplitCommandLine(config.customCommand);
    spec.description = "Custom: " + config.customCommand;
    if (!spec.argv.empty()) {
      if (!HasPathSeparator(spec.argv[0])) {
        if (auto resolved = FindBinaryInDirs(spec.argv[0], searchDirs)) {
          spec.argv[0] = *resolved;
          const std::string binDir = fs::path(*resolved).parent_path().string();
          if (!binDir.empty())
            priorityDirs.push_back(binDir);
        }
      } else if (IsExecutableFile(fs::path(spec.argv[0]))) {
        const std::string binDir = fs::path(spec.argv[0]).parent_path().string();
        if (!binDir.empty())
          priorityDirs.push_back(binDir);
      }
    }
    AugmentSpecPathEnv(spec, priorityDirs, searchDirs);
    return spec;
  }

  switch (provider) {
  case AcpProvider::ClaudeCode:
    ResolveJsPackageProvider("claude-agent-acp", {},
                             "@agentclientprotocol/claude-agent-acp", {},
                             searchDirs, spec, priorityDirs);
    break;
  case AcpProvider::Antigravity: {
    std::vector<std::string> args = {"acp"};
    if (config.yoloMode)
      args.push_back("--dangerously-skip-permissions");
    if (auto agyPath = FindBinaryInDirs("agy", searchDirs)) {
      spec.argv.push_back(*agyPath);
      spec.argv.insert(spec.argv.end(), args.begin(), args.end());
      spec.description = *agyPath + JoinArgsSuffix(args);
      const std::string agyDir = fs::path(*agyPath).parent_path().string();
      if (!agyDir.empty())
        priorityDirs.push_back(agyDir);
    } else {
      spec.argv.push_back("agy");
      spec.argv.insert(spec.argv.end(), args.begin(), args.end());
      spec.description = "agy" + JoinArgsSuffix(args);
    }
    break;
  }
  case AcpProvider::Codex:
    ResolveJsPackageProvider("codex-acp", {}, "@agentclientprotocol/codex-acp",
                             {}, searchDirs, spec, priorityDirs);
    break;
  case AcpProvider::OpenCode:
    ResolveJsPackageProvider("opencode", {"acp"}, "opencode-ai", {"acp"},
                             searchDirs, spec, priorityDirs);
    break;
  }

  AugmentSpecPathEnv(spec, priorityDirs, searchDirs);
  return spec;
}

AcpLaunchSpec ResolveAcpProviderLaunch(AcpProvider provider,
                                       const AcpProviderConfig &config) {
  return ResolveAcpProviderLaunchInDirs(provider, config,
                                        CollectToolSearchDirs());
}

bool AcpClient::ResolveSandboxedPath(const std::string &projectRoot,
                                     const std::string &requestedPath,
                                     std::string &resolvedAbsPath,
                                     std::string &relativePath,
                                     std::string &error) {
  if (projectRoot.empty()) {
    error = "No active project root for sandboxed file access";
    return false;
  }
  if (requestedPath.empty()) {
    error = "Empty file path";
    return false;
  }

  std::error_code ec;
  fs::path rootCanon = fs::weakly_canonical(fs::path(projectRoot), ec);
  if (ec || rootCanon.empty()) {
    error = "Invalid project root: " + projectRoot;
    return false;
  }

  fs::path raw(requestedPath);
  fs::path combined = raw.is_absolute() ? raw : (rootCanon / raw);
  fs::path targetCanon = fs::weakly_canonical(combined, ec);
  if (ec || targetCanon.empty()) {
    error = "Could not resolve path: " + requestedPath;
    return false;
  }

  // Ensure every path component of rootCanon is a prefix of targetCanon.
  auto rootIt = rootCanon.begin();
  auto targetIt = targetCanon.begin();
  for (; rootIt != rootCanon.end(); ++rootIt, ++targetIt) {
    if (targetIt == targetCanon.end() || *rootIt != *targetIt) {
      error = "Access denied: path escapes project directory (" + requestedPath +
              ")";
      return false;
    }
  }

  resolvedAbsPath = targetCanon.string();
  fs::path rel = fs::relative(targetCanon, rootCanon, ec);
  relativePath = ec ? targetCanon.filename().string() : rel.generic_string();
  return true;
}

struct AcpClient::Impl final : public acp::Client {
  explicit Impl(std::atomic<bool> &autoApproveFlag,
                std::atomic<bool> &autoApproveAllFlag)
      : autoApprove(autoApproveFlag), autoApproveAll(autoApproveAllFlag) {}

  ~Impl() override { shutdown(); }

  std::atomic<bool> &autoApprove;
  std::atomic<bool> &autoApproveAll;
  mutable std::mutex mutex;
  AcpSessionSnapshot snapshot;
  AcpConnectOptions options;
  std::unique_ptr<acp::ClientConnection> conn;
  std::thread workerThread;
  std::thread promptThread;
  std::atomic<uint64_t> generation{0};
  std::deque<std::string> writtenFilesQueue;

  void joinWorkers() {
    if (promptThread.joinable())
      promptThread.join();
    if (workerThread.joinable())
      workerThread.join();
  }

  void shutdown() {
    generation.fetch_add(1);
    std::unique_ptr<acp::ClientConnection> toStop;
    {
      std::lock_guard lock(mutex);
      toStop = std::move(conn);
      snapshot.state = AcpState::Disconnected;
      snapshot.sessionId.clear();
      snapshot.sessionTitle.clear();
      snapshot.mcpAttached = false;
      snapshot.canListSessions = false;
      snapshot.canLoadSession = false;
      snapshot.canResumeSession = false;
      snapshot.canDeleteSession = false;
      snapshot.currentModeId.clear();
      snapshot.availableModes.clear();
      snapshot.configOptions.clear();
      snapshot.availableCommands.clear();
      snapshot.remoteSessions.clear();
      snapshot.contextUsed = 0;
      snapshot.contextSize = 0;
      snapshot.pendingPermissions.clear();
    }
    if (toStop)
      toStop->stop();
    joinWorkers();
  }

  void pushSystemLocked(const std::string &text,
                        AcpMessageEntry::Role role =
                            AcpMessageEntry::Role::System) {
    if (snapshot.messages.size() >= kMaxMessages)
      snapshot.messages.erase(snapshot.messages.begin());
    AcpMessageEntry entry;
    entry.role = role;
    entry.text = text;
    snapshot.messages.push_back(std::move(entry));
  }

  AcpMessageEntry &ensureAssistantEntryLocked() {
    if (snapshot.messages.empty() ||
        snapshot.messages.back().role != AcpMessageEntry::Role::Assistant) {
      if (snapshot.messages.size() >= kMaxMessages)
        snapshot.messages.erase(snapshot.messages.begin());
      AcpMessageEntry entry;
      entry.role = AcpMessageEntry::Role::Assistant;
      snapshot.messages.push_back(std::move(entry));
    }
    return snapshot.messages.back();
  }

  AcpMessageEntry &ensureUserEntryLocked() {
    if (snapshot.messages.empty() ||
        snapshot.messages.back().role != AcpMessageEntry::Role::User) {
      if (snapshot.messages.size() >= kMaxMessages)
        snapshot.messages.erase(snapshot.messages.begin());
      AcpMessageEntry entry;
      entry.role = AcpMessageEntry::Role::User;
      snapshot.messages.push_back(std::move(entry));
    }
    return snapshot.messages.back();
  }

  void requestListSessionsAsync(acp::ClientConnection *rawConn,
                                const std::string &cwd, uint64_t gen) {
    if (!rawConn)
      return;
    acp::ListSessionsRequest req;
    req.cwd = cwd;
    rawConn->listSessions(req, [this, gen](acp::Response resp) {
      if (generation.load() != gen || !resp.ok())
        return;
      const auto parsed = acp::ListSessionsResponse::fromJson(resp.result);
      std::lock_guard lock(mutex);
      if (generation.load() != gen)
        return;
      snapshot.remoteSessions = ConvertSessions(parsed.sessions);
    });
  }

  acp::json buildMcpServersJsonLocked() const {
    acp::json arr = acp::json::array();
    if (options.attachMcp && !options.mcpEndpoint.url.empty()) {
      acp::McpServerHttp srv;
      srv.name = options.mcpEndpoint.name.empty() ? "ilmeee-engine"
                                                  : options.mcpEndpoint.name;
      srv.url = options.mcpEndpoint.url;
      srv.type = "http";
      if (!options.mcpEndpoint.token.empty()) {
        srv.headers.emplace_back("Authorization",
                                 "Bearer " + options.mcpEndpoint.token);
      }
      arr.push_back(srv.toJson());
    }
    return arr;
  }

  void runHandshake(uint64_t gen, std::unique_ptr<acp::ClientConnection> c) {
    acp::ClientConnection *rawConn = c.get();
    {
      std::lock_guard lock(mutex);
      if (generation.load() != gen) {
        c->stop();
        return;
      }
      conn = std::move(c);
    }

    // 1. initialize
    acp::InitializeRequest initReq;
    initReq.protocolVersion = acp::kProtocolVersion;
    initReq.clientInfo.name = "ilmeee-editor";
    initReq.clientInfo.title = "Ilmeee Editor";
    initReq.clientInfo.version = "1.0.0";
    {
      std::lock_guard lock(mutex);
      initReq.clientCapabilities.readTextFile = options.enableFsTools;
      initReq.clientCapabilities.writeTextFile = options.enableFsTools;
    }

    acp::Response initResp = rawConn->initialize(initReq).get();
    if (generation.load() != gen)
      return;

    if (!initResp.ok()) {
      std::lock_guard lock(mutex);
      snapshot.state = AcpState::Error;
      snapshot.lastError = "initialize failed: " + initResp.error->describe();
      pushSystemLocked(snapshot.lastError, AcpMessageEntry::Role::Error);
      return;
    }

    const auto initRes = acp::InitializeResponse::fromJson(initResp.result);
    std::string cwd;
    acp::json mcpServers;
    bool wantedMcp = false;
    {
      std::lock_guard lock(mutex);
      snapshot.agentName = !initRes.agentInfo.title.empty()
                               ? initRes.agentInfo.title
                               : (!initRes.agentInfo.name.empty()
                                      ? initRes.agentInfo.name
                                      : AcpProviderDisplayName(options.provider));
      snapshot.agentVersion = initRes.agentInfo.version;
      snapshot.agentAdvertisedMcpHttp = initRes.agentCapabilities.mcpHttp;
      snapshot.canListSessions = initRes.agentCapabilities.sessionList;
      snapshot.canLoadSession = initRes.agentCapabilities.loadSession;
      snapshot.canResumeSession = initRes.agentCapabilities.sessionResume;
      snapshot.canDeleteSession = initRes.agentCapabilities.sessionDelete;
      cwd = options.projectRoot.empty() ? fs::current_path().string()
                                        : options.projectRoot;
      mcpServers = buildMcpServersJsonLocked();
      wantedMcp = !mcpServers.empty();
    }

    // 2. newSession (with auto-attached Engine MCP server, with graceful
    // fallback if an agent rejects HTTP MCP servers).
    bool mcpAttached = false;
    acp::NewSessionRequest sessReq;
    sessReq.cwd = cwd;
    sessReq.mcpServers = mcpServers;

    acp::Response sessResp = rawConn->newSession(sessReq).get();
    if (generation.load() != gen)
      return;

    if (!sessResp.ok() && wantedMcp) {
      // Retry without mcpServers so the user can still chat even if an adapter
      // doesn't support HTTP MCP servers yet.
      acp::NewSessionRequest fallbackReq;
      fallbackReq.cwd = cwd;
      fallbackReq.mcpServers = acp::json::array();
      acp::Response fallbackResp = rawConn->newSession(fallbackReq).get();
      if (generation.load() != gen)
        return;
      if (fallbackResp.ok()) {
        std::lock_guard lock(mutex);
        pushSystemLocked(
            "Connected without HTTP MCP bridge (agent rejected mcpServers: " +
                sessResp.error->describe() +
                "). Sandboxed file tools remain active.",
            AcpMessageEntry::Role::System);
        sessResp = std::move(fallbackResp);
      }
    } else if (sessResp.ok() && wantedMcp) {
      mcpAttached = true;
    }

    if (!sessResp.ok()) {
      std::lock_guard lock(mutex);
      snapshot.state = AcpState::Error;
      snapshot.lastError = "session/new failed: " + sessResp.error->describe();
      pushSystemLocked(snapshot.lastError, AcpMessageEntry::Role::Error);
      return;
    }

    const auto sessRes = acp::NewSessionResponse::fromJson(sessResp.result);
    {
      std::lock_guard lock(mutex);
      if (generation.load() != gen)
        return;
      snapshot.sessionId = sessRes.sessionId;
      snapshot.mcpAttached = mcpAttached;
      snapshot.currentModeId = sessRes.modes.currentModeId;
      snapshot.availableModes = ConvertModes(sessRes.modes.availableModes);
      snapshot.configOptions = ConvertConfigOptions(sessRes.configOptions);
      snapshot.contextUsed = 0;
      snapshot.contextSize = 0;
      snapshot.state = AcpState::Ready;
      snapshot.lastError.clear();
      std::string banner = "Connected to " + snapshot.agentName;
      if (!snapshot.agentVersion.empty())
        banner += " v" + snapshot.agentVersion;
      if (mcpAttached)
        banner += " (Ilmeee Engine MCP tools attached)";
      pushSystemLocked(banner, AcpMessageEntry::Role::System);
    }
    if (initRes.agentCapabilities.sessionList) {
      requestListSessionsAsync(rawConn, cwd, gen);
    }
  }

  // ---- acp::Client overrides (invoked on reader/request threads) -----------

  void sessionUpdate(const acp::SessionNotification &notification) override {
    std::lock_guard lock(mutex);
    const auto &u = notification.update;
    switch (u.kind) {
    case acp::SessionUpdate::Kind::UserMessageChunk: {
      if (!u.text.empty()) {
        auto &entry = ensureUserEntryLocked();
        entry.text += u.text;
        if (snapshot.sessionTitle.empty())
          snapshot.sessionTitle = MakeSessionTitleSnippet(entry.text);
      }
      break;
    }
    case acp::SessionUpdate::Kind::AgentMessageChunk: {
      if (!u.text.empty()) {
        auto &entry = ensureAssistantEntryLocked();
        entry.text += u.text;
      }
      break;
    }
    case acp::SessionUpdate::Kind::AgentThoughtChunk: {
      if (!u.text.empty()) {
        auto &entry = ensureAssistantEntryLocked();
        entry.thought += u.text;
      }
      break;
    }
    case acp::SessionUpdate::Kind::ToolCall: {
      auto &entry = ensureAssistantEntryLocked();
      AcpToolCallState tc = ConvertToolCall(u.toolCall);
      auto it = std::find_if(entry.toolCalls.begin(), entry.toolCalls.end(),
                             [&](const AcpToolCallState &t) {
                               return !tc.id.empty() && t.id == tc.id;
                             });
      if (it != entry.toolCalls.end()) {
        *it = std::move(tc);
      } else {
        entry.toolCalls.push_back(std::move(tc));
      }
      break;
    }
    case acp::SessionUpdate::Kind::ToolCallUpdate: {
      auto &entry = ensureAssistantEntryLocked();
      AcpToolCallState upd = ConvertToolCall(u.toolCall);
      auto it = std::find_if(entry.toolCalls.begin(), entry.toolCalls.end(),
                             [&](const AcpToolCallState &t) {
                               return !upd.id.empty() && t.id == upd.id;
                             });
      if (it == entry.toolCalls.end()) {
        entry.toolCalls.push_back(std::move(upd));
      } else {
        if (!upd.title.empty())
          it->title = upd.title;
        if (!upd.kind.empty())
          it->kind = upd.kind;
        if (!upd.status.empty())
          it->status = upd.status;
        if (!upd.outputPreview.empty())
          it->outputPreview = upd.outputPreview;
      }
      break;
    }
    case acp::SessionUpdate::Kind::Plan: {
      snapshot.plan.clear();
      for (const auto &p : u.plan) {
        snapshot.plan.push_back({p.content, p.priority, p.status});
      }
      break;
    }
    case acp::SessionUpdate::Kind::CurrentModeUpdate: {
      if (!u.modeId.empty())
        snapshot.currentModeId = u.modeId;
      break;
    }
    case acp::SessionUpdate::Kind::ConfigOptionsUpdate: {
      snapshot.configOptions = ConvertConfigOptions(u.configOptions);
      break;
    }
    case acp::SessionUpdate::Kind::AvailableCommandsUpdate: {
      snapshot.availableCommands = ConvertCommands(u.commands);
      break;
    }
    case acp::SessionUpdate::Kind::UsageUpdate: {
      if (u.used >= 0)
        snapshot.contextUsed = u.used;
      if (u.size >= 0)
        snapshot.contextSize = u.size;
      break;
    }
    case acp::SessionUpdate::Kind::SessionInfoUpdate: {
      if (!u.title.empty()) {
        snapshot.sessionTitle = u.title;
        for (auto &s : snapshot.remoteSessions) {
          if (s.sessionId == snapshot.sessionId) {
            s.title = u.title;
            if (!u.updatedAt.empty())
              s.updatedAt = u.updatedAt;
            break;
          }
        }
      }
      break;
    }
    default:
      break;
    }
  }

  void requestPermission(const acp::PermissionRequest &request) override {
    if (autoApproveAll.load() ||
        (autoApprove.load() && IsSafeReadOnlyTool(request.toolCall))) {
      const std::string chosen = PickAllowOption(request.options);
      acp::ClientConnection *c = nullptr;
      {
        std::lock_guard lock(mutex);
        c = conn.get();
      }
      if (c) {
        c->respondPermission(request.rpcId, chosen);
        return;
      }
    }

    std::lock_guard lock(mutex);
    AcpPendingPermission p;
    p.rpcId = request.rpcId;
    p.sessionId = request.sessionId;
    p.toolCall = ConvertToolCall(request.toolCall);
    for (const auto &opt : request.options) {
      p.options.push_back({opt.optionId, opt.name, opt.kind});
    }
    snapshot.pendingPermissions.push_back(std::move(p));
  }

  acp::ReadTextFileResponse
  readTextFile(const acp::ReadTextFileRequest &req) override {
    std::string projectRoot;
    bool enabled = false;
    {
      std::lock_guard lock(mutex);
      projectRoot = options.projectRoot;
      enabled = options.enableFsTools;
    }
    if (!enabled)
      throw notSupported("fs/read_text_file");

    std::string absPath, relPath, err;
    if (!AcpClient::ResolveSandboxedPath(projectRoot, req.path, absPath,
                                         relPath, err)) {
      throw acp::RpcError{acp::ErrorCode::InvalidParams, err, {}};
    }

    std::ifstream in(absPath, std::ios::binary);
    if (!in) {
      throw acp::RpcError{acp::ErrorCode::ResourceNotFound,
                          "File not found: " + relPath,
                          {}};
    }

    acp::ReadTextFileResponse res;
    if (!req.line.has_value() && !req.limit.has_value()) {
      std::ostringstream ss;
      ss << in.rdbuf();
      res.content = ss.str();
      return res;
    }

    const int startLine = std::max(1, req.line.value_or(1));
    const int maxLines =
        req.limit.has_value() ? std::max(0, *req.limit) : -1;
    std::string lineStr;
    std::ostringstream out;
    int lineNo = 0;
    int emitted = 0;
    while (std::getline(in, lineStr)) {
      ++lineNo;
      if (lineNo < startLine)
        continue;
      if (maxLines >= 0 && emitted >= maxLines)
        break;
      if (emitted > 0)
        out << '\n';
      out << lineStr;
      ++emitted;
    }
    res.content = out.str();
    return res;
  }

  acp::WriteTextFileResponse
  writeTextFile(const acp::WriteTextFileRequest &req) override {
    std::string projectRoot;
    bool enabled = false;
    {
      std::lock_guard lock(mutex);
      projectRoot = options.projectRoot;
      enabled = options.enableFsTools;
    }
    if (!enabled)
      throw notSupported("fs/write_text_file");

    std::string absPath, relPath, err;
    if (!AcpClient::ResolveSandboxedPath(projectRoot, req.path, absPath,
                                         relPath, err)) {
      throw acp::RpcError{acp::ErrorCode::InvalidParams, err, {}};
    }

    std::error_code ec;
    fs::path p(absPath);
    if (p.has_parent_path())
      fs::create_directories(p.parent_path(), ec);

    std::ofstream out(absPath, std::ios::binary | std::ios::trunc);
    if (!out) {
      throw acp::RpcError{acp::ErrorCode::InternalError,
                          "Could not write file: " + relPath,
                          {}};
    }
    out.write(req.content.data(), static_cast<std::streamsize>(req.content.size()));
    if (!out) {
      throw acp::RpcError{acp::ErrorCode::InternalError,
                          "I/O error writing file: " + relPath,
                          {}};
    }

    {
      std::lock_guard lock(mutex);
      writtenFilesQueue.push_back(relPath);
    }
    return {};
  }

  void agentStderr(const std::string &line) override {
    std::lock_guard lock(mutex);
    if (snapshot.stderrLines.size() >= kMaxStderrLines)
      snapshot.stderrLines.erase(snapshot.stderrLines.begin());
    snapshot.stderrLines.push_back(line);
  }

  void agentExited() override {
    std::lock_guard lock(mutex);
    if (snapshot.state != AcpState::Disconnected) {
      snapshot.state = AcpState::Disconnected;
      snapshot.pendingPermissions.clear();
      pushSystemLocked("Agent process exited.", AcpMessageEntry::Role::System);
    }
  }
};

AcpClient::AcpClient()
    : impl_(std::make_unique<Impl>(autoApproveSafeTools_,
                                   autoApproveAllTools_)) {}

AcpClient::~AcpClient() { Disconnect(); }

bool AcpClient::Connect(const AcpConnectOptions &options, std::string &error) {
  Disconnect();
  autoApproveSafeTools_.store(options.autoApproveSafeTools);
  autoApproveAllTools_.store(options.autoApproveAllTools);

  const AcpLaunchSpec spec =
      ResolveAcpProviderLaunch(options.provider, options.providerConfig);
  if (spec.argv.empty()) {
    error = "Empty command for ACP provider";
    return false;
  }

  acp::SpawnOptions spawnOpts;
  spawnOpts.cwd = options.projectRoot.empty() ? fs::current_path().string()
                                              : options.projectRoot;
  spawnOpts.env = spec.env;
  spawnOpts.dropEnv = spec.dropEnv;
  spawnOpts.newProcessGroup = true;

  auto [connection, spawnErr] =
      acp::ClientConnection::spawn(*impl_, spec.argv, spawnOpts);
  if (!connection) {
    error = "Failed to spawn " + spec.description + ": " + spawnErr;
    if (options.providerConfig.customCommand.empty() &&
        !HasPathSeparator(spec.argv[0])) {
      if (options.provider == AcpProvider::Antigravity) {
        error += " (install Antigravity CLI 'agy' or set a Custom command in "
                 "Provider & Engine Tools Settings)";
      } else {
        error += " (install Node.js or Bun, or set a Custom command in "
                 "Provider & Engine Tools Settings)";
      }
    }
    std::lock_guard lock(impl_->mutex);
    impl_->snapshot.provider = options.provider;
    impl_->snapshot.state = AcpState::Error;
    impl_->snapshot.lastError = error;
    impl_->pushSystemLocked(error, AcpMessageEntry::Role::Error);
    return false;
  }

  const uint64_t gen = impl_->generation.fetch_add(1) + 1;
  {
    std::lock_guard lock(impl_->mutex);
    impl_->options = options;
    impl_->snapshot.provider = options.provider;
    impl_->snapshot.state = AcpState::Connecting;
    impl_->snapshot.lastError.clear();
    impl_->snapshot.sessionId.clear();
    impl_->snapshot.mcpAttached = false;
    impl_->snapshot.pendingPermissions.clear();
    impl_->snapshot.stderrLines.clear();
    impl_->pushSystemLocked("Starting " +
                            std::string(AcpProviderDisplayName(options.provider)) +
                            " (" + spec.description + ")...");
  }

  impl_->workerThread = std::thread(
      [this, gen, c = std::move(connection)]() mutable {
        impl_->runHandshake(gen, std::move(c));
      });
  return true;
}

bool AcpClient::ConnectTransport(std::unique_ptr<acp::Transport> transport,
                                 const AcpConnectOptions &options,
                                 std::string &error) {
  if (!transport) {
    error = "Null transport";
    return false;
  }
  Disconnect();
  autoApproveSafeTools_.store(options.autoApproveSafeTools);
  autoApproveAllTools_.store(options.autoApproveAllTools);

  auto connection =
      std::make_unique<acp::ClientConnection>(*impl_, std::move(transport));
  const uint64_t gen = impl_->generation.fetch_add(1) + 1;
  {
    std::lock_guard lock(impl_->mutex);
    impl_->options = options;
    impl_->snapshot.provider = options.provider;
    impl_->snapshot.state = AcpState::Connecting;
    impl_->snapshot.lastError.clear();
    impl_->snapshot.sessionId.clear();
    impl_->snapshot.mcpAttached = false;
    impl_->snapshot.pendingPermissions.clear();
  }

  impl_->workerThread = std::thread(
      [this, gen, c = std::move(connection)]() mutable {
        impl_->runHandshake(gen, std::move(c));
      });
  return true;
}

void AcpClient::Disconnect() {
  if (impl_)
    impl_->shutdown();
}

bool AcpClient::NewSession(std::string &error) {
  acp::ClientConnection *rawConn = nullptr;
  std::string cwd;
  acp::json mcpServers;
  uint64_t gen = 0;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->conn || impl_->snapshot.state == AcpState::Connecting) {
      error = "Not connected to an ACP agent";
      return false;
    }
    if (impl_->snapshot.state == AcpState::Prompting) {
      error = "Wait for or cancel the current turn before starting a new session";
      return false;
    }
    rawConn = impl_->conn.get();
    cwd = impl_->options.projectRoot.empty() ? fs::current_path().string()
                                             : impl_->options.projectRoot;
    mcpServers = impl_->buildMcpServersJsonLocked();
    gen = impl_->generation.load();
    impl_->snapshot.state = AcpState::Connecting;
    impl_->snapshot.plan.clear();
    impl_->snapshot.pendingPermissions.clear();
  }

  if (impl_->promptThread.joinable())
    impl_->promptThread.join();

  impl_->promptThread = std::thread([this, rawConn, cwd, mcpServers, gen]() {
    acp::NewSessionRequest req;
    req.cwd = cwd;
    req.mcpServers = mcpServers;
    acp::Response resp = rawConn->newSession(req).get();
    if (impl_->generation.load() != gen)
      return;
    std::lock_guard lock(impl_->mutex);
    if (!resp.ok()) {
      impl_->snapshot.state = AcpState::Ready;
      impl_->snapshot.lastError =
          "session/new failed: " + resp.error->describe();
      impl_->pushSystemLocked(impl_->snapshot.lastError,
                              AcpMessageEntry::Role::Error);
      return;
    }
    const auto res = acp::NewSessionResponse::fromJson(resp.result);
    bool shouldList = false;
    {
      impl_->snapshot.sessionId = res.sessionId;
      impl_->snapshot.sessionTitle.clear();
      impl_->snapshot.messages.clear();
      impl_->snapshot.mcpAttached = !mcpServers.empty();
      impl_->snapshot.currentModeId = res.modes.currentModeId;
      impl_->snapshot.availableModes = ConvertModes(res.modes.availableModes);
      impl_->snapshot.configOptions = ConvertConfigOptions(res.configOptions);
      impl_->snapshot.contextUsed = 0;
      impl_->snapshot.contextSize = 0;
      impl_->snapshot.state = AcpState::Ready;
      impl_->snapshot.lastError.clear();
      impl_->pushSystemLocked("Started new session (" + res.sessionId + ").");
      shouldList = impl_->snapshot.canListSessions;
    }
    if (shouldList)
      impl_->requestListSessionsAsync(rawConn, cwd, gen);
  });
  return true;
}

bool AcpClient::ListSessions(std::string &error) {
  acp::ClientConnection *rawConn = nullptr;
  std::string cwd;
  uint64_t gen = 0;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->conn || impl_->snapshot.state == AcpState::Disconnected ||
        impl_->snapshot.state == AcpState::Connecting) {
      error = "Not connected to an ACP agent";
      return false;
    }
    if (!impl_->snapshot.canListSessions) {
      error = "Agent does not advertise session/list";
      return false;
    }
    rawConn = impl_->conn.get();
    cwd = impl_->options.projectRoot.empty() ? fs::current_path().string()
                                             : impl_->options.projectRoot;
    gen = impl_->generation.load();
  }
  impl_->requestListSessionsAsync(rawConn, cwd, gen);
  return true;
}

bool AcpClient::LoadOrResumeSession(
    const std::string &sessionId,
    const std::vector<AcpMessageEntry> &fallbackMessages, std::string &error) {
  if (sessionId.empty()) {
    error = "Session ID cannot be empty";
    return false;
  }
  acp::ClientConnection *rawConn = nullptr;
  std::string cwd;
  acp::json mcpServers;
  uint64_t gen = 0;
  bool useLoad = false;
  bool useResume = false;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->conn || impl_->snapshot.state != AcpState::Ready) {
      error = "ACP client must be Ready to switch sessions";
      return false;
    }
    useLoad = impl_->snapshot.canLoadSession;
    useResume = impl_->snapshot.canResumeSession;
    if (!useLoad && !useResume) {
      error = "Connected agent does not support session/load or session/resume";
      return false;
    }
    rawConn = impl_->conn.get();
    cwd = impl_->options.projectRoot.empty() ? fs::current_path().string()
                                             : impl_->options.projectRoot;
    mcpServers = impl_->buildMcpServersJsonLocked();
    gen = impl_->generation.load();
    impl_->snapshot.state = AcpState::Connecting;
    impl_->snapshot.plan.clear();
    impl_->snapshot.pendingPermissions.clear();
    impl_->snapshot.messages.clear();
    if (!useLoad && !fallbackMessages.empty()) {
      // session/resume does not replay history; seed local transcript up front.
      impl_->snapshot.messages = fallbackMessages;
    }
  }

  if (impl_->promptThread.joinable())
    impl_->promptThread.join();

  impl_->promptThread = std::thread([this, rawConn, sessionId, cwd, mcpServers,
                                     fallbackMessages, gen, useLoad]() {
    bool mcpAttached = !mcpServers.empty();
    acp::Response resp;
    if (useLoad) {
      acp::LoadSessionRequest req;
      req.sessionId = sessionId;
      req.cwd = cwd;
      req.mcpServers = mcpServers;
      resp = rawConn->loadSession(req).get();
      if (impl_->generation.load() != gen)
        return;
      if (!resp.ok() && !mcpServers.empty()) {
        req.mcpServers = acp::json::array();
        acp::Response retry = rawConn->loadSession(req).get();
        if (impl_->generation.load() != gen)
          return;
        if (retry.ok()) {
          mcpAttached = false;
          resp = std::move(retry);
        }
      }
    } else {
      acp::ResumeSessionRequest req;
      req.sessionId = sessionId;
      req.cwd = cwd;
      req.mcpServers = mcpServers;
      resp = rawConn->resumeSession(req).get();
      if (impl_->generation.load() != gen)
        return;
      if (!resp.ok() && !mcpServers.empty()) {
        req.mcpServers = acp::json::array();
        acp::Response retry = rawConn->resumeSession(req).get();
        if (impl_->generation.load() != gen)
          return;
        if (retry.ok()) {
          mcpAttached = false;
          resp = std::move(retry);
        }
      }
    }

    bool shouldList = false;
    {
      std::lock_guard lock(impl_->mutex);
      if (impl_->generation.load() != gen)
        return;
      if (!resp.ok()) {
        impl_->snapshot.state = AcpState::Ready;
        impl_->snapshot.lastError =
            std::string(useLoad ? "session/load" : "session/resume") +
            " failed: " + resp.error->describe();
        impl_->pushSystemLocked(impl_->snapshot.lastError,
                                AcpMessageEntry::Role::Error);
        return;
      }

      if (useLoad) {
        const auto parsed = acp::LoadSessionResponse::fromJson(resp.result);
        if (!parsed.modes.empty()) {
          impl_->snapshot.currentModeId = parsed.modes.currentModeId;
          impl_->snapshot.availableModes =
              ConvertModes(parsed.modes.availableModes);
        }
        if (!parsed.configOptions.empty()) {
          impl_->snapshot.configOptions =
              ConvertConfigOptions(parsed.configOptions);
        }
        if (impl_->snapshot.messages.empty() && !fallbackMessages.empty()) {
          impl_->snapshot.messages = fallbackMessages;
        }
      } else {
        const auto parsed = acp::ResumeSessionResponse::fromJson(resp.result);
        if (!parsed.modes.empty()) {
          impl_->snapshot.currentModeId = parsed.modes.currentModeId;
          impl_->snapshot.availableModes =
              ConvertModes(parsed.modes.availableModes);
        }
        if (!parsed.configOptions.empty()) {
          impl_->snapshot.configOptions =
              ConvertConfigOptions(parsed.configOptions);
        }
      }

      impl_->snapshot.sessionId = sessionId;
      impl_->snapshot.mcpAttached = mcpAttached;
      impl_->snapshot.contextUsed = 0;
      impl_->snapshot.contextSize = 0;
      impl_->snapshot.state = AcpState::Ready;
      impl_->snapshot.lastError.clear();
      // Pick known title from remoteSessions if available
      for (const auto &s : impl_->snapshot.remoteSessions) {
        if (s.sessionId == sessionId && !s.title.empty()) {
          impl_->snapshot.sessionTitle = s.title;
          break;
        }
      }
      impl_->pushSystemLocked(
          std::string(useLoad ? "Loaded session (" : "Resumed session (") +
          sessionId + ").");
      shouldList = impl_->snapshot.canListSessions;
    }
    if (shouldList)
      impl_->requestListSessionsAsync(rawConn, cwd, gen);
  });
  return true;
}

bool AcpClient::DeleteRemoteSession(const std::string &sessionId,
                                    std::string &error) {
  if (sessionId.empty()) {
    error = "Session ID cannot be empty";
    return false;
  }
  acp::ClientConnection *rawConn = nullptr;
  uint64_t gen = 0;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->conn || !impl_->snapshot.canDeleteSession) {
      error = "Agent does not support session/delete";
      return false;
    }
    rawConn = impl_->conn.get();
    gen = impl_->generation.load();
  }
  rawConn->deleteSession(sessionId, [this, sessionId, gen](acp::Response resp) {
    if (impl_->generation.load() != gen)
      return;
    std::lock_guard lock(impl_->mutex);
    if (!resp.ok()) {
      impl_->snapshot.lastError =
          "session/delete failed: " + resp.error->describe();
      impl_->pushSystemLocked(impl_->snapshot.lastError,
                              AcpMessageEntry::Role::Error);
      return;
    }
    auto &rem = impl_->snapshot.remoteSessions;
    rem.erase(std::remove_if(rem.begin(), rem.end(),
                             [&](const AcpRemoteSessionInfo &s) {
                               return s.sessionId == sessionId;
                             }),
              rem.end());
  });
  return true;
}

void AcpClient::RestoreLocalTranscript(
    const std::vector<AcpMessageEntry> &messages, const std::string &title) {
  std::lock_guard lock(impl_->mutex);
  impl_->snapshot.messages = messages;
  if (!title.empty())
    impl_->snapshot.sessionTitle = title;
}

bool AcpClient::SetSessionMode(const std::string &modeId, std::string &error) {
  if (modeId.empty()) {
    error = "Mode id cannot be empty";
    return false;
  }
  acp::ClientConnection *rawConn = nullptr;
  std::string sessionId;
  uint64_t gen = 0;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->conn || impl_->snapshot.sessionId.empty() ||
        (impl_->snapshot.state != AcpState::Ready &&
         impl_->snapshot.state != AcpState::Prompting)) {
      error = "ACP session is not active";
      return false;
    }
    rawConn = impl_->conn.get();
    sessionId = impl_->snapshot.sessionId;
    gen = impl_->generation.load();
  }
  rawConn->setSessionMode(
      sessionId, modeId, [this, modeId, gen](acp::Response resp) {
        if (impl_->generation.load() != gen)
          return;
        std::lock_guard lock(impl_->mutex);
        if (!resp.ok()) {
          impl_->snapshot.lastError =
              "set_mode failed: " + resp.error->describe();
          impl_->pushSystemLocked(impl_->snapshot.lastError,
                                  AcpMessageEntry::Role::Error);
          return;
        }
        impl_->snapshot.currentModeId = modeId;
      });
  return true;
}

bool AcpClient::SetConfigOption(const std::string &configId, const json &value,
                                std::string &error) {
  if (configId.empty()) {
    error = "Config option id cannot be empty";
    return false;
  }
  acp::ClientConnection *rawConn = nullptr;
  std::string sessionId;
  uint64_t gen = 0;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->conn || impl_->snapshot.sessionId.empty() ||
        (impl_->snapshot.state != AcpState::Ready &&
         impl_->snapshot.state != AcpState::Prompting)) {
      error = "ACP session is not active";
      return false;
    }
    rawConn = impl_->conn.get();
    sessionId = impl_->snapshot.sessionId;
    gen = impl_->generation.load();
  }
  rawConn->setSessionConfigOption(
      sessionId, configId, value, [this, configId, value, gen](acp::Response resp) {
        if (impl_->generation.load() != gen)
          return;
        std::lock_guard lock(impl_->mutex);
        if (!resp.ok()) {
          impl_->snapshot.lastError =
              "set_config_option failed: " + resp.error->describe();
          impl_->pushSystemLocked(impl_->snapshot.lastError,
                                  AcpMessageEntry::Role::Error);
          return;
        }
        const auto parsed =
            acp::SetSessionConfigOptionResponse::fromJson(resp.result);
        if (!parsed.configOptions.empty()) {
          impl_->snapshot.configOptions =
              ConvertConfigOptions(parsed.configOptions);
        } else {
          for (auto &opt : impl_->snapshot.configOptions) {
            if (opt.id == configId) {
              opt.currentValue = value;
              break;
            }
          }
        }
      });
  return true;
}

bool AcpClient::SendPrompt(const std::string &userPrompt,
                           const std::string &editorContext,
                           std::string &error) {
  if (userPrompt.empty()) {
    error = "Prompt cannot be empty";
    return false;
  }

  acp::ClientConnection *rawConn = nullptr;
  std::string sessionId;
  uint64_t gen = 0;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->conn || impl_->snapshot.state != AcpState::Ready ||
        impl_->snapshot.sessionId.empty()) {
      error = "ACP session is not ready";
      return false;
    }
    rawConn = impl_->conn.get();
    sessionId = impl_->snapshot.sessionId;
    gen = impl_->generation.load();
    impl_->snapshot.state = AcpState::Prompting;
    impl_->snapshot.lastError.clear();

    if (impl_->snapshot.messages.size() >= kMaxMessages)
      impl_->snapshot.messages.erase(impl_->snapshot.messages.begin());
    AcpMessageEntry userEntry;
    userEntry.role = AcpMessageEntry::Role::User;
    userEntry.text = userPrompt;
    impl_->snapshot.messages.push_back(std::move(userEntry));
    if (impl_->snapshot.sessionTitle.empty()) {
      impl_->snapshot.sessionTitle = MakeSessionTitleSnippet(userPrompt);
    }
  }

  if (impl_->promptThread.joinable())
    impl_->promptThread.join();

  impl_->promptThread = std::thread(
      [this, rawConn, sessionId, userPrompt, editorContext, gen]() {
        acp::json blocks = acp::json::array();
        if (!editorContext.empty()) {
          blocks.push_back(acp::textBlock(editorContext));
        }
        blocks.push_back(acp::textBlock(userPrompt));

        acp::Response resp = rawConn->prompt(sessionId, blocks).get();
        if (impl_->generation.load() != gen)
          return;

        std::lock_guard lock(impl_->mutex);
        if (impl_->snapshot.state == AcpState::Disconnected)
          return;
        impl_->snapshot.state = AcpState::Ready;
        if (!resp.ok()) {
          impl_->snapshot.lastError =
              "prompt failed: " + resp.error->describe();
          impl_->pushSystemLocked(impl_->snapshot.lastError,
                                  AcpMessageEntry::Role::Error);
        } else {
          const auto pr = acp::PromptResponse::fromJson(resp.result);
          if (!pr.stopReason.empty() && pr.stopReason != "end_turn") {
            impl_->pushSystemLocked("Turn finished (" + pr.stopReason + ").");
          }
        }
      });
  return true;
}

void AcpClient::CancelTurn() {
  acp::ClientConnection *rawConn = nullptr;
  std::string sessionId;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->conn || impl_->snapshot.sessionId.empty())
      return;
    rawConn = impl_->conn.get();
    sessionId = impl_->snapshot.sessionId;
  }
  rawConn->cancel(sessionId);
}

void AcpClient::RespondPermission(const json &rpcId,
                                  const std::string &optionId) {
  acp::ClientConnection *rawConn = nullptr;
  {
    std::lock_guard lock(impl_->mutex);
    rawConn = impl_->conn.get();
    auto &perms = impl_->snapshot.pendingPermissions;
    perms.erase(std::remove_if(perms.begin(), perms.end(),
                               [&](const AcpPendingPermission &p) {
                                 return p.rpcId == rpcId;
                               }),
                perms.end());
  }
  if (rawConn)
    rawConn->respondPermission(rpcId, optionId);
}

void AcpClient::SetAutoApproveSafeTools(bool enabled) {
  autoApproveSafeTools_.store(enabled);
}

void AcpClient::SetAutoApproveAllTools(bool enabled) {
  autoApproveAllTools_.store(enabled);
  if (!enabled || !impl_)
    return;
  std::vector<std::pair<json, std::string>> toApprove;
  acp::ClientConnection *rawConn = nullptr;
  {
    std::lock_guard lock(impl_->mutex);
    rawConn = impl_->conn.get();
    if (rawConn && !impl_->snapshot.pendingPermissions.empty()) {
      for (const auto &p : impl_->snapshot.pendingPermissions) {
        std::string chosen;
        for (const auto &o : p.options) {
          if (o.kind == "allow_once") {
            chosen = o.optionId;
            break;
          }
        }
        if (chosen.empty()) {
          for (const auto &o : p.options) {
            if (o.kind == "allow_always") {
              chosen = o.optionId;
              break;
            }
          }
        }
        if (chosen.empty() && !p.options.empty())
          chosen = p.options.front().optionId;
        toApprove.emplace_back(p.rpcId, std::move(chosen));
      }
      impl_->snapshot.pendingPermissions.clear();
    }
  }
  if (rawConn) {
    for (const auto &[rpcId, optionId] : toApprove)
      rawConn->respondPermission(rpcId, optionId);
  }
}

void AcpClient::Poll() {
  std::deque<std::string> files;
  std::function<void(const std::string &)> cb;
  {
    std::lock_guard lock(impl_->mutex);
    files.swap(impl_->writtenFilesQueue);
    cb = impl_->options.onProjectFileWritten;
  }
  if (cb) {
    for (const auto &rel : files)
      cb(rel);
  }
}

AcpSessionSnapshot AcpClient::Snapshot() const {
  std::lock_guard lock(impl_->mutex);
  return impl_->snapshot;
}

AcpState AcpClient::State() const {
  std::lock_guard lock(impl_->mutex);
  return impl_->snapshot.state;
}

bool AcpClient::IsConnected() const {
  const AcpState s = State();
  return s == AcpState::Ready || s == AcpState::Prompting;
}

void AcpClient::ClearTranscript() {
  std::lock_guard lock(impl_->mutex);
  impl_->snapshot.messages.clear();
  impl_->snapshot.plan.clear();
}

} // namespace ilmeee::net
