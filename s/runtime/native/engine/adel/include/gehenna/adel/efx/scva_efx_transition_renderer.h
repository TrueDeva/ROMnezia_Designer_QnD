#pragma once

#include "gehenna/adel/efx/scva_complex_effects.h"
#include "gehenna/adel/efx/scva_efx_transition.h"

#include <cstdint>
#include <cstddef>
#include <span>

namespace gehenna::adel::efx {

struct ScvaEfxTransitionRenderResult {
  ScvaEnhancerStereoSample sample{};
  ScvaEfxTransitionEvent event{ScvaEfxTransitionEvent::none};
};

/**
 * ADEL-owned transition-aware renderer for one admitted SCVA insertion EFX.
 *
 * The C11 backend applies the measured wet-mute, temporary-bypass,
 * target-program, and wet-restore boundaries around the selected processor.
 * This façade applies the same event timeline to a standalone
 * ScvaComplexEffects instance: the source keeps rendering until wet mute, the
 * temporary stage is a clean bypass, the target is selected with fresh
 * defaults, and the restored stage renders at full wet coefficient.
 *
 * This is a continuation/control contract, not a claim that ADEL reproduces
 * SCCore's private state ABI or hidden effect laws. The caller can configure
 * the currently live processor through effect(); a target requested during a
 * transition is initialized from its evidence-backed defaults at the measured
 * target-program boundary.
 */
class ScvaEfxTransitionRenderer final {
public:
  static constexpr std::uint32_t stateMagic = 0x53565452U; // "SVTR"
  static constexpr std::uint32_t stateVersion = 1U;
  static constexpr std::size_t stateHeaderBytes = 16U;

  explicit ScvaEfxTransitionRenderer(
      ScvaComplexEffectType liveType = ScvaComplexEffectType::bypass) noexcept;

  void reset(ScvaComplexEffectType liveType =
                 ScvaComplexEffectType::bypass) noexcept;

  [[nodiscard]] ScvaEfxTransitionRequestResult request(
      ScvaComplexEffectType targetType) noexcept;
  [[nodiscard]] ScvaEfxTransitionRequestResult requestRawType(
      std::uint8_t typeMsb, std::uint8_t typeLsb) noexcept;

  /** Process one 32 kHz sample and return the event completed afterwards. */
  [[nodiscard]] ScvaEfxTransitionRenderResult process(
      ScvaEnhancerStereoSample input) noexcept;
  /**
   * Process one sample with an already-reduced effective Level. The committed
   * raw Level and any pending parameter writes remain unchanged.
   */
  [[nodiscard]] ScvaEfxTransitionRenderResult processWithLevelOverride(
      ScvaEnhancerStereoSample input, std::uint8_t rawLevel) noexcept;

  /** Size of the unified transition-plus-processor snapshot envelope. */
  [[nodiscard]] std::size_t stateSize() const noexcept;
  /** Serialize transition clock and selected processor state together. */
  [[nodiscard]] bool serializeState(std::span<std::byte> output) const noexcept;
  /** Restore a validated envelope without mutating this renderer on error. */
  [[nodiscard]] bool deserializeState(
      std::span<const std::byte> input) noexcept;

  [[nodiscard]] const ScvaComplexEffects& effect() const noexcept {
    return effect_;
  }
  [[nodiscard]] ScvaComplexEffects& effect() noexcept { return effect_; }
  [[nodiscard]] const ScvaEfxTypeTransition& transition() const noexcept {
    return transition_;
  }
  [[nodiscard]] ScvaComplexEffectType liveType() const noexcept {
    return static_cast<ScvaComplexEffectType>(transition_.state().liveAlgorithm);
  }
  [[nodiscard]] ScvaComplexEffectType targetType() const noexcept {
    return target_type_;
  }

private:
  [[nodiscard]] static ScvaComplexEffectType normalizeType(
      ScvaComplexEffectType type) noexcept;
  void applyEvent(ScvaEfxTransitionEvent event) noexcept;
  [[nodiscard]] ScvaEfxTransitionRenderResult processImpl(
      ScvaEnhancerStereoSample input, const std::uint8_t* rawLevel) noexcept;

  ScvaComplexEffects effect_{};
  ScvaEfxTypeTransition transition_{};
  ScvaComplexEffectType target_type_{ScvaComplexEffectType::bypass};
};

} // namespace gehenna::adel::efx
