#pragma once
// Binary voice frames on the realtime collab connection (server side:
// server/realtime/src/voice.rs). The server only relays them, so the codec is
// the clients' business (VoiceCodec.hpp); it just must be non-zero.
//
//   up   (client -> server): [0x01][codec u8][seq u16 LE][payload]
//   down (server -> client): [0x81][codec u8][seq u16 LE][from u32 LE][payload]
//
// Header-only, no dependencies: unit-tested in test/TestVoiceChat.cpp.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ilmeee::net {

inline constexpr std::uint8_t kVoiceUp = 0x01;
inline constexpr std::uint8_t kVoiceDown = 0x81;
inline constexpr std::size_t kVoiceUpHeader = 4;
inline constexpr std::size_t kVoiceDownHeader = 8;
inline constexpr std::size_t kVoiceMaxPayload = 1200;

inline std::vector<std::uint8_t> PackVoiceUp(std::uint8_t codec, std::uint16_t seq,
                                             std::span<const std::uint8_t> payload) {
  std::vector<std::uint8_t> out;
  out.reserve(kVoiceUpHeader + payload.size());
  out.push_back(kVoiceUp);
  out.push_back(codec);
  out.push_back(static_cast<std::uint8_t>(seq & 0xff));
  out.push_back(static_cast<std::uint8_t>(seq >> 8));
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

struct VoiceDownFrame {
  std::uint8_t codec = 0;
  std::uint16_t seq = 0;
  std::uint32_t from = 0;
  std::span<const std::uint8_t> payload; // points into the parsed buffer
};

inline bool ParseVoiceDown(std::span<const std::uint8_t> data, VoiceDownFrame &out) {
  if (data.size() <= kVoiceDownHeader || data[0] != kVoiceDown || data[1] == 0 ||
      data.size() - kVoiceDownHeader > kVoiceMaxPayload)
    return false;
  out.codec = data[1];
  out.seq = static_cast<std::uint16_t>(data[2] | (data[3] << 8));
  out.from = static_cast<std::uint32_t>(data[4]) | (static_cast<std::uint32_t>(data[5]) << 8) |
             (static_cast<std::uint32_t>(data[6]) << 16) |
             (static_cast<std::uint32_t>(data[7]) << 24);
  out.payload = data.subspan(kVoiceDownHeader);
  return true;
}

} // namespace ilmeee::net
