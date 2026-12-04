#include "gehenna/adel/efx/scva_complex_effects.h"
#include "gehenna/adel/efx/scva_efx_controller.h"

#include <cstddef>
#include <cstdint>
#include <utility>

namespace gehenna::adel::efx {
namespace {

void writeU32(const std::span<std::byte> output, const std::size_t offset,
              const std::uint32_t value) noexcept {
  for (unsigned shift = 0U; shift < 32U; shift += 8U)
    output[offset + (shift / 8U)] =
        static_cast<std::byte>((value >> shift) & 0xffU);
}

[[nodiscard]] std::uint32_t readU32(const std::span<const std::byte> input,
                                    const std::size_t offset) noexcept {
  std::uint32_t value{};
  for (unsigned shift = 0U; shift < 32U; shift += 8U)
    value |= static_cast<std::uint32_t>(
                 std::to_integer<std::uint8_t>(input[offset + (shift / 8U)]))
             << shift;
  return value;
}

[[nodiscard]] bool validEnvelopeType(const std::uint32_t value) noexcept {
  return value <= static_cast<std::uint32_t>(ScvaComplexEffectType::stereoChorus);
}

} // namespace

ScvaComplexEffects::ScvaComplexEffects() noexcept {
  selectFreshDefault(ScvaComplexEffectType::bypass);
}

bool ScvaComplexEffects::rawType(std::uint8_t* typeMsb,
                                 std::uint8_t* typeLsb) const noexcept {
  return rawTypeFor(type_, typeMsb, typeLsb);
}

bool ScvaComplexEffects::rawTypeFor(const ScvaComplexEffectType type,
                                    std::uint8_t* typeMsb,
                                    std::uint8_t* typeLsb) noexcept {
  if (typeMsb == nullptr || typeLsb == nullptr)
    return false;
  switch (type) {
    case ScvaComplexEffectType::bypass: *typeMsb = 0x00U; *typeLsb = 0x00U; return true;
    case ScvaComplexEffectType::stereoEq: *typeMsb = 0x01U; *typeLsb = 0x00U; return true;
    case ScvaComplexEffectType::spectrum: *typeMsb = 0x01U; *typeLsb = 0x01U; return true;
    case ScvaComplexEffectType::enhancer: *typeMsb = 0x01U; *typeLsb = 0x02U; return true;
    case ScvaComplexEffectType::stereoFlanger: *typeMsb = 0x01U; *typeLsb = 0x23U; return true;
    case ScvaComplexEffectType::tremolo: *typeMsb = 0x01U; *typeLsb = 0x25U; return true;
    case ScvaComplexEffectType::autoPan: *typeMsb = 0x01U; *typeLsb = 0x26U; return true;
    case ScvaComplexEffectType::stereoChorus: *typeMsb = 0x01U; *typeLsb = 0x42U; return true;
    case ScvaComplexEffectType::stereoDelay: *typeMsb = 0x01U; *typeLsb = 0x50U; return true;
  }
  return false;
}

bool ScvaComplexEffects::selectRawType(const std::uint8_t typeMsb,
                                       const std::uint8_t typeLsb) noexcept {
  for (std::uint8_t value = 0U;
       value <= static_cast<std::uint8_t>(ScvaComplexEffectType::stereoChorus);
       ++value) {
    const auto selected = static_cast<ScvaComplexEffectType>(value);
    std::uint8_t selectedMsb{};
    std::uint8_t selectedLsb{};
    if (!rawTypeFor(selected, &selectedMsb, &selectedLsb) ||
        selectedMsb != typeMsb || selectedLsb != typeLsb)
      continue;
    selectFreshDefault(selected);
    return true;
  }
  return false;
}

void ScvaComplexEffects::selectFreshDefault(
    const ScvaComplexEffectType type) noexcept {
  /* Keep the C++ selector aligned with the C11 request path: an unknown
   * algorithm is rejected without disturbing the currently selected
   * processor.  This guard also prevents a malformed enum from leaving the
   * variant in its monostate while reporting an invalid public type. */
  if (static_cast<std::uint8_t>(type) >
      static_cast<std::uint8_t>(ScvaComplexEffectType::stereoChorus))
    return;
  type_ = type;
  switch (type_) {
    case ScvaComplexEffectType::bypass:
      processor_.emplace<std::monostate>();
      break;
    case ScvaComplexEffectType::stereoEq:
      processor_.emplace<ScvaStereoEqProcessor>();
      std::get<ScvaStereoEqProcessor>(processor_).selectFreshDefault();
      break;
    case ScvaComplexEffectType::enhancer:
      processor_.emplace<ScvaEnhancerProcessor>();
      std::get<ScvaEnhancerProcessor>(processor_).selectFreshDefault();
      break;
    case ScvaComplexEffectType::stereoDelay:
      processor_.emplace<ScvaStereoDelayProcessor>();
      std::get<ScvaStereoDelayProcessor>(processor_).selectFreshDefault();
      break;
    case ScvaComplexEffectType::tremolo:
      processor_.emplace<ScvaModulationProcessor>(ScvaModulationMode::tremolo);
      std::get<ScvaModulationProcessor>(processor_).selectFreshDefault();
      break;
    case ScvaComplexEffectType::autoPan:
      processor_.emplace<ScvaModulationProcessor>(ScvaModulationMode::autoPan);
      std::get<ScvaModulationProcessor>(processor_).selectFreshDefault();
      break;
    case ScvaComplexEffectType::spectrum:
      processor_.emplace<ScvaSpectrumProcessor>();
      std::get<ScvaSpectrumProcessor>(processor_).selectFreshDefault();
      break;
    case ScvaComplexEffectType::stereoFlanger:
      processor_.emplace<ScvaFlangerProcessor>();
      std::get<ScvaFlangerProcessor>(processor_).selectFreshDefault();
      break;
    case ScvaComplexEffectType::stereoChorus:
      processor_.emplace<ScvaFlangerProcessor>(true);
      std::get<ScvaFlangerProcessor>(processor_).selectFreshDefault();
      break;
  }
}

void ScvaComplexEffects::reset() noexcept {
  std::visit([](auto& processor) noexcept {
    using ProcessorType = std::decay_t<decltype(processor)>;
    if constexpr (!std::is_same_v<ProcessorType, std::monostate>) {
      processor.reset();
    }
  }, processor_);
}

bool ScvaComplexEffects::mapEnhancerSlot(
    const std::uint8_t slot, ScvaEnhancerParameter& parameter) noexcept {
  switch (slot) {
    case 1U: parameter = ScvaEnhancerParameter::sensitivity; return true;
    case 2U: parameter = ScvaEnhancerParameter::mix; return true;
    case 17U: parameter = ScvaEnhancerParameter::lowEqGain; return true;
    case 18U: parameter = ScvaEnhancerParameter::highEqGain; return true;
    case 20U: parameter = ScvaEnhancerParameter::level; return true;
    default: return false;
  }
}

bool ScvaComplexEffects::mapStereoDelaySlot(
    const std::uint8_t slot, ScvaStereoDelayParameter& parameter) noexcept {
  switch (slot) {
    case 1U: parameter = ScvaStereoDelayParameter::leftTime; return true;
    case 2U: parameter = ScvaStereoDelayParameter::rightTime; return true;
    case 3U: parameter = ScvaStereoDelayParameter::feedback; return true;
    case 4U: parameter = ScvaStereoDelayParameter::feedbackMode; return true;
    case 5U: parameter = ScvaStereoDelayParameter::phaseLeft; return true;
    case 6U: parameter = ScvaStereoDelayParameter::phaseRight; return true;
    case 8U: parameter = ScvaStereoDelayParameter::hfDamp; return true;
    case 16U: parameter = ScvaStereoDelayParameter::balance; return true;
    case 17U: parameter = ScvaStereoDelayParameter::eqLowGain; return true;
    case 18U: parameter = ScvaStereoDelayParameter::eqHighGain; return true;
    case 20U: parameter = ScvaStereoDelayParameter::level; return true;
    default: return false;
  }
}

bool ScvaComplexEffects::mapFlangerSlot(
    const std::uint8_t slot, ScvaFlangerParameter& parameter) noexcept {
  switch (slot) {
    case 1U: parameter = ScvaFlangerParameter::preFilter; return true;
    case 2U: parameter = ScvaFlangerParameter::cutoff; return true;
    case 3U: parameter = ScvaFlangerParameter::preDelay; return true;
    case 4U: parameter = ScvaFlangerParameter::rate; return true;
    case 5U: parameter = ScvaFlangerParameter::depth; return true;
    case 6U: parameter = ScvaFlangerParameter::feedback; return true;
    case 7U: parameter = ScvaFlangerParameter::phase; return true;
    case 16U: parameter = ScvaFlangerParameter::balance; return true;
    case 17U: parameter = ScvaFlangerParameter::lowEqGain; return true;
    case 18U: parameter = ScvaFlangerParameter::highEqGain; return true;
    case 20U: parameter = ScvaFlangerParameter::level; return true;
    default: return false;
  }
}

bool ScvaComplexEffects::mapModulationSlot(
    const std::uint8_t slot, ScvaModulationParameter& parameter) noexcept {
  switch (slot) {
    case 1U: parameter = ScvaModulationParameter::wave; return true;
    case 2U: parameter = ScvaModulationParameter::rate; return true;
    case 3U: parameter = ScvaModulationParameter::depth; return true;
    case 17U: parameter = ScvaModulationParameter::lowEqGain; return true;
    case 18U: parameter = ScvaModulationParameter::highEqGain; return true;
    case 20U: parameter = ScvaModulationParameter::level; return true;
    default: return false;
  }
}

bool ScvaComplexEffects::setRawParameter(
    const std::uint8_t slot, const std::uint8_t rawValue) noexcept {
  if (type_ == ScvaComplexEffectType::stereoEq) {
    auto& processor = std::get<ScvaStereoEqProcessor>(processor_);
    if (slot == 1U)
      return processor.setParameter(ScvaStereoEqParameter::lowFrequency,
                                    rawValue);
    if (slot == 2U)
      return processor.setParameter(ScvaStereoEqParameter::lowGain, rawValue);
    if (slot == 3U)
      return processor.setParameter(ScvaStereoEqParameter::highFrequency,
                                    rawValue);
    if (slot == 4U)
      return processor.setParameter(ScvaStereoEqParameter::highGain, rawValue);
    if (slot == 5U)
      return processor.setParameter(ScvaStereoEqParameter::mid1Frequency, rawValue);
    if (slot == 6U)
      return processor.setParameter(ScvaStereoEqParameter::mid1Q, rawValue);
    if (slot == 7U)
      return processor.setParameter(ScvaStereoEqParameter::mid1Gain, rawValue);
    if (slot == 8U)
      return processor.setParameter(ScvaStereoEqParameter::mid2Frequency, rawValue);
    if (slot == 9U)
      return processor.setParameter(ScvaStereoEqParameter::mid2Q, rawValue);
    if (slot == 10U)
      return processor.setParameter(ScvaStereoEqParameter::mid2Gain, rawValue);
    return slot == 20U && processor.setParameter(
      ScvaStereoEqParameter::level, rawValue);
  }
  if (type_ == ScvaComplexEffectType::enhancer) {
    ScvaEnhancerParameter parameter{};
    return mapEnhancerSlot(slot, parameter) &&
           std::get<ScvaEnhancerProcessor>(processor_).setParameter(
               parameter, rawValue);
  }
  if (type_ == ScvaComplexEffectType::stereoDelay) {
    ScvaStereoDelayParameter parameter{};
    return mapStereoDelaySlot(slot, parameter) &&
           std::get<ScvaStereoDelayProcessor>(processor_).setParameter(
               parameter, rawValue);
  }
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus) {
    ScvaFlangerParameter parameter{};
    return (type_ == ScvaComplexEffectType::stereoChorus && slot == 6U)
               ? false
               : mapFlangerSlot(slot, parameter) &&
           std::get<ScvaFlangerProcessor>(processor_).setParameter(
               parameter, rawValue);
  }
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan) {
    ScvaModulationParameter parameter{};
    return mapModulationSlot(slot, parameter) &&
           std::get<ScvaModulationProcessor>(processor_).setParameter(
               parameter, rawValue);
  }
  if (type_ == ScvaComplexEffectType::spectrum) {
    if (slot < 9U)
      return std::get<ScvaSpectrumProcessor>(processor_).setParameter(
          static_cast<ScvaSpectrumParameter>(slot - 1U), rawValue);
    if (slot == 9U)
      return std::get<ScvaSpectrumProcessor>(processor_).setParameter(
          ScvaSpectrumParameter::width, rawValue);
    if (slot == 19U)
      return std::get<ScvaSpectrumProcessor>(processor_).setParameter(
          ScvaSpectrumParameter::pan, rawValue);
    if (slot == 20U)
      return std::get<ScvaSpectrumProcessor>(processor_).setParameter(
          ScvaSpectrumParameter::level, rawValue);
  }
  return false;
}

bool ScvaComplexEffects::rawParameterPresent(const std::uint8_t slot) const noexcept {
  switch (type_) {
    case ScvaComplexEffectType::stereoEq:
      return (slot >= 1U && slot <= 10U) || slot == 20U;
    case ScvaComplexEffectType::enhancer:
      return slot == 1U || slot == 2U || (slot >= 17U && slot <= 18U) ||
             slot == 20U;
    case ScvaComplexEffectType::stereoDelay:
      return slot == 1U || slot == 2U || (slot >= 3U && slot <= 6U) ||
             slot == 8U || slot == 16U || (slot >= 17U && slot <= 18U) ||
             slot == 20U;
    case ScvaComplexEffectType::stereoFlanger:
      return slot == 1U || slot == 2U || (slot >= 3U && slot <= 7U) ||
             slot == 16U || (slot >= 17U && slot <= 18U) || slot == 20U;
    case ScvaComplexEffectType::stereoChorus:
      return slot == 1U || slot == 2U || (slot >= 3U && slot <= 5U) ||
             slot == 7U || slot == 16U || (slot >= 17U && slot <= 18U) ||
             slot == 20U;
    case ScvaComplexEffectType::tremolo:
    case ScvaComplexEffectType::autoPan:
      return slot == 1U || slot == 2U || slot == 3U || slot == 17U ||
             slot == 18U || slot == 20U;
    case ScvaComplexEffectType::spectrum:
      return (slot >= 1U && slot <= 9U) || slot == 19U || slot == 20U;
    case ScvaComplexEffectType::bypass:
      return false;
  }
  return false;
}

std::size_t ScvaComplexEffects::rawParameterCount() const noexcept {
  std::size_t count = 0U;
  for (std::uint8_t slot = 1U; slot <= 20U; ++slot)
    count += rawParameterPresent(slot) ? 1U : 0U;
  return count;
}

std::uint8_t ScvaComplexEffects::rawParameterSlotAt(
    const std::size_t parameterIndex) const noexcept {
  std::size_t index = 0U;
  for (std::uint8_t slot = 1U; slot <= 20U; ++slot) {
    if (!rawParameterPresent(slot))
      continue;
    if (index == parameterIndex)
      return slot;
    ++index;
  }
  return 0U;
}

std::uint8_t ScvaComplexEffects::rawParameter(
    const std::uint8_t slot) const noexcept {
  if (type_ == ScvaComplexEffectType::stereoEq) {
    const auto& p = std::get<ScvaStereoEqProcessor>(processor_).parameters();
    switch (slot) {
      case 1U: return p.lowFrequency;
      case 2U: return p.lowGain;
      case 3U: return p.highFrequency;
      case 4U: return p.highGain;
      case 5U: return p.mid1Frequency;
      case 6U: return p.mid1Q;
      case 7U: return p.mid1Gain;
      case 8U: return p.mid2Frequency;
      case 9U: return p.mid2Q;
      case 10U: return p.mid2Gain;
      case 20U: return p.level;
      default: return 0U;
    }
  }
  if (type_ == ScvaComplexEffectType::enhancer) {
    const auto& p = std::get<ScvaEnhancerProcessor>(processor_).parameters();
    switch (slot) {
      case 1U: return p.sensitivity;
      case 2U: return p.mix;
      case 17U: return p.lowEqGain;
      case 18U: return p.highEqGain;
      case 20U: return p.level;
      default: return 0U;
    }
  }
  if (type_ == ScvaComplexEffectType::stereoDelay) {
    const auto& p = std::get<ScvaStereoDelayProcessor>(processor_).parameters();
    switch (slot) {
      case 1U: return p.leftTime;
      case 2U: return p.rightTime;
      case 3U: return p.feedback;
      case 4U: return p.feedbackMode;
      case 5U: return p.phaseLeft;
      case 6U: return p.phaseRight;
      case 8U: return p.hfDamp;
      case 16U: return p.balance;
      case 17U: return p.eqLowGain;
      case 18U: return p.eqHighGain;
      case 20U: return p.level;
      default: return 0U;
    }
  }
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus) {
    const auto& p = std::get<ScvaFlangerProcessor>(processor_).parameters();
    switch (slot) {
      case 1U: return p.preFilter;
      case 2U: return p.cutoff;
      case 3U: return p.preDelay;
      case 4U: return p.rate;
      case 5U: return p.depth;
      case 6U: return type_ == ScvaComplexEffectType::stereoChorus
                         ? 0U
                         : p.feedback;
      case 7U: return p.phase;
      case 16U: return p.balance;
      case 17U: return p.lowEqGain;
      case 18U: return p.highEqGain;
      case 20U: return p.level;
      default: return 0U;
    }
  }
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan) {
    const auto& p = std::get<ScvaModulationProcessor>(processor_).parameters();
    switch (slot) {
      case 1U: return p.wave;
      case 2U: return p.rate;
      case 3U: return p.depth;
      case 17U: return p.lowEqGain;
      case 18U: return p.highEqGain;
      case 20U: return p.level;
      default: return 0U;
    }
  }
  if (type_ == ScvaComplexEffectType::spectrum) {
    const auto& p = std::get<ScvaSpectrumProcessor>(processor_).parameters();
    if (slot >= 1U && slot <= 8U) return p.bandGain[slot - 1U];
    if (slot == 9U) return p.width;
    if (slot == 19U) return p.pan;
    if (slot == 20U) return p.level;
  }
  return 0U;
}

bool ScvaComplexEffects::scheduleRawParameter(
    const std::uint8_t slot, const std::uint8_t rawValue) noexcept {
  if (type_ == ScvaComplexEffectType::stereoEq) {
    auto& processor = std::get<ScvaStereoEqProcessor>(processor_);
    if (slot == 1U)
      return processor.scheduleParameter(ScvaStereoEqParameter::lowFrequency,
                                         rawValue);
    if (slot == 2U)
      return processor.scheduleParameter(ScvaStereoEqParameter::lowGain,
                                         rawValue);
    if (slot == 4U)
      return processor.scheduleParameter(ScvaStereoEqParameter::highGain,
                                         rawValue);
    if (slot == 3U)
      return processor.scheduleParameter(ScvaStereoEqParameter::highFrequency,
                                         rawValue);
    if (slot == 5U)
      return processor.scheduleParameter(ScvaStereoEqParameter::mid1Frequency,
                                         rawValue);
    if (slot == 6U)
      return processor.scheduleParameter(ScvaStereoEqParameter::mid1Q, rawValue);
    if (slot == 7U)
      return processor.scheduleParameter(ScvaStereoEqParameter::mid1Gain, rawValue);
    if (slot == 8U)
      return processor.scheduleParameter(ScvaStereoEqParameter::mid2Frequency,
                                         rawValue);
    if (slot == 9U)
      return processor.scheduleParameter(ScvaStereoEqParameter::mid2Q, rawValue);
    if (slot == 10U)
      return processor.scheduleParameter(ScvaStereoEqParameter::mid2Gain,
                                         rawValue);
    return slot == 20U && processor.scheduleParameter(
      ScvaStereoEqParameter::level, rawValue);
  }
  if (type_ == ScvaComplexEffectType::enhancer) {
    ScvaEnhancerParameter parameter{};
    return mapEnhancerSlot(slot, parameter) &&
           std::get<ScvaEnhancerProcessor>(processor_).scheduleParameter(
               parameter, rawValue);
  }
  if (type_ == ScvaComplexEffectType::stereoDelay) {
    ScvaStereoDelayParameter parameter{};
    return mapStereoDelaySlot(slot, parameter) &&
           std::get<ScvaStereoDelayProcessor>(processor_).scheduleParameter(
               parameter, rawValue);
  }
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus) {
    ScvaFlangerParameter parameter{};
    return (type_ == ScvaComplexEffectType::stereoChorus && slot == 6U)
               ? false
               : mapFlangerSlot(slot, parameter) &&
           std::get<ScvaFlangerProcessor>(processor_).scheduleParameter(
               parameter, rawValue);
  }
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan) {
    ScvaModulationParameter parameter{};
    return mapModulationSlot(slot, parameter) &&
           std::get<ScvaModulationProcessor>(processor_).scheduleParameter(
               parameter, rawValue);
  }
  if (type_ == ScvaComplexEffectType::spectrum) {
    if (slot < 9U)
      return std::get<ScvaSpectrumProcessor>(processor_).scheduleParameter(
          static_cast<ScvaSpectrumParameter>(slot - 1U), rawValue);
    if (slot == 9U)
      return std::get<ScvaSpectrumProcessor>(processor_).scheduleParameter(
          ScvaSpectrumParameter::width, rawValue);
    if (slot == 19U)
      return std::get<ScvaSpectrumProcessor>(processor_).scheduleParameter(
          ScvaSpectrumParameter::pan, rawValue);
    if (slot == 20U)
      return std::get<ScvaSpectrumProcessor>(processor_).scheduleParameter(
          ScvaSpectrumParameter::level, rawValue);
  }
  return false;
}

std::size_t ScvaComplexEffects::scheduledParameterCount() const noexcept {
  return std::visit(
      [](const auto& processor) noexcept -> std::size_t {
        using ProcessorType = std::decay_t<decltype(processor)>;
        if constexpr (std::is_same_v<ProcessorType, std::monostate>)
          return 0U;
        else
          return processor.scheduledParameterCount();
      },
      processor_);
}

void ScvaComplexEffects::cancelScheduledParameters() noexcept {
  std::visit([](auto& processor) noexcept {
    using ProcessorType = std::decay_t<decltype(processor)>;
    if constexpr (!std::is_same_v<ProcessorType, std::monostate>) {
      processor.cancelScheduledParameters();
    }
  }, processor_);
}

std::size_t ScvaComplexEffects::stateSize() const noexcept {
  if (type_ == ScvaComplexEffectType::stereoEq)
    return std::get<ScvaStereoEqProcessor>(processor_).stateSize();
  if (type_ == ScvaComplexEffectType::enhancer)
    return std::get<ScvaEnhancerProcessor>(processor_).stateSize();
  if (type_ == ScvaComplexEffectType::stereoDelay)
    return std::get<ScvaStereoDelayProcessor>(processor_).stateSize();
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus)
    return std::get<ScvaFlangerProcessor>(processor_).stateSize();
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan)
    return std::get<ScvaModulationProcessor>(processor_).stateSize();
  if (type_ == ScvaComplexEffectType::spectrum)
    return std::get<ScvaSpectrumProcessor>(processor_).stateSize();
  return 0U;
}

bool ScvaComplexEffects::serializeState(
    const std::span<std::byte> output) const noexcept {
  if (type_ == ScvaComplexEffectType::stereoEq)
    return std::get<ScvaStereoEqProcessor>(processor_).serializeState(output);
  if (type_ == ScvaComplexEffectType::enhancer)
    return std::get<ScvaEnhancerProcessor>(processor_).serializeState(output);
  if (type_ == ScvaComplexEffectType::stereoDelay)
    return std::get<ScvaStereoDelayProcessor>(processor_).serializeState(output);
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus)
    return std::get<ScvaFlangerProcessor>(processor_).serializeState(output);
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan)
    return std::get<ScvaModulationProcessor>(processor_).serializeState(output);
  if (type_ == ScvaComplexEffectType::spectrum)
    return std::get<ScvaSpectrumProcessor>(processor_).serializeState(output);
  return false;
}

bool ScvaComplexEffects::deserializeState(
    const std::span<const std::byte> input) noexcept {
  if (type_ == ScvaComplexEffectType::stereoEq)
    return std::get<ScvaStereoEqProcessor>(processor_).deserializeState(input);
  if (type_ == ScvaComplexEffectType::enhancer)
    return std::get<ScvaEnhancerProcessor>(processor_).deserializeState(input);
  if (type_ == ScvaComplexEffectType::stereoDelay)
    return std::get<ScvaStereoDelayProcessor>(processor_).deserializeState(input);
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus)
    return std::get<ScvaFlangerProcessor>(processor_).deserializeState(input);
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan)
    return std::get<ScvaModulationProcessor>(processor_).deserializeState(input);
  if (type_ == ScvaComplexEffectType::spectrum)
    return std::get<ScvaSpectrumProcessor>(processor_).deserializeState(input);
  return false;
}

std::size_t ScvaComplexEffects::stateEnvelopeSize() const noexcept {
  return stateEnvelopeHeaderBytes + stateSize();
}

bool ScvaComplexEffects::serializeStateEnvelope(
    const std::span<std::byte> output) const noexcept {
  const auto payloadBytes = stateSize();
  if (output.size() < stateEnvelopeHeaderBytes + payloadBytes)
    return false;
  writeU32(output, 0U, stateEnvelopeMagic);
  writeU32(output, 4U, stateEnvelopeVersion);
  writeU32(output, 8U, static_cast<std::uint32_t>(type_));
  writeU32(output, 12U, static_cast<std::uint32_t>(payloadBytes));
  if (payloadBytes == 0U)
    return type_ == ScvaComplexEffectType::bypass;
  return serializeState(output.subspan(stateEnvelopeHeaderBytes, payloadBytes));
}

bool ScvaComplexEffects::deserializeStateEnvelope(
    const std::span<const std::byte> input) noexcept {
  if (input.size() < stateEnvelopeHeaderBytes ||
      readU32(input, 0U) != stateEnvelopeMagic ||
      readU32(input, 4U) != stateEnvelopeVersion)
    return false;
  const auto typeValue = readU32(input, 8U);
  const auto payloadBytes = static_cast<std::size_t>(readU32(input, 12U));
  if (!validEnvelopeType(typeValue) ||
      payloadBytes > input.size() - stateEnvelopeHeaderBytes)
    return false;

  ScvaComplexEffects candidate;
  candidate.selectFreshDefault(static_cast<ScvaComplexEffectType>(typeValue));
  if (payloadBytes != 0U) {
    if (!candidate.deserializeState(
            input.subspan(stateEnvelopeHeaderBytes, payloadBytes)))
      return false;
  } else if (candidate.type_ != ScvaComplexEffectType::bypass) {
    return false;
  }

  type_ = candidate.type_;
  processor_ = std::move(candidate.processor_);
  return true;
}

ScvaEnhancerStereoSample ScvaComplexEffects::process(
    const ScvaEnhancerStereoSample input) noexcept {
  if (type_ == ScvaComplexEffectType::stereoEq) {
    const auto output = std::get<ScvaStereoEqProcessor>(processor_).process({
      input.left, input.right,
    });
    return {output.left, output.right};
  }
  if (type_ == ScvaComplexEffectType::enhancer) {
    return std::get<ScvaEnhancerProcessor>(processor_).process(input);
  }
  if (type_ == ScvaComplexEffectType::stereoDelay) {
    return std::get<ScvaStereoDelayProcessor>(processor_).process(input);
  }
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus) {
    return std::get<ScvaFlangerProcessor>(processor_).process(input);
  }
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan) {
    return std::get<ScvaModulationProcessor>(processor_).process(input);
  }
  if (type_ == ScvaComplexEffectType::spectrum) {
    const auto output = std::get<ScvaSpectrumProcessor>(processor_).process({
        input.left, input.right,
    });
    return {output.left, output.right};
  }
  return input;
}

ScvaEnhancerStereoSample ScvaComplexEffects::processWithControllerOverride(
    const ScvaEnhancerStereoSample input, const std::uint8_t sourceValue,
    const std::uint8_t depth) noexcept {
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus) {
    const auto& parameters = std::get<ScvaFlangerProcessor>(processor_).parameters();
    const auto target = gehenna_scva_efx_controller_target(
        parameters.rate, sourceValue, depth);
    return std::get<ScvaFlangerProcessor>(processor_)
        .processWithRateOverride(input, target);
  }
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan) {
    const auto& parameters = std::get<ScvaModulationProcessor>(processor_).parameters();
    const auto target = gehenna_scva_efx_controller_target(
        parameters.rate, sourceValue, depth);
    return std::get<ScvaModulationProcessor>(processor_)
        .processWithRateOverride(input, target);
  }
  if (type_ == ScvaComplexEffectType::spectrum) {
    const auto& parameters = std::get<ScvaSpectrumProcessor>(processor_).parameters();
    const auto target = gehenna_scva_efx_controller_target(
        parameters.pan, sourceValue, depth);
    const auto output = std::get<ScvaSpectrumProcessor>(processor_)
        .processWithPanOverride({input.left, input.right}, target);
    return {output.left, output.right};
  }
  if (type_ == ScvaComplexEffectType::stereoDelay) {
    const auto& parameters =
        std::get<ScvaStereoDelayProcessor>(processor_).parameters();
    const auto target = gehenna_scva_efx_controller_target_range(
        parameters.feedback, sourceValue, depth, 15U, 113U);
    return std::get<ScvaStereoDelayProcessor>(processor_)
        .processWithFeedbackOverride(input, target);
  }
  if (type_ == ScvaComplexEffectType::enhancer) {
    const auto& parameters = std::get<ScvaEnhancerProcessor>(processor_).parameters();
    const auto target = gehenna_scva_efx_controller_target(
        parameters.sensitivity, sourceValue, depth);
    return std::get<ScvaEnhancerProcessor>(processor_)
        .processWithSensitivityOverride(input, target);
  }
  return process(input);
}

ScvaEnhancerStereoSample ScvaComplexEffects::processWithControllerOverrides(
    const ScvaEnhancerStereoSample input, const std::uint8_t firstSourceValue,
    const std::uint8_t firstDepth, const std::uint8_t secondSourceValue,
    const std::uint8_t secondDepth) noexcept {
  const auto reduce = [](const std::uint8_t base,
                         const std::uint8_t sourceValue,
                         const std::uint8_t depth) noexcept {
    return gehenna_scva_efx_controller_target(base, sourceValue, depth);
  };
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus) {
    const auto& parameters =
        std::get<ScvaFlangerProcessor>(processor_).parameters();
    const auto first = reduce(parameters.rate, firstSourceValue, firstDepth);
    const auto second = reduce(first, secondSourceValue, secondDepth);
    return std::get<ScvaFlangerProcessor>(processor_)
        .processWithRateOverride(input, second);
  }
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan) {
    const auto& parameters =
        std::get<ScvaModulationProcessor>(processor_).parameters();
    const auto first = reduce(parameters.rate, firstSourceValue, firstDepth);
    const auto second = reduce(first, secondSourceValue, secondDepth);
    return std::get<ScvaModulationProcessor>(processor_)
        .processWithRateOverride(input, second);
  }
  if (type_ == ScvaComplexEffectType::spectrum) {
    const auto& parameters =
        std::get<ScvaSpectrumProcessor>(processor_).parameters();
    const auto first = reduce(parameters.pan, firstSourceValue, firstDepth);
    const auto second = reduce(first, secondSourceValue, secondDepth);
    const auto output = std::get<ScvaSpectrumProcessor>(processor_)
        .processWithPanOverride({input.left, input.right}, second);
    return {output.left, output.right};
  }
  if (type_ == ScvaComplexEffectType::stereoDelay) {
    const auto& parameters =
        std::get<ScvaStereoDelayProcessor>(processor_).parameters();
    const auto first = gehenna_scva_efx_controller_target_range(
        parameters.feedback, firstSourceValue, firstDepth, 15U, 113U);
    const auto second = gehenna_scva_efx_controller_target_range(
        first, secondSourceValue, secondDepth, 15U, 113U);
    return std::get<ScvaStereoDelayProcessor>(processor_)
        .processWithFeedbackOverride(input, second);
  }
  if (type_ == ScvaComplexEffectType::enhancer) {
    const auto& parameters =
        std::get<ScvaEnhancerProcessor>(processor_).parameters();
    const auto first = reduce(parameters.sensitivity, firstSourceValue,
                              firstDepth);
    const auto second = reduce(first, secondSourceValue, secondDepth);
    return std::get<ScvaEnhancerProcessor>(processor_)
        .processWithSensitivityOverride(input, second);
  }
  return process(input);
}

ScvaEnhancerStereoSample ScvaComplexEffects::processWithLevelOverride(
    const ScvaEnhancerStereoSample input,
    const std::uint8_t rawLevel) noexcept {
  if (type_ == ScvaComplexEffectType::stereoEq) {
    const auto output = std::get<ScvaStereoEqProcessor>(processor_)
        .processWithLevelOverride({input.left, input.right}, rawLevel);
    return {output.left, output.right};
  }
  if (type_ == ScvaComplexEffectType::enhancer)
    return std::get<ScvaEnhancerProcessor>(processor_)
        .processWithLevelOverride(input, rawLevel);
  if (type_ == ScvaComplexEffectType::stereoDelay)
    return std::get<ScvaStereoDelayProcessor>(processor_)
        .processWithLevelOverride(input, rawLevel);
  if (type_ == ScvaComplexEffectType::stereoFlanger ||
      type_ == ScvaComplexEffectType::stereoChorus)
    return std::get<ScvaFlangerProcessor>(processor_)
        .processWithLevelOverride(input, rawLevel);
  if (type_ == ScvaComplexEffectType::tremolo ||
      type_ == ScvaComplexEffectType::autoPan)
    return std::get<ScvaModulationProcessor>(processor_)
        .processWithLevelOverride(input, rawLevel);
  if (type_ == ScvaComplexEffectType::spectrum) {
    const auto output = std::get<ScvaSpectrumProcessor>(processor_)
        .processWithLevelOverride({input.left, input.right}, rawLevel);
    return {output.left, output.right};
  }
  return input;
}

} // namespace gehenna::adel::efx
