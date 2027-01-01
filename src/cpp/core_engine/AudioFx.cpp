#include "../../../include/core_engine/AudioFx.hpp"
#include "../../../include/core_engine/AudioEngine.hpp"
#include <cctype>

namespace ilmeee {

int FindAudioBus(std::string_view name) {
  for (int b = 0; b < kAudioBusCount; ++b) {
    const std::string_view id = kAudioBusIds[b];
    if (std::equal(id.begin(), id.end(), name.begin(), name.end(),
                   [](char a, char c) {
                     return a == (char)std::tolower((unsigned char)c);
                   }))
      return b;
  }
  return -1;
}

AudioBusSettings MixAudio(const AudioFx &own, const AudioMixSettings &mix,
                          int bus) {
  AudioBusSettings out;
  out.fx = own;
  float dry = 1.0f - own.reverb;
  const auto through = [&](const AudioBusSettings &b) {
    out.volume *= b.volume;
    out.fx.pitch *= b.fx.pitch;
    out.fx.lowPass = std::min(out.fx.lowPass, b.fx.lowPass);
    out.fx.highPass = std::max(out.fx.highPass, b.fx.highPass);
    // The size comes from whichever asks for the most reverb.
    if (b.fx.reverb > out.fx.reverb)
      out.fx.reverbSize = b.fx.reverbSize;
    out.fx.reverb = std::max(out.fx.reverb, b.fx.reverb);
    dry *= 1.0f - b.fx.reverb;
  };
  if (bus > 0 && bus < kAudioBusCount)
    through(mix.bus[(size_t)bus]);
  through(mix.bus[0]);
  out.fx.reverb = 1.0f - dry;
  out.fx.pitch = std::min(out.fx.pitch, 8.0f);
  return out;
}

// Freeverb (Jezar at Dreampoint, public domain): 8 damped comb filters in
// parallel, then 4 all-passes, with the right ear slightly detuned.
struct AudioFxState::Reverb {
  struct Comb {
    std::vector<float> buffer;
    size_t at = 0;
    float damped = 0.0f;
    float Run(float in, float feedback, float damp) {
      float &slot = buffer[at];
      const float out = slot;
      damped = out * (1.0f - damp) + damped * damp;
      slot = in + damped * feedback;
      if (++at == buffer.size())
        at = 0;
      return out;
    }
  };
  struct AllPass {
    std::vector<float> buffer;
    size_t at = 0;
    float Run(float in) {
      float &slot = buffer[at];
      const float held = slot;
      slot = in + held * 0.5f;
      if (++at == buffer.size())
        at = 0;
      return held - in;
    }
  };
  Comb comb[2][8];
  AllPass pass[2][4];
  float size = 0.6f;

  Reverb() {
    static constexpr int kComb[8] = {1116, 1188, 1277, 1356,
                                     1422, 1491, 1557, 1617};
    static constexpr int kPass[4] = {556, 441, 341, 225};
    const auto frames = [](int tuning, int ear) {
      return (size_t)((tuning + 23 * ear) * (double)kAudioRate / 44100.0);
    };
    for (int ear = 0; ear < 2; ++ear) {
      for (int i = 0; i < 8; ++i)
        comb[ear][i].buffer.assign(frames(kComb[i], ear), 0.0f);
      for (int i = 0; i < 4; ++i)
        pass[ear][i].buffer.assign(frames(kPass[i], ear), 0.0f);
    }
  }
  static float Feedback(float size) { return 0.70f + 0.28f * size; }
  float Run(int ear, float in, float feedback) {
    // The tiny offset keeps the decaying tail out of slow denormals.
    in = in * 0.03f + 1e-15f;
    float out = 0.0f;
    for (Comb &c : comb[ear])
      out += c.Run(in, feedback, 0.25f);
    for (AllPass &p : pass[ear])
      out = p.Run(out);
    return out;
  }
};

void AudioFxState::Sweep(Filter &f, bool high, float from, float to, float off,
                         float *frames, size_t n) {
  if (from == off && to == off) {
    f.on = false;
    return;
  }
  if (!f.on) {
    // Start where the unfiltered sound is, so switching on never clicks.
    f = {};
    f.on = true;
    for (int ch = 0; ch < 2 && !high; ++ch)
      f.ic2[ch] = frames[ch];
  }
  constexpr size_t kStep = 64;
  const float ratio = std::log(to / from);
  for (size_t start = 0; start < n; start += kStep) {
    const size_t end = std::min(n, start + kStep);
    const float hz = from * std::exp(ratio * (float)end / (float)n);
    const float g = std::tan(3.14159265f * std::min(hz, 0.45f * kAudioRate) /
                             (float)kAudioRate);
    constexpr float k = 1.41421356f; // Butterworth: no resonance
    const float a1 = 1.0f / (1.0f + g * (g + k));
    const float a2 = g * a1, a3 = g * a2;
    for (size_t i = start; i < end; ++i)
      for (int ch = 0; ch < 2; ++ch) {
        float &x = frames[i * 2 + (size_t)ch];
        const float v3 = x - f.ic2[ch];
        const float v1 = a1 * f.ic1[ch] + a2 * v3;
        const float v2 = f.ic2[ch] + a2 * f.ic1[ch] + a3 * v3;
        f.ic1[ch] = 2.0f * v1 - f.ic1[ch];
        f.ic2[ch] = 2.0f * v2 - f.ic2[ch];
        x = high ? x - k * v1 - v2 : v2;
      }
  }
}

void AudioFxState::Process(const AudioFx &target, float *frames, size_t n) {
  if (n == 0)
    return;
  if (!started_) {
    current_ = target;
    started_ = true;
  }
  const AudioFx from = current_;
  current_ = target;
  Sweep(low_, false, from.lowPass, target.lowPass, AudioFx::kLowPassOff, frames, n);
  Sweep(high_, true, from.highPass, target.highPass, AudioFx::kHighPassOff, frames, n);

  if (from.reverb <= 0.0f && target.reverb <= 0.0f) {
    reverb_.reset();
    return;
  }
  if (!reverb_)
    reverb_ = std::make_shared<Reverb>();
  reverb_->size = target.reverbSize;
  const float feedback = Reverb::Feedback(target.reverbSize);
  for (size_t i = 0; i < n; ++i) {
    const float mix = from.reverb + (target.reverb - from.reverb) *
                                        (float)(i + 1) / (float)n;
    float &l = frames[i * 2], &r = frames[i * 2 + 1];
    const float in = 0.5f * (l + r);
    const float dry = 1.0f - 0.7f * mix;
    l = l * dry + reverb_->Run(0, in, feedback) * mix;
    r = r * dry + reverb_->Run(1, in, feedback) * mix;
  }
}

size_t AudioFxState::TailFrames() const {
  if (!reverb_)
    return 0;
  // Time for the longest comb to fall by 60 dB.
  const double loops =
      -3.0 / std::log10((double)Reverb::Feedback(reverb_->size));
  return (size_t)std::min(loops * 1785.0, 8.0 * kAudioRate);
}

} // namespace ilmeee
