#include "gehenna/adel/efx/scva_spectrum.h"
#include "gehenna/adel/efx/scva_level.h"
#include "gehenna/adel/efx/scva_spectrum_tables.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace gehenna::adel::efx {
namespace {

constexpr float kGuard = 1.0e-8F;
constexpr std::uint32_t kStateMagic = 0x31535053U; // "SPS1"
constexpr std::uint32_t kStateVersion = 1U;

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

[[nodiscard]] bool validParameter(const std::size_t index,
                                  const std::uint8_t value) noexcept {
  if (index < 8U) return value >= 52U && value <= 76U;
  if (index == 8U) return value < 5U;
  if (index == 9U) return value >= 1U && value <= 127U;
  return index == 10U && value <= 127U;
}

} // namespace

ScvaSpectrumProcessor::ScvaSpectrumProcessor() noexcept {
  selectFreshDefault();
}

float& ScvaSpectrumProcessor::state(const std::size_t offset) noexcept {
  return state_[(cursor_ + (offset / sizeof(float))) & 0xffU];
}

float ScvaSpectrumProcessor::state(const std::size_t offset) const noexcept {
  return state_[(cursor_ + (offset / sizeof(float))) & 0xffU];
}

void ScvaSpectrumProcessor::selectFreshDefault() noexcept {
  cancelScheduledParameters();
  parameters_ = {};
  updateCoefficients();
  reset();
}

void ScvaSpectrumProcessor::reset() noexcept {
  // SCCore primes its moving window with the anti-denormal floor on a fresh
  // type selection. Keeping the same seed avoids a reset-dependent tail
  // mismatch while preserving the public zero-input contract.
  state_.fill(1.0e-5F);
  cursor_ = 0U;
}

bool ScvaSpectrumProcessor::setParameter(
    const ScvaSpectrumParameter parameter,
    const std::uint8_t rawValue) noexcept {
  const auto index = static_cast<std::size_t>(parameter);
  if (index >= parameters_.bandGain.size() + 3U ||
      !validParameter(index, rawValue)) return false;
  if (index < 8U) parameters_.bandGain[index] = rawValue;
  else if (index == 8U) parameters_.width = rawValue;
  else if (index == 9U) parameters_.pan = rawValue;
  else parameters_.level = rawValue;
  scheduled_[index].active = false;
  updateCoefficients();
  return true;
}

bool ScvaSpectrumProcessor::scheduleParameter(
    const ScvaSpectrumParameter parameter,
    const std::uint8_t rawValue) noexcept {
  const auto index = static_cast<std::size_t>(parameter);
  if (index >= parameters_.bandGain.size() + 3U ||
      !validParameter(index, rawValue)) return false;
  scheduled_[index] = {parameterApplyLatencySamples, rawValue, true};
  return true;
}

void ScvaSpectrumProcessor::cancelScheduledParameters() noexcept {
  scheduled_.fill({});
}

std::size_t ScvaSpectrumProcessor::scheduledParameterCount() const noexcept {
  std::size_t count{};
  for (const auto& scheduled : scheduled_)
    if (scheduled.active) ++count;
  return count;
}

void ScvaSpectrumProcessor::updateCoefficients() noexcept {
  std::copy(std::begin(spectrum_tables::kStatic),
            std::end(spectrum_tables::kStatic), coefficients_.begin());
  for (std::size_t band = 0U; band < 8U; ++band) {
    const auto gain = static_cast<std::size_t>(parameters_.bandGain[band] - 52U);
    const auto width = static_cast<std::size_t>(parameters_.width);
    const auto base = 0x0eU + 0x0fU * band;
    constexpr std::size_t relative[] = {0U, 1U, 2U, 4U, 5U, 0x0cU};
    for (std::size_t i = 0U; i < std::size(relative); ++i)
      coefficients_[base + relative[i]] =
          spectrum_tables::kBand[band][gain][width][i];
  }
  coefficients_[0x86U] = spectrum_tables::kPan[parameters_.pan][0];
  coefficients_[0x87U] = spectrum_tables::kPan[parameters_.pan][1];
  coefficients_[0x00U] = spectrum_tables::kLevel[parameters_.level][0];
  coefficients_[0x170U] = spectrum_tables::kLevel[parameters_.level][1];
}

bool ScvaSpectrumProcessor::serializeState(
    const std::span<std::byte> output) const noexcept {
  if (output.size() < stateSizeBytes) return false;
  std::size_t offset = 0U;
  writeU32(output, offset, kStateMagic);
  writeU32(output, offset, kStateVersion);
  writeU32(output, offset, static_cast<std::uint32_t>(cursor_));
  writeU32(output, offset, 0U);
  for (const auto value : parameters_.bandGain)
    output[offset++] = static_cast<std::byte>(value);
  output[offset++] = static_cast<std::byte>(parameters_.width);
  output[offset++] = static_cast<std::byte>(parameters_.pan);
  output[offset++] = static_cast<std::byte>(parameters_.level);
  writeZeroes(output, offset, 5U);
  for (const auto& scheduled : scheduled_)
    writeU32(output, offset,
             static_cast<std::uint32_t>(scheduled.samplesRemaining) |
                 (static_cast<std::uint32_t>(scheduled.rawValue) << 16U) |
                 (static_cast<std::uint32_t>(scheduled.active ? 1U : 0U)
                  << 24U));
  writeZeroes(output, offset, stateHeaderBytes - offset);
  for (const auto value : state_) writeFloat(output, offset, value);
  return offset == stateSizeBytes;
}

bool ScvaSpectrumProcessor::deserializeState(
    const std::span<const std::byte> input) noexcept {
  if (input.size() < stateSizeBytes) return false;
  std::size_t offset = 0U;
  if (readU32(input, offset) != kStateMagic ||
      readU32(input, offset) != kStateVersion) return false;
  const auto candidateCursor = static_cast<std::size_t>(readU32(input, offset));
  (void)readU32(input, offset);
  ScvaSpectrumRawParameters candidate{};
  for (auto& value : candidate.bandGain)
    value = std::to_integer<std::uint8_t>(input[offset++]);
  candidate.width = std::to_integer<std::uint8_t>(input[offset++]);
  candidate.pan = std::to_integer<std::uint8_t>(input[offset++]);
  candidate.level = std::to_integer<std::uint8_t>(input[offset++]);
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
  if (candidateCursor > 255U) return false;
  for (std::size_t i = 0U; i < 11U; ++i) {
    if (!validParameter(i, i < 8U ? candidate.bandGain[i]
                                  : i == 8U ? candidate.width
                                  : i == 9U ? candidate.pan : candidate.level))
      return false;
    if (candidateScheduled[i].active &&
        !validParameter(i, candidateScheduled[i].rawValue)) return false;
  }
  offset = stateHeaderBytes;
  std::size_t validationOffset = offset;
  for (std::size_t i = 0U; i < state_.size(); ++i)
    if (!std::isfinite(readFloat(input, validationOffset))) return false;
  std::size_t copyOffset = offset;
  for (auto& value : state_) value = readFloat(input, copyOffset);
  cursor_ = candidateCursor;
  parameters_ = candidate;
  scheduled_ = candidateScheduled;
  updateCoefficients();
  return true;
}

void ScvaSpectrumProcessor::advanceScheduledParameter() noexcept {
  for (std::size_t i = 0U; i < scheduled_.size(); ++i) {
    auto& scheduled = scheduled_[i];
    if (!scheduled.active) continue;
    if (scheduled.samplesRemaining > 0U) {
      --scheduled.samplesRemaining;
      continue;
    }
    const auto value = scheduled.rawValue;
    scheduled.active = false;
    (void)setParameter(static_cast<ScvaSpectrumParameter>(i), value);
  }
}

ScvaSpectrumStereoSample ScvaSpectrumProcessor::process(
    const ScvaSpectrumStereoSample input) noexcept {
  advanceScheduledParameter();
  return processWithLevelCoefficient(input, -1.0F);
}

ScvaSpectrumStereoSample ScvaSpectrumProcessor::processWithPanOverride(
    const ScvaSpectrumStereoSample input, const std::uint8_t rawPan) noexcept {
  advanceScheduledParameter();
  const float savedLeft = coefficients_[0x86U];
  const float savedRight = coefficients_[0x87U];
  const auto boundedPan = std::min<std::uint8_t>(rawPan, 127U);
  coefficients_[0x86U] = spectrum_tables::kPan[boundedPan][0];
  coefficients_[0x87U] = spectrum_tables::kPan[boundedPan][1];
  const auto output = processWithLevelCoefficient(input, -1.0F);
  coefficients_[0x86U] = savedLeft;
  coefficients_[0x87U] = savedRight;
  return output;
}

ScvaSpectrumStereoSample ScvaSpectrumProcessor::processWithLevelOverride(
    const ScvaSpectrumStereoSample input, const std::uint8_t rawLevel) noexcept {
  advanceScheduledParameter();
  return processWithLevelCoefficient(input, scva_level_coefficient(rawLevel));
}

ScvaSpectrumStereoSample ScvaSpectrumProcessor::processWithLevelCoefficient(
    const ScvaSpectrumStereoSample input, const float levelCoefficient) noexcept {
  cursor_ = (cursor_ - 1U) & 0xffU;
  const float firstLaneLevel = levelCoefficient >= 0.0F ? levelCoefficient :
      coefficients_[0x00U];
  const float finalLaneLevel = levelCoefficient >= 0.0F ? levelCoefficient :
      coefficients_[0x170U];
  // SCCore's public wrapper doubles each input before calling the processor
  // and halves the returned pair. Preserve that boundary so the native path
  // remains in the same normalized sample domain as the pinned oracle.
  const float p1 = input.left + input.left;
  const float p2 = input.right + input.right;
  state(0x1f8U) = p2;

  float f5 = firstLaneLevel * state(0x1e0U) + kGuard;
  float f8 = coefficients_[0x01U] * state(0x1f8U) + kGuard;
  state(0x1d4U) = f5;
  f5 = f5 * coefficients_[0x03U] + kGuard;
  state(0x1f8U) = f8 * coefficients_[0x04U] + kGuard;
  const float right = coefficients_[0x06U] * f5 + kGuard;
  float f1 = state(0x4cU);
  float f6 = state(0x1fcU) * coefficients_[0x0aU] +
             coefficients_[0x0bU] * state(0x1f8U) + kGuard;
  state(0x40U) = f6;
  float f9 = coefficients_[0x0eU]; f5 = coefficients_[0x0fU];
  f8 = coefficients_[0x12U]; const float f2 = coefficients_[0x13U];
  state(0x50U) = state(0x54U) * coefficients_[0x11U] +
                 f1 * coefficients_[0x10U] + kGuard;
  float f7 = coefficients_[0x16U]; float f3 = state(0x64U);
  f5 = f5 * state(0x44U) + f6 * f9 + (f8 + f2) * f1 +
       coefficients_[0x14U] * state(0x50U) + kGuard;
  state(0x1d4U) = f5; f9 = coefficients_[0x19U];
  state(0x48U) = coefficients_[0x17U] * f5 + f1 * f7 + kGuard;
  f6 = coefficients_[0x1aU] * state(0x48U) + f9 * f6 + kGuard;
  state(0x58U) = f6;

  f1 = coefficients_[0x1dU]; f9 = coefficients_[0x1eU];
  f5 = coefficients_[0x21U]; f8 = coefficients_[0x22U]; const float f2b = state(0x7cU);
  state(0x68U) = state(0x6cU) * coefficients_[0x20U] + f3 * coefficients_[0x1fU] + kGuard;
  f7 = coefficients_[0x25U];
  f9 = f9 * state(0x5cU) + f6 * f1 + (f5 + f8) * f3 +
       coefficients_[0x23U] * state(0x68U) + kGuard;
  state(0x1d4U) = f9; f1 = coefficients_[0x28U];
  state(0x60U) = coefficients_[0x26U] * f9 + f3 * f7 + kGuard;
  f6 = coefficients_[0x29U] * state(0x60U) + f6 * f1 + kGuard;
  state(0x70U) = f6;

  f1 = coefficients_[0x2cU]; f9 = coefficients_[0x2dU];
  f5 = coefficients_[0x30U]; f8 = coefficients_[0x31U];
  state(0x80U) = coefficients_[0x2fU] * state(0x84U) + f2b * coefficients_[0x2eU] + kGuard;
  f7 = coefficients_[0x34U]; f3 = state(0x94U);
  f9 = (f8 + f5) * f2b + f9 * state(0x74U) + f6 * f1 +
       coefficients_[0x32U] * state(0x80U) + kGuard;
  state(0x1d4U) = f9; f1 = coefficients_[0x37U];
  state(0x78U) = coefficients_[0x35U] * f9 + f2b * f7 + kGuard;
  f6 = coefficients_[0x38U] * state(0x78U) + f6 * f1 + kGuard;
  state(0x88U) = f6;

  f1 = coefficients_[0x3cU]; f9 = coefficients_[0x3bU];
  f5 = coefficients_[0x3fU]; f8 = coefficients_[0x40U];
  state(0x98U) = coefficients_[0x3eU] * state(0x9cU) + f3 * coefficients_[0x3dU] + kGuard;
  const float f2g = coefficients_[0x43U]; f7 = state(0xacU);
  f9 = (f5 + f8) * f3 + f1 * state(0x8cU) + f6 * coefficients_[0x3bU] +
       coefficients_[0x41U] * state(0x98U) + kGuard;
  state(0x1d4U) = f9; f1 = coefficients_[0x46U];
  state(0x90U) = coefficients_[0x44U] * f9 + f3 * f2g + kGuard;
  f6 = coefficients_[0x47U] * state(0x90U) + f6 * f1 + kGuard;
  state(0xa0U) = f6;

  f1 = coefficients_[0x4aU]; f9 = coefficients_[0x4bU];
  f5 = coefficients_[0x4eU]; f8 = coefficients_[0x4fU];
  state(0xb0U) = coefficients_[0x4dU] * state(0xb4U) + f7 * coefficients_[0x4cU] + kGuard;
  const float f2c = coefficients_[0x52U]; f3 = state(0xc4U);
  f9 = (f8 + f5) * f7 + f9 * state(0xa4U) + f6 * f1 +
       coefficients_[0x50U] * state(0xb0U) + kGuard;
  state(0x1d4U) = f9; f1 = coefficients_[0x55U];
  state(0xa8U) = coefficients_[0x53U] * f9 + f7 * f2c + kGuard;
  f6 = coefficients_[0x56U] * state(0xa8U) + f6 * f1 + kGuard;
  state(0xb8U) = f6;

  f1 = coefficients_[0x5aU]; f9 = coefficients_[0x5dU];
  f5 = coefficients_[0x5eU]; f8 = coefficients_[0x59U];
  state(0xc8U) = coefficients_[0x5cU] * state(0xccU) + f3 * coefficients_[0x5bU] + kGuard;
  const float f2d = coefficients_[0x61U]; f7 = state(0xdcU);
  f9 = (f5 + f9) * f3 + f6 * f8 + f1 * state(0xbcU) +
       coefficients_[0x5fU] * state(0xc8U) + kGuard;
  state(0x1d4U) = f9; f1 = coefficients_[0x64U];
  state(0xc0U) = coefficients_[0x62U] * f9 + f3 * f2d + kGuard;
  f6 = coefficients_[0x65U] * state(0xc0U) + f6 * f1 + kGuard;
  state(0xd0U) = f6;

  f1 = coefficients_[0x68U]; f9 = coefficients_[0x69U];
  f5 = coefficients_[0x6cU]; f8 = coefficients_[0x6dU];
  state(0xe0U) = coefficients_[0x6bU] * state(0xe4U) + f7 * coefficients_[0x6aU] + kGuard;
  const float f2e = coefficients_[0x70U]; f3 = state(0xf4U);
  f9 = (f8 + f5) * f7 + f9 * state(0xd4U) + f6 * f1 +
       coefficients_[0x6eU] * state(0xe0U) + kGuard;
  state(0x1d4U) = f9; f1 = coefficients_[0x73U];
  state(0xd8U) = coefficients_[0x71U] * f9 + f7 * f2e + kGuard;
  f7 = coefficients_[0x74U] * state(0xd8U) + f6 * f1 + kGuard;
  state(0xe8U) = f7;

  f1 = coefficients_[0x78U]; f9 = coefficients_[0x7bU];
  f5 = coefficients_[0x7cU]; f8 = coefficients_[0x77U];
  state(0xf8U) = coefficients_[0x7aU] * state(0xfcU) + f3 * coefficients_[0x79U] + kGuard;
  const float f2f = coefficients_[0x7fU];
  f9 = (f9 + f5) * f3 + f1 * state(0xecU) + f7 * f8 +
       coefficients_[0x7dU] * state(0xf8U) + kGuard;
  state(0x1d4U) = f9; f1 = coefficients_[0x82U];
  state(0xf0U) = coefficients_[0x80U] * f9 + f3 * f2f + kGuard;
  f9 = coefficients_[0x83U] * state(0xf0U) + f7 * f1 + kGuard;
  state(0x1d4U) = f9;
  f1 = coefficients_[0x86U];
  state(0x1dcU) = f9 * coefficients_[0x87U] + kGuard;
  state(0x1e4U) = f9 * f1 + kGuard;

  state(0x1f8U) = p1;
  f8 = finalLaneLevel * state(0x1e4U) + kGuard;
  f5 = coefficients_[0x171U] * state(0x1f8U) + kGuard;
  f8 = coefficients_[0x173U] * f8 + kGuard;
  const float left = coefficients_[0x176U] * f8 + kGuard;
  state(0x1f8U) = coefficients_[0x174U] * f5 + kGuard;
  return {left * 0.5F, right * 0.5F};
}

} // namespace gehenna::adel::efx
