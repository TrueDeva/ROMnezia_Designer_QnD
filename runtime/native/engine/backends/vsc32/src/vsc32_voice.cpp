#include "gehenna/adel/backends/vsc32_voice.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>

#include "generated/vsc32_native_lookup_tables.inc"
#include "generated/vsc32_native_tva_tables.inc"
#include "generated/vsc32_native_lfo_tables.inc"
#include "generated/vsc32_native_lfo_period_table.inc"
#include "generated/vsc32_native_lfo_phase_table.inc"
#include "generated/vsc32_native_lfo_pitch_table.inc"
#include "generated/vsc32_native_tvf_gain_tables.inc"
#include "generated/vsc32_native_tvf_base_tables.inc"

namespace gehenna::adel::backends {
namespace {

float tenthPowerComplement(const float counter,
                           const float scale,
                           const float base,
                           const float target) noexcept {
  auto retained = 1.0 - (static_cast<double>(counter) + 1.0) *
      static_cast<double>(scale);
  // B1BD5 uses FST, not FSTP, at r and its fifth power: store float32 for
  // the next multiplicands while retaining the wider accumulator. Do not
  // round every multiply or regroup this into pow().
  const auto storedR = static_cast<float>(retained);
  for (unsigned power=1U; power<5U; ++power)
    retained *= static_cast<double>(storedR);
  const auto storedFifth = static_cast<float>(retained);
  const auto storedTenth = static_cast<float>(
      retained * static_cast<double>(storedFifth));
  const auto complement = static_cast<float>(1.0 -
      static_cast<double>(storedTenth));
  return static_cast<float>(static_cast<double>(complement) *
      static_cast<double>(base) + static_cast<double>(target));
}

std::int32_t saturateTvf20(const std::int64_t value) noexcept {
  return static_cast<std::int32_t>(std::clamp<std::int64_t>(
      value, -0x80000LL, 0x7ffffLL));
}

std::int32_t tvfRoundedProduct(const std::int32_t value,
                               const std::int32_t coefficient,
                               const unsigned shift) noexcept {
  const auto product = static_cast<std::int64_t>(value) * coefficient;
  const auto rounded = product >> shift;
  const auto guard = (product >> (shift - 1U)) & 1LL;
  return static_cast<std::int32_t>(rounded + guard);
}

} // namespace

const Vsc32NativeLookupTables& vsc32NativeLookupTables() noexcept {
  static const Vsc32NativeLookupTables tables{
    vsc32NativeTablesDetail::tvfBase,
    vsc32NativeTablesDetail::tvfScale,
    vsc32NativeTablesDetail::tvaCurve,
    vsc32NativeTablesDetail::tvfModulationMap,
    5U,
    vsc32NativeTvaTablesDetail::tvaIndex,
    vsc32NativeTvaTablesDetail::tvaDurationCurve,
    vsc32NativeTvaTablesDetail::tvaAttackMap1,
    vsc32NativeTvaTablesDetail::tvaAttackMap4,
    vsc32NativeTvaTablesDetail::tvaReleaseMap1,
    vsc32NativeTvaTablesDetail::tvaReleaseMap4,
    vsc32NativeTvfGainTablesDetail::tvfGainMap,
    vsc32NativeTvfGainTablesDetail::tvfGainModulationMap,
    vsc32NativeTvfGainTablesDetail::tvfGainCurve,
  };
  return tables;
}

void Vsc32TvaStage::configure(
    const Vsc32TvaParameters& parameters,
    const std::array<float, 5U>& linearSteps,
    const std::array<float, 5U>& curveScales,
    const std::array<float, 5U>& curveBases,
    const float lfoScale) noexcept {
  parameters_ = parameters;
  configuredLinearSteps_ = linearSteps;
  configuredCurveScales_ = curveScales;
  configuredCurveBases_ = curveBases;
  runtime_ = {};
  runtime_.linearSteps = linearSteps;
  runtime_.curveScales = curveScales;
  runtime_.curveBases = curveBases;
  runtime_.lfoScale = lfoScale;
  runtime_.current = parameters.targets[0];
}

void Vsc32TvaStage::reset() noexcept {
  runtime_.stageIndex = 0U;
  runtime_.stageCounter = 0U;
  runtime_.current = parameters_.targets[0];
  runtime_.linearSteps = configuredLinearSteps_;
  runtime_.curveScales = configuredCurveScales_;
  runtime_.curveBases = configuredCurveBases_;
  runtime_.releaseStart = 0.0F;
  runtime_.releaseDuration = 1U;
  runtime_.releaseGate = false;
  runtime_.completion = false;
}

void Vsc32TvaStage::beginRelease() noexcept {
  if (runtime_.completion) return;
  runtime_.stageIndex = 4U;
  runtime_.stageCounter = 0U;
  // FUN_001B0813's command-2 branch stores the CURRENT reached value as the
  // release target, then sets its curve delta and linear slope to -current.
  // In particular, an early note-off must not return to the sustain target.
  const auto duration = std::max<std::uint16_t>(1U, parameters_.durations[4]);
  runtime_.releaseStart = runtime_.current;
  runtime_.releaseDuration = duration;
  runtime_.linearSteps[4] = -runtime_.current / static_cast<float>(duration);
  runtime_.curveScales[4] = 1.0F / static_cast<float>(duration);
  runtime_.curveBases[4] = -runtime_.current;
  runtime_.releaseGate = false;
}

void Vsc32TvaStage::step() noexcept {
  if (runtime_.completion) return;
  const auto stage = std::min<std::uint8_t>(runtime_.stageIndex, 4U);
  // B1BD5 compares the PRE-update counter. The boundary call only selects
  // the next target; it does not evaluate another recurrence at duration+1.
  // At sustain (+0xCC != 0), both recurrence and stage clock are frozen.
  if (runtime_.releaseGate) return;
  const auto duration = stage == 4U ? runtime_.releaseDuration
                                    : parameters_.durations[stage];
  if (runtime_.stageCounter != duration) {
    const auto curved = (parameters_.shapeMask & (1U << (stage & 31U))) != 0U;
    if (curved)
      runtime_.current = tenthPowerComplement(
          static_cast<float>(runtime_.stageCounter),
          runtime_.curveScales[stage], runtime_.curveBases[stage],
          stage == 4U ? runtime_.releaseStart : parameters_.targets[stage]);
    else
      runtime_.current += runtime_.linearSteps[stage];
    ++runtime_.stageCounter;
    return;
  }
  runtime_.stageCounter = 0U;
  const auto next = static_cast<std::uint8_t>(stage + 1U);
  if (next < 4U) {
    runtime_.stageIndex = next;
    runtime_.current = parameters_.targets[next];
  } else if (next == 4U) {
    runtime_.stageIndex = 4U;
    runtime_.releaseGate = true;
    runtime_.current = parameters_.targets[4];
    if (parameters_.targets[4] == 0.0F) runtime_.completion = true;
  } else {
    runtime_.completion = true;
  }
}

float Vsc32TvaStage::gain() const noexcept {
  return static_cast<float>((static_cast<double>(runtime_.lfoScale) *
      static_cast<double>(parameters_.lfoDepth) *
      static_cast<double>(parameters_.baseGain) +
      static_cast<double>(parameters_.baseGain)) *
      static_cast<double>(runtime_.current));
}

std::int32_t vsc32TvaFixedGain(const float gain,
                               const float fixedScale) noexcept {
  const auto scaled = gain * fixedScale;
  if (scaled > fixedScale) return 0x7fff;
  // The scalar branch has no visible lower clamp. ftol is represented with
  // toward-zero truncation for the native contract.
  return static_cast<std::int32_t>(std::trunc(scaled));
}

std::int16_t vsc32NativeMixerCoefficient(const float value,
                                        const float multiplyScale) noexcept {
  const double product=double(value)*double(multiplyScale);
  if(product>32767.0) return 32767;
  // FTOL returns an indefinite signed64 integer for invalid/overflow input;
  // its low word is zero. Bound the cast so C++ has no undefined conversion.
  if(!std::isfinite(product) || product < -0x1p63 || product >= 0x1p63) return 0;
  const auto integer=static_cast<std::int64_t>(std::trunc(product));
  return std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(integer));
}

void vsc32NativeTvaGainRampConfigure(Vsc32NativeTvaGainRampState& state,
    const float target, const std::uint16_t quantumFrames) noexcept {
  const auto fixed=vsc32NativeMixerCoefficient(target);
  state.current=state.target;
  state.currentFixed=state.targetFixed;
  state.delta=quantumFrames==0 ? 0.0F : static_cast<float>(
      (double(state.target)-double(target))/double(quantumFrames));
  state.deltaFixed=quantumFrames==0 ? 0 : static_cast<std::int16_t>(
      (int(state.targetFixed)-int(fixed))/int(quantumFrames));
  state.target=target;
  state.targetFixed=fixed;
}

void vsc32NativeTvaGainRampStep(Vsc32NativeTvaGainRampState& state) noexcept {
  state.current=static_cast<float>(double(state.current)-double(state.delta));
  state.currentFixed=static_cast<std::int16_t>(std::clamp(
      int(state.currentFixed)-int(state.deltaFixed),-32768,32767));
}

float vsc32NativeSendLevel(const std::uint8_t partSend,
    const std::uint8_t keySend, const float hostLevel, const bool reverb) noexcept {
  auto retained=double(partSend)*double(keySend)*double(hostLevel)/16384.0;
  if(reverb) retained*=double(0.6000000238418579F);
  return static_cast<float>(retained);
}

std::array<std::int16_t,5U> vsc32NativeMixerCoefficients(
    const std::array<float,5U>& levels) noexcept {
  return {vsc32NativeMixerCoefficient(levels[0],32767.0F),
      vsc32NativeMixerCoefficient(levels[1],32767.0F),
      vsc32NativeMixerCoefficient(levels[2],8191.0F),
      vsc32NativeMixerCoefficient(levels[3],16383.0F),
      vsc32NativeMixerCoefficient(levels[4],16383.0F)};
}

std::uint32_t vsc32LineageTvaDurationFrames(const std::uint8_t selector,
                                            const double sampleRate) noexcept {
  if (!std::isfinite(sampleRate) || sampleRate <= 0.0 || selector == 0U)
    return 0U;
  // The fit is the independently measured Roland lineage contract documented
  // in docs/research/sc88-dry-tva.md. Keep the result integer and bounded so
  // malformed owner selectors cannot create an unbounded voice lifetime.
  constexpr double scale = 0.04732650502216739;
  constexpr double divisor = 18.15;
  const auto seconds = scale * (std::exp2(static_cast<double>(selector) / divisor) - 1.0);
  const auto frames = seconds * sampleRate;
  if (!std::isfinite(frames) || frames <= 0.0) return 1U;
  return static_cast<std::uint32_t>(std::clamp(
      std::llround(frames), 1LL, 0x7fffffffLL));
}

Vsc32TvfEnvelopeState vsc32NativeTvfEnvelopeConfigure(
    const std::array<std::uint16_t, 5U>& durations,
    const std::array<float, 5U>& levels) noexcept {
  Vsc32TvfEnvelopeState state;
  state.durations = durations;
  // ADB90/AFA08 initializes parameter +0x90 to zero and supplies the five
  // source levels at +0x94..+0xA4. B0813 prepares four normal-stage slopes.
  std::copy(levels.begin(), levels.end(), state.targets.begin() + 1U);
  for (std::size_t stage = 0U; stage < 4U; ++stage) {
    if (state.durations[stage] != 0U)
      state.linearSteps[stage] =
          (state.targets[stage + 1U] - state.targets[stage]) /
          static_cast<float>(state.durations[stage]);
  }
  return state;
}

void vsc32NativeTvfEnvelopeBeginRelease(
    Vsc32TvfEnvelopeState& state) noexcept {
  // B0813's command-2 branch starts stage 4 from the live +0x7C value.
  // Unlike TVA, a zero TVF release duration is NOT forced to one; B21AD's
  // pre-update boundary then selects the terminal +0xA4 target immediately.
  state.stageIndex = 4U;
  state.stageCounter = 0U;
  state.completion = false;
  const auto delta = state.targets[5U] - state.current;
  state.linearSteps[4U] = state.durations[4U] == 0U ? delta
      : delta / static_cast<float>(state.durations[4U]);
}

void vsc32NativeTvfEnvelopeStep(Vsc32TvfEnvelopeState& state) noexcept {
  if (state.completion) return;
  const auto stage = std::min<std::uint8_t>(state.stageIndex, 4U);
  if (state.stageCounter == state.durations[stage]) {
    state.stageCounter = 0U;
    const auto next = static_cast<std::uint8_t>(stage + 1U);
    state.stageIndex = next;
    state.current = state.targets[next];
    // Repaired owner bytes at B21FF..B220D prove the stage increment; B2210
    // and B223A distinguish sustain stage 4 from terminal release stage 5.
    if (next == 4U || next == 5U) state.completion = true;
    return;
  }
  state.current += state.linearSteps[stage];
  ++state.stageCounter;
}

std::uint32_t vsc32NativeTvaDurationMilliseconds(
    const std::uint8_t selector, const std::uint8_t modulationSelector,
    const std::span<const std::uint8_t> modulationMap,
    const std::uint8_t keyFollowSelector,
    const std::span<const std::uint16_t> indexTable,
    const std::span<const float> curveTable) noexcept {
  if (selector >= indexTable.size() || curveTable.size() < 256U ||
      modulationMap.size() < 128U)
    return 0U;
  const auto boundedModulationSelector = static_cast<std::size_t>(std::clamp(
      static_cast<int>(modulationSelector), 1, 127));
  if (boundedModulationSelector >= modulationMap.size()) return 0U;
  const auto modulation = static_cast<int>(modulationMap[boundedModulationSelector]) - 0x80;
  const auto keyFollow = static_cast<int>(keyFollowSelector) - 0x40;
  // FUN_001A7260 uses DAT_001A0728 (1/64) for the modulation lane and the
  // relocated DAT_001A01E8 (0.1) for the key-follow lane.  The recovered
  // operation order is: multiply the two normalized deltas, scale by 64,
  // add the curve bias 128, truncate toward zero, then clamp to 0..255.
  const auto product = (static_cast<float>(modulation) * 0.015625F) *
                       (static_cast<float>(keyFollow) * 0.1F);
  const auto curveIndex = std::clamp(static_cast<int>(std::trunc(
      product * 64.0F + 128.0F)), 0, 255);
  const auto scaled = static_cast<float>(indexTable[selector]) * curveTable[
      static_cast<std::size_t>(curveIndex)];
  const auto nativeTicks = std::max(0, static_cast<int>(std::trunc(scaled)));
  const auto converted = (static_cast<std::uint64_t>(nativeTicks) * 0x5622ULL +
                          0x1e848ULL) / 250000ULL;
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(converted, 0xffffffffULL));
}

std::uint8_t vsc32NativeTvaShapeMask(
    const std::span<const std::uint8_t, 5U> durationSources) noexcept {
  std::uint8_t accumulator = 0U;
  for (const auto source : durationSources)
    accumulator = static_cast<std::uint8_t>(
        (accumulator >> 1U) | ((source & 0x80U) == 0U ? 0x10U : 0U));
  return accumulator;
}

std::span<const std::uint8_t> vsc32NativeTvaDurationMap(
    const std::uint8_t selector, const bool release,
    const Vsc32NativeLookupTables& tables) noexcept {
  if (release) {
    if (selector == 1U) return tables.tvaReleaseMap1;
    if (selector == 4U) return tables.tvaReleaseMap4;
  } else {
    if (selector == 1U) return tables.tvaAttackMap1;
    if (selector == 4U) return tables.tvaAttackMap4;
  }
  return {};
}

std::uint32_t vsc32NativeTvaDurationFrames(
    const std::uint8_t selector, const std::uint8_t modulationSelector,
    const std::span<const std::uint8_t> modulationMap,
    const std::uint8_t keyFollowSelector,
    const std::span<const std::uint16_t> indexTable,
    const std::span<const float> curveTable,
    const double sampleRate) noexcept {
  if (!std::isfinite(sampleRate) || sampleRate <= 0.0) return 0U;
  const auto milliseconds = vsc32NativeTvaDurationMilliseconds(
      selector, modulationSelector, modulationMap, keyFollowSelector,
      indexTable, curveTable);
  const auto frames = static_cast<double>(milliseconds) * sampleRate / 1000.0;
  if (!std::isfinite(frames) || frames <= 0.0) return 0U;
  return static_cast<std::uint32_t>(std::min(
      std::llround(frames), static_cast<long long>(0xffffffffULL)));
}

std::uint32_t vsc32NativeA7260Duration(
    const std::uint8_t selector, const std::uint8_t keyByte,
    const std::span<const std::uint8_t> selectedMap,
    const std::uint8_t sourceByte,
    const std::span<const std::uint16_t> indexTable,
    const std::span<const float> curveTable) noexcept {
  if (selectedMap.size() < 128U || keyByte >= selectedMap.size() ||
      indexTable.size() < 128U || selector >= indexTable.size() ||
      curveTable.size() < 256U)
    return 0U;
  const auto mapValue = static_cast<int>(
      selectedMap[static_cast<std::size_t>(keyByte & 0xffU)]) - 0x80;
  const auto source = static_cast<int>(sourceByte & 0xffU) - 0x40;
  // FUN_001A7260 evaluates the product in x87 precision, truncates the
  // biased curve index toward zero, clamps it to 0..255, then multiplies the
  // selected DAT_001A0214 word by DAT_001A0314[index].
  // FST at 1A72A1 does not pop the extended x87 intermediate: it is still
  // consumed by the subsequent double-constant curve-index operations.
  const auto product = (static_cast<double>(mapValue) * 0.015625) *
                       (static_cast<double>(source) *
                        static_cast<double>(0.1F));
  const auto curveIndex = std::clamp(static_cast<int>(std::trunc(
      product * 64.0 + 128.0)), 0, 255);
  const auto scaled = static_cast<double>(indexTable[selector]) *
      static_cast<double>(curveTable[static_cast<std::size_t>(curveIndex)]);
  if (!std::isfinite(scaled) || scaled < 0.0 ||
      scaled > static_cast<double>(std::numeric_limits<std::int32_t>::max()))
    return 0U;
  const auto milliseconds = static_cast<std::uint32_t>(std::trunc(scaled));
  // IMUL EAX and ADD EAX at 1A7311..17 wrap before the unsigned DIV.
  return (milliseconds * 0x5622U + 0x1e848U) / 250'000U;
}

std::optional<std::array<std::uint16_t, 5U>> vsc32NativeTvfDurations(
    const Vsc32NativeTvfDurationInputs& inputs,
    const std::span<const std::uint8_t> attackMaps,
    const std::span<const std::uint8_t> releaseMaps,
    const std::span<const std::uint16_t> indexTable,
    const std::span<const float> curveTable) noexcept {
  constexpr std::size_t kRows = 16U;
  constexpr std::size_t kKeys = 128U;
  if (attackMaps.size() < kRows * kKeys ||
      releaseMaps.size() < kRows * kKeys ||
      indexTable.size() < 128U || curveTable.size() < 256U ||
      inputs.key >= kKeys || inputs.attackMapSelector >= kRows ||
      inputs.releaseMapSelector >= kRows)
    return std::nullopt;
  const auto attack = attackMaps.subspan(
      static_cast<std::size_t>(inputs.attackMapSelector) * kKeys, kKeys);
  const auto release = releaseMaps.subspan(
      static_cast<std::size_t>(inputs.releaseMapSelector) * kKeys, kKeys);
  std::array<std::uint16_t, 5U> result{};
  for (std::size_t stage = 0U; stage < result.size(); ++stage) {
    const auto selector = static_cast<std::uint8_t>(std::clamp(
        static_cast<int>(inputs.durationSources[stage] & 0x7fU) +
        2 * static_cast<int>(inputs.partControls[stage]) - 128, 0, 127));
    result[stage] = static_cast<std::uint16_t>(vsc32NativeA7260Duration(
        selector, inputs.key, stage == 4U ? release : attack,
        stage == 4U ? inputs.releaseKeyFollow : inputs.attackKeyFollow,
        indexTable, curveTable));
  }
  for (std::size_t stage = 0U; stage < inputs.velocitySources.size(); ++stage)
    result[stage] = vsc32NativeTvaTimePostprocess(
        result[stage], inputs.admittedVelocity, inputs.velocitySources[stage]);
  return result;
}

std::uint16_t vsc32NativeTvaTimePostprocess(
    const std::uint16_t lookupWord, const std::uint8_t producerParameter,
    const std::uint8_t sourceByte) noexcept {
  if (lookupWord == 0U) return 0U;
  const auto lookup = static_cast<double>(lookupWord);
  const auto producer = static_cast<double>(producerParameter);
  const auto source = static_cast<int>(sourceByte);
  // A7329 does not spill either normalized value or the final ratio to
  // float32 before __ftol. In particular, float(1/127)*127 is slightly below
  // one in x87; prematurely rounding it to one changes low16 time words.
  const auto normalizedProducer = producer * static_cast<double>(0.007874016F);
  double result = 0.0;
  if (source < 0x40) {
    const auto distance = static_cast<double>(0x40 - source);
    const auto denominator = 1.0 -
        (1.0 - normalizedProducer) * (distance * static_cast<double>(0.1F));
    result = lookup * denominator;
  } else {
    const auto distance = static_cast<double>(source - 0x40);
    const auto denominator = 1.0 -
        (1.0 - normalizedProducer) * (distance * static_cast<double>(0.1F));
    result = lookup / denominator;
  }
  if (!std::isfinite(result) || result < -9223372036854775808.0 ||
      result >= 9223372036854775808.0) return 0U;
  const auto truncated = static_cast<std::int64_t>(std::trunc(result));
  return static_cast<std::uint16_t>(static_cast<std::uint64_t>(truncated));
}

std::array<std::uint16_t, 5U> vsc32NativePitchTimePostprocess(
    const Vsc32NativePitchTimePostprocessInputs& inputs) noexcept {
  std::array<std::uint16_t, 5U> result{};
  for (std::size_t index = 0U; index < result.size(); ++index) {
    result[index] = vsc32NativeTvaTimePostprocess(
        inputs.lookupWords[index], inputs.producerParameter,
        inputs.sourceBytes[index]);
  }
  return result;
}

std::optional<std::uint32_t> vsc32NativePortamentoDuration(
    const Vsc32NativePortamentoDurationInputs& inputs,
    const std::span<const std::uint16_t> durationTable) noexcept {
  if (!std::isfinite(inputs.distanceCents) ||
      !std::isfinite(inputs.durationTableScale) ||
      inputs.durationTableScale <= 0.0F)
    return std::nullopt;
  // FUN_001ADB10 exits through its zero-result branch before touching the
  // table when the owner selector is zero.
  if (inputs.selector == 0U) return 0U;
  if (durationTable.size() <= inputs.selector) return std::nullopt;
  if (inputs.distanceCents == inputs.zeroSentinel) return 0U;

  // FUN_001ADB10 normalizes negative distances with DAT_001A1D70 (-1.0),
  // then evaluates FDIVR as distance / (table[selector] * 0.0125).
  float distance = inputs.distanceCents;
  if (distance < inputs.zeroSentinel) distance *= -1.0F;
  const auto denominator = static_cast<float>(durationTable[inputs.selector]) *
                           inputs.durationTableScale;
  if (!std::isfinite(denominator) || denominator <= 0.0F) return std::nullopt;
  const auto normalized = distance / denominator;
  if (!std::isfinite(normalized) || normalized <= 0.0F) return 0U;
  const auto ticks = static_cast<std::int64_t>(std::trunc(normalized));
  if (ticks <= 0) return 0U;
  const auto scaled = static_cast<std::uint64_t>(ticks) * 0x5622ULL +
                      0x1e848ULL;
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(
      scaled / 250'000ULL, std::numeric_limits<std::uint32_t>::max()));
}

Vsc32NativePortamentoRampState vsc32NativePortamentoRampConfigure(
    const float initialCents, const float targetCents,
    const std::uint32_t duration) noexcept {
  Vsc32NativePortamentoRampState state;
  state.targetCents = std::isfinite(targetCents) ? targetCents : 0.0F;
  state.duration = duration;
  if (duration == 0U || !std::isfinite(initialCents)) {
    state.currentCents = state.targetCents;
    state.stepCents = 0.0F;
    return state;
  }
  state.currentCents = initialCents;
  state.stepCents = (state.targetCents - initialCents) /
                    static_cast<float>(duration);
  if (!std::isfinite(state.stepCents)) {
    state.currentCents = state.targetCents;
    state.stepCents = 0.0F;
    state.duration = 0U;
  }
  return state;
}

void vsc32NativePortamentoRampStep(
    Vsc32NativePortamentoRampState& state) noexcept {
  if (state.duration == 0U) {
    state.currentCents = state.targetCents;
    return;
  }
  // The owner compares the pre-increment tick. Once the duration is reached,
  // it snaps to the target; otherwise it adds the precomputed increment and
  // advances the 16-bit tick counter.
  if (state.tick == state.duration) {
    state.currentCents = state.targetCents;
    return;
  }
  state.currentCents += state.stepCents;
  ++state.tick;
  if (!std::isfinite(state.currentCents))
    state.currentCents = state.targetCents;
}

float vsc32TvfCutoffCap(const Vsc32RateMode mode,
                        const std::uint8_t filterMode) noexcept {
  if (filterMode == 0U) {
    switch (mode) {
      case Vsc32RateMode::rate11025: return 1'250.0F;
      case Vsc32RateMode::rate22050: return 3'500.0F;
      case Vsc32RateMode::rate44100: return 7'000.0F;
    }
  }
  switch (mode) {
    case Vsc32RateMode::rate11025: return 500.0F;
    case Vsc32RateMode::rate22050: return 1'000.0F;
    case Vsc32RateMode::rate44100: return 2'000.0F;
  }
  return 0.0F;
}

std::uint8_t vsc32TvfBaseIndex(const std::uint8_t selectorA,
                               const std::uint8_t selectorB) noexcept {
  const auto combined = static_cast<int>(selectorA & 0x7fU) - 0x40 +
                        static_cast<int>(selectorB & 0x7fU);
  return static_cast<std::uint8_t>(std::clamp(combined, 0, 0x80));
}

std::array<float, 5U> vsc32TvfEnvelopeLevels(
    const std::span<const std::uint8_t, 5U> sources) noexcept {
  std::array<float, 5U> result{};
  for (std::size_t index = 0U; index < result.size(); ++index)
    result[index] = (static_cast<float>(sources[index] & 0x7fU) - 64.0F) *
                    0.015625F;
  return result;
}

std::optional<float> vsc32TvfBaseScale(
    const std::uint8_t selectorA, const std::uint8_t selectorB,
    const std::span<const float> baseTable) noexcept {
  const auto index = vsc32TvfBaseIndex(selectorA, selectorB);
  if (baseTable.size() <= index) return std::nullopt;
  return baseTable[index];
}

std::optional<float> vsc32TvfModulation(
    const std::uint8_t sourceSelector, const std::uint8_t source19,
    const std::uint8_t selector, const std::span<const std::uint8_t> map,
    const std::span<const float> scaleTable) noexcept {
  const auto mapIndex = static_cast<std::size_t>(sourceSelector) * 256U +
                        static_cast<std::size_t>(selector);
  if (map.size() <= mapIndex) return std::nullopt;
  const auto mapped = static_cast<std::size_t>(map[mapIndex]);
  if (scaleTable.size() <= mapped) return std::nullopt;
  const auto product = (static_cast<float>(source19) - 64.0F) *
                       scaleTable[mapped] * 0.1F;
  return std::clamp(product, -9600.0F, 9600.0F);
}

float vsc32TvfBaseCutoff(const float producerState,
                         const float instrumentState) noexcept {
  return producerState + instrumentState;
}

std::optional<float> vsc32NativePitchRatioFromTables(
    const float cents, const Vsc32NativeExponentTables& tables) noexcept {
  if (!std::isfinite(cents) || tables.lowFactors.size() < 256U ||
      tables.highFactors.size() < 47U || tables.positiveOctaves.size() < 9U ||
      tables.negativeOctaves.size() < 8U)
    return std::nullopt;
  const auto biased = static_cast<float>(
      static_cast<double>(std::clamp(cents, -9600.0F, 9600.0F)) * 10.0 + 0.5);
  const auto index = static_cast<std::int32_t>(std::trunc(biased));
  const auto magnitude = index < 0 ? -index : index;
  const auto octave = static_cast<std::size_t>(magnitude / 12000);
  const auto remainder = magnitude % 12000;
  const auto reflected = index < 0 ? 12000 - remainder : remainder;
  const auto low = tables.lowFactors[static_cast<std::size_t>(reflected & 255)];
  const auto high = tables.highFactors[static_cast<std::size_t>(reflected >> 8)];
  const auto power = index < 0 ? tables.negativeOctaves[octave]
                               : tables.positiveOctaves[octave];
  if (!std::isfinite(low) || !std::isfinite(high) || !std::isfinite(power) ||
      low <= 0.0F || high <= 0.0F || power <= 0.0F)
    return std::nullopt;
  // B20A4 performs both FMULs in x87 before one float32 FSTP. The admitted
  // owner octave factors are exact powers of two, so the first two float32
  // significands' product (<=48 bits) is exactly representable in double.
  const auto result = static_cast<float>(
      (static_cast<double>(low) * static_cast<double>(high)) *
      static_cast<double>(power));
  return std::isfinite(result) ? std::optional<float>{result} : std::nullopt;
}

float vsc32TvfCutoffConvert(const float cutoffIndex) noexcept {
  // FUN_001B20A4 uses DAT_001A1D9C = 10.0, DAT_001A020C = 0.5, and an x87
  // toward-zero FISTP (RC=3 in DAT_001A1DA0 = 0x0F7F). Keep
  // the conversion in integer table space before splitting the period. This
  // is important: the old implementation omitted the ten-indices-per-unit
  // scale and therefore understated every non-zero cutoff by 10x.
  if (!std::isfinite(cutoffIndex)) return 1.0F;
  const auto bounded = std::clamp(cutoffIndex, -9600.0F, 9600.0F);
  // 1B20EA FSTP rounds the biased value to float32 before 1B20F6 FISTP.
  const auto biased = static_cast<float>(
      static_cast<double>(bounded) * 10.0 + 0.5);
  const auto tableIndex = static_cast<std::int32_t>(std::trunc(biased));
  constexpr std::int32_t kPeriod = 12'000;
  const auto magnitude = tableIndex < 0 ? -tableIndex : tableIndex;
  const auto octave = magnitude / kPeriod;
  const auto remainder = magnitude % kPeriod;

  // The owner table is addressed as low-byte * high-byte * octave-factor.
  // Generate each immutable factor separately and multiply in the same order
  // so this remains a faithful, bounded substitute for the private tables.
  const auto factor = [](const std::int32_t index) noexcept {
    return std::exp2(static_cast<float>(index) / 12'000.0F);
  };
  if (tableIndex >= 0) {
    const auto low = remainder & 0xff;
    const auto high = remainder >> 8;
    return factor(low) * factor(high << 8) * std::exp2(static_cast<float>(octave));
  }

  // For the negative branch the owner reflects a non-zero remainder around
  // one full period and selects the negative octave row (2^-(octave+1)).
  const auto reflected = kPeriod - remainder;
  const auto low = reflected & 0xff;
  const auto high = reflected >> 8;
  return factor(low) * factor(high << 8) *
         std::exp2(-static_cast<float>(octave + 1));
}

float vsc32TvfLfoDepth(const std::uint8_t selector,
                       const float selectorScale,
                       const float stateScale,
                       const float stateOffset,
                       const float complement) noexcept {
  auto value = static_cast<float>(selector & 0x7fU) * selectorScale *
               stateScale + stateOffset;
  if ((selector & 0x80U) != 0U) value = complement - value;
  return value;
}

float vsc32NativeTvfLfoDepth(const std::uint8_t selector,
                             const float stateScale,
                             const float partOffset) noexcept {
  constexpr float kSelectorScale = 18.897638F; // DAT_001A0A40
  auto value = static_cast<float>(selector & 0x7fU) * kSelectorScale *
               stateScale + partOffset;
  if ((selector & 0x80U) != 0U) value = -value; // DAT_001A01FC == 0
  return value;
}

std::uint16_t vsc32NativeLfoInterval(const std::uint8_t selector,
                                     const std::uint8_t keySelector) noexcept {
  // FUN_001A935E: signed selector plus twice the key/instrument selector,
  // clamped to the 128-entry DAT_001A083C period table, followed by the
  // owner's integer 0x5622/0x1e848/250000 conversion.
  const auto joined = (static_cast<int>(selector) & 0xff) - 0x80 +
                      (static_cast<int>(keySelector) & 0xff) * 2;
  const auto index = std::clamp(joined, 0, 127);
  const auto scaled = (static_cast<std::uint32_t>(
      vsc32NativeLfoTablesDetail::period[static_cast<std::size_t>(index)]) *
      0x5622U + 0x1e848U) / 250000U;
  return static_cast<std::uint16_t>(std::min<std::uint32_t>(scaled, 0xffffU));
}

std::uint16_t vsc32NativeLfoPhaseDenominator(
    const std::uint8_t toneSelector, const std::uint8_t instrumentSelector,
    const std::int32_t runtimeOffset) noexcept {
  // FUN_001A93D3 forms: tone[+0x0f] + state[+0x4d] - 0x40 +
  // state[+0x308], then clamps to the DAT_001A093C table.
  const auto joined = static_cast<std::int32_t>(toneSelector) +
                      static_cast<std::int32_t>(instrumentSelector) - 0x40 +
                      runtimeOffset;
  const auto index = std::clamp(joined, 0, 127);
  const auto scaled = (static_cast<std::uint32_t>(
      vsc32NativeLfoTablesDetail::phaseDenominator[
          static_cast<std::size_t>(index)]) * 0x5622U + 0x1e848U) / 250000U;
  return static_cast<std::uint16_t>(std::min<std::uint32_t>(scaled, 0xffffU));
}

float vsc32NativePitchBase(const std::uint8_t toneSelector,
                           const std::uint8_t channelSelector,
                           const float channelBase) noexcept {
  auto signedTone = static_cast<int>(toneSelector & 0xffU);
  if ((toneSelector & 0x80U) != 0U)
    signedTone = -(static_cast<int>(toneSelector & 0x7fU));
  auto joined = (signedTone - 0x80) +
                static_cast<int>(channelSelector & 0xffU) * 2;
  float sign = 1.0F;
  if (joined < 0) {
    sign = -1.0F;
    joined = -joined;
  }
  const auto index = std::clamp(joined, 0, 127);
  const auto offset = static_cast<float>(
      vsc32NativeLfoTablesDetail::pitchOffset[static_cast<std::size_t>(index)]) *
      0.1F * sign;
  // DAT_001A01FC is zero in the owner image: negative offsets are rejected
  // and leave the channel base unchanged.
  return offset >= 0.0F ? channelBase + offset : channelBase;
}

std::optional<float> vsc32NativeTvfBaseVoice3c(
    const Vsc32NativeTvfBaseVoiceInputs& inputs) noexcept {
  auto key = static_cast<int>(inputs.key & 0x7fU);
  if (inputs.applyOwnerKeyBias) {
    key = static_cast<int>(inputs.globalKeyBias) + key - 0xc0 +
          static_cast<int>(inputs.ownerKeyBias59) +
          static_cast<int>(inputs.ownerKeyBias5a);
  }
  key = std::clamp(key, 0, 127);
  const auto selector = static_cast<std::size_t>(inputs.sourceTableSelector);
  if (selector >= vsc32NativeTvfBaseTablesDetail::rows.size())
    return std::nullopt;
  const auto tableValue = static_cast<float>(
      static_cast<std::int32_t>(
          vsc32NativeTvfBaseTablesDetail::rows[selector][
              static_cast<std::size_t>(key)]) - 0x4000);
  // FUN_001AF8CF: table delta * DAT_001A1D80 (0.390625), then the
  // raw partial +0x29 centered byte * DAT_001A01E8 (0.1). AF8CF adds
  // +0x24 to the partial base before reading internal offsets +4/+5.
  return tableValue * 0.390625F *
         static_cast<float>(static_cast<int>(inputs.sourceScale) - 0x40) *
         0.1F;
}

float vsc32NativeTvaLfoDepth(const std::uint8_t partialSelector,
                             const float channelQuadrature,
                             const float partialScale,
                             const float globalScale) noexcept {
  const auto local = (partialSelector & 0x80U) == 0U
      ? static_cast<float>(partialSelector) * partialScale : 0.0F;
  return static_cast<float>((static_cast<double>(local) *
      static_cast<double>(local) + static_cast<double>(channelQuadrature) *
      static_cast<double>(channelQuadrature)) *
      static_cast<double>(globalScale));
}

float vsc32NativeTvaBaseGain(const float voiceScalar,
                             const float channelGain,
                             const float channelScale,
                             const float ownerConstant,
                             const float globalScale,
                             const float runtimeScale) noexcept {
  return static_cast<float>(static_cast<double>(voiceScalar) *
      static_cast<double>(channelGain) * static_cast<double>(channelScale) *
      static_cast<double>(ownerConstant) * static_cast<double>(globalScale) *
      static_cast<double>(runtimeScale));
}

Vsc32NativeDrumCallbackOutputs vsc32NativeDrumCallbackLanes(
    const Vsc32NativeDrumCallbackInputs& inputs) noexcept {
  Vsc32NativeDrumCallbackOutputs outputs{};
  // FUN_001AE39C: callback 0 -> runtime +0x70.
  outputs.runtime70 = inputs.pitchBaseVoice30 + inputs.pitchBaseState5c +
                      inputs.pitchBaseState2f8 + inputs.pitchBaseGlobal3834 +
                      inputs.pitchBaseGlobal3824;
  // FUN_001AE672: callback 1 -> runtime +0xb0.
  outputs.runtimeB0 = inputs.tvfBaseVoice3c + inputs.tvfBaseState320;
  // FUN_001AE41C: callback 2 -> runtime +0x40.
  outputs.runtime40 = vsc32NativeTvaBaseGain(
      inputs.tvaBaseVoice34, inputs.tvaBaseState40, inputs.tvaBaseState48,
      inputs.tvaBaseGlobal38284, inputs.tvaBaseGlobal3a578,
      inputs.tvaBaseState300);
  // FUN_001AE4A6: callback 3 -> runtime +0xc2.
  outputs.runtimeC2 = vsc32NativeLfoPhaseDenominator(
      inputs.lfoPhaseTone0f, inputs.lfoPhaseState4d,
      inputs.lfoPhaseState308);
  // FUN_001AE4CB: callback 4 -> runtime +0x6c. The callback receives the
  // partial +0x0e byte through its +10-byte argument.
  outputs.runtime6C = vsc32NativePitchBase(
      inputs.pitchLfoTone0e, inputs.pitchLfoState4e,
      inputs.pitchLfoState310);
  // FUN_001AE648: callback 5 -> runtime +0xac.
  outputs.runtimeAC = vsc32TvfLfoDepth(
      inputs.tvfLfoSelector2a, 18.897638F, inputs.tvfLfoGlobal2fb6c,
      inputs.tvfLfoState328, 0.0F);
  // FUN_001AE621: callback 6 -> runtime +0x3c.
  outputs.runtime3C = vsc32NativeTvaLfoDepth(
      inputs.tvaLfoSelector08, inputs.tvaLfoState318,
      inputs.tvaLfoPartial40, inputs.tvaLfoGlobal3a578);
  return outputs;
}

Vsc32NativeDrumAggregateOutputs vsc32NativeDrumAggregateReduce(
    const Vsc32NativeDrumAggregateLanes& lanes) noexcept {
  Vsc32NativeDrumAggregateOutputs outputs{};
  // FUN_001ACBC4 uses five scalar additions for groups 0, 1, 4, 5 and 6;
  // preserve that order instead of replacing it with an unordered reduction.
  const auto sumFloats = [](const std::array<float, 5U>& values) noexcept {
    float result = values[0U];
    for (std::size_t index = 1U; index < values.size(); ++index)
      result += values[index];
    return result;
  };
  const auto productFloats = [](const std::array<float, 5U>& values) noexcept {
    float result = values[0U];
    for (std::size_t index = 1U; index < values.size(); ++index)
      result *= values[index];
    return result;
  };
  const auto sumInt32 = [](const std::array<std::int32_t, 5U>& values) noexcept {
    std::uint32_t result = static_cast<std::uint32_t>(values[0U]);
    for (std::size_t index = 1U; index < values.size(); ++index)
      result += static_cast<std::uint32_t>(values[index]);
    return static_cast<std::int32_t>(result);
  };
  outputs.pitchBaseAggregate2f8 = sumFloats(lanes.pitchBase);
  outputs.tvfBaseAggregate320 = sumFloats(lanes.tvfBase);
  // Selector 2 is the only multiplicative five-lane reduction.
  outputs.tvaGainAggregate300 = productFloats(lanes.tvaGain);
  outputs.lfoPhaseAggregate308 = sumInt32(lanes.lfoPhase);
  outputs.pitchLfoAggregate310 = sumFloats(lanes.pitchLfo);
  outputs.tvfLfoAggregate328 = sumFloats(lanes.tvfLfo);
  outputs.tvaLfoAggregate318 = sumFloats(lanes.tvaLfo);
  return outputs;
}

Vsc32NativeDrumControlResult vsc32NativeDrumApplyControl(
    Vsc32NativeDrumControlState& state,
    const Vsc32NativeDrumControlInputs& inputs) noexcept {
  Vsc32NativeDrumControlResult result{};
  if (inputs.selector > 6U)
    return result;

  // FUN_001ACBC4 clamps the selector-0 universal/GS pitch control before
  // converting it to the signed control domain.  The table offset is kept as
  // an explicit input because it is selected by DAT_001A2C34 in the owner;
  // no table ownership is assumed by this pointer-free helper.
  std::uint8_t effectiveValue = inputs.rawValue;
  if (inputs.selector == 0U) {
    if (effectiveValue < 0x59U) {
      if (inputs.parameterTableOffset == 0x200U) {
        if (effectiveValue < 0x40U)
          effectiveValue = 0x40U;
      } else if (effectiveValue < 0x28U) {
        effectiveValue = 0x28U;
      }
    } else {
      effectiveValue = 0x58U;
    }
  }

  const auto signedControl = static_cast<float>(
      static_cast<int>(effectiveValue) -
      (inputs.selector == 3U || inputs.selector == 1U ||
               inputs.selector == 2U
           ? 0x40
           : 0));
  const auto unsignedControl = static_cast<float>(effectiveValue);

  auto sumLanes = [&inputs]() noexcept {
    float value = inputs.lanes[0U];
    for (std::size_t index = 1U; index < inputs.lanes.size(); ++index)
      value += inputs.lanes[index];
    return value;
  };
  auto productLanes = [&inputs]() noexcept {
    float value = inputs.lanes[0U];
    for (std::size_t index = 1U; index < inputs.lanes.size(); ++index)
      value *= inputs.lanes[index];
    return value;
  };
  auto sumIntegerLanes = [&inputs]() noexcept {
    std::uint32_t value = static_cast<std::uint32_t>(
        static_cast<std::int32_t>(inputs.lanes[0U]));
    for (std::size_t index = 1U; index < inputs.lanes.size(); ++index)
      value += static_cast<std::uint32_t>(
          static_cast<std::int32_t>(inputs.lanes[index]));
    return static_cast<std::int32_t>(value);
  };

  float control = 0.0F;
  std::size_t controlSlot = 0U;
  switch (inputs.selector) {
    case 0U:
      control = (static_cast<float>(static_cast<int>(effectiveValue) - 0x40)) *
                inputs.scale;
      controlSlot = 1U;
      break;
    case 1U:
      control = signedControl * inputs.scale;
      controlSlot = 11U;
      break;
    case 2U:
      control = signedControl * inputs.scale;
      controlSlot = 3U;
      break;
    case 3U:
      control = signedControl * inputs.scale;
      controlSlot = 5U;
      break;
    case 4U:
      control = unsignedControl * inputs.scale;
      controlSlot = 7U;
      break;
    case 5U:
      control = unsignedControl * inputs.scale;
      controlSlot = 13U;
      break;
    case 6U:
      control = unsignedControl * inputs.scale;
      controlSlot = 9U;
      break;
    default:
      return result;
  }

  if (control == state.privateSlots[controlSlot])
    return result;
  state.privateSlots[controlSlot] = control;
  result.controlChanged = true;
  if (state.privateSlots[0U] == inputs.inactiveSentinel)
    return result;

  result.callbackEligible = true;
  switch (inputs.selector) {
    case 0U:
      state.privateSlots[2U] = control * state.privateSlots[0U];
      state.aggregates.pitchBaseAggregate2f8 = sumLanes();
      break;
    case 1U:
      state.privateSlots[12U] = control * state.privateSlots[0U];
      state.aggregates.tvfBaseAggregate320 = sumLanes();
      break;
    case 2U: {
      const auto value = control * state.privateSlots[0U] +
                         inputs.multiplicativeBase;
      state.privateSlots[4U] = value * value;
      state.aggregates.tvaGainAggregate300 = productLanes();
      break;
    }
    case 3U:
      // __ftol truncates toward zero for the finite control range admitted by
      // the owner.  The lane inputs are already decoded integer operands.
      state.privateSlots[6U] = std::trunc(control);
      state.aggregates.lfoPhaseAggregate308 = sumIntegerLanes();
      break;
    case 4U:
      state.privateSlots[8U] = control * state.privateSlots[0U];
      state.aggregates.pitchLfoAggregate310 = sumLanes();
      break;
    case 5U:
      state.privateSlots[14U] = control * state.privateSlots[0U];
      state.aggregates.tvfLfoAggregate328 = sumLanes();
      break;
    case 6U:
      state.privateSlots[10U] = control * state.privateSlots[0U];
      state.aggregates.tvaLfoAggregate318 = sumLanes();
      break;
    default:
      break;
  }
  return result;
}

Vsc32NativeDrumNodeInitResult vsc32NativeDrumInitializeNode(
    const Vsc32NativeDrumNodeInitInputs& inputs) noexcept {
  Vsc32NativeDrumNodeInitResult result{};
  result.node.listIndex = static_cast<std::uint8_t>(inputs.listIndex % 3U);
  result.node.inputs = inputs.callbackInputs;
  // FUN_001A51EA increments the owner live-node count before inserting the
  // node, clears +0x14 and +0x38, stores the two byte operands at +0x10/+0x11,
  // and consumes a monotonically increasing 16-bit sequence at +0x18.
  result.ownerNodeCountAfter = inputs.ownerNodeCount + 1U;
  result.nextGlobalSequence = static_cast<std::uint16_t>(
      inputs.globalSequence + static_cast<std::uint16_t>(1U));
  result.nodeField14 = 0U;
  result.nodeField38 = 0U;
  result.operand10 = inputs.operand10;
  result.operand11 = inputs.operand11;
  // The owner combines the high bytes of the +0x08 sentinel pointer with
  // param_5 before forwarding to FUN_001ADB90.  Pointer-free state retains
  // the caller's low-byte operand and param_6 rather than fabricating an
  // address-dependent value.
  result.forwardedParam5 = inputs.forwardedParam5;
  result.forwardedParam6 = inputs.forwardedParam6;
  return result;
}

Vsc32NativeDrumCallbackWalkResult vsc32NativeDrumCallbackWalk(
    const std::span<const Vsc32NativeDrumCallbackNode> nodes,
    const std::uint16_t visitLimit, const std::uint8_t callbackSelector,
    const bool globalCallbackGate) noexcept {
  Vsc32NativeDrumCallbackWalkResult result{};
  if (visitLimit == 0U || globalCallbackGate || callbackSelector > 6U)
    return result;

  // FUN_001ABCEB walks the +0x08, +0x10, then +0x18 sentinel lists.  The
  // native representation is a flat, pointer-free snapshot; selecting by
  // list ordinal preserves that observable order without retaining owner
  // addresses or trusting a malformed linked-list pointer.
  for (std::uint8_t list = 0U; list < 3U; ++list) {
    for (const auto& node : nodes) {
      if (node.listIndex != list) continue;
      if (result.visited >= visitLimit) return result;
      const auto nodeOutputs = vsc32NativeDrumCallbackLanes(node.inputs);
      switch (callbackSelector) {
        case 0U: result.outputs.runtime70 = nodeOutputs.runtime70; break;
        case 1U: result.outputs.runtimeB0 = nodeOutputs.runtimeB0; break;
        case 2U: result.outputs.runtime40 = nodeOutputs.runtime40; break;
        case 3U: result.outputs.runtimeC2 = nodeOutputs.runtimeC2; break;
        case 4U: result.outputs.runtime6C = nodeOutputs.runtime6C; break;
        case 5U: result.outputs.runtimeAC = nodeOutputs.runtimeAC; break;
        case 6U: result.outputs.runtime3C = nodeOutputs.runtime3C; break;
        default: break;
      }
      ++result.visited;
    }
  }
  return result;
}

std::uint8_t vsc32NativeVelocityParameter(
    const std::uint8_t midiVelocity, const std::uint8_t velocityDepth,
    const std::uint8_t velocityOffset) noexcept {
  std::int32_t response = 0;
  if (velocityDepth == 0U)
    response = 1;
  else if (velocityDepth == 0x40U)
    response = midiVelocity;
  else
    response = (static_cast<std::int32_t>(midiVelocity) * velocityDepth) >> 6U;
  response = response - 0x80 + static_cast<std::int32_t>(velocityOffset) * 2;
  return static_cast<std::uint8_t>(std::clamp(response, 1, 127));
}

std::array<float, 5U> vsc32NativePitchEnvelopeLevels(
    const Vsc32NativePitchEnvelopeLevelInputs& inputs) noexcept {
  // FUN_001ADA26 first resolves DAT_001A1B60[parameter + 6] and scales it
  // by DAT_001A01E8 (0.1).  A source below 0x40 takes the owner's complement
  // branch for both velocity and the +0x18 source before the shared product.
  const auto toneScale = static_cast<float>(inputs.toneScaleTableValue) *
                         0.1F;
  auto velocity = static_cast<int>(inputs.velocity);
  auto source18 = static_cast<int>(inputs.source18);
  if (source18 < 0x40) {
    velocity = 0x7f - velocity;
    source18 = 0x80 - source18;
  }
  const auto modulation =
      static_cast<float>(velocity - 0x40) * inputs.sourceScale *
      static_cast<float>(source18 - 0x40) + inputs.base;

  std::array<float, 5U> levels{};
  for (std::size_t i = 0; i < levels.size(); ++i) {
    levels[i] = static_cast<float>(static_cast<int>(inputs.levelSources[i]) -
                                   0x40) *
                inputs.levelScale * toneScale * modulation;
  }
  return levels;
}

std::optional<float> vsc32NativePitchBaseCents(
    const Vsc32NativePitchBaseCentsInputs& inputs,
    const std::span<const float> selectedToneCurve) noexcept {
  if (selectedToneCurve.size() < 128U) return std::nullopt;
  auto key = static_cast<std::int32_t>(inputs.midiKey);
  if (inputs.useZoneKeyOverride) {
    key = inputs.zoneKeyBase - 0xc0 +
          static_cast<std::int32_t>(inputs.zoneKeyA) +
          static_cast<std::int32_t>(inputs.zoneKeyB);
  }
  key = std::clamp(key, 0, 127);

  // Preserve AD7B0's FSTP boundaries and operation order. Each expression
  // before a boundary retains the precision of the native x87 sequence;
  // the key-follow temporary, coarse join, root join, descriptor fine join
  // and partial fine join are each explicitly stored as float32.
  const auto followed = static_cast<float>(
      (static_cast<double>(key) - 60.0) *
      ((static_cast<double>(inputs.partialKeyFollow) - 64.0) *
       static_cast<double>(0.1F)) + 60.0);
  auto cents = static_cast<float>(
      static_cast<int>(inputs.partialCoarse) - 64 +
      static_cast<double>(followed));
  cents = static_cast<float>((static_cast<double>(cents) -
      static_cast<double>(inputs.descriptorRootKey)) * 100.0);
  cents = static_cast<float>((static_cast<double>(inputs.descriptorPitch) -
      1024.0) * static_cast<double>(0.1F) + static_cast<double>(cents));
  cents = static_cast<float>((static_cast<double>(inputs.partialFine) - 64.0) +
      static_cast<double>(cents));
  // Only key-follow uses the transformed key. The source pitch class and
  // selected tone curve retain the original low-byte admission key. B20A4
  // bounds the FINAL pitch domain later; AD7B0 itself does not clip here.
  const auto sourceKey = static_cast<std::size_t>(inputs.midiKey & 0x7fU);
  return static_cast<float>(static_cast<double>(cents) +
      static_cast<double>(inputs.scaleTuning) +
      static_cast<double>(selectedToneCurve[sourceKey]) +
      static_cast<double>(inputs.globalPitch));
}

float vsc32NativeGsMasterTuneCents(
    const std::array<std::uint8_t, 4U>& masterTune) noexcept {
  // FUN_001A7CE9 consumes four low nibbles in GS wire order, not four
  // little-endian bytes. The original then bounds the assembled word.
  std::uint32_t raw{};
  for (const auto byte : masterTune) raw = (raw << 4U) | (byte & 0x0fU);
  const auto bounded = std::clamp(raw, 0x18U, 0x7e8U);
  const auto centered = static_cast<std::int32_t>(bounded) - 0x400;
  return static_cast<float>(centered) * 0.1F;
}

float vsc32NativeCoarseTuneCents(const std::uint8_t coarseTune) noexcept {
  return static_cast<float>(static_cast<int>(coarseTune) - 64) * 100.0F;
}

float vsc32NativeFineTuneCents(const std::uint16_t fineTune) noexcept {
  const auto bounded = std::min<std::uint16_t>(fineTune, 16383U);
  return (static_cast<float>(bounded) - 8192.0F) * (100.0F / 8192.0F);
}

float vsc32NativeScaleTuneCents(const std::uint8_t scaleTune) noexcept {
  // FUN_001A85F0 stores the centered byte directly in part+0x60's float
  // pitch-class row; FUN_001AD7B0 adds that row directly to its cent domain.
  return static_cast<float>(static_cast<int>(scaleTune) - 64);
}

std::optional<float> vsc32NativeTvfEnvelopeGain(
    const Vsc32NativeTvfGainInputs& inputs,
    const std::span<const std::uint8_t> mapTable,
    const std::span<const std::uint8_t> modulationMapTable,
    const std::span<const float> curveTable) noexcept {
  constexpr std::size_t kSubtableWidth = 256U;
  constexpr int kCurveMinimum = -0xf0;
  constexpr int kCurveMaximum = 0xf0;
  const auto requiredMapBytes =
      (static_cast<std::size_t>(inputs.stateSelector40) + 1U) *
      kSubtableWidth;
  const auto requiredModulationMapBytes =
      (static_cast<std::size_t>(inputs.stateModulationSelector46) + 1U) *
      kSubtableWidth;
  if (mapTable.size() < requiredMapBytes ||
      modulationMapTable.size() < requiredModulationMapBytes ||
      curveTable.size() < static_cast<std::size_t>(
          kCurveMaximum - kCurveMinimum + 1))
    return std::nullopt;

  const auto denominator = static_cast<double>(inputs.stateRatioUpper43) -
                           static_cast<double>(inputs.stateRatioLower41);
  if (denominator == 0.0) return std::nullopt;

  // FUN_001A4A29 calls the owner's __ftol helper after the ratio multiply;
  // that helper is round-toward-zero, not the platform's default nearest
  // conversion.  Keep the integer index separate so the table address is
  // auditable from the owner offsets.
  const auto ratio =
      (static_cast<double>(inputs.stateEnvelope44) -
       static_cast<double>(inputs.stateRatioBase42)) /
      denominator;
  const auto scaled = ratio *
                      (static_cast<double>(inputs.parameterVelocity11) -
                       static_cast<double>(inputs.stateRatioLower41));
  const auto truncated = static_cast<int>(std::trunc(scaled));
  const auto mapIndex = truncated + static_cast<int>(inputs.stateRatioBase42);
  if (mapIndex < 0 || mapIndex >= static_cast<int>(kSubtableWidth))
    return std::nullopt;
  const auto tableIndex = static_cast<std::size_t>(inputs.stateSelector40) *
                              kSubtableWidth +
                          static_cast<std::size_t>(mapIndex);
  const auto mapped = static_cast<std::size_t>(mapTable[tableIndex]);

  // Original five integer factors remain in x87 until one float32 FSTP.
  auto extendedGain = static_cast<double>(inputs.sourceGain0c);
  extendedGain *= static_cast<double>(inputs.stateGain45);
  extendedGain *= static_cast<double>(mapped);
  extendedGain *= static_cast<double>(inputs.argument10);
  extendedGain *= static_cast<double>(inputs.argument14);
  extendedGain *= static_cast<double>(inputs.gainScale);
  const auto gain = static_cast<float>(extendedGain);

  const auto modulationTableIndex =
      static_cast<std::size_t>(inputs.stateModulationSelector46) *
          kSubtableWidth + inputs.selectorArgument0c;
  const auto modulationByte = static_cast<int>(
      modulationMapTable[modulationTableIndex]) - 0x80;
  const auto modulationValue = static_cast<float>(
      static_cast<double>(modulationByte) * inputs.modulationScale);
  const auto curveInput =
      (static_cast<double>(static_cast<int>(inputs.stateModulationLevel47) - 0x40) *
       static_cast<double>(inputs.modulationUnitScale)) * modulationValue;
  const auto curveIndex = std::clamp(static_cast<int>(std::trunc(curveInput)),
                                     kCurveMinimum, kCurveMaximum);
  const auto curve = curveTable[static_cast<std::size_t>(curveIndex -
                                                          kCurveMinimum)];
  return static_cast<float>(static_cast<double>(gain) * gain * curve);
}

std::optional<float> vsc32NativeTvfEnvelopeGain(
    const Vsc32NativeTvfGainInputs& inputs,
    const Vsc32NativeLookupTables& tables) noexcept {
  return vsc32NativeTvfEnvelopeGain(
      inputs, tables.tvfGainMap, tables.tvfGainModulationMap,
      tables.tvfGainCurve);
}

float vsc32NativePitchDomain(const float lfoOutput,
                             const float pitchLfoDepth,
                             const float pitchBase,
                             const float pitchEnvelope,
                             const float portamento) noexcept {
  // Preserve FUN_001B1E79's x87 accumulation order. These operands are kept
  // explicit because the private producer-side pitch units are not inferred
  // from the public MIDI state.
  auto value = lfoOutput * pitchLfoDepth;
  value += pitchBase;
  value += pitchEnvelope;
  value += portamento;
  return value;
}

float vsc32NativeTvfTarget(const float tvfEnvelope,
                           const float lfoOutput,
                           const float tvfEnvelopeDepth,
                           const float tvfLfoDepth,
                           const float tvfBaseCutoff,
                           const float tvfBaseScale) noexcept {
  // FUN_001B21AD performs the first two additions while the value is still
  // in producer cutoff-domain units, then adds the envelope contribution.
  auto cutoff = lfoOutput * tvfLfoDepth;
  cutoff += tvfBaseCutoff;
  cutoff += tvfEnvelope * tvfEnvelopeDepth;
  return vsc32TvfCutoffConvert(cutoff) * tvfBaseScale;
}

float vsc32NativeLfoWaveform(const std::uint8_t waveform,
                             const float phase) noexcept {
  if (!std::isfinite(phase)) return 0.0F;
  switch (waveform) {
    case 0U: {
      // FUN_001B199D uses a truncating x87 FISTP after multiplying by 100.
      // B1A89/B1AA6 index adjacent entries from 1A3978, whose index zero is
      // zero. The existing generated span starts four bytes later (indices
      // 1..100), so rotate that span rather than shifting the native phase.
      const auto position = phase * 100.0F;
      const auto truncated = static_cast<int>(std::trunc(position));
      const auto index = ((truncated % 100) + 100) % 100;
      const auto fraction = position - static_cast<float>(truncated);
      const auto& table = vsc32NativeLfoTablesDetail::sine;
      const auto current = table[static_cast<std::size_t>((index + 99) % 100)];
      const auto next = table[static_cast<std::size_t>(index)];
      // The original difference, interpolation and addition have one final
      // float store. Double retains these operands without early float spills;
      // this does not claim exact x87 extended-precision execution.
      return static_cast<float>(double(current) + double(fraction) *
          (double(next) - double(current)));
    }
    case 1U:
      return phase < 0.5F ? -1.0F : 1.0F;
    case 2U:
      return static_cast<float>(double(phase) * 2.0 - 1.0);
    case 3U:
      return static_cast<float>(phase < 0.5F ? double(phase) * 4.0 - 1.0
          : 1.0 - (double(phase) - 0.5) * 4.0);
    default:
      return 0.0F;
  }
}

bool vsc32NativeLfoStep(Vsc32NativeLfoState& state,
                        const std::uint8_t waveform,
                        const std::uint16_t phaseDenominator,
                        const std::uint16_t updateInterval,
                        const float fadeStep) noexcept {
  // FUN_001B199D gates the expensive waveform branch on the voice's +0xc4
  // update interval.  Keep the equality test and the one-count delay exact;
  // this is observable for short deterministic captures.
  if (state.updateCounter != updateInterval) {
    // B19C7..B19D5 ADD CX,1 stores the low16 word, including wrap. A live
    // interval reduction can leave the counter above its new interval.
    state.updateCounter=static_cast<std::uint16_t>(state.updateCounter+1U);
    return false;
  }

  const auto denominator = std::max<std::uint16_t>(phaseDenominator, 1U);
  // B19F2..B1A07 retains 1/denominator through the addition and only then
  // stores phase; rounding the reciprocal first changes long-period clocks.
  state.phase = static_cast<float>(double(state.phase) +
      1.0 / double(denominator));
  if (state.phase >= 1.0F) state.phase -= 1.0F;
  // The owner advances the fade accumulator after selecting the waveform and
  // clamps positive overflow to its unity endpoint.
  // B1A4B..B1A4F skips waveform evaluation for selectors above three.
  // Those selectors occur in admitted owner tones; they are not aliases.
  if (waveform <= 3U)
    state.output = vsc32NativeLfoWaveform(waveform, state.phase);
  state.fade += fadeStep;
  if (state.fade >= 1.0F) state.fade = 1.0F;
  if (!std::isfinite(state.fade)) state.fade = 1.0F;
  state.output *= state.fade;
  state.updateCounter = 0U;
  return true;
}

float vsc32NativeTvfPackedStep(
    Vsc32NativeTvfPackedState& state,
    const Vsc32NativeTvfPackedParameters& parameters,
    const float input) noexcept {
  if (!std::isfinite(input)) return 0.0F;
  const auto test = saturateTvf20(static_cast<std::int64_t>(std::trunc(
      std::clamp(input, -1.0F, 1.0F) * 524287.0F)));
  const auto coefficientA = static_cast<std::int32_t>(
      static_cast<std::int8_t>(parameters.filterWord >> 8U));
  const auto coefficientB = static_cast<std::int32_t>(
      static_cast<std::int8_t>((parameters.filterWord >> 1U) & 0x7fU));
  const auto coefficientC = static_cast<std::int32_t>(std::clamp(
      static_cast<int>(parameters.resonance), -128, 127));

  // Scalar form of the owner D4E10 lane sequence. The shifts and guard-bit
  // additions correspond to its packed multiply/shift/add operations; the
  // private coefficient-generation join remains explicit at the boundary.
  const auto v2 = saturateTvf20(
      static_cast<std::int64_t>(state.reg3) +
      tvfRoundedProduct(state.reg1, coefficientA, 6U));
  const auto v1 = saturateTvf20(
      static_cast<std::int64_t>(v2) +
      tvfRoundedProduct(state.reg1, coefficientB, 13U));
  const auto subvar = saturateTvf20(
      static_cast<std::int64_t>(v1) +
      tvfRoundedProduct(state.reg1, coefficientC, 6U));
  const auto v3 = saturateTvf20(static_cast<std::int64_t>(test) - subvar);
  const auto v4 = saturateTvf20(
      static_cast<std::int64_t>(state.reg1) +
      tvfRoundedProduct(v3, coefficientA, 6U));
  const auto v5 = saturateTvf20(
      static_cast<std::int64_t>(v4) +
      tvfRoundedProduct(v3, coefficientB, 13U));
  state.reg3 = v1;
  state.reg1 = v5;
  const auto output = parameters.selectResonantOutput ? v3 : v1;
  return static_cast<float>(output) / 524287.0F;
}

namespace {

std::int16_t saturatingAdd16(const std::int32_t value) noexcept {
  return static_cast<std::int16_t>(std::clamp(value, -32768, 32767));
}

std::int16_t signedHighWord16(const std::int16_t left,
                              const std::int16_t right) noexcept {
  const auto product = static_cast<std::int32_t>(left) *
                       static_cast<std::int32_t>(right);
  return static_cast<std::int16_t>(
      static_cast<std::uint32_t>(product) >> 16U);
}

std::int16_t wrappingShiftLeft16(const std::int16_t value,
                                 const unsigned count) noexcept {
  return static_cast<std::int16_t>(
      static_cast<std::uint16_t>(value) << count);
}

std::int32_t wrappingAdd32(const std::int32_t left,
                           const std::int32_t right) noexcept {
  return static_cast<std::int32_t>(
      static_cast<std::uint32_t>(left) + static_cast<std::uint32_t>(right));
}

std::int32_t wrappingNeg32(const std::int32_t value) noexcept {
  return static_cast<std::int32_t>(
      0U - static_cast<std::uint32_t>(value));
}

} // namespace

std::int16_t vsc32NativeD4E10ReducePackedAccumulator(
    const Vsc32NativeD4E10PackedAccumulator& accumulator) noexcept {
  // FUN_001D4B89 performs PSRLQ 32/PADDSW, then PSRLQ 16/PADDSW.  In the
  // little-endian qword lane order this is (a+c) saturated, (b+d) saturated,
  // followed by a saturated sum of those two intermediate lanes.
  const auto first = saturatingAdd16(
      static_cast<std::int32_t>(accumulator.lanes[0]) +
      static_cast<std::int32_t>(accumulator.lanes[2]));
  const auto second = saturatingAdd16(
      static_cast<std::int32_t>(accumulator.lanes[1]) +
      static_cast<std::int32_t>(accumulator.lanes[3]));
  return saturatingAdd16(static_cast<std::int32_t>(first) + second);
}

Vsc32NativeD4E10ReducedFrame vsc32NativeD4E10ReduceFrame(
    const std::array<Vsc32NativeD4E10PackedAccumulator, 5U>& accumulators)
    noexcept {
  Vsc32NativeD4E10ReducedFrame result{};
  for (std::size_t index = 0U; index < result.lanes.size(); ++index)
    result.lanes[index] = vsc32NativeD4E10ReducePackedAccumulator(
        accumulators[index]);
  return result;
}

std::array<float,5U> vsc32NativeD4E10ExpandFrame(
    const Vsc32NativeD4E10ReducedFrame& frame) noexcept {
  return {float(frame.lanes[0]),float(frame.lanes[1]),
      float(frame.lanes[2])*4.0F,float(frame.lanes[3])*2.0F,
      float(frame.lanes[4])*2.0F};
}

void vsc32NativeD4E10AccumulateFrame(
    std::array<Vsc32NativeD4E10PackedAccumulator,5U>& frame,
    const std::uint8_t slot, const std::int16_t postGainWord,
    const std::array<std::int16_t,5U>& coefficients) noexcept {
  if(slot>=4U) return;
  for(std::size_t output=0;output<frame.size();++output) {
    const auto word=wrappingShiftLeft16(
        signedHighWord16(postGainWord,coefficients[output]),1U);
    frame[output].lanes[slot]=saturatingAdd16(
        int(frame[output].lanes[slot])+int(word));
  }
}

void vsc32NativeD4E10AccumulateMonoFrame(
    Vsc32NativeD4E10PackedAccumulator& mono,
    const std::uint8_t slot, const std::int16_t postGainWord) noexcept {
  if(slot>=mono.lanes.size()) return;
  mono.lanes[slot]=saturatingAdd16(int(mono.lanes[slot])+int(postGainWord));
}

void vsc32NativeD4E10RouteMonoFrame(
    std::array<Vsc32NativeD4E10PackedAccumulator,5U>& frame,
    const Vsc32NativeD4E10PackedAccumulator& mono,
    const std::array<std::array<std::int16_t,5U>,4U>& firstFourCoefficients)
    noexcept {
  for(std::uint8_t slot=0;slot<mono.lanes.size();++slot)
    vsc32NativeD4E10AccumulateFrame(
        frame,slot,mono.lanes[slot],firstFourCoefficients[slot]);
}

std::array<std::int16_t,2U> vsc32NativePackedOutputFrame(
    const std::array<std::int16_t,2U>& input,
    Vsc32NativeOutputMasterState& master) noexcept {
  std::array<std::int16_t,2U> result{};
  for(std::size_t side=0;side<result.size();++side)
    result[side]=wrappingShiftLeft16(
        signedHighWord16(input[side],master.currentFixed),1U);
  master.currentFixed=std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(master.currentFixed)+
      static_cast<std::uint16_t>(master.deltaFixed)));
  return result;
}

std::array<std::int16_t,2U> vsc32NativeFloatOutputFrame(
    const std::array<float,2U>& pcmUnits,
    Vsc32NativeOutputMasterState& master) noexcept {
  std::array<std::int16_t,2U> result{};
  for(std::size_t side=0;side<result.size();++side) {
    const auto product=double(pcmUnits[side])*master.currentFloat;
    if(product>=32767.0) result[side]=32767;
    else if(!std::isfinite(product) || std::trunc(product)<-32768.0)
      result[side]=-32768;
    else result[side]=static_cast<std::int16_t>(std::trunc(product));
  }
  // D4301 FADD keeps the accumulator; no per-frame float memory store.
  // Double approximates x87 retention without claiming 64-bit mantissa parity.
  master.currentFloat+=double(master.deltaFloat);
  return result;
}

  std::int16_t vsc32NativeD4E10InterpolateWord(
    const std::int8_t lower, const std::int8_t upper,
    const std::uint16_t fractionQ15) noexcept {
  // The byte widening is a signed left shift by eight, matching the owner's
  // `PUNPCKLBW`/mask projection of the decoded signed-8-bit PCM bytes.
  const auto lower16 = static_cast<std::int16_t>(
      static_cast<std::int32_t>(lower) * 256);
  const auto upper16 = static_cast<std::int16_t>(
      static_cast<std::int32_t>(upper) * 256);
  const auto lowerHalf = static_cast<std::int16_t>(lower16 >> 1);
  const auto upperHalf = static_cast<std::int16_t>(upper16 >> 1);
  const auto delta = saturatingAdd16(
      static_cast<std::int32_t>(upperHalf) - lowerHalf);
  // PMULHW returns the signed high word of the 16x16 product. The owner
  // fraction is masked to 0x7fff before this operation.
  const auto product = static_cast<std::int16_t>(
      (static_cast<std::int32_t>(delta) *
       static_cast<std::int32_t>(fractionQ15 & 0x7fffU)) >> 16);
  const auto scaledProduct = wrappingShiftLeft16(product,1U);
  const auto interpolatedHalf = saturatingAdd16(
      static_cast<std::int32_t>(scaledProduct) + lowerHalf);
  return wrappingShiftLeft16(interpolatedHalf,1U);
  }

  float vsc32NativeD4E10Interpolate(const std::int8_t lower,
      const std::int8_t upper, const std::uint16_t fractionQ15) noexcept {
    return float(vsc32NativeD4E10InterpolateWord(lower,upper,fractionQ15))/32768.0F;
  }

  std::optional<Vsc32NativePhaseGeometry> vsc32NativePhaseGeometry(
      const std::uint32_t sampleLength, const std::uint16_t loopLength) noexcept {
    if(sampleLength<2U || sampleLength>65535U || loopLength>=sampleLength)
      return std::nullopt;
    return Vsc32NativePhaseGeometry{
        static_cast<std::int32_t>((sampleLength-loopLength-1U)<<15U),
        static_cast<std::int32_t>(((sampleLength-1U)<<15U)-1U),
        static_cast<std::int32_t>(std::uint32_t(loopLength)<<15U)};
  }

  std::uint32_t vsc32NativePitchPhaseIncrement(const float ratio,
      const std::uint16_t loopLength) noexcept {
    if(!std::isfinite(ratio) || ratio<0.0F) return 0;
    const float limited=std::min(ratio,float(loopLength));
    const auto whole=static_cast<std::uint16_t>(std::trunc(limited));
    const auto fraction=static_cast<std::uint16_t>(std::trunc(
        (double(limited)-double(whole))*32768.0));
    return (std::uint32_t(whole)<<15U)+std::uint32_t(fraction);
  }

  std::int32_t vsc32NativePhaseAdvance(const std::int32_t phase,
      const std::int32_t increment, const Vsc32NativePhaseGeometry& geometry) noexcept {
    auto next=wrappingAdd32(phase,increment);
    if(next>geometry.endMinusOneQ15)
      next=wrappingAdd32(next,wrappingNeg32(geometry.loopDeltaQ15));
    return next;
  }

  float vsc32NativeD4E10SampleAt(
      const std::span<const std::int8_t> pcm, const std::uint32_t sampleLength,
      const std::uint16_t loopLength, const std::uint8_t loopMode,
      const std::uint64_t phaseQ15) noexcept {
    if (sampleLength == 0U || sampleLength > pcm.size()) return 0.0F;
    if (loopMode == 0U && loopLength > sampleLength) return 0.0F;
    const auto last = static_cast<std::size_t>(sampleLength - 1U);
    const auto fixedPhase = std::min<std::uint64_t>(
        phaseQ15, static_cast<std::uint64_t>(last) << 15U);
    const auto lower = std::min<std::size_t>(
        static_cast<std::size_t>(fixedPhase >> 15U), last);
    auto upper = std::min(lower + 1U, last);
    if (lower == last && loopMode == 0U && loopLength > 0U)
      upper = static_cast<std::size_t>(sampleLength - loopLength);
    return vsc32NativeD4E10Interpolate(
        pcm[lower], pcm[upper],
        static_cast<std::uint16_t>(fixedPhase & 0x7fffU));
  }

  std::int16_t vsc32NativeD4E10LaneWordStep(
      Vsc32NativeD4E10LaneState& state,
      const std::span<const std::int8_t> pcm,
      const std::uint32_t sampleLength, const std::uint16_t loopLength,
      const std::uint8_t loopMode, const bool tvfEnabled) noexcept {
    const auto sample = vsc32NativeD4E10SampleAt(
        pcm, sampleLength, loopLength, loopMode,
        static_cast<std::uint32_t>(state.phaseQ15));
    const auto sampleWord = static_cast<std::int16_t>(std::clamp(
        std::llround(static_cast<double>(sample) * 32768.0), -32768LL,
        32767LL));

    // The owner forms the residual as PCMPEQW/XOR history, then two PADDSW
    // operations (add the all-lanes-one constant, then add the sample). This
    // differs from a plain saturated subtraction at the -32768 edge.
    const auto negatedHistory = saturatingAdd16(
        static_cast<std::int32_t>(static_cast<std::int16_t>(
            static_cast<std::uint16_t>(~state.filterHistory))) + 1);
    const auto residual = saturatingAdd16(
        static_cast<std::int32_t>(negatedHistory) + sampleWord);
    // MM0 = history + (residual * coeff >> 15), matching PMULHW/PSLLW 1
    // followed by PADDSW.  The packed left shift itself wraps at 16 bits.
    const auto historyDelta = wrappingShiftLeft16(
        signedHighWord16(residual, state.filterCoefficient), 1U);
    if(tvfEnabled)
      state.filterHistory = saturatingAdd16(
          static_cast<std::int32_t>(state.filterHistory) + historyDelta);

    std::int16_t selected{};
    if (!tvfEnabled || state.outputSelector == 0U)
      selected = sampleWord;
    else if (state.outputSelector == 1U)
      selected = state.filterHistory;
    else if (state.outputSelector == 2U)
      selected = residual;

    const auto outputWord = wrappingShiftLeft16(
        signedHighWord16(selected, state.outputCoefficient), 1U);
    if(tvfEnabled)
      state.filterCoefficient = saturatingAdd16(
          static_cast<std::int32_t>(state.filterCoefficient) -
          state.filterCoefficientDelta);
    state.outputCoefficient = saturatingAdd16(
        static_cast<std::int32_t>(state.outputCoefficient) -
        state.outputCoefficientDelta);

    // PADDD/PCMPGTD/PSUBD phase update with defined 32-bit wrap semantics.
    state.phaseQ15 = wrappingAdd32(state.phaseQ15, state.phaseIncrementQ15);
    if (state.phaseQ15 > state.phaseEndMinusOneQ15)
      state.phaseQ15 = wrappingAdd32(state.phaseQ15,
                                     wrappingNeg32(state.phaseLoopDeltaQ15));
    return outputWord;
  }

  float vsc32NativeD4E10LaneStep(Vsc32NativeD4E10LaneState& state,
      const std::span<const std::int8_t> pcm, const std::uint32_t sampleLength,
      const std::uint16_t loopLength, const std::uint8_t loopMode) noexcept {
    const auto word=vsc32NativeD4E10LaneWordStep(state,pcm,sampleLength,
        loopLength,loopMode);
    // Preserve the old inspection helper's contribution-history projection.
    // Production packed mixing must instead add this word to the shared
    // per-FRAME qwords through vsc32NativeD4E10AccumulateFrame.
    for(std::size_t index=0;index<state.accumulators.size();++index) {
      const auto contribution=wrappingShiftLeft16(
          signedHighWord16(word,state.accumulatorCoefficients[index]),1U);
      state.accumulators[index]=saturatingAdd16(
          int(state.accumulators[index])+int(contribution));
    }
    return float(word)/32768.0F;
  }

void vsc32NativeTvfCoefficientRampConfigure(
    Vsc32NativeTvfCoefficientRampState& state, const Vsc32RateMode mode,
    const std::uint8_t filterMode, const float convertedRatio, const float baseHz,
    const std::uint32_t blockFrames) noexcept {
  const float nativeRate = mode == Vsc32RateMode::rate11025 ? 11025.0F :
      mode == Vsc32RateMode::rate44100 ? 44100.0F : 22050.0F;
  auto cutoff = convertedRatio * baseHz;
  if (!std::isfinite(cutoff)) cutoff = 0.0F;
  if (filterMode <= 1U)
    cutoff = std::min(cutoff, vsc32TvfCutoffCap(mode, filterMode));
  state.cutoffHz = cutoff;
  const auto coefficient = static_cast<double>(6.2831854820251465F) *
      static_cast<double>(cutoff) / static_cast<double>(nativeRate);
  const auto scaled = std::trunc(coefficient * 32768.0);
  std::int16_t fixed = 0;
  if (std::isfinite(scaled) &&
      scaled >= static_cast<double>(std::numeric_limits<std::int32_t>::min()) &&
      scaled <= static_cast<double>(std::numeric_limits<std::int32_t>::max())) {
    fixed = std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(
        static_cast<std::int32_t>(scaled)));
    if (fixed < 0) fixed = 32767;
  }
  // B21AD keeps old+100, target+104 and delta+108 separately; its fixed
  // companions at +10C/+10E/+110 use signed integer division toward zero.
  state.current = state.target;
  state.currentFixed = state.targetFixed;
  state.target = static_cast<float>(coefficient);
  state.targetFixed = fixed;
  state.outputSelector = filterMode == 0U ? 1U : filterMode == 1U ? 2U : 0U;
  state.delta = blockFrames == 0U ? 0.0F :
      (state.current - state.target) / static_cast<float>(blockFrames);
  state.deltaFixed = blockFrames == 0U ? 0 : static_cast<std::int16_t>(
      (static_cast<std::int32_t>(state.currentFixed) - fixed) /
      static_cast<std::int32_t>(blockFrames));
}

void vsc32NativeTvfCoefficientRampStep(
    Vsc32NativeTvfCoefficientRampState& state) noexcept {
  state.current -= state.delta;
  state.currentFixed = static_cast<std::int16_t>(std::clamp(
      static_cast<std::int32_t>(state.currentFixed) - state.deltaFixed,
      -32768, 32767));
}

void Vsc32TvfRamp::configure(const Vsc32RateMode mode,
                             const std::uint8_t filterMode,
                             const std::uint32_t blockFrames,
                             const float convertedCutoff,
                             const float baseScale,
                             const float fixedScale) noexcept {
  const auto cap = vsc32TvfCutoffCap(mode, filterMode);
  const auto target = std::min(convertedCutoff * baseScale, cap);
  const auto targetFixedFloat = std::max(0.0F, target * fixedScale);
  state_.previousTarget = state_.target;
  state_.previousFixed = state_.targetFixed;
  state_.target = target;
  state_.targetFixed = static_cast<std::int32_t>(std::trunc(targetFixedFloat));
  if (blockFrames == 0U) {
    state_.floatStep = 0.0F;
    state_.fixedStep = 0;
    return;
  }
  // FUN_001B21AD keeps the float cutoff in its native table units and the
  // fixed-point companion in a separate 16-bit lane. The prior implementation
  // accidentally mixed those domains when computing the float ramp.
  state_.floatStep = (state_.previousTarget - target) /
                     static_cast<float>(blockFrames);
  state_.fixedStep = static_cast<std::int32_t>(
      static_cast<float>(state_.previousFixed - state_.targetFixed) /
      static_cast<float>(blockFrames));
}

} // namespace gehenna::adel::backends
