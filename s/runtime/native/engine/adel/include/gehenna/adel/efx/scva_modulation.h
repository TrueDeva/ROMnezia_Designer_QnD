#pragma once

#include "gehenna/adel/efx/scva_enhancer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gehenna::adel::efx {

enum class ScvaModulationMode : std::uint8_t { tremolo, autoPan };

enum class ScvaModulationParameter : std::uint8_t {
  wave,
  rate,
  depth,
  lowEqGain,
  highEqGain,
  level,
};

struct ScvaModulationRawParameters {
  std::uint8_t wave{1};
  std::uint8_t rate{60};
  std::uint8_t depth{96};
  std::uint8_t lowEqGain{64};
  std::uint8_t highEqGain{64};
  std::uint8_t level{127};
  friend bool operator==(const ScvaModulationRawParameters&,
                         const ScvaModulationRawParameters&) = default;
};

/**
 * Provisional SCVA Tremolo/Auto Pan oscillator.
 *
 * The pinned oracle exposes a shared apply handler, the five public waveform
 * values, a piecewise rate law (0.05..10 Hz), and complementary stereo lanes.
 * This processor captures those stable observations, the measured
 * one-sample input plus fixed-frequency Low/High shelf recurrence, and the
 * 128-entry depth two-weight mixer.  The oscillator's private envelope,
 * anti-denormal trajectory, and final SCCore output calibration remain
 * outside the claim of exact parity.
 */
class ScvaModulationProcessor final {
public:
  /* SCCore queue probe: Tremolo and Auto Pan controls commit 64 native
     samples after an aligned frame-zero write. */
  static constexpr std::uint16_t parameterApplyLatencySamples = 64U;
  static constexpr std::size_t stateHeaderBytes = 40U;
  // v3 carries the moving 256-float state window used by the native
  // processor.  v1/v2 payloads remain readable and are migrated with a fresh
  // deterministic history.
  static constexpr std::size_t stateSizeBytes = stateHeaderBytes +
      sizeof(float) + sizeof(std::uint32_t) + 256U * sizeof(float);

  explicit ScvaModulationProcessor(ScvaModulationMode mode) noexcept;

  void selectFreshDefault() noexcept;
  void reset() noexcept;
  [[nodiscard]] bool setParameter(ScvaModulationParameter parameter,
                                  std::uint8_t rawValue) noexcept;
  [[nodiscard]] bool scheduleParameter(ScvaModulationParameter parameter,
                                       std::uint8_t rawValue) noexcept;
  void cancelScheduledParameters() noexcept;
  [[nodiscard]] std::size_t scheduledParameterCount() const noexcept;
  [[nodiscard]] constexpr std::size_t stateSize() const noexcept {
    return stateSizeBytes;
  }
  [[nodiscard]] bool serializeState(std::span<std::byte> output) const noexcept;
  [[nodiscard]] bool deserializeState(
      std::span<const std::byte> input) noexcept;
  [[nodiscard]] const ScvaModulationRawParameters& parameters() const noexcept {
    return parameters_;
  }
  [[nodiscard]] ScvaModulationMode mode() const noexcept { return mode_; }
  [[nodiscard]] ScvaEnhancerStereoSample process(
      ScvaEnhancerStereoSample input) noexcept;
  /** Render with the SCCore-observed controller target on the Rate slot. */
  [[nodiscard]] ScvaEnhancerStereoSample processWithRateOverride(
      ScvaEnhancerStereoSample input, std::uint8_t rawRate) noexcept;
  /** Render with a caller-reduced effective Level without changing raw slot 20. */
  [[nodiscard]] ScvaEnhancerStereoSample processWithLevelOverride(
      ScvaEnhancerStereoSample input, std::uint8_t rawLevel) noexcept;

private:
  struct ScheduledParameter {
    std::uint16_t samplesRemaining{};
    std::uint8_t rawValue{};
    bool active{};
  };

  [[nodiscard]] static bool admits(ScvaModulationParameter parameter,
                                    std::uint8_t rawValue) noexcept;
  [[nodiscard]] static float waveValue(std::uint8_t rawWave,
                                       float phase) noexcept;
  void advanceScheduledParameters() noexcept;
  void updateCoefficients() noexcept;
  [[nodiscard]] float& state(std::size_t offset) noexcept;
  [[nodiscard]] float state(std::size_t offset) const noexcept;
  [[nodiscard]] ScvaEnhancerStereoSample processWithLevelCoefficient(
      ScvaEnhancerStereoSample input, float levelCoefficient) noexcept;

  ScvaModulationMode mode_;
  float phase_{};
  ScvaModulationRawParameters parameters_{};
  std::array<ScheduledParameter, 6> scheduled_{};
  std::array<float, 256> state_{};
  std::uint32_t cursor_{};
  std::array<float, 0x220> coefficients_{};
};

} // namespace gehenna::adel::efx
