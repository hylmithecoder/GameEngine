// Crash handler: a child process (this binary with a mode argument) dies in a
// known way; the parent checks the report file and the GitHub issue URL.
// Uses a temporary HOME and never opens a window or a browser.
#undef NDEBUG
#include <core_engine/CrashReporter.hpp>
#include <core_engine/Process.hpp>

#include <cassert>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;
namespace crash = ilmeee::crash;

__attribute__((noinline)) void CrashHereOnPurpose(volatile int *p) { *p = 42; }
__attribute__((noinline)) int Recurse(int n) {
  volatile char pad[4096];
  pad[0] = (char)n;
  return Recurse(n + 1) + pad[0];
}

static int Child(const std::string &mode) {
  crash::Install("TestApp");
  std::cout << "\033[1;34m[INFO] hello from " << std::getenv("HOME") << "/project\033[0m" << std::endl;
  std::cout << "[MCP] Session token: s3cr3t-value" << std::endl;
  for (int i = 0; i < 100; ++i)
    std::cout << "line " << i << std::endl;
  std::cout << "[MCP] Session token: s3cr3t-value" << std::endl;
  std::cout << "last words in " << std::getenv("HOME") << std::endl;
  if (mode == "segv")
    CrashHereOnPurpose(reinterpret_cast<volatile int *>(0x10));
  if (mode == "thread")
    std::thread([] { CrashHereOnPurpose(reinterpret_cast<volatile int *>(0x10)); }).join();
  if (mode == "overflow")
    return Recurse(0);
  if (mode == "throw")
    std::thread([] { throw std::runtime_error("boom\nsecond line"); }).join();
  if (mode == "abort")
    std::abort();
  if (mode == "fatal")
    crash::ReportFatal("Startup failed: test");
  return 0;
}

int main(int argc, char **argv) {
  if (argc == 2)
    return Child(argv[1]);

  const fs::path home = fs::temp_directory_path() / ("ilmeee-crash-test-" + std::to_string(std::rand()) +
                                                     std::to_string(std::time(nullptr)));
  fs::create_directories(home);
  setenv("HOME", home.c_str(), 1);
  setenv("ILMEEE_NO_CRASH_REPORTER", "1", 1);
  const fs::path dir = crash::ReportsDir();
  assert(dir.string().rfind(home.string(), 0) == 0);

  const struct {
    const char *mode;
    int exitCode;
    const char *reason;
  } cases[] = {
      {"segv", 128 + SIGSEGV, "SIGSEGV (invalid memory access) at address 0x10"},
      {"thread", 128 + SIGSEGV, "SIGSEGV (invalid memory access) at address 0x10"},
      {"overflow", 128 + SIGSEGV, "SIGSEGV"},
      {"throw", 128 + SIGABRT, "Uncaught exception: boom second line"},
      {"abort", 128 + SIGABRT, "SIGABRT"},
      {"fatal", 0, "Startup failed: test"},
  };
  for (const auto &c : cases) {
    for (const auto &e : fs::directory_iterator(dir))
      fs::remove(e.path());
    ilmeee::Process p;
    ilmeee::ProcessOptions o;
    o.program = ilmeee::CurrentExecutablePath();
    o.args = {c.mode};
    std::string error;
    assert(p.Start(o, error));
    char buf[4096];
    while (p.Read(buf, sizeof buf) > 0) {
    }
    const int code = p.Wait();
    std::cout << c.mode << ": exit " << code << "\n";
    assert(code == c.exitCode);

    std::string file;
    int count = 0;
    for (const auto &e : fs::directory_iterator(dir)) {
      file = e.path().string();
      ++count;
    }
    assert(count == 1);

    crash::Report r;
    assert(crash::Load(file, r));
    std::cout << "  " << r.reason << "\n";
    for (size_t i = 0; i < r.stack.size() && i < 6; ++i)
      std::cout << "    #" << i << " " << r.stack[i] << "\n";
    assert(r.app == "TestApp" && !r.version.empty() && !r.system.empty());
    assert(r.reason.rfind(c.reason, 0) == 0);
    assert(!r.stack.empty());
    // Log: newest lines, home directory and credentials removed.
    assert(r.log.size() == 80);
    assert(r.log.back() == "last words in ~");
    std::ifstream f(file);
    const std::string text((std::istreambuf_iterator<char>(f)), {});
    assert(text.find("s3cr3t") == std::string::npos);
    assert(text.find(home.string()) == std::string::npos);
    assert(text.find("[maps]") == std::string::npos);

    // Loading the rewritten file gives the same report.
    crash::Report again;
    assert(crash::Load(file, again));
    assert(again.stack == r.stack && again.log == r.log && again.reason == r.reason &&
           again.time == r.time);

    const std::string url = crash::CrashIssueUrl(r, "I pressed \"Play\" & it died\n100%");
    assert(url.rfind("https://github.com/hylmithecoder/GameEngine/issues/new?", 0) == 0);
    assert(url.size() <= 7000);
    assert(url.find_first_of(" \"\n<>`") == std::string::npos);
    assert(url.find("last%20words") == std::string::npos); // the log stays local
    assert(crash::IssueTitle(r).find(" at address ") == std::string::npos);
  }

  // A huge trace is shortened and its code block closed.
  crash::Report big;
  big.app = "TestApp";
  big.reason = "test";
  big.stack.assign(500, "SomeVeryLongFunctionName<std::string>(int) at src/cpp/File.cpp:123");
  const std::string url = crash::CrashIssueUrl(big, "");
  assert(url.size() <= 7000);
  assert(url.find("shortened") != std::string::npos);
  size_t fences = 0;
  for (size_t at = 0; (at = url.find("%60%60%60", at)) != std::string::npos; at += 9)
    ++fences;
  assert(fences == 2);

#if defined(__linux__)
  // Chrome is preferred over the default browser; both are fakes that save the
  // URL they were given.
  const fs::path bin = home / "bin";
  fs::create_directories(bin);
  const auto fake = [&](const char *name) {
    std::ofstream(bin / name) << "#!/bin/sh\nprintf '%s\\n' \"$1\" > '"
                              << (home / name).string() << "'\n";
    fs::permissions(bin / name, fs::perms::owner_all);
  };
  const auto opened = [&](const char *name) {
    std::string got;
    for (int i = 0; i < 100 && got.empty(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      std::ifstream f(home / name);
      std::getline(f, got);
    }
    return got;
  };
  setenv("PATH", bin.c_str(), 1);
  std::string error;
  assert(!crash::OpenInBrowser(url, error) && !error.empty());
  fake("xdg-open");
  assert(crash::OpenInBrowser(url, error));
  assert(opened("xdg-open") == url);
  fs::remove(home / "xdg-open");
  fake("google-chrome-stable");
  assert(crash::OpenInBrowser(url, error));
  assert(opened("google-chrome-stable") == url);
  assert(!fs::exists(home / "xdg-open"));
#endif

  fs::remove_all(home);
  std::cout << "TestCrashReporter: all passed\n";
  return 0;
}
