#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gehenna::adel::efx {

struct ScvaSpectrumStereoSample {
  float left{};
  float right{};
};

enum class ScvaSpectrumParameter : std::uint8_t {
  band1Gain,
  band2Gain,
  band3Gain,
  band4Gain,
  band5Gain,
  band6Gain,
  band7Gain,
  band8Gain,
  width,
  pan,
  level,
};

struct ScvaSpectrumRawParameters {
  std::array<std::uint8_t, 8> bandGain{60U, 65U, 67U, 70U, 66U, 63U, 60U,
                                        59U};
  std::uint8_t width{2U};
  std::uint8_t pan{64U};
  std::uint8_t level{127U};
  friend bool operator==(const ScvaSpectrumRawParameters&,
                         const ScvaSpectrumRawParameters&) = default;
};

/**
 * Native reconstruction of SCVA insertion EFX 01 01 (Spectrum).
 *
 * The processor is driven by a 256-float moving history window and the
 * coefficient programmer surface captured from the hash-pinned SCCore oracle.
 * Eight gain bands, width, pan and level are admitted at their native raw
 * ranges; unsupported addresses remain rejected by the complex-effects seam.
 */
class ScvaSpectrumProcessor {
public:
  /* SCCore queue probe: Spectrum coefficients commit 64 native samples after
     an aligned frame-zero write. */
  static constexpr std::uint16_t parameterApplyLatencySamples = 64U;
  static constexpr std::size_t stateHeaderBytes = 80U;
  static constexpr std::size_t stateSizeBytes =
      stateHeaderBytes + 256U * sizeof(float);

  ScvaSpectrumProcessor() noexcept;

  void selectFreshDefault() noexcept;
  void reset() noexcept;
  [[nodiscard]] bool setParameter(ScvaSpectrumParameter parameter,
                                  std::uint8_t rawValue) noexcept;
  [[nodiscard]] bool scheduleParameter(ScvaSpectrumParameter parameter,
                                       std::uint8_t rawValue) noexcept;
  void cancelScheduledParameters() noexcept;
  [[nodiscard]] std::size_t scheduledParameterCount() const noexcept;
  [[nodiscard]] constexpr std::size_t stateSize() const noexcept {
    return stateSizeBytes;
  }
  [[nodiscard]] bool serializeState(std::span<std::byte> output) const noexcept;
  [[nodiscard]] bool deserializeState(
      std::span<const std::byte> input) noexcept;
  [[nodiscard]] const ScvaSpectrumRawParameters& parameters() const noexcept {
    return parameters_;
  }
  [[nodiscard]] ScvaSpectrumStereoSample process(
      ScvaSpectrumStereoSample input) noexcept;
  /** Render with the SCCore-observed controller target on the Pan slot. */
  [[nodiscard]] ScvaSpectrumStereoSample processWithPanOverride(
      ScvaSpectrumStereoSample input, std::uint8_t rawPan) noexcept;
  /** Render with a caller-reduced effective Level without changing raw slot 20. */
  [[nodiscard]] ScvaSpectrumStereoSample processWithLevelOverride(
      ScvaSpectrumStereoSample input, std::uint8_t rawLevel) noexcept;

private:
  struct ScheduledParameter {
    std::uint16_t samplesRemaining{};
    std::uint8_t rawValue{};
    bool active{};
  };

  [[nodiscard]] float& state(std::size_t offset) noexcept;
  [[nodiscard]] float state(std::size_t offset) const noexcept;
  void advanceScheduledParameter() noexcept;
  void updateCoefficients() noexcept;
  [[nodiscard]] ScvaSpectrumStereoSample processWithLevelCoefficient(
      ScvaSpectrumStereoSample input, float levelCoefficient) noexcept;

  std::array<float, 256> state_{};
  std::size_t cursor_{};
  ScvaSpectrumRawParameters parameters_{};
  std::array<float, 0x220> coefficients_{};
  std::array<ScheduledParameter, 11> scheduled_{};
};

} // namespace gehenna::adel::efx
