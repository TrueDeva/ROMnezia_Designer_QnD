#include "gehenna/adel/efx/scva_modulation.h"
#include "gehenna/adel/efx/scva_modulation_coefficients.h"
#include "gehenna/adel/efx/scva_modulation_core.h"
#include "gehenna/adel/efx/scva_modulation_depth.h"
#include "gehenna/adel/efx/scva_modulation_rate.h"
#include "gehenna/adel/efx/scva_level.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gehenna::adel::efx {
namespace {

constexpr float kPi = 3.14159265358979323846F;
constexpr float kGuard = 1.0e-5F;
constexpr std::uint32_t kStateMagic = 0x31444F4DU; // "MOD1"
constexpr std::uint32_t kStateVersion = 3U;

#include "generated/scva_enhancer_coefficients.inc"

constexpr float fromQ15(const std::int32_t value) noexcept {
  return static_cast<float>(value) / 32768.0F;
}

[[nodiscard]] float modulationGain(const std::uint8_t rawDepth,
                                   const float waveform) noexcept {
  const auto& coefficients =
      gehenna_scva_modulation_depth_coefficients[rawDepth];
  // The depth overlay is a two-weight mixer, not a linear attenuation.  The
  // first coefficient is the dry path (stored at twice its audible weight),
  // while the second coefficient weights the selected waveform envelope.
  return 0.5F * coefficients[0] + coefficients[1] * waveform;
}

void writeU32(const std::span<std::byte> output, std::size_t& offset,
              const std::uint32_t value) noexcept {
  for (unsigned shift = 0U; shift < 32U; shift += 8U)
    output[offset++] = static_cast<std::byte>((value >> shift) & 0xffU);
}

[[nodiscard]] std::uint32_t readU32(const std::span<const std::byte> input,
                                    std::size_t& offset) noexcept {
  std::uint32_t value{};
  for (unsigned shift = 0U; shift < 32U; shift += 8U)
    value |= static_cast<std::uint32_t>(
        std::to_integer<std::uint8_t>(input[offset++])) << shift;
  return value;
}

void writeFloat(const std::span<std::byte> output, std::size_t& offset,
                const float value) noexcept {
  std::uint32_t bits{};
  std::memcpy(&bits, &value, sizeof(bits));
  writeU32(output, offset, bits);
}

[[nodiscard]] float readFloat(const std::span<const std::byte> input,
                              std::size_t& offset) noexcept {
  const auto bits = readU32(input, offset);
  float value{};
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

} // namespace

ScvaModulationProcessor::ScvaModulationProcessor(
    const ScvaModulationMode mode) noexcept : mode_(mode) {
  selectFreshDefault();
}

void ScvaModulationProcessor::selectFreshDefault() noexcept {
  cancelScheduledParameters();
  parameters_ = {};
  updateCoefficients();
  reset();
}

void ScvaModulationProcessor::reset() noexcept {
  // SCCore seeds the modulation state arena with its anti-denormal floor
  // before the first frame. Keep the portable processor on that same reset
  // boundary instead of introducing a zero-state discontinuity.
  phase_ = kGuard;
  state_.fill(kGuard);
  cursor_ = 0U;
}

float& ScvaModulationProcessor::state(const std::size_t offset) noexcept {
  return state_[(cursor_ + (offset / sizeof(float))) & 0xffU];
}

float ScvaModulationProcessor::state(const std::size_t offset) const noexcept {
  return state_[(cursor_ + (offset / sizeof(float))) & 0xffU];
}

void ScvaModulationProcessor::updateCoefficients() noexcept {
  std::array<float, 25U * 3U> low{};
  std::array<float, 25U * 3U> high{};
  for (std::size_t i = 0U; i < 25U; ++i) {
    for (std::size_t j = 0U; j < 3U; ++j) {
      low[i * 3U + j] = fromQ15(kLowShelfQ15[i][j]);
      high[i * 3U + j] = fromQ15(kHighShelfQ15[i][j]);
    }
  }
  const float* lowRow = low.data() +
      static_cast<std::size_t>(parameters_.lowEqGain - 52U) * 3U;
  const float* highRow = high.data() +
      static_cast<std::size_t>(parameters_.highEqGain - 52U) * 3U;
  const float level = scva_level_coefficient(parameters_.level);
  gehenna_scva_modulation_fill_coefficients(
      coefficients_.data(), coefficients_.size(), parameters_.wave,
      parameters_.rate, parameters_.depth, parameters_.lowEqGain,
      parameters_.highEqGain, parameters_.level,
      gehenna_scva_modulation_rate_coefficients,
      gehenna_scva_modulation_depth_coefficients, level, lowRow, highRow);
}

bool ScvaModulationProcessor::admits(
    const ScvaModulationParameter parameter,
    const std::uint8_t rawValue) noexcept {
  switch (parameter) {
    case ScvaModulationParameter::wave:
      return rawValue <= 4U;
    case ScvaModulationParameter::rate:
    case ScvaModulationParameter::depth:
    case ScvaModulationParameter::level:
      return rawValue <= 127U;
    case ScvaModulationParameter::lowEqGain:
    case ScvaModulationParameter::highEqGain:
      return rawValue >= 52U && rawValue <= 76U;
  }
  return false;
}

float ScvaModulationProcessor::waveValue(const std::uint8_t rawWave,
                                         const float phase) noexcept {
  switch (rawWave) {
    case 0U: // sine
      return 0.5F + 0.5F * std::sinf(2.0F * kPi * phase);
    case 1U: // square
      return phase < 0.5F ? 1.0F : 0.0F;
    case 2U: // triangle
      return phase < 0.5F ? 2.0F * phase : 2.0F * (1.0F - phase);
    case 3U: // saw
      return phase;
    case 4U: // saw2
      return 1.0F - phase;
    default:
      return 0.0F;
  }
}

bool ScvaModulationProcessor::setParameter(
    const ScvaModulationParameter parameter,
    const std::uint8_t rawValue) noexcept {
  if (!admits(parameter, rawValue)) return false;
  scheduled_[static_cast<std::size_t>(parameter)].active = false;
  switch (parameter) {
    case ScvaModulationParameter::wave: parameters_.wave = rawValue; break;
    case ScvaModulationParameter::rate: parameters_.rate = rawValue; break;
    case ScvaModulationParameter::depth: parameters_.depth = rawValue; break;
    case ScvaModulationParameter::lowEqGain: parameters_.lowEqGain = rawValue; break;
    case ScvaModulationParameter::highEqGain: parameters_.highEqGain = rawValue; break;
    case ScvaModulationParameter::level: parameters_.level = rawValue; break;
  }
  updateCoefficients();
  return true;
}

bool ScvaModulationProcessor::scheduleParameter(
    const ScvaModulationParameter parameter,
    const std::uint8_t rawValue) noexcept {
  if (!admits(parameter, rawValue)) return false;
  scheduled_[static_cast<std::size_t>(parameter)] = {
      parameterApplyLatencySamples, rawValue, true};
  return true;
}

void ScvaModulationProcessor::cancelScheduledParameters() noexcept {
  scheduled_.fill({});
}

std::size_t ScvaModulationProcessor::scheduledParameterCount() const noexcept {
  std::size_t count{};
  for (const auto& scheduled : scheduled_)
    if (scheduled.active) ++count;
  return count;
}

void ScvaModulationProcessor::advanceScheduledParameters() noexcept {
  for (std::size_t index = 0U; index < scheduled_.size(); ++index) {
    auto& scheduled = scheduled_[index];
    if (!scheduled.active) continue;
    if (scheduled.samplesRemaining > 0U) {
      --scheduled.samplesRemaining;
      continue;
    }
    scheduled.active = false;
    (void)setParameter(static_cast<ScvaModulationParameter>(index),
                       scheduled.rawValue);
  }
}

bool ScvaModulationProcessor::serializeState(
    const std::span<std::byte> output) const noexcept {
  if (output.size() < stateSizeBytes) return false;
  std::size_t offset = 0U;
  writeU32(output, offset, kStateMagic);
  writeU32(output, offset, kStateVersion);
  const std::uint8_t raw[6] = {parameters_.wave, parameters_.rate,
                               parameters_.depth, parameters_.lowEqGain,
                               parameters_.highEqGain, parameters_.level};
  for (const auto value : raw) output[offset++] = static_cast<std::byte>(value);
  output[offset++] = std::byte{0};
  output[offset++] = std::byte{0};
  for (const auto& scheduled : scheduled_) {
    writeU32(output, offset,
             static_cast<std::uint32_t>(scheduled.samplesRemaining) |
                 (static_cast<std::uint32_t>(scheduled.rawValue) << 16U) |
                 (static_cast<std::uint32_t>(scheduled.active ? 1U : 0U)
                  << 24U));
  }
  writeFloat(output, offset, phase_);
  writeU32(output, offset, static_cast<std::uint32_t>(cursor_));
  for (const auto value : state_) writeFloat(output, offset, value);
  return offset == stateSizeBytes;
}

bool ScvaModulationProcessor::deserializeState(
    const std::span<const std::byte> input) noexcept {
  constexpr std::size_t legacyStateSize = stateHeaderBytes + sizeof(float);
  if (input.size() < legacyStateSize) return false;
  std::size_t offset = 0U;
  if (readU32(input, offset) != kStateMagic) return false;
  const auto version = readU32(input, offset);
  if (version != 1U && version != 2U && version != kStateVersion) return false;
  std::array<std::uint8_t, 6> raw{};
  for (auto& value : raw)
    value = std::to_integer<std::uint8_t>(input[offset++]);
  offset += 2U;
  std::array<ScheduledParameter, 6> scheduled{};
  for (auto& value : scheduled) {
    const auto packed = readU32(input, offset);
    value.samplesRemaining = static_cast<std::uint16_t>(packed & 0xffffU);
    value.rawValue = static_cast<std::uint8_t>((packed >> 16U) & 0xffU);
    const auto active = static_cast<std::uint8_t>((packed >> 24U) & 0xffU);
    if (active > 1U) return false;
    value.active = active != 0U;
  }
  const float phase = readFloat(input, offset);
  if (!std::isfinite(phase) || phase < 0.0F || phase >= 1.0F) return false;
  for (std::size_t index = 0U; index < raw.size(); ++index) {
    if (!admits(static_cast<ScvaModulationParameter>(index), raw[index]))
      return false;
    if (scheduled[index].active &&
        !admits(static_cast<ScvaModulationParameter>(index),
                scheduled[index].rawValue))
      return false;
  }
  parameters_ = {raw[0], raw[1], raw[2], raw[3], raw[4], raw[5]};
  scheduled_ = scheduled;
  phase_ = phase;
  if (version == kStateVersion) {
    if (input.size() < stateSizeBytes) return false;
    const auto candidateCursor = readU32(input, offset);
    if (candidateCursor > 255U) return false;
    std::array<float, 256> candidateState{};
    for (auto& value : candidateState) {
      value = readFloat(input, offset);
      if (!std::isfinite(value)) return false;
    }
    cursor_ = candidateCursor;
    state_ = candidateState;
  } else {
    // v1/v2 had no moving state window.  Keep migration deterministic and
    // avoid interpreting trailing bytes from an unrelated envelope as DSP
    // state.
    reset();
  }
  updateCoefficients();
  return true;
}

ScvaEnhancerStereoSample ScvaModulationProcessor::process(
    const ScvaEnhancerStereoSample input) noexcept {
  advanceScheduledParameters();
  return processWithLevelCoefficient(input, -1.0F);
}

ScvaEnhancerStereoSample ScvaModulationProcessor::processWithRateOverride(
    const ScvaEnhancerStereoSample input, const std::uint8_t rawRate) noexcept {
  advanceScheduledParameters();
  const float savedRate = coefficients_[0x01eU];
  coefficients_[0x01eU] = gehenna_scva_modulation_rate_coefficients[rawRate];
  const auto output = processWithLevelCoefficient(input, -1.0F);
  coefficients_[0x01eU] = savedRate;
  return output;
}

ScvaEnhancerStereoSample ScvaModulationProcessor::processWithLevelOverride(
    const ScvaEnhancerStereoSample input, const std::uint8_t rawLevel) noexcept {
  advanceScheduledParameters();
  return processWithLevelCoefficient(input, scva_level_coefficient(rawLevel));
}

ScvaEnhancerStereoSample ScvaModulationProcessor::processWithLevelCoefficient(
    const ScvaEnhancerStereoSample input, const float levelCoefficient) noexcept {
  const auto output = gehenna_scva_modulation_core_process_with_level(
      state_.data(), &cursor_, coefficients_.data(),
      mode_ == ScvaModulationMode::autoPan ? 1U : 0U, levelCoefficient,
      input.left, input.right);
  return {output.left, output.right};
}

} // namespace gehenna::adel::efx
