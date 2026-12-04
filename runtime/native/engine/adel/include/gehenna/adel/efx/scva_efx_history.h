#pragma once

#include "gehenna/adel/efx/scva_efx_transition.h"

#include <cstdint>

namespace gehenna::adel::efx {

enum class ScvaEfxHistoryAction : std::uint8_t {
  none,
  resetBeforeTarget,
};

/**
 * Processor-history action paired with an SCVA type-transition event.
 *
 * The reference enters its temporary algorithm through a helper that reseeds
 * the long delay buffer. Runtime sentinel controls also converge before the
 * target program becomes live. ADEL processors are bias-free, so the matching
 * clean-room action is reset(), not an anti-denormal epsilon fill.
 */
[[nodiscard]] constexpr ScvaEfxHistoryAction scvaEfxHistoryAction(
    const ScvaEfxTransitionEvent event) noexcept {
  return event == ScvaEfxTransitionEvent::temporaryAlgorithmSelected
    ? ScvaEfxHistoryAction::resetBeforeTarget
    : ScvaEfxHistoryAction::none;
}

template <typename Resettable>
[[nodiscard]] bool applyScvaEfxHistoryAction(
    Resettable& processor, const ScvaEfxTransitionEvent event) noexcept {
  if (scvaEfxHistoryAction(event) == ScvaEfxHistoryAction::none) return false;
  processor.reset();
  return true;
}

} // namespace gehenna::adel::efx
