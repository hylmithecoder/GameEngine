#include "../../../include/core_engine/xr/XrSimulator.hpp"
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <thread>
#ifndef _WIN32
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace ilmeee::XR {

// Written by the reader thread, which owns a reference: closing the editor
// never waits for it.
struct XrSimulator::Output {
  std::mutex mutex;
  std::vector<std::string> lines; // guarded by mutex
};

namespace {

// Where Monado listens for OpenXR apps.
fs::path SocketPath() {
  const char *dir = std::getenv("XDG_RUNTIME_DIR");
  return dir && *dir ? fs::path(dir) / "monado_comp_ipc" : fs::path();
}

// Somebody accepts connections there (a file alone may be left from a crash).
bool SocketAlive(const fs::path &path) {
#ifdef _WIN32
  (void)path;
  return false;
#else
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  const std::string name = path.string();
  if (name.empty() || name.size() >= sizeof address.sun_path)
    return false;
  name.copy(address.sun_path, name.size());
  const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0)
    return false;
  const bool alive =
      connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) == 0;
  close(fd);
  return alive;
#endif
}

} // namespace

MonadoInstall MonadoUnder(const fs::path &prefix) {
  MonadoInstall m;
  std::error_code ec;
  const fs::path service = prefix / "bin" / "monado-service";
  if (prefix.empty() || !fs::is_regular_file(service, ec))
    return m;
  // Distros differ in where the manifest goes.
  for (const fs::path &dir : {prefix / "share", prefix / "etc" / "xdg",
                              fs::path("/etc/xdg")}) {
    const fs::path manifest = dir / "openxr" / "1" / "openxr_monado.json";
    if (fs::is_regular_file(manifest, ec)) {
      m.service = service;
      m.manifest = manifest;
      break;
    }
  }
  return m;
}

MonadoInstall FindMonado() {
#ifdef __linux__
  if (const char *prefix = std::getenv("ILMEEE_MONADO"))
    if (const MonadoInstall m = MonadoUnder(prefix); m.Found())
      return m;
  std::error_code ec;
  if (const char *path = std::getenv("PATH")) {
    std::stringstream dirs(path);
    for (std::string dir; std::getline(dirs, dir, ':');) {
      const fs::path service = fs::path(dir) / "monado-service";
      if (dir.empty() || !fs::is_regular_file(service, ec))
        continue;
      // Through the profile's symlink to the real package.
      for (const fs::path &bin : {fs::canonical(service, ec).parent_path(),
                                  fs::path(dir)})
        if (const MonadoInstall m = MonadoUnder(bin.parent_path()); m.Found())
          return m;
    }
  }
  for (const char *prefix : {"/run/current-system/sw", "/usr", "/usr/local"})
    if (const MonadoInstall m = MonadoUnder(prefix); m.Found())
      return m;
#endif
  return {};
}

bool XrSimulator::Start(bool keyboardMouse, std::string &error) {
  if (state_ != State::Stopped)
    return true;
  install_ = FindMonado();
  if (!install_.Found()) {
    error = "Monado (the OpenXR simulator) was not found. Start the editor "
            "from this repo's nix-shell, or install your distro's monado "
            "package.";
    return false;
  }
  const fs::path socket = SocketPath();
  if (socket.empty()) {
    error = "XDG_RUNTIME_DIR is not set; Monado needs it";
    return false;
  }
  if (SocketAlive(socket)) {
    state_ = State::External;
    return true;
  }
  std::error_code ec;
  fs::remove(socket, ec); // left by a crash: its return means "ready"

  ProcessOptions o;
  o.program = install_.service.string();
  // It quits when stdin closes and refuses to start on /dev/null, which is
  // what an editor opened from the Hub or a desktop icon has.
  o.ownStdin = true;
  // In a window instead of taking over a headset's display.
  o.env = {{"XRT_COMPOSITOR_FORCE_XCB", "1"}};
  if (keyboardMouse) {
    o.env.push_back({"QWERTY_ENABLE", "1"});
    o.env.push_back({"XRT_DEBUG_GUI", "1"}); // its window reads the keys
  } else {
    o.env.push_back({"SIMULATED_ENABLE", "1"});
  }
  auto process = std::make_shared<Process>();
  if (!process->Start(o, error))
    return false;
  auto output = std::make_shared<Output>();
  std::thread([process, output] {
    std::string pending;
    char buffer[4096];
    long n;
    while ((n = process->Read(buffer, sizeof buffer)) > 0) {
      pending.append(buffer, (size_t)n);
      size_t newline;
      while ((newline = pending.find('\n')) != std::string::npos) {
        std::lock_guard<std::mutex> lock(output->mutex);
        output->lines.push_back(pending.substr(0, newline));
        pending.erase(0, newline + 1);
      }
    }
  }).detach();
  process_ = process;
  output_ = output;
  started_ = std::chrono::steady_clock::now();
  state_ = State::Starting;
  return true;
}

void XrSimulator::Stop() {
  if (process_) {
    process_->Terminate();
    const auto ended = [this] {
      int code = 0;
      for (int i = 0; i < 50; ++i) {
        if (process_->TryWait(code))
          return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      return false;
    };
    // Monado 25.1 can hang while shutting down with its debug window open.
    if (!ended()) {
      process_->Kill();
      ended();
    }
  }
  process_.reset();
  output_.reset();
  state_ = State::Stopped;
}

void XrSimulator::Poll(std::vector<std::string> &log) {
  if (output_) {
    std::lock_guard<std::mutex> lock(output_->mutex);
    for (std::string &line : output_->lines)
      log.push_back(std::move(line));
    output_->lines.clear();
  }
  if (!process_)
    return;
  int code = 0;
  if (process_->TryWait(code)) {
    log.push_back("Simulator ended (exit code " + std::to_string(code) + ")");
    process_.reset();
    output_.reset();
    state_ = State::Stopped;
    return;
  }
  if (state_ != State::Starting)
    return;
  std::error_code ec;
  if (fs::exists(SocketPath(), ec)) {
    state_ = State::Running;
  } else if (std::chrono::steady_clock::now() - started_ >
             std::chrono::seconds(20)) {
    log.push_back("The simulator did not start within 20 seconds");
    Stop();
  }
}

std::vector<std::pair<std::string, std::string>>
XrSimulator::GameEnvironment() const {
  if (!Ready())
    return {};
  return {{"XR_RUNTIME_JSON", install_.manifest.string()}};
}

} // namespace ilmeee::XR
