#include "gehenna/adel/types.h"

#include <stdexcept>

namespace gehenna::adel {

std::string Sha256Digest::hex() const {
  static constexpr char digits[] = "0123456789abcdef";
  std::string result;
  result.resize(bytes.size() * 2);
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    result[i * 2] = digits[bytes[i] >> 4U];
    result[i * 2 + 1] = digits[bytes[i] & 0x0fU];
  }
  return result;
}

Sha256Digest Sha256Digest::fromHex(const std::string_view value) {
  if (value.size() != 64) {
    throw std::invalid_argument("SHA-256 text must contain 64 hexadecimal characters");
  }

  auto nibble = [](const char c) -> std::uint8_t {
    if (c >= '0' && c <= '9') return static_cast<std::uint8_t>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<std::uint8_t>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return static_cast<std::uint8_t>(c - 'A' + 10);
    throw std::invalid_argument("Invalid hexadecimal character in SHA-256 text");
  };

  Sha256Digest result;
  for (std::size_t i = 0; i < result.bytes.size(); ++i) {
    result.bytes[i] = static_cast<std::uint8_t>((nibble(value[i * 2]) << 4U) |
                                                nibble(value[i * 2 + 1]));
  }
  return result;
}

RomFingerprint fingerprint(const RomImageView& image) {
  return {
    std::string{image.logicalName},
    image.role,
    static_cast<std::uint64_t>(image.bytes.size()),
    sha256(image.bytes),
    image.evidence,
  };
}

const char* toString(const RomRole role) noexcept {
  switch (role) {
    case RomRole::control: return "control";
    case RomRole::cpu: return "cpu";
    case RomRole::wave: return "wave";
    case RomRole::firmware: return "firmware";
    case RomRole::unknown: return "unknown";
  }
  return "unknown";
}

const char* toString(const MatchConfidence confidence) noexcept {
  switch (confidence) {
    case MatchConfidence::none: return "none";
    case MatchConfidence::structural: return "structural";
    case MatchConfidence::exact: return "exact";
  }
  return "none";
}

const char* toString(const RealtimeClass realtime) noexcept {
  switch (realtime) {
    case RealtimeClass::safe: return "safe";
    case RealtimeClass::offlineOnly: return "offline-only";
    case RealtimeClass::unavailable: return "unavailable";
  }
  return "unavailable";
}

} // namespace gehenna::adel
