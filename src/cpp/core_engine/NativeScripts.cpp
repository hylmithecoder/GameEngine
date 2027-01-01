#include "../../../include/core_engine/NativeScripts.hpp"
#include "../../../include/core_engine/IlmeeeAsset.hpp"
#include "../../../include/core_engine/ScriptWorkspace.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <json.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#ifdef _WIN32
#include "../../../include/core_engine/Platform.hpp"
// dlopen-style shim so module loading below is one code path.
namespace {
constexpr int RTLD_NOW = 0, RTLD_LOCAL = 0;
thread_local std::string g_dlError;
// Takes path::c_str() (UTF-16 on Windows), so non-ASCII project paths work.
void *dlopen(const wchar_t *path, int) {
  // Resolve the module's own dependencies next to it, like $ORIGIN on Linux.
  HMODULE h = LoadLibraryExW(path, nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                 LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!h)
    g_dlError = "LoadLibrary failed for " +
                std::filesystem::path(path).string() + ", error " +
                std::to_string(GetLastError());
  return reinterpret_cast<void *>(h);
}
void *dlsym(void *library, const char *name) {
  return reinterpret_cast<void *>(
      GetProcAddress(reinterpret_cast<HMODULE>(library), name));
}
int dlclose(void *library) {
  return FreeLibrary(reinterpret_cast<HMODULE>(library)) ? 0 : -1;
}
const char *dlerror() { return g_dlError.c_str(); }

// CommandLineToArgvW quoting for one argument.
std::wstring QuoteArg(const std::wstring &arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
    return arg;
  std::wstring out = L"\"";
  for (size_t i = 0;; ++i) {
    size_t slashes = 0;
    while (i < arg.size() && arg[i] == L'\\') {
      ++i;
      ++slashes;
    }
    if (i == arg.size()) {
      out.append(slashes * 2, L'\\');
      break;
    }
    if (arg[i] == L'"')
      out.append(slashes * 2 + 1, L'\\');
    else
      out.append(slashes, L'\\');
    out += arg[i];
  }
  return out + L"\"";
}

// Runs args[0] with stdout+stderr in `log`; returns the exit code, or -1
// with `error` set when it could not start. No console window flashes up.
int RunCommandToLog(const std::vector<std::string> &args,
                    const std::filesystem::path &log, std::string &error) {
  if (args.empty()) {
    error = "empty command";
    return -1;
  }
  std::wstring cmd;
  for (const auto &a : args) {
    if (!cmd.empty())
      cmd += L' ';
    cmd += QuoteArg(std::filesystem::path(a).wstring());
  }
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE out = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (out == INVALID_HANDLE_VALUE) {
    error = "cannot write " + log.string();
    return -1;
  }
  STARTUPINFOW si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  si.hStdOutput = out;
  si.hStdError = out;
  PROCESS_INFORMATION pi{};
  const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW, nullptr,
                                 nullptr, &si, &pi);
  CloseHandle(out);
  if (!ok) {
    error = "error " + std::to_string(GetLastError());
    return -1;
  }
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return (int)code;
}
} // namespace
#else
#include <cerrno>
#include <dlfcn.h>
#include <fcntl.h>
#ifndef __ANDROID__
#include <spawn.h>
#endif
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
namespace {
int RunCommandToLog(const std::vector<std::string> &args,
                    const std::filesystem::path &log, std::string &error) {
#ifdef __ANDROID__
  (void)args;
  (void)log;
  error = "spawning compilers is disabled on Android";
  return -1;
#else
  if (args.empty()) {
    error = "empty command";
    return -1;
  }
  std::vector<std::string> mutableArgs = args;
  std::vector<char *> argv;
  argv.reserve(mutableArgs.size() + 1);
  for (auto &a : mutableArgs)
    argv.push_back(a.data());
  argv.push_back(nullptr);
  const int descriptor = open(log.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
  if (descriptor < 0) {
    error = std::strerror(errno);
    return -1;
  }
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, descriptor, STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&actions, descriptor, STDERR_FILENO);
  posix_spawn_file_actions_addclose(&actions, descriptor);
  pid_t pid = -1;
  const int status = posix_spawnp(&pid, mutableArgs[0].c_str(), &actions,
                                  nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  close(descriptor);
  if (status != 0) {
    error = std::strerror(status);
    return -1;
  }
  int exitStatus = 0;
  pid_t waited;
  do {
    waited = waitpid(pid, &exitStatus, 0);
  } while (waited < 0 && errno == EINTR);
  if (waited != pid) {
    error = std::strerror(errno);
    return -1;
  }
  if (WIFEXITED(exitStatus))
    return WEXITSTATUS(exitStatus);
  return 128 + WTERMSIG(exitStatus);
#endif
}
} // namespace
#endif

namespace ilmeee {
namespace fs = std::filesystem;
namespace {
bool Inside(const fs::path &root, const fs::path &path) {
  const auto relative = path.lexically_relative(root);
  return !relative.empty() && !relative.is_absolute() &&
         *relative.begin() != "..";
}
std::string ReadLog(const fs::path &file) {
  std::ifstream input(file);
  std::string result(128 * 1024, '\0');
  input.read(result.data(), result.size());
  result.resize(static_cast<size_t>(input.gcount()));
  return result;
}
std::string AndroidTriple(const std::string &abi) {
  if (abi == "arm64-v8a") return "aarch64-linux-android";
  if (abi == "armeabi-v7a") return "armv7a-linux-androideabi";
  if (abi == "x86_64") return "x86_64-linux-android";
  if (abi == "x86") return "i686-linux-android";
  throw std::runtime_error("Unsupported Android script ABI: " + abi);
}
std::string ReadFile(const fs::path &file) {
  std::ifstream input(file, std::ios::binary);
  if (!input) throw std::runtime_error("Cannot read script SDK header: " + file.string());
  return {std::istreambuf_iterator<char>(input), {}};
}
std::string ScriptRevision(const fs::path &project) {
  std::string revision;
  std::error_code ec;
  const auto scripts = project / "assets/scripts";
  if (!fs::is_directory(scripts, ec))
    return revision;
  fs::recursive_directory_iterator it(
      scripts, fs::directory_options::skip_permission_denied, ec),
      end;
  for (; !ec && it != end; it.increment(ec)) {
    const auto extension = it->path().extension();
    if (!it->is_regular_file(ec) ||
        (extension != ".cpp" && extension != ".hpp"))
      continue;
    const auto time = fs::last_write_time(it->path(), ec);
    if (!ec)
      revision +=
          it->path().string() + std::to_string(static_cast<long long>(time.time_since_epoch().count()));
  }
  return revision;
}
// One element of each Inspector type, handed to a script's ListAccess.
struct ScalarSlot {
  float number = 0;
  bool boolean = false;
  std::string text;
  script::Vec3 vec;
  GameObjectRef object;
  script::AssetRefBase asset;
  void *For(ScriptValueType type) {
    switch (type) {
    case ScriptValueType::Float: return &number;
    case ScriptValueType::Bool: return &boolean;
    case ScriptValueType::String: return &text;
    case ScriptValueType::Vec3: return &vec;
    case ScriptValueType::Object: return &object;
    case ScriptValueType::Asset: return &asset;
    default: return nullptr;
    }
  }
};
void ReadScalar(ScriptValueType type, const void *from, ScriptValue &value) {
  if (type == ScriptValueType::Float)
    value.number = *static_cast<const float *>(from);
  if (type == ScriptValueType::Bool)
    value.boolean = *static_cast<const bool *>(from);
  if (type == ScriptValueType::String)
    value.string = *static_cast<const std::string *>(from);
  if (type == ScriptValueType::Object)
    value.object = static_cast<const GameObjectRef *>(from)->id;
  if (type == ScriptValueType::Asset)
    value.string = static_cast<const script::AssetRefBase *>(from)->path;
  if (type == ScriptValueType::Vec3) {
    const auto *vec = static_cast<const script::Vec3 *>(from);
    value.vec3[0] = vec->x;
    value.vec3[1] = vec->y;
    value.vec3[2] = vec->z;
  }
}
void WriteScalar(ScriptValueType type, void *to, const ScriptValue &value,
                 const script::HostApi *host) {
  if (type == ScriptValueType::Float)
    *static_cast<float *>(to) = value.number;
  if (type == ScriptValueType::Bool)
    *static_cast<bool *>(to) = value.boolean;
  if (type == ScriptValueType::String)
    *static_cast<std::string *>(to) = value.string;
  if (type == ScriptValueType::Vec3)
    *static_cast<script::Vec3 *>(to) = {value.vec3[0], value.vec3[1],
                                        value.vec3[2]};
  if (type == ScriptValueType::Object) {
    auto *ref = static_cast<GameObjectRef *>(to);
    ref->id = value.object;
    ref->Bind(host);
  }
  if (type == ScriptValueType::Asset) {
    auto *ref = static_cast<script::AssetRefBase *>(to);
    ref->path = value.string;
    ref->Bind(host);
  }
}
bool ValidField(const ScriptProperty &field) {
  if (field.type == ScriptValueType::List)
    return field.list && IsScriptScalar(field.elementType);
  return IsScriptScalar(field.type);
}
ScriptValue ReadProperty(const ScriptProperty &field) {
  ScriptValue value;
  value.name = field.name;
  value.type = field.type;
  if (field.assetClass)
    value.assetClass = field.assetClass;
  if (field.type != ScriptValueType::List) {
    ReadScalar(field.type, field.value, value);
    return value;
  }
  value.elementType = field.elementType;
  const size_t count = field.list->size(field.value);
  for (size_t i = 0; i < count; ++i) {
    ScalarSlot slot;
    field.list->get(field.value, i, slot.For(field.elementType));
    ScriptValue item;
    item.type = field.elementType;
    ReadScalar(item.type, slot.For(item.type), item);
    value.items.push_back(std::move(item));
  }
  return value;
}
bool Finite(const ScriptValue &value) {
  if (value.type == ScriptValueType::Float)
    return std::isfinite(value.number);
  if (value.type == ScriptValueType::Vec3)
    return std::isfinite(value.vec3[0]) && std::isfinite(value.vec3[1]) &&
           std::isfinite(value.vec3[2]);
  if (value.type == ScriptValueType::List)
    return value.items.size() <= kMaxScriptListItems &&
           std::all_of(value.items.begin(), value.items.end(),
                       [](const ScriptValue &item) { return Finite(item); });
  return true;
}
// `properties`: what the component / ScriptableObject described.
void ApplyProperties(const ScriptProperties &properties,
                     const std::vector<ScriptValue> &stored,
                     const script::HostApi *host) {
  for (const auto &field : properties.fields) {
    if (!ValidField(field))
      continue;
    ScriptValue shape;
    shape.name = field.name;
    shape.type = field.type;
    shape.elementType = field.elementType;
    for (const auto &value : stored) {
      if (!SameScriptShape(value, shape) || !Finite(value))
        continue;
      if (field.type != ScriptValueType::List) {
        WriteScalar(field.type, field.value, value, host);
        continue;
      }
      field.list->resize(field.value, value.items.size());
      for (size_t i = 0; i < value.items.size(); ++i) {
        ScalarSlot slot;
        WriteScalar(field.elementType, slot.For(field.elementType),
                    value.items[i], host);
        field.list->set(field.value, i, slot.For(field.elementType));
      }
    }
    // Defaults the Inspector never touched still need the host.
    if (field.type == ScriptValueType::Object)
      static_cast<GameObjectRef *>(field.value)->Bind(host);
    if (field.type == ScriptValueType::Asset)
      static_cast<script::AssetRefBase *>(field.value)->Bind(host);
    if (field.type == ScriptValueType::List &&
        (field.elementType == ScriptValueType::Object ||
         field.elementType == ScriptValueType::Asset)) {
      const size_t count = field.list->size(field.value);
      for (size_t i = 0; i < count; ++i) {
        ScalarSlot slot;
        void *item = slot.For(field.elementType);
        field.list->get(field.value, i, item);
        if (field.elementType == ScriptValueType::Object)
          slot.object.Bind(host);
        else
          slot.asset.Bind(host);
        field.list->set(field.value, i, item);
      }
    }
  }
}
// ---- Compiler discovery, Base Test Program probe, and Zig auto-setup ----

constexpr const char *kZigVersion = "0.16.0";
#if defined(_WIN32)
#if defined(__aarch64__) || defined(_M_ARM64)
constexpr const char *kZigUrl = "";
constexpr const char *kZigSha256 = "";
#else
constexpr const char *kZigUrl =
    "https://ziglang.org/download/0.16.0/zig-x86_64-windows-0.16.0.zip";
constexpr const char *kZigSha256 =
    "68659eb5f1e4eb1437a722f1dd889c5a322c9954607f5edcf337bc3684a75a7e";
#endif
#elif defined(__APPLE__) && defined(__aarch64__)
constexpr const char *kZigUrl =
    "https://ziglang.org/download/0.16.0/zig-aarch64-macos-0.16.0.tar.xz";
constexpr const char *kZigSha256 =
    "b23d70deaa879b5c2d486ed3316f7eaa53e84acf6fc9cc747de152450d401489";
#elif defined(__APPLE__)
constexpr const char *kZigUrl =
    "https://ziglang.org/download/0.16.0/zig-x86_64-macos-0.16.0.tar.xz";
constexpr const char *kZigSha256 =
    "0387557ed1877bc6a2e1802c8391953baddba76081876301c522f52977b52ba7";
#elif defined(__aarch64__)
constexpr const char *kZigUrl =
    "https://ziglang.org/download/0.16.0/zig-aarch64-linux-0.16.0.tar.xz";
constexpr const char *kZigSha256 =
    "ea4b09bfb22ec6f6c6ceac57ab63efb6b46e17ab08d21f69f3a48b38e1534f17";
#else
constexpr const char *kZigUrl =
    "https://ziglang.org/download/0.16.0/zig-x86_64-linux-0.16.0.tar.xz";
constexpr const char *kZigSha256 =
    "70e49664a74374b48b51e6f3fdfbf437f6395d42509050588bd49abe52ba3d00";
#endif

std::string LowerAscii(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool IsZigExeName(const std::string &program) {
  const std::string stem = LowerAscii(fs::path(program).stem().string());
  return stem == "zig";
}

// `zig` itself, or a wrapper around `zig c++` such as the CI's `zig-cxx`,
// `zig-c++`, `zigcxx` or `zig++`.
bool IsZigScriptCompiler(const ScriptCompileOptions &options) {
  if (IsZigExeName(options.compiler))
    return true;
  const std::string name = LowerAscii(fs::path(options.compiler).filename().string());
  return name.rfind("zig", 0) == 0;
}

std::string DetectCompilerKind(const ScriptCompileOptions &options) {
  if (IsZigScriptCompiler(options))
    return "zig";
  const std::string file = LowerAscii(fs::path(options.compiler).filename().string());
  if (file.find("clang") != std::string::npos)
    return "clang";
  if (file.find("g++") != std::string::npos || file == "c++" ||
      file == "c++.exe")
    return "gcc";
  return "custom";
}

bool HasFlagPrefix(const std::vector<std::string> &args, const char *flag) {
  const size_t n = std::strlen(flag);
  for (const auto &a : args)
    if (a == flag || a.compare(0, n, flag) == 0)
      return true;
  return false;
}

std::vector<std::string> FindOnPath(const std::vector<std::string> &names) {
  std::vector<std::string> found;
  std::error_code ec;
  const char *rawPath = std::getenv("PATH");
  if (!rawPath || !*rawPath)
    return found;
#ifdef _WIN32
  constexpr char kSep = ';';
#else
  constexpr char kSep = ':';
#endif
  const std::string path = rawPath;
  size_t start = 0;
  while (start <= path.size()) {
    size_t end = path.find(kSep, start);
    if (end == std::string::npos)
      end = path.size();
    const fs::path dir = path.substr(start, end - start);
    if (!dir.empty()) {
      for (const auto &name : names) {
        const fs::path candidate = dir / name;
        if (fs::is_regular_file(candidate, ec)) {
#ifdef _WIN32
          found.push_back(candidate.string());
#else
          if (access(candidate.c_str(), X_OK) == 0)
            found.push_back(candidate.string());
#endif
        }
      }
    }
    start = end + 1;
  }
  return found;
}

// Absolute path of `program` WITHOUT resolving symlinks: compiler drivers
// pick their mode from the name they are invoked as (NDK `clang++` is a
// symlink to `clang`; invoked as `clang` it links neither libc++ nor libm).
std::string ResolveExecutablePath(const std::string &program) {
  if (program.empty())
    return "";
  std::error_code ec;
  if (program.find('/') != std::string::npos ||
      program.find('\\') != std::string::npos) {
    const fs::path p(program);
    if (fs::is_regular_file(p, ec)) {
      const fs::path a = fs::absolute(p, ec);
      return ec ? p.string() : a.lexically_normal().string();
    }
    return "";
  }
#ifdef _WIN32
  std::vector<std::string> names{program};
  if (fs::path(program).extension().empty())
    names.push_back(program + ".exe");
  const auto hits = FindOnPath(names);
#else
  const auto hits = FindOnPath({program});
#endif
  if (hits.empty())
    return "";
  const fs::path a = fs::absolute(hits.front(), ec);
  return ec ? hits.front() : a.lexically_normal().string();
}

fs::path ResolveSdkIncludeDir() {
#ifdef ILMEEE_SCRIPT_INCLUDE
  if (fs::exists(fs::path(ILMEEE_SCRIPT_INCLUDE) /
                 "core_engine/core/Component.hpp"))
    return ILMEEE_SCRIPT_INCLUDE;
#endif
  std::error_code ec;
  for (const auto &path : {ExecutableDir() / "../../include",
                           ExecutableDir() / "../include/ilmeeeengine",
                           ExecutableDir() / "include",
                           // macOS bundle: Contents/MacOS -> Contents/Resources
                           ExecutableDir() / "../Resources/include"}) {
    if (fs::exists(path / "core_engine/core/Component.hpp", ec)) {
      const fs::path c = fs::weakly_canonical(path, ec);
      return ec ? path : c;
    }
  }
  return {};
}

std::vector<fs::path> BundledZigPaths() {
  std::vector<fs::path> out;
#ifdef _WIN32
  const char *exe = "zig.exe";
#else
  const char *exe = "zig";
#endif
  const fs::path dir = ExecutableDir();
  for (const auto &base :
       {dir, dir.parent_path(), dir.parent_path() / "Resources"}) {
    out.push_back(base / "toolchain" / "zig" / exe);
    out.push_back(base / "toolchain" / "zig" / "bin" / exe);
  }
  return out;
}

fs::path InstalledZigPath() {
#ifdef _WIN32
  const char *exe = "zig.exe";
#else
  const char *exe = "zig";
#endif
  return UserDataRoot() / "toolchains" / "zig" / kZigVersion / exe;
}

#ifdef __APPLE__
// The real clang++ of the Command Line Tools / Xcode (picked over the
// /usr/bin xcrun shims) has no default SDK: the libc++ headers (<atomic>, ...)
// and libSystem live in MacOSX.sdk, which only xcrun passes along. Find the
// SDK that belongs to the compiler, else SDKROOT, else the usual locations.
std::string AppleSdkPath(const std::string &compiler) {
  std::error_code ec;
  if (const char *env = std::getenv("SDKROOT");
      env && *env && fs::is_directory(env, ec))
    return env;
  std::vector<fs::path> roots;
  fs::path p = fs::weakly_canonical(fs::path(compiler), ec);
  if (ec)
    p = fs::path(compiler);
  for (fs::path a = p.parent_path(); !a.empty() && a != a.parent_path();
       a = a.parent_path())
    roots.push_back(a);
  roots.push_back("/Library/Developer/CommandLineTools");
  roots.push_back("/Applications/Xcode.app/Contents/Developer");
  for (const auto &r : roots)
    for (const char *rel :
         {"SDKs/MacOSX.sdk", "Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk"})
      if (fs::is_directory(r / rel, ec))
        return (r / rel).string();
  return {};
}
#endif

std::vector<std::string> BuildCompilerPrefix(const ScriptCompileOptions &options) {
  std::vector<std::string> cmd{options.compiler};
  cmd.insert(cmd.end(), options.compilerArgs.begin(),
             options.compilerArgs.end());
#ifdef __APPLE__
  // Zig ships its own macOS headers + libc++; Android NDK has its sysroot.
  if (options.androidAbi.empty() && !IsZigScriptCompiler(options) &&
      !HasFlagPrefix(cmd, "-isysroot") && !HasFlagPrefix(cmd, "--sysroot")) {
    if (const std::string sdk = AppleSdkPath(options.compiler); !sdk.empty()) {
      cmd.push_back("-isysroot");
      cmd.push_back(sdk);
    }
  }
#endif
  if (IsZigExeName(options.compiler)) {
    const bool hasMode =
        !options.compilerArgs.empty() &&
        (options.compilerArgs.front() == "c++" ||
         options.compilerArgs.front() == "cc");
    if (!hasMode)
      cmd.insert(cmd.begin() + 1, "c++");
#ifdef _WIN32
    if (options.androidAbi.empty() && !HasFlagPrefix(cmd, "-target") &&
        !HasFlagPrefix(cmd, "--target")) {
#if defined(__aarch64__) || defined(_M_ARM64)
      cmd.push_back("-target");
      cmd.push_back("aarch64-windows-gnu");
#else
      cmd.push_back("-target");
      cmd.push_back("x86_64-windows-gnu");
#endif
    }
#endif
  }
  return cmd;
}

std::string ComputeSdkSignature(const fs::path &sdkInclude) {
  std::uint64_t h = 1469598103934665603ull;
  auto mix = [&](const std::string &s) {
    for (unsigned char c : s) {
      h ^= c;
      h *= 1099511628211ull;
    }
    h ^= '|';
    h *= 1099511628211ull;
  };
  mix(std::to_string(script::kApiVersion));
  mix(std::to_string(static_cast<unsigned long long>(script::kComponentAbi)));
  mix(kZigVersion);
  std::error_code ec;
  const fs::path comp = sdkInclude / "core_engine/core/Component.hpp";
  const fs::path types = sdkInclude / "core_engine/NativeScriptTypes.hpp";
  std::vector<fs::path> files{comp, types};
  for (fs::recursive_directory_iterator it(sdkInclude / "core_engine/script", ec),
       end;
       !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec))
      files.push_back(it->path());
  }
  std::sort(files.begin(), files.end());
  for (const auto &f : files) {
    if (!fs::is_regular_file(f, ec))
      continue;
    mix(f.lexically_relative(sdkInclude).generic_string());
    mix(std::to_string(static_cast<unsigned long long>(fs::file_size(f, ec))));
    mix(std::to_string(static_cast<long long>(
        fs::last_write_time(f, ec).time_since_epoch().count())));
  }
  char hex[17];
  std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
  return hex;
}

std::string CompilerBinaryStamp(const ScriptCompileOptions &options) {
  const std::string resolved = ResolveExecutablePath(options.compiler);
  if (resolved.empty())
    return {};
  std::error_code ec;
  const auto sz = fs::file_size(resolved, ec);
  const auto mt = fs::last_write_time(resolved, ec);
  if (ec)
    return resolved;
  return resolved + "|" + std::to_string(static_cast<unsigned long long>(sz)) +
         "|" +
         std::to_string(static_cast<long long>(mt.time_since_epoch().count()));
}

bool Sha256File(const fs::path &file, std::string &hexOut, std::string &error) {
  static constexpr std::array<uint32_t, 64> kK = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
      0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
      0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
      0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
      0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
      0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
      0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
      0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
      0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
      0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
      0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
  std::array<uint32_t, 8> state = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u,
                                   0xa54ff53au, 0x510e527fu, 0x9b05688cu,
                                   0x1f83d9abu, 0x5be0cd19u};
  auto rotr = [](uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); };
  auto compress = [&](const uint8_t block[64]) {
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i)
      w[i] = (uint32_t(block[i * 4]) << 24) |
             (uint32_t(block[i * 4 + 1]) << 16) |
             (uint32_t(block[i * 4 + 2]) << 8) | uint32_t(block[i * 4 + 3]);
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    auto [a, b, c, d, e, f, g, h] = state;
    for (int i = 0; i < 64; ++i) {
      const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const uint32_t ch = (e & f) ^ ((~e) & g);
      const uint32_t t1 = h + S1 + ch + kK[i] + w[i];
      const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2 = S0 + maj;
      h = g; g = f; f = e; e = d + t1;
      d = c; c = b; b = a; a = t1 + t2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
  };

  std::ifstream in(file, std::ios::binary);
  if (!in) {
    error = "Cannot open file for SHA-256 verification: " + file.string();
    return false;
  }
  uint8_t buf[65536];
  uint8_t block[64]{};
  size_t blockLen = 0;
  uint64_t totalBits = 0;
  while (in) {
    in.read(reinterpret_cast<char *>(buf), sizeof buf);
    const size_t got = static_cast<size_t>(in.gcount());
    totalBits += uint64_t(got) * 8;
    size_t pos = 0;
    while (pos < got) {
      const size_t take = std::min(got - pos, size_t(64) - blockLen);
      std::memcpy(block + blockLen, buf + pos, take);
      blockLen += take;
      pos += take;
      if (blockLen == 64) {
        compress(block);
        blockLen = 0;
      }
    }
  }
  block[blockLen++] = 0x80;
  if (blockLen > 56) {
    std::memset(block + blockLen, 0, 64 - blockLen);
    compress(block);
    blockLen = 0;
  }
  std::memset(block + blockLen, 0, 56 - blockLen);
  for (int i = 0; i < 8; ++i)
    block[56 + i] = static_cast<uint8_t>((totalBits >> ((7 - i) * 8)) & 0xffu);
  compress(block);

  hexOut.clear();
  hexOut.reserve(64);
  for (uint32_t word : state) {
    char tmp[9];
    std::snprintf(tmp, sizeof tmp, "%08x", word);
    hexOut += tmp;
  }
  return true;
}

fs::path ProbeCacheFile() {
  return UserDataRoot() / "cache" / "script-toolchain-probe.json";
}

bool CheckProbeCache(const ScriptCompileOptions &options, std::string &summary) {
  std::ifstream in(ProbeCacheFile());
  if (!in)
    return false;
  const auto j = nlohmann::json::parse(in, nullptr, false);
  if (!j.is_object())
    return false;
  const std::string stamp = CompilerBinaryStamp(options);
  if (stamp.empty())
    return false;
  if (j.value("api", 0u) != script::kApiVersion ||
      j.value("abi", std::uint64_t{0}) != script::kComponentAbi ||
      j.value("sdkSig", std::string()) != ComputeSdkSignature(options.sdkInclude) ||
      j.value("compilerStamp", std::string()) != stamp ||
      j.value("args", std::vector<std::string>{}) != BuildCompilerPrefix(options) ||
      !j.value("ok", false))
    return false;
  summary = j.value("summary", std::string("verified"));
  return true;
}

void WriteProbeCache(const ScriptCompileOptions &options,
                     const std::string &summary) {
  std::error_code ec;
  const fs::path path = ProbeCacheFile();
  fs::create_directories(path.parent_path(), ec);
  const std::string stamp = CompilerBinaryStamp(options);
  if (stamp.empty())
    return;
  nlohmann::json j = {
      {"v", 1},
      {"api", script::kApiVersion},
      {"abi", script::kComponentAbi},
      {"sdkSig", ComputeSdkSignature(options.sdkInclude)},
      {"compiler", options.compiler},
      {"args", BuildCompilerPrefix(options)},
      {"compilerStamp", stamp},
      {"summary", summary},
      {"ok", true},
  };
  const fs::path tmp = path.string() + ".tmp";
  std::ofstream out(tmp, std::ios::trunc);
  out << j.dump(2) << '\n';
  out.close();
  if (out)
    fs::rename(tmp, path, ec);
}

struct CompilerCandidate {
  std::string compiler;
  std::vector<std::string> args;
  std::string tag;
  bool bundledZig = false;
};

void PushCandidate(std::vector<CompilerCandidate> &list,
                   std::set<std::string> &seen, std::string program,
                   std::vector<std::string> args, std::string tag,
                   bool bundledZig = false) {
  if (program.empty())
    return;
  if (IsZigExeName(program) &&
      (args.empty() || (args.front() != "c++" && args.front() != "cc")))
    args.insert(args.begin(), "c++");
  const std::string resolved = ResolveExecutablePath(program);
  if (resolved.empty())
    return;
  std::string key = resolved;
  for (const auto &a : args)
    key += '\x1f' + a;
  if (seen.insert(key).second)
    list.push_back({resolved, std::move(args), std::move(tag), bundledZig});
}

std::vector<CompilerCandidate> DiscoverCompilerCandidates() {
  std::vector<CompilerCandidate> out;
  std::set<std::string> seen;
  std::error_code ec;

  if (const char *env = std::getenv("ILMEEE_SCRIPT_CXX"); env && *env) {
    std::string prog;
    std::vector<std::string> args;
    if (ParseCompilerCommand(env, prog, args))
      PushCandidate(out, seen, prog, args, "env");
  }

  auto addBundledZig = [&] {
    for (const auto &p : BundledZigPaths())
      if (fs::is_regular_file(p, ec))
        PushCandidate(out, seen, p.string(), {"c++"}, "bundled_zig", true);
  };
  auto addInstalledZig = [&] {
    const fs::path p = InstalledZigPath();
    if (fs::is_regular_file(p, ec))
      PushCandidate(out, seen, p.string(), {"c++"}, "cached_zig");
  };
  auto addPathZig = [&] {
#ifdef _WIN32
    for (const auto &p : FindOnPath({"zig.exe", "zig"}))
#else
    for (const auto &p : FindOnPath({"zig"}))
#endif
      PushCandidate(out, seen, p, {"c++"}, "path_zig");
  };
  auto addBaked = [&] {
#ifdef ILMEEE_SCRIPT_COMPILER
    std::string prog = ILMEEE_SCRIPT_COMPILER;
    std::vector<std::string> args;
#ifdef ILMEEE_SCRIPT_COMPILER_ARG
    std::string bakedArg = ILMEEE_SCRIPT_COMPILER_ARG;
    if (!bakedArg.empty()) {
      std::string ignored;
      std::vector<std::string> parsed;
      if (ParseCompilerCommand(bakedArg, ignored, parsed)) {
        if (!ignored.empty())
          args.push_back(ignored);
        args.insert(args.end(), parsed.begin(), parsed.end());
      }
    }
#endif
    if (!prog.empty())
      PushCandidate(out, seen, prog, args, "configured");
#endif
  };
  auto addSystem = [&] {
#ifdef _WIN32
    for (const auto &p : FindOnPath({"g++.exe", "clang++.exe", "c++.exe"}))
      PushCandidate(out, seen, p, {}, "system");
    for (const char *root :
         {"C:\\msys64\\ucrt64\\bin", "C:\\msys64\\mingw64\\bin"})
      if (fs::is_regular_file(fs::path(root) / "g++.exe", ec))
        PushCandidate(out, seen, (fs::path(root) / "g++.exe").string(), {},
                      "msys2");
#elif defined(__APPLE__)
    // /usr/bin/{c++,clang++,g++} are xcrun shims: without the Command Line
    // Tools they pop up an "install developer tools" dialog instead of
    // compiling. Take the real clang++ from a toolchain that exists, and
    // still accept compilers elsewhere on PATH (Homebrew LLVM, ...).
    for (const char *real :
         {"/Library/Developer/CommandLineTools/usr/bin/clang++",
          "/Applications/Xcode.app/Contents/Developer/Toolchains/"
          "XcodeDefault.xctoolchain/usr/bin/clang++"})
      if (fs::is_regular_file(real, ec))
        PushCandidate(out, seen, real, {}, "xcode");
    for (const auto &p : FindOnPath({"clang++", "c++", "g++"}))
      if (fs::path(p).parent_path() != "/usr/bin")
        PushCandidate(out, seen, p, {}, "system");
#else
    for (const auto &p : FindOnPath({"c++", "g++", "clang++"}))
      PushCandidate(out, seen, p, {}, "system");
#endif
  };

#ifdef __APPLE__
  // macOS: the host is libc++ either way. Prefer the native Apple clang
  // (same libc++ as the editor, no download); Zig is the fallback for
  // machines without the Command Line Tools.
  addBaked();
  addSystem();
  addBundledZig();
  addInstalledZig();
  addPathZig();
  return out;
#endif
  if (HostUsesLibcxx()) {
    // Prefer bundled / installed / PATH Zig & baked compiler on libc++ hosts,
    // while still probing Clang/C++ candidates safely via Base Test Program.
    addBaked();
    addBundledZig();
    addInstalledZig();
    addPathZig();
    addSystem();
  } else {
    // Host built with GCC/libstdc++: check configured/system GCC first, then
    // Zig if any custom host supports it (Base Test Program enforces ABI).
    addBaked();
    addSystem();
    addBundledZig();
    addInstalledZig();
    addPathZig();
  }
  return out;
}

std::string CompilerVersionLine(const ScriptCompileOptions &options) {
  std::vector<std::string> args = BuildCompilerPrefix(options);
  if (IsZigScriptCompiler(options) && args.size() >= 2 && args[1] == "c++") {
    args = {args[0], "version"};
  } else {
    args.push_back("--version");
  }
  std::error_code ec;
  const fs::path logDir = UserDataRoot() / "cache";
  fs::create_directories(logDir, ec);
  const fs::path log =
      logDir / ("ver-" + std::to_string(NewObjectId()) + ".log");
  std::string err;
  const int code = RunCommandToLog(args, log, err);
  std::string text;
  if (code == 0) {
    text = ReadLog(log);
    const size_t nl = text.find_first_of("\r\n");
    if (nl != std::string::npos)
      text.resize(nl);
  }
  fs::remove(log, ec);
  return text;
}
} // namespace

bool ParseCompilerCommand(const std::string &command, std::string &program,
                          std::vector<std::string> &args) {
  program.clear();
  args.clear();
  std::vector<std::string> tokens;
  size_t i = 0;
  const size_t n = command.size();
  while (i < n) {
    while (i < n && std::isspace(static_cast<unsigned char>(command[i])))
      ++i;
    if (i >= n)
      break;
    std::string tok;
    bool quoted = false;
    char quote = '\0';
    while (i < n) {
      const char ch = command[i];
      if (quoted) {
        if (ch == quote) {
          quoted = false;
        } else {
          tok += ch;
        }
      } else if (ch == '"' || ch == '\'') {
        quoted = true;
        quote = ch;
      } else if (std::isspace(static_cast<unsigned char>(ch))) {
        break;
      } else {
        tok += ch;
      }
      ++i;
    }
    if (!tok.empty())
      tokens.push_back(std::move(tok));
  }
  if (tokens.empty())
    return false;
  program = std::move(tokens.front());
  for (size_t k = 1; k < tokens.size(); ++k)
    args.push_back(std::move(tokens[k]));
  return true;
}

std::string FormatCompilerCommand(const ScriptCompileOptions &options) {
  const auto args = BuildCompilerPrefix(options);
  std::string out;
  for (const auto &a : args) {
    if (!out.empty())
      out += ' ';
    if (a.find(' ') != std::string::npos)
      out += '"' + a + '"';
    else
      out += a;
  }
  return out;
}

std::string HostScriptAbiName() {
#if defined(_LIBCPP_VERSION)
  return "libc++";
#else
  return "libstdc++";
#endif
}

bool HostUsesLibcxx() {
#if defined(_LIBCPP_VERSION)
  return true;
#else
  return false;
#endif
}

bool ProbeScriptCompiler(const ScriptCompileOptions &inOptions,
                         std::string &error, std::string *summary) {
  error.clear();
#ifdef __ANDROID__
  (void)inOptions;
  (void)summary;
  error = "Script compiler probing runs on desktop hosts only.";
  return false;
#else
  const fs::path sdk =
      inOptions.sdkInclude.empty() ? ResolveSdkIncludeDir() : inOptions.sdkInclude;
  if (sdk.empty() || !fs::exists(sdk / "core_engine/core/Component.hpp")) {
    error = "Engine script SDK not found (core_engine/core/Component.hpp).";
    return false;
  }
  const std::string resolved = ResolveExecutablePath(inOptions.compiler);
  if (resolved.empty()) {
    error = "Compiler executable not found: " + inOptions.compiler;
    return false;
  }
  const fs::path root =
      UserDataRoot() / "cache" / ("probe-" + std::to_string(NewObjectId()));
  struct Cleanup {
    fs::path dir;
    ~Cleanup() {
      std::error_code ec;
      fs::remove_all(dir, ec);
    }
  } cleanup{root};

  std::error_code ec;
  fs::create_directories(root / "assets/scripts", ec);
  if (ec) {
    error = "Cannot create compiler probe workspace: " + ec.message();
    return false;
  }
  {
    std::ofstream hpp(root / "assets/scripts/IlmeeeBaseProbe.hpp");
    hpp << "#pragma once\n"
           "#include <core_engine/core/Component.hpp>\n"
           "#include <string>\n"
           "class IlmeeeBaseProbe : public Component {\n"
           "public:\n"
           "  float speed = 1.0f;\n"
           "  std::string label = \"ok\";\n"
           "  void DescribeProperties(ScriptProperties &p) override {\n"
           "    p.Field(\"Speed\", speed);\n"
           "    p.Field(\"Label\", label);\n"
           "  }\n"
           "  void Start() override {\n"
           "    Log(\"probe:\" + std::to_string(42));\n"
           "  }\n"
           "  void Update(float dt) override {\n"
           "    if (dt < 0.0f) throw std::runtime_error(\"probe-boom\");\n"
           "  }\n"
           "};\n";
    std::ofstream cpp(root / "assets/scripts/IlmeeeBaseProbe.cpp");
    cpp << "#include \"IlmeeeBaseProbe.hpp\"\n"
           "#include <stdexcept>\n";
  }

  ScriptCompileOptions probeOpts = inOptions;
  probeOpts.project = root;
  probeOpts.sdkInclude = sdk;
  probeOpts.cache = root / "out";
  probeOpts.compiler = resolved;

  const CompiledScript compiled =
      CompileNativeScript(probeOpts, "assets/scripts/IlmeeeBaseProbe.cpp");
  if (!compiled.ok) {
    error = compiled.diagnostics.empty()
                ? "Base test program failed to compile."
                : compiled.diagnostics;
    return false;
  }

  void *lib = dlopen(compiled.library.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    error = std::string("Base test module load failed: ") + dlerror();
    return false;
  }
  struct LibClose {
    void *h;
    ~LibClose() {
      if (h)
        dlclose(h);
    }
  } libGuard{lib};

  auto apiFn = reinterpret_cast<unsigned (*)()>(dlsym(lib, "ilmeee_script_api"));
  auto abiFn = reinterpret_cast<uint64_t (*)()>(dlsym(lib, "ilmeee_script_abi"));
  auto createFn = reinterpret_cast<Component *(*)()>(dlsym(lib, "ilmeee_script_create"));
  auto destroyFn =
      reinterpret_cast<void (*)(Component *)>(dlsym(lib, "ilmeee_script_destroy"));
  auto describeFn = reinterpret_cast<int (*)(Component *, ScriptProperties *, char *, size_t)>(
      dlsym(lib, "ilmeee_script_describe"));
  auto callFn = reinterpret_cast<int (*)(Component *, int, float, uint64_t,
                                         const script::HostApi *, char *, size_t)>(
      dlsym(lib, "ilmeee_script_call"));

  if (!apiFn || !abiFn || !createFn || !destroyFn || !describeFn || !callFn) {
    error = "Base test module is missing required engine entry points.";
    return false;
  }
  if (apiFn() != script::kApiVersion) {
    error = "Base test API version mismatch.";
    return false;
  }
  if (abiFn() != script::kComponentAbi) {
    std::ostringstream oss;
    oss << "C++ ABI mismatch with " << HostScriptAbiName()
        << " engine/IlmeeePlayer (host=0x" << std::hex << script::kComponentAbi
        << ", compiled=0x" << abiFn() << ")";
    error = oss.str();
    return false;
  }

  Component *instance = createFn();
  if (!instance) {
    error = "Base test module failed to instantiate probe component.";
    return false;
  }
  struct CompGuard {
    Component *c;
    void (*destroy)(Component *);
    ~CompGuard() {
      if (c && destroy)
        destroy(c);
    }
  } compGuard{instance, destroyFn};

  script::HostApi host{};
  std::string logOut;
  host.context = &logOut;
  host.log = [](void *ctx, const char *msg) {
    if (ctx && msg)
      *static_cast<std::string *>(ctx) += msg;
  };
  instance->Bind(&host, 1);

  char errBuf[512]{};
  ScriptProperties props;
  if (describeFn(instance, &props, errBuf, sizeof errBuf) != 0 ||
      props.fields.size() != 2) {
    error = std::string("Base test DescribeProperties failed: ") + errBuf;
    return false;
  }
  if (callFn(instance, 2, 0.0f, 0, &host, errBuf, sizeof errBuf) != 0 ||
      logOut != "probe:42") {
    error = std::string("Base test Start() failed: ") +
            (errBuf[0] ? errBuf : logOut);
    return false;
  }
  errBuf[0] = '\0';
  if (callFn(instance, 3, -1.0f, 0, &host, errBuf, sizeof errBuf) == 0 ||
      std::string(errBuf).find("probe-boom") == std::string::npos) {
    error = std::string("Base test exception trampoline failed: ") + errBuf;
    return false;
  }

  if (summary) {
    const std::string ver = CompilerVersionLine(probeOpts);
    *summary = DetectCompilerKind(probeOpts) +
               (ver.empty() ? "" : " (" + ver + ")");
  }
  return true;
#endif
}

bool SetupZigToolchain(std::filesystem::path &outZigExe, std::string &error,
                       const std::function<void(const std::string &)> &log) {
  outZigExe.clear();
  error.clear();
#ifdef __ANDROID__
  (void)log;
  error = "Zig toolchain setup is desktop-only.";
  return false;
#else
  std::error_code ec;
  const fs::path installed = InstalledZigPath();
  if (fs::is_regular_file(installed, ec)) {
    outZigExe = installed;
    return true;
  }

  const char *envUrl = std::getenv("ILMEEE_ZIG_ARCHIVE_URL");
  const char *envSha = std::getenv("ILMEEE_ZIG_ARCHIVE_SHA256");
  const std::string url = (envUrl && *envUrl) ? std::string(envUrl) : kZigUrl;
  const bool customUrl = envUrl && *envUrl;
  const std::string expectedSha =
      (envSha && *envSha) ? LowerAscii(envSha)
                          : (customUrl ? std::string() : kZigSha256);

  if (url.empty()) {
    error = "No prebuilt Zig download is configured for this CPU architecture.";
    return false;
  }
  const std::string curlExe = ResolveExecutablePath("curl");
  if (curlExe.empty()) {
    error = "curl is required to download Zig (" + url + ").";
    return false;
  }

  const fs::path baseDir = UserDataRoot() / "toolchains" / "zig";
  const fs::path stage = baseDir / (".setup-" + std::to_string(NewObjectId()));
  struct Cleanup {
    fs::path dir;
    ~Cleanup() {
      std::error_code e;
      fs::remove_all(dir, e);
    }
  } cleanup{stage};
  fs::create_directories(stage, ec);
  if (ec) {
    error = "Cannot create Zig staging directory: " + ec.message();
    return false;
  }

  const bool isZip = url.size() >= 4 &&
                     LowerAscii(url.substr(url.size() - 4)) == ".zip";
  const fs::path archive = stage / (isZip ? "zig.zip" : "zig.tar.xz");
  const fs::path logFile = stage / "setup.log";

  if (log)
    log("[INFO] [Scripts] Downloading built-in Zig " + std::string(kZigVersion) +
        " compiler...");
  std::string startErr;
  const int dlCode = RunCommandToLog(
      {curlExe, "-fL", "-sS", "--max-time", "300", "-o", archive.string(), url},
      logFile, startErr);
  if (dlCode != 0 || !fs::is_regular_file(archive, ec)) {
    error = "Failed to download Zig from " + url + ": " +
            (startErr.empty() ? ReadLog(logFile) : startErr);
    return false;
  }

  if (!expectedSha.empty()) {
    std::string actualSha;
    if (!Sha256File(archive, actualSha, error))
      return false;
    if (actualSha != expectedSha) {
      error = "Downloaded Zig archive SHA-256 mismatch (expected " +
              expectedSha + ", got " + actualSha + ").";
      return false;
    }
  }

  if (log)
    log("[INFO] [Scripts] Extracting Zig " + std::string(kZigVersion) + "...");
  const fs::path extractDir = stage / "extract";
  fs::create_directories(extractDir, ec);
  int exCode = -1;
  std::string tarExe = ResolveExecutablePath("tar");
  if (!tarExe.empty()) {
    exCode = RunCommandToLog(
        {tarExe, "-xf", archive.string(), "-C", extractDir.string()}, logFile,
        startErr);
  }
#ifdef _WIN32
  if (exCode != 0 && isZip) {
    const std::string psExe = ResolveExecutablePath("powershell.exe");
    if (!psExe.empty()) {
      const std::string psCmd =
          "Expand-Archive -LiteralPath '" + archive.string() +
          "' -DestinationPath '" + extractDir.string() + "' -Force";
      exCode = RunCommandToLog({psExe, "-NoProfile", "-Command", psCmd},
                               logFile, startErr);
    }
  }
#endif
  if (exCode != 0) {
    error = "Failed to extract Zig archive: " +
            (startErr.empty() ? ReadLog(logFile) : startErr);
    return false;
  }

#ifdef _WIN32
  const char *zigName = "zig.exe";
#else
  const char *zigName = "zig";
#endif
  fs::path extractedRoot;
  if (fs::is_regular_file(extractDir / zigName, ec)) {
    extractedRoot = extractDir;
  } else {
    for (const auto &entry : fs::directory_iterator(extractDir, ec)) {
      if (entry.is_directory(ec) &&
          fs::is_regular_file(entry.path() / zigName, ec)) {
        extractedRoot = entry.path();
        break;
      }
    }
  }
  if (extractedRoot.empty()) {
    error = "Extracted Zig archive does not contain '" + std::string(zigName) +
            "'.";
    return false;
  }

#ifndef _WIN32
  fs::permissions(extractedRoot / zigName,
                  fs::perms::owner_exec | fs::perms::group_exec |
                      fs::perms::others_exec,
                  fs::perm_options::add, ec);
#endif
  fs::create_directories(installed.parent_path().parent_path(), ec);
  const fs::path targetDir = installed.parent_path();
  fs::remove_all(targetDir, ec);
  fs::rename(extractedRoot, targetDir, ec);
  if (ec || !fs::is_regular_file(installed, ec)) {
    error = "Failed to install Zig into " + targetDir.string() + ": " +
            ec.message();
    return false;
  }
  outZigExe = installed;
  return true;
#endif
}

ScriptToolchainStatus ResolveScriptToolchain(
    const fs::path &project, ScriptCompileOptions &outOptions,
    bool allowAutoSetup, const std::function<void(const std::string &)> &log,
    bool forceReprobe) {
  ScriptToolchainStatus status;
  status.hostAbi = HostUsesLibcxx() ? "libc++ (Zig/Clang)" : "libstdc++ (GCC)";
  outOptions.project = project;
  outOptions.cache = project / ".ilmeee/native-scripts";
  outOptions.sdkInclude = ResolveSdkIncludeDir();

  if (outOptions.sdkInclude.empty()) {
    status.state = ScriptToolchainState::Unavailable;
    status.error = "Engine script SDK headers not found.";
    return status;
  }

  const auto candidates = DiscoverCompilerCandidates();
  std::string lastError;
  for (const auto &cand : candidates) {
    ScriptCompileOptions trial = outOptions;
    trial.compiler = cand.compiler;
    trial.compilerArgs = cand.args;

    std::string summary;
    bool ok = false;
    bool fromCache = false;
    if (!forceReprobe && CheckProbeCache(trial, summary)) {
      ok = true;
      fromCache = true;
    } else {
      if (log)
        log("[INFO] [Scripts] Testing compiler compatibility: " +
            FormatCompilerCommand(trial));
      std::string probeErr;
      ok = ProbeScriptCompiler(trial, probeErr, &summary);
      if (ok) {
        WriteProbeCache(trial, summary);
      } else {
        lastError = probeErr;
      }
    }
    if (ok) {
      outOptions.compiler = trial.compiler;
      outOptions.compilerArgs = trial.compilerArgs;
      status.state = ScriptToolchainState::Ready;
      status.compiler = trial.compiler;
      status.compilerArgs = trial.compilerArgs;
      status.compilerKind = DetectCompilerKind(trial);
      status.summary = summary;
      status.cached = fromCache;
      status.bundledZig = cand.bundledZig;
      status.isZig = IsZigScriptCompiler(trial);
      return status;
    }
  }

  // Only attempt Zig auto-setup if host uses libc++ OR a custom Zig URL test
  // explicitly overrides the archive and host supports Zig ABI.
  const bool explicitEnvOverride = [] {
    const char *e = std::getenv("ILMEEE_SCRIPT_CXX");
    return e && *e;
  }();
  if (allowAutoSetup && !explicitEnvOverride && HostUsesLibcxx()) {
    fs::path zigExe;
    std::string setupErr;
    if (SetupZigToolchain(zigExe, setupErr, log)) {
      ScriptCompileOptions zigOpts = outOptions;
      zigOpts.compiler = zigExe.string();
      zigOpts.compilerArgs = {"c++"};
      std::string summary, probeErr;
      if (log)
        log("[INFO] [Scripts] Verifying installed Zig with base test program...");
      if (ProbeScriptCompiler(zigOpts, probeErr, &summary)) {
        WriteProbeCache(zigOpts, summary);
        outOptions = std::move(zigOpts);
        status.state = ScriptToolchainState::Ready;
        status.compiler = outOptions.compiler;
        status.compilerArgs = outOptions.compilerArgs;
        status.compilerKind = "zig";
        status.summary = summary;
        status.isZig = true;
        return status;
      }
      lastError = probeErr;
    } else {
      lastError = setupErr;
    }
  } else if (allowAutoSetup && !HostUsesLibcxx() && lastError.empty()) {
    lastError =
        "No compatible " + status.hostAbi +
        " C++ compiler found. Note: this binary uses libstdc++, whereas Zig "
        "compiles libc++ (build the engine/IlmeeePlayer with Zig/libc++ or "
        "install GCC/MinGW g++).";
  } else if (!HostUsesLibcxx() && lastError.find("ABI mismatch") != std::string::npos) {
    lastError +=
        ". Note: this local binary was built with GCC libstdc++, so only a "
        "libstdc++ compiler matches it (use a Zig-built engine/IlmeeePlayer for "
        "built-in Zig scripting).";
  }

  status.state = ScriptToolchainState::Unavailable;
  status.error = lastError.empty()
                     ? "No compatible C++20 script compiler found."
                     : lastError;
  return status;
}

ScriptCompileOptions DefaultScriptCompileOptions(const fs::path &project) {
  ScriptCompileOptions options;
  options.project = project;
  options.cache = project / ".ilmeee/native-scripts";
  options.sdkInclude = ResolveSdkIncludeDir();
  const auto candidates = DiscoverCompilerCandidates();
  if (!candidates.empty()) {
    // Prefer a compiler that already passed the Base Test Program Probe cache,
    // else the top-priority candidate for this host ABI.
    options.compiler = candidates.front().compiler;
    options.compilerArgs = candidates.front().args;
    for (const auto &cand : candidates) {
      ScriptCompileOptions probe = options;
      probe.compiler = cand.compiler;
      probe.compilerArgs = cand.args;
      std::string dummy;
      if (CheckProbeCache(probe, dummy)) {
        options.compiler = cand.compiler;
        options.compilerArgs = cand.args;
        break;
      }
    }
  }
  return options;
}

ScriptCompileOptions AndroidScriptCompileOptions(const fs::path &project,
                                                 const fs::path &player,
                                                 const std::string &abi) {
  AndroidTriple(abi); // Validate before constructing any paths.
  auto options = DefaultScriptCompileOptions(project);
  options.compilerArgs.clear();
  const auto metadata = player / ("script-toolchain-" + abi + ".json");
  std::ifstream input(metadata);
  if (!input)
    throw std::runtime_error("Android player has no native-script toolchain for " + abi +
                             ". Rebuild it with scripts/android/build-player.sh.");
  const auto config = nlohmann::json::parse(input);
  if (config.at("schema").get<int>() != 1 ||
      config.at("abi").get<std::string>() != abi ||
      config.at("stl").get<std::string>() != "c++_shared")
    throw std::runtime_error("Incompatible Android script toolchain; rebuild the Android player.");
  options.compiler = config.at("compiler").get<std::string>();
  options.androidAbi = abi;
  options.androidApi = config.at("api").get<int>();
  if (options.androidApi != 26)
    throw std::runtime_error("Android script API must match the APK minSdk (26); rebuild the player.");
  if (!fs::is_regular_file(options.compiler))
    throw std::runtime_error("Player's Android NDK compiler is missing: " + options.compiler +
                             ". Restore that NDK or rebuild the Android player.");
  const auto snapshot = player / "script-sdk" / abi;
  const auto current = options.sdkInclude;
  if (!fs::is_directory(current / "core_engine/script"))
    throw std::runtime_error("Current engine script SDK not found.");
  std::vector<fs::path> headers = {"core_engine/core/Component.hpp", "core_engine/NativeScriptTypes.hpp"};
  for (const auto &entry : fs::recursive_directory_iterator(current / "core_engine/script"))
    if (entry.is_regular_file()) headers.push_back(entry.path().lexically_relative(current));
  for (const auto &header : headers)
    if (!fs::is_regular_file(snapshot / header) ||
        ReadFile(current / header) != ReadFile(snapshot / header))
      throw std::runtime_error("Android player script SDK is outdated (" + header.generic_string() +
                               "); rebuild with scripts/android/build-player.sh.");
  options.sdkInclude = snapshot;
  options.cache = project / ".ilmeee/native-scripts-android" / abi;
  return options;
}

std::vector<std::string> DiscoverNativeScripts(const fs::path &project) {
  std::vector<std::string> sources;
  std::error_code ec;
  const auto root = fs::weakly_canonical(project, ec);
  const auto scripts = root / "assets/scripts";
  if (ec || !fs::is_directory(scripts, ec))
    return sources;
  fs::recursive_directory_iterator it(
      scripts, fs::directory_options::skip_permission_denied, ec),
      end;
  for (; !ec && it != end; it.increment(ec)) {
    std::error_code itemError;
    if (!it->is_regular_file(itemError) || it->path().extension() != ".cpp")
      continue;
    const auto source = fs::weakly_canonical(it->path(), itemError);
    auto header = source;
    header.replace_extension(".hpp");
    header = fs::weakly_canonical(header, itemError);
    if (!itemError && Inside(root, source) && Inside(root, header) &&
        fs::is_regular_file(header, itemError))
      sources.push_back(source.lexically_relative(root).generic_string());
  }
  std::sort(sources.begin(), sources.end());
  return sources;
}

bool WriteScriptCompilationDatabase(const ScriptCompileOptions &options,
                                    std::string &error) {
  try {
    const auto file = options.project / "compile_commands.json";
    nlohmann::json entries = nlohmann::json::array();
    std::ifstream old(file);
    if (old) {
      entries = nlohmann::json::parse(old, nullptr, false);
      if (!entries.is_array()) {
        error = "Existing compile_commands.json is invalid; left unchanged.";
        return false;
      }
    }
    const auto sources = DiscoverNativeScripts(options.project);
    std::set<std::string> current;
    for (const auto &source : sources)
      current.insert(fs::absolute(options.project / source).string());
    nlohmann::json merged = nlohmann::json::array();
    for (const auto &entry : entries)
      if (entry.is_object() && !current.contains(entry.value("file", "")))
        merged.push_back(entry);
    const auto prefix = BuildCompilerPrefix(options);
    for (const auto &source : sources) {
      const auto path = fs::absolute(options.project / source).string();
      auto args = prefix;
      args.insert(args.end(), {"-std=c++20", "-fPIC", "-DILMEEE_SCRIPT_BUILD",
                               "-I", options.sdkInclude.string(), "-c", path});
      merged.push_back({{"directory", fs::absolute(options.project).string()},
                        {"file", path},
                        {"arguments", std::move(args)}});
    }
    old.close();
    std::ofstream output(file);
    output << merged.dump(2) << '\n';
    output.close();
    if (!output) {
      error = "Cannot write compile_commands.json";
      return false;
    }
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

CompiledScript CompileNativeScript(const ScriptCompileOptions &options,
                                   const std::string &source) {
  CompiledScript result;
  result.source = source;
  result.className = fs::path(source).stem().string();
#ifdef __ANDROID__
  result.diagnostics = "Compile project scripts on the desktop with the Android NDK, not on the device.";
  return result;
#else
  try {
    if (!options.androidAbi.empty()) AndroidTriple(options.androidAbi);
    result.diagnostics = ValidateScriptName(result.className);
    if (!result.diagnostics.empty())
      return result;
    const auto root = fs::canonical(options.project);
    const auto path = fs::canonical(root / source);
    auto header = path;
    header.replace_extension(".hpp");
    if (!Inside(root, path) || !Inside(root, fs::canonical(header))) {
      result.diagnostics = "Script files must be inside the project.";
      return result;
    }
    if (!fs::exists(options.sdkInclude / "core_engine/core/Component.hpp")) {
      result.diagnostics =
          "Engine script SDK not found. Install the public engine headers.";
      return result;
    }
    const auto build = options.cache /
                       (result.className + "-" + std::to_string(NewObjectId()));
    fs::create_directories(build);
    const auto wrapper = build / "factory.cpp";
    std::ofstream output(wrapper);
    // A source holds either a Component or a ScriptableObject; the wrapper
    // exports factories plus noexcept trampolines so std::exception is always
    // caught inside this module even when statically linked to libc++ / libstdc++.
    const auto &name = result.className;
    output << "#include \"" << name << ".hpp\"\n"
           << "#include <cstdio>\n#include <exception>\n"
           << "#include <string_view>\n#include <type_traits>\n"
           << "#ifdef _WIN32\n#define ILMEEE_EXPORT __declspec(dllexport)\n"
           << "#else\n#define ILMEEE_EXPORT __attribute__((visibility(\"default\")))\n"
           << "#endif\n"
           << "constexpr bool kIsAsset = std::is_base_of_v<ScriptableObject, "
           << name << ">;\n"
           << "static_assert(std::is_base_of_v<Component, " << name
           << "> || kIsAsset, \"Script class must derive from Component or "
              "ScriptableObject\");\n"
           << "static_assert(!(std::is_base_of_v<Component, " << name
           << "> && kIsAsset), \"A class cannot be both a Component and a "
              "ScriptableObject\");\n"
           << "static_assert(std::is_default_constructible_v<" << name
           << ">, \"Script class needs a public default constructor\");\n"
           << "static_assert(!std::is_abstract_v<" << name
           << ">, \"Script class cannot be abstract\");\n"
           << "template <class T> constexpr bool NamedAsset() {\n"
           << "  if constexpr (requires { T::kAssetClass; })\n"
           << "    return std::string_view(T::kAssetClass) == \"" << name
           << "\";\n  else\n    return false;\n}\n"
           << "static_assert(!kIsAsset || NamedAsset<" << name
           << ">(), \"A ScriptableObject needs ILMEEE_SCRIPTABLE_OBJECT("
           << name << ") in its class body\");\n"
           << "template <class T, class B> B *Make() {\n"
           << "  if constexpr (std::is_base_of_v<B, T>) return new T();\n"
           << "  else return nullptr;\n}\n"
           << "static void CopyErr(const char *msg, char *err, size_t cap) {\n"
           << "  if (err && cap) std::snprintf(err, cap, \"%s\", msg ? msg : \"unknown exception\");\n"
           << "}\n"
           << "extern \"C\" ILMEEE_EXPORT unsigned "
              "ilmeee_script_api() { return ilmeee::script::kApiVersion; }\n"
           << "extern \"C\" ILMEEE_EXPORT uint64_t "
              "ilmeee_script_abi() { return ilmeee::script::kComponentAbi; }\n"
           << "extern \"C\" ILMEEE_EXPORT unsigned "
              "ilmeee_script_kind() { return kIsAsset ? 1u : 0u; }\n"
           << "extern \"C\" ILMEEE_EXPORT "
              "Component* ilmeee_script_create() { return Make<"
           << name << ", Component>(); }\n"
           << "extern \"C\" ILMEEE_EXPORT void "
              "ilmeee_script_destroy(Component* value) { delete value; }\n"
           << "extern \"C\" ILMEEE_EXPORT "
              "ScriptableObject* ilmeee_asset_create() { return Make<"
           << name << ", ScriptableObject>(); }\n"
           << "extern \"C\" ILMEEE_EXPORT void "
              "ilmeee_asset_destroy(ScriptableObject* value) { delete value; }\n"
           << "extern \"C\" ILMEEE_EXPORT int ilmeee_script_describe("
              "Component* value, ScriptProperties* out, char* err, size_t cap) {\n"
           << "  try {\n"
           << "    if (value && out) value->DescribeProperties(*out);\n"
           << "    return 0;\n"
           << "  } catch (const std::exception& e) { CopyErr(e.what(), err, cap); return 1; }\n"
           << "  catch (...) { CopyErr(\"unknown exception\", err, cap); return 1; }\n"
           << "}\n"
           << "extern \"C\" ILMEEE_EXPORT int ilmeee_asset_describe("
              "ScriptableObject* value, ScriptProperties* out, char* err, size_t cap) {\n"
           << "  try {\n"
           << "    if (value && out) value->DescribeProperties(*out);\n"
           << "    return 0;\n"
           << "  } catch (const std::exception& e) { CopyErr(e.what(), err, cap); return 1; }\n"
           << "  catch (...) { CopyErr(\"unknown exception\", err, cap); return 1; }\n"
           << "}\n"
           << "extern \"C\" ILMEEE_EXPORT int ilmeee_script_call("
              "Component* value, int op, float dt, uint64_t otherId, "
              "const ilmeee::script::HostApi* host, char* err, size_t cap) {\n"
           << "  try {\n"
           << "    if (!value) return 0;\n"
           << "    switch (op) {\n"
           << "    case 0: value->Awake(); break;\n"
           << "    case 1: value->OnEnable(); break;\n"
           << "    case 2: value->Start(); break;\n"
           << "    case 3: value->Update(dt); value->TickCoroutines(dt); break;\n"
           << "    case 4: value->OnDisable(); break;\n"
           << "    case 5: value->OnDestroy(); break;\n"
           << "    case 6: value->OnTriggerEnter({otherId, host}); break;\n"
           << "    case 7: value->OnTriggerStay({otherId, host}); break;\n"
           << "    case 8: value->OnTriggerExit({otherId, host}); break;\n"
           << "    case 9: value->OnCollisionEnter({otherId, host}); break;\n"
           << "    case 10: value->OnCollisionStay({otherId, host}); break;\n"
           << "    case 11: value->OnCollisionExit({otherId, host}); break;\n"
           << "    case 12: {\n"
           << "      const char* m = host && host->messageText ? host->messageText(host->context, 0) : nullptr;\n"
           << "      const char* a = host && host->messageText ? host->messageText(host->context, 1) : nullptr;\n"
           << "      value->OnMessage(m ? m : \"\", a ? a : \"\", {otherId, host});\n"
           << "      break;\n"
           << "    }\n"
           << "    case 13: {\n"
           << "      const char* m = host && host->messageText ? host->messageText(host->context, 0) : nullptr;\n"
           << "      value->OnAnimationFinished(m ? m : \"\");\n"
           << "      break;\n"
           << "    }\n"
           << "    default: break;\n"
           << "    }\n"
           << "    return 0;\n"
           << "  } catch (const std::exception& e) { CopyErr(e.what(), err, cap); return 1; }\n"
           << "  catch (...) { CopyErr(\"unknown exception\", err, cap); return 1; }\n"
           << "}\n"
           << "extern \"C\" ILMEEE_EXPORT int ilmeee_asset_call("
              "ScriptableObject* value, int op, char* err, size_t cap) {\n"
           << "  try {\n"
           << "    if (value && op == 0) value->OnLoad();\n"
           << "    return 0;\n"
           << "  } catch (const std::exception& e) { CopyErr(e.what(), err, cap); return 1; }\n"
           << "  catch (...) { CopyErr(\"unknown exception\", err, cap); return 1; }\n"
           << "}\n";
    output.close();
    if (!output) {
      result.diagnostics = "Cannot write the script build wrapper.";
      return result;
    }

    const std::string resolvedCompiler = ResolveExecutablePath(options.compiler);
    const bool isZig = IsZigScriptCompiler(options);
    ScriptCompileOptions effective = options;
    if (!resolvedCompiler.empty())
      effective.compiler = resolvedCompiler;
    std::vector<std::string> args = BuildCompilerPrefix(effective);
    const auto log = build / "compiler.log";

#if defined(_WIN32)
    if (resolvedCompiler.empty()) {
      result.diagnostics =
          "No compatible C++ compiler found for project scripts. Run built-in "
          "Zig setup in the Inspector, install MSYS2 UCRT64 g++, or set "
          "ILMEEE_SCRIPT_CXX.";
      return result;
    }
    result.library = build / "component.dll";
    args.insert(args.end(),
                {"-Wall", "-Wextra", "-Werror=overloaded-virtual",
                 "-std=c++20", "-DILMEEE_SCRIPT_BUILD", "-shared", "-g"});
    if (!isZig) {
      // MinGW g++ needs static runtime DLL folding so no libstdc++/libgcc DLLs are needed.
      args.push_back("-static-libgcc");
      args.push_back("-static-libstdc++");
    }
    args.insert(args.end(),
                {"-I", options.sdkInclude.string(), "-I",
                 path.parent_path().string(), path.string(), wrapper.string(),
                 "-o", result.library.string()});
#else
    if (resolvedCompiler.empty()) {
      result.diagnostics =
          "C++ compiler not found: " + options.compiler +
          ". Setup built-in Zig or install a compatible compiler.";
      return result;
    }
    result.library = build / "component.so";
    if (!options.androidAbi.empty()) {
      if (options.androidApi < 26 || options.androidApi > 100)
        throw std::runtime_error("Invalid Android script API level.");
      args.push_back("--target=" + AndroidTriple(options.androidAbi) +
                     std::to_string(options.androidApi));
      args.push_back("-O2");
      args.push_back("-stdlib=libc++");
      args.push_back("-nostdlib++");
      args.push_back("-Wl,-z,max-page-size=16384");
    }
#ifdef __APPLE__
    // Mach-O: undefined symbols are already a link error (the -z defs of
    // ELF), and the loader's "$ORIGIN" is @loader_path. The file keeps the
    // .so name the editor, player and game builder expect; dlopen does not
    // care about the extension. No -z nodelete: dyld runs a dylib's exit
    // handlers on dlclose (__cxa_finalize), so a static libc++ (Zig) is safe.
    const bool machO = options.androidAbi.empty();
#else
    const bool machO = false;
#endif
    args.insert(args.end(),
                {"-Wall", "-Wextra", "-Werror=overloaded-virtual",
                 "-std=c++20", "-DILMEEE_SCRIPT_BUILD", "-shared", "-fPIC",
                 "-fvisibility=hidden", "-g"});
    if (machO) {
      args.insert(args.end(),
                  {"-Wl,-undefined,error", "-Wl,-rpath,@loader_path"});
    } else {
      args.insert(args.end(), {"-Wl,-z,defs", "-Wl,-rpath,$ORIGIN"});
    }
    if (!machO && options.androidAbi.empty() && (isZig || HostUsesLibcxx())) {
      // Static libc++.a inside script .so modules registers exit handlers that
      // dlclose does not remove; keeping the mapping avoids
      // __run_exit_handlers jumping into unmapped code at process exit. Keyed
      // on the host ABI too, so a wrapper we fail to recognise is still safe.
      args.push_back("-Wl,-z,nodelete");
    }
    args.insert(args.end(),
                {"-I", options.sdkInclude.string(), "-I",
                 path.parent_path().string(), path.string(), wrapper.string(),
                 "-o", result.library.string()});
    if (!options.androidAbi.empty()) {
      // One shared libc++ for the player and all modules (no static STL copies).
      args.push_back("-lc++_shared");
    }
#endif
    std::string startError;
    const int code = RunCommandToLog(args, log, startError);
    if (code < 0) {
      result.diagnostics = "Cannot start C++ compiler " +
                           FormatCompilerCommand(effective) + ": " + startError;
      return result;
    }
    result.diagnostics = ReadLog(log);
    result.ok = code == 0;
    if (!result.ok && result.diagnostics.empty())
      result.diagnostics = "C++ compiler did not finish successfully.";
  } catch (const std::exception &e) {
    result.diagnostics = e.what();
  }
  return result;
#endif
}

struct NativeScripts::Module {
  void *library = nullptr;
  std::string className;
  bool isAsset = false; // ScriptableObject class instead of a Component
  Component *(*create)() = nullptr;
  void (*destroy)(Component *) = nullptr;
  ScriptableObject *(*createAsset)() = nullptr;
  void (*destroyAsset)(ScriptableObject *) = nullptr;
  int (*describe)(Component *, ScriptProperties *, char *, size_t) = nullptr;
  int (*describeAsset)(ScriptableObject *, ScriptProperties *, char *, size_t) = nullptr;
  int (*call)(Component *, int, float, uint64_t, const script::HostApi *, char *, size_t) = nullptr;
  int (*callAsset)(ScriptableObject *, int, char *, size_t) = nullptr;
  Component *prototype = nullptr;
  ScriptableObject *assetPrototype = nullptr;
  std::vector<ScriptValue> defaults;
  ~Module() {
    if (prototype && destroy)
      destroy(prototype);
    if (assetPrototype && destroyAsset)
      destroyAsset(assetPrototype);
    if (library)
      dlclose(library);
  }
};
struct NativeScripts::LoadedAsset {
  std::shared_ptr<Module> module; // keeps the library loaded
  ScriptableObject *object = nullptr;
  ~LoadedAsset() {
    if (object)
      module->destroyAsset(object);
  }
};
struct NativeScripts::Instance {
  std::shared_ptr<Module> module;
  Component *component = nullptr;
  uint64_t owner = 0;
  std::string className;
  bool failed = false;
  bool dead = false; // destroyed during Play, freed by FlushLifecycle
  ~Instance() {
    if (component)
      module->destroy(component);
  }
};
NativeScripts::NativeScripts() = default;
NativeScripts::~NativeScripts() {
  Stop();
  if (toolchainJob_.valid())
    toolchainJob_.wait();
  if (job_.valid())
    job_.wait();
}
bool NativeScripts::InvokeCall(Component *component,
                               const std::shared_ptr<Module> &module, int op,
                               float dt, uint64_t otherId,
                               std::string &error) const {
  if (!component || !module || !module->call) {
    error = "Missing script call entrypoint.";
    return false;
  }
  char err[1024]{};
  if (module->call(component, op, dt, otherId, &host_, err, sizeof err) != 0) {
    error = err[0] ? err : "unknown exception";
    return false;
  }
  return true;
}
bool NativeScripts::InvokeDescribe(const std::shared_ptr<Module> &module,
                                   Component *component,
                                   ScriptProperties &properties,
                                   std::string &error) const {
  if (!component || !module || !module->describe) {
    error = "Missing script describe entrypoint.";
    return false;
  }
  char err[1024]{};
  if (module->describe(component, &properties, err, sizeof err) != 0) {
    error = err[0] ? err : "unknown exception";
    return false;
  }
  return true;
}
bool NativeScripts::IsSettingUpToolchain() const {
  return toolchainJob_.valid();
}
ScriptToolchainStatus NativeScripts::ToolchainStatus() const {
  return toolchain_;
}
void NativeScripts::EnsureToolchainAsync(bool allowAutoSetup, bool forceReprobe) {
  if (toolchainJob_.valid())
    return;
  const fs::path project = options_.project;
  if (project.empty())
    return;
  toolchain_.hostAbi = HostUsesLibcxx() ? "libc++ (Zig/Clang)" : "libstdc++ (GCC)";
  toolchain_.state = installingZig_.load()
                         ? ScriptToolchainState::InstallingZig
                         : ScriptToolchainState::Probing;
  const auto logSink = log;
  toolchainJob_ = std::async(
      std::launch::async,
      [this, project, allowAutoSetup, forceReprobe, logSink] {
        ScriptCompileOptions resolved;
        auto forwardLog = [&](const std::string &line) {
          if (line.find("Downloading built-in Zig") != std::string::npos ||
              line.find("Extracting Zig") != std::string::npos)
            installingZig_.store(true);
          if (logSink)
            logSink(line);
        };
        auto status = ResolveScriptToolchain(project, resolved, allowAutoSetup,
                                             forwardLog, forceReprobe);
        installingZig_.store(false);
        return status;
      });
}
bool NativeScripts::EnsureToolchainSync(bool allowAutoSetup, std::string &error,
                                        bool forceReprobe) {
  error.clear();
  if (toolchainJob_.valid()) {
    toolchain_ = toolchainJob_.get();
    if (toolchain_.state == ScriptToolchainState::Ready) {
      options_.compiler = toolchain_.compiler;
      options_.compilerArgs = toolchain_.compilerArgs;
    }
  }
  if (!forceReprobe && toolchain_.state == ScriptToolchainState::Ready &&
      !options_.compiler.empty()) {
    return true;
  }
  ScriptCompileOptions resolved = options_;
  toolchain_ = ResolveScriptToolchain(options_.project, resolved,
                                      allowAutoSetup, log, forceReprobe);
  if (toolchain_.state == ScriptToolchainState::Ready) {
    options_.compiler = toolchain_.compiler;
    options_.compilerArgs = toolchain_.compilerArgs;
    return true;
  }
  error = toolchain_.error;
  return false;
}
bool NativeScripts::Configure(const ScriptCompileOptions &options) {
  if (options.project == options_.project &&
      options.sdkInclude == options_.sdkInclude)
    return false;
  Stop();
  if (toolchainJob_.valid())
    toolchainJob_.wait();
  if (job_.valid())
    job_.wait();
  modules_.clear();
  errors_.clear();
  options_ = options;
  sourceRevision_ = ScriptRevision(options.project);
  compileAfterToolchain_ = false;
  toolchain_ = {};
  toolchain_.hostAbi = HostUsesLibcxx() ? "libc++ (Zig/Clang)" : "libstdc++ (GCC)";
  if (options.project.empty())
    return true;

  const bool hasScripts = !DiscoverNativeScripts(options.project).empty();
  std::string cachedSummary;
  if (CheckProbeCache(options_, cachedSummary)) {
    toolchain_.state = ScriptToolchainState::Ready;
    toolchain_.compiler = options_.compiler;
    toolchain_.compilerArgs = options_.compilerArgs;
    toolchain_.compilerKind = DetectCompilerKind(options_);
    toolchain_.summary = cachedSummary;
    toolchain_.cached = true;
    toolchain_.isZig = IsZigScriptCompiler(options_);
    if (hasScripts)
      CompileAll();
  } else {
    compileAfterToolchain_ = hasScripts;
    EnsureToolchainAsync(true, false);
  }
  return true;
}
bool NativeScripts::IsCompiling() const {
  return job_.valid() || toolchainJob_.valid();
}
void NativeScripts::CompileAll() {
  if (options_.project.empty())
    return;
  if (active_) {
    if (log)
      log("[WARNING] [Scripts] Stop Play before compiling scripts.");
    return;
  }
  if (toolchainJob_.valid()) {
    compileAfterToolchain_ = true;
    return;
  }
  if (toolchain_.state != ScriptToolchainState::Ready) {
    std::string tcErr;
    if (!EnsureToolchainSync(true, tcErr, false)) {
      if (log && !tcErr.empty())
        log("[ERROR] [Scripts] " + tcErr);
      return;
    }
  }
  if (job_.valid()) {
    pending_ = true;
    return;
  }
  const auto options = options_;
  sourceRevision_ = ScriptRevision(options.project);
  jobProject_ = options.project.string();
  job_ = std::async(std::launch::async, [options] {
    std::vector<CompiledScript> results;
    std::string error;
    WriteScriptCompilationDatabase(options, error);
    for (const auto &source : DiscoverNativeScripts(options.project))
      results.push_back(CompileNativeScript(options, source));
    if (!error.empty())
      results.push_back({"compile_commands.json", "", error, {}, false});
    return results;
  });
  if (log)
    log("[INFO] [Scripts] Compiling project scripts...");
}
CompiledScript NativeScripts::CompileAndLoad(const std::string &source) {
  CompiledScript result;
  result.source = source;
  result.className = fs::path(source).stem().string();
  if (options_.project.empty()) {
    result.diagnostics = "No project is configured.";
    return result;
  }
  if (active_) {
    result.diagnostics = "Stop Play before compiling scripts.";
    return result;
  }
  std::string tcErr;
  if (!EnsureToolchainSync(true, tcErr, false)) {
    result.diagnostics = tcErr.empty()
                             ? "No compatible script compiler available."
                             : tcErr;
    errors_[source] = result.diagnostics;
    return result;
  }
  if (job_.valid()) {
    job_.wait();
    Poll();
  }
  std::string dbError;
  WriteScriptCompilationDatabase(options_, dbError);
  sourceRevision_ = ScriptRevision(options_.project);
  lastScan_ = std::chrono::steady_clock::now();
  result = CompileNativeScript(options_, source);
  std::string error = result.diagnostics;
  const bool ok = result.ok && Load(result, error);
  result.ok = ok;
  if (!ok)
    result.diagnostics = error;
  errors_[source] = ok ? "" : error;
  if (log)
    log(std::string(ok ? "[INFO] [Scripts] " : "[ERROR] [Scripts] ") + source +
        (ok ? ": compiled and validated" : ": compile failed\n" + error));
  return result;
}
void NativeScripts::Poll() {
  if (active_)
    return;
  if (toolchainJob_.valid()) {
    if (installingZig_.load())
      toolchain_.state = ScriptToolchainState::InstallingZig;
    if (toolchainJob_.wait_for(std::chrono::seconds(0)) !=
        std::future_status::ready)
      return;
    try {
      toolchain_ = toolchainJob_.get();
      if (toolchain_.state == ScriptToolchainState::Ready) {
        options_.compiler = toolchain_.compiler;
        options_.compilerArgs = toolchain_.compilerArgs;
        if (log)
          log("[INFO] [Scripts] Compiler ready: " + toolchain_.summary +
              (toolchain_.bundledZig ? " [bundled Zig]"
               : toolchain_.isZig    ? " [Zig]"
                                     : ""));
        if (compileAfterToolchain_ ||
            !DiscoverNativeScripts(options_.project).empty()) {
          compileAfterToolchain_ = false;
          CompileAll();
        }
      } else {
        compileAfterToolchain_ = false;
        if (log && !toolchain_.error.empty())
          log("[WARNING] [Scripts] Compiler probe: " + toolchain_.error);
      }
    } catch (const std::exception &e) {
      toolchain_.state = ScriptToolchainState::Unavailable;
      toolchain_.error = e.what();
      if (log)
        log(std::string("[ERROR] [Scripts] Toolchain check failed: ") +
            e.what());
    }
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (!options_.project.empty() && now - lastScan_ > std::chrono::seconds(1)) {
    lastScan_ = now;
    if (ScriptRevision(options_.project) != sourceRevision_)
      CompileAll();
  }
  if (!job_.valid() ||
      job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return;
  try {
    const auto results = job_.get();
    if (jobProject_ == options_.project.string()) {
      std::set<std::string> found;
      for (const auto &result : results) {
        found.insert(result.source);
        std::string error = result.diagnostics;
        const bool ok = result.ok && Load(result, error);
        errors_[result.source] = ok ? "" : error;
        if (log)
          log(std::string(ok ? "[INFO] [Scripts] " : "[ERROR] [Scripts] ") +
              result.source +
              (ok ? ": compiled and validated" : ": compile failed\n" + error));
      }
      std::erase_if(modules_, [&](const auto &entry) {
        return !found.contains(entry.first);
      });
      std::erase_if(errors_, [&](const auto &entry) {
        return !found.contains(entry.first);
      });
    }
  } catch (const std::exception &e) {
    if (log)
      log(std::string("[ERROR] [Scripts] ") + e.what());
  }
  if (pending_) {
    pending_ = false;
    CompileAll();
  }
}
bool NativeScripts::Load(const CompiledScript &result, std::string &error) {
  if (!result.ok) {
    error = result.diagnostics;
    return false;
  }
  auto module = std::make_shared<Module>();
  module->library = dlopen(result.library.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!module->library) {
    error = dlerror();
    return false;
  }
  auto api = reinterpret_cast<unsigned (*)()>(
      dlsym(module->library, "ilmeee_script_api"));
  auto abi = reinterpret_cast<uint64_t (*)()>(
      dlsym(module->library, "ilmeee_script_abi"));
  module->create = reinterpret_cast<Component *(*)()>(
      dlsym(module->library, "ilmeee_script_create"));
  module->destroy = reinterpret_cast<void (*)(Component *)>(
      dlsym(module->library, "ilmeee_script_destroy"));
  auto kind = reinterpret_cast<unsigned (*)()>(
      dlsym(module->library, "ilmeee_script_kind"));
  module->createAsset = reinterpret_cast<ScriptableObject *(*)()>(
      dlsym(module->library, "ilmeee_asset_create"));
  module->destroyAsset = reinterpret_cast<void (*)(ScriptableObject *)>(
      dlsym(module->library, "ilmeee_asset_destroy"));
  module->describe = reinterpret_cast<int (*)(Component *, ScriptProperties *,
                                              char *, size_t)>(
      dlsym(module->library, "ilmeee_script_describe"));
  module->describeAsset = reinterpret_cast<int (*)(ScriptableObject *,
                                                   ScriptProperties *, char *,
                                                   size_t)>(
      dlsym(module->library, "ilmeee_asset_describe"));
  module->call = reinterpret_cast<int (*)(Component *, int, float, uint64_t,
                                          const script::HostApi *, char *,
                                          size_t)>(
      dlsym(module->library, "ilmeee_script_call"));
  module->callAsset = reinterpret_cast<int (*)(ScriptableObject *, int, char *,
                                               size_t)>(
      dlsym(module->library, "ilmeee_asset_call"));
  if (!api || api() != script::kApiVersion || !abi ||
      abi() != script::kComponentAbi || !kind || !module->create ||
      !module->destroy || !module->createAsset || !module->destroyAsset ||
      !module->describe || !module->describeAsset || !module->call ||
      !module->callAsset) {
    error = "Script module has an incompatible engine API or compiler ABI. "
            "Recompile using the engine toolchain.";
    return false;
  }
  module->className = result.className;
  module->isAsset = kind() == 1;
  try {
    ScriptProperties properties;
    char callErr[1024]{};
    if (module->isAsset) {
      module->assetPrototype = module->createAsset();
      if (!module->assetPrototype) {
        error = "Script factory returned no ScriptableObject.";
        return false;
      }
      if (module->describeAsset(module->assetPrototype, &properties, callErr,
                                sizeof callErr) != 0) {
        error = callErr[0] ? callErr : "unknown exception";
        return false;
      }
    } else {
      module->prototype = module->create();
      if (!module->prototype) {
        error = "Script factory returned no component.";
        return false;
      }
      if (!InvokeDescribe(module, module->prototype, properties, error))
        return false;
    }
    if (properties.fields.size() > 1024) {
      error = "A component may expose at most 1024 fields.";
      return false;
    }
    std::set<std::string> names;
    for (const auto &field : properties.fields) {
      if (!field.value || field.name.empty() || field.name.size() > 256 ||
          !names.insert(field.name).second) {
        error = "Exposed script fields must have unique non-empty names.";
        return false;
      }
      if (!ValidField(field)) {
        error = "Field '" + field.name + "' has an unsupported type.";
        return false;
      }
      const auto value = ReadProperty(field);
      if (!Finite(value)) {
        error = "Exposed float and Vec3 defaults must be finite, and lists "
                "may hold at most " +
                std::to_string(kMaxScriptListItems) + " items.";
        return false;
      }
      module->defaults.push_back(value);
    }
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  } catch (...) {
    error =
        "Unknown exception while constructing or inspecting the script class.";
    return false;
  }
  modules_[result.source] = std::move(module);
  errors_[result.source].clear();
  return true;
}
bool NativeScripts::Ready(const std::string &source) const {
  return modules_.contains(source) && Diagnostics(source).empty();
}
bool NativeScripts::IsAsset(const std::string &source) const {
  const auto it = modules_.find(source);
  return it != modules_.end() && it->second->isAsset;
}
std::vector<std::string> NativeScripts::AssetClasses() const {
  std::vector<std::string> sources;
  for (const auto &[source, module] : modules_)
    if (module->isAsset && Ready(source))
      sources.push_back(source);
  std::sort(sources.begin(), sources.end());
  return sources;
}
void NativeScripts::SetAssetRoot(const fs::path &root) { assetRoot_ = root; }
const ScriptableObject *NativeScripts::ResolveAsset(void *opaque,
                                                    const char *path,
                                                    const char *className) {
  auto *self = static_cast<NativeScripts *>(opaque);
  if (!self || !self->active_ || !path || !*path)
    return nullptr;
  const std::string key = fs::path(path).lexically_normal().generic_string();
  const auto warnOnce = [&](const std::string &message) {
    if (self->failedAssets_.insert(key).second && self->log)
      self->log("[WARNING] [Scripts] Asset " + key + ": " + message);
  };
  auto found = self->assets_.find(key);
  if (found == self->assets_.end()) {
    if (self->failedAssets_.contains(key))
      return nullptr;
    const fs::path root =
        self->assetRoot_.empty() ? self->options_.project : self->assetRoot_;
    std::error_code ec;
    const auto canonicalRoot = fs::weakly_canonical(root, ec);
    const auto file = fs::weakly_canonical(root / key, ec);
    if (ec || fs::path(key).is_absolute() || !Inside(canonicalRoot, file)) {
      warnOnce("path must be inside the project");
      return nullptr;
    }
    DataAssetFile data;
    if (!LoadDataAsset(file.string(), data)) {
      warnOnce("missing or not a valid .ilmeeeasset file");
      return nullptr;
    }
    const auto module = self->modules_.find(data.source);
    if (module == self->modules_.end() || !module->second->isAsset ||
        module->second->className != data.className ||
        !self->Ready(data.source)) {
      warnOnce("class " + data.className + " (" + data.source +
               ") is not a compiled ScriptableObject");
      return nullptr;
    }
    auto loaded = std::make_unique<LoadedAsset>();
    loaded->module = module->second;
    try {
      loaded->object = loaded->module->createAsset();
      if (!loaded->object)
        throw std::runtime_error("factory returned no object");
      loaded->object->BindHost(&self->host_);
      ScriptProperties properties;
      char callErr[1024]{};
      if (loaded->module->describeAsset(loaded->object, &properties, callErr,
                                        sizeof callErr) != 0)
        throw std::runtime_error(callErr[0] ? callErr : "unknown exception");
      ApplyProperties(properties, data.values, &self->host_);
      if (loaded->module->callAsset(loaded->object, 0, callErr,
                                    sizeof callErr) != 0)
        throw std::runtime_error(callErr[0] ? callErr : "unknown exception");
    } catch (const std::exception &e) {
      warnOnce(e.what());
      return nullptr;
    } catch (...) {
      warnOnce("unknown exception while loading");
      return nullptr;
    }
    found = self->assets_.emplace(key, std::move(loaded)).first;
  }
  const auto &loaded = *found->second;
  if (className && loaded.module->className != className) {
    if (self->log && self->failedAssets_.insert(key + "|" + className).second)
      self->log("[WARNING] [Scripts] Asset " + key + " is a " +
                loaded.module->className + ", not a " + className);
    return nullptr;
  }
  return loaded.object;
}
std::vector<std::string> NativeScripts::Sources() const {
  std::set<std::string> sources;
  for (const auto &[source, module] : modules_)
    sources.insert(source);
  for (const auto &[source, error] : errors_)
    if (fs::path(source).extension() == ".cpp")
      sources.insert(source);
  return {sources.begin(), sources.end()};
}
std::string NativeScripts::Diagnostics(const std::string &source) const {
  const auto it = errors_.find(source);
  return it == errors_.end() ? "" : it->second;
}
std::vector<ScriptValue>
NativeScripts::Properties(const NativeScriptBinding &binding) const {
  const auto it = modules_.find(binding.source);
  if (it == modules_.end())
    return binding.values;
  auto values = it->second->defaults;
  for (auto &value : values)
    for (const auto &stored : binding.values)
      if (SameScriptShape(value, stored)) {
        auto assetClass = std::move(value.assetClass);
        value = stored;
        value.assetClass = std::move(assetClass);
      }
  return values;
}
std::unique_ptr<NativeScripts::Instance>
NativeScripts::CreateInstance(uint64_t owner,
                              const NativeScriptBinding &binding) {
  if (!binding.enabled || detached_.contains(owner))
    return nullptr;
  const auto module = modules_.find(binding.source);
  if (module != modules_.end() && module->second->isAsset) {
    if (log)
      log("[WARNING] [Scripts] " + binding.className +
          " is a ScriptableObject, not a component; skipped.");
    return nullptr;
  }
  if (module == modules_.end() || !Ready(binding.source)) {
    if (log)
      log("[WARNING] [Scripts] " + binding.className +
          ": not running; compile this script first.");
    return nullptr;
  }
  auto instance = std::make_unique<Instance>();
  instance->module = module->second;
  instance->className = binding.className;
  try {
    instance->component = instance->module->create();
    if (!instance->component)
      throw std::runtime_error("Script factory returned no instance");
    instance->owner = owner;
    instance->component->Bind(&host_, owner);
    ScriptProperties properties;
    std::string callErr;
    if (!InvokeDescribe(instance->module, instance->component, properties,
                        callErr))
      throw std::runtime_error(callErr);
    ApplyProperties(properties, binding.values, &host_);
    if (!InvokeCall(instance->component, instance->module, 0, 0.0f, 0,
                    callErr) ||
        !InvokeCall(instance->component, instance->module, 1, 0.0f, 0,
                    callErr))
      throw std::runtime_error(callErr);
    return instance;
  } catch (const std::exception &e) {
    if (log)
      log("[ERROR] [Scripts] " + binding.className + ": " + e.what());
  } catch (...) {
    if (log)
      log("[ERROR] [Scripts] " + binding.className +
          ": unknown exception during initialization");
  }
  return nullptr;
}
void NativeScripts::Start(script::HostApi host,
                          const std::vector<ScriptOwner> &owners) {
  Stop();
  host_ = host;
  host_.asset = &NativeScripts::ResolveAsset;
  host_.assetContext = this;
  active_ = true;
  updating_ = true; // a Start() that spawns must not grow instances_ now
  // Copied first: a script that spawns from Awake/Start may reallocate the
  // storage owner.scripts points into.
  std::vector<std::pair<uint64_t, NativeScriptBinding>> bindings;
  for (const auto &owner : owners)
    if (owner.scripts)
      for (const auto &binding : *owner.scripts)
        bindings.emplace_back(owner.id, binding);
  for (const auto &[ownerId, binding] : bindings) {
    auto instance = CreateInstance(ownerId, binding);
    if (!instance)
      continue;
    std::string err;
    if (InvokeCall(instance->component, instance->module, 2, 0.0f, 0, err)) {
      instances_.push_back(std::move(instance));
    } else if (log) {
      log("[ERROR] [Scripts] " + binding.className + ": " + err);
    }
  }
  updating_ = false;
  FlushLifecycle();
}
void NativeScripts::Attach(const std::vector<ScriptOwner> &owners) {
  if (!active_)
    return;
  for (const auto &owner : owners) {
    if (!owner.scripts)
      continue;
    for (const auto &binding : *owner.scripts)
      if (auto instance = CreateInstance(owner.id, binding))
        spawned_.push_back(std::move(instance));
  }
  if (!updating_)
    FlushLifecycle();
}
void NativeScripts::Detach(const std::vector<uint64_t> &ownerIds) {
  if (!active_ || ownerIds.empty())
    return;
  const std::set<uint64_t> doomed(ownerIds.begin(), ownerIds.end());
  detached_.insert(doomed.begin(), doomed.end());
  const auto kill = [&](Instance &instance) {
    if (instance.dead || !doomed.contains(instance.owner))
      return;
    instance.dead = true;
    if (instance.failed)
      return;
    std::string err;
    if (!InvokeCall(instance.component, instance.module, 4, 0.0f, 0, err) ||
        !InvokeCall(instance.component, instance.module, 5, 0.0f, 0, err)) {
      if (log)
        log("[ERROR] [Scripts] " + instance.className + " OnDestroy: " + err);
    }
  };
  // Index loops: OnDestroy may spawn (push_back) or destroy more objects.
  for (size_t i = 0; i < instances_.size(); ++i)
    kill(*instances_[i]);
  for (size_t i = 0; i < spawned_.size(); ++i)
    kill(*spawned_[i]);
  if (!updating_)
    FlushLifecycle();
}
size_t NativeScripts::InstanceCount() const {
  size_t count = 0;
  for (const auto &instance : instances_)
    count += instance->dead ? 0 : 1;
  for (const auto &instance : spawned_)
    count += instance->dead ? 0 : 1;
  return count;
}
void NativeScripts::FlushLifecycle() {
  // Start may spawn again; those join this loop and also Start this frame.
  updating_ = true;
  while (!spawned_.empty()) {
    auto batch = std::move(spawned_);
    spawned_.clear();
    for (auto &instance : batch) {
      if (!instance->dead && !instance->failed) {
        std::string err;
        if (!InvokeCall(instance->component, instance->module, 2, 0.0f, 0,
                        err)) {
          instance->failed = true;
          if (log)
            log("[ERROR] [Scripts] " + instance->className + ": " + err);
        }
      }
      instances_.push_back(std::move(instance));
    }
  }
  updating_ = false;
  std::erase_if(instances_, [](const auto &instance) { return instance->dead; });
}
void NativeScripts::DispatchPhysicsEvents(
    const std::vector<std::pair<uint64_t, uint64_t>> &triggers,
    const std::vector<std::pair<uint64_t, uint64_t>> &collisions) {
  if (!active_)
    return;
  const auto dispatch =
      [&](const std::vector<std::pair<uint64_t, uint64_t>> &pairs,
          std::set<std::pair<uint64_t, uint64_t>> &active, int onEnter,
          int onStay, int onExit) {
        std::set<std::pair<uint64_t, uint64_t>> current;
        for (const auto &[a, b] : pairs) {
          if (a != 0 && b != 0 && a != b) {
            current.emplace(a, b);
            current.emplace(b, a);
          }
        }
        const auto call = [&](uint64_t ownerId, uint64_t otherId, int op) {
          for (size_t i = 0; i < instances_.size(); ++i) {
            auto &instance = instances_[i];
            if (instance->failed || instance->dead ||
                instance->owner != ownerId)
              continue;
            std::string err;
            if (!InvokeCall(instance->component, instance->module, op, 0.0f,
                            otherId, err)) {
              instance->failed = true;
              if (log)
                log("[ERROR] [Scripts] Event stopped: " + err);
            }
          }
        };
        for (const auto &[ownerId, otherId] : active)
          if (!current.contains({ownerId, otherId}))
            call(ownerId, otherId, onExit);
        for (const auto &[ownerId, otherId] : current)
          call(ownerId, otherId,
               active.contains({ownerId, otherId}) ? onStay : onEnter);
        active = std::move(current);
      };
  updating_ = true; // handlers may Instantiate/Destroy
  dispatch(triggers, activeTriggers_, 6, 7, 8);
  dispatch(collisions, activeCollisions_, 9, 10, 11);
  updating_ = false;
  FlushLifecycle();
}
int NativeScripts::DispatchMessage(uint64_t target, uint64_t sender) {
  return DispatchText(12, "OnMessage", target, sender);
}
int NativeScripts::DispatchAnimationFinished(uint64_t target) {
  return target ? DispatchText(13, "OnAnimationFinished", target, 0) : 0;
}
int NativeScripts::DispatchText(int op, const char *event, uint64_t target,
                                uint64_t sender) {
  if (!active_)
    return 0;
  // Re-entrant: an OnMessage may send again or Instantiate; only scripts
  // alive when the message was sent receive it.
  const bool wasUpdating = updating_;
  updating_ = true;
  int received = 0;
  const size_t count = instances_.size();
  for (size_t i = 0; i < count && i < instances_.size(); ++i) {
    auto &instance = instances_[i];
    if (instance->failed || instance->dead ||
        (target != 0 && instance->owner != target))
      continue;
    std::string err;
    if (!InvokeCall(instance->component, instance->module, op, 0.0f, sender,
                    err)) {
      instance->failed = true;
      if (log)
        log(std::string("[ERROR] [Scripts] ") + event + " stopped: " + err);
      continue;
    }
    ++received;
  }
  updating_ = wasUpdating;
  if (!wasUpdating)
    FlushLifecycle();
  return received;
}
void NativeScripts::Update(float deltaTime) {
  // dt == 0 is a paused game (time scale 0): scripts still run.
  if (!std::isfinite(deltaTime) || deltaTime < 0)
    return;
  updating_ = true;
  // Index loop: a script may Instantiate (spawned_) or Destroy (dead flag)
  // here; instances_ itself only changes in FlushLifecycle.
  for (size_t i = 0; i < instances_.size(); ++i) {
    auto &instance = instances_[i];
    if (instance->failed || instance->dead)
      continue;
    const float step = std::min(deltaTime, 0.25f);
    std::string err;
    if (!InvokeCall(instance->component, instance->module, 3, step, 0, err)) {
      instance->failed = true;
      if (log)
        log("[ERROR] [Scripts] Update stopped: " + err);
    }
  }
  updating_ = false;
  FlushLifecycle();
}
void NativeScripts::Stop() {
  active_ = false;
  activeTriggers_.clear();
  activeCollisions_.clear();
  for (auto *list : {&instances_, &spawned_})
    for (auto &instance : *list) {
      if (instance->dead)
        continue;
      std::string ignored;
      InvokeCall(instance->component, instance->module, 4, 0.0f, 0, ignored);
    }
  instances_.clear();
  spawned_.clear();
  detached_.clear();
  updating_ = false;
  // After the components: their destructors may still hold asset pointers.
  assets_.clear();
  failedAssets_.clear();
}
} // namespace ilmeee
