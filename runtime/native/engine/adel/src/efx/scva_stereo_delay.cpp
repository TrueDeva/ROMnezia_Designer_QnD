#include "gehenna/adel/efx/scva_stereo_delay.h"
#include "gehenna/adel/efx/scva_level.h"

#include "gehenna/adel/efx/scva_stereo_delay_coefficients.h"
#include "gehenna/adel/efx/scva_stereo_delay_tables.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

namespace gehenna::adel::efx {
namespace {

constexpr float kGuard = 1.0e-5F;
constexpr std::uint32_t kStateMagic = 0x53445631U;
constexpr std::uint32_t kStateVersion = 1U;

[[nodiscard]] constexpr float q15(const std::int32_t value) noexcept {
  return value == GEHENNA_SCVA_DELAY_EPSILON_Q15
    ? kGuard : static_cast<float>(value) / 32768.0F;
}

void writeU16(const std::span<std::byte> output, std::size_t& offset,
              const std::uint16_t value) noexcept {
  output[offset++] = static_cast<std::byte>(value & 0xffU);
  output[offset++] = static_cast<std::byte>((value >> 8U) & 0xffU);
}

void writeU32(const std::span<std::byte> output, std::size_t& offset,
              const std::uint32_t value) noexcept {
  for (unsigned shift = 0U; shift < 32U; shift += 8U)
    output[offset++] = static_cast<std::byte>((value >> shift) & 0xffU);
}

[[nodiscard]] std::uint16_t readU16(const std::span<const std::byte> input,
                                    std::size_t& offset) noexcept {
  const auto lo = std::to_integer<std::uint16_t>(input[offset++]);
  const auto hi = std::to_integer<std::uint16_t>(input[offset++]);
  return static_cast<std::uint16_t>(lo | (hi << 8U));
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

[[nodiscard]] bool finiteFloatArray(const std::span<const std::byte> input,
                                    std::size_t& offset,
                                    const std::size_t count) noexcept {
  for (std::size_t i = 0U; i < count; ++i) {
    if (!std::isfinite(readFloat(input, offset))) return false;
  }
  return true;
}

void writeFloatArray(const std::span<std::byte> output, std::size_t& offset,
                    const float* values, const std::size_t count) noexcept {
  for (std::size_t i = 0U; i < count; ++i) writeFloat(output, offset, values[i]);
}

void writeZeroes(const std::span<std::byte> output, std::size_t& offset,
                 const std::size_t count) noexcept {
  for (std::size_t i = 0U; i < count; ++i) output[offset++] = std::byte{0};
}

} // namespace

ScvaStereoDelayProcessor::ScvaStereoDelayProcessor() noexcept
    : ringLeft_(new (std::nothrow) float[ringSamples]{}),
      ringRight_(new (std::nothrow) float[ringSamples]{}) {
  selectFreshDefault();
}

void ScvaStereoDelayProcessor::selectFreshDefault() noexcept {
  cancelScheduledParameters();
  parameters_ = {};
  reset();
}

void ScvaStereoDelayProcessor::reset() noexcept {
  state_.fill(kGuard);
  stateCursor_ = ringWindowSamples / 256U * 3U;
  ringCursor_ = ringBase;
  if (ringLeft_ != nullptr)
    std::fill_n(ringLeft_.get(), ringSamples, kGuard);
  if (ringRight_ != nullptr)
    std::fill_n(ringRight_.get(), ringSamples, kGuard);
}

bool ScvaStereoDelayProcessor::admits(
    const ScvaStereoDelayParameter parameter,
    const std::uint8_t rawValue) noexcept {
  switch (parameter) {
    case ScvaStereoDelayParameter::leftTime:
    case ScvaStereoDelayParameter::rightTime:
    case ScvaStereoDelayParameter::hfDamp:
    case ScvaStereoDelayParameter::level:
      return rawValue <= 127U;
    case ScvaStereoDelayParameter::feedback:
      return rawValue >= 15U && rawValue <= 113U;
    case ScvaStereoDelayParameter::feedbackMode:
    case ScvaStereoDelayParameter::phaseLeft:
    case ScvaStereoDelayParameter::phaseRight:
      return rawValue <= 1U;
    case ScvaStereoDelayParameter::balance:
      return rawValue >= 1U && rawValue <= 127U;
    case ScvaStereoDelayParameter::eqLowGain:
    case ScvaStereoDelayParameter::eqHighGain:
      return rawValue >= 52U && rawValue <= 76U;
  }
  return false;
}

bool ScvaStereoDelayProcessor::setParameter(
    const ScvaStereoDelayParameter parameter,
    const std::uint8_t rawValue) noexcept {
  if (!admits(parameter, rawValue)) return false;
  scheduled_[static_cast<std::size_t>(parameter)].active = false;
  switch (parameter) {
    case ScvaStereoDelayParameter::leftTime: parameters_.leftTime = rawValue; break;
    case ScvaStereoDelayParameter::rightTime: parameters_.rightTime = rawValue; break;
    case ScvaStereoDelayParameter::feedback: parameters_.feedback = rawValue; break;
    case ScvaStereoDelayParameter::feedbackMode: parameters_.feedbackMode = rawValue; break;
    case ScvaStereoDelayParameter::phaseLeft: parameters_.phaseLeft = rawValue; break;
    case ScvaStereoDelayParameter::phaseRight: parameters_.phaseRight = rawValue; break;
    case ScvaStereoDelayParameter::hfDamp: parameters_.hfDamp = rawValue; break;
    case ScvaStereoDelayParameter::balance: parameters_.balance = rawValue; break;
    case ScvaStereoDelayParameter::eqLowGain: parameters_.eqLowGain = rawValue; break;
    case ScvaStereoDelayParameter::eqHighGain: parameters_.eqHighGain = rawValue; break;
    case ScvaStereoDelayParameter::level: parameters_.level = rawValue; break;
  }
  return true;
}

bool ScvaStereoDelayProcessor::scheduleParameter(
    const ScvaStereoDelayParameter parameter,
    const std::uint8_t rawValue) noexcept {
  if (!admits(parameter, rawValue)) return false;
  scheduled_[static_cast<std::size_t>(parameter)] = {
    parameterApplyLatencySamples, rawValue, true,
  };
  return true;
}

void ScvaStereoDelayProcessor::cancelScheduledParameters() noexcept {
  scheduled_.fill({});
}

std::size_t ScvaStereoDelayProcessor::scheduledParameterCount() const noexcept {
  std::size_t count{};
  for (const auto& scheduled : scheduled_)
    if (scheduled.active) ++count;
  return count;
}

void ScvaStereoDelayProcessor::advanceScheduledParameters() noexcept {
  for (std::size_t index = 0; index < scheduled_.size(); ++index) {
    auto& scheduled = scheduled_[index];
    if (!scheduled.active) continue;
    if (scheduled.samplesRemaining > 0U) {
      --scheduled.samplesRemaining;
      continue;
    }
    const auto parameter = static_cast<ScvaStereoDelayParameter>(index);
    const auto rawValue = scheduled.rawValue;
    scheduled.active = false;
    (void)setParameter(parameter, rawValue);
  }
}

bool ScvaStereoDelayProcessor::serializeState(
    const std::span<std::byte> output) const noexcept {
  if (output.size() < stateSizeBytes || ringLeft_ == nullptr ||
      ringRight_ == nullptr) {
    return false;
  }
  std::size_t offset = 0U;
  writeU32(output, offset, kStateMagic);
  writeU32(output, offset, kStateVersion);
  writeU32(output, offset, static_cast<std::uint32_t>(stateCursor_));
  writeU32(output, offset, static_cast<std::uint32_t>(ringCursor_));
  const std::uint8_t raw[11] = {
      parameters_.leftTime, parameters_.rightTime, parameters_.feedback,
      parameters_.feedbackMode, parameters_.phaseLeft, parameters_.phaseRight,
      parameters_.hfDamp, parameters_.balance, parameters_.eqLowGain,
      parameters_.eqHighGain, parameters_.level,
  };
  for (const auto value : raw) output[offset++] = static_cast<std::byte>(value);
  writeZeroes(output, offset, 5U);
  for (const auto& scheduled : scheduled_) {
    writeU16(output, offset, scheduled.samplesRemaining);
    output[offset++] = static_cast<std::byte>(scheduled.rawValue);
    output[offset++] = static_cast<std::byte>(scheduled.active ? 1U : 0U);
  }
  writeZeroes(output, offset, stateHeaderBytes - offset);
  writeFloatArray(output, offset, state_.data(), stateSamples);
  writeFloatArray(output, offset, ringLeft_.get(), ringSamples);
  writeFloatArray(output, offset, ringRight_.get(), ringSamples);
  return offset == stateSizeBytes;
}

bool ScvaStereoDelayProcessor::deserializeState(
    const std::span<const std::byte> input) noexcept {
  if (input.size() < stateSizeBytes || ringLeft_ == nullptr ||
      ringRight_ == nullptr) {
    return false;
  }
  std::size_t offset = 0U;
  if (readU32(input, offset) != kStateMagic ||
      readU32(input, offset) != kStateVersion) {
    return false;
  }
  const auto candidateStateCursor = static_cast<std::size_t>(readU32(input, offset));
  const auto candidateRingCursor = static_cast<std::size_t>(readU32(input, offset));
  std::array<std::uint8_t, 11> raw{};
  for (auto& value : raw)
    value = std::to_integer<std::uint8_t>(input[offset++]);
  offset += 5U;
  std::array<ScheduledParameter, 11> candidateScheduled{};
  for (auto& scheduled : candidateScheduled) {
    scheduled.samplesRemaining = readU16(input, offset);
    scheduled.rawValue = std::to_integer<std::uint8_t>(input[offset++]);
    const auto active = std::to_integer<std::uint8_t>(input[offset++]);
    if (active > 1U) return false;
    scheduled.active = active != 0U;
  }
  offset = stateHeaderBytes;
  if (candidateStateCursor > 768U || candidateRingCursor > ringBase) return false;
  for (std::size_t index = 0U; index < raw.size(); ++index) {
    if (!admits(static_cast<ScvaStereoDelayParameter>(index), raw[index]))
      return false;
    if (candidateScheduled[index].active &&
        !admits(static_cast<ScvaStereoDelayParameter>(index),
                candidateScheduled[index].rawValue)) {
      return false;
    }
  }
  std::size_t validationOffset = offset;
  if (!finiteFloatArray(input, validationOffset, stateSamples) ||
      !finiteFloatArray(input, validationOffset, ringSamples) ||
      !finiteFloatArray(input, validationOffset, ringSamples)) {
    return false;
  }

  std::size_t copyOffset = offset;
  for (auto& value : state_) value = readFloat(input, copyOffset);
  for (std::size_t i = 0U; i < ringSamples; ++i)
    ringLeft_[i] = readFloat(input, copyOffset);
  for (std::size_t i = 0U; i < ringSamples; ++i)
    ringRight_[i] = readFloat(input, copyOffset);
  stateCursor_ = candidateStateCursor;
  ringCursor_ = candidateRingCursor;
  parameters_ = {raw[0], raw[1], raw[2], raw[3], raw[4], raw[5],
                 raw[6], raw[7], raw[8], raw[9], raw[10]};
  scheduled_ = candidateScheduled;
  return true;
}

ScvaEnhancerStereoSample ScvaStereoDelayProcessor::process(
    const ScvaEnhancerStereoSample input) noexcept {
  if (ringLeft_ == nullptr || ringRight_ == nullptr) return input;
  advanceScheduledParameters();
  return processWithLevelCoefficient(
      input, q15(gehenna_scva_delay_level[parameters_.level]));
}

ScvaEnhancerStereoSample ScvaStereoDelayProcessor::processWithLevelOverride(
    const ScvaEnhancerStereoSample input, const std::uint8_t rawLevel) noexcept {
  if (ringLeft_ == nullptr || ringRight_ == nullptr) return input;
  advanceScheduledParameters();
  return processWithLevelCoefficient(input, scva_level_coefficient(rawLevel));
}

ScvaEnhancerStereoSample ScvaStereoDelayProcessor::processWithFeedbackOverride(
    const ScvaEnhancerStereoSample input,
    const std::uint8_t rawFeedback) noexcept {
  if (ringLeft_ == nullptr || ringRight_ == nullptr) return input;
  if (rawFeedback < 15U || rawFeedback > 113U) return process(input);
  advanceScheduledParameters();
  const auto savedFeedback = parameters_.feedback;
  parameters_.feedback = rawFeedback;
  const auto output = processWithLevelCoefficient(
      input, q15(gehenna_scva_delay_level[parameters_.level]));
  parameters_.feedback = savedFeedback;
  return output;
}

ScvaEnhancerStereoSample ScvaStereoDelayProcessor::processWithLevelCoefficient(
    const ScvaEnhancerStereoSample input, const float levelCoefficient) noexcept {
  if (ringLeft_ == nullptr || ringRight_ == nullptr) return input;

  const auto leftRaw = parameters_.leftTime;
  const auto rightRaw = parameters_.rightTime;
  const auto feedbackRaw = parameters_.feedback;
  const auto mode = parameters_.feedbackMode;
  const auto phaseLeft = parameters_.phaseLeft;
  const auto phaseRight = parameters_.phaseRight;
  const auto hfRaw = parameters_.hfDamp;
  const auto balanceRaw = parameters_.balance;
  const auto lowRaw = parameters_.eqLowGain;
  const auto highRaw = parameters_.eqHighGain;
  const float c0 = levelCoefficient;
  constexpr float kNominalLevel = 0.9921875F;
  const float c1 = kNominalLevel;
  constexpr float c3 = 3.96875F;
  constexpr float c4 = 0.25F;
  const float c6 = kNominalLevel;
  const auto* modeValues = &gehenna_scva_delay_mode[static_cast<std::size_t>(mode) * 4U];
  const float c10 = q15(modeValues[0]);
  const float c11 = q15(modeValues[1]);
  const float c13 = q15(modeValues[2]);
  const float c14 = q15(modeValues[3]);
  const float c12 = kNominalLevel;
  const float c15 = kNominalLevel;
  constexpr float c16 = 1.0F;
  constexpr float c18 = 0.9980469F;
  constexpr float c19 = 1.0F;
  constexpr float c21 = 0.9980469F;
  constexpr float c24 = -0.00390625F;
  constexpr float c27 = -0.00390625F;
  constexpr float c29 = 1.0F;
  const float c44 = q15(gehenna_scva_delay_hf[static_cast<std::size_t>(hfRaw) * 2U]);
  const float c47 = q15(gehenna_scva_delay_hf[static_cast<std::size_t>(hfRaw) * 2U + 1U]);
  const float c50 = q15(gehenna_scva_delay_feedback[feedbackRaw]);
  const float c52 = q15(gehenna_scva_delay_phase_left[phaseLeft]);
  const float c57 = q15(gehenna_scva_delay_balance[
      static_cast<std::size_t>(balanceRaw) * 2U]);
  const float c58 = q15(gehenna_scva_delay_balance[
      static_cast<std::size_t>(balanceRaw) * 2U + 1U]);
  const auto lowOffset = static_cast<std::size_t>(lowRaw - 52U) * 3U;
  const auto highOffset = static_cast<std::size_t>(highRaw - 52U) * 3U;
  const float c60 = q15(gehenna_scva_delay_eq_low[lowOffset]);
  const float c62 = q15(gehenna_scva_delay_eq_low[lowOffset + 1U]);
  const float c64 = q15(gehenna_scva_delay_eq_low[lowOffset + 2U]);
  const float c66 = q15(gehenna_scva_delay_eq_high[highOffset]);
  const float c68 = q15(gehenna_scva_delay_eq_high[highOffset + 1U]);
  const float c70 = q15(gehenna_scva_delay_eq_high[highOffset + 2U]);
  const float c86 = c44;
  const float c89 = c47;
  const float c92 = c50;
  const float c94 = q15(gehenna_scva_delay_phase_right[phaseRight]);
  const float c99 = c57;
  const float c100 = c58;
  const float c102 = c60;
  const float c104 = c62;
  const float c106 = c64;
  const float c108 = c66;
  const float c110 = c68;
  const float c112 = c70;
  const float c368 = c0;
  const float c369 = kNominalLevel;
  constexpr float c371 = c3;
  constexpr float c372 = c4;
  const float c374 = kNominalLevel;

  const auto leftTap = static_cast<std::size_t>(
      gehenna_adel_scva_stereo_delay_tap(leftRaw));
  const auto rightTap = static_cast<std::size_t>(
      gehenna_adel_scva_stereo_delay_tap(rightRaw));
  const auto leftReadTap = leftTap > 0U ? leftTap - 1U : 0U;
  const auto rightReadTap = rightTap > 0U ? rightTap - 1U : 0U;

  if (stateCursor_ == 0U) {
    std::copy_n(state_.data(), 255U, state_.data() + 769U);
    state_[768U] = state_[255U];
    stateCursor_ = 768U;
  } else {
    --stateCursor_;
  }
  if (ringCursor_ == 0U) {
    std::copy_n(ringLeft_.get(), ringWindowSamples - 1U,
                ringLeft_.get() + ringBase + 1U);
    std::copy_n(ringRight_.get(), ringWindowSamples - 1U,
                ringRight_.get() + ringBase + 1U);
    ringLeft_[ringBase] = ringLeft_[ringWindowSamples - 1U];
    ringRight_[ringBase] = ringRight_[ringWindowSamples - 1U];
    ringCursor_ = ringBase;
  } else {
    --ringCursor_;
  }
  float* state = state_.data() + stateCursor_;
  float f1, f2, f4, f5, f6, f7, f8, f9, f10;
  float outLeft, outRight;

  state[0x1f8U / 4U] = input.right + input.right;
  f7 = c0;
  f4 = f7 * state[0x1e0U / 4U] + 1.0e-8F;
  f5 = c1 * state[0x1f8U / 4U] + 1.0e-8F;
  f7 = c3;
  f4 = f4 * f7 + 1.0e-8F;
  f6 = c4;
  state[0x1f8U / 4U] = f6 * f5 + 1.0e-8F;
  outRight = c6 * f4 + 1.0e-8F;

  f7 = c13; f6 = c14; f4 = c15; f5 = c16;
  f1 = state[0x28U / 4U];
  f8 = state[0x40U / 4U] * c10 + state[0x48U / 4U] * c11 +
       c12 * state[0x1fcU / 4U] + 1.0e-8F;
  f10 = c18; f2 = c19;
  f9 = f7 * state[0x48U / 4U] + f6 * state[0x40U / 4U] +
       f4 * state[0x1f8U / 4U] + 1.0e-8F;
  f7 = c21;
  f8 = f5 * state[0x20U / 4U] + f8 * kGuard + f10 * f8 + 1.0e-8F;
  ringLeft_[ringCursor_] = f8;
  f6 = state[0x20U / 4U];
  f10 = f2 * f1 + f9 * kGuard + f7 * f9 + 1.0e-8F;
  ringRight_[ringCursor_] = f10;
  f7 = c27; f1 = c29;
  state[0x1cU / 4U] = (c24 + kGuard) * f8 + f6 * f5 + 1.0e-8F;
  state[0x24U / 4U] = (f7 + kGuard) * f10 + f1 * state[0x28U / 4U] + 1.0e-8F;

  f7 = c44;
  f6 = ringLeft_[ringCursor_ + leftReadTap];
  state[0x1e8U / 4U] = f6;
  f4 = (f7 + kGuard) * state[0x30U / 4U] + f6 * kGuard + f6 * c47 + 1.0e-8F;
  f7 = state[0x188U / 4U];
  state[0x2cU / 4U] = f4;
  f6 = c50;
  state[0x1d8U / 4U] = f4 * c52 + 1.0e-8F;
  state[0x3cU / 4U] = f4 * f6 + 1.0e-8F;
  f6 = c60;
  state[0x180U / 4U] = c57 * state[0x1fcU / 4U] + c58 * state[0x1d8U / 4U] + 1.0e-8F;
  f6 = (f6 + kGuard) * state[0x184U / 4U] + state[0x180U / 4U] * kGuard +
       state[0x180U / 4U] * c62 + f7 * kGuard + f7 * c64 + 1.0e-8F;
  state[0x184U / 4U] = f6;
  f4 = c66;
  f7 = (f4 + kGuard) * f7 + f6 * kGuard + f6 * c68 +
       state[0x18cU / 4U] * kGuard + state[0x18cU / 4U] * c70 + 1.0e-8F;
  state[0x188U / 4U] = f7;
  state[0x1e4U / 4U] = f7;

  f7 = ringRight_[ringCursor_ + rightReadTap];
  f6 = c86;
  state[0x1e8U / 4U] = f7;
  f7 = (f6 + kGuard) * state[0x38U / 4U] + f7 * kGuard + f7 * c89 + 1.0e-8F;
  state[0x34U / 4U] = f7;
  f4 = f7 * c94 + 1.0e-8F;
  state[0x44U / 4U] = f7 * c92 + 1.0e-8F;
  state[0x1d8U / 4U] = f4;
  f7 = c102;
  f6 = state[0x198U / 4U];
  state[0x190U / 4U] = c99 * state[0x1f8U / 4U] + c100 * f4 + 1.0e-8F;
  f4 = c108;
  f7 = (f7 + kGuard) * state[0x194U / 4U] + state[0x190U / 4U] * kGuard +
       state[0x190U / 4U] * c104 + f6 * kGuard + f6 * c106 + 1.0e-8F;
  state[0x194U / 4U] = f7;
  f7 = (f4 + kGuard) * f6 + f7 * kGuard + f7 * c110 +
       state[0x19cU / 4U] * kGuard + state[0x19cU / 4U] * c112 + 1.0e-8F;
  state[0x198U / 4U] = f7;
  state[0x1dcU / 4U] = f7;

  state[0x1f8U / 4U] = input.left + input.left;
  f7 = c368;
  f5 = f7 * state[0x1e4U / 4U] + 1.0e-8F;
  f4 = c369 * state[0x1f8U / 4U] + 1.0e-8F;
  f5 = c371 * f5 + 1.0e-8F;
  state[0x1f8U / 4U] = c372 * f4 + 1.0e-8F;
  outLeft = c374 * f5 + 1.0e-8F;
  return {0.5F * outLeft, 0.5F * outRight};
}

} // namespace gehenna::adel::efx
