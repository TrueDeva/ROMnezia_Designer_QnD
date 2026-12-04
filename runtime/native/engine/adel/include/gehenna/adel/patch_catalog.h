#pragma once

#include "gehenna/adel/render.h"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace gehenna::adel {

struct PatchDescriptor {
  std::string_view id;
  std::string_view displayName;
  std::string_view family;
  std::uint8_t bankMsb{};
  std::uint8_t bankLsb{};
  std::uint8_t program{};
  std::string_view evidenceReference;
};

// A deliberately small product-facing catalog derived from the tracked
// MoonDragon MIDI workload. It describes MIDI identities, not decoded ROM
// tones or an accuracy claim.
[[nodiscard]] std::span<const PatchDescriptor> proofOfConceptPatches() noexcept;

// GS/GM patch selection order: Bank Select MSB, Bank Select LSB, then Program
// Change. Channel is the zero-based MIDI status nibble used by RenderEvent.
[[nodiscard]] std::array<RenderEvent, 3>
makePatchSelectionEvents(const PatchDescriptor& patch,
                         std::uint8_t channel = 0,
                         std::uint32_t sampleOffset = 0) noexcept;

} // namespace gehenna::adel
