#pragma once

#include "qnd_vsc32_native/adel/backend.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace qnd_vsc32_native::adel::backends {

struct Vsc32DriverReverbRecord {
  float filterC0{};
  float filterC1{};
  std::array<std::uint32_t, 20> refs{};
};

struct Vsc32DriverSystemTables {
  std::array<std::uint8_t, 16> voiceReserve{};
  std::array<std::array<std::uint8_t, 2>, 30> gsDenials{};
  std::array<Vsc32DriverReverbRecord, 6> reverb{};
};

[[nodiscard]] bool vsc32GsToneDenied(const Vsc32DriverSystemTables* owner,
    const std::array<std::uint8_t, 2>& coordinate) noexcept;

inline constexpr auto vsc32DriverSystemTableSize = 612U;
inline constexpr std::string_view vsc32DriverSystemTableSha256 =
    "882961ba488bcd34ce05f75eb5e7f6f502ee6548e2596f9b4d377c0231a4844e";

// The engine's MIDI indices omit the fixed physical priority of drum part 10.
constexpr std::size_t vsc32MidiPartForPhysicalPart(std::size_t part) noexcept {
  return part == 0 ? 9 : part < 10 ? part - 1 : part;
}

namespace driver_system {
inline Vsc32DriverSystemTables unpack(std::span<const std::byte> bytes, std::size_t reserve,
    std::size_t denials, std::size_t macros, std::size_t stride, std::size_t refs, bool physicalOrder) {
  const auto word = [bytes](std::size_t offset) {
    std::uint32_t value{};
    for (std::size_t i = 0; i < 4; ++i)
      value |= std::to_integer<std::uint32_t>(bytes[offset + i]) << (i * 8);
    return value;
  };
  Vsc32DriverSystemTables tables;
  for (std::size_t i = 0; i < tables.voiceReserve.size(); ++i)
    tables.voiceReserve[physicalOrder ? vsc32MidiPartForPhysicalPart(i) : i] =
        std::to_integer<std::uint8_t>(bytes[reserve + i]);
  for (auto& pair : tables.gsDenials)
    for (auto& value : pair)
      value = std::to_integer<std::uint8_t>(bytes[denials++]);
  for (auto& record : tables.reverb) {
    record.filterC0 = std::bit_cast<float>(word(macros));
    record.filterC1 = std::bit_cast<float>(word(macros + 4));
    for (std::size_t i = 0; i < record.refs.size(); ++i)
      record.refs[i] = word(macros + refs + i * 4);
    macros += stride;
  }
  return tables;
}
}

// Raw playback reaches this only after authenticating and mapping the driver.
inline Vsc32DriverSystemTables readVsc32MappedSystemTables(std::span<const std::byte> image) {
  return driver_system::unpack(image, 0xa2974, 0x9eb20, 0xa4270, 0x98, 0x18, true);
}

inline std::optional<Vsc32DriverSystemTables> decodeVsc32DriverSystemTables(
    std::span<const std::byte> bytes) {
  if (bytes.size() != vsc32DriverSystemTableSize || sha256(bytes).hex() != vsc32DriverSystemTableSha256)
    return std::nullopt;
  return driver_system::unpack(bytes, 8, 24, 84, 88, 8, false);
}

} // namespace qnd_vsc32_native::adel::backends
