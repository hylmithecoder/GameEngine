#include "../../../include/core_engine/CrashReporter.hpp"
#include "../../../include/core_engine/AnsiText.hpp"
#include "../../../include/core_engine/Process.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <streambuf>

#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#include <process.h>
#include <shellapi.h>
#include <sys/stat.h>
#else
#include <cxxabi.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/utsname.h>
#include <unistd.h>
#if !defined(__ANDROID__)
#include <execinfo.h>
#endif
#ifdef __linux__
#include <sys/syscall.h>
#include <ucontext.h>
#endif
extern char **environ;
#ifdef __GLIBC__
#if __GLIBC_PREREQ(2, 34)
#define ILMEEE_HAS__FORK 1
#endif
#endif
#endif

#ifndef ILMEEE_VERSION
#define ILMEEE_VERSION "dev"
#endif
#ifndef ILMEEE_GIT_COMMIT
#define ILMEEE_GIT_COMMIT "unknown"
#endif

namespace fs = std::filesystem;

namespace ilmeee::crash {
namespace {

constexpr const char *kRepoUrl = "https://github.com/hylmithecoder/GameEngine";
constexpr size_t kKeepReports = 20;

// ---------------------------------------------------------------------------
// State the handler needs. Everything is prepared by Install(): after a crash
// the heap may be corrupt or locked, so the handler neither allocates nor
// formats with printf.
// ---------------------------------------------------------------------------

constexpr unsigned kLogLines = 80;
constexpr unsigned kLogWidth = 300;
char g_log[kLogLines][kLogWidth];
std::atomic<unsigned> g_logNext{0};

char g_pathPrefix[1024];   // <reports dir>/<app>-
char g_reportPath[1200];   // file of this crash
char g_header[1024];       // "app: ...\nversion: ...\n"
char g_reason[512];        // set by the terminate handler
bool g_spawnReporter = false;
bool g_installed = false;

// Copies what goes through std::cout / std::cerr into g_log, so a report has
// the last console lines without touching Debug::Log. Forwards unchanged.
class LogTee : public std::streambuf {
public:
  explicit LogTee(std::streambuf *target) : target_(target) {}

protected:
  int_type overflow(int_type ch) override {
    if (traits_type::eq_int_type(ch, traits_type::eof()))
      return traits_type::not_eof(ch);
    const char c = traits_type::to_char_type(ch);
    Record(&c, 1);
    return target_->sputc(c);
  }
  std::streamsize xsputn(const char *s, std::streamsize n) override {
    Record(s, n);
    return target_->sputn(s, n);
  }
  int sync() override { return target_->pubsync(); }

private:
  void Record(const char *s, std::streamsize n) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (std::streamsize i = 0; i < n; ++i) {
      if (s[i] == '\n') {
        Commit();
      } else if (length_ + 1 < kLogWidth) {
        line_[length_++] = s[i];
      }
    }
  }
  void Commit() {
    line_[length_] = '\0';
    length_ = 0;
    if (!line_[0])
      return;
    // Never keep credentials: the user may attach the file to a public issue.
    std::string low(line_);
    std::transform(low.begin(), low.end(), low.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    for (const char *word : {"token", "password", "secret", "authorization"})
      if (low.find(word) != std::string::npos) {
        std::snprintf(line_, sizeof line_, "(line with a %s removed)", word);
        break;
      }
    const unsigned slot = g_logNext.load(std::memory_order_relaxed);
    std::memcpy(g_log[slot % kLogLines], line_, kLogWidth);
    g_logNext.store(slot + 1, std::memory_order_release);
  }

  std::streambuf *target_;
  std::mutex mutex_;
  char line_[kLogWidth] = {};
  unsigned length_ = 0;
};

// ---- async-signal-safe output ----------------------------------------------

void Put(int fd, const char *s, size_t n) {
  while (n > 0) {
#ifdef _WIN32
    const int w = _write(fd, s, (unsigned)n);
#else
    const ssize_t w = ::write(fd, s, n);
#endif
    if (w <= 0)
      return;
    s += w;
    n -= (size_t)w;
  }
}
void Put(int fd, const char *s) { Put(fd, s, std::strlen(s)); }

// Decimal or hex into `out` (at least 24 bytes); returns the start.
char *Number(uint64_t v, unsigned base, char *out) {
  char *p = out + 23;
  *p = '\0';
  do {
    *--p = "0123456789abcdef"[v % base];
    v /= base;
  } while (v);
  return p;
}
void PutHex(int fd, uint64_t v) {
  char b[24];
  Put(fd, "0x");
  Put(fd, Number(v, 16, b));
}
void Append(char *dst, size_t size, const char *s) {
  const size_t at = std::strlen(dst);
  size_t i = 0;
  for (; s[i] && at + i + 1 < size; ++i)
    dst[at + i] = s[i];
  dst[at + i] = '\0';
}

// Opens the report file and writes everything up to the stack.
int BeginReport(const char *reason, bool hasAddress, uint64_t address, uint64_t pc) {
  char num[24];
  const uint64_t now = (uint64_t)std::time(nullptr);
  g_reportPath[0] = '\0';
  Append(g_reportPath, sizeof g_reportPath, g_pathPrefix);
  Append(g_reportPath, sizeof g_reportPath, Number(now, 10, num));
  Append(g_reportPath, sizeof g_reportPath, "-");
#ifdef _WIN32
  Append(g_reportPath, sizeof g_reportPath, Number((uint64_t)_getpid(), 10, num));
#else
  Append(g_reportPath, sizeof g_reportPath, Number((uint64_t)::getpid(), 10, num));
#endif
  Append(g_reportPath, sizeof g_reportPath, ".txt");
#ifdef _WIN32
  const int fd = _open(g_reportPath, _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY,
                       _S_IREAD | _S_IWRITE);
#else
  const int fd = ::open(g_reportPath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
#endif
  if (fd < 0)
    return fd;
  Put(fd, g_header);
  Put(fd, "time: ");
  Put(fd, Number(now, 10, num));
  Put(fd, "\nreason: ");
  Put(fd, reason);
  if (hasAddress) {
    Put(fd, " at address ");
    PutHex(fd, address);
  }
  Put(fd, "\n");
  if (pc) {
    Put(fd, "pc: ");
    PutHex(fd, pc);
    Put(fd, "\n");
  }
  Put(fd, "\n[log]\n");
  const unsigned end = g_logNext.load(std::memory_order_acquire);
  for (unsigned i = end > kLogLines ? end - kLogLines : 0; i < end; ++i) {
    const char *line = g_log[i % kLogLines];
    Put(fd, line, ::strnlen(line, kLogWidth));
    Put(fd, "\n");
  }
  Put(fd, "\n[stack]\n");
  return fd;
}

// ---------------------------------------------------------------------------
// POSIX
// ---------------------------------------------------------------------------
#ifndef _WIN32

char g_reporterExe[1024];
alignas(16) char g_altStack[256 * 1024]; // a stack overflow leaves no stack
std::atomic<int> g_entered{0};
pthread_t g_crashThread;
int g_reportFd = -1;

const char *SignalText(int sig) {
  switch (sig) {
  case SIGSEGV: return "SIGSEGV (invalid memory access)";
  case SIGABRT: return "SIGABRT (aborted)";
  case SIGBUS: return "SIGBUS (bad memory access)";
  case SIGFPE: return "SIGFPE (arithmetic error)";
  case SIGILL: return "SIGILL (illegal instruction)";
  case SIGTRAP: return "SIGTRAP (trap)";
  default: return "fatal signal";
  }
}

uint64_t ProgramCounter(void *context) {
#if defined(__linux__) && defined(__x86_64__)
  if (context)
    return (uint64_t)static_cast<ucontext_t *>(context)->uc_mcontext.gregs[REG_RIP];
#elif defined(__linux__) && defined(__aarch64__)
  if (context)
    return (uint64_t)static_cast<ucontext_t *>(context)->uc_mcontext.pc;
#endif
  (void)context;
  return 0;
}

void WriteStack(int fd) {
#if !defined(__ANDROID__)
  void *frames[64];
  const int n = ::backtrace(frames, 64);
  ::backtrace_symbols_fd(frames, n, fd);
#endif
#ifdef __linux__
  // Load() turns the addresses into module offsets with this, then drops it.
  Put(fd, "\n[maps]\n");
  const int maps = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
  if (maps >= 0) {
    char buf[4096];
    ssize_t n;
    while ((n = ::read(maps, buf, sizeof buf)) > 0)
      Put(fd, buf, (size_t)n);
    ::close(maps);
  }
#endif
}

// Starts the reporter fully detached: the Hub reads the editor's output until
// every copy of that pipe is closed, so the reporter must not inherit it.
void SpawnReporter() {
  if (!g_spawnReporter || !g_reporterExe[0])
    return;
#ifdef ILMEEE_HAS__FORK
  const pid_t pid = ::_Fork(); // no atfork handlers: safe in a signal handler
#else
  const pid_t pid = ::fork();
#endif
  if (pid != 0)
    return;
  ::setsid();
  for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGPIPE,
                  SIGINT, SIGTERM, SIGHUP, SIGQUIT})
    ::signal(sig, SIG_DFL);
  sigset_t none;
  sigemptyset(&none);
  ::sigprocmask(SIG_SETMASK, &none, nullptr);
  const int null = ::open("/dev/null", O_RDWR);
  if (null >= 0)
    for (int fd = 0; fd < 3; ++fd)
      ::dup2(null, fd);
  bool closed = false;
#ifdef SYS_close_range
  closed = ::syscall(SYS_close_range, 3u, ~0u, 0u) == 0;
#endif
  if (!closed)
    for (int fd = 3; fd < 4096; ++fd)
      ::close(fd);
  char flag[32] = {};
  Append(flag, sizeof flag, kReportFlag);
  char *argv[] = {g_reporterExe, flag, g_reportPath, nullptr};
  ::execve(g_reporterExe, argv, environ);
  ::_exit(127);
}

[[noreturn]] void Die(int sig) {
  // Default action: keeps core dumps and the real exit status.
  ::signal(sig, SIG_DFL);
  ::raise(sig);
  ::_exit(128 + sig);
}

void OnSignal(int sig, siginfo_t *info, void *context) {
  if (g_entered.exchange(1)) {
    if (!pthread_equal(g_crashThread, pthread_self()))
      for (;;) // another thread is already reporting and will end the process
        ::pause();
    // Crashed again while walking a broken stack: keep what was written.
    if (g_reportFd >= 0)
      Put(g_reportFd, "\n(the stack is damaged, trace incomplete)\n");
    SpawnReporter();
    Die(sig);
  }
  g_crashThread = pthread_self();
  // si_code > 0: raised by the CPU/kernel, so si_addr is meaningful.
  const bool fault = info && info->si_code > 0 && (sig == SIGSEGV || sig == SIGBUS);
  g_reportFd = BeginReport(g_reason[0] ? g_reason : SignalText(sig), fault,
                           fault ? (uint64_t)(uintptr_t)info->si_addr : 0,
                           ProgramCounter(context));
  if (g_reportFd >= 0) {
    WriteStack(g_reportFd);
    ::close(g_reportFd);
    Put(2, "\n[CRASH] Report saved: ");
    Put(2, g_reportPath);
    Put(2, "\n");
    SpawnReporter();
  }
  Die(sig);
}

void InstallHandlers() {
#if !defined(__ANDROID__)
  void *warm[2];
  ::backtrace(warm, 2); // the first call loads libgcc_s: not from the handler
#endif
  stack_t alt{};
  alt.ss_sp = g_altStack;
  alt.ss_size = sizeof g_altStack;
  ::sigaltstack(&alt, nullptr);
  struct sigaction sa{};
  sa.sa_sigaction = OnSignal;
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
  sigemptyset(&sa.sa_mask);
  for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGTRAP})
    ::sigaction(sig, &sa, nullptr);
}

void ReportNow(const char *reason) {
  const int fd = BeginReport(reason, false, 0, 0);
  if (fd < 0)
    return;
  WriteStack(fd);
  ::close(fd);
  SpawnReporter();
}

std::string SystemName() {
  std::string name;
  std::ifstream f("/etc/os-release");
  for (std::string line; std::getline(f, line);)
    if (line.rfind("PRETTY_NAME=", 0) == 0) {
      name = line.substr(12);
      name.erase(std::remove(name.begin(), name.end(), '"'), name.end());
    }
  utsname u{};
  if (::uname(&u) == 0)
    name += (name.empty() ? "" : ", ") + std::string(u.sysname) + " " + u.release +
            " " + u.machine;
  if (const char *s = std::getenv("XDG_SESSION_TYPE"))
    name += std::string(", ") + s;
  return name;
}

#else
// ---------------------------------------------------------------------------
// Windows
// ---------------------------------------------------------------------------

wchar_t g_reporterExe[1024];
std::atomic<int> g_entered{0};

const char *ExceptionText(DWORD code) {
  switch (code) {
  case EXCEPTION_ACCESS_VIOLATION: return "Access violation (invalid memory access)";
  case EXCEPTION_STACK_OVERFLOW: return "Stack overflow";
  case EXCEPTION_ILLEGAL_INSTRUCTION: return "Illegal instruction";
  case EXCEPTION_INT_DIVIDE_BY_ZERO: return "Integer division by zero";
  case EXCEPTION_IN_PAGE_ERROR: return "In-page error";
  case EXCEPTION_BREAKPOINT: return "Breakpoint / trap";
  default: return "Unhandled exception";
  }
}

void PutFrame(int fd, uint64_t address) {
  HMODULE module = nullptr;
  char name[MAX_PATH] = "?";
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>((uintptr_t)address), &module))
    GetModuleFileNameA(module, name, MAX_PATH);
  Put(fd, name);
  Put(fd, "(+");
  PutHex(fd, address - (uint64_t)(uintptr_t)module);
  Put(fd, ")[");
  PutHex(fd, address);
  Put(fd, "]\n");
}

void WriteStack(int fd, const CONTEXT *from) {
#if defined(__x86_64__) || defined(_M_X64)
  CONTEXT c;
  if (from)
    c = *from;
  else
    RtlCaptureContext(&c);
  for (int i = 0; i < 64 && c.Rip; ++i) {
    PutFrame(fd, c.Rip);
    DWORD64 base = 0;
    PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
    if (!fn) { // leaf function: the return address is on top of the stack
      if (!c.Rsp || i > 0)
        break;
      c.Rip = *reinterpret_cast<DWORD64 *>(c.Rsp);
      c.Rsp += 8;
      continue;
    }
    void *handlerData = nullptr;
    DWORD64 frame = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, fn, &c, &handlerData, &frame, nullptr);
  }
#else
  (void)from;
  void *frames[62];
  const USHORT n = CaptureStackBackTrace(0, 62, frames, nullptr);
  for (USHORT i = 0; i < n; ++i)
    PutFrame(fd, (uint64_t)(uintptr_t)frames[i]);
#endif
}

void SpawnReporter() {
  if (!g_spawnReporter || !g_reporterExe[0])
    return;
  wchar_t path[1200];
  if (!MultiByteToWideChar(CP_UTF8, 0, g_reportPath, -1, path, 1200))
    return;
  static wchar_t command[2600];
  command[0] = L'\0';
  lstrcatW(command, L"\"");
  lstrcatW(command, g_reporterExe);
  lstrcatW(command, L"\" --crash-report \"");
  lstrcatW(command, path);
  lstrcatW(command, L"\"");
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(g_reporterExe, command, nullptr, nullptr, FALSE,
                     DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
}

void WriteAndSpawn(const char *reason, bool hasAddress, uint64_t address,
                   const CONTEXT *context) {
  const int fd = BeginReport(reason, hasAddress, address, 0);
  if (fd < 0)
    return;
  WriteStack(fd, context);
  _close(fd);
  SpawnReporter();
}

LONG WINAPI OnException(EXCEPTION_POINTERS *e) {
  if (g_entered.exchange(1))
    return EXCEPTION_EXECUTE_HANDLER;
  const EXCEPTION_RECORD *r = e->ExceptionRecord;
  const bool access = r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
                      r->NumberParameters >= 2;
  WriteAndSpawn(g_reason[0] ? g_reason : ExceptionText(r->ExceptionCode), access,
                access ? (uint64_t)r->ExceptionInformation[1] : 0, e->ContextRecord);
  return EXCEPTION_EXECUTE_HANDLER; // ends the process
}

void OnAbort(int) {
  if (!g_entered.exchange(1))
    WriteAndSpawn(g_reason[0] ? g_reason : "Aborted", false, 0, nullptr);
  _exit(3);
}

void InstallHandlers() {
  SetUnhandledExceptionFilter(OnException);
  std::signal(SIGABRT, OnAbort);
}

void ReportNow(const char *reason) { WriteAndSpawn(reason, false, 0, nullptr); }

std::string SystemName() {
  // RtlGetVersion: GetVersionEx lies without a manifest entry.
  OSVERSIONINFOW v{};
  v.dwOSVersionInfoSize = sizeof v;
  using Fn = LONG(WINAPI *)(OSVERSIONINFOW *);
  if (HMODULE nt = GetModuleHandleW(L"ntdll.dll"))
    if (auto fn = reinterpret_cast<Fn>(
            reinterpret_cast<void *>(GetProcAddress(nt, "RtlGetVersion"))))
      fn(&v);
  return "Windows " + std::to_string(v.dwMajorVersion) + "." +
         std::to_string(v.dwMinorVersion) + "." + std::to_string(v.dwBuildNumber);
}
#endif

// ---------------------------------------------------------------------------

[[noreturn]] void OnTerminate() {
  const char *text = "std::terminate called";
  try {
    if (auto e = std::current_exception())
      std::rethrow_exception(e);
  } catch (const std::exception &e) {
    std::snprintf(g_reason, sizeof g_reason, "Uncaught exception: %s", e.what());
    text = nullptr;
  } catch (...) {
    text = "Uncaught exception of unknown type";
  }
  if (text)
    std::snprintf(g_reason, sizeof g_reason, "%s", text);
  for (char *p = g_reason; *p; ++p) // one line: the file is line based
    if (*p == '\n' || *p == '\r')
      *p = ' ';
  std::abort();
}

// Only the newest reports are interesting.
void Prune(const fs::path &dir) {
  std::error_code ec;
  std::vector<std::pair<fs::file_time_type, fs::path>> files;
  for (const auto &e : fs::directory_iterator(dir, ec))
    if (e.path().extension() == ".txt")
      files.emplace_back(e.last_write_time(ec), e.path());
  if (files.size() <= kKeepReports)
    return;
  std::sort(files.begin(), files.end());
  for (size_t i = 0; i + kKeepReports < files.size(); ++i)
    fs::remove(files[i].second, ec);
}

void ReplaceAll(std::string &s, const std::string &from, const std::string &to) {
  if (from.empty())
    return;
  for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size())
    s.replace(at, from.size(), to);
}

// "/path/lib.so(_ZN3foo3barEv+0x1f)[0x7f..]" -> pieces.
struct RawFrame {
  std::string module, symbol;
  uint64_t address = 0;
  std::string line;
};

RawFrame ParseFrame(const std::string &line) {
  RawFrame f;
  f.line = line;
  const size_t open = line.rfind('('), close = line.rfind(')');
  const size_t at = line.rfind("[0x");
  if (at != std::string::npos)
    f.address = std::strtoull(line.c_str() + at + 1, nullptr, 16);
  if (open != std::string::npos && close != std::string::npos && close > open) {
    f.module = line.substr(0, open);
    f.symbol = line.substr(open + 1, close - open - 1);
  }
  return f;
}

std::string Demangle(const std::string &symbol) {
#ifndef _WIN32
  const size_t plus = symbol.rfind('+');
  const std::string name = symbol.substr(0, plus);
  int status = 1;
  char *text = abi::__cxa_demangle(name.c_str(), nullptr, nullptr, &status);
  if (text && status == 0) {
    std::string out = text;
    std::free(text);
    return out + (plus == std::string::npos ? "" : symbol.substr(plus));
  }
  std::free(text);
#endif
  return symbol;
}

#ifdef __linux__
struct Mapping {
  uint64_t begin = 0, end = 0;
  std::string file;
};

// Function + file:line for each address, "" where unknown.
std::vector<std::string> Symbolize(const std::vector<RawFrame> &frames,
                                   const std::vector<Mapping> &maps, bool exactFirst) {
  std::vector<std::string> out(frames.size());
  std::map<std::string, uint64_t> base; // load address = lowest mapping
  for (const auto &m : maps)
    if (auto [it, isNew] = base.emplace(m.file, m.begin); !isNew)
      it->second = std::min(it->second, m.begin);
  std::map<std::string, std::vector<size_t>> perModule;
  for (size_t i = 0; i < frames.size(); ++i)
    for (const auto &m : maps)
      if (frames[i].address >= m.begin && frames[i].address < m.end) {
        perModule[m.file].push_back(i);
        break;
      }
  for (const auto &[file, indices] : perModule) {
    std::error_code ec;
    if (!fs::exists(file, ec))
      continue; // rebuilt or removed since
    ProcessOptions o;
    o.program = "addr2line";
    o.args = {"-Cfpe", file};
    for (size_t i : indices) {
      // Return addresses point after the call; the faulting one is exact.
      const uint64_t a = frames[i].address - (i == 0 && exactFirst ? 0 : 1);
      char hex[32];
      std::snprintf(hex, sizeof hex, "0x%llx", (unsigned long long)(a - base[file]));
      o.args.push_back(hex);
    }
    Process p;
    std::string error, text;
    if (!p.Start(o, error))
      return out;
    char buf[4096];
    for (long n; (n = p.Read(buf, sizeof buf)) > 0;)
      text.append(buf, (size_t)n);
    if (p.Wait() != 0)
      continue; // addr2line not installed
    std::istringstream lines(text);
    std::string line;
    for (size_t k = 0; k < indices.size() && std::getline(lines, line); ++k)
      if (line.rfind("??", 0) != 0)
        out[indices[k]] = line;
  }
  return out;
}
#endif

std::string FormatTime(const std::string &seconds) {
  const std::time_t t = (std::time_t)std::strtoll(seconds.c_str(), nullptr, 10);
  if (t <= 0)
    return seconds;
  std::tm tm{};
#ifdef _WIN32
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  char buf[40];
  std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S UTC", &tm);
  return buf;
}

std::string UrlEncode(const std::string &s) {
  std::string out;
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      char b[4];
      std::snprintf(b, sizeof b, "%%%02X", c);
      out += b;
    }
  }
  return out;
}

#if !defined(_WIN32) && !defined(__APPLE__)
std::string FindInPath(const char *name) {
  const char *path = std::getenv("PATH");
  std::istringstream dirs(path ? path : "");
  for (std::string dir; std::getline(dirs, dir, ':');) {
    const std::string file = dir + "/" + name;
    if (!dir.empty() && ::access(file.c_str(), X_OK) == 0)
      return file;
  }
  return "";
}
#endif

#ifndef _WIN32
// Started and left alone; `waitForExit` for launchers that return at once.
bool Launch(const std::string &program, const std::vector<std::string> &args,
            bool waitForExit, std::string &error) {
  ProcessOptions o;
  o.program = program;
  o.args = args;
  o.captureOutput = false;
  // nix-shell / bundle library paths must not leak into the browser.
  o.env = {{"LD_LIBRARY_PATH", ""}};
  Process p;
  if (!p.Start(o, error))
    return false;
  if (waitForExit)
    return p.Wait() == 0;
  return true;
}
#endif

std::string VersionLines(const std::string &version, const std::string &commit,
                         const std::string &system) {
  return "- Version: " + version + " (" + commit + ")\n- System: " + system + "\n";
}

} // namespace

// ---------------------------------------------------------------------------

std::string ReportsDir() {
  const fs::path dir = UserDataRoot() / "crash-reports";
  std::error_code ec;
  fs::create_directories(dir, ec);
  return dir.string();
}

void Install(const char *appName) {
  if (g_installed)
    return;
  g_installed = true;
  const fs::path dir = ReportsDir();
  Prune(dir);
  std::snprintf(g_pathPrefix, sizeof g_pathPrefix, "%s",
                (dir / (std::string(appName) + "-")).string().c_str());
  std::snprintf(g_header, sizeof g_header,
                "app: %s\nversion: %s\ncommit: %s\nsystem: %s\n", appName,
                ILMEEE_VERSION, ILMEEE_GIT_COMMIT, SystemName().c_str());

  // The Hub draws the report window (OpenGL: still works when Vulkan is what
  // broke). Without a Hub next to us, our own binary shows a message box.
  std::string reporter = SiblingExecutable("IlmeeeHub");
  std::error_code ec;
  if (!fs::exists(reporter, ec) || !fs::path(reporter).is_absolute())
    reporter = CurrentExecutablePath();
#ifdef _WIN32
  MultiByteToWideChar(CP_UTF8, 0, reporter.c_str(), -1, g_reporterExe, 1024);
#else
  std::snprintf(g_reporterExe, sizeof g_reporterExe, "%s", reporter.c_str());
#endif

  const char *off = std::getenv("ILMEEE_NO_CRASH_REPORTER");
  g_spawnReporter = !(off && *off && std::strcmp(off, "0") != 0);
#if defined(__linux__)
  if (!std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY"))
    g_spawnReporter = false;
#endif

  // Leaked on purpose: the streams are used until the very end of the process.
  std::cout.rdbuf(new LogTee(std::cout.rdbuf()));
  std::cerr.rdbuf(new LogTee(std::cerr.rdbuf()));

  std::set_terminate(OnTerminate);
  InstallHandlers();
}

void ReportFatal(const std::string &reason) {
  if (!g_installed)
    return;
  std::string line = reason;
  std::replace(line.begin(), line.end(), '\n', ' ');
  ReportNow(line.c_str());
}

std::string Scrub(std::string text) {
  std::string home = HomeDirectory();
  while (home.size() > 1 && (home.back() == '/' || home.back() == '\\'))
    home.pop_back();
  if (home.size() > 1)
    ReplaceAll(text, home, "~");
  return text;
}

bool Load(const std::string &path, Report &out) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  out = {};
  out.path = path;
  std::string section, line, pcText;
  std::vector<RawFrame> frames;
  bool resolved = false, damaged = false;
#ifdef __linux__
  std::vector<Mapping> maps;
#endif
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line == "[log]" || line == "[stack]" || line == "[maps]" || line == "[trace]") {
      section = line;
      resolved |= line == "[trace]";
      continue;
    }
    if (line.empty())
      continue;
    if (section.empty()) {
      const size_t colon = line.find(": ");
      if (colon == std::string::npos)
        continue;
      const std::string key = line.substr(0, colon), value = line.substr(colon + 2);
      if (key == "app") out.app = value;
      else if (key == "version") out.version = value;
      else if (key == "commit") out.commit = value;
      else if (key == "system") out.system = value;
      else if (key == "time") out.time = value.find(' ') == std::string::npos ? FormatTime(value) : value;
      else if (key == "reason") out.reason = Scrub(value);
      else if (key == "pc") pcText = value;
    } else if (section == "[log]") {
      out.log.push_back(Scrub(StripAnsi(line)));
    } else if (section == "[trace]") {
      out.stack.push_back(line);
    } else if (section == "[stack]") {
      if (line[0] == '(')
        damaged = true;
      else
        frames.push_back(ParseFrame(line));
    }
#ifdef __linux__
    else if (section == "[maps]") {
      // begin-end perms offset dev inode   path
      const size_t slash = line.find('/');
      unsigned long long b = 0, e = 0;
      if (slash != std::string::npos && std::sscanf(line.c_str(), "%llx-%llx", &b, &e) == 2)
        maps.push_back({b, e, line.substr(slash)});
    }
#endif
  }
  in.close();
  if (out.app.empty())
    return false;
  if (resolved)
    return true; // already processed by an earlier Load()

  // Drop the handler's own frames: the trace starts where it crashed.
  const uint64_t pc = std::strtoull(pcText.c_str(), nullptr, 16);
  [[maybe_unused]] bool exactFirst = false;
  if (pc)
    for (size_t i = 0; i < frames.size(); ++i)
      if (frames[i].address == pc) {
        frames.erase(frames.begin(), frames.begin() + (long)i);
        exactFirst = true;
        break;
      }

  std::vector<std::string> names(frames.size());
#ifdef __linux__
  names = Symbolize(frames, maps, exactFirst);
#endif
  for (size_t i = 0; i < frames.size(); ++i) {
    const RawFrame &f = frames[i];
    std::string text = names[i];
    if (text.empty()) {
      const std::string module = fs::path(f.module).filename().string();
      text = f.module.empty() ? f.line : Demangle(f.symbol) + " (" + module + ")";
    }
    // Source paths relative to the repo read better than build-machine ones.
    for (const char *root : {"/src/cpp/", "/include/", "/vendor/"})
      if (const size_t at = text.find(" at /"); at != std::string::npos)
        if (const size_t r = text.find(root, at); r != std::string::npos)
          text.replace(at + 4, r + 1 - (at + 4), "");
    // Shorter lines: more frames fit into the issue URL.
    ReplaceAll(text, "std::__cxx11::basic_string<char, std::char_traits<char>, "
                     "std::allocator<char> >", "std::string");
    ReplaceAll(text, " at ??:?", "");
    out.stack.push_back(Scrub(text));
  }
  if (damaged)
    out.stack.push_back("(the stack is damaged, trace incomplete)");

  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  f << "app: " << out.app << "\nversion: " << out.version << "\ncommit: " << out.commit
    << "\nsystem: " << out.system << "\ntime: " << out.time << "\nreason: " << out.reason
    << "\n\n[trace]\n";
  for (const auto &s : out.stack)
    f << s << "\n";
  f << "\n[log]\n";
  for (const auto &s : out.log)
    f << s << "\n";
  return true;
}

std::string IssueTitle(const Report &r) {
  std::string title = "[Crash] " + r.app + ": " + r.reason;
  // The address differs every time; without it equal crashes look equal.
  if (const size_t at = title.find(" at address "); at != std::string::npos)
    title.resize(at);
  if (title.size() > 120)
    title = title.substr(0, 117) + "...";
  return title;
}

std::string IssueBody(const Report &r, const std::string &notes) {
  std::string body = "### What happened\n";
  body += notes.empty() ? "<!-- What were you doing when it crashed? -->" : Scrub(notes);
  body += "\n\n### Details\n- App: " + r.app + "\n" +
          VersionLines(r.version, r.commit, r.system) + "- Time: " + r.time +
          "\n- Reason: " + r.reason + "\n\n### Stack trace\n```\n";
  for (size_t i = 0; i < r.stack.size(); ++i)
    body += "#" + std::to_string(i) + " " + r.stack[i] + "\n";
  if (r.stack.empty())
    body += "(none)\n";
  body += "```\n\nFull report: `" + fs::path(r.path).filename().string() +
          "` (drag the file here to attach it; it also has the last log lines)\n";
  return body;
}

std::string IssueUrl(const std::string &title, const std::string &body) {
#ifdef _WIN32
  constexpr size_t kMaxUrl = 2000; // ShellExecute refuses longer URLs
#else
  constexpr size_t kMaxUrl = 7000; // GitHub answers 414 a little above 8000
#endif
  const std::string head = std::string(kRepoUrl) + "/issues/new?labels=bug&title=" +
                           UrlEncode(title) + "&body=";
  std::string encoded = UrlEncode(body);
  if (head.size() + encoded.size() > kMaxUrl) {
    // Shorten in whole lines; an open code block has to be closed again.
    std::istringstream lines(body);
    std::string kept;
    size_t used = head.size() + 120;
    int fences = 0;
    for (std::string line; std::getline(lines, line);) {
      const size_t cost = UrlEncode(line + "\n").size();
      if (used + cost > kMaxUrl)
        break;
      used += cost;
      kept += line + "\n";
      fences += line.rfind("```", 0) == 0;
    }
    kept += fences % 2 ? "```\n(shortened, see the report file)\n"
                       : "\n(shortened, see the report file)\n";
    encoded = UrlEncode(kept);
  }
  return head + encoded;
}

std::string CrashIssueUrl(const Report &r, const std::string &notes) {
  return IssueUrl(IssueTitle(r), IssueBody(r, notes));
}

std::string BugIssueUrl(const std::string &app, const std::string &title,
                        const std::string &details) {
  std::string body = "### What happened\n";
  body += details.empty() ? "<!-- What did you do, and what did you expect? -->"
                          : Scrub(details);
  body += "\n\n### Details\n- App: " + app + "\n" +
          VersionLines(ILMEEE_VERSION, ILMEEE_GIT_COMMIT, SystemName());
  return IssueUrl(Scrub(title), body);
}

bool OpenInBrowser(const std::string &url, std::string &error) {
#ifdef _WIN32
  // Percent-encoded URL: plain ASCII without spaces or quotes.
  const std::wstring w(url.begin(), url.end());
  if ((INT_PTR)ShellExecuteW(nullptr, L"open", L"chrome.exe", w.c_str(), nullptr,
                             SW_SHOWNORMAL) > 32)
    return true;
  if ((INT_PTR)ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr,
                             SW_SHOWNORMAL) > 32)
    return true;
  error = "No browser could be opened";
  return false;
#elif defined(__APPLE__)
  return Launch("open", {"-a", "Google Chrome", url}, true, error) ||
         Launch("open", {url}, true, error);
#else
  for (const char *name : {"google-chrome-stable", "google-chrome", "chromium",
                           "chromium-browser"})
    if (const std::string exe = FindInPath(name); !exe.empty())
      if (Launch(exe, {url}, false, error))
        return true;
  if (const std::string exe = FindInPath("xdg-open"); !exe.empty())
    return Launch(exe, {url}, false, error);
  error = "No browser found (Chrome, Chromium or xdg-open)";
  return false;
#endif
}

} // namespace ilmeee::crash
