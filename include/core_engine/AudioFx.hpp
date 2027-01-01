#pragma once
// Realtime sound effects: pitch, low-pass, high-pass and reverb, per Audio
// Source and per mixer bus. The defaults change nothing (and cost nothing).

#include "SceneParams.hpp"
#include <array>
#include <memory>
#include <string_view>
#include <vector>

namespace ilmeee {

struct AudioFx {
  static constexpr float kLowPassOff = 20000.0f;
  static constexpr float kHighPassOff = 20.0f;
  float pitch = 1.0f; // speed and pitch together: 0.5 = half speed, 0 = stopped
  float lowPass = kLowPassOff;   // Hz; highs above it are cut (500 = underwater)
  float highPass = kHighPassOff; // Hz; lows below it are cut (1000 = telephone)
  float reverb = 0.0f;     // 0 dry .. 1 mostly echo
  float reverbSize = 0.6f; // 0 small room .. 1 cathedral

  template <class S, class V> static void Fields(S &s, V &&v) {
    v("pitch", s.pitch, 0.0f, 4.0f);
    v("lowPass", s.lowPass, 20.0f, kLowPassOff);
    v("highPass", s.highPass, kHighPassOff, 20000.0f);
    v("reverb", s.reverb, 0.0f, 1.0f);
    v("reverbSize", s.reverbSize, 0.0f, 1.0f);
  }
  bool operator==(const AudioFx &) const = default;
};

// Mixer buses. Every Audio Source plays on one of Music..Ambience; all of
// them, plus video sound and cinematic one-shots, go through Master.
enum class AudioBus : int { Master = 0, Music, Sfx, Voice, Ambience };
inline constexpr int kAudioBusCount = 5;
inline constexpr const char *kAudioBusIds[kAudioBusCount] = {
    "master", "music", "sfx", "voice", "ambience"};
inline constexpr const char *kAudioBusLabels[kAudioBusCount] = {
    "Master", "Music", "Sfx", "Voice", "Ambience"};
int FindAudioBus(std::string_view name); // case-insensitive; -1 = unknown

struct AudioBusSettings {
  float volume = 1.0f;
  AudioFx fx;
  template <class S, class V> static void Fields(S &s, V &&v) {
    v("volume", s.volume, 0.0f, 2.0f);
    AudioFx::Fields(s.fx, v);
  }
  bool operator==(const AudioBusSettings &) const = default;
};

// Scene-wide mixer, saved with the scene. Names: "music.pitch", ...
struct AudioMixSettings {
  std::array<AudioBusSettings, kAudioBusCount> bus;
  template <class S, class V> static void Fields(S &s, V &&v) {
    for (int b = 0; b < kAudioBusCount; ++b)
      AudioBusSettings::Fields(s.bus[(size_t)b], Prefixed(kAudioBusIds[b], v));
  }
  bool operator==(const AudioMixSettings &) const = default;
};

// What a sound goes through: its own effects, then its bus, then Master.
// Volumes and pitches multiply, the stronger filter wins, reverbs add up.
AudioBusSettings MixAudio(const AudioFx &own, const AudioMixSettings &mix,
                          int bus);

// Filters + reverb of one voice. Every change is ramped across the block.
class AudioFxState {
public:
  // n interleaved stereo frames in place. Pitch is the mixer's job.
  void Process(const AudioFx &target, float *frames, size_t n);
  bool Active(const AudioFx &target) const {
    return Filtering(target) || Filtering(current_) || reverb_ != nullptr;
  }
  // How long the echo goes on after the sound ends, 0 without reverb.
  size_t TailFrames() const;

private:
  struct Reverb;
  struct Filter { // two-pole, 12 dB per octave, safe to sweep
    bool on = false;
    float ic1[2] = {}, ic2[2] = {};
  };
  static bool Filtering(const AudioFx &fx) {
    return fx.lowPass < AudioFx::kLowPassOff ||
           fx.highPass > AudioFx::kHighPassOff || fx.reverb > 0.0f;
  }
  static void Sweep(Filter &f, bool high, float from, float to, float off,
                    float *frames, size_t n);

  AudioFx current_;
  bool started_ = false;
  Filter low_, high_;
  std::shared_ptr<Reverb> reverb_; // shared: destructor lives in the .cpp
};

} // namespace ilmeee
