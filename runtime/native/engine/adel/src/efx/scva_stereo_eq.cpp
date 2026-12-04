#include "gehenna/adel/efx/scva_stereo_eq.h"
#include "gehenna/adel/efx/scva_level.h"
#include "gehenna/adel/efx/scva_stereo_eq_mid_tables.h"
#include "gehenna/adel/efx/scva_stereo_eq_tables.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace gehenna::adel::efx {
namespace {

constexpr float kGuard = 1.0e-5F;
constexpr float kFixedScale = 127.0F / 128.0F;
constexpr float kOutputBoost = 127.0F / 32.0F;
constexpr float kInputMix = 1.0F / 4.0F;
constexpr std::uint32_t kStateMagic = 0x31514553U; // "SEQ1"
constexpr std::uint32_t kStateVersion = 1U;

constexpr float q15(const std::int32_t value) noexcept {
  return value == GEHENNA_ADEL_SCVA_STEREO_EQ_EPSILON_Q15
    ? kGuard : static_cast<float>(value) / 32768.0F;
}

#include "generated/scva_stereo_eq_level.inc"

constexpr float levelCurve(const std::uint8_t rawValue) noexcept {
  return scva_level_coefficient(rawValue);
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

void writeZeroes(const std::span<std::byte> output, std::size_t& offset,
                 const std::size_t count) noexcept {
  for (std::size_t i = 0U; i < count; ++i) output[offset++] = std::byte{0};
}

[[nodiscard]] bool finiteFloats(const std::span<const std::byte> input,
                                std::size_t& offset,
                                const std::size_t count) noexcept {
  for (std::size_t i = 0U; i < count; ++i)
    if (!std::isfinite(readFloat(input, offset))) return false;
  return true;
}

} // namespace

ScvaStereoEqProcessor::ScvaStereoEqProcessor() noexcept {
  selectFreshDefault();
}

float& ScvaStereoEqProcessor::state(const std::size_t offset) noexcept {
  return state_[(cursor_ + offset) & 0xffU];
}

float ScvaStereoEqProcessor::state(const std::size_t offset) const noexcept {
  return state_[(cursor_ + offset) & 0xffU];
}

void ScvaStereoEqProcessor::selectFreshDefault() noexcept {
  cancelScheduledParameters();
  parameters_ = {};
  level_ = levelCurve(parameters_.level);
  updateShelfCoefficients();
  updateMidCoefficients();
  reset();
}

void ScvaStereoEqProcessor::reset() noexcept {
  state_.fill(0.0F);
  cursor_ = 0U;
}

bool ScvaStereoEqProcessor::setParameter(
    const ScvaStereoEqParameter parameter,
    const std::uint8_t rawValue) noexcept {
  switch (parameter) {
    case ScvaStereoEqParameter::level:
      if (rawValue > 127U) return false;
      parameters_.level = rawValue;
      level_ = levelCurve(rawValue);
      break;
    case ScvaStereoEqParameter::lowGain:
      if (rawValue < 52U || rawValue > 76U) return false;
      parameters_.lowGain = rawValue;
      updateShelfCoefficients();
      break;
    case ScvaStereoEqParameter::highGain:
      if (rawValue < 52U || rawValue > 76U) return false;
      parameters_.highGain = rawValue;
      updateShelfCoefficients();
      break;
    case ScvaStereoEqParameter::lowFrequency:
      if (rawValue > 1U) return false;
      parameters_.lowFrequency = rawValue;
      updateShelfCoefficients();
      break;
    case ScvaStereoEqParameter::highFrequency:
      if (rawValue > 1U) return false;
      parameters_.highFrequency = rawValue;
      updateShelfCoefficients();
      break;
    case ScvaStereoEqParameter::mid1Frequency:
      if (rawValue > 127U) return false;
      parameters_.mid1Frequency = rawValue;
      updateMidCoefficients();
      break;
    case ScvaStereoEqParameter::mid1Q:
      if (rawValue > 4U) return false;
      parameters_.mid1Q = rawValue;
      updateMidCoefficients();
      break;
    case ScvaStereoEqParameter::mid1Gain:
      if (rawValue < 52U || rawValue > 76U) return false;
      parameters_.mid1Gain = rawValue;
      updateMidCoefficients();
      break;
    case ScvaStereoEqParameter::mid2Frequency:
      if (rawValue > 127U) return false;
      parameters_.mid2Frequency = rawValue;
      updateMidCoefficients();
      break;
    case ScvaStereoEqParameter::mid2Q:
      if (rawValue > 4U) return false;
      parameters_.mid2Q = rawValue;
      updateMidCoefficients();
      break;
    case ScvaStereoEqParameter::mid2Gain:
      if (rawValue < 52U || rawValue > 76U) return false;
      parameters_.mid2Gain = rawValue;
      updateMidCoefficients();
      break;
  }
  scheduled_[static_cast<std::size_t>(parameter)].active = false;
  return true;
}

bool ScvaStereoEqProcessor::scheduleParameter(
    const ScvaStereoEqParameter parameter,
    const std::uint8_t rawValue) noexcept {
  if (parameter == ScvaStereoEqParameter::level) {
    if (rawValue > 127U) return false;
  } else if (parameter == ScvaStereoEqParameter::lowGain ||
             parameter == ScvaStereoEqParameter::highGain) {
    if (rawValue < 52U || rawValue > 76U) return false;
  } else if (parameter == ScvaStereoEqParameter::lowFrequency ||
             parameter == ScvaStereoEqParameter::highFrequency) {
    if (rawValue > 1U) return false;
  } else if (parameter == ScvaStereoEqParameter::mid1Frequency ||
             parameter == ScvaStereoEqParameter::mid2Frequency) {
    /* The native programmer consumes frequency in 8-Hz display steps. */
    if (rawValue > 127U) return false;
  } else if (parameter == ScvaStereoEqParameter::mid1Q ||
             parameter == ScvaStereoEqParameter::mid2Q) {
    if (rawValue > 4U) return false;
  } else if (parameter == ScvaStereoEqParameter::mid1Gain ||
             parameter == ScvaStereoEqParameter::mid2Gain) {
    if (rawValue < 52U || rawValue > 76U) return false;
  } else {
    return false;
  }
  scheduled_[static_cast<std::size_t>(parameter)] = {
    parameterApplyLatencySamples, rawValue, true,
  };
  return true;
}

void ScvaStereoEqProcessor::cancelScheduledParameters() noexcept {
  scheduled_.fill({});
}

std::size_t ScvaStereoEqProcessor::scheduledParameterCount() const noexcept {
  std::size_t count{};
  for (const auto& scheduled : scheduled_)
    if (scheduled.active) ++count;
  return count;
}

bool ScvaStereoEqProcessor::serializeState(
    const std::span<std::byte> output) const noexcept {
  if (output.size() < stateSizeBytes) return false;
  std::size_t offset = 0U;
  writeU32(output, offset, kStateMagic);
  writeU32(output, offset, kStateVersion);
  writeU32(output, offset, static_cast<std::uint32_t>(cursor_));
  writeU32(output, offset, 0U);
  const std::uint8_t raw[11] = {
      parameters_.level, parameters_.lowGain, parameters_.highGain,
      parameters_.lowFrequency, parameters_.highFrequency,
      parameters_.mid1Frequency, parameters_.mid1Q, parameters_.mid1Gain,
      parameters_.mid2Frequency, parameters_.mid2Q, parameters_.mid2Gain,
  };
  for (const auto value : raw) output[offset++] = static_cast<std::byte>(value);
  writeZeroes(output, offset, 5U);
  for (const auto& scheduled : scheduled_) {
    writeU32(output, offset,
             static_cast<std::uint32_t>(scheduled.samplesRemaining) |
                 (static_cast<std::uint32_t>(scheduled.rawValue) << 16U) |
                 (static_cast<std::uint32_t>(scheduled.active ? 1U : 0U)
                  << 24U));
  }
  writeZeroes(output, offset, stateHeaderBytes - offset);
  for (const auto value : state_) writeFloat(output, offset, value);
  return offset == stateSizeBytes;
}

bool ScvaStereoEqProcessor::deserializeState(
    const std::span<const std::byte> input) noexcept {
  if (input.size() < stateSizeBytes) return false;
  std::size_t offset = 0U;
  if (readU32(input, offset) != kStateMagic ||
      readU32(input, offset) != kStateVersion) return false;
  const auto candidateCursor = static_cast<std::size_t>(readU32(input, offset));
  (void)readU32(input, offset);
  std::array<std::uint8_t, 11> raw{};
  for (auto& value : raw)
    value = std::to_integer<std::uint8_t>(input[offset++]);
  offset += 5U;
  std::array<ScheduledParameter, 11> candidateScheduled{};
  for (auto& scheduled : candidateScheduled) {
    const auto packed = readU32(input, offset);
    scheduled.samplesRemaining = static_cast<std::uint16_t>(packed & 0xffffU);
    scheduled.rawValue = static_cast<std::uint8_t>((packed >> 16U) & 0xffU);
    const auto active = static_cast<std::uint8_t>((packed >> 24U) & 0xffU);
    if (active > 1U) return false;
    scheduled.active = active != 0U;
  }
  offset = stateHeaderBytes;
  const auto admits = [](const std::size_t index, const std::uint8_t value) noexcept {
    switch (index) {
      case 0U: return value <= 127U;
      case 1U: case 2U: case 7U: case 10U: return value >= 52U && value <= 76U;
      case 3U: case 4U: return value <= 1U;
      case 5U: case 8U: return value <= 127U;
      case 6U: case 9U: return value <= 4U;
      default: return false;
    }
  };
  for (std::size_t index = 0U; index < raw.size(); ++index) {
    if (!admits(index, raw[index])) return false;
    if (candidateScheduled[index].active &&
        !admits(index, candidateScheduled[index].rawValue)) return false;
  }
  if (candidateCursor > 255U) return false;
  std::size_t validationOffset = offset;
  if (!finiteFloats(input, validationOffset, state_.size())) return false;

  std::size_t copyOffset = offset;
  for (auto& value : state_) value = readFloat(input, copyOffset);
  cursor_ = candidateCursor;
  parameters_ = {raw[0], raw[1], raw[3], raw[2], raw[4], raw[5],
                 raw[6], raw[7], raw[8], raw[9], raw[10]};
  scheduled_.fill({});
  for (std::size_t index = 0U; index < raw.size(); ++index)
    (void)setParameter(static_cast<ScvaStereoEqParameter>(index), raw[index]);
  scheduled_ = candidateScheduled;
  return true;
}

void ScvaStereoEqProcessor::advanceScheduledParameter() noexcept {
  for (std::size_t index = 0; index < scheduled_.size(); ++index) {
    auto& scheduled = scheduled_[index];
    if (!scheduled.active) continue;
    if (scheduled.samplesRemaining > 0U) {
      --scheduled.samplesRemaining;
      continue;
    }
    const auto parameter = static_cast<ScvaStereoEqParameter>(index);
    const auto rawValue = scheduled.rawValue;
    scheduled.active = false;
    (void)setParameter(parameter, rawValue);
  }
}

void ScvaStereoEqProcessor::updateShelfCoefficients() noexcept {
  const auto& low = gehenna_adel_scva_stereo_eq_low_gain[
    static_cast<std::size_t>(parameters_.lowFrequency) * 25U +
    parameters_.lowGain - 52U];
  const auto& high = gehenna_adel_scva_stereo_eq_high_gain[
    static_cast<std::size_t>(parameters_.highFrequency) * 25U +
    parameters_.highGain - 52U];
  shelf_ = {
    q15(low.first_input), q15(low.first_history1), q15(low.first_history2),
    q15(high.first_input), q15(high.first_history1), q15(high.first_history2),
  };
}

void ScvaStereoEqProcessor::updateMidCoefficients() noexcept {
  const auto makeProgram = [](const std::uint8_t frequency,
                              const std::uint8_t q,
                              const std::uint8_t gain) noexcept {
    const auto& values = gehenna_adel_scva_stereo_eq_mid[
      (static_cast<std::size_t>(frequency) >> 3U) * 125U +
      static_cast<std::size_t>(q) * 25U + gain - 52U];
    return MidProgram{
      q15(values.combine_current), q15(values.combine_current),
      q15(values.delay_input), q15(32768),
      q15(values.current_history1), q15(values.current_history2),
      q15(32768), q15(values.post_current), q15(32768),
      q15(values.output_current), q15(32768), q15(32768),
    };
  };
  mid1_ = makeProgram(parameters_.mid1Frequency, parameters_.mid1Q,
                      parameters_.mid1Gain);
  mid2_ = makeProgram(parameters_.mid2Frequency, parameters_.mid2Q,
                      parameters_.mid2Gain);
}

ScvaStereoEqStereoSample ScvaStereoEqProcessor::process(
    const ScvaStereoEqStereoSample input) noexcept {
  advanceScheduledParameter();
  return processWithLevelCoefficient(input, level_);
}

ScvaStereoEqStereoSample ScvaStereoEqProcessor::processWithLevelOverride(
    const ScvaStereoEqStereoSample input, const std::uint8_t rawLevel) noexcept {
  advanceScheduledParameter();
  return processWithLevelCoefficient(input, scva_level_coefficient(rawLevel));
}

ScvaStereoEqStereoSample ScvaStereoEqProcessor::processWithLevelCoefficient(
    const ScvaStereoEqStereoSample input, const float levelCoefficient) noexcept {
  cursor_ = (cursor_ - 1U) & 0xffU;

  // Right output is read before its lane recurrence in the reference. The
  // moving history window makes this the same one-sample latency as the left.
  float rightOutput = levelCoefficient * state(120U);
  rightOutput = kOutputBoost * rightOutput;
  rightOutput = kFixedScale * rightOutput;
  rightOutput *= 0.5F;

  state(126U) = kInputMix * (kFixedScale * (input.right + input.right));

  float leftShelf1Previous = state(18U);
  float leftShelf2Previous = state(19U);
  state(16U) = kFixedScale * state(127U);
  float leftShelf1 = (shelf_.firstInput + kGuard) * state(16U);
  leftShelf1 += state(17U) * kGuard;
  leftShelf1 += state(17U) * shelf_.firstHistory1;
  leftShelf1 += leftShelf1Previous * kGuard;
  leftShelf1 += leftShelf1Previous * shelf_.firstHistory2;
  state(17U) = leftShelf1;

  float leftMid1Current = state(20U);
  float leftShelf2 = (shelf_.secondInput + kGuard) * leftShelf1;
  leftShelf2 += leftShelf1Previous * kGuard;
  leftShelf2 += leftShelf1Previous * shelf_.secondHistory1;
  leftShelf2 += leftShelf2Previous * kGuard;
  leftShelf2 += leftShelf2Previous * shelf_.secondHistory2;
  state(18U) = leftShelf2;

  state(21U) = leftMid1Current * mid1_.delayInput +
               mid1_.delayHistory * state(22U);
  const float leftMid2Current = state(24U);
  float leftMid1 = leftShelf2Previous * mid1_.combinePrevious;
  leftMid1 += mid1_.combineCurrent * leftShelf2;
  leftMid1 += (mid1_.currentHistory2 + mid1_.currentHistory1) *
              leftMid1Current;
  leftMid1 += mid1_.delayMix * state(21U);
  leftMid1 = mid1_.postCurrent * leftMid1 +
             leftMid1Current * mid1_.postPrevious;
  state(19U) = leftMid1;
  const float leftMid1Output = mid1_.outputCurrent * leftMid1 +
                               leftShelf2 * mid1_.outputPrevious;
  state(22U) = leftMid1Output;

  state(25U) = mid2_.delayHistory * state(26U) +
               leftMid2Current * mid2_.delayInput;
  float leftMid2 = (mid2_.currentHistory2 + mid2_.currentHistory1) *
                   leftMid2Current;
  leftMid2 += mid2_.combinePrevious * state(23U);
  leftMid2 += leftMid1Output * mid2_.combineCurrent;
  leftMid2 += mid2_.delayMix * state(25U);
  leftMid2 = mid2_.postCurrent * leftMid2 +
             leftMid2Current * mid2_.postPrevious;
  state(23U) = leftMid2;
  const float leftFinal = mid2_.outputCurrent * leftMid2 +
                          leftMid1Output * mid2_.outputPrevious;
  state(121U) = mid2_.outputScale * leftFinal;

  state(32U) = kFixedScale * state(126U);
  float rightShelf1Previous = state(34U);
  float rightShelf2Previous = state(35U);
  float rightShelf1 = (shelf_.firstInput + kGuard) * state(32U);
  rightShelf1 += state(33U) * kGuard;
  rightShelf1 += state(33U) * shelf_.firstHistory1;
  rightShelf1 += rightShelf1Previous * kGuard;
  rightShelf1 += rightShelf1Previous * shelf_.firstHistory2;
  state(33U) = rightShelf1;

  float rightMid1Current = state(36U);
  float rightShelf2 = (shelf_.secondInput + kGuard) * rightShelf1;
  rightShelf2 += rightShelf1Previous * kGuard;
  rightShelf2 += rightShelf1Previous * shelf_.secondHistory1;
  rightShelf2 += rightShelf2Previous * kGuard;
  rightShelf2 += rightShelf2Previous * shelf_.secondHistory2;
  state(34U) = rightShelf2;

  state(37U) = rightMid1Current * mid1_.delayInput +
               mid1_.delayHistory * state(38U);
  const float rightMid2Current = state(40U);
  float rightMid1 = rightShelf2Previous * mid1_.combinePrevious;
  rightMid1 += mid1_.combineCurrent * rightShelf2;
  rightMid1 += (mid1_.currentHistory2 + mid1_.currentHistory1) *
               rightMid1Current;
  rightMid1 += mid1_.delayMix * state(37U);
  rightMid1 = mid1_.postCurrent * rightMid1 +
              rightMid1Current * mid1_.postPrevious;
  state(35U) = rightMid1;
  const float rightMid1Output = mid1_.outputCurrent * rightMid1 +
                                rightShelf2 * mid1_.outputPrevious;
  state(38U) = rightMid1Output;

  state(41U) = mid2_.delayHistory * state(42U) +
               rightMid2Current * mid2_.delayInput;
  float rightMid2 = (mid2_.currentHistory2 + mid2_.currentHistory1) *
                    rightMid2Current;
  rightMid2 += mid2_.combinePrevious * state(39U);
  rightMid2 += rightMid1Output * mid2_.combineCurrent;
  rightMid2 += mid2_.delayMix * state(41U);
  rightMid2 = mid2_.postCurrent * rightMid2 +
              rightMid2Current * mid2_.postPrevious;
  state(39U) = rightMid2;
  const float rightFinal = mid2_.outputCurrent * rightMid2 +
                           rightMid1Output * mid2_.outputPrevious;
  state(119U) = mid2_.outputScale * rightFinal;

  float leftOutput = levelCoefficient * state(121U);
  leftOutput = kOutputBoost * leftOutput;
  state(126U) = kInputMix * (kFixedScale * (input.left + input.left));
  leftOutput = kFixedScale * leftOutput;
  leftOutput *= 0.5F;

  return {leftOutput, rightOutput};
}

} // namespace gehenna::adel::efx
