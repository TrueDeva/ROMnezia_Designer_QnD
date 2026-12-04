#pragma once

#include "gehenna/adel/backends/sc88_realtime.h"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace gehenna::adel::backends {

struct SccoreReferencePreparation {
  std::vector<Sc88PreparedDryWave> waves;
  std::vector<Sc88DryAlphaPatch> patches;
  SccoreReferenceTables tables{};
  std::size_t sc88ProPatchCount{};
  std::size_t sc8820PatchCount{};
  std::string error;

  [[nodiscard]] explicit operator bool() const noexcept {
    return error.empty() && sc88ProPatchCount != 0U && sc8820PatchCount != 0U;
  }
};

/**
 * Prepare the two later Sound Canvas maps directly from the exact, hash-pinned
 * SCCore image. The image stays caller-owned and immutable; only decoded voice
 * recipes and waveform points enter the prepared model.
 */
[[nodiscard]] SccoreReferencePreparation prepareSccoreReference(
    std::span<const std::byte> exactSccoreImage,
    std::size_t firstWaveIndex = 0U);

[[nodiscard]] Sc88DryTvaParameters sccoreReferenceTvaParameters(
    const Sc88DryAlphaPartial& partial,
    const Sc88DryAlphaNoteBinding& binding,
    const SccoreReferenceTables& tables,
    std::uint8_t midiNote,
    std::uint8_t midiVelocity) noexcept;

} // namespace gehenna::adel::backends
