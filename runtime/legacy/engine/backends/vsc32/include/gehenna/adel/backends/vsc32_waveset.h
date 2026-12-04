#pragma once

#include "gehenna/adel/rack_profile.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace gehenna::adel::backends {

enum class Vsc32Profile : std::uint8_t {
  sc55,
  sc88,
  sc88pro,
};

struct Vsc32ProfileDescriptor {
  Vsc32Profile profile{};
  std::string_view id;
  std::string_view displayName;
  std::string_view sourceFile;
  std::uint64_t sourceBytes{};
  std::uint64_t definitionBytes{};
  std::uint64_t pcmSampleValues{};
  std::string_view sha256;
};

struct Vsc32ContainerLayout {
  bool structurallyValid{};
  std::uint32_t declaredBytes{};
  std::uint32_t pcmOffset{};
  std::uint64_t definitionBytes{};
  std::uint64_t wavePayloadBytes{};
  std::uint64_t pcmSampleValues{};
};

/** Stable product-profile catalogue; these are VSC software modes, not
 * identities or conformance claims for the similarly named hardware. */
[[nodiscard]] std::span<const Vsc32ProfileDescriptor> vsc32Profiles() noexcept;

/** Product-facing rack entries for the owner-bank-backed melodic realtime
 * alpha. Hardware equivalence and full VSC behavior remain outside the claim. */
[[nodiscard]] std::span<const RackProfileDescriptor> vsc32RackProfiles() noexcept;

/** Inspect only the clear container geometry used for onboarding validation.
 * This function does not decode or copy proprietary definition/PCM data. */
[[nodiscard]] Vsc32ContainerLayout inspectVsc32Container(
    std::span<const std::byte> bytes) noexcept;

/** Return the exact known VSC 3.2 profile for a complete source container. */
[[nodiscard]] const Vsc32ProfileDescriptor* identifyVsc32Container(
    std::span<const std::byte> bytes);

} // namespace gehenna::adel::backends
