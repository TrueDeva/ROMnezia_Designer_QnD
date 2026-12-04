#pragma once

#include "gehenna/adel/efx/scva_enhancer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace gehenna::adel::efx {

enum class ScvaStereoDelayParameter : std::uint8_t {
  leftTime,
  rightTime,
  feedback,
  feedbackMode,
  phaseLeft,
  phaseRight,
  hfDamp,
  balance,
  eqLowGain,
  eqHighGain,
  level,
};

struct ScvaStereoDelayRawParameters {
  std::uint8_t leftTime{101};
  std::uint8_t rightTime{116};
  std::uint8_t feedback{88};
  std::uint8_t feedbackMode{1};
  std::uint8_t phaseLeft{0};
  std::uint8_t phaseRight{0};
  std::uint8_t hfDamp{127};
  std::uint8_t balance{48};
  std::uint8_t eqLowGain{64};
  std::uint8_t eqHighGain{64};
  std::uint8_t level{127};
  friend bool operator==(const ScvaStereoDelayRawParameters&,
                         const ScvaStereoDelayRawParameters&) = default;
};

/**
 * Provisional 32 kHz SCVA Stereo Delay (raw type 01 50).
 *
 * The recurrence and moving-window geometry mirror the native C11 path and
 * consume only the measured timing/coefficient surfaces. The large delay
 * backing stores are allocated once during construction; process() performs
 * no allocation and remains safe for the real-time audio boundary.
 */
class ScvaStereoDelayProcessor final {
public:
  /* SCCore queue probe: Stereo Delay Level commits 64 native samples after
     an aligned frame-zero write. */
  static constexpr std::uint16_t parameterApplyLatencySamples = 64U;
  static constexpr std::size_t stateSamples = 1024U;
  static constexpr std::size_t ringSamples = 262144U;
  static constexpr std::size_t ringWindowSamples = 65536U;
  static constexpr std::size_t ringBase = ringSamples - ringWindowSamples;
  static constexpr std::size_t stateHeaderBytes = 80U;
  static constexpr std::size_t stateSizeBytes =
      stateHeaderBytes + stateSamples * sizeof(float) +
      2U * ringSamples * sizeof(float);

  ScvaStereoDelayProcessor() noexcept;

  void selectFreshDefault() noexcept;
  void reset() noexcept;
  [[nodiscard]] bool setParameter(ScvaStereoDelayParameter parameter,
                                  std::uint8_t rawValue) noexcept;
  [[nodiscard]] bool scheduleParameter(ScvaStereoDelayParameter parameter,
                                       std::uint8_t rawValue) noexcept;
  void cancelScheduledParameters() noexcept;
  [[nodiscard]] std::size_t scheduledParameterCount() const noexcept;
  [[nodiscard]] constexpr std::size_t stateSize() const noexcept {
    return stateSizeBytes;
  }
  [[nodiscard]] bool serializeState(std::span<std::byte> output) const noexcept;
  [[nodiscard]] bool deserializeState(
      std::span<const std::byte> input) noexcept;
  [[nodiscard]] const ScvaStereoDelayRawParameters& parameters() const noexcept {
    return parameters_;
  }
  [[nodiscard]] ScvaEnhancerStereoSample process(
      ScvaEnhancerStereoSample input) noexcept;
  /** Render with a caller-reduced effective Level without changing raw slot 20. */
  [[nodiscard]] ScvaEnhancerStereoSample processWithLevelOverride(
      ScvaEnhancerStereoSample input, std::uint8_t rawLevel) noexcept;
  /** Render with the SCCore-observed controller target on the Feedback slot. */
  [[nodiscard]] ScvaEnhancerStereoSample processWithFeedbackOverride(
      ScvaEnhancerStereoSample input, std::uint8_t rawFeedback) noexcept;

private:
  struct ScheduledParameter {
    std::uint16_t samplesRemaining{};
    std::uint8_t rawValue{};
    bool active{};
  };

  [[nodiscard]] static bool admits(ScvaStereoDelayParameter parameter,
                                    std::uint8_t rawValue) noexcept;
  void advanceScheduledParameters() noexcept;
  [[nodiscard]] ScvaEnhancerStereoSample processWithLevelCoefficient(
      ScvaEnhancerStereoSample input, float levelCoefficient) noexcept;

  std::array<float, stateSamples> state_{};
  std::size_t stateCursor_{768U};
  std::unique_ptr<float[]> ringLeft_;
  std::unique_ptr<float[]> ringRight_;
  std::size_t ringCursor_{ringBase};
  ScvaStereoDelayRawParameters parameters_{};
  std::array<ScheduledParameter, 11> scheduled_{};
};

} // namespace gehenna::adel::efx
