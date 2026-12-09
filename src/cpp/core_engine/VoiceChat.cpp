#include "../../../include/core_engine/VoiceChat.hpp"
#include "../../../include/core_engine/net/CollabClient.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <random>

namespace ilmeee {

namespace {

constexpr SDL_AudioSpec kVoiceSpec{SDL_AUDIO_S16, 1, voice::kSampleRate};
constexpr int kFrameBytes = voice::kFrameSamples * (int)sizeof(std::int16_t);
// Microphone backlog we accept before dropping the oldest (editor stalls).
constexpr int kMaxCaptureFrames = 5;
constexpr std::uint64_t kSpeakingMs = 300;

SDL_AudioDeviceID FindDevice(bool recording, const std::string &name) {
  const SDL_AudioDeviceID fallback =
      recording ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
  if (name.empty())
    return fallback;
  int n = 0;
  SDL_AudioDeviceID *ids =
      recording ? SDL_GetAudioRecordingDevices(&n) : SDL_GetAudioPlaybackDevices(&n);
  SDL_AudioDeviceID found = fallback;
  for (int i = 0; ids && i < n; ++i)
    if (const char *nm = SDL_GetAudioDeviceName(ids[i]); nm && name == nm) {
      found = ids[i];
      break;
    }
  SDL_free(ids);
  return found;
}

std::vector<std::string> ListDevices(bool recording) {
  std::vector<std::string> out;
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
    return out;
  int n = 0;
  SDL_AudioDeviceID *ids =
      recording ? SDL_GetAudioRecordingDevices(&n) : SDL_GetAudioPlaybackDevices(&n);
  for (int i = 0; ids && i < n; ++i)
    if (const char *nm = SDL_GetAudioDeviceName(ids[i]))
      out.emplace_back(nm);
  SDL_free(ids);
  SDL_QuitSubSystem(SDL_INIT_AUDIO);
  return out;
}

} // namespace

// One remote speaker: its jitter buffer + decoder, pulled by SDL's audio
// thread through FeedPlayer, fed by the main thread through OnFrame.
struct VoiceChat::Player {
  std::uint32_t id = 0;
  std::mutex mutex;
  voice::JitterBuffer jitter{3, 12};
  std::unique_ptr<voice::Decoder> decoder;
  voice::Codec decoderCodec = voice::Codec::None;
  bool decodable = true;
  std::vector<std::int16_t> pcm;
  SDL_AudioStream *stream = nullptr;
  std::atomic<std::uint64_t> lastFrameMs{0};

  void EnsureDecoder(voice::Codec codec) {
    if (codec == decoderCodec)
      return;
    decoderCodec = codec;
    decoder = voice::MakeDecoder(codec);
    decodable = decoder != nullptr;
  }
};

static void SDLCALL FeedPlayer(void *user, SDL_AudioStream *stream, int additional, int) {
  auto *p = static_cast<VoiceChat::Player *>(user);
  if (additional <= 0)
    return;
  std::lock_guard lock(p->mutex);
  const std::uint64_t now = SDL_GetTicks();
  int produced = 0;
  while (produced < additional) {
    const auto out = p->jitter.Pop(now);
    if (out.result == voice::JitterBuffer::Result::Buffering)
      break; // nothing to play: SDL outputs silence for this speaker
    p->pcm.clear();
    if (out.result == voice::JitterBuffer::Result::Frame) {
      p->EnsureDecoder(out.packet->codec);
      if (p->decoder &&
          !p->decoder->Decode(out.packet->data.data(), out.packet->data.size(), p->pcm))
        p->decoder->Conceal(nullptr, 0, p->pcm);
    } else if (p->decoder) {
      const bool sameCodec = out.next && out.next->codec == p->decoderCodec;
      p->decoder->Conceal(sameCodec ? out.next->data.data() : nullptr,
                          sameCodec ? out.next->data.size() : 0, p->pcm);
    }
    if (p->pcm.empty())
      p->pcm.assign(voice::kFrameSamples, 0); // undecodable: keep the timing
    const int bytes = (int)(p->pcm.size() * sizeof(std::int16_t));
    SDL_PutAudioStreamData(stream, p->pcm.data(), bytes);
    produced += bytes;
  }
}

VoiceChat::VoiceChat() = default;

VoiceChat::~VoiceChat() { Stop(); }

bool VoiceChat::Start(net::CollabClient &client) {
  Stop();
  if (client.State() != net::CollabState::Joined) {
    lastError_ = "join a room first";
    return false;
  }
  if (!client.VoiceSupported()) {
    lastError_ = "this server has no voice chat yet (update it)";
    return false;
  }
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    lastError_ = std::string("audio init failed: ") + SDL_GetError();
    return false;
  }
  audioInit_ = true;
  lastError_.clear();
  client_ = &client;
  if (!OpenDevices()) {
    const std::string why = lastError_;
    Stop();
    lastError_ = why;
    return false;
  }
  std::random_device rd;
  seq_ = static_cast<std::uint16_t>(rd()); // a restart must not look like old frames
  gate_.Reset();
  client.JoinVoice(muted_, deafened_, voice::SupportedCodecs());
  return true;
}

void VoiceChat::Stop() {
  if (client_)
    client_->LeaveVoice();
  CloseDevices();
  encoder_.reset();
  sendCodec_ = voice::Codec::None;
  transmitting_ = false;
  inputLevelDb_ = -96.0f;
  client_ = nullptr;
  if (audioInit_) {
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    audioInit_ = false;
  }
}

bool VoiceChat::OpenDevices() {
  std::string errors;
  playbackDevice_ = SDL_OpenAudioDevice(FindDevice(false, settings_.outputDevice), &kVoiceSpec);
  if (playbackDevice_ == 0)
    errors += std::string("no speakers: ") + SDL_GetError();
  else
    SDL_ResumeAudioDevice(playbackDevice_);
  capture_ = SDL_OpenAudioDeviceStream(FindDevice(true, settings_.inputDevice), &kVoiceSpec,
                                       nullptr, nullptr);
  if (!capture_) {
    if (!errors.empty())
      errors += "; ";
    errors += std::string("no microphone: ") + SDL_GetError();
  } else {
    SDL_ResumeAudioStreamDevice(capture_);
  }
  lastError_ = errors; // a missing mic is not fatal: listen only
  return playbackDevice_ != 0 || capture_ != nullptr;
}

void VoiceChat::CloseDevices() {
  for (auto &[id, p] : players_)
    if (p->stream)
      SDL_DestroyAudioStream(p->stream); // waits for a running callback
  players_.clear();
  if (capture_) {
    SDL_DestroyAudioStream(capture_); // also closes its device
    capture_ = nullptr;
  }
  if (playbackDevice_ != 0) {
    SDL_CloseAudioDevice(playbackDevice_);
    playbackDevice_ = 0;
  }
}

void VoiceChat::ReopenDevices() {
  if (!client_)
    return;
  CloseDevices();
  OpenDevices();
}

float VoiceChat::GainFor(std::uint32_t id) const {
  auto it = peerVolume_.find(id);
  const float peer = it == peerVolume_.end() ? 1.0f : it->second;
  return std::max(0.0f, settings_.outputVolume * peer);
}

void VoiceChat::ApplyVolumes() {
  for (auto &[id, p] : players_)
    if (p->stream)
      SDL_SetAudioStreamGain(p->stream, GainFor(id));
}

VoiceChat::Player *VoiceChat::PlayerFor(std::uint32_t id) {
  if (auto it = players_.find(id); it != players_.end())
    return it->second.get();
  if (playbackDevice_ == 0)
    return nullptr;
  auto p = std::make_unique<Player>();
  p->id = id;
  p->stream = SDL_CreateAudioStream(&kVoiceSpec, &kVoiceSpec);
  if (!p->stream)
    return nullptr;
  SDL_SetAudioStreamGetCallback(p->stream, FeedPlayer, p.get());
  SDL_SetAudioStreamGain(p->stream, GainFor(id));
  if (!SDL_BindAudioStream(playbackDevice_, p->stream)) {
    SDL_DestroyAudioStream(p->stream);
    return nullptr;
  }
  return players_.emplace(id, std::move(p)).first->second.get();
}

void VoiceChat::DropPlayer(std::uint32_t id) {
  auto it = players_.find(id);
  if (it == players_.end())
    return;
  if (it->second->stream)
    SDL_DestroyAudioStream(it->second->stream);
  players_.erase(it);
}

void VoiceChat::OnFrame(std::uint32_t from, std::uint8_t codec, std::uint16_t seq,
                        const std::uint8_t *data, std::size_t size) {
  if (!client_ || deafened_ || size == 0)
    return;
  Player *p = PlayerFor(from);
  if (!p)
    return;
  const std::uint64_t now = SDL_GetTicks();
  {
    std::lock_guard lock(p->mutex);
    p->jitter.Push(seq, static_cast<voice::Codec>(codec), data, size, now);
  }
  p->lastFrameMs = now;
}

void VoiceChat::SyncPeers() {
  if (!client_)
    return;
  std::vector<std::uint32_t> gone;
  for (const auto &[id, p] : players_) {
    if (id == kLoopbackId) {
      if (!settings_.loopback)
        gone.push_back(id);
      continue;
    }
    const net::CollabPeer *peer = client_->FindPeer(id);
    if (!peer || !peer->voice.inVoice)
      gone.push_back(id);
  }
  for (auto id : gone)
    DropPlayer(id);
}

void VoiceChat::SetMuted(bool muted) {
  muted_ = muted;
  if (client_)
    client_->SetVoiceState(muted_, deafened_);
}

void VoiceChat::SetDeafened(bool deafened) {
  deafened_ = deafened;
  if (deafened_) {
    std::vector<std::uint32_t> ids;
    for (const auto &[id, p] : players_)
      ids.push_back(id);
    for (auto id : ids)
      DropPlayer(id);
  }
  if (client_)
    client_->SetVoiceState(muted_, deafened_);
}

void VoiceChat::Update(bool pushToTalk) {
  if (!client_)
    return;
  if (!client_->VoiceWanted()) {
    // The server refused (voice full) or the room was left.
    const std::string why = client_->State() == net::CollabState::Joined
                                ? "the server refused voice (full?)"
                                : "left the room";
    Stop();
    lastError_ = why;
    return;
  }

  // Codec: the best one everybody listening can decode.
  std::vector<std::vector<std::string>> listeners;
  for (const auto &peer : client_->Peers())
    if (peer.voice.inVoice && !peer.voice.deafened)
      listeners.push_back(peer.voice.codecs);
  const voice::Codec want = voice::ChooseCodec(listeners);
  if (!encoder_ || want != sendCodec_) {
    encoder_ = voice::MakeEncoder(want, settings_.bitrate);
    if (!encoder_)
      encoder_ = voice::MakeEncoder(voice::Codec::Adpcm);
    sendCodec_ = encoder_ ? encoder_->Kind() : voice::Codec::None;
  }
  gate_.thresholdDb = settings_.thresholdDb;

  if (!capture_) {
    transmitting_ = false;
    inputLevelDb_ = -96.0f;
    return;
  }
  std::int16_t pcm[voice::kFrameSamples];
  int available = SDL_GetAudioStreamAvailable(capture_);
  // Behind (the editor stalled): keep only the newest couple of frames.
  while (available > kFrameBytes * kMaxCaptureFrames) {
    if (SDL_GetAudioStreamData(capture_, pcm, kFrameBytes) < kFrameBytes)
      break;
    available -= kFrameBytes;
  }
  while (SDL_GetAudioStreamAvailable(capture_) >= kFrameBytes) {
    if (SDL_GetAudioStreamData(capture_, pcm, kFrameBytes) < kFrameBytes)
      break;
    ProcessFrame(pcm, pushToTalk);
  }
}

void VoiceChat::ProcessFrame(std::int16_t *pcm, bool pushToTalk) {
  voice::ApplyGain(pcm, voice::kFrameSamples, settings_.inputGain);
  inputLevelDb_ = voice::LevelDb(pcm, voice::kFrameSamples);
  bool open = false;
  switch (settings_.mode) {
  case Mode::OpenMic: open = true; break;
  case Mode::PushToTalk: open = pushToTalk; break;
  case Mode::VoiceActivity: open = gate_.Update(inputLevelDb_); break;
  }
  transmitting_ = open && !muted_ && !deafened_;
  if (!transmitting_ || !encoder_ || !encoder_->Encode(pcm, packet_))
    return;
  const std::uint16_t seq = seq_++;
  const auto codec = static_cast<std::uint8_t>(encoder_->Kind());
  bool othersListen = false;
  for (const auto &peer : client_->Peers())
    othersListen |= peer.voice.inVoice && !peer.voice.deafened;
  if (othersListen && client_->SendVoice(codec, seq, packet_.data(), packet_.size()))
    ++framesSent_;
  if (settings_.loopback)
    OnFrame(kLoopbackId, codec, seq, packet_.data(), packet_.size());
}

bool VoiceChat::PeerSpeaking(std::uint32_t id) const {
  auto it = players_.find(id);
  if (it == players_.end())
    return false;
  const std::uint64_t last = it->second->lastFrameMs.load();
  return last != 0 && SDL_GetTicks() - last < kSpeakingMs;
}

float VoiceChat::PeerVolume(std::uint32_t id) const {
  auto it = peerVolume_.find(id);
  return it == peerVolume_.end() ? 1.0f : it->second;
}

void VoiceChat::SetPeerVolume(std::uint32_t id, float volume) {
  peerVolume_[id] = std::clamp(volume, 0.0f, 2.0f);
  if (auto it = players_.find(id); it != players_.end() && it->second->stream)
    SDL_SetAudioStreamGain(it->second->stream, GainFor(id));
}

VoiceChat::PeerStats VoiceChat::Stats(std::uint32_t id) const {
  PeerStats s;
  auto it = players_.find(id);
  if (it == players_.end())
    return s;
  std::lock_guard lock(it->second->mutex);
  s.received = it->second->jitter.received;
  s.lost = it->second->jitter.lost;
  s.late = it->second->jitter.late;
  s.codec = it->second->decoderCodec;
  s.decodable = it->second->decodable;
  return s;
}

std::vector<std::string> VoiceChat::InputDevices() { return ListDevices(true); }
std::vector<std::string> VoiceChat::OutputDevices() { return ListDevices(false); }

} // namespace ilmeee
