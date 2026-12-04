#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gehenna::adel::efx {

struct ScvaEnhancerStereoSample {
  float left{};
  float right{};
};

enum class ScvaEnhancerParameter : std::uint8_t {
  sensitivity,
  mix,
  lowEqGain,
  highEqGain,
  level,
};

struct ScvaEnhancerRawParameters {
  std::uint8_t sensitivity{64};
  std::uint8_t mix{127};
  std::uint8_t lowEqGain{67};
  std::uint8_t highEqGain{64};
  std::uint8_t level{127};
  friend bool operator==(const ScvaEnhancerRawParameters&,
                         const ScvaEnhancerRawParameters&) = default;
};

/**
 * Sound Canvas VA Enhancer stable recurrence at 32 kHz.
 *
 * This is an independent, signal-only reconstruction of the pinned SCCore
 * software reference. It intentionally removes the reference processor's
 * deterministic anti-denormal bias, so conformance is measured against a
 * zero-input-baseline-corrected response. Stable raw parameter changes can be
 * applied immediately or queued for SCCore's measured 64-sample atomic apply;
 * host-call rounding, type transitions and hardware equivalence remain outside
 * it.
 */
class ScvaEnhancerProcessor {
public:
  static constexpr std::uint16_t parameterApplyLatencySamples = 64U;
  static constexpr std::size_t stateHeaderBytes = 40U;
  static constexpr std::size_t stateSizeBytes =
      stateHeaderBytes + 27U * sizeof(float);

  ScvaEnhancerProcessor() noexcept;

  void selectFreshDefault() noexcept;
  void reset() noexcept;
  [[nodiscard]] bool setParameter(ScvaEnhancerParameter parameter,
                                  std::uint8_t rawValue) noexcept;
  [[nodiscard]] bool scheduleParameter(ScvaEnhancerParameter parameter,
                                       std::uint8_t rawValue) noexcept;
  void cancelScheduledParameters() noexcept;
  [[nodiscard]] std::size_t scheduledParameterCount() const noexcept;
  [[nodiscard]] constexpr std::size_t stateSize() const noexcept {
    return stateSizeBytes;
  }
  [[nodiscard]] bool serializeState(std::span<std::byte> output) const noexcept;
  [[nodiscard]] bool deserializeState(
      std::span<const std::byte> input) noexcept;
  [[nodiscard]] const ScvaEnhancerRawParameters& parameters() const noexcept {
    return parameters_;
  }
  [[nodiscard]] ScvaEnhancerStereoSample process(
      ScvaEnhancerStereoSample input) noexcept;
  /** Render with a caller-reduced effective Level without changing raw slot 20. */
  [[nodiscard]] ScvaEnhancerStereoSample processWithLevelOverride(
      ScvaEnhancerStereoSample input, std::uint8_t rawLevel) noexcept;
  /** Render with a caller-reduced Sensitivity without changing raw slot 1. */
  [[nodiscard]] ScvaEnhancerStereoSample processWithSensitivityOverride(
      ScvaEnhancerStereoSample input, std::uint8_t rawSensitivity) noexcept;

private:
  struct Coefficients {
    float sensitivity{};
    float mix{};
    float lowA{};
    float lowB{};
    float lowC{};
    float highA{};
    float highB{};
    float highC{};
    float level{};
  };

  struct MonoLane {
    void reset() noexcept;
    [[nodiscard]] float process(float input,
                                const Coefficients& coefficients) noexcept;
    [[nodiscard]] float processFilter(
        float input, const Coefficients& coefficients) noexcept;

    float pendingInput_{};
    std::array<float, 5> filterDelays_{};
    std::array<float, 3> shelfDelays_{};
  };

  struct ScheduledParameter {
    std::uint16_t samplesRemaining{};
    std::uint8_t rawValue{};
    bool active{};
  };

  [[nodiscard]] static bool admits(ScvaEnhancerParameter parameter,
                                    std::uint8_t rawValue) noexcept;
  void advanceScheduledParameters() noexcept;
  [[nodiscard]] ScvaEnhancerStereoSample processWithCoefficients(
      ScvaEnhancerStereoSample input, const Coefficients& coefficients) noexcept;

  MonoLane left_;
  MonoLane right_;
  ScvaEnhancerRawParameters parameters_;
  Coefficients coefficients_;
  std::array<ScheduledParameter, 5> scheduled_{};
};

} // namespace gehenna::adel::efx
