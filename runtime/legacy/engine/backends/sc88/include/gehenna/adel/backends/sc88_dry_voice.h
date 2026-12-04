#pragma once

#include "gehenna/adel/backends/sc88_wave_rom.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace gehenna::adel::backends {

/**
 * Prepared owner-ROM waveform for the first dry playback proof.
 *
 * PCM-point decoding and loop geometry are evidence-backed. Pitch stepping,
 * interpolation selection, TVA, TVF, LFO, and effects remain outside this
 * type so their provisional implementations cannot become silent facts.
 */
struct Sc88PreparedDryWave {
  Sc88WaveDecodeError error{Sc88WaveDecodeError::none};
  std::vector<std::int32_t> deltas;
  std::vector<float> points;
  std::size_t loopStartPoint{};
  std::int64_t loopDeltaSum{};
  float predictorScale{1.0F / 131072.0F};
  std::uint8_t rootKey{};
  Sc88SamplePlaybackMode playbackMode{Sc88SamplePlaybackMode::unknown};
  // VSC 3.2 stores absolute signed-12-bit PCM rather than an accumulated
  // delta stream. Keep the distinction explicit for correct loop wrapping.
  bool absolutePcm{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return error == Sc88WaveDecodeError::none && !points.empty() &&
           points.size() == deltas.size();
  }
};

[[nodiscard]] Sc88PreparedDryWave prepareSc88DryWave(
    std::span<const std::byte> canonicalWaveRom,
    const Sc88SampleDescriptor& descriptor);

enum class Sc88DryInterpolation : std::uint8_t {
  nearest,
  linearApproximation,
  sccoreFourTapFir,
};

enum class Sc88DryInterpolationKernelError : std::uint8_t {
  none,
  unexpectedSccoreImageSize,
  malformedCoefficientTable,
};

constexpr std::size_t sc88DryInterpolationPhaseCount = 128U;
constexpr std::size_t sc88DryInterpolationTapCount = 4U;

/**
 * SCCore's sampler FIR table, extracted in memory from the exact immutable DLL.
 *
 * The coefficient payload remains outside ROMnezia and is never written to the
 * product tree or cache as a derived artifact.
 */
struct Sc88DryInterpolationKernel {
  Sc88DryInterpolationKernelError error{
      Sc88DryInterpolationKernelError::unexpectedSccoreImageSize};
  std::array<std::array<float, sc88DryInterpolationTapCount>,
             sc88DryInterpolationPhaseCount> phases{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return error == Sc88DryInterpolationKernelError::none;
  }
};

[[nodiscard]] Sc88DryInterpolationKernel decodeSc88DryInterpolationKernel(
    std::span<const std::byte> exactSccoreImage) noexcept;

/**
 * Provisional 32 kHz PCM-point clock divided by the host output rate.
 *
 * The 24.576 MHz XP clock, the exact 32 kHz integer divider, and dry SCCore
 * Cello pitch agree closely. The actual pitch-word path is not yet proved, so
 * this remains an audible-proof policy rather than a conformance constant.
 */
[[nodiscard]] double provisionalSc88RootPhaseIncrement(
    double outputSampleRate) noexcept;

/**
 * Allocation-free single dry voice over a prepared SC-88 waveform.
 *
 * The caller supplies owner-ROM-resolved attack and sustain phase increments.
 * The voice switches to the sustain value only after the first complete sample
 * traversal. A separate dynamic ratio supports pitch bend and GS/RPN tuning
 * without rebuilding the static ROM pitch context.
 */
class Sc88DryVoice {
public:
  [[nodiscard]] bool start(const Sc88PreparedDryWave& wave,
                           std::uint8_t velocity,
                           double initialPhaseIncrement,
                           double sustainPhaseIncrement,
                           Sc88DryInterpolation interpolation,
                           const Sc88DryInterpolationKernel* kernel = nullptr) noexcept;
  void setDynamicPitchRatio(double ratio) noexcept;
  void stop() noexcept;
  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] bool sustainPitchActive() const noexcept {
    return sustainPitchActive_;
  }
  [[nodiscard]] double diagnosticPhaseIncrement() const noexcept;
  [[nodiscard]] float renderNext() noexcept;

private:
  [[nodiscard]] float sampleAtCurrentPhase() const noexcept;
  [[nodiscard]] float pointAtVirtualIndex(std::int64_t index) const noexcept;
  void advance() noexcept;

  const Sc88PreparedDryWave* wave_{};
  double phase_{};
  double initialPhaseIncrement_{};
  double sustainPhaseIncrement_{};
  double dynamicPitchRatio_{1.0};
  float gain_{};
  int direction_{1};
  bool enteredLoop_{};
  bool sustainPitchActive_{};
  bool active_{};
  const Sc88DryInterpolationKernel* interpolationKernel_{};
  Sc88DryInterpolation interpolation_{Sc88DryInterpolation::linearApproximation};
};

} // namespace gehenna::adel::backends
