#pragma once

#include <cstdint>
#include <cstddef>
#include <span>

namespace gehenna::adel::efx {

enum class ScvaEfxTransitionStage : std::uint8_t {
  stable,
  sourceMuted,
  temporaryAlgorithm,
  targetMuted,
};

enum class ScvaEfxTransitionEvent : std::uint8_t {
  none,
  wetMuted,
  temporaryAlgorithmSelected,
  targetProgramSelected,
  wetRestored,
};

enum class ScvaEfxTransitionRequestResult : std::uint8_t {
  noChange,
  started,
  replacedPendingTarget,
  restartedWhileMuted,
  /* The C11 selector admits only algorithm IDs 0..8. Invalid targets are
   * reported without changing the active transition state. */
  invalidTarget,
  /* Raw SCVA type IDs outside the admitted selector directory are rejected
   * without changing the active transition state. */
  invalidRawType,
};

struct ScvaEfxTransitionState {
  std::uint8_t liveAlgorithm{};
  std::uint8_t targetAlgorithm{};
  std::uint32_t wetCoefficientBits{0x3F7E0000U};
  ScvaEfxTransitionStage stage{ScvaEfxTransitionStage::stable};
  bool active{};

  friend bool operator==(const ScvaEfxTransitionState&,
                         const ScvaEfxTransitionState&) = default;
};

/**
 * Sample-clocked SCVA insertion-EFX type-transition controller at 32 kHz.
 *
 * The four boundaries are measured from the type request. completeSample()
 * advances the controller after the current sample, so an event at boundary
 * 416 changes the state used by sample index 416. A caller that inspects state
 * only after a host block naturally observes each event at the first block end
 * at or after its canonical boundary.
 *
 * Before target-program activation, a new type write replaces the pending
 * target without resetting the original clock. Once the target is active but
 * still muted, a new write starts the measured abbreviated muted-path clock.
 */
class ScvaEfxTypeTransition {
public:
  /** Fixed little-endian snapshot envelope for an in-flight transition. */
  static constexpr std::uint32_t stateMagic = 0x53435654U; // "SCVT"
  static constexpr std::uint32_t stateVersion = 1U;
  static constexpr std::size_t stateSizeBytes = 24U;
  static constexpr std::uint32_t wetMuteBoundarySamples = 416U;
  static constexpr std::uint32_t temporaryAlgorithmBoundarySamples = 2336U;
  static constexpr std::uint32_t targetProgramBoundarySamples = 5536U;
  static constexpr std::uint32_t wetRestoreBoundarySamples = 7456U;
  static constexpr std::uint32_t mutedRetargetTemporaryBoundarySamples = 416U;
  static constexpr std::uint32_t mutedRetargetTargetBoundarySamples = 3616U;
  static constexpr std::uint32_t mutedRetargetRestoreBoundarySamples = 5536U;
  static constexpr std::uint8_t temporaryAlgorithm = 0U;
  static constexpr std::uint8_t maximumAlgorithm = 8U;
  static constexpr std::uint32_t mutedWetCoefficientBits = 0x3727C5ACU;
  static constexpr std::uint32_t restoredWetCoefficientBits = 0x3F7E0000U;

  explicit ScvaEfxTypeTransition(std::uint8_t liveAlgorithm = 0U) noexcept;

  void reset(std::uint8_t liveAlgorithm) noexcept;
  [[nodiscard]] ScvaEfxTransitionRequestResult request(
      std::uint8_t targetAlgorithm) noexcept;
  /** Request a transition using the canonical SCVA raw type identity. */
  [[nodiscard]] ScvaEfxTransitionRequestResult requestRawType(
      std::uint8_t typeMsb, std::uint8_t typeLsb) noexcept;
  /** Convert an admitted internal algorithm ID to its raw SCVA selector. */
  [[nodiscard]] static bool rawTypeForAlgorithm(
      std::uint8_t algorithm, std::uint8_t* typeMsb,
      std::uint8_t* typeLsb) noexcept;
  /** Convert a raw SCVA selector to its admitted internal algorithm ID. */
  [[nodiscard]] static bool algorithmForRawType(
      std::uint8_t typeMsb, std::uint8_t typeLsb,
      std::uint8_t* algorithm) noexcept;
  [[nodiscard]] bool liveRawType(std::uint8_t* typeMsb,
                                 std::uint8_t* typeLsb) const noexcept;
  [[nodiscard]] bool targetRawType(std::uint8_t* typeMsb,
                                   std::uint8_t* typeLsb) const noexcept;
  [[nodiscard]] ScvaEfxTransitionEvent completeSample() noexcept;
  [[nodiscard]] const ScvaEfxTransitionState& state() const noexcept {
    return state_;
  }
  [[nodiscard]] std::uint32_t samplesSinceRequest() const noexcept {
    return samplesSinceRequest_;
  }
  [[nodiscard]] std::size_t stateSize() const noexcept {
    return stateSizeBytes;
  }
  /** Serialize the complete transition clock and selector state. */
  [[nodiscard]] bool serializeState(std::span<std::byte> output) const noexcept;
  /** Restore a validated snapshot without mutating this controller on error. */
  [[nodiscard]] bool deserializeState(
      std::span<const std::byte> input) noexcept;

private:
  ScvaEfxTransitionState state_{};
  std::uint32_t samplesSinceRequest_{};
  bool retargetedWhileMuted_{};
};

} // namespace gehenna::adel::efx
