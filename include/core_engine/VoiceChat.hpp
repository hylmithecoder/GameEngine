#pragma once
// Voice chat for a realtime collab room: microphone -> encoder -> CollabClient
// (binary frames relayed by the server) -> per-speaker jitter buffer +
// decoder -> speakers. Works the same on the online server (ilmeee-cloud) and
// on a LAN server, since both are server/realtime.
//
// Threads: everything public runs on the editor main thread (like
// CollabClient). Capture is read from SDL in Update(); playback is pulled by
// SDL's audio thread from each speaker's jitter buffer, so a slow editor frame
// does not stutter what you hear (it only delays what you send).
//
// No echo cancellation: use headphones, or Push-to-talk.

#include "VoiceCodec.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_AudioStream;

namespace ilmeee::net {
class CollabClient;
}

namespace ilmeee {

class VoiceChat {
public:
  enum class Mode { VoiceActivity = 0, PushToTalk = 1, OpenMic = 2 };

  struct Settings {
    Mode mode = Mode::VoiceActivity;
    float thresholdDb = -45.0f; // voice activity threshold
    float inputGain = 1.0f;
    float outputVolume = 1.0f;
    std::string inputDevice;  // device name, "" = system default
    std::string outputDevice; // device name, "" = system default
    bool loopback = false;    // hear yourself (mic test)
    int bitrate = 24000;      // Opus only
  };

  VoiceChat();
  ~VoiceChat();
  VoiceChat(const VoiceChat &) = delete;
  VoiceChat &operator=(const VoiceChat &) = delete;

  // Joins the room's voice chat and opens the microphone/speakers. The
  // client must be joined; Stop() before the client goes away.
  bool Start(net::CollabClient &client);
  void Stop();
  bool Active() const { return client_ != nullptr; }
  const std::string &LastError() const { return lastError_; }

  // Every editor frame, after CollabClient::Poll(). `pushToTalk` = the
  // push-to-talk key is held (only used in that mode).
  void Update(bool pushToTalk);
  // From CollabClient::onVoiceFrame.
  void OnFrame(std::uint32_t from, std::uint8_t codec, std::uint16_t seq,
               const std::uint8_t *data, std::size_t size);
  // From CollabClient::onVoiceChanged / onPeersChanged: drops speakers that
  // left voice.
  void SyncPeers();

  bool Muted() const { return muted_; }
  bool Deafened() const { return deafened_; }
  void SetMuted(bool muted);
  void SetDeafened(bool deafened);

  Settings &Config() { return settings_; }
  // Reopens the devices after Config().inputDevice/outputDevice changed.
  void ReopenDevices();
  // Applies volume changes from Config() (cheap; call when they change).
  void ApplyVolumes();

  float InputLevelDb() const { return inputLevelDb_; }
  bool Transmitting() const { return transmitting_; }
  voice::Codec SendCodec() const { return sendCodec_; }
  bool MicOpen() const { return capture_ != nullptr; }
  bool SpeakersOpen() const { return playbackDevice_ != 0; }

  bool PeerSpeaking(std::uint32_t id) const;
  float PeerVolume(std::uint32_t id) const;
  void SetPeerVolume(std::uint32_t id, float volume); // 0..2, local only
  struct PeerStats {
    std::uint64_t received = 0, lost = 0, late = 0;
    voice::Codec codec = voice::Codec::None;
    bool decodable = true; // false = codec missing in this build
  };
  PeerStats Stats(std::uint32_t id) const;

  std::uint64_t FramesSent() const { return framesSent_; }

  // Device names for the settings combo boxes.
  static std::vector<std::string> InputDevices();
  static std::vector<std::string> OutputDevices();

  // The id used for your own voice while Settings::loopback is on.
  static constexpr std::uint32_t kLoopbackId = 0xFFFFFFFFu;

  // One remote speaker (defined in VoiceChat.cpp; public only so SDL's
  // audio callback can reach it).
  struct Player;

private:
  bool OpenDevices();
  void CloseDevices();
  Player *PlayerFor(std::uint32_t id);
  void DropPlayer(std::uint32_t id);
  void ProcessFrame(std::int16_t *pcm, bool pushToTalk);
  float GainFor(std::uint32_t id) const;

  net::CollabClient *client_ = nullptr;
  Settings settings_;
  std::string lastError_;
  bool muted_ = false, deafened_ = false;
  bool audioInit_ = false;

  SDL_AudioStream *capture_ = nullptr;
  std::uint32_t playbackDevice_ = 0;
  std::unordered_map<std::uint32_t, std::unique_ptr<Player>> players_;
  std::unordered_map<std::uint32_t, float> peerVolume_; // survives rejoining voice

  std::unique_ptr<voice::Encoder> encoder_;
  voice::Codec sendCodec_ = voice::Codec::None;
  voice::VoiceGate gate_;
  std::uint16_t seq_ = 0;
  std::vector<std::uint8_t> packet_;
  float inputLevelDb_ = -96.0f;
  bool transmitting_ = false;
  std::uint64_t framesSent_ = 0;
};

} // namespace ilmeee
