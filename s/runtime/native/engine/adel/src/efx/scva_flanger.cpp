#include "gehenna/adel/efx/scva_flanger.h"

#include "gehenna/adel/efx/scva_flanger_balance.h"
#include "gehenna/adel/efx/scva_flanger_cutoff.h"
#include "gehenna/adel/efx/scva_flanger_depth.h"
#include "gehenna/adel/efx/scva_flanger_eq_high.h"
#include "gehenna/adel/efx/scva_flanger_eq_low.h"
#include "gehenna/adel/efx/scva_flanger_feedback.h"
#include "gehenna/adel/efx/scva_flanger_level.h"
#include "gehenna/adel/efx/scva_level.h"
#include "gehenna/adel/efx/scva_flanger_phase.h"
#include "gehenna/adel/efx/scva_flanger_predelay.h"
#include "gehenna/adel/efx/scva_flanger_rate.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

namespace gehenna::adel::efx {
namespace {

constexpr float kGuard = 1.0e-5F;
constexpr float kAdd = 1.0e-8F;
constexpr std::uint32_t kStateMagic = 0x53465631U; // SFV1
constexpr std::uint32_t kStateVersion = 1U;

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
                 std::to_integer<std::uint8_t>(input[offset++]))
             << shift;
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

[[nodiscard]] float wrapPhase(float value) noexcept {
  while (!(value >= -1.0F && value < 1.0F))
    value = value >= 1.0F ? value - 2.0F : value + 2.0F;
  return value;
}

} // namespace

ScvaFlangerProcessor::ScvaFlangerProcessor(const bool chorusVariant) noexcept
    : history_(new (std::nothrow) float[ringSamples]{}),
      chorusVariant_(chorusVariant) {
  selectFreshDefault();
}

void ScvaFlangerProcessor::selectFreshDefault() noexcept {
  cancelScheduledParameters();
  parameters_ = {};
  if (chorusVariant_) {
    parameters_.preDelay = 10U;
    parameters_.rate = 8U;
    parameters_.depth = 111U;
    parameters_.feedback = 0U;
  }
  reset();
}

void ScvaFlangerProcessor::reset() noexcept {
  state_.fill(kGuard);
  stateCursor_ = stateBase;
  historyCursor_ = ringBase;
  if (history_ != nullptr) std::fill_n(history_.get(), ringSamples, kGuard);
  rebuildCoefficients();
}

bool ScvaFlangerProcessor::admits(const ScvaFlangerParameter parameter,
                                  const std::uint8_t rawValue) noexcept {
  switch (parameter) {
    case ScvaFlangerParameter::preFilter: return rawValue <= 2U;
    case ScvaFlangerParameter::cutoff:
    case ScvaFlangerParameter::preDelay:
    case ScvaFlangerParameter::rate:
    case ScvaFlangerParameter::depth:
    case ScvaFlangerParameter::level: return rawValue <= 127U;
    case ScvaFlangerParameter::feedback:
      return rawValue >= 15U && rawValue <= 113U;
    case ScvaFlangerParameter::phase: return rawValue <= 90U;
    case ScvaFlangerParameter::balance:
      return rawValue >= 1U && rawValue <= 127U;
    case ScvaFlangerParameter::lowEqGain:
    case ScvaFlangerParameter::highEqGain:
      return rawValue >= 52U && rawValue <= 76U;
  }
  return false;
}

bool ScvaFlangerProcessor::setParameter(
    const ScvaFlangerParameter parameter,
    const std::uint8_t rawValue) noexcept {
  if (!admits(parameter, rawValue)) return false;
  scheduled_[static_cast<std::size_t>(parameter)].active = false;
  switch (parameter) {
    case ScvaFlangerParameter::preFilter: parameters_.preFilter = rawValue; break;
    case ScvaFlangerParameter::cutoff: parameters_.cutoff = rawValue; break;
    case ScvaFlangerParameter::preDelay: parameters_.preDelay = rawValue; break;
    case ScvaFlangerParameter::rate: parameters_.rate = rawValue; break;
    case ScvaFlangerParameter::depth: parameters_.depth = rawValue; break;
    case ScvaFlangerParameter::feedback: parameters_.feedback = rawValue; break;
    case ScvaFlangerParameter::phase: parameters_.phase = rawValue; break;
    case ScvaFlangerParameter::balance: parameters_.balance = rawValue; break;
    case ScvaFlangerParameter::lowEqGain: parameters_.lowEqGain = rawValue; break;
    case ScvaFlangerParameter::highEqGain: parameters_.highEqGain = rawValue; break;
    case ScvaFlangerParameter::level: parameters_.level = rawValue; break;
  }
  rebuildCoefficients();
  return true;
}

bool ScvaFlangerProcessor::scheduleParameter(
    const ScvaFlangerParameter parameter,
    const std::uint8_t rawValue) noexcept {
  if (!admits(parameter, rawValue)) return false;
  const auto latency = chorusVariant_ ? chorusParameterApplyLatencySamples
                                      : flangerParameterApplyLatencySamples;
  scheduled_[static_cast<std::size_t>(parameter)] = {
      latency, rawValue, true};
  return true;
}

void ScvaFlangerProcessor::cancelScheduledParameters() noexcept {
  scheduled_.fill({});
}

std::size_t ScvaFlangerProcessor::scheduledParameterCount() const noexcept {
  std::size_t count{};
  for (const auto& scheduled : scheduled_)
    if (scheduled.active) ++count;
  return count;
}

void ScvaFlangerProcessor::advanceScheduledParameters() noexcept {
  for (std::size_t index = 0U; index < scheduled_.size(); ++index) {
    auto& scheduled = scheduled_[index];
    if (!scheduled.active) continue;
    if (scheduled.samplesRemaining > 0U) {
      --scheduled.samplesRemaining;
      continue;
    }
    const auto parameter = static_cast<ScvaFlangerParameter>(index);
    const auto rawValue = scheduled.rawValue;
    scheduled.active = false;
    (void)setParameter(parameter, rawValue);
  }
}

void ScvaFlangerProcessor::rebuildCoefficients() noexcept {
  coefficients_.fill(kGuard);
  const auto cutoff = gehenna_scva_flanger_cutoff_coefficients_for(
      parameters_.preFilter, parameters_.cutoff);
  const auto low = gehenna_scva_flanger_eq_low_coefficients_for(
      parameters_.lowEqGain);
  const auto high = gehenna_scva_flanger_eq_high_coefficients_for(
      parameters_.highEqGain);
  float balancePrimary =
      gehenna_scva_flanger_balance_primary_coefficient(parameters_.balance);
  float balanceSecondary =
      gehenna_scva_flanger_balance_secondary_effective_coefficient(
          parameters_.balance, parameters_.feedback, parameters_.preDelay,
          parameters_.depth, parameters_.phase);
  if (chorusVariant_) {
    /* Chorus keeps the same lane orientation but does not expose the
     * Flanger feedback interaction on its secondary lane. */
    balanceSecondary = gehenna_scva_flanger_balance_secondary_coefficient(
        parameters_.balance);
  }
  const float predelay = gehenna_scva_flanger_predelay_base_coefficient(
      parameters_.preDelay);
  const float predelayOffset =
      gehenna_scva_flanger_predelay_offset_coefficient(parameters_.preDelay);
  const float depth =
      gehenna_scva_flanger_depth_coefficient(parameters_.depth);
  /* Chorus has no Feedback slot.  Passing raw zero through the Flanger
   * programmer clamps it to the negative minimum, which is a real feedback
   * path rather than the Chorus guard state observed in SCCore. */
  const float feedback = chorusVariant_
      ? kGuard
      : gehenna_scva_flanger_feedback_coefficient(parameters_.feedback);

  coefficients_[0x00] = gehenna_scva_flanger_level_coefficient(parameters_.level);
  coefficients_[0x01] = 127.0F / 128.0F;
  coefficients_[0x03] = 127.0F / 32.0F;
  coefficients_[0x04] = 0.25F;
  coefficients_[0x06] = 127.0F / 128.0F;
  coefficients_[0x0A] = feedback;
  coefficients_[0x0B] = 127.0F / 128.0F;
  coefficients_[0x0D] = 1.0F;
  coefficients_[0x0F] = 0.9980469F;
  coefficients_[0x11] = 1.0F;
  coefficients_[0x13] = -0.00390625F;
  coefficients_[0x17] = feedback;
  coefficients_[0x18] = 127.0F / 128.0F;
  coefficients_[0x1A] = 1.0F;
  coefficients_[0x1C] = 0.9980469F;
  coefficients_[0x1E] = 1.0F;
  coefficients_[0x20] = -0.00390625F;
  coefficients_[0x24] = cutoff.first;
  coefficients_[0x25] = cutoff.second;
  coefficients_[0x26] = cutoff.pole;
  coefficients_[0x29] = 127.0F / 128.0F;
  coefficients_[0x2D] = cutoff.first;
  coefficients_[0x2E] = cutoff.second;
  coefficients_[0x2F] = cutoff.pole;
  coefficients_[0x32] = 127.0F / 128.0F;
  coefficients_[0x36] = 1.0F;
  coefficients_[0x38] = gehenna_scva_flanger_rate_coefficient(parameters_.rate);
  coefficients_[0x3B] = -1.0F;
  /* Chorus uses the complementary wrapper polarity at both pre-delay
   * branches.  The algorithm body is a structural twin, but the captured
   * Chorus coefficient dump swaps these two cells relative to Flanger. */
  coefficients_[0x42] = chorusVariant_ ? 1.0F : kGuard;
  coefficients_[0x43] = chorusVariant_ ? kGuard : 1.0F;
  coefficients_[0x45] = predelay;
  coefficients_[0x47] = depth;
  coefficients_[0x4A] = predelay;
  coefficients_[0x60] = 1.0F;
  coefficients_[0x64] = 1.0F;
  coefficients_[0x66] = balancePrimary;
  coefficients_[0x67] = balanceSecondary;
  coefficients_[0x69] = low.first;
  coefficients_[0x6B] = low.middle;
  coefficients_[0x6D] = low.third;
  coefficients_[0x6F] = high.first;
  coefficients_[0x71] = high.middle;
  coefficients_[0x73] = high.third;
  coefficients_[0x78] = 1.0F;
  coefficients_[0x7A] = gehenna_scva_flanger_phase_coefficient(parameters_.phase);
  coefficients_[0x7D] = -1.0F;
  coefficients_[0x84] = chorusVariant_ ? 1.0F : kGuard;
  coefficients_[0x85] = chorusVariant_ ? kGuard : 1.0F;
  coefficients_[0x87] = predelayOffset;
  coefficients_[0x89] = depth;
  coefficients_[0x8C] = predelayOffset;
  coefficients_[0xA3] = 1.0F;
  coefficients_[0xA7] = 1.0F;
  coefficients_[0xA9] = balancePrimary;
  coefficients_[0xAA] = balanceSecondary;
  coefficients_[0xAC] = low.first;
  coefficients_[0xAE] = low.middle;
  coefficients_[0xB0] = low.third;
  coefficients_[0xB2] = high.first;
  coefficients_[0xB4] = high.middle;
  coefficients_[0xB6] = high.third;
  coefficients_[0x170] = coefficients_[0x00];
  coefficients_[0x171] = coefficients_[0x01];
  coefficients_[0x173] = coefficients_[0x03];
  coefficients_[0x174] = coefficients_[0x04];
  coefficients_[0x176] = coefficients_[0x06];
}

float ScvaFlangerProcessor::historyRead(const float phase,
                                        const float gain) noexcept {
  float bounded = phase;
  if (bounded < 0.0F) bounded = 0.0F;
  std::int32_t fixed;
  if (bounded >= 16.0F)
    fixed = 0x7fffffff;
  else
    fixed = static_cast<std::int32_t>(bounded * 134217730.0F);
  const std::uint32_t packed = (static_cast<std::uint32_t>(fixed >> 4) &
                                0x0fffffffU);
  const std::size_t index = (packed >> 10U) & 0x3ffffU;
  const float fraction = static_cast<float>(packed & 0x3ffU) *
                         0.0009765625F;
  const float first = history_[(historyCursor_ + index) % ringSamples];
  const float second = history_[(historyCursor_ + index + 1U) % ringSamples];
  state_[(stateCursor_ + 0x1ecU / 4U) % stateSamples] = second;
  state_[(stateCursor_ + 0x1e8U / 4U) % stateSamples] = first;
  return (first * gain + fraction * second - first * fraction) + kAdd;
}

bool ScvaFlangerProcessor::serializeState(
    const std::span<std::byte> output) const noexcept {
  if (output.size() < stateSizeBytes || history_ == nullptr) return false;
  std::size_t offset = 0U;
  writeU32(output, offset, kStateMagic);
  writeU32(output, offset, kStateVersion);
  writeU32(output, offset, static_cast<std::uint32_t>(stateCursor_));
  writeU32(output, offset, static_cast<std::uint32_t>(historyCursor_));
  const std::uint8_t raw[11] = {
      parameters_.preFilter, parameters_.cutoff, parameters_.preDelay,
      parameters_.rate, parameters_.depth, parameters_.feedback,
      parameters_.phase, parameters_.balance, parameters_.lowEqGain,
      parameters_.highEqGain, parameters_.level};
  for (const auto value : raw) output[offset++] = static_cast<std::byte>(value);
  writeZeroes(output, offset, 5U);
  for (const auto& scheduled : scheduled_) {
    writeU16(output, offset, scheduled.samplesRemaining);
    output[offset++] = static_cast<std::byte>(scheduled.rawValue);
    output[offset++] = static_cast<std::byte>(scheduled.active ? 1U : 0U);
  }
  writeZeroes(output, offset, stateHeaderBytes - offset);
  for (const auto value : state_) writeFloat(output, offset, value);
  for (std::size_t index = 0U; index < ringSamples; ++index)
    writeFloat(output, offset, history_[index]);
  return offset == stateSizeBytes;
}

bool ScvaFlangerProcessor::deserializeState(
    const std::span<const std::byte> input) noexcept {
  if (input.size() < stateSizeBytes || history_ == nullptr) return false;
  std::size_t offset = 0U;
  if (readU32(input, offset) != kStateMagic ||
      readU32(input, offset) != kStateVersion)
    return false;
  const auto candidateStateCursor = static_cast<std::size_t>(readU32(input, offset));
  const auto candidateHistoryCursor = static_cast<std::size_t>(readU32(input, offset));
  if (candidateStateCursor >= stateSamples || candidateHistoryCursor > ringBase)
    return false;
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
  for (std::size_t index = 0U; index < raw.size(); ++index) {
    /* Chorus intentionally has no Feedback control.  Keep the absent slot
     * inert even when importing a snapshot produced outside this facade:
     * accepting an active scheduled write here would later feed the
     * Flanger-only slot back through setParameter(), corrupting the raw
     * state contract despite the renderer forcing feedback to zero. */
    if (chorusVariant_ && index == 5U) {
      if (raw[index] != 0U || candidateScheduled[index].active) return false;
      continue;
    }
    if (!admits(static_cast<ScvaFlangerParameter>(index), raw[index]))
      return false;
    if (candidateScheduled[index].active &&
        !admits(static_cast<ScvaFlangerParameter>(index),
                candidateScheduled[index].rawValue))
      return false;
  }
  std::size_t validationOffset = offset;
  for (std::size_t index = 0U; index < stateSamples + ringSamples; ++index) {
    if (!std::isfinite(readFloat(input, validationOffset))) return false;
  }
  std::size_t copyOffset = offset;
  for (auto& value : state_) value = readFloat(input, copyOffset);
  for (std::size_t index = 0U; index < ringSamples; ++index)
    history_[index] = readFloat(input, copyOffset);
  stateCursor_ = candidateStateCursor;
  historyCursor_ = candidateHistoryCursor;
  parameters_ = {raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6],
                 raw[7], raw[8], raw[9], raw[10]};
  if (chorusVariant_) parameters_.feedback = 0U;
  scheduled_ = candidateScheduled;
  rebuildCoefficients();
  return true;
}

ScvaEnhancerStereoSample ScvaFlangerProcessor::process(
    const ScvaEnhancerStereoSample input) noexcept {
  if (history_ == nullptr) return input;
  advanceScheduledParameters();
  return processWithLevelCoefficient(input, -1.0F);
}

ScvaEnhancerStereoSample ScvaFlangerProcessor::processWithRateOverride(
    const ScvaEnhancerStereoSample input, const std::uint8_t rawRate) noexcept {
  if (history_ == nullptr) return input;
  advanceScheduledParameters();
  const float savedRate = coefficients_[0x38U];
  coefficients_[0x38U] = gehenna_scva_flanger_rate_coefficient(rawRate);
  const auto output = processWithLevelCoefficient(input, -1.0F);
  coefficients_[0x38U] = savedRate;
  return output;
}

ScvaEnhancerStereoSample ScvaFlangerProcessor::processWithLevelOverride(
    const ScvaEnhancerStereoSample input, const std::uint8_t rawLevel) noexcept {
  if (history_ == nullptr) return input;
  advanceScheduledParameters();
  return processWithLevelCoefficient(input, scva_level_coefficient(rawLevel));
}

ScvaEnhancerStereoSample ScvaFlangerProcessor::processWithLevelCoefficient(
    const ScvaEnhancerStereoSample input, const float levelCoefficient) noexcept {
  if (history_ == nullptr) return input;
  /* SCCore advances through the complete state arena.  The active window
   * starts at stateBase, but the cursor does not jump back there at zero;
   * frame 768 therefore enters the upper arena before the next cycle. */
  stateCursor_ = (stateCursor_ + stateSamples - 1U) % stateSamples;
  historyCursor_ = historyCursor_ == 0U ? ringBase : historyCursor_ - 1U;
  const auto& c = coefficients_;
  auto get = [this](const std::size_t offset) noexcept -> float& {
    return state_[(stateCursor_ + offset / 4U) % stateSamples];
  };
  const float outputLevel = levelCoefficient >= 0.0F ? levelCoefficient :
      c[0x00];
  auto set = [&get](const std::size_t offset, const float value) noexcept {
    get(offset) = value;
  };

  set(0x1f8U, input.right + input.right);
  float f6 = outputLevel * get(0x1e0U) + kAdd;
  float f8 = c[0x01] * get(0x1f8U) + kAdd;
  set(0x1d4U, f6);
  f6 = c[0x03] * f6 + kAdd;
  set(0x1d4U, f6);
  set(0x1f8U, c[0x04] * f8 + kAdd);
  const float outputRight = c[0x06] * f6 + kAdd;

  f6 = get(0x40U) * c[0x0A] + c[0x0B] * get(0x1FCU) + kAdd;
  set(0x1d4U, f6);
  const float f7Initial = c[0x11];
  f6 = (c[0x0FU] + kGuard) * f6 + c[0x0DU] * get(0x20U) + kAdd;
  set(0x80U, f6);
  set(0x1CU, (c[0x13] + kGuard) * f6 + f7Initial * get(0x20U) + kAdd);
  f8 = get(0x48U) * c[0x17] + c[0x18] * get(0x1F8U) + kAdd;
  set(0x1d4U, f8);
  set(0x8CU, (c[0x1C] + kGuard) * f8 + c[0x1A] * get(0x28U) + kAdd);
  set(0x24U, (c[0x20] + kGuard) * get(0x8CU) + c[0x1E] * get(0x28U) + kAdd);
  float f9 = f6 * c[0x24] + c[0x25] * get(0x84U) +
             get(0x88U) * c[0x26] + kAdd;
  set(0x84U, f9);
  history_[(historyCursor_ + 0U) % ringSamples] = c[0x29] * f9 + kAdd;
  f9 = c[0x2E] * get(0x90U) + c[0x2D] * get(0x8CU) +
       c[0x2F] * get(0x94U) + kAdd;
  set(0x90U, f9);
  history_[(historyCursor_ + 0x4000U) % ringSamples] = c[0x32] * f9 + kAdd;

  f9 = c[0x36] * get(0x58U) + 1.48828e-8F + c[0x38] * 0.00048828F;
  f9 = wrapPhase(f9);
  set(0x54U, f9);
  float magnitude = std::fabs(c[0x3B] * get(0x54U)) + kAdd;
  set(0x1D8U, (magnitude + kGuard) * magnitude + kAdd);
  f9 = c[0x43] * get(0x1D8U) + c[0x42] * magnitude + kAdd;
  f9 = (c[0x45] + c[0x4A]) * 0.5F + (c[0x47] + kGuard) * f9 + 1.001e-5F;
  f9 = wrapPhase(f9);
  f6 = historyRead(f9, c[0x60]);
  set(0x3CU, c[0x64] * f6 + kAdd);
  const float oldFirst = get(0x188U);
  set(0x180U, c[0x67] * get(0x3CU) + c[0x66] * get(0x1FCU) + kAdd);
  f9 = (c[0x6B] + kGuard) * get(0x180U) +
       (c[0x69] + kGuard) * get(0x184U) + oldFirst * kGuard +
       oldFirst * c[0x6D] + kAdd;
  set(0x184U, f9);
  f9 = c[0x6F] * oldFirst + oldFirst * kGuard +
       (c[0x71] + kGuard) * f9 + (c[0x73] + kGuard) * get(0x18CU) + kAdd;
  set(0x188U, f9);
  set(0x1E4U, f9);

  f9 = c[0x78] * get(0x54U) + 5.01e-6F + c[0x7A] * 0.5F;
  f9 = wrapPhase(f9);
  magnitude = std::fabs(c[0x7D] * f9) + kAdd;
  set(0x1D8U, (magnitude + kGuard) * magnitude + kAdd);
  f9 = c[0x85] * get(0x1D8U) + magnitude * c[0x84] + kAdd;
  f9 = (c[0x87] + c[0x8C]) * 0.5F + (c[0x89] + kGuard) * f9 + 1.001e-5F;
  f9 = wrapPhase(f9);
  f6 = historyRead(f9, c[0xA3]);
  set(0x44U, c[0xA7] * f6 + kAdd);
  const float oldSecond = get(0x198U);
  set(0x190U, c[0xAA] * get(0x44U) + c[0xA9] * get(0x1F8U) + kAdd);
  f6 = (c[0xAE] + kGuard) * get(0x190U) +
       (c[0xAC] + kGuard) * get(0x194U) + oldSecond * kGuard +
       oldSecond * c[0xB0] + kAdd;
  set(0x194U, f6);
  f9 = (c[0xB4] + kGuard) * f6 + oldSecond * c[0xB2] +
       oldSecond * kGuard + (c[0xB6] + kGuard) * get(0x19CU) + kAdd;
  set(0x198U, f9);
  set(0x1DCU, f9);

  set(0x1F8U, input.left + input.left);
  f8 = outputLevel * get(0x1E4U) + kAdd;
  f6 = c[0x171] * get(0x1F8U) + kAdd;
  f8 = f8 * c[0x173] + kAdd;
  set(0x1F8U, c[0x174] * f6 + kAdd);
  const float outputLeft = c[0x176] * f8 + kAdd;
  return {outputLeft * 0.5F, outputRight * 0.5F};
}

} // namespace gehenna::adel::efx
