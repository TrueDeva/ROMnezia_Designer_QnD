#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gehenna::adel::efx {

struct ScvaStereoEqStereoSample {
  float left{};
  float right{};
};

enum class ScvaStereoEqParameter : std::uint8_t {
  level,
  lowGain,
  highGain,
  lowFrequency,
  highFrequency,
  mid1Frequency,
  mid1Q,
  mid1Gain,
  mid2Frequency,
  mid2Q,
  mid2Gain,
};

struct ScvaStereoEqRawParameters {
  std::uint8_t level{127};
  // Frequency controls share these coefficient cells but their cross-product
  // is admitted from the measured 2x25 cross-product tables.
  std::uint8_t lowGain{69};
  std::uint8_t lowFrequency{1};
  std::uint8_t highGain{52};
  std::uint8_t highFrequency{1};
  std::uint8_t mid1Frequency{72};
  std::uint8_t mid1Q{0};
  std::uint8_t mid1Gain{72};
  std::uint8_t mid2Frequency{56};
  std::uint8_t mid2Q{0};
  std::uint8_t mid2Gain{56};
  friend bool operator==(const ScvaStereoEqRawParameters&,
                         const ScvaStereoEqRawParameters&) = default;
};

/**
 * Sound Canvas VA Stereo-EQ fresh-default recurrence at 32 kHz.
 *
 * This is an independent, signal-only reconstruction of insertion EFX 01 00.
 * It preserves the observed 256-float moving history window and removes only
 * the deterministic additive anti-denormal bias. Conformance is therefore
 * measured against a zero-input-baseline-corrected SCCore response.
 *
 * Level and the four shelf controls are admitted from complete stable Q15
 * surfaces: the shelf tables cover both frequency states crossed with every
 * gain value. Mid-band controls use the native 16 x 5 x 25 coefficient
 * programmer surface (frequency state, Q, and gain).
 */
class ScvaStereoEqProcessor {
public:
  static constexpr std::uint16_t parameterApplyLatencySamples = 64U;
  static constexpr std::size_t stateHeaderBytes = 80U;
  static constexpr std::size_t stateSizeBytes =
      stateHeaderBytes + 256U * sizeof(float);

  ScvaStereoEqProcessor() noexcept;

  void selectFreshDefault() noexcept;
  void reset() noexcept;
  [[nodiscard]] bool setParameter(ScvaStereoEqParameter parameter,
                                  std::uint8_t rawValue) noexcept;
  [[nodiscard]] bool scheduleParameter(ScvaStereoEqParameter parameter,
                                       std::uint8_t rawValue) noexcept;
  void cancelScheduledParameters() noexcept;
  [[nodiscard]] std::size_t scheduledParameterCount() const noexcept;
  [[nodiscard]] constexpr std::size_t stateSize() const noexcept {
    return stateSizeBytes;
  }
  [[nodiscard]] bool serializeState(std::span<std::byte> output) const noexcept;
  [[nodiscard]] bool deserializeState(
      std::span<const std::byte> input) noexcept;
  [[nodiscard]] const ScvaStereoEqRawParameters& parameters() const noexcept {
    return parameters_;
  }
  [[nodiscard]] ScvaStereoEqStereoSample process(
      ScvaStereoEqStereoSample input) noexcept;
  /** Render with a caller-reduced effective Level without changing raw slot 1. */
  [[nodiscard]] ScvaStereoEqStereoSample processWithLevelOverride(
      ScvaStereoEqStereoSample input, std::uint8_t rawLevel) noexcept;

private:
  struct ScheduledParameter {
    std::uint16_t samplesRemaining{};
    std::uint8_t rawValue{};
    bool active{};
  };

  struct ShelfProgram {
    float firstInput{};
    float firstHistory1{};
    float firstHistory2{};
    float secondInput{};
    float secondHistory1{};
    float secondHistory2{};
  };

  struct MidProgram {
    float combineCurrent{};
    float combinePrevious{};
    float delayInput{};
    float delayHistory{};
    float currentHistory1{};
    float currentHistory2{};
    float delayMix{};
    float postCurrent{};
    float postPrevious{};
    float outputCurrent{};
    float outputPrevious{};
    float outputScale{};
  };

  [[nodiscard]] float& state(std::size_t offset) noexcept;
  [[nodiscard]] float state(std::size_t offset) const noexcept;
  void advanceScheduledParameter() noexcept;
  void updateShelfCoefficients() noexcept;
  void updateMidCoefficients() noexcept;
  [[nodiscard]] ScvaStereoEqStereoSample processWithLevelCoefficient(
      ScvaStereoEqStereoSample input, float levelCoefficient) noexcept;

  std::array<float, 256> state_{};
  std::size_t cursor_{};
  ScvaStereoEqRawParameters parameters_{};
  float level_{};
  ShelfProgram shelf_{};
  MidProgram mid1_{};
  MidProgram mid2_{};
  std::array<ScheduledParameter, 11> scheduled_{};
};

} // namespace gehenna::adel::efx
