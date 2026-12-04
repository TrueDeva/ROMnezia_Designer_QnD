#pragma once

#include "gehenna/adel/backends/sc88_control_rom.h"

#include <array>
#include <cstdint>

namespace gehenna::adel::backends {

struct Sc88DryTvaParameters {
  float outputTrim{1.0F};
  float toneCommonGain{1.0F};
  float partialLevelGain{1.0F};
  float velocityGain{1.0F};
  float levelGain{1.0F};
  std::array<float, 4> stageLevels{1.0F, 1.0F, 1.0F, 1.0F};
  std::array<double, 5> stageSeconds{0.0, 0.0, 0.0, 0.0, 0.0};
  std::array<bool, 5> stageExponential{true, true, true, true, true};
};

/** Lineage-derived approximation for an SC-88 precomputed TVA level word. */
[[nodiscard]] float sc88TvaAttenuationGain(std::uint16_t rawLevel) noexcept;

/** Independent analytic approximation of the Roland 0..127 envelope-time LUT. */
[[nodiscard]] double sc88EnvelopeTimeSeconds(std::uint8_t rawTime) noexcept;

/** Measured SC-88-map TVA amplitude response for velocity-curve word d150. */
[[nodiscard]] float sc88TvaVelocityGain(
    std::uint16_t rawVelocityCurve, std::uint8_t midiVelocity) noexcept;

/**
 * First explicit TVA boundary.
 *
 * The four level words and five time bytes drive the native phase topology:
 * Attack 1, Attack 2, Decay 1, Decay 2/sustain, and Release. Conversions are
 * independently approximated from SC-55/SC-88 lineage and a controlled SC-88
 * reference. Attack/release curvature, T3/T4 shape selection, and d150
 * velocity response are measured; key/velocity time scaling and other curve
 * words remain open. The proof
 * output trim is not claimed as a native DAC scale. Sample
 * descriptor word 18 is deliberately absent: exact SC-55/SC-88 waveform
 * lineage rejects treating that still-opaque field as a proven gain control.
 */
[[nodiscard]] Sc88DryTvaParameters provisionalSc88TvaParameters(
    const Sc88TonePartialForensics& partial,
    std::uint16_t rawToneCommonLevel = 0U,
    std::uint8_t midiVelocity = 127U) noexcept;

class Sc88DryTva {
public:
  [[nodiscard]] bool configure(double sampleRate,
                               const Sc88DryTvaParameters& parameters) noexcept;
  void noteOn() noexcept;
  void noteOff() noexcept;
  void reset() noexcept;
  [[nodiscard]] bool active() const noexcept { return phase_ != Phase::idle; }
  [[nodiscard]] float process(float input) noexcept;

private:
  enum class Phase : std::uint8_t {
    idle,
    attack1,
    attack2,
    decay1,
    decay2,
    sustain,
    release
  };

  void beginPhase(Phase phase, float target, double seconds) noexcept;
  void advanceToNextPhase() noexcept;

  double sampleRate_{};
  Sc88DryTvaParameters parameters_{};
  float envelope_{};
  float phaseStart_{};
  float phaseTarget_{};
  std::uint64_t phaseFrame_{};
  std::uint64_t phaseFrames_{};
  Phase phase_{Phase::idle};
};

struct Sc88DryTvfParameters {
  enum class Mode : std::uint8_t { bypass, lowPass, highPass };

  Mode mode{Mode::bypass};
  double initialCutoffHz{20000.0};
  std::array<double, 5> stageCutoffHz{20000.0, 20000.0, 20000.0,
                                      20000.0, 20000.0};
  std::array<double, 5> stageSeconds{};
  double resonanceQ{1.0};
};

/** Roland cutoff index: 64 ~= 440 Hz and twelve steps ~= one octave. */
[[nodiscard]] double sc88TvfCutoffHz(
    double cutoffIndex, double sampleRate) noexcept;

/**
 * First independent TVF approximation; raw type 0 selects low-pass. The
 * cutoff anchor is calibrated only to avoid contradicting the controlled
 * Cello spectrum and remains explicitly non-conformant.
 */
[[nodiscard]] Sc88DryTvfParameters provisionalSc88TvfParameters(
    const Sc88TonePartialForensics& partial,
    double sampleRate,
    std::uint8_t midiNote = 64U) noexcept;

class Sc88DryTvf {
public:
  [[nodiscard]] bool configure(double sampleRate,
                               const Sc88DryTvfParameters& parameters) noexcept;
  void noteOn() noexcept;
  void noteOff() noexcept;
  void reset() noexcept;
  [[nodiscard]] float process(float input) noexcept;

private:
  enum class Phase : std::uint8_t {
    idle, attack1, attack2, decay1, decay2, sustain, release
  };

  void beginPhase(Phase phase, double target, double seconds) noexcept;
  void advanceToNextPhase() noexcept;
  void updateCoefficients(double cutoffHz) noexcept;

  Sc88DryTvfParameters parameters_{};
  Sc88DryTvfParameters::Mode mode_{Sc88DryTvfParameters::Mode::bypass};
  Phase phase_{Phase::idle};
  double sampleRate_{};
  double cutoffHz_{};
  double phaseStartHz_{};
  double phaseTargetHz_{};
  std::uint64_t phaseFrame_{};
  std::uint64_t phaseFrames_{};
  std::uint32_t coefficientCountdown_{};
  double a1_{};
  double a2_{};
  double a3_{};
  double k_{};
  double integrator1_{};
  double integrator2_{};
};

} // namespace gehenna::adel::backends
