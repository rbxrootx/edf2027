// EDF2027 LAN player-2 pad packet. All fields are little-endian on the wire.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace edf::net {

inline constexpr size_t kPacketBytes = 32;
inline constexpr uint8_t kPadProtocolVersion = 1;

struct PadPacket {
  uint32_t sequence = 0;
  uint16_t buttons = 0;
  uint8_t left_trigger = 0, right_trigger = 0;
  int16_t lx = 0, ly = 0, rx = 0, ry = 0;
};

inline uint16_t Read16(std::span<const uint8_t> bytes, size_t at) {
  return uint16_t(bytes[at]) | (uint16_t(bytes[at + 1]) << 8);
}
inline uint32_t Read32(std::span<const uint8_t> bytes, size_t at) {
  return uint32_t(Read16(bytes, at)) | (uint32_t(Read16(bytes, at + 2)) << 16);
}
inline uint64_t Read64(std::span<const uint8_t> bytes, size_t at) {
  return uint64_t(Read32(bytes, at)) | (uint64_t(Read32(bytes, at + 4)) << 32);
}

inline std::optional<uint64_t> ParseToken(std::string_view text) {
  if (text.size() != 16) return std::nullopt;
  uint64_t value = 0;
  for (const char c : text) {
    const unsigned digit = c >= '0' && c <= '9' ? unsigned(c - '0')
        : c >= 'a' && c <= 'f' ? unsigned(c - 'a' + 10)
        : c >= 'A' && c <= 'F' ? unsigned(c - 'A' + 10) : 16;
    if (digit == 16) return std::nullopt;
    value = (value << 4) | digit;
  }
  return value ? std::optional<uint64_t>(value) : std::nullopt;
}

inline std::optional<PadPacket> DecodePacket(std::span<const uint8_t> bytes, uint64_t expected_token) {
  if (bytes.size() != kPacketBytes || bytes[0] != 'E' || bytes[1] != 'D' ||
      bytes[2] != 'F' || bytes[3] != 'P' || bytes[4] != kPadProtocolVersion ||
      bytes[5] != 1 || bytes[6] != 0 || bytes[7] != 0 ||
      !expected_token || Read64(bytes, 12) != expected_token)
    return std::nullopt;
  return PadPacket{Read32(bytes, 8), Read16(bytes, 20), bytes[22], bytes[23],
                   int16_t(Read16(bytes, 24)), int16_t(Read16(bytes, 26)),
                   int16_t(Read16(bytes, 28)), int16_t(Read16(bytes, 30))};
}

inline bool IsNewerSequence(uint32_t incoming, uint32_t previous) {
  const uint32_t distance = incoming - previous;
  return distance != 0 && distance < 0x80000000u;
}

}  // namespace edf::net
