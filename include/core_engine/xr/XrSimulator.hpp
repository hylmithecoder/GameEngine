#pragma once
// Runs Monado, the open-source OpenXR runtime, as a headset simulator so VR
// can be tried without a headset: a window shows what the headset would, and
// keyboard + mouse move the head and controllers. Linux only; on Windows the
// Meta XR Simulator is activated in its own window instead.
//
// No OpenXR in here: the editor never talks to the runtime itself, it only
// starts the simulator and points the game at it (GameEnvironment).

#include "../Process.hpp"
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ilmeee::XR {

struct MonadoInstall {
  std::filesystem::path service;  // monado-service
  std::filesystem::path manifest; // openxr_monado.json
  bool Found() const { return !service.empty() && !manifest.empty(); }
};

// $ILMEEE_MONADO (an install prefix, set by shell.nix), then $PATH, then the
// usual prefixes.
MonadoInstall FindMonado();
// The install under one prefix; empty when either file is missing.
MonadoInstall MonadoUnder(const std::filesystem::path &prefix);

class XrSimulator {
public:
  enum class State {
    Stopped,
    Starting,
    Running,
    External, // a Monado somebody else started; used, never stopped
  };

  ~XrSimulator() { Stop(); }

  // Returns at once; Poll() until Running. `keyboardMouse` off: a plain
  // headset that slowly moves by itself, without controllers.
  bool Start(bool keyboardMouse, std::string &error);
  void Stop();
  // Per frame. New output lines are appended to `log`.
  void Poll(std::vector<std::string> &log);

  State GetState() const { return state_; }
  bool Ready() const {
    return state_ == State::Running || state_ == State::External;
  }
  // Extra environment for the game, so it uses this runtime whatever the
  // system's default is.
  std::vector<std::pair<std::string, std::string>> GameEnvironment() const;

private:
  struct Output;
  State state_ = State::Stopped;
  MonadoInstall install_;
  std::shared_ptr<Process> process_;
  std::shared_ptr<Output> output_;
  std::chrono::steady_clock::time_point started_{};
};

} // namespace ilmeee::XR
