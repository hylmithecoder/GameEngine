#pragma once
// Voice chat building blocks without any audio device: codecs, the receive
// jitter buffer and the voice-activity gate. VoiceChat.hpp wires them to SDL
// (microphone + speakers) and to CollabClient (network). Unit-tested in
// test/TestVoiceChat.cpp.
//
// Audio inside the engine is always 48 kHz mono int16, 20 ms frames (960
// samples). On the wire:
//   Opus  (codec 1): libopus VOIP mode, ~24 kbit/s, in-band FEC. Only when the
//                    build found libopus (ILMEEE_HAS_OPUS).
//   ADPCM (codec 2): IMA ADPCM at 16 kHz, 4 bit/sample = 64 kbit/s. Always
//                    available, so every build can talk to every other one.
// The sender uses Opus only when every listener announced it can decode it.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ilmeee::voice {

inline constexpr int kSampleRate = 48000;
inline constexpr int kFrameMs = 20;
inline constexpr int kFrameSamples = kSampleRate * kFrameMs / 1000; // 960

enum class Codec : std::uint8_t { None = 0, Opus = 1, Adpcm = 2 };

const char *CodecName(Codec c);           // "opus", "adpcm", ""
Codec CodecFromName(const std::string &name);
bool OpusAvailable();
// What this build can decode, best first (sent with voice.join).
std::vector<std::string> SupportedCodecs();
// Best codec we can encode that every listener can decode. `listeners` =
// the codec lists of the other voice members (empty list = nobody listens).
Codec ChooseCodec(const std::vector<std::vector<std::string>> &listeners);

class Encoder {
public:
  virtual ~Encoder() = default;
  virtual Codec Kind() const = 0;
  // One frame of kFrameSamples samples -> out (replaced). False on error.
  virtual bool Encode(const std::int16_t *pcm, std::vector<std::uint8_t> &out) = 0;
};

class Decoder {
public:
  virtual ~Decoder() = default;
  virtual Codec Kind() const = 0;
  // Appends kFrameSamples samples. False (and nothing appended) when the
  // packet is corrupt.
  virtual bool Decode(const std::uint8_t *data, std::size_t size,
                      std::vector<std::int16_t> &pcm) = 0;
  // A frame was lost: appends kFrameSamples of concealment. `next` = the
  // following packet if it already arrived (Opus recovers from its FEC).
  virtual void Conceal(const std::uint8_t *next, std::size_t nextSize,
                       std::vector<std::int16_t> &pcm) = 0;
};

// nullptr when the codec is not available in this build.
std::unique_ptr<Encoder> MakeEncoder(Codec codec, int bitrate = 24000);
std::unique_ptr<Decoder> MakeDecoder(Codec codec);

// ---- IMA ADPCM (exposed for tests) -------------------------------------------

struct AdpcmState {
  std::int16_t predictor = 0;
  std::uint8_t index = 0;
};
// Encodes an even number of samples; out = 4-byte header (state before the
// block) + one nibble per sample.
void AdpcmEncode(const std::int16_t *in, std::size_t n, AdpcmState &state,
                 std::vector<std::uint8_t> &out);
// Decodes a block made by AdpcmEncode; appends the samples. False if malformed.
bool AdpcmDecode(const std::uint8_t *data, std::size_t size, std::vector<std::int16_t> &out);

// ---- jitter buffer -----------------------------------------------------------

// Reorders packets by their 16-bit sequence number (wrapping), waits for a
// short prefill before playing, conceals gaps and caps the delay. Driven by
// the playback side: call Pop() whenever another 20 ms of audio is needed.
class JitterBuffer {
public:
  struct Packet {
    bool used = false;
    std::uint16_t seq = 0;
    Codec codec = Codec::None;
    std::vector<std::uint8_t> data;
  };
  enum class Result {
    Frame,     // `packet` is the next frame
    Lost,      // the next frame is missing: conceal (`next` may help)
    Buffering, // not enough queued yet: play silence
  };
  struct Out {
    Result result = Result::Buffering;
    const Packet *packet = nullptr; // Frame
    const Packet *next = nullptr;   // Lost: the following packet, if here
  };

  // prefill: frames to collect before starting (or prefillMs since the first
  // arrived, whichever comes first); maxFrames: above this the oldest are
  // skipped so the delay cannot grow forever.
  explicit JitterBuffer(int prefill = 3, int maxFrames = 12);

  void Push(std::uint16_t seq, Codec codec, const std::uint8_t *data, std::size_t size,
            std::uint64_t nowMs);
  // The returned pointers stay valid until the next Push/Pop/Reset.
  Out Pop(std::uint64_t nowMs);
  void Reset();

  std::size_t Size() const { return count_; }
  bool Playing() const { return playing_; }

  // statistics
  std::uint64_t received = 0, lost = 0, late = 0, skipped = 0;

private:
  static constexpr std::size_t kSlots = 64;
  Packet &Slot(std::uint16_t seq) { return slots_[seq % kSlots]; }
  void Take(Packet &p);

  std::vector<Packet> slots_;
  Packet current_; // what the last Pop handed out
  std::size_t count_ = 0;
  int prefill_, maxFrames_;
  bool playing_ = false;
  std::uint16_t next_ = 0;
  bool havePlayed_ = false;
  std::uint16_t lastPlayed_ = 0;
  std::uint64_t firstArrivalMs_ = 0;
  int missStreak_ = 0;
};

// ---- level + voice activity --------------------------------------------------

// RMS level of a frame in dBFS (-96 for silence).
float LevelDb(const std::int16_t *pcm, std::size_t n);

// Open while the level is above the threshold, and for `hangMs` after it
// dropped (so word endings are not cut).
class VoiceGate {
public:
  float thresholdDb = -45.0f;
  int hangMs = 400;
  bool Update(float levelDb, int frameMs = kFrameMs);
  bool Open() const { return hold_ > 0; }
  void Reset() { hold_ = 0; }

private:
  int hold_ = 0;
};

// Applies `gain` with saturation.
void ApplyGain(std::int16_t *pcm, std::size_t n, float gain);

} // namespace ilmeee::voice
