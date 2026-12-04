#include "gehenna/adel/backends/sc88_dry_articulation.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gehenna::adel::backends {

float sc88TvaAttenuationGain(const std::uint16_t rawLevel) noexcept {
  if (rawLevel == 0xffffU) return 0.0F;
  if (rawLevel == 0U) return 1.0F;
  constexpr double kAttenuationScale = 0.0003973901495542363;
  constexpr double kAttenuationExponent = 0.8851483904741057;
  return static_cast<float>(std::exp(
    -kAttenuationScale *
    std::pow(static_cast<double>(rawLevel), kAttenuationExponent)));
}

double sc88EnvelopeTimeSeconds(const std::uint8_t rawTime) noexcept {
  constexpr double kTimeScaleSeconds = 0.04732650502216739;
  constexpr double kTimeCodeOctave = 18.15;
  const auto code = static_cast<double>(rawTime & 0x7fU);
  return kTimeScaleSeconds * (std::exp2(code / kTimeCodeOctave) - 1.0);
}

float sc88TvaVelocityGain(const std::uint16_t rawVelocityCurve,
                          const std::uint8_t midiVelocity) noexcept {
  const auto normalized = static_cast<float>(
    std::min<std::uint8_t>(midiVelocity, 127U)) / 127.0F;
  // Controlled Piano/Cello/Whistle tones all use d150. Whistle's static TVF
  // isolates a squared amplitude response across velocities 16..127. Preserve
  // the former linear diagnostic for any unmeasured curve word.
  return rawVelocityCurve == 0xd150U ? normalized * normalized : normalized;
}

Sc88DryTvaParameters provisionalSc88TvaParameters(
    const Sc88TonePartialForensics& partial,
    const std::uint16_t rawToneCommonLevel,
    const std::uint8_t midiVelocity) noexcept {
  Sc88DryTvaParameters result;
  // Exchange 7's proof scale was calibrated at velocity 100 while velocity
  // was linear. Rebase it by 127/100 so the measured squared response retains
  // that controlled anchor rather than creating a 21.3% level discontinuity.
  constexpr float kProofOutputTrim = 1.16205F;
  result.outputTrim = kProofOutputTrim;
  result.toneCommonGain = sc88TvaAttenuationGain(rawToneCommonLevel);
  result.partialLevelGain = sc88TvaAttenuationGain(partial.rawTvaLevel);
  result.velocityGain = sc88TvaVelocityGain(
    partial.rawTvaVelocityCurve, midiVelocity);
  result.levelGain = result.outputTrim * result.toneCommonGain *
    result.partialLevelGain * result.velocityGain;
  for (std::size_t index = 0; index < result.stageLevels.size(); ++index)
    result.stageLevels[index] =
      sc88TvaAttenuationGain(partial.rawTvaEnvelopeLevels[index]);
  for (std::size_t index = 0; index < result.stageSeconds.size(); ++index)
    result.stageSeconds[index] =
      sc88EnvelopeTimeSeconds(partial.rawTvaEnvelopeTimes[index]);
  // Exact-name SC-55/SC-88 lineage pins T3/T4/T5 shape byte bit 0. Attack
  // curvature remains controlled directly by the measured SC-88 Whistle rise.
  for (std::size_t index = 2; index < result.stageExponential.size(); ++index)
    result.stageExponential[index] =
      (partial.rawTvaEnvelopeShapes[index] & 1U) == 0U;
  return result;
}

bool Sc88DryTva::configure(const double sampleRate,
                           const Sc88DryTvaParameters& parameters) noexcept {
  if (!std::isfinite(sampleRate) || sampleRate <= 0.0 ||
      !std::isfinite(parameters.levelGain) || parameters.levelGain < 0.0F) {
    reset();
    return false;
  }
  for (const auto level : parameters.stageLevels)
    if (!std::isfinite(level) || level < 0.0F || level > 2.0F) {
      reset();
      return false;
    }
  for (const auto seconds : parameters.stageSeconds)
    if (!std::isfinite(seconds) || seconds < 0.0) {
      reset();
      return false;
    }
  sampleRate_ = sampleRate;
  parameters_ = parameters;
  reset();
  return true;
}

void Sc88DryTva::noteOn() noexcept {
  envelope_ = 0.0F;
  beginPhase(Phase::attack1, parameters_.stageLevels[0],
             parameters_.stageSeconds[0]);
}

void Sc88DryTva::noteOff() noexcept {
  if (phase_ == Phase::idle || phase_ == Phase::release) return;
  beginPhase(Phase::release, 0.0F, parameters_.stageSeconds[4]);
}

void Sc88DryTva::reset() noexcept {
  envelope_ = 0.0F;
  phaseStart_ = 0.0F;
  phaseTarget_ = 0.0F;
  phaseFrame_ = 0U;
  phaseFrames_ = 0U;
  phase_ = Phase::idle;
}

void Sc88DryTva::beginPhase(const Phase phase, const float target,
                            const double seconds) noexcept {
  phase_ = phase;
  phaseStart_ = envelope_;
  phaseTarget_ = target;
  phaseFrame_ = 0U;
  const auto durationScale = phase == Phase::release ? 4.0 : 1.0;
  phaseFrames_ = static_cast<std::uint64_t>(
    std::llround(seconds * durationScale * sampleRate_));
  if (phaseFrames_ == 0U) {
    envelope_ = phaseTarget_;
    advanceToNextPhase();
  }
}

void Sc88DryTva::advanceToNextPhase() noexcept {
  switch (phase_) {
  case Phase::attack1:
    beginPhase(Phase::attack2, parameters_.stageLevels[1],
               parameters_.stageSeconds[1]);
    break;
  case Phase::attack2:
    beginPhase(Phase::decay1, parameters_.stageLevels[2],
               parameters_.stageSeconds[2]);
    break;
  case Phase::decay1:
    beginPhase(Phase::decay2, parameters_.stageLevels[3],
               parameters_.stageSeconds[3]);
    break;
  case Phase::decay2:
    phase_ = Phase::sustain;
    break;
  case Phase::release:
    reset();
    break;
  default:
    break;
  }
}

float Sc88DryTva::process(const float input) noexcept {
  switch (phase_) {
  case Phase::idle:
    return 0.0F;
  case Phase::sustain:
    break;
  default: {
    ++phaseFrame_;
    const auto position = std::min(
      1.0, static_cast<double>(phaseFrame_) / static_cast<double>(phaseFrames_));
    if (phase_ == Phase::release) {
      constexpr double kReleaseCurve = 6.0;
      const auto tail = std::exp(-kReleaseCurve);
      const auto shaped =
        (std::exp(-kReleaseCurve * position) - tail) / (1.0 - tail);
      envelope_ = phaseTarget_ +
        (phaseStart_ - phaseTarget_) * static_cast<float>(shaped);
    } else if (phase_ == Phase::attack1 || phase_ == Phase::attack2) {
      // A velocity-normalized Whistle control follows this exponential
      // ease-out over its ROM-derived T1 duration; k=3 fits 50..250 ms points.
      constexpr double kAttackCurve = 3.0;
      const auto shaped = (1.0 - std::exp(-kAttackCurve * position)) /
        (1.0 - std::exp(-kAttackCurve));
      envelope_ = std::lerp(
        phaseStart_, phaseTarget_, static_cast<float>(shaped));
    } else if ((phase_ == Phase::decay1 && parameters_.stageExponential[2]) ||
               (phase_ == Phase::decay2 && parameters_.stageExponential[3])) {
      // Joint Cello/Piano fits against the pinned SC-88-map oracle place the
      // falling curve near 1.8; the earlier attack value 3 is not symmetric.
      constexpr double kDecayCurve = 1.8;
      const auto shaped = (1.0 - std::exp(-kDecayCurve * position)) /
        (1.0 - std::exp(-kDecayCurve));
      envelope_ = std::lerp(
        phaseStart_, phaseTarget_, static_cast<float>(shaped));
    } else {
      envelope_ = std::lerp(
        phaseStart_, phaseTarget_, static_cast<float>(position));
    }
    if (phaseFrame_ >= phaseFrames_) advanceToNextPhase();
    break;
  }
  }
  return input * envelope_ * parameters_.levelGain;
}

Sc88DryTvfParameters provisionalSc88TvfParameters(
    const Sc88TonePartialForensics& partial,
    const double sampleRate,
    const std::uint8_t midiNote) noexcept {
  Sc88DryTvfParameters result;
  result.mode = partial.rawTvfType == 0U
    ? Sc88DryTvfParameters::Mode::lowPass
    : partial.rawTvfType == 8U
      ? Sc88DryTvfParameters::Mode::highPass
      : Sc88DryTvfParameters::Mode::bypass;
  const auto signedKeyFollow = static_cast<double>(
    static_cast<std::int16_t>(partial.rawTvfKeyFollow));
  const auto keyFollowIndex =
    (static_cast<double>(midiNote) - 64.0) * signedKeyFollow / 16384.0;
  const auto baseIndex =
    static_cast<double>(partial.rawTvfBaseCutoff) + keyFollowIndex;
  const auto depth = std::clamp(
    static_cast<double>(partial.rawTvfEnvelopeDepth) / 32767.0, 0.0, 1.0);
  result.initialCutoffHz = sc88TvfCutoffHz(baseIndex, sampleRate);
  for (std::size_t index = 0; index < result.stageCutoffHz.size(); ++index) {
    const auto signedLevel = static_cast<double>(
      static_cast<std::int16_t>(partial.rawTvfEnvelopeLevels[index])) / 32767.0;
    result.stageCutoffHz[index] = sc88TvfCutoffHz(
      baseIndex + signedLevel * depth * 96.0, sampleRate);
    result.stageSeconds[index] =
      sc88EnvelopeTimeSeconds(partial.rawTvfEnvelopeTimes[index]);
  }
  result.resonanceQ = std::clamp(
    64.0 / static_cast<double>(std::max<std::uint8_t>(8U, partial.rawTvfResonance)),
    0.5, 8.0);
  return result;
}

double sc88TvfCutoffHz(const double cutoffIndex,
                       const double sampleRate) noexcept {
  if (!std::isfinite(cutoffIndex) || !std::isfinite(sampleRate) ||
      sampleRate <= 0.0) return 0.0;
  return std::clamp(
    440.0 * std::exp2((cutoffIndex - 64.0) / 12.0),
    10.0, sampleRate * 0.45);
}

bool Sc88DryTvf::configure(const double sampleRate,
                           const Sc88DryTvfParameters& parameters) noexcept {
  reset();
  if (!std::isfinite(sampleRate) || sampleRate <= 0.0 ||
      !std::isfinite(parameters.initialCutoffHz) ||
      parameters.initialCutoffHz <= 0.0 ||
      parameters.initialCutoffHz >= sampleRate * 0.5 ||
      !std::isfinite(parameters.resonanceQ) || parameters.resonanceQ <= 0.0) {
    return false;
  }
  for (const auto cutoff : parameters.stageCutoffHz)
    if (!std::isfinite(cutoff) || cutoff <= 0.0 || cutoff >= sampleRate * 0.5)
      return false;
  for (const auto seconds : parameters.stageSeconds)
    if (!std::isfinite(seconds) || seconds < 0.0) return false;
  parameters_ = parameters;
  mode_ = parameters.mode;
  sampleRate_ = sampleRate;
  k_ = 1.0 / parameters.resonanceQ;
  cutoffHz_ = parameters.initialCutoffHz;
  updateCoefficients(cutoffHz_);
  return true;
}

void Sc88DryTvf::updateCoefficients(const double cutoffHz) noexcept {
  const auto g = std::tan(std::numbers::pi * cutoffHz / sampleRate_);
  a1_ = 1.0 / (1.0 + g * (g + k_));
  a2_ = g * a1_;
  a3_ = g * a2_;
}

void Sc88DryTvf::noteOn() noexcept {
  cutoffHz_ = parameters_.initialCutoffHz;
  beginPhase(Phase::attack1, parameters_.stageCutoffHz[0],
             parameters_.stageSeconds[0]);
}

void Sc88DryTvf::noteOff() noexcept {
  if (phase_ == Phase::idle || phase_ == Phase::release) return;
  beginPhase(Phase::release, parameters_.stageCutoffHz[4],
             parameters_.stageSeconds[4]);
}

void Sc88DryTvf::reset() noexcept {
  integrator1_ = 0.0;
  integrator2_ = 0.0;
  phase_ = Phase::idle;
  phaseFrame_ = 0U;
  phaseFrames_ = 0U;
  coefficientCountdown_ = 0U;
}

void Sc88DryTvf::beginPhase(const Phase phase, const double target,
                            const double seconds) noexcept {
  phase_ = phase;
  phaseStartHz_ = cutoffHz_;
  phaseTargetHz_ = target;
  phaseFrame_ = 0U;
  phaseFrames_ = static_cast<std::uint64_t>(std::llround(seconds * sampleRate_));
  if (phaseFrames_ == 0U) {
    cutoffHz_ = phaseTargetHz_;
    updateCoefficients(cutoffHz_);
    advanceToNextPhase();
  }
}

void Sc88DryTvf::advanceToNextPhase() noexcept {
  switch (phase_) {
  case Phase::attack1:
    beginPhase(Phase::attack2, parameters_.stageCutoffHz[1],
               parameters_.stageSeconds[1]);
    break;
  case Phase::attack2:
    beginPhase(Phase::decay1, parameters_.stageCutoffHz[2],
               parameters_.stageSeconds[2]);
    break;
  case Phase::decay1:
    beginPhase(Phase::decay2, parameters_.stageCutoffHz[3],
               parameters_.stageSeconds[3]);
    break;
  case Phase::decay2:
    phase_ = Phase::sustain;
    break;
  case Phase::release:
    phase_ = Phase::idle;
    break;
  default:
    break;
  }
}

float Sc88DryTvf::process(const float input) noexcept {
  if (mode_ == Sc88DryTvfParameters::Mode::bypass) return input;
  if (phase_ != Phase::idle && phase_ != Phase::sustain) {
    ++phaseFrame_;
    const auto position = std::min(
      1.0, static_cast<double>(phaseFrame_) / static_cast<double>(phaseFrames_));
    cutoffHz_ = std::lerp(phaseStartHz_, phaseTargetHz_, position);
    if (coefficientCountdown_ == 0U || phaseFrame_ >= phaseFrames_) {
      updateCoefficients(cutoffHz_);
      coefficientCountdown_ = 31U;
    } else {
      --coefficientCountdown_;
    }
    if (phaseFrame_ >= phaseFrames_) advanceToNextPhase();
  }
  const auto v3 = static_cast<double>(input) - integrator2_;
  const auto v1 = a1_ * integrator1_ + a2_ * v3;
  const auto v2 = integrator2_ + a2_ * integrator1_ + a3_ * v3;
  integrator1_ = 2.0 * v1 - integrator1_;
  integrator2_ = 2.0 * v2 - integrator2_;
  const auto output = mode_ == Sc88DryTvfParameters::Mode::lowPass
    ? v2
    : static_cast<double>(input) - k_ * v1 - v2;
  return static_cast<float>(output);
}

} // namespace gehenna::adel::backends
