#include "gehenna/adel/efx/scva_composite_preview.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>

namespace gehenna::adel::efx {

namespace {

void writeU32(const std::span<std::byte> output, const std::size_t offset,
              const std::uint32_t value) noexcept {
  for (unsigned shift = 0U; shift < 32U; shift += 8U)
    output[offset + shift / 8U] =
        static_cast<std::byte>((value >> shift) & 0xffU);
}

[[nodiscard]] std::uint32_t readU32(
    const std::span<const std::byte> input, const std::size_t offset) noexcept {
  std::uint32_t value{};
  for (unsigned shift = 0U; shift < 32U; shift += 8U)
    value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(
                 input[offset + shift / 8U]))
             << shift;
  return value;
}

[[nodiscard]] bool validType(const std::uint32_t value) noexcept {
  return value <= static_cast<std::uint32_t>(
                       ScvaComplexEffectType::stereoChorus);
}

} // namespace

ScvaCompositePreview::ScvaCompositePreview() noexcept {
  types_.fill(ScvaComplexEffectType::bypass);
}

bool ScvaCompositePreview::mapRegistryComponent(
    const std::uint8_t flattenedId, ScvaComplexEffectType& type) noexcept {
  switch (flattenedId) {
    case 0U: type = ScvaComplexEffectType::bypass; return true;
    case 1U: type = ScvaComplexEffectType::stereoEq; return true;
    case 2U: type = ScvaComplexEffectType::spectrum; return true;
    case 3U: type = ScvaComplexEffectType::enhancer; return true;
    case 10U: type = ScvaComplexEffectType::stereoFlanger; return true;
    case 12U: type = ScvaComplexEffectType::tremolo; return true;
    case 13U: type = ScvaComplexEffectType::autoPan; return true;
    case 18U: type = ScvaComplexEffectType::stereoChorus; return true;
    case 21U: type = ScvaComplexEffectType::stereoDelay; return true;
    default: return false;
  }
}

bool ScvaCompositePreview::configure(
    const std::span<const ScvaComplexEffectType> stages,
    const ScvaCompositePreviewTopology topology) noexcept {
  if (stages.empty() || stages.size() > maxStages ||
      (topology != ScvaCompositePreviewTopology::series &&
       topology != ScvaCompositePreviewTopology::parallel))
    return false;
  /* Validate before mutating so a rejected configuration leaves the current
   * preview chain intact. */
  for (const auto type : stages) {
    if (static_cast<std::uint8_t>(type) >
        static_cast<std::uint8_t>(ScvaComplexEffectType::stereoChorus))
      return false;
  }
  topology_ = topology;
  stage_count_ = stages.size();
  for (std::size_t i = 0U; i < stage_count_; ++i) {
    types_[i] = stages[i];
    stages_[i].selectFreshDefault(stages[i]);
  }
  for (std::size_t i = stage_count_; i < maxStages; ++i) {
    types_[i] = ScvaComplexEffectType::bypass;
    stages_[i].selectFreshDefault(ScvaComplexEffectType::bypass);
  }
  return true;
}

bool ScvaCompositePreview::configureFromRegistry(
    const std::span<const std::uint8_t> componentFlattenedIds,
    const ScvaCompositePreviewTopology topology) noexcept {
  if (componentFlattenedIds.empty() ||
      componentFlattenedIds.size() > maxStages)
    return false;
  std::array<ScvaComplexEffectType, maxStages> mapped{};
  for (std::size_t i = 0U; i < componentFlattenedIds.size(); ++i) {
    if (!mapRegistryComponent(componentFlattenedIds[i], mapped[i]))
      return false;
  }
  return configure(std::span<const ScvaComplexEffectType>(
                       mapped.data(), componentFlattenedIds.size()),
                   topology);
}

void ScvaCompositePreview::reset() noexcept {
  for (std::size_t i = 0U; i < stage_count_; ++i)
    stages_[i].reset();
}

ScvaComplexEffectType ScvaCompositePreview::stageType(
    const std::size_t stage) const noexcept {
  return stage < stage_count_ ? types_[stage] : ScvaComplexEffectType::bypass;
}

bool ScvaCompositePreview::stageRawType(
    const std::size_t stage, std::uint8_t* typeMsb,
    std::uint8_t* typeLsb) const noexcept {
  return stage < stage_count_ &&
         ScvaComplexEffects::rawTypeFor(types_[stage], typeMsb, typeLsb);
}

bool ScvaCompositePreview::setStageRawParameter(
    const std::size_t stage, const std::uint8_t slot,
    const std::uint8_t rawValue) noexcept {
  return stage < stage_count_ && stages_[stage].setRawParameter(slot, rawValue);
}

bool ScvaCompositePreview::stageRawParameterPresent(
    const std::size_t stage, const std::uint8_t slot) const noexcept {
  return stage < stage_count_ && stages_[stage].rawParameterPresent(slot);
}

std::size_t ScvaCompositePreview::stageParameterCount(
    const std::size_t stage) const noexcept {
  if (stage >= stage_count_)
    return 0U;
  return stages_[stage].rawParameterCount();
}

std::uint8_t ScvaCompositePreview::stageParameterSlotAt(
    const std::size_t stage, const std::size_t parameterIndex) const noexcept {
  if (stage >= stage_count_)
    return 0U;
  return stages_[stage].rawParameterSlotAt(parameterIndex);
}

std::uint8_t ScvaCompositePreview::stageRawParameter(
    const std::size_t stage, const std::uint8_t slot) const noexcept {
  return stage < stage_count_ ? stages_[stage].rawParameter(slot) : 0U;
}

bool ScvaCompositePreview::scheduleStageRawParameter(
    const std::size_t stage, const std::uint8_t slot,
    const std::uint8_t rawValue) noexcept {
  return stage < stage_count_ &&
         stages_[stage].scheduleRawParameter(slot, rawValue);
}

std::size_t ScvaCompositePreview::scheduledParameterCount() const noexcept {
  std::size_t count = 0U;
  for (std::size_t i = 0U; i < stage_count_; ++i)
    count += stages_[i].scheduledParameterCount();
  return count;
}

void ScvaCompositePreview::cancelScheduledParameters() noexcept {
  for (std::size_t i = 0U; i < stage_count_; ++i)
    stages_[i].cancelScheduledParameters();
}

std::size_t ScvaCompositePreview::stateEnvelopeSize() const noexcept {
  if (stage_count_ == 0U)
    return 0U;
  std::size_t size = stateEnvelopeHeaderBytes;
  for (std::size_t i = 0U; i < stage_count_; ++i) {
    const auto stageSize = stages_[i].stateEnvelopeSize();
    if (stageSize > static_cast<std::size_t>(-1) - size)
      return 0U;
    size += stageSize;
  }
  return size;
}

bool ScvaCompositePreview::serializeStateEnvelope(
    const std::span<std::byte> output) const noexcept {
  const auto totalSize = stateEnvelopeSize();
  if (totalSize == 0U || output.size() < totalSize)
    return false;
  const auto payloadSize = totalSize - stateEnvelopeHeaderBytes;
  if (payloadSize > std::numeric_limits<std::uint32_t>::max())
    return false;
  writeU32(output, 0U, stateEnvelopeMagic);
  writeU32(output, 4U, stateEnvelopeVersion);
  writeU32(output, 8U, static_cast<std::uint32_t>(topology_));
  writeU32(output, 12U, static_cast<std::uint32_t>(stage_count_));
  writeU32(output, 16U, static_cast<std::uint32_t>(payloadSize));
  std::size_t offset = stateEnvelopeHeaderBytes;
  for (std::size_t i = 0U; i < stage_count_; ++i) {
    const auto stageSize = stages_[i].stateEnvelopeSize();
    if (!stages_[i].serializeStateEnvelope(output.subspan(offset, stageSize)))
      return false;
    offset += stageSize;
  }
  return offset == totalSize;
}

bool ScvaCompositePreview::deserializeStateEnvelope(
    const std::span<const std::byte> input) noexcept {
  if (input.size() < stateEnvelopeHeaderBytes ||
      readU32(input, 0U) != stateEnvelopeMagic ||
      readU32(input, 4U) != stateEnvelopeVersion)
    return false;
  const auto topologyValue = readU32(input, 8U);
  const auto stageCountValue = readU32(input, 12U);
  const auto payloadSize = static_cast<std::size_t>(readU32(input, 16U));
  if (topologyValue > static_cast<std::uint32_t>(
                          ScvaCompositePreviewTopology::parallel) ||
      stageCountValue == 0U || stageCountValue > maxStages ||
      payloadSize > input.size() - stateEnvelopeHeaderBytes)
    return false;

  ScvaCompositePreview candidate;
  candidate.topology_ = static_cast<ScvaCompositePreviewTopology>(topologyValue);
  candidate.stage_count_ = static_cast<std::size_t>(stageCountValue);
  std::size_t offset = stateEnvelopeHeaderBytes;
  const std::size_t end = stateEnvelopeHeaderBytes + payloadSize;
  for (std::size_t i = 0U; i < candidate.stage_count_; ++i) {
    if (end - offset < ScvaComplexEffects::stateEnvelopeHeaderBytes)
      return false;
    const auto stagePayloadSize = static_cast<std::size_t>(readU32(
        input, offset + 12U));
    if (stagePayloadSize > end - offset -
                              ScvaComplexEffects::stateEnvelopeHeaderBytes)
      return false;
    const auto stageSize = ScvaComplexEffects::stateEnvelopeHeaderBytes +
                           stagePayloadSize;
    if (!validType(readU32(input, offset + 8U)) ||
        !candidate.stages_[i].deserializeStateEnvelope(
            input.subspan(offset, stageSize)))
      return false;
    candidate.types_[i] = candidate.stages_[i].type();
    offset += stageSize;
  }
  if (offset != end)
    return false;
  for (std::size_t i = candidate.stage_count_; i < maxStages; ++i) {
    candidate.types_[i] = ScvaComplexEffectType::bypass;
    candidate.stages_[i].selectFreshDefault(ScvaComplexEffectType::bypass);
  }
  stage_count_ = candidate.stage_count_;
  topology_ = candidate.topology_;
  types_ = candidate.types_;
  stages_ = std::move(candidate.stages_);
  return true;
}

ScvaEnhancerStereoSample ScvaCompositePreview::processSeries(
    ScvaEnhancerStereoSample input) noexcept {
  if (topology_ != ScvaCompositePreviewTopology::series)
    return input;
  for (std::size_t i = 0U; i < stage_count_; ++i)
    input = stages_[i].process(input);
  return input;
}

ScvaEnhancerStereoSample ScvaCompositePreview::processSeriesWithLevelOverride(
    ScvaEnhancerStereoSample input, const std::uint8_t rawLevel) noexcept {
  if (topology_ != ScvaCompositePreviewTopology::series)
    return input;
  for (std::size_t i = 0U; i < stage_count_; ++i)
    input = stages_[i].processWithLevelOverride(input, rawLevel);
  return input;
}

ScvaEnhancerStereoSample ScvaCompositePreview::processSeriesWithLevelOverrides(
    ScvaEnhancerStereoSample input,
    const std::span<const std::uint8_t> rawLevels) noexcept {
  if (topology_ != ScvaCompositePreviewTopology::series ||
      rawLevels.size() != stage_count_)
    return input;
  for (std::size_t i = 0U; i < stage_count_; ++i)
    input = stages_[i].processWithLevelOverride(input, rawLevels[i]);
  return input;
}

std::size_t ScvaCompositePreview::processParallel(
    const ScvaEnhancerStereoSample input,
    const std::span<ScvaEnhancerStereoSample> outputs) noexcept {
  if (topology_ != ScvaCompositePreviewTopology::parallel ||
      outputs.size() < stage_count_)
    return 0U;
  for (std::size_t i = 0U; i < stage_count_; ++i)
    outputs[i] = stages_[i].process(input);
  return stage_count_;
}

std::size_t ScvaCompositePreview::processParallelWithLevelOverride(
    const ScvaEnhancerStereoSample input,
    const std::span<ScvaEnhancerStereoSample> outputs,
    const std::uint8_t rawLevel) noexcept {
  if (topology_ != ScvaCompositePreviewTopology::parallel ||
      outputs.size() < stage_count_)
    return 0U;
  for (std::size_t i = 0U; i < stage_count_; ++i)
    outputs[i] = stages_[i].processWithLevelOverride(input, rawLevel);
  return stage_count_;
}

std::size_t ScvaCompositePreview::processParallelWithLevelOverrides(
    const ScvaEnhancerStereoSample input,
    const std::span<ScvaEnhancerStereoSample> outputs,
    const std::span<const std::uint8_t> rawLevels) noexcept {
  if (topology_ != ScvaCompositePreviewTopology::parallel ||
      outputs.size() < stage_count_ || rawLevels.size() != stage_count_)
    return 0U;
  for (std::size_t i = 0U; i < stage_count_; ++i)
    outputs[i] = stages_[i].processWithLevelOverride(input, rawLevels[i]);
  return stage_count_;
}

} // namespace gehenna::adel::efx
