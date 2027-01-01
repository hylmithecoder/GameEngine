// AudioEngine + VideoDecoder without a window: WAV/OGG decoding, the PCM
// ring, voices draining through SDL's dummy audio driver, and (when given a
// file) video frames, sound track and looping.
//
//   cmake --build build --target TestMedia
//   SDL_AUDIODRIVER=dummy ./build/bin/TestMedia [video.mp4] [clip.ogg]

#include "../include/core_engine/AudioEngine.hpp"
#include "../include/core_engine/MediaComponents.hpp"
#include "../include/core_engine/VideoDecoder.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace ilmeee;
namespace fs = std::filesystem;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(cond)) {                                                             \
      ++g_failures;                                                            \
      std::fprintf(stderr, "  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                          \
  } while (0)

// 16-bit mono PCM WAV with a 440 Hz tone.
static void WriteWav(const fs::path &p, int rate, float seconds) {
  const uint32_t n = (uint32_t)(rate * seconds);
  std::ofstream f(p, std::ios::binary);
  auto u32 = [&](uint32_t v) { f.write((const char *)&v, 4); };
  auto u16 = [&](uint16_t v) { f.write((const char *)&v, 2); };
  f.write("RIFF", 4);
  u32(36 + n * 2);
  f.write("WAVEfmt ", 8);
  u32(16);
  u16(1); // PCM
  u16(1); // mono
  u32((uint32_t)rate);
  u32((uint32_t)rate * 2);
  u16(2);
  u16(16);
  f.write("data", 4);
  u32(n * 2);
  for (uint32_t i = 0; i < n; ++i)
    u16((uint16_t)(int16_t)(12000 * std::sin(6.2831853 * 440.0 * i / rate)));
}

int main(int argc, char **argv) {
  const fs::path dir = fs::temp_directory_path() / "ilmeee-media-test";
  fs::create_directories(dir);

  // 1. Extension and URL checks.
  CHECK(IsAudioClipPath("a/b/Rain.OGG"));
  CHECK(IsAudioClipPath("x.wav"));
  CHECK(!IsAudioClipPath("x.mp4"));
  CHECK(IsVideoClipPath("intro.MP4"));
  CHECK(!IsVideoClipPath("intro.png"));
  CHECK(IsMediaUrl("https://cdn.example.com/audio/bgm.mp3?token=123"));
  CHECK(IsMediaUrl("http://stream.example.com:8000/live"));
  CHECK(!IsMediaUrl("/home/user/bgm.mp3"));
  CHECK(!IsMediaUrl("assets/audio/bgm.mp3"));
  CHECK(IsAudioClipPath("https://cdn.example.com/audio/bgm.mp3?token=123"));
  CHECK(IsAudioClipPath("http://stream.example.com:8000/live"));
  CHECK(!IsAudioClipPath("https://cdn.example.com/video/intro.mp4?token=123"));
  CHECK(IsVideoClipPath("https://cdn.example.com/video/intro.mp4?token=123#t=2"));
  CHECK(IsVideoClipPath("https://cdn.example.com/live/playlist.m3u8"));
  CHECK(IsVideoClipPath("https://stream.example.com/video_feed"));
  CHECK(!IsVideoClipPath("https://cdn.example.com/audio/bgm.ogg"));

  // 2. PCM ring keeps order and reports what is left.
  {
    PcmRing ring;
    float in[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    ring.Push(in, 4);
    float out[8] = {};
    CHECK(ring.Pull(out, 3) == 3);
    CHECK(out[0] == 1 && out[5] == 6);
    CHECK(ring.Frames() == 1);
    CHECK(ring.Pull(out, 3) == 1 && out[0] == 7);
    CHECK(!ring.Finished());
  }

  // 2c. Effects: off = bit for bit the input, filters cut the right side,
  // reverb rings on, sweeps never jump.
  {
    const auto tone = [](float hz, size_t n) {
      std::vector<float> s(n * 2);
      for (size_t i = 0; i < n; ++i)
        s[i * 2] = s[i * 2 + 1] = 0.5f * std::sin(6.2831853f * hz * (float)i / kAudioRate);
      return s;
    };
    const auto loudness = [](const std::vector<float> &s, size_t from) {
      double sum = 0;
      for (size_t i = from; i < s.size(); ++i) sum += s[i] * s[i];
      return std::sqrt(sum / (double)(s.size() - from));
    };
    const auto run = [](const AudioFx &a, const AudioFx &b, std::vector<float> s) {
      AudioFxState state;
      for (size_t at = 0; at < s.size(); at += 1024)
        state.Process(at < s.size() / 2 ? a : b, s.data() + at, std::min<size_t>(512, (s.size() - at) / 2));
      return s;
    };
    const auto low = tone(200, 9600), high = tone(5000, 9600);
    CHECK(!AudioFxState{}.Active({}));
    CHECK(run({}, {}, low) == low);
    const AudioFx water{.lowPass = 500};
    const AudioFx phone{.highPass = 1000};
    CHECK(loudness(run(water, water, high), 4000) < 0.02 * loudness(high, 4000));
    CHECK(loudness(run(water, water, low), 4000) > 0.9 * loudness(low, 4000));
    CHECK(loudness(run(phone, phone, low), 4000) < 0.06 * loudness(low, 4000));
    CHECK(loudness(run(phone, phone, high), 4000) > 0.95 * loudness(high, 4000));
    const auto sweep = run({}, water, low);
    float jump = 0, own = 0;
    for (size_t i = 2; i < low.size(); ++i) {
      jump = std::max(jump, std::fabs(sweep[i] - sweep[i - 2]));
      own = std::max(own, std::fabs(low[i] - low[i - 2]));
    }
    CHECK(jump < own * 1.5f); // no click where the filter comes in
    AudioFxState echo;
    std::vector<float> click(1024, 0.0f);
    click[0] = click[1] = 1.0f;
    echo.Process({.reverb = 1.0f}, click.data(), 512);
    CHECK(echo.TailFrames() > kAudioRate / 2 && echo.TailFrames() <= 8u * kAudioRate);
    double later = 0;
    for (int i = 0; i < 20; ++i) {
      std::fill(click.begin(), click.end(), 0.0f);
      echo.Process({.reverb = 1.0f}, click.data(), 512);
      later += loudness(click, 0);
    }
    CHECK(later > 1e-4 && std::isfinite(later));

    AudioMixSettings mix;
    mix.bus[0].volume = 0.5f;
    mix.bus[1] = {0.5f, {.pitch = 0.5f, .lowPass = 800, .reverb = 0.5f}};
    const auto out = MixAudio({.pitch = 0.5f, .lowPass = 2000, .reverb = 0.5f}, mix, 1);
    CHECK(out.volume == 0.25f && out.fx.pitch == 0.25f && out.fx.lowPass == 800);
    CHECK(std::fabs(out.fx.reverb - 0.75f) < 1e-5f);
    CHECK(MixAudio({}, {}, 2).fx == AudioFx{});
    CHECK(FindAudioBus("Music") == 1 && FindAudioBus("x") == -1);
  }

  // 2b. 3D processing: a source right beside the listener is heard in the
  // right ear only; ITD delays the far ear; ramps start from the target.
  {
    auto run = [](const VoiceSpatial &sp, int frames, float &maxL,
                  float &maxR, int &firstR) {
      SpatialState st;
      std::vector<float> buf((size_t)frames * 2);
      for (int f = 0; f < frames; ++f) // 440 Hz tone, same in both channels
        buf[f * 2] = buf[f * 2 + 1] =
            0.5f * (float)std::sin(6.2831853 * 440.0 * f / kAudioRate);
      Spatialize(st, sp, buf.data(), (size_t)frames);
      maxL = maxR = 0.0f;
      firstR = -1;
      for (int f = 0; f < frames; ++f) {
        maxL = std::max(maxL, std::fabs(buf[f * 2]));
        maxR = std::max(maxR, std::fabs(buf[f * 2 + 1]));
        if (firstR < 0 && std::fabs(buf[f * 2 + 1]) > 1e-4f)
          firstR = f;
      }
    };
    float mL, mR;
    int firstR;
    VoiceSpatial right;
    right.mono = true;
    right.gainL = 0.0f;
    right.gainR = 1.41421356f;
    run(right, 2048, mL, mR, firstR);
    CHECK(mL == 0.0f);             // nothing in the left ear
    CHECK(mR > 0.6f && mR < 0.75f); // 0.5 * sqrt(2)
    VoiceSpatial delayedR = right;
    delayedR.gainL = 1.0f;
    delayedR.gainR = 1.0f;
    delayedR.delayR = 30.0f;
    run(delayedR, 512, mL, mR, firstR);
    CHECK(firstR >= 29 && firstR <= 31); // right ear starts ~30 samples late
    VoiceSpatial dull = delayedR;
    dull.delayR = 0.0f;
    dull.lowpassR = 0.05f; // heavy low-pass: 440 Hz clearly attenuated
    run(dull, 4096, mL, mR, firstR);
    CHECK(mR < mL * 0.8f);
  }

  AudioEngine engine;

  // 3. WAV resampled to 48 kHz stereo.
  {
    const fs::path wav = dir / "tone.wav";
    WriteWav(wav, 22050, 0.5f);
    std::string err;
    auto clip = engine.LoadClip(wav.string(), &err);
    CHECK(clip != nullptr);
    if (clip) {
      const double frames = (double)clip->Frames();
      CHECK(std::fabs(frames - 24000.0) < 24000.0 * 0.02);
      float peak = 0.0f;
      for (float s : clip->samples)
        peak = std::max(peak, std::fabs(s));
      CHECK(peak > 0.3f && peak < 0.4f); // 12000 / 32768
    } else {
      std::fprintf(stderr, "  wav: %s\n", err.c_str());
    }
    CHECK(engine.LoadClip(wav.string()) == clip); // cached

    // 4. A voice drains through the (dummy) device in real time.
    if (clip && engine.Ensure()) {
      const VoiceId v = engine.PlayClip(clip, false);
      CHECK(v != 0);
      const auto t0 = std::chrono::steady_clock::now();
      while (std::chrono::steady_clock::now() - t0 <
             std::chrono::milliseconds(300)) {
        engine.Update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      const double played = engine.VoicePlayedSeconds(v);
      CHECK(played > 0.1 && played < 0.5);
      // The 0.5 s clip finishes and the voice is retired.
      const auto t1 = std::chrono::steady_clock::now();
      while (engine.IsVoiceActive(v) &&
             std::chrono::steady_clock::now() - t1 < std::chrono::seconds(2)) {
        engine.Update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(!engine.IsVoiceActive(v));
      // Pitch: twice as fast = over in half the time; 0 = holds its place.
      const auto seconds = [&](float pitch, double limit) {
        const VoiceId p = engine.PlayClip(clip, false);
        engine.SetVoiceFx(p, {.pitch = pitch});
        const auto from = std::chrono::steady_clock::now();
        double t = 0;
        while (engine.IsVoiceActive(p) && t < limit) {
          engine.Update();
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
          t = std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
        }
        engine.StopVoice(p);
        return t;
      };
      const double fast = seconds(2.0f, 3), slow = seconds(0.5f, 3);
      CHECK(fast > 0.15 && fast < 0.45 && slow > 0.8 && slow < 1.5);
      CHECK(seconds(0.0f, 0.8) >= 0.8);
    } else {
      std::fprintf(stderr, "  (no audio device; run with "
                           "SDL_AUDIODRIVER=dummy for voice checks)\n");
    }
  }

  // 5. Missing / bogus files fail cleanly.
  {
    std::string err;
    CHECK(engine.LoadClip((dir / "nope.wav").string(), &err) == nullptr);
    CHECK(!err.empty());
  }

  // 6. Optional: a video file.
  if (argc > 1 && VideoDecoder::Available()) {
    for (bool loop : {false, true}) {
      VideoDecoder dec;
      std::string err;
      CHECK(dec.Open(argv[1], loop, &err));
      VideoFrame f;
      int frames = 0;
      double lastPts = -1.0, maxPts = 0.0;
      bool monotonic = true;
      // Simulated 4 s of playback at 60 fps.
      for (int step = 0; step < 240; ++step) {
        const double clock = step / 60.0;
        for (int tries = 0; tries < 50; ++tries) {
          if (dec.TakeFrame(clock, f, frames == 0)) {
            ++frames;
            monotonic &= f.pts > lastPts;
            lastPts = f.pts;
            maxPts = std::max(maxPts, f.pts);
            break;
          }
          if (dec.Finished())
            break;
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (auto ring = dec.Audio()) {
          float sink[4096];
          ring->Pull(sink, 800); // consume like the mixer would
        }
      }
      CHECK(frames > 30);
      CHECK(monotonic);
      CHECK(f.width > 0 && f.width <= kMaxVideoWidth);
      CHECK(f.height > 0 && f.height <= kMaxVideoHeight);
      CHECK(f.rgba.size() == (size_t)f.width * f.height * 4);
      std::printf("  video loop=%d: %d frames, %dx%d, last pts %.2f, audio %s\n",
                  loop, frames, f.width, f.height, maxPts,
                  dec.Audio() ? "yes" : "no");
      if (loop)
        CHECK(maxPts > 3.0); // kept going past a short clip's end
      else
        CHECK(dec.Finished() || maxPts > 3.0);
    }
  }

  // 7. Optional: an Ogg Vorbis clip.
  if (argc > 2) {
    std::string err;
    auto clip = engine.LoadClip(argv[2], &err);
    CHECK(clip && clip->Frames() > 0);
    if (!clip)
      std::fprintf(stderr, "  ogg: %s\n", err.c_str());
  }

  fs::remove_all(dir);
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
