#include "gehenna/adel/efx/scva_efx_transition_renderer.h"

#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

namespace gehenna::adel::efx {
namespace {

void writeU32(const std::span<std::byte> output, const std::size_t offset,
              const std::uint32_t value) noexcept {
  for (unsigned shift = 0U; shift < 32U; shift += 8U)
    output[offset + (shift / 8U)] =
        static_cast<std::byte>((value >> shift) & 0xffU);
}

[[nodiscard]] std::uint32_t readU32(
    const std::span<const std::byte> input, const std::size_t offset) noexcept {
  std::uint32_t value{};
  for (unsigned shift = 0U; shift < 32U; shift += 8U)
    value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(
                 input[offset + (shift / 8U)]))
             << shift;
  return value;
}

[[nodiscard]] float bitsToFloat(const std::uint32_t bits) noexcept {
  float value{};
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

} // namespace

ScvaComplexEffectType ScvaEfxTransitionRenderer::normalizeType(
    const ScvaComplexEffectType type) noexcept {
  return static_cast<std::uint8_t>(type) <=
             ScvaEfxTypeTransition::maximumAlgorithm
      ? type
      : ScvaComplexEffectType::bypass;
}

ScvaEfxTransitionRenderer::ScvaEfxTransitionRenderer(
    const ScvaComplexEffectType liveType) noexcept {
  reset(liveType);
}

void ScvaEfxTransitionRenderer::reset(
    const ScvaComplexEffectType liveType) noexcept {
  const auto normalized = normalizeType(liveType);
  effect_.selectFreshDefault(normalized);
  transition_.reset(static_cast<std::uint8_t>(normalized));
  target_type_ = normalized;
}

ScvaEfxTransitionRequestResult ScvaEfxTransitionRenderer::request(
    const ScvaComplexEffectType targetType) noexcept {
  const auto algorithm = static_cast<std::uint8_t>(targetType);
  if (algorithm > ScvaEfxTypeTransition::maximumAlgorithm)
    return ScvaEfxTransitionRequestResult::invalidTarget;
  const auto result = transition_.request(algorithm);
  if (result != ScvaEfxTransitionRequestResult::noChange)
    target_type_ = targetType;
  return result;
}

ScvaEfxTransitionRequestResult ScvaEfxTransitionRenderer::requestRawType(
    const std::uint8_t typeMsb, const std::uint8_t typeLsb) noexcept {
  std::uint8_t algorithm{};
  if (!ScvaEfxTypeTransition::algorithmForRawType(typeMsb, typeLsb,
                                                   &algorithm))
    return ScvaEfxTransitionRequestResult::invalidRawType;
  return request(static_cast<ScvaComplexEffectType>(algorithm));
}

void ScvaEfxTransitionRenderer::applyEvent(
    const ScvaEfxTransitionEvent event) noexcept {
  switch (event) {
    case ScvaEfxTransitionEvent::temporaryAlgorithmSelected:
      effect_.selectFreshDefault(ScvaComplexEffectType::bypass);
      break;
    case ScvaEfxTransitionEvent::targetProgramSelected:
      effect_.selectFreshDefault(target_type_);
      break;
    default:
      break;
  }
}

ScvaEfxTransitionRenderResult ScvaEfxTransitionRenderer::process(
    const ScvaEnhancerStereoSample input) noexcept {
  return processImpl(input, nullptr);
}

ScvaEfxTransitionRenderResult
ScvaEfxTransitionRenderer::processWithLevelOverride(
    const ScvaEnhancerStereoSample input, const std::uint8_t rawLevel) noexcept {
  return processImpl(input, &rawLevel);
}

ScvaEfxTransitionRenderResult ScvaEfxTransitionRenderer::processImpl(
    const ScvaEnhancerStereoSample input,
    const std::uint8_t* const rawLevel) noexcept {
  const auto processed = rawLevel == nullptr
      ? effect_.process(input)
      : effect_.processWithLevelOverride(input, *rawLevel);
  const float wet = bitsToFloat(transition_.state().wetCoefficientBits);
  const ScvaEnhancerStereoSample output{
      input.left + (processed.left - input.left) * wet,
      input.right + (processed.right - input.right) * wet,
  };
  const auto event = transition_.completeSample();
  applyEvent(event);
  return {output, event};
}

std::size_t ScvaEfxTransitionRenderer::stateSize() const noexcept {
  const auto effectBytes = effect_.stateEnvelopeSize();
  if (effectBytes > std::numeric_limits<std::size_t>::max() -
                         stateHeaderBytes -
                         ScvaEfxTypeTransition::stateSizeBytes)
    return 0U;
  return stateHeaderBytes + ScvaEfxTypeTransition::stateSizeBytes +
         effectBytes;
}

bool ScvaEfxTransitionRenderer::serializeState(
    const std::span<std::byte> output) const noexcept {
  const auto effectBytes = effect_.stateEnvelopeSize();
  const auto totalBytes = stateSize();
  if (totalBytes == 0U || output.size() < totalBytes ||
      effectBytes > std::numeric_limits<std::uint32_t>::max())
    return false;
  writeU32(output, 0U, stateMagic);
  writeU32(output, 4U, stateVersion);
  writeU32(output, 8U,
           static_cast<std::uint32_t>(ScvaEfxTypeTransition::stateSizeBytes));
  writeU32(output, 12U, static_cast<std::uint32_t>(effectBytes));
  const auto transitionOffset = stateHeaderBytes;
  const auto effectOffset = transitionOffset +
                             ScvaEfxTypeTransition::stateSizeBytes;
  return transition_.serializeState(
             output.subspan(transitionOffset,
                            ScvaEfxTypeTransition::stateSizeBytes)) &&
         effect_.serializeStateEnvelope(output.subspan(effectOffset,
                                                        effectBytes));
}

bool ScvaEfxTransitionRenderer::deserializeState(
    const std::span<const std::byte> input) noexcept {
  if (input.size() < stateHeaderBytes || readU32(input, 0U) != stateMagic ||
      readU32(input, 4U) != stateVersion)
    return false;
  const auto transitionBytes = static_cast<std::size_t>(readU32(input, 8U));
  const auto effectBytes = static_cast<std::size_t>(readU32(input, 12U));
  if (transitionBytes != ScvaEfxTypeTransition::stateSizeBytes ||
      effectBytes < ScvaComplexEffects::stateEnvelopeHeaderBytes ||
      transitionBytes > input.size() - stateHeaderBytes ||
      effectBytes > input.size() - stateHeaderBytes - transitionBytes)
    return false;

  ScvaEfxTransitionRenderer candidate;
  const auto transitionOffset = stateHeaderBytes;
  const auto effectOffset = transitionOffset + transitionBytes;
  if (!candidate.transition_.deserializeState(
          input.subspan(transitionOffset, transitionBytes)) ||
      !candidate.effect_.deserializeStateEnvelope(
          input.subspan(effectOffset, effectBytes)))
    return false;
  const auto liveAlgorithm = candidate.transition_.state().liveAlgorithm;
  if (static_cast<std::uint8_t>(candidate.effect_.type()) != liveAlgorithm)
    return false;
  candidate.target_type_ = static_cast<ScvaComplexEffectType>(
      candidate.transition_.state().targetAlgorithm);
  effect_ = std::move(candidate.effect_);
  transition_ = candidate.transition_;
  target_type_ = candidate.target_type_;
  return true;
}

} // namespace gehenna::adel::efx
