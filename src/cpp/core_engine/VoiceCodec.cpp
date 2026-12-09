#include "../../../include/core_engine/VoiceCodec.hpp"

#include <algorithm>
#include <cmath>

#ifdef ILMEEE_HAS_OPUS
#include <opus.h>
#endif

namespace ilmeee::voice {

const char *CodecName(Codec c) {
  switch (c) {
  case Codec::Opus: return "opus";
  case Codec::Adpcm: return "adpcm";
  case Codec::None: break;
  }
  return "";
}

Codec CodecFromName(const std::string &name) {
  if (name == "opus")
    return Codec::Opus;
  if (name == "adpcm")
    return Codec::Adpcm;
  return Codec::None;
}

bool OpusAvailable() {
#ifdef ILMEEE_HAS_OPUS
  return true;
#else
  return false;
#endif
}

std::vector<std::string> SupportedCodecs() {
  std::vector<std::string> out;
  if (OpusAvailable())
    out.emplace_back("opus");
  out.emplace_back("adpcm");
  return out;
}

Codec ChooseCodec(const std::vector<std::vector<std::string>> &listeners) {
  auto everyoneHas = [&](const char *name) {
    for (const auto &l : listeners) {
      // A client that announced nothing is assumed to know only the baseline.
      if (l.empty()) {
        if (std::string(name) != "adpcm")
          return false;
        continue;
      }
      if (std::find(l.begin(), l.end(), name) == l.end())
        return false;
    }
    return true;
  };
  if (OpusAvailable() && everyoneHas("opus"))
    return Codec::Opus;
  return Codec::Adpcm;
}

// ---- IMA ADPCM ---------------------------------------------------------------

namespace {

constexpr int kIndexTable[16] = {-1, -1, -1, -1, 2, 4, 6, 8,
                                 -1, -1, -1, -1, 2, 4, 6, 8};
constexpr int kStepTable[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,
    21,    23,    25,    28,    31,    34,    37,    41,    45,    50,    55,
    60,    66,    73,    80,    88,    97,    107,   118,   130,   143,   157,
    173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,
    494,   544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,
    1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,  3660,
    4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442,
    11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767};

std::int16_t Clamp16(int v) {
  return static_cast<std::int16_t>(std::clamp(v, -32768, 32767));
}

// Decodes one nibble, updating predictor/index (shared by both directions so
// the encoder tracks exactly what the decoder will reconstruct).
int Step(int nibble, int &predictor, int &index) {
  const int step = kStepTable[index];
  int diff = step >> 3;
  if (nibble & 4)
    diff += step;
  if (nibble & 2)
    diff += step >> 1;
  if (nibble & 1)
    diff += step >> 2;
  predictor = (nibble & 8) ? predictor - diff : predictor + diff;
  predictor = std::clamp(predictor, -32768, 32767);
  index = std::clamp(index + kIndexTable[nibble], 0, 88);
  return predictor;
}

int EncodeSample(int sample, int &predictor, int &index) {
  const int step = kStepTable[index];
  int diff = sample - predictor;
  int nibble = 0;
  if (diff < 0) {
    nibble = 8;
    diff = -diff;
  }
  if (diff >= step) {
    nibble |= 4;
    diff -= step;
  }
  if (diff >= step >> 1) {
    nibble |= 2;
    diff -= step >> 1;
  }
  if (diff >= step >> 2)
    nibble |= 1;
  Step(nibble, predictor, index);
  return nibble;
}

constexpr int kAdpcmRate = 16000;
constexpr int kDecim = kSampleRate / kAdpcmRate;          // 3
constexpr int kAdpcmFrame = kFrameSamples / kDecim;       // 320
constexpr std::size_t kAdpcmBytes = 4 + kAdpcmFrame / 2;  // 164

} // namespace

void AdpcmEncode(const std::int16_t *in, std::size_t n, AdpcmState &state,
                 std::vector<std::uint8_t> &out) {
  out.clear();
  out.reserve(4 + n / 2);
  out.push_back(static_cast<std::uint8_t>(state.predictor & 0xff));
  out.push_back(static_cast<std::uint8_t>((state.predictor >> 8) & 0xff));
  out.push_back(state.index);
  out.push_back(0);
  int predictor = state.predictor, index = state.index;
  for (std::size_t i = 0; i + 1 < n; i += 2) {
    const int lo = EncodeSample(in[i], predictor, index);
    const int hi = EncodeSample(in[i + 1], predictor, index);
    out.push_back(static_cast<std::uint8_t>(lo | (hi << 4)));
  }
  state.predictor = static_cast<std::int16_t>(predictor);
  state.index = static_cast<std::uint8_t>(index);
}

bool AdpcmDecode(const std::uint8_t *data, std::size_t size, std::vector<std::int16_t> &out) {
  if (size < 5 || data[2] > 88)
    return false;
  int predictor = static_cast<std::int16_t>(data[0] | (data[1] << 8));
  int index = data[2];
  out.reserve(out.size() + (size - 4) * 2);
  for (std::size_t i = 4; i < size; ++i) {
    out.push_back(Clamp16(Step(data[i] & 0x0f, predictor, index)));
    out.push_back(Clamp16(Step(data[i] >> 4, predictor, index)));
  }
  return true;
}

namespace {

class AdpcmEncoder final : public Encoder {
public:
  Codec Kind() const override { return Codec::Adpcm; }
  bool Encode(const std::int16_t *pcm, std::vector<std::uint8_t> &out) override {
    // 48 kHz -> 16 kHz: average each group of 3 (a cheap low-pass + decimate).
    std::int16_t low[kAdpcmFrame];
    for (int i = 0; i < kAdpcmFrame; ++i) {
      const int sum = pcm[i * kDecim] + pcm[i * kDecim + 1] + pcm[i * kDecim + 2];
      low[i] = Clamp16(sum / kDecim);
    }
    AdpcmEncode(low, kAdpcmFrame, state_, out);
    return true;
  }

private:
  AdpcmState state_;
};

class AdpcmDecoder final : public Decoder {
public:
  Codec Kind() const override { return Codec::Adpcm; }
  bool Decode(const std::uint8_t *data, std::size_t size,
              std::vector<std::int16_t> &pcm) override {
    if (size != kAdpcmBytes)
      return false;
    low_.clear();
    if (!AdpcmDecode(data, size, low_) || low_.size() != (std::size_t)kAdpcmFrame)
      return false;
    // 16 kHz -> 48 kHz, linear interpolation from the previous sample.
    for (int i = 0; i < kAdpcmFrame; ++i) {
      const int a = i == 0 ? prev_ : low_[i - 1];
      const int b = low_[i];
      for (int k = 1; k <= kDecim; ++k)
        pcm.push_back(Clamp16(a + (b - a) * k / kDecim));
    }
    prev_ = low_.back();
    return true;
  }
  void Conceal(const std::uint8_t *, std::size_t, std::vector<std::int16_t> &pcm) override {
    // Fade out from the last sample: no click, no buzz.
    for (int i = 0; i < kFrameSamples; ++i)
      pcm.push_back(static_cast<std::int16_t>(prev_ * (kFrameSamples - 1 - i) / kFrameSamples));
    prev_ = 0;
  }

private:
  std::vector<std::int16_t> low_;
  int prev_ = 0;
};

#ifdef ILMEEE_HAS_OPUS
class OpusEncoderImpl final : public Encoder {
public:
  explicit OpusEncoderImpl(int bitrate) {
    int err = 0;
    enc_ = opus_encoder_create(kSampleRate, 1, OPUS_APPLICATION_VOIP, &err);
    if (err != OPUS_OK) {
      enc_ = nullptr;
      return;
    }
    opus_encoder_ctl(enc_, OPUS_SET_BITRATE(bitrate));
    opus_encoder_ctl(enc_, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    opus_encoder_ctl(enc_, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(enc_, OPUS_SET_PACKET_LOSS_PERC(10));
    opus_encoder_ctl(enc_, OPUS_SET_COMPLEXITY(6));
  }
  ~OpusEncoderImpl() override {
    if (enc_)
      opus_encoder_destroy(enc_);
  }
  bool Ok() const { return enc_ != nullptr; }
  Codec Kind() const override { return Codec::Opus; }
  bool Encode(const std::int16_t *pcm, std::vector<std::uint8_t> &out) override {
    out.resize(1275);
    const int n = opus_encode(enc_, pcm, kFrameSamples, out.data(), (opus_int32)out.size());
    if (n <= 0 || n > 1200)
      return false;
    out.resize((std::size_t)n);
    return true;
  }

private:
  OpusEncoder *enc_ = nullptr;
};

class OpusDecoderImpl final : public Decoder {
public:
  OpusDecoderImpl() {
    int err = 0;
    dec_ = opus_decoder_create(kSampleRate, 1, &err);
    if (err != OPUS_OK)
      dec_ = nullptr;
  }
  ~OpusDecoderImpl() override {
    if (dec_)
      opus_decoder_destroy(dec_);
  }
  bool Ok() const { return dec_ != nullptr; }
  Codec Kind() const override { return Codec::Opus; }
  bool Decode(const std::uint8_t *data, std::size_t size,
              std::vector<std::int16_t> &pcm) override {
    const std::size_t at = pcm.size();
    pcm.resize(at + kFrameSamples);
    const int n = opus_decode(dec_, data, (opus_int32)size, pcm.data() + at, kFrameSamples, 0);
    if (n != kFrameSamples) {
      pcm.resize(at);
      return false;
    }
    return true;
  }
  void Conceal(const std::uint8_t *next, std::size_t nextSize,
               std::vector<std::int16_t> &pcm) override {
    const std::size_t at = pcm.size();
    pcm.resize(at + kFrameSamples);
    int n = -1;
    if (next && nextSize)
      n = opus_decode(dec_, next, (opus_int32)nextSize, pcm.data() + at, kFrameSamples, 1);
    if (n != kFrameSamples)
      n = opus_decode(dec_, nullptr, 0, pcm.data() + at, kFrameSamples, 0);
    if (n != kFrameSamples)
      std::fill(pcm.begin() + (std::ptrdiff_t)at, pcm.end(), std::int16_t{0});
  }

private:
  OpusDecoder *dec_ = nullptr;
};
#endif

} // namespace

std::unique_ptr<Encoder> MakeEncoder(Codec codec, int bitrate) {
  switch (codec) {
  case Codec::Adpcm: return std::make_unique<AdpcmEncoder>();
  case Codec::Opus:
#ifdef ILMEEE_HAS_OPUS
    if (auto e = std::make_unique<OpusEncoderImpl>(bitrate); e->Ok())
      return e;
#endif
    (void)bitrate;
    return nullptr;
  case Codec::None: break;
  }
  return nullptr;
}

std::unique_ptr<Decoder> MakeDecoder(Codec codec) {
  switch (codec) {
  case Codec::Adpcm: return std::make_unique<AdpcmDecoder>();
  case Codec::Opus:
#ifdef ILMEEE_HAS_OPUS
    if (auto d = std::make_unique<OpusDecoderImpl>(); d->Ok())
      return d;
#endif
    return nullptr;
  case Codec::None: break;
  }
  return nullptr;
}

// ---- jitter buffer -----------------------------------------------------------

namespace {
// Signed distance a - b on the wrapping 16-bit sequence.
int SeqDiff(std::uint16_t a, std::uint16_t b) {
  return static_cast<std::int16_t>(static_cast<std::uint16_t>(a - b));
}
} // namespace

JitterBuffer::JitterBuffer(int prefill, int maxFrames)
    : slots_(kSlots), prefill_(std::max(1, prefill)),
      maxFrames_(std::clamp(maxFrames, std::max(1, prefill) + 1, (int)kSlots / 2)) {}

void JitterBuffer::Reset() {
  for (auto &s : slots_) {
    s.used = false;
    s.data.clear();
  }
  count_ = 0;
  playing_ = false;
  havePlayed_ = false;
  missStreak_ = 0;
}

void JitterBuffer::Take(Packet &p) {
  p.used = false;
  --count_;
}

void JitterBuffer::Push(std::uint16_t seq, Codec codec, const std::uint8_t *data,
                        std::size_t size, std::uint64_t nowMs) {
  if (!data || size == 0)
    return;
  // Already played (or concealed) that one: too late to be useful. A huge
  // negative distance means the sender restarted its counter instead.
  if (havePlayed_) {
    const int d = SeqDiff(seq, lastPlayed_);
    if (d <= 0 && d > -(int)kSlots * 4) {
      ++late;
      return;
    }
  }
  // Too far from what we hold (sender restarted, long stall): start over.
  for (const auto &s : slots_)
    if (s.used) {
      if (std::abs(SeqDiff(seq, s.seq)) >= (int)kSlots - 1) {
        Reset();
      }
      break;
    }
  if (playing_ && SeqDiff(seq, next_) >= (int)kSlots - 1) {
    Reset();
  }
  Packet &p = Slot(seq);
  if (p.used) {
    if (p.seq == seq)
      return; // duplicate
    Take(p); // an old one nobody played: overwritten
    ++skipped;
  }
  p.used = true;
  p.seq = seq;
  p.codec = codec;
  p.data.assign(data, data + size);
  ++count_;
  ++received;
  if (count_ == 1 && !playing_)
    firstArrivalMs_ = nowMs;
}

JitterBuffer::Out JitterBuffer::Pop(std::uint64_t nowMs) {
  Out out;
  if (!playing_) {
    if (count_ == 0)
      return out;
    if ((int)count_ < prefill_ &&
        nowMs - firstArrivalMs_ < (std::uint64_t)(prefill_ * kFrameMs))
      return out;
    // Start at the oldest packet we hold.
    const Packet *ref = nullptr;
    for (const auto &s : slots_)
      if (s.used && (!ref || SeqDiff(s.seq, ref->seq) < 0))
        ref = &s;
    next_ = ref->seq;
    playing_ = true;
    missStreak_ = 0;
  }
  // Too much queued (e.g. after the editor stalled): skip the oldest.
  while ((int)count_ > maxFrames_) {
    Packet &p = Slot(next_);
    if (p.used && p.seq == next_) {
      Take(p);
      ++skipped;
    }
    lastPlayed_ = next_++;
    havePlayed_ = true;
  }
  if (count_ == 0) {
    playing_ = false; // ran dry: the speaker paused (or the network did)
    return out;
  }
  Packet &p = Slot(next_);
  lastPlayed_ = next_;
  havePlayed_ = true;
  ++next_;
  if (p.used && p.seq == lastPlayed_) {
    current_.seq = p.seq;
    current_.codec = p.codec;
    current_.data.swap(p.data);
    current_.used = true;
    Take(p);
    missStreak_ = 0;
    out.result = Result::Frame;
    out.packet = &current_;
    return out;
  }
  ++lost;
  if (++missStreak_ > maxFrames_) {
    // A hole longer than we would ever wait: rebuffer from what we have.
    playing_ = false;
    missStreak_ = 0;
    return out;
  }
  Packet &n = Slot(next_);
  out.result = Result::Lost;
  out.next = (n.used && n.seq == next_) ? &n : nullptr;
  return out;
}

// ---- level + gate ------------------------------------------------------------

float LevelDb(const std::int16_t *pcm, std::size_t n) {
  if (n == 0)
    return -96.0f;
  double sum = 0.0;
  for (std::size_t i = 0; i < n; ++i)
    sum += double(pcm[i]) * double(pcm[i]);
  const double rms = std::sqrt(sum / double(n)) / 32768.0;
  if (rms <= 1e-5)
    return -96.0f;
  return std::max(-96.0f, float(20.0 * std::log10(rms)));
}

bool VoiceGate::Update(float levelDb, int frameMs) {
  if (levelDb >= thresholdDb)
    hold_ = std::max(hangMs, frameMs);
  else
    hold_ = std::max(0, hold_ - frameMs);
  return Open();
}

void ApplyGain(std::int16_t *pcm, std::size_t n, float gain) {
  if (gain == 1.0f)
    return;
  for (std::size_t i = 0; i < n; ++i)
    pcm[i] = Clamp16(int(std::lround(pcm[i] * gain)));
}

} // namespace ilmeee::voice
