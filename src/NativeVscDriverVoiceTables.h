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

struct Vsc32DriverVoiceTables {
  std::array<std::uint16_t, 128> period;
  std::array<std::uint16_t, 128> phaseDenominator;
  std::array<std::uint16_t, 128> pitchOffset;
  std::array<float, 100> sine;
  std::array<std::uint16_t, 128> tvaIndex;
  std::array<float, 256> tvaDurationCurve;
  std::array<float, 129> tvfBase;
  std::array<float, 128> tvfScale;
  std::array<std::array<std::uint16_t, 128>, 3> tvfKeyFollow;
};

inline constexpr auto vsc32DriverVoiceTableSize = 4252U;
inline constexpr std::string_view vsc32DriverVoiceTableSha256 =
    "686e15b0c07249fa86e086c1306a120e8e50a1f04ed8da2f2d9995034a620227";

// The caller has already authenticated the owner driver and mapped its LE
// object. The offsets are within that object, in sidecar wire order.
inline Vsc32DriverVoiceTables readVsc32MappedVoiceTables(std::span<const std::byte> image) {
  const auto read = [&](auto& values, std::size_t position) {
    for (auto& value : values) {
      std::uint32_t word{};
      for (std::size_t byte = 0; byte < sizeof(value); ++byte)
        word |= std::to_integer<std::uint32_t>(image[position++]) << (byte * 8U);
      if constexpr (sizeof(value) == 4U)
        value = std::bit_cast<float>(word);
      else
        value = static_cast<std::uint16_t>(word);
    }
  };

  Vsc32DriverVoiceTables tables{};
  read(tables.period, 0xa083c);
  read(tables.phaseDenominator, 0xa093c);
  read(tables.pitchOffset, 0xa073c);
  read(tables.sine, 0xa397c);
  read(tables.tvaIndex, 0xa0214);
  read(tables.tvaDurationCurve, 0xa0314);
  read(tables.tvfBase, 0xa2d78);
  read(tables.tvfScale, 0xa2f7c);
  for (std::size_t row = 0; row < tables.tvfKeyFollow.size(); ++row)
    read(tables.tvfKeyFollow[row], 0xa317c + row * 256U);
  return tables;
}

inline std::optional<Vsc32DriverVoiceTables>
decodeVsc32DriverVoiceTables(std::span<const std::byte> bytes) {
  if (bytes.size() != vsc32DriverVoiceTableSize || sha256(bytes).hex() != vsc32DriverVoiceTableSha256)
    return std::nullopt;

  std::size_t position = 8;
  const auto read = [&](auto& values) {
    for (auto& value : values) {
      std::uint32_t word{};
      for (std::size_t byte = 0; byte < sizeof(value); ++byte)
        word |= std::to_integer<std::uint32_t>(bytes[position++]) << (byte * 8U);
      if constexpr (sizeof(value) == 4U)
        value = std::bit_cast<float>(word);
      else
        value = static_cast<std::uint16_t>(word);
    }
  };

  Vsc32DriverVoiceTables tables{};
  read(tables.period);
  read(tables.phaseDenominator);
  read(tables.pitchOffset);
  read(tables.sine);
  read(tables.tvaIndex);
  read(tables.tvaDurationCurve);
  read(tables.tvfBase);
  read(tables.tvfScale);
  for (auto& row : tables.tvfKeyFollow)
    read(row);
  return tables;
}

} // namespace qnd_vsc32_native::adel::backends
