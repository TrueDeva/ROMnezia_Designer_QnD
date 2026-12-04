#pragma once

#include <cstdint>

namespace gehenna::adel::efx {

struct ScvaSystemSendLevelsRaw {
  std::uint8_t reverb{};
  std::uint8_t chorus{};
  std::uint8_t delay{};

  friend bool operator==(const ScvaSystemSendLevelsRaw&,
                         const ScvaSystemSendLevelsRaw&) = default;
};

struct ScvaEfxRoutingState {
  ScvaSystemSendLevelsRaw sends{40, 0, 0};
  bool sendThroughEq{true};

  friend bool operator==(const ScvaEfxRoutingState&,
                         const ScvaEfxRoutingState&) = default;
};

enum class ScvaPartRouteDestination : std::uint8_t {
  normalOutput,
  sharedEfxInput,
};

struct ScvaPartRoutingDecision {
  ScvaPartRouteDestination destination{ScvaPartRouteDestination::normalOutput};
  ScvaSystemSendLevelsRaw normalSends{};

  friend bool operator==(const ScvaPartRoutingDecision&,
                         const ScvaPartRoutingDecision&) = default;
};

struct ScvaPostEfxRoutingDecision {
  ScvaSystemSendLevelsRaw commonSends{};
  bool throughEq{};

  friend bool operator==(const ScvaPostEfxRoutingDecision&,
                         const ScvaPostEfxRoutingDecision&) = default;
};

/**
 * Resolve the pre-EFX route for one part.
 *
 * Assigned parts feed the one shared EFX input and contribute no direct
 * per-part system sends. Bypassed parts retain their normal sends.
 */
[[nodiscard]] constexpr ScvaPartRoutingDecision routeScvaPart(
    const bool efxAssigned,
    const ScvaSystemSendLevelsRaw normalSends) noexcept {
  return efxAssigned
    ? ScvaPartRoutingDecision{ScvaPartRouteDestination::sharedEfxInput, {}}
    : ScvaPartRoutingDecision{ScvaPartRouteDestination::normalOutput,
                              normalSends};
}

/** Resolve the single post-processor route shared by every assigned part. */
[[nodiscard]] constexpr ScvaPostEfxRoutingDecision routeScvaPostEfx(
    const ScvaEfxRoutingState state) noexcept {
  return {state.sends, state.sendThroughEq};
}

} // namespace gehenna::adel::efx
