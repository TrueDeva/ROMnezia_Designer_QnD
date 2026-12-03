#include "gehenna/adel/efx/scva_enhancer.h"
#include "gehenna/adel/efx/scva_level.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>

namespace gehenna::adel::efx {
namespace {

// Exact binary fractions recovered for the fresh type-selection default.
constexpr float kFixedScale = 127.0F / 128.0F;
constexpr float kBoost = 127.0F / 32.0F;
constexpr float kInputMix = 1.0F / 4.0F;
constexpr float kFrontFeed = 511.0F / 512.0F;
constexpr float kFrontFeedback = -1.0F / 256.0F;
constexpr float kBandFeed = 73.0F / 128.0F;
constexpr float kBandFeedback = -73.0F / 128.0F;
constexpr float kBandHistory = 18.0F / 128.0F;
constexpr float kEnhancerGain = -4.0F;
constexpr float kEnhancerMix = 1.0F / 8.0F;
constexpr float kPostHistory = 6.0F / 128.0F;
constexpr float kPostFeed = 67.0F / 128.0F;
constexpr float kPostFeedback = -67.0F / 128.0F;
constexpr float kGuard = 1.0e-5F;
constexpr std::uint32_t kStateMagic = 0x31484E45U; // "ENH1"
constexpr std::uint32_t kStateVersion = 1U;

#include "generated/scva_enhancer_coefficients.inc"

constexpr float levelCurve(const std::uint8_t rawValue) noexcept {
  return scva_level_coefficient(rawValue);
}

constexpr float fromQ15(const std::int32_t value) noexcept {
  return static_cast<float>(value) / 32768.0F;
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

ScvaEnhancerProcessor::ScvaEnhancerProcessor() noexcept {
  selectFreshDefault();
}

void ScvaEnhancerProcessor::MonoLane::reset() noexcept {
  pendingInput_ = 0.0F;
  filterDelays_.fill(0.0F);
  shelfDelays_.fill(0.0F);
}

float ScvaEnhancerProcessor::MonoLane::processFilter(
    const float input, const Coefficients& coefficients) noexcept {
  const float injected = kFixedScale * input;

  float front = filterDelays_[0];
  front += injected * kGuard;
  front += injected * kFrontFeed;

  float nextFrontDelay = front * kGuard;
  nextFrontDelay += filterDelays_[0];
  nextFrontDelay += front * kFrontFeedback;

  float band = filterDelays_[1] * kBandFeedback;
  band += front * kBandFeed;
  band += filterDelays_[2] * kBandHistory;

  float enhanced = coefficients.sensitivity * band;
  enhanced = kEnhancerGain * enhanced;
  enhanced = kEnhancerGain * enhanced;
  const float nextEnhancedDelay = kEnhancerMix * enhanced;

  float post = kPostHistory * filterDelays_[4];
  post += kPostFeedback * filterDelays_[3];
  post += kPostFeed * nextEnhancedDelay;

  float shelfInput = coefficients.mix * post;
  shelfInput += front;

  float lowShelf = (coefficients.lowA + kGuard) * shelfDelays_[0];
  lowShelf += shelfInput * kGuard;
  lowShelf += shelfInput * coefficients.lowB;
  lowShelf += shelfDelays_[1] * kGuard;
  lowShelf += shelfDelays_[1] * coefficients.lowC;

  float highShelf = (coefficients.highA + kGuard) * shelfDelays_[1];
  highShelf += lowShelf * kGuard;
  highShelf += lowShelf * coefficients.highB;
  highShelf += shelfDelays_[2] * kGuard;
  highShelf += shelfDelays_[2] * coefficients.highC;

  filterDelays_[0] = nextFrontDelay;
  filterDelays_[1] = front;
  filterDelays_[2] = band;
  filterDelays_[3] = nextEnhancedDelay;
  filterDelays_[4] = post;
  shelfDelays_[0] = shelfInput;
  shelfDelays_[1] = lowShelf;
  shelfDelays_[2] = highShelf;
  return highShelf;
}

float ScvaEnhancerProcessor::MonoLane::process(
    const float input, const Coefficients& coefficients) noexcept {
  const float filtered = processFilter(pendingInput_, coefficients);
  pendingInput_ = kInputMix * (kFixedScale * (input + input));

  float output = coefficients.level * filtered;
  output = kBoost * output;
  output = kFixedScale * output;
  return 0.5F * output;
}

void ScvaEnhancerProcessor::selectFreshDefault() noexcept {
  cancelScheduledParameters();
  parameters_ = {};
  coefficients_.sensitivity = 2.0F;
  coefficients_.mix = levelCurve(parameters_.mix);
  const auto& low = kLowShelfQ15[parameters_.lowEqGain - 52U];
  coefficients_.lowA = fromQ15(low[0]);
  coefficients_.lowB = fromQ15(low[1]);
  coefficients_.lowC = fromQ15(low[2]);
  coefficients_.highA = kGuard;
  coefficients_.highB = 1.0F;
  coefficients_.highC = kGuard;
  coefficients_.level = levelCurve(parameters_.level);
  reset();
}

void ScvaEnhancerProcessor::reset() noexcept {
  left_.reset();
  right_.reset();
}

bool ScvaEnhancerProcessor::setParameter(
    const ScvaEnhancerParameter parameter,
    const std::uint8_t rawValue) noexcept {
  if (!admits(parameter, rawValue)) return false;
  scheduled_[static_cast<std::size_t>(parameter)].active = false;
  switch (parameter) {
    case ScvaEnhancerParameter::sensitivity:
      parameters_.sensitivity = rawValue;
      coefficients_.sensitivity =
        static_cast<float>(rawValue == 0U ? 1U : rawValue) / 32.0F;
      return true;
    case ScvaEnhancerParameter::mix:
      parameters_.mix = rawValue;
      coefficients_.mix = levelCurve(rawValue);
      return true;
    case ScvaEnhancerParameter::lowEqGain: {
      parameters_.lowEqGain = rawValue;
      const auto& values = kLowShelfQ15[rawValue - 52U];
      coefficients_.lowA = fromQ15(values[0]);
      coefficients_.lowB = fromQ15(values[1]);
      coefficients_.lowC = fromQ15(values[2]);
      return true;
    }
    case ScvaEnhancerParameter::highEqGain: {
      parameters_.highEqGain = rawValue;
      const auto& values = kHighShelfQ15[rawValue - 52U];
      coefficients_.highA = fromQ15(values[0]);
      coefficients_.highB = fromQ15(values[1]);
      coefficients_.highC = fromQ15(values[2]);
      return true;
    }
    case ScvaEnhancerParameter::level:
      parameters_.level = rawValue;
      coefficients_.level = levelCurve(rawValue);
      return true;
  }
  return false;
}

bool ScvaEnhancerProcessor::admits(
    const ScvaEnhancerParameter parameter,
    const std::uint8_t rawValue) noexcept {
  switch (parameter) {
    case ScvaEnhancerParameter::sensitivity:
    case ScvaEnhancerParameter::mix:
    case ScvaEnhancerParameter::level:
      return rawValue <= 127U;
    case ScvaEnhancerParameter::lowEqGain:
    case ScvaEnhancerParameter::highEqGain:
      return rawValue >= 52U && rawValue <= 76U;
  }
  return false;
}

bool ScvaEnhancerProcessor::scheduleParameter(
    const ScvaEnhancerParameter parameter,
    const std::uint8_t rawValue) noexcept {
  if (!admits(parameter, rawValue)) return false;
  scheduled_[static_cast<std::size_t>(parameter)] = {
    parameterApplyLatencySamples, rawValue, true,
  };
  return true;
}

void ScvaEnhancerProcessor::cancelScheduledParameters() noexcept {
  scheduled_.fill({});
}

std::size_t ScvaEnhancerProcessor::scheduledParameterCount() const noexcept {
  std::size_t count{};
  for (const auto& scheduled : scheduled_) {
    if (scheduled.active) ++count;
  }
  return count;
}

bool ScvaEnhancerProcessor::serializeState(
    const std::span<std::byte> output) const noexcept {
  if (output.size() < stateSizeBytes) return false;
  std::size_t offset = 0U;
  writeU32(output, offset, kStateMagic);
  writeU32(output, offset, kStateVersion);
  const std::uint8_t raw[5] = {parameters_.sensitivity, parameters_.mix,
                               parameters_.lowEqGain, parameters_.highEqGain,
                               parameters_.level};
  for (const auto value : raw) output[offset++] = static_cast<std::byte>(value);
  writeZeroes(output, offset, 3U);
  for (const auto& scheduled : scheduled_) {
    writeU32(output, offset,
             static_cast<std::uint32_t>(scheduled.samplesRemaining) |
                 (static_cast<std::uint32_t>(scheduled.rawValue) << 16U) |
                 (static_cast<std::uint32_t>(scheduled.active ? 1U : 0U)
                  << 24U));
  }
  writeZeroes(output, offset, stateHeaderBytes - offset);
  const auto writeLane = [&](const MonoLane& lane) noexcept {
    writeFloat(output, offset, lane.pendingInput_);
    for (const auto value : lane.filterDelays_) writeFloat(output, offset, value);
    for (const auto value : lane.shelfDelays_) writeFloat(output, offset, value);
  };
  writeLane(left_);
  writeLane(right_);
  const float coefficients[9] = {
      coefficients_.sensitivity, coefficients_.mix, coefficients_.lowA,
      coefficients_.lowB, coefficients_.lowC, coefficients_.highA,
      coefficients_.highB, coefficients_.highC, coefficients_.level};
  for (const auto value : coefficients) writeFloat(output, offset, value);
  return offset == stateSizeBytes;
}

bool ScvaEnhancerProcessor::deserializeState(
    const std::span<const std::byte> input) noexcept {
  if (input.size() < stateSizeBytes) return false;
  std::size_t offset = 0U;
  if (readU32(input, offset) != kStateMagic ||
      readU32(input, offset) != kStateVersion) return false;
  std::array<std::uint8_t, 5> raw{};
  for (auto& value : raw)
    value = std::to_integer<std::uint8_t>(input[offset++]);
  offset += 3U;
  std::array<ScheduledParameter, 5> candidateScheduled{};
  for (auto& scheduled : candidateScheduled) {
    const auto packed = readU32(input, offset);
    scheduled.samplesRemaining = static_cast<std::uint16_t>(packed & 0xffffU);
    scheduled.rawValue = static_cast<std::uint8_t>((packed >> 16U) & 0xffU);
    const auto active = static_cast<std::uint8_t>((packed >> 24U) & 0xffU);
    if (active > 1U) return false;
    scheduled.active = active != 0U;
  }
  offset = stateHeaderBytes;
  for (std::size_t index = 0U; index < raw.size(); ++index) {
    const auto parameter = static_cast<ScvaEnhancerParameter>(index);
    if (!admits(parameter, raw[index])) return false;
    if (candidateScheduled[index].active &&
        !admits(parameter, candidateScheduled[index].rawValue)) return false;
  }
  std::size_t validationOffset = offset;
  if (!finiteFloats(input, validationOffset, 27U)) return false;

  std::size_t copyOffset = offset;
  const auto readLane = [&](MonoLane& lane) noexcept {
    lane.pendingInput_ = readFloat(input, copyOffset);
    for (auto& value : lane.filterDelays_) value = readFloat(input, copyOffset);
    for (auto& value : lane.shelfDelays_) value = readFloat(input, copyOffset);
  };
  readLane(left_);
  readLane(right_);
  Coefficients candidateCoefficients{};
  float* coefficientValues = &candidateCoefficients.sensitivity;
  for (std::size_t index = 0U; index < 9U; ++index)
    coefficientValues[index] = readFloat(input, copyOffset);
  parameters_ = {raw[0], raw[1], raw[2], raw[3], raw[4]};
  coefficients_ = candidateCoefficients;
  scheduled_ = candidateScheduled;
  return true;
}

void ScvaEnhancerProcessor::advanceScheduledParameters() noexcept {
  for (std::size_t index = 0; index < scheduled_.size(); ++index) {
    auto& scheduled = scheduled_[index];
    if (!scheduled.active) continue;
    if (scheduled.samplesRemaining > 0U) {
      --scheduled.samplesRemaining;
      continue;
    }
    const auto parameter = static_cast<ScvaEnhancerParameter>(index);
    const auto rawValue = scheduled.rawValue;
    scheduled.active = false;
    (void)setParameter(parameter, rawValue);
  }
}

ScvaEnhancerStereoSample ScvaEnhancerProcessor::process(
    const ScvaEnhancerStereoSample input) noexcept {
  advanceScheduledParameters();
  return processWithCoefficients(input, coefficients_);
}

ScvaEnhancerStereoSample ScvaEnhancerProcessor::processWithLevelOverride(
    const ScvaEnhancerStereoSample input, const std::uint8_t rawLevel) noexcept {
  advanceScheduledParameters();
  auto coefficients = coefficients_;
  coefficients.level = scva_level_coefficient(rawLevel);
  return processWithCoefficients(input, coefficients);
}

ScvaEnhancerStereoSample ScvaEnhancerProcessor::processWithSensitivityOverride(
    const ScvaEnhancerStereoSample input,
    const std::uint8_t rawSensitivity) noexcept {
  advanceScheduledParameters();
  auto coefficients = coefficients_;
  coefficients.sensitivity =
      static_cast<float>(rawSensitivity == 0U ? 1U : rawSensitivity) / 32.0F;
  return processWithCoefficients(input, coefficients);
}

ScvaEnhancerStereoSample ScvaEnhancerProcessor::processWithCoefficients(
    const ScvaEnhancerStereoSample input,
    const Coefficients& coefficients) noexcept {
  return {
    left_.process(input.left, coefficients),
    right_.process(input.right, coefficients),
  };
}

} // namespace gehenna::adel::efx
