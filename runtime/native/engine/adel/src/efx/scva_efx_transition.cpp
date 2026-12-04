#include "gehenna/adel/efx/scva_efx_transition.h"
#include "gehenna/adel/efx/scva_complex_effects.h"

#include <cstddef>
#include <span>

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

[[nodiscard]] bool validStage(const std::uint8_t value) noexcept {
  return value <= static_cast<std::uint8_t>(ScvaEfxTransitionStage::targetMuted);
}

} // namespace

ScvaEfxTypeTransition::ScvaEfxTypeTransition(
    const std::uint8_t liveAlgorithm) noexcept {
  reset(liveAlgorithm);
}

void ScvaEfxTypeTransition::reset(const std::uint8_t liveAlgorithm) noexcept {
  const auto normalizedLiveAlgorithm =
      liveAlgorithm <= maximumAlgorithm ? liveAlgorithm : std::uint8_t{0U};
  state_ = {
    normalizedLiveAlgorithm,
    normalizedLiveAlgorithm,
    restoredWetCoefficientBits,
    ScvaEfxTransitionStage::stable,
    false,
  };
  samplesSinceRequest_ = 0U;
  retargetedWhileMuted_ = false;
}

ScvaEfxTransitionRequestResult ScvaEfxTypeTransition::request(
    const std::uint8_t targetAlgorithm) noexcept {
  if (targetAlgorithm > maximumAlgorithm)
    return ScvaEfxTransitionRequestResult::invalidTarget;
  if (!state_.active) {
    if (targetAlgorithm == state_.liveAlgorithm) {
      return ScvaEfxTransitionRequestResult::noChange;
    }
    state_.targetAlgorithm = targetAlgorithm;
    state_.active = true;
    samplesSinceRequest_ = 0U;
    retargetedWhileMuted_ = false;
    return ScvaEfxTransitionRequestResult::started;
  }

  if (state_.stage == ScvaEfxTransitionStage::targetMuted) {
    if (targetAlgorithm == state_.liveAlgorithm) {
      return ScvaEfxTransitionRequestResult::noChange;
    }
    state_.targetAlgorithm = targetAlgorithm;
    samplesSinceRequest_ = 0U;
    retargetedWhileMuted_ = true;
    return ScvaEfxTransitionRequestResult::restartedWhileMuted;
  }

  if (targetAlgorithm == state_.targetAlgorithm) {
    return ScvaEfxTransitionRequestResult::noChange;
  }
  state_.targetAlgorithm = targetAlgorithm;
  return ScvaEfxTransitionRequestResult::replacedPendingTarget;
}

ScvaEfxTransitionEvent ScvaEfxTypeTransition::completeSample() noexcept {
  if (!state_.active) return ScvaEfxTransitionEvent::none;
  ++samplesSinceRequest_;
  if (retargetedWhileMuted_) {
    switch (samplesSinceRequest_) {
      case mutedRetargetTemporaryBoundarySamples:
        state_.liveAlgorithm = temporaryAlgorithm;
        state_.stage = ScvaEfxTransitionStage::temporaryAlgorithm;
        return ScvaEfxTransitionEvent::temporaryAlgorithmSelected;
      case mutedRetargetTargetBoundarySamples:
        state_.liveAlgorithm = state_.targetAlgorithm;
        state_.stage = ScvaEfxTransitionStage::targetMuted;
        return ScvaEfxTransitionEvent::targetProgramSelected;
      case mutedRetargetRestoreBoundarySamples:
        state_.wetCoefficientBits = restoredWetCoefficientBits;
        state_.stage = ScvaEfxTransitionStage::stable;
        state_.active = false;
        retargetedWhileMuted_ = false;
        return ScvaEfxTransitionEvent::wetRestored;
      default:
        return ScvaEfxTransitionEvent::none;
    }
  }
  switch (samplesSinceRequest_) {
    case wetMuteBoundarySamples:
      state_.wetCoefficientBits = mutedWetCoefficientBits;
      state_.stage = ScvaEfxTransitionStage::sourceMuted;
      return ScvaEfxTransitionEvent::wetMuted;
    case temporaryAlgorithmBoundarySamples:
      state_.liveAlgorithm = temporaryAlgorithm;
      state_.stage = ScvaEfxTransitionStage::temporaryAlgorithm;
      return ScvaEfxTransitionEvent::temporaryAlgorithmSelected;
    case targetProgramBoundarySamples:
      state_.liveAlgorithm = state_.targetAlgorithm;
      state_.stage = ScvaEfxTransitionStage::targetMuted;
      return ScvaEfxTransitionEvent::targetProgramSelected;
    case wetRestoreBoundarySamples:
      state_.wetCoefficientBits = restoredWetCoefficientBits;
      state_.stage = ScvaEfxTransitionStage::stable;
      state_.active = false;
      retargetedWhileMuted_ = false;
      return ScvaEfxTransitionEvent::wetRestored;
    default:
      return ScvaEfxTransitionEvent::none;
  }
}

ScvaEfxTransitionRequestResult ScvaEfxTypeTransition::requestRawType(
    const std::uint8_t typeMsb, const std::uint8_t typeLsb) noexcept {
  std::uint8_t algorithm{};
  if (!algorithmForRawType(typeMsb, typeLsb, &algorithm))
    return ScvaEfxTransitionRequestResult::invalidRawType;
  return request(algorithm);
}

bool ScvaEfxTypeTransition::rawTypeForAlgorithm(
    const std::uint8_t algorithm, std::uint8_t* typeMsb,
    std::uint8_t* typeLsb) noexcept {
  if (algorithm > maximumAlgorithm)
    return false;
  return ScvaComplexEffects::rawTypeFor(
      static_cast<ScvaComplexEffectType>(algorithm), typeMsb, typeLsb);
}

bool ScvaEfxTypeTransition::algorithmForRawType(
    const std::uint8_t typeMsb, const std::uint8_t typeLsb,
    std::uint8_t* algorithm) noexcept {
  if (algorithm == nullptr)
    return false;
  for (std::uint8_t candidate = 0U; candidate <= maximumAlgorithm;
       ++candidate) {
    std::uint8_t candidateMsb{};
    std::uint8_t candidateLsb{};
    if (!rawTypeForAlgorithm(candidate, &candidateMsb, &candidateLsb) ||
        candidateMsb != typeMsb || candidateLsb != typeLsb)
      continue;
    *algorithm = candidate;
    return true;
  }
  return false;
}

bool ScvaEfxTypeTransition::liveRawType(
    std::uint8_t* typeMsb, std::uint8_t* typeLsb) const noexcept {
  return rawTypeForAlgorithm(state_.liveAlgorithm, typeMsb, typeLsb);
}

bool ScvaEfxTypeTransition::targetRawType(
    std::uint8_t* typeMsb, std::uint8_t* typeLsb) const noexcept {
  return rawTypeForAlgorithm(state_.targetAlgorithm, typeMsb, typeLsb);
}

bool ScvaEfxTypeTransition::serializeState(
    const std::span<std::byte> output) const noexcept {
  if (output.size() < stateSizeBytes)
    return false;
  writeU32(output, 0U, stateMagic);
  writeU32(output, 4U, stateVersion);
  output[8U] = static_cast<std::byte>(state_.liveAlgorithm);
  output[9U] = static_cast<std::byte>(state_.targetAlgorithm);
  output[10U] = static_cast<std::byte>(state_.stage);
  output[11U] = static_cast<std::byte>(state_.active ? 1U : 0U);
  output[12U] = static_cast<std::byte>(retargetedWhileMuted_ ? 1U : 0U);
  output[13U] = std::byte{0};
  output[14U] = std::byte{0};
  output[15U] = std::byte{0};
  writeU32(output, 16U, state_.wetCoefficientBits);
  writeU32(output, 20U, samplesSinceRequest_);
  return true;
}

bool ScvaEfxTypeTransition::deserializeState(
    const std::span<const std::byte> input) noexcept {
  if (input.size() < stateSizeBytes ||
      readU32(input, 0U) != stateMagic ||
      readU32(input, 4U) != stateVersion)
    return false;
  if (std::to_integer<std::uint8_t>(input[13U]) != 0U ||
      std::to_integer<std::uint8_t>(input[14U]) != 0U ||
      std::to_integer<std::uint8_t>(input[15U]) != 0U)
    return false;

  const auto liveAlgorithm = std::to_integer<std::uint8_t>(input[8U]);
  const auto targetAlgorithm = std::to_integer<std::uint8_t>(input[9U]);
  const auto stageValue = std::to_integer<std::uint8_t>(input[10U]);
  const auto activeValue = std::to_integer<std::uint8_t>(input[11U]);
  const auto retargetedValue = std::to_integer<std::uint8_t>(input[12U]);
  const auto wetCoefficientBits = readU32(input, 16U);
  if (liveAlgorithm > maximumAlgorithm || targetAlgorithm > maximumAlgorithm ||
      !validStage(stageValue) || activeValue > 1U || retargetedValue > 1U ||
      (wetCoefficientBits != mutedWetCoefficientBits &&
       wetCoefficientBits != restoredWetCoefficientBits))
    return false;

  ScvaEfxTransitionState candidateState{
      liveAlgorithm,
      targetAlgorithm,
      wetCoefficientBits,
      static_cast<ScvaEfxTransitionStage>(stageValue),
      activeValue != 0U,
  };
  const auto candidateSamplesSinceRequest = readU32(input, 20U);
  const auto candidateRetargeted = retargetedValue != 0U;
  /* The stable state is the only inactive state emitted by this controller;
   * accepting any other combination would manufacture an impossible runtime
   * state that the C11 oracle never produces. */
  if (!candidateState.active &&
      (candidateState.stage != ScvaEfxTransitionStage::stable ||
       candidateState.liveAlgorithm != candidateState.targetAlgorithm ||
       candidateState.wetCoefficientBits != restoredWetCoefficientBits ||
       candidateRetargeted || candidateSamplesSinceRequest != 0U))
    return false;
  state_ = candidateState;
  samplesSinceRequest_ = candidateSamplesSinceRequest;
  retargetedWhileMuted_ = candidateRetargeted;
  return true;
}

} // namespace gehenna::adel::efx
