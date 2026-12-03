#pragma once

#include "gehenna/adel/efx/scva_enhancer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace gehenna::adel::efx {

enum class ScvaFlangerParameter : std::uint8_t {
  preFilter,
  cutoff,
  preDelay,
  rate,
  depth,
  feedback,
  phase,
  balance,
  lowEqGain,
  highEqGain,
  level,
};

struct ScvaFlangerRawParameters {
  std::uint8_t preFilter{0};
  std::uint8_t cutoff{0};
  std::uint8_t preDelay{16};
  std::uint8_t rate{11};
  std::uint8_t depth{24};
  std::uint8_t feedback{104};
  std::uint8_t phase{90};
  std::uint8_t balance{64};
  std::uint8_t lowEqGain{64};
  std::uint8_t highEqGain{64};
  std::uint8_t level{104};
  friend bool operator==(const ScvaFlangerRawParameters&,
                         const ScvaFlangerRawParameters&) = default;
};

/**
 * Bounded native SCVA Stereo Flanger (raw type 01 23) / Stereo Chorus
 * (raw type 01 42) delay-history kernel. Chorus-specific wrapper behavior
 * remains a separately calibrated variant.
 *
 * The processor is derived from the pinned SCCore state topology: a 1024
 * float moving state window and a 262144 float history ring.  Programmer
 * tables are consumed from the small C-compatible helpers in this directory;
 * the implementation does not load or link the proprietary SCCore binary.
 */
class ScvaFlangerProcessor final {
public:
  /* Legacy compatibility seam retained for callers that inspect the common
   * SCVA timing constant.  Flanger's measured native commit is shorter; the
   * scheduler selects the effect-specific value below. */
  static constexpr std::uint16_t parameterApplyLatencySamples = 96U;
  static constexpr std::uint16_t flangerParameterApplyLatencySamples = 64U;
  static constexpr std::uint16_t chorusParameterApplyLatencySamples = 64U;
  static constexpr std::size_t stateSamples = 1024U;
  static constexpr std::size_t stateWindowSamples = 256U;
  static constexpr std::size_t stateBase = stateSamples - stateWindowSamples;
  static constexpr std::size_t ringSamples = 262144U;
  static constexpr std::size_t ringWindowSamples = 65536U;
  static constexpr std::size_t ringBase = ringSamples - ringWindowSamples;
  static constexpr std::size_t stateHeaderBytes = 80U;
  static constexpr std::size_t stateSizeBytes =
      stateHeaderBytes + stateSamples * sizeof(float) +
      ringSamples * sizeof(float);

  /* false selects Stereo Flanger; true selects the structurally twinned
   * Stereo Chorus surface (feedback is fixed to the guard coefficient). */
  explicit ScvaFlangerProcessor(bool chorusVariant = false) noexcept;

  void selectFreshDefault() noexcept;
  void reset() noexcept;
  [[nodiscard]] bool setParameter(ScvaFlangerParameter parameter,
                                  std::uint8_t rawValue) noexcept;
  [[nodiscard]] bool scheduleParameter(ScvaFlangerParameter parameter,
                                       std::uint8_t rawValue) noexcept;
  void cancelScheduledParameters() noexcept;
  [[nodiscard]] std::size_t scheduledParameterCount() const noexcept;
  [[nodiscard]] constexpr std::size_t stateSize() const noexcept {
    return stateSizeBytes;
  }
  [[nodiscard]] bool serializeState(std::span<std::byte> output) const noexcept;
  [[nodiscard]] bool deserializeState(
      std::span<const std::byte> input) noexcept;
  [[nodiscard]] const ScvaFlangerRawParameters& parameters() const noexcept {
    return parameters_;
  }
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

  [[nodiscard]] static bool admits(ScvaFlangerParameter parameter,
                                   std::uint8_t rawValue) noexcept;
  void advanceScheduledParameters() noexcept;
  void rebuildCoefficients() noexcept;
  [[nodiscard]] float historyRead(float phase, float gain) noexcept;
  [[nodiscard]] ScvaEnhancerStereoSample processWithLevelCoefficient(
      ScvaEnhancerStereoSample input, float levelCoefficient) noexcept;

  std::array<float, stateSamples> state_{};
  std::size_t stateCursor_{stateBase};
  std::unique_ptr<float[]> history_;
  std::size_t historyCursor_{ringBase};
  ScvaFlangerRawParameters parameters_{};
  std::array<ScheduledParameter, 11> scheduled_{};
  std::array<float, 0x220> coefficients_{};
  bool chorusVariant_{false};
};

} // namespace gehenna::adel::efx
