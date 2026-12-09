// Voice chat building blocks without audio devices: wire frames, codecs,
// jitter buffer, voice gate. The online part (two CollabClients chatting and
// sending voice through a real server) is in test/net/TestCollabClient.cpp.
//
//   cmake --build build --target TestVoiceChat && ./build/bin/TestVoiceChat

#include "../include/core_engine/VoiceCodec.hpp"
#include "../include/core_engine/net/VoicePacket.hpp"

#include <cmath>
#include <cstdio>
#include <functional>
#include <numbers>

using namespace ilmeee;
using namespace ilmeee::voice;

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

static void Run(const char *name, const std::function<void()> &test) {
  int before = g_failures;
  test();
  std::printf("%s %s\n", g_failures == before ? "[ OK ]" : "[FAIL]", name);
}

static std::vector<std::int16_t> Sine(int frames, float hz, float amp, int phase0 = 0) {
  std::vector<std::int16_t> pcm((std::size_t)frames * kFrameSamples);
  for (std::size_t i = 0; i < pcm.size(); ++i)
    pcm[i] = (std::int16_t)std::lround(
        amp * 32767.0 * std::sin(2.0 * std::numbers::pi * hz * double(i + phase0) / kSampleRate));
  return pcm;
}

// Signal-to-noise in dB of `got` against `want`, best alignment within
// `maxLag` samples (codecs may delay a little).
static double Snr(const std::vector<std::int16_t> &want, const std::vector<std::int16_t> &got,
                  int maxLag, int skip) {
  double best = -100.0;
  for (int lag = 0; lag <= maxLag; ++lag) {
    double sig = 0, noise = 0;
    for (std::size_t i = (std::size_t)skip; i + (std::size_t)lag < got.size() && i < want.size();
         ++i) {
      const double w = want[i], g = got[i + (std::size_t)lag];
      sig += w * w;
      noise += (w - g) * (w - g);
    }
    if (noise <= 0)
      return 200.0;
    best = std::max(best, 10.0 * std::log10(sig / noise));
  }
  return best;
}

static void TestPackets() {
  const std::uint8_t payload[] = {9, 8, 7};
  const auto up = net::PackVoiceUp(2, 0x1234, payload);
  CHECK(up.size() == 7);
  CHECK(up[0] == net::kVoiceUp && up[1] == 2 && up[2] == 0x34 && up[3] == 0x12 && up[6] == 7);

  // what the server makes of it (server/realtime/src/voice.rs relay_frame)
  std::vector<std::uint8_t> down = {net::kVoiceDown, 2, 0x34, 0x12, 0xDD, 0xCC, 0xBB, 0xAA, 9, 8, 7};
  net::VoiceDownFrame f;
  CHECK(net::ParseVoiceDown(down, f));
  CHECK(f.codec == 2 && f.seq == 0x1234 && f.from == 0xAABBCCDD);
  CHECK(f.payload.size() == 3 && f.payload[0] == 9);

  CHECK(!net::ParseVoiceDown({}, f));
  CHECK(!net::ParseVoiceDown(std::vector<std::uint8_t>(down.begin(), down.begin() + 8), f));
  auto wrongKind = down;
  wrongKind[0] = net::kVoiceUp;
  CHECK(!net::ParseVoiceDown(wrongKind, f));
  auto codec0 = down;
  codec0[1] = 0;
  CHECK(!net::ParseVoiceDown(codec0, f));
  std::vector<std::uint8_t> huge(net::kVoiceDownHeader + net::kVoiceMaxPayload + 1, 1);
  huge[0] = net::kVoiceDown;
  CHECK(!net::ParseVoiceDown(huge, f));
}

static void TestCodecChoice() {
  CHECK(CodecFromName("opus") == Codec::Opus);
  CHECK(CodecFromName("adpcm") == Codec::Adpcm);
  CHECK(CodecFromName("mp3") == Codec::None);
  CHECK(std::string(CodecName(Codec::Adpcm)) == "adpcm");
  const auto mine = SupportedCodecs();
  CHECK(!mine.empty() && mine.back() == "adpcm");
  CHECK((mine.front() == "opus") == OpusAvailable());

  const Codec best = OpusAvailable() ? Codec::Opus : Codec::Adpcm;
  CHECK(ChooseCodec({}) == best);
  CHECK(ChooseCodec({{"opus", "adpcm"}, {"opus", "adpcm"}}) == best);
  // one listener without Opus forces the baseline for everyone
  CHECK(ChooseCodec({{"opus", "adpcm"}, {"adpcm"}}) == Codec::Adpcm);
  // a listener that announced nothing is assumed to know only ADPCM
  CHECK(ChooseCodec({{}}) == Codec::Adpcm);
}

static void TestAdpcm() {
  // raw block round trip at 16 kHz
  std::vector<std::int16_t> in(320);
  for (std::size_t i = 0; i < in.size(); ++i)
    in[i] = (std::int16_t)(8000 * std::sin(i * 0.2));
  AdpcmState st;
  std::vector<std::uint8_t> block;
  AdpcmEncode(in.data(), in.size(), st, block);
  CHECK(block.size() == 4 + 160);
  std::vector<std::int16_t> out;
  CHECK(AdpcmDecode(block.data(), block.size(), out));
  CHECK(out.size() == in.size());
  CHECK(Snr(in, out, 0, 16) > 20.0);
  std::uint8_t bad[] = {0, 0, 200, 0, 1};
  CHECK(!AdpcmDecode(bad, sizeof bad, out)); // step index out of range

  // full 48 kHz frames through the codec objects
  auto enc = MakeEncoder(Codec::Adpcm);
  auto dec = MakeDecoder(Codec::Adpcm);
  CHECK(enc && dec && enc->Kind() == Codec::Adpcm);
  const auto speech = Sine(10, 440.0f, 0.4f);
  std::vector<std::int16_t> decoded;
  std::vector<std::uint8_t> pkt;
  for (int f = 0; f < 10; ++f) {
    CHECK(enc->Encode(speech.data() + f * kFrameSamples, pkt));
    CHECK(pkt.size() == 164); // 64 kbit/s
    CHECK(dec->Decode(pkt.data(), pkt.size(), decoded));
  }
  CHECK(decoded.size() == speech.size());
  CHECK(Snr(speech, decoded, 6, kFrameSamples) > 15.0);
  CHECK(!dec->Decode(pkt.data(), pkt.size() - 1, decoded)); // wrong size
  // concealment keeps the frame length and fades to silence
  const std::size_t before = decoded.size();
  dec->Conceal(nullptr, 0, decoded);
  CHECK(decoded.size() == before + kFrameSamples);
  CHECK(decoded.back() == 0);
}

static void TestOpus() {
  if (!OpusAvailable()) {
    CHECK(!MakeEncoder(Codec::Opus));
    CHECK(!MakeDecoder(Codec::Opus));
    std::printf("       (built without libopus: ADPCM only)\n");
    return;
  }
  auto enc = MakeEncoder(Codec::Opus, 24000);
  auto dec = MakeDecoder(Codec::Opus);
  CHECK(enc && dec);
  const auto speech = Sine(50, 330.0f, 0.3f);
  std::vector<std::int16_t> decoded;
  std::vector<std::uint8_t> pkt;
  std::size_t bytes = 0;
  std::vector<std::uint8_t> next;
  for (int f = 0; f < 50; ++f) {
    CHECK(enc->Encode(speech.data() + f * kFrameSamples, pkt));
    CHECK(!pkt.empty() && pkt.size() <= net::kVoiceMaxPayload);
    bytes += pkt.size();
    if (f == 30) {
      next = pkt; // pretend frame 30 is lost, 31 recovers it through FEC
      continue;
    }
    if (f == 31)
      dec->Conceal(pkt.data(), pkt.size(), decoded);
    CHECK(dec->Decode(pkt.data(), pkt.size(), decoded));
  }
  CHECK(decoded.size() == speech.size());
  // ~24 kbit/s = 60 bytes per 20 ms frame; allow headroom for the encoder
  CHECK(bytes / 50 < 120);
  // a lossy codec with lookahead: compare the steady part loosely
  CHECK(Snr(std::vector<std::int16_t>(speech.begin(), speech.begin() + 20 * kFrameSamples),
            std::vector<std::int16_t>(decoded.begin(), decoded.begin() + 21 * kFrameSamples),
            480, 5 * kFrameSamples) > 3.0);
  const std::size_t before = decoded.size();
  dec->Conceal(nullptr, 0, decoded);
  CHECK(decoded.size() == before + kFrameSamples);
  std::uint8_t garbage[] = {0xff, 0xff, 0xff};
  CHECK(!dec->Decode(garbage, sizeof garbage, decoded) || decoded.size() == before + 2 * kFrameSamples);
}

static std::vector<std::uint8_t> Bytes(std::uint8_t v) { return {v, v}; }

static void Push(JitterBuffer &jb, std::uint16_t seq, std::uint64_t now) {
  const auto b = Bytes((std::uint8_t)seq);
  jb.Push(seq, Codec::Adpcm, b.data(), b.size(), now);
}

static void TestJitterBuffer() {
  using R = JitterBuffer::Result;
  {
    // prefill of 3, then in order despite arriving shuffled
    JitterBuffer jb(3, 12);
    CHECK(jb.Pop(0).result == R::Buffering);
    Push(jb, 101, 0);
    Push(jb, 100, 0);
    CHECK(jb.Pop(1).result == R::Buffering);
    Push(jb, 102, 2);
    auto o = jb.Pop(3);
    CHECK(o.result == R::Frame && o.packet->seq == 100);
    CHECK(jb.Pop(3).packet->seq == 101);
    CHECK(jb.Pop(3).packet->seq == 102);
    // ran dry -> buffering again (speaker paused)
    CHECK(jb.Pop(4).result == R::Buffering);
    CHECK(!jb.Playing());
    // duplicates and late packets are dropped
    Push(jb, 101, 5);
    CHECK(jb.late == 1 && jb.Size() == 0);
  }
  {
    // a single short blip still plays once its prefill time has passed
    JitterBuffer jb(3, 12);
    Push(jb, 7, 1000);
    CHECK(jb.Pop(1010).result == R::Buffering);
    CHECK(jb.Pop(1000 + 3 * kFrameMs).result == R::Frame);
  }
  {
    // a gap is reported as lost, with the next packet for FEC
    JitterBuffer jb(2, 12);
    Push(jb, 10, 0);
    Push(jb, 12, 0);
    Push(jb, 13, 0);
    CHECK(jb.Pop(0).packet->seq == 10);
    auto lost = jb.Pop(0);
    CHECK(lost.result == R::Lost && lost.next && lost.next->seq == 12);
    CHECK(jb.lost == 1);
    CHECK(jb.Pop(0).packet->seq == 12);
    // the missing one arriving now is too late
    Push(jb, 11, 0);
    CHECK(jb.late == 1);
    Push(jb, 13, 0); // duplicate of a queued one
    CHECK(jb.Size() == 1);
  }
  {
    // sequence numbers wrap around
    JitterBuffer jb(2, 12);
    Push(jb, 65535, 0);
    Push(jb, 0, 0);
    Push(jb, 1, 0);
    CHECK(jb.Pop(0).packet->seq == 65535);
    CHECK(jb.Pop(0).packet->seq == 0);
    CHECK(jb.Pop(0).packet->seq == 1);
  }
  {
    // too much queued (the editor stalled): the oldest are skipped
    JitterBuffer jb(2, 6);
    for (std::uint16_t s = 0; s < 20; ++s)
      Push(jb, s, 0);
    auto o = jb.Pop(0);
    CHECK(o.result == R::Frame);
    CHECK(o.packet->seq >= 13); // at most 6 left behind it
    CHECK(jb.skipped >= 13);
  }
  {
    // the sender restarted with a far-away counter: start over, do not wait
    JitterBuffer jb(1, 12);
    Push(jb, 5, 0);
    CHECK(jb.Pop(0).packet->seq == 5);
    Push(jb, 30000, 0);
    auto o = jb.Pop(0);
    CHECK(o.result == R::Frame && o.packet->seq == 30000);
  }
}

static void TestLevelAndGate() {
  std::vector<std::int16_t> silence(kFrameSamples, 0);
  CHECK(LevelDb(silence.data(), silence.size()) <= -95.0f);
  const auto loud = Sine(1, 1000.0f, 1.0f);
  const float l = LevelDb(loud.data(), loud.size());
  CHECK(l > -4.0f && l < -2.0f); // full-scale sine = -3 dBFS
  const auto quiet = Sine(1, 1000.0f, 0.01f);
  CHECK(std::fabs(LevelDb(quiet.data(), quiet.size()) - (l - 40.0f)) < 0.5f);

  VoiceGate g;
  g.thresholdDb = -40.0f;
  g.hangMs = 60;
  CHECK(!g.Update(-60.0f));
  CHECK(g.Update(-20.0f));
  CHECK(g.Update(-60.0f)); // hangover 60 ms = 3 frames
  CHECK(g.Update(-60.0f));
  CHECK(!g.Update(-60.0f));

  auto pcm = Sine(1, 500.0f, 0.8f);
  ApplyGain(pcm.data(), pcm.size(), 4.0f);
  bool clipped = false;
  for (auto s : pcm)
    clipped |= s == 32767 || s == -32768;
  CHECK(clipped); // saturates instead of wrapping
}

int main() {
  Run("voice packets (up/down)", TestPackets);
  Run("codec negotiation", TestCodecChoice);
  Run("IMA ADPCM codec", TestAdpcm);
  Run("Opus codec", TestOpus);
  Run("jitter buffer", TestJitterBuffer);
  Run("level meter + voice gate", TestLevelAndGate);
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
