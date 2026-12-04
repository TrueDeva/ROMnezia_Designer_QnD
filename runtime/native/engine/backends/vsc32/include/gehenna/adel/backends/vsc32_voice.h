#pragma once

#include "gehenna/adel/backends/vsc32_waveset.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace gehenna::adel::backends {

struct Vsc32TvaParameters {
  std::array<std::uint16_t, 5U> durations{};
  std::array<float, 5U> targets{};
  std::uint8_t shapeMask{};
  float lfoDepth{};
  float baseGain{1.0F};
};

struct Vsc32TvaRuntime {
  std::uint8_t stageIndex{};
  std::uint16_t stageCounter{};
  float current{};
  std::array<float, 5U> linearSteps{};
  std::array<float, 5U> curveScales{};
  std::array<float, 5U> curveBases{};
  float lfoScale{};
  // B0813's note-off command preserves the reached level as parameter +0x34
  // and replaces the release delta with its negation. Keep that transient
  // target separate from immutable prepared targets so reset is reproducible.
  float releaseStart{};
  std::uint16_t releaseDuration{1U};
  bool releaseGate{};
  bool completion{};
};

/** Scalar transcription of the recovered FUN_001B1BD5 stage consumer.
 * Producer lookup-table units are deliberately external: callers supply the
 * prepared durations, targets, and per-stage recurrence values. */
class Vsc32TvaStage final {
public:
  struct State {
    Vsc32TvaParameters parameters{};
    std::array<float, 5U> configuredLinearSteps{};
    std::array<float, 5U> configuredCurveScales{};
    std::array<float, 5U> configuredCurveBases{};
    Vsc32TvaRuntime runtime{};
  };

  void configure(const Vsc32TvaParameters& parameters,
                 const std::array<float, 5U>& linearSteps,
                 const std::array<float, 5U>& curveScales,
                 const std::array<float, 5U>& curveBases,
                 float lfoScale) noexcept;
  void reset() noexcept;
  /** Update the per-frame B199D LFO output consumed by B1BD5. */
  void setLfoScale(float lfoScale) noexcept { runtime_.lfoScale = lfoScale; }
  void step() noexcept;
  void beginRelease() noexcept;

  [[nodiscard]] const Vsc32TvaRuntime& runtime() const noexcept { return runtime_; }
  [[nodiscard]] float gain() const noexcept;
  [[nodiscard]] State snapshot() const noexcept {
    return {parameters_, configuredLinearSteps_, configuredCurveScales_,
            configuredCurveBases_, runtime_};
  }
  void restore(const State& state) noexcept {
    parameters_ = state.parameters;
    configuredLinearSteps_ = state.configuredLinearSteps;
    configuredCurveScales_ = state.configuredCurveScales;
    configuredCurveBases_ = state.configuredCurveBases;
    runtime_ = state.runtime;
  }

private:
  Vsc32TvaParameters parameters_{};
  std::array<float, 5U> configuredLinearSteps_{};
  std::array<float, 5U> configuredCurveScales_{};
  std::array<float, 5U> configuredCurveBases_{};
  Vsc32TvaRuntime runtime_{};
};

[[nodiscard]] std::int32_t vsc32TvaFixedGain(float gain,
                                               float fixedScale) noexcept;

/** B1DB0/B14A1/B1580 coefficient conversion: retained product is compared
 * with 32767, positive overflow caps there, otherwise FTOL's LOW signed
 * word is used. Negative values wrap; there is no negative saturation. */
[[nodiscard]] std::int16_t vsc32NativeMixerCoefficient(
    float value, float multiplyScale = 32767.0F) noexcept;

/** Original B1BD5 gain has separate float and signed-word ramps. A quantum
 * starts from the PREVIOUS TARGET, not the reached value after truncated
 * integer steps. Call configure twice at new-voice admission, as B0813 does. */
struct Vsc32NativeTvaGainRampState {
  float current{}, target{}, delta{};
  std::int16_t currentFixed{}, targetFixed{}, deltaFixed{};
};
void vsc32NativeTvaGainRampConfigure(Vsc32NativeTvaGainRampState& state,
    float target, std::uint16_t quantumFrames) noexcept;
/** Observe current gain before stepping: D4F98 multiplies, then PSUBSW. */
void vsc32NativeTvaGainRampStep(Vsc32NativeTvaGainRampState& state) noexcept;

/** A6ED0/ADB90 send producer. The externally recovered host level remains an
 * explicit input; reverb has the additional original float32 0.6 factor. */
[[nodiscard]] float vsc32NativeSendLevel(std::uint8_t partSend,
    std::uint8_t keySend, float hostLevel, bool reverb) noexcept;
/** B1487..B1672 five coefficients in left/right/reverb/chorus/delay order. */
[[nodiscard]] std::array<std::int16_t,5U> vsc32NativeMixerCoefficients(
    const std::array<float,5U>& levels) noexcept;

/** Convert the shared SC-88 time lineage into a render-frame duration. This
 * remains the compatibility fallback when the VSC32 record does not expose
 * the extra modulation/key-follow lanes consumed by FUN_001A4C07. */
[[nodiscard]] std::uint32_t vsc32LineageTvaDurationFrames(
    std::uint8_t selector, double sampleRate) noexcept;

/** Pointer-free FUN_001B21AD TVF envelope state. These durations are native
 * control ticks, not implicitly milliseconds or host samples. The caller owns
 * the recovered control-clock join. Targets are parameter +0x90..+0xA4:
 * initial zero, four running targets, and the terminal note-off target. */
struct Vsc32TvfEnvelopeState {
  std::array<std::uint16_t, 5U> durations{};
  std::array<float, 6U> targets{};
  std::array<float, 5U> linearSteps{};
  float current{};
  std::uint8_t stageIndex{};
  std::uint16_t stageCounter{};
  bool completion{};
};

[[nodiscard]] Vsc32TvfEnvelopeState vsc32NativeTvfEnvelopeConfigure(
    const std::array<std::uint16_t, 5U>& durations,
    const std::array<float, 5U>& levels) noexcept;
void vsc32NativeTvfEnvelopeBeginRelease(Vsc32TvfEnvelopeState& state) noexcept;
void vsc32NativeTvfEnvelopeStep(Vsc32TvfEnvelopeState& state) noexcept;

/** FUN_001AFA5E plus ADB90's two velocity-time postprocessors. Raw partial
 * source offsets are +0x32..+0x36 (duration bytes), +0x39/+0x3A (map rows),
 * +0x3B/+0x3C (key-follow), and +0x3E/+0x3F (velocity sensitivity). Maps
 * remain externally prepared owner inputs: each family has 16 x 128 bytes.
 * Returned words count native control updates (250 samples at 22050 Hz),
 * not milliseconds. No guessed map fallback is admitted. */
struct Vsc32NativeTvfDurationInputs {
  std::array<std::uint8_t, 5U> durationSources{};
  std::array<std::uint8_t, 5U> partControls{64U, 64U, 64U, 64U, 64U};
  std::uint8_t key{};
  std::uint8_t attackMapSelector{};
  std::uint8_t releaseMapSelector{};
  std::uint8_t attackKeyFollow{64U};
  std::uint8_t releaseKeyFollow{64U};
  std::uint8_t admittedVelocity{127U};
  std::array<std::uint8_t, 2U> velocitySources{64U, 64U};
};

[[nodiscard]] std::optional<std::array<std::uint16_t, 5U>>
vsc32NativeTvfDurations(const Vsc32NativeTvfDurationInputs& inputs,
    std::span<const std::uint8_t> attackMaps,
    std::span<const std::uint8_t> releaseMaps,
    std::span<const std::uint16_t> indexTable,
    std::span<const float> curveTable) noexcept;

[[nodiscard]] float vsc32TvfCutoffCap(Vsc32RateMode mode,
                                       std::uint8_t filterMode) noexcept;

struct Vsc32TvfRampState {
  float previousTarget{};
  std::int32_t previousFixed{};
  float target{};
  std::int32_t targetFixed{};
  float floatStep{};
  std::int32_t fixedStep{};
};

/** B21AD's coefficient producer and block ramp, with pointer-free lanes.
 * `current`/`currentFixed` are OLD targets used by the first audio sample;
 * each subsequent D4E10 sample subtracts the deltas. The scalar coefficient
 * is 2*pi*cutoffHz/nativeRate; its fixed companion is a signed Q15 word.
 * Source filter mode 0 selects low-pass (1), mode 1 selects residual/high-
 * pass (2), and modes 2/3 select dry PCM (0). This is not a resonance biquad. */
struct Vsc32NativeTvfCoefficientRampState {
  float target{};
  float current{};
  float delta{};
  std::int16_t targetFixed{};
  std::int16_t currentFixed{};
  std::int16_t deltaFixed{};
  std::uint8_t outputSelector{};
  float cutoffHz{};
};

void vsc32NativeTvfCoefficientRampConfigure(
    Vsc32NativeTvfCoefficientRampState& state, Vsc32RateMode mode,
    std::uint8_t filterMode, float convertedRatio, float baseHz,
    std::uint32_t blockFrames) noexcept;
void vsc32NativeTvfCoefficientRampStep(
    Vsc32NativeTvfCoefficientRampState& state) noexcept;

/** Numeric lookup tables recovered from the hash-bound VSC.vxd producer.
 * These are derived machine constants, not owner WaveSet/PCM payload. The
 * spans point at immutable static storage and are safe to use from render. */
struct Vsc32NativeLookupTables {
  std::span<const float> tvfBase;
  std::span<const float> tvfScale;
  std::span<const float> tvaCurve;
  // Flattened [source-selector][selector] rows. The recovered VSC source
  // field uses five rows (0..4); row zero is the null mapping.
  std::span<const std::uint8_t> tvfModulationMap;
  std::uint8_t tvfModulationSourceRows{};
  // FUN_001A7260/DAT_001A0214 selector base and DAT_001A0314 curve.
  std::span<const std::uint16_t> tvaIndex;
  std::span<const float> tvaDurationCurve;
  // A4C07's private duration-map families.  Only the first 128 entries are
  // admitted: ADB90 clamps its runtime key byte to 1..127 and the following
  // bytes are adjacent native objects rather than map storage.
  std::span<const std::uint8_t> tvaAttackMap1;
  std::span<const std::uint8_t> tvaAttackMap4;
  std::span<const std::uint8_t> tvaReleaseMap1;
  std::span<const std::uint8_t> tvaReleaseMap4;
  // FUN_001A4A29/DAT_001A1EB0 owner rows.  The first dimension is the
  // selected pointer-table source and the second is the byte selector.
  std::span<const std::uint8_t> tvfGainMap;
  // FUN_001A4A29/DAT_001A1EF0 owner rows.  Sources 0..20 are retained so
  // selectors 16, 17, and 20 remain addressable without pointer semantics.
  std::span<const std::uint8_t> tvfGainModulationMap;
  // FUN_001A4A29/DAT_0019FB24, indexed by the clamped signed range -240..240
  // with a +240 bias into this 481-entry immutable table.
  std::span<const float> tvfGainCurve;
};

[[nodiscard]] const Vsc32NativeLookupTables&
vsc32NativeLookupTables() noexcept;

[[nodiscard]] std::uint8_t vsc32TvfBaseIndex(
    std::uint8_t selectorA, std::uint8_t selectorB) noexcept;

/** FUN_001AFA08: (source & 0x7f - 64) * 0.015625 for five bytes. */
[[nodiscard]] std::array<float, 5U> vsc32TvfEnvelopeLevels(
    std::span<const std::uint8_t, 5U> sources) noexcept;

/** FUN_001AF880: resolve the clamped index through DAT_001A2D78. */
[[nodiscard]] std::optional<float> vsc32TvfBaseScale(
    std::uint8_t selectorA, std::uint8_t selectorB,
    std::span<const float> baseTable) noexcept;

/** FUN_001AFB96: resolve DAT_001A1EB0/DAT_001A2F7C and apply the exact
 * signed modulation scale and +/-9600 clamp. The map is flattened as
 * map[sourceSelector * 256 + selector]. */
[[nodiscard]] std::optional<float> vsc32TvfModulation(
    std::uint8_t sourceSelector, std::uint8_t source19,
    std::uint8_t selector, std::span<const std::uint8_t> map,
    std::span<const float> scaleTable) noexcept;

/** FUN_001AF999: producer-state + instrument-state cutoff/base join. */
[[nodiscard]] float vsc32TvfBaseCutoff(float producerState,
                                       float instrumentState) noexcept;

/** FUN_001B20A4: convert the producer's signed cutoff value to its octave
 * ratio. The owner first stores float32 `(value * 10) + 0.5`, then truncates
 * toward zero (FISTP with control word 0x0F7F) to an integer index,
 * then evaluates a factored 12,000-index-per-octave table. The implementation
 * preserves that decomposition with immutable mathematical factors; it does
 * not use the old, incorrect `value / 12000` shortcut. Inputs are clamped to
 * the producer's proven +/-9600 range. */
[[nodiscard]] float vsc32TvfCutoffConvert(float cutoffIndex) noexcept;

/** Original B20A4 factors loaded once from an explicitly supplied owner
 * image. Admitted geometry: low 256, high 47, positive octaves 9, negative
 * octaves 8. These are views, not bundled ROM/driver data. The same converter
 * serves both pitch phase and TVF cutoff domains. */
struct Vsc32NativeExponentTables {
  std::span<const float> lowFactors;
  std::span<const float> highFactors;
  std::span<const float> positiveOctaves;
  std::span<const float> negativeOctaves;
};

/** Exact original factor/index/operation-order join. Missing or malformed
 * admitted tables return nullopt instead of silently guessing a waveform. */
[[nodiscard]] std::optional<float> vsc32NativePitchRatioFromTables(
    float cents, const Vsc32NativeExponentTables& tables) noexcept;

/** FUN_001AF9AD: selector-scaled LFO depth with the owner complement branch. */
[[nodiscard]] float vsc32TvfLfoDepth(std::uint8_t selector,
                                     float selectorScale,
                                     float stateScale,
                                     float stateOffset,
                                     float complement) noexcept;

/** Exact FUN_001AF9AD owner constants: DAT_001A0A40 is 18.897638,
 * DAT_001A01FC is zero, and the high selector bit takes the complement
 * branch. Mutable stateScale is global +0x12FB6C and partOffset is the
 * native per-part aggregate +0x328; both are explicit preparation inputs. */
[[nodiscard]] float vsc32NativeTvfLfoDepth(std::uint8_t selector,
                                           float stateScale,
                                           float partOffset = 0.0F) noexcept;

/** FUN_001A935E period selector.  The returned value is the owner's bounded
 * update interval after the signed tone/key selector join. */
[[nodiscard]] std::uint16_t vsc32NativeLfoInterval(
    std::uint8_t selector, std::uint8_t keySelector) noexcept;

/** FUN_001A93D3 phase-denominator selector.  The third operand is the
 * signed runtime +0x308 adjustment; the normal initialized owner lane is 0. */
[[nodiscard]] std::uint16_t vsc32NativeLfoPhaseDenominator(
    std::uint8_t toneSelector, std::uint8_t instrumentSelector,
    std::int32_t runtimeOffset = 0) noexcept;

/** FUN_001A9297 pitch-domain producer. The signed tone lane is joined with
 * the initialized channel +0x4e selector, looked up in DAT_001A073C, scaled
 * by the owner's 0.1 constant, and added only for non-negative results. */
[[nodiscard]] float vsc32NativePitchBase(
    std::uint8_t toneSelector, std::uint8_t channelSelector,
    float channelBase) noexcept;

/** Exact FUN_001AF8CF node +0x3c TVF-base producer. */
struct Vsc32NativeTvfBaseVoiceInputs {
  std::uint8_t key{};
  std::uint8_t sourceTableSelector{};
  std::uint8_t sourceScale{};
  std::uint8_t ownerKeyBias59{};
  std::uint8_t ownerKeyBias5a{};
  std::uint8_t globalKeyBias{};
  bool applyOwnerKeyBias{};
};

/** Return the exact selected-table result, or nullopt for an invalid row. */
[[nodiscard]] std::optional<float> vsc32NativeTvfBaseVoice3c(
    const Vsc32NativeTvfBaseVoiceInputs& inputs) noexcept;

/** FUN_001A9240 TVA LFO-depth producer. All mutable owner operands remain
 * explicit inputs; this helper does not invent channel/runtime state. */
[[nodiscard]] float vsc32NativeTvaLfoDepth(
    std::uint8_t partialSelector, float channelQuadrature,
    float partialScale, float globalScale) noexcept;

/** FUN_001A4D90 TVA base-gain producer. The multiplication order follows the
 * owner x87 sequence and keeps the runtime +0x300 lane explicit. */
[[nodiscard]] float vsc32NativeTvaBaseGain(
    float voiceScalar, float channelGain, float channelScale,
    float ownerConstant, float globalScale, float runtimeScale) noexcept;

/** Explicit private-state lanes consumed by the seven ADB90 callbacks. */
struct Vsc32NativeDrumCallbackInputs {
  float pitchBaseVoice30{};
  float pitchBaseState5c{};
  float pitchBaseState2f8{};
  float pitchBaseGlobal3834{};
  float pitchBaseGlobal3824{};
  float tvfBaseVoice3c{};
  float tvfBaseState320{};
  float tvaBaseVoice34{};
  float tvaBaseState40{};
  float tvaBaseState48{};
  float tvaBaseGlobal38284{};
  float tvaBaseGlobal3a578{};
  float tvaBaseState300{};
  std::uint8_t lfoPhaseTone0f{};
  std::uint8_t lfoPhaseState4d{};
  std::int32_t lfoPhaseState308{};
  std::uint8_t pitchLfoTone0e{};
  std::uint8_t pitchLfoState4e{};
  float pitchLfoState310{};
  std::uint8_t tvfLfoSelector2a{};
  float tvfLfoGlobal2fb6c{};
  float tvfLfoState328{};
  std::uint8_t tvaLfoSelector08{};
  float tvaLfoState318{};
  float tvaLfoPartial40{};
  float tvaLfoGlobal3a578{};
};

/** Five active-lane inputs reduced by FUN_001ACBC4 before its callback walk. */
struct Vsc32NativeDrumAggregateLanes {
  std::array<float, 5U> pitchBase{};
  std::array<float, 5U> tvfBase{};
  std::array<float, 5U> tvaGain{};
  std::array<std::int32_t, 5U> lfoPhase{};
  std::array<float, 5U> pitchLfo{};
  std::array<float, 5U> tvfLfo{};
  std::array<float, 5U> tvaLfo{};
};

/** Exact aggregate destinations written before FUN_001ABCEB is invoked. */
struct Vsc32NativeDrumAggregateOutputs {
  float pitchBaseAggregate2f8{};
  float tvfBaseAggregate320{};
  float tvaGainAggregate300{};
  std::int32_t lfoPhaseAggregate308{};
  float pitchLfoAggregate310{};
  float tvaLfoAggregate318{};
  float tvfLfoAggregate328{};
};

/**
 * Pointer-free projection of FUN_001ACBC4's mutable private parameter block.
 * The owner indexes this block as float slots +0..+14; retaining the slots
 * verbatim lets the native contract model change detection, the active-lane
 * gate, and the seven selector-specific derived writes without an owner
 * pointer.  Aggregates are updated only when the selected control changes.
 */
struct Vsc32NativeDrumControlState {
  std::array<float, 15U> privateSlots{};
  Vsc32NativeDrumAggregateOutputs aggregates{};
};

/** One decoded 0x41 private drum control update. */
struct Vsc32NativeDrumControlInputs {
  std::uint8_t selector{};
  std::uint8_t rawValue{};
  std::uint32_t parameterTableOffset{};
  float scale{};
  float multiplicativeBase{1.0F};
  float inactiveSentinel{};
  std::array<float, 5U> lanes{};
};

struct Vsc32NativeDrumControlResult {
  bool controlChanged{};
  bool callbackEligible{};
};

/** Apply one exact FUN_001ACBC4 selector update to caller-owned state. */
[[nodiscard]] Vsc32NativeDrumControlResult
vsc32NativeDrumApplyControl(
    Vsc32NativeDrumControlState& state,
    const Vsc32NativeDrumControlInputs& inputs) noexcept;

/** Reduce the five owner lanes in their recovered order. */
[[nodiscard]] Vsc32NativeDrumAggregateOutputs
vsc32NativeDrumAggregateReduce(
    const Vsc32NativeDrumAggregateLanes& lanes) noexcept;

/** Runtime slots written by the ADB90 callback walk. */
struct Vsc32NativeDrumCallbackOutputs {
  float runtime70{};
  float runtimeB0{};
  float runtime40{};
  std::uint16_t runtimeC2{};
  float runtime6C{};
  float runtimeAC{};
  float runtime3C{};
};

/**
 * Pointer-free projection of one owner callback-list node.  FUN_001ABCEB
 * walks three intrusive owner lists in order, but the native contract never
 * follows those pointers.  The caller supplies the already-decoded node
 * operands and the list ordinal (0, 1, or 2); this keeps the traversal
 * semantics exact while making malformed list membership fail closed.
 */
struct Vsc32NativeDrumCallbackNode {
  std::uint8_t listIndex{};
  Vsc32NativeDrumCallbackInputs inputs{};
};

/** Pointer-free FUN_001A51EA note-node initialization result. */
struct Vsc32NativeDrumNodeInitInputs {
  std::uint8_t listIndex{};
  std::uint8_t operand10{};
  std::uint8_t operand11{};
  std::uint8_t forwardedParam5{};
  std::uint32_t forwardedParam6{};
  std::uint32_t ownerNodeCount{};
  std::uint16_t globalSequence{};
  Vsc32NativeDrumCallbackInputs callbackInputs{};
};

struct Vsc32NativeDrumNodeInitResult {
  Vsc32NativeDrumCallbackNode node{};
  std::uint32_t ownerNodeCountAfter{};
  std::uint16_t nextGlobalSequence{};
  std::uint32_t nodeField14{};
  std::uint32_t nodeField38{};
  std::uint8_t operand10{};
  std::uint8_t operand11{};
  std::uint8_t forwardedParam5{};
  std::uint32_t forwardedParam6{};
};

/** Initialize the pointer-free observable fields written by FUN_001A51EA. */
[[nodiscard]] Vsc32NativeDrumNodeInitResult
vsc32NativeDrumInitializeNode(
    const Vsc32NativeDrumNodeInitInputs& inputs) noexcept;

struct Vsc32NativeDrumCallbackWalkResult {
  Vsc32NativeDrumCallbackOutputs outputs{};
  std::uint16_t visited{};
};

/** Execute the seven proven callback bodies without inferring private state. */
[[nodiscard]] Vsc32NativeDrumCallbackOutputs
vsc32NativeDrumCallbackLanes(
    const Vsc32NativeDrumCallbackInputs& inputs) noexcept;

/**
 * Execute one FUN_001ABCEB callback walk over caller-owned node snapshots.
 * `visitLimit` is the recovered owner +0x24 cap; a zero limit or a nonzero
 * global gate reproduces the owner's no-op path.  Each callback writes only
 * its corresponding runtime slot, so the final value is the last node in
 * owner list order, exactly as the callback writer does.
 */
[[nodiscard]] Vsc32NativeDrumCallbackWalkResult
vsc32NativeDrumCallbackWalk(
    std::span<const Vsc32NativeDrumCallbackNode> nodes,
    std::uint16_t visitLimit, std::uint8_t callbackSelector,
    bool globalCallbackGate) noexcept;

/**
 * FUN_001ADB90's parameter +0x11 velocity response.  The two selectors are
 * the instrument bytes at +0x52/+0x53; the result is clamped to 1..127 before
 * the producer fan-out.  This is intentionally separate from MIDI velocity
 * so every downstream producer can consume the same owner-transformed byte.
 */
[[nodiscard]] std::uint8_t vsc32NativeVelocityParameter(
    std::uint8_t midiVelocity, std::uint8_t velocityDepth,
    std::uint8_t velocityOffset) noexcept;

/** Exact FUN_001ADA26 pitch-envelope level producer inputs.  The owner uses
 * the tone's five level bytes, a tone-header scale row, the transformed
 * velocity byte, and the signed +0x18 source.  The private DAT_001A1D68
 * scale remains explicit until its owner table is recovered; no default is
 * substituted by the native contract. */
struct Vsc32NativePitchEnvelopeLevelInputs {
  std::uint16_t toneScaleTableValue{};
  std::array<std::uint8_t, 5U> levelSources{};
  std::uint8_t velocity{};
  std::uint8_t source18{};
  float sourceScale{};
  float levelScale{0.015625F};
  float base{};
};

/** Execute the five exact FUN_001ADA26 level lanes. */
[[nodiscard]] std::array<float, 5U> vsc32NativePitchEnvelopeLevels(
    const Vsc32NativePitchEnvelopeLevelInputs& inputs) noexcept;

/** Explicit operands for FUN_001AD7B0's static pitch-base producer.  The
 * selected 128-entry tone curve is supplied by the caller because the owner
 * pointer table identity is not part of the public WaveSet. */
struct Vsc32NativePitchBaseCentsInputs {
  // Original admitted key: pitch-class and tone-curve indices do not shift.
  std::uint8_t midiKey{};
  // Optional transformed key for KEY FOLLOW ONLY, matching part59/5A and
  // global138290. Assemble it as zoneKeyBase-192+zoneKeyA+zoneKeyB.
  bool useZoneKeyOverride{};
  std::int32_t zoneKeyBase{};
  std::uint8_t zoneKeyA{};
  std::uint8_t zoneKeyB{};
  std::uint8_t partialFine{};
  std::uint8_t partialCoarse{};
  std::uint8_t partialKeyFollow{};
  std::uint8_t descriptorRootKey{};
  std::uint16_t descriptorPitch{};
  float scaleTuning{};
  float globalPitch{};
};

/** Execute the exact static pitch-base arithmetic and selected tone-curve
 * join. Returns no value when the caller has not supplied the complete
 * 128-entry owner curve row. */
[[nodiscard]] std::optional<float> vsc32NativePitchBaseCents(
    const Vsc32NativePitchBaseCentsInputs& inputs,
    std::span<const float> selectedToneCurve) noexcept;

// FUN_001A7CE9 consumes four low nibbles in big-endian GS wire order, bounds
// the assembled word to 0x18..0x7e8 around center0x400, then applies0.1c. The
// reducer stores the four DT1 bytes separately, so keep the conversion at the
// typed native boundary rather than rebuilding it in the realtime renderer.
[[nodiscard]] float vsc32NativeGsMasterTuneCents(
    const std::array<std::uint8_t, 4U>& masterTune) noexcept;

// Standard MIDI RPN coarse/fine tuning is centered at 64 semitones and 8192
// fourteen-bit units respectively. The caller owns the policy for combining
// these live state lanes with the owner pitch-domain producers.
[[nodiscard]] float vsc32NativeCoarseTuneCents(
    std::uint8_t coarseTune) noexcept;
[[nodiscard]] float vsc32NativeFineTuneCents(
    std::uint16_t fineTune) noexcept;
// FUN_001A85F0's pitch-class scale row uses one cent per centered byte step.
[[nodiscard]] float vsc32NativeScaleTuneCents(
    std::uint8_t scaleTune) noexcept;

/**
 * Explicit input lanes for FUN_001A4A29, the owner's envelope-shaped TVA
 * gain producer.  The field names retain the owner byte offsets because the
 * table units and the private pointer-table initialization are not part of
 * the public VSC format.
 *
 * `mapTable` is the proven lower-bound view of DAT_001A1EB0 flattened as
 * [partial + 0x40][byte index], with 256 bytes per selected subtable.
 * `modulationMapTable` is the analogous DAT_001A1EF0 view used by the second
 * modulation branch.  The curve table is DAT_0019FB24 addressed by a clamped
 * signed index -0xF0..0xF0 and therefore requires at least 481 entries.  The
 * function returns std::nullopt when either table view is too small or the
 * owner ratio has a zero denominator; it never fabricates private table
 * values.
 */
struct Vsc32NativeTvfGainInputs {
  std::uint8_t stateSelector40{};
  std::uint8_t stateRatioLower41{};
  std::uint8_t stateRatioBase42{};
  std::uint8_t stateRatioUpper43{};
  std::uint8_t stateEnvelope44{};
  std::uint8_t stateGain45{};
  std::uint8_t stateModulationSelector46{};
  std::uint8_t stateModulationLevel47{};
  std::uint8_t parameterVelocity11{};
  std::uint8_t sourceGain0c{};
  std::uint8_t selectorArgument0c{};
  std::uint8_t argument10{};
  std::uint8_t argument14{}; // Descriptor FIRST BYTE (+0), not volume word +14.
  float modulationScale{};
  float modulationUnitScale{};
  float gainScale{};
};

/** Execute the bounded FUN_001A4A29 producer contract. */
[[nodiscard]] std::optional<float> vsc32NativeTvfEnvelopeGain(
    const Vsc32NativeTvfGainInputs& inputs,
    std::span<const std::uint8_t> mapTable,
    std::span<const std::uint8_t> modulationMapTable,
    std::span<const float> curveTable) noexcept;

/** Execute the same producer against the immutable recovered owner tables. */
[[nodiscard]] std::optional<float> vsc32NativeTvfEnvelopeGain(
    const Vsc32NativeTvfGainInputs& inputs,
    const Vsc32NativeLookupTables& tables) noexcept;

/** FUN_001B1E79 pitch-domain consumer. The owner adds the shared LFO output
 * times parameter +0x6C, parameter +0x70, the live pitch-envelope value, and
 * the live portamento value in that order before FUN_001B20A4 conversion. */
[[nodiscard]] float vsc32NativePitchDomain(
    float lfoOutput, float pitchLfoDepth, float pitchBase,
    float pitchEnvelope, float portamento) noexcept;

/** FUN_001B21AD TVF consumer. The owner forms the cutoff-domain sum in the
 * order LFO*+0xAC, +0xB0, envelope*+0xA8, converts it through the shared
 * cutoff table, then multiplies the result by +0x80. */
[[nodiscard]] float vsc32NativeTvfTarget(
    float tvfEnvelope, float lfoOutput, float tvfEnvelopeDepth,
    float tvfLfoDepth, float tvfBaseCutoff, float tvfBaseScale) noexcept;

/** FUN_001B199D waveform branch. The phase is deliberately not normalized:
 * the owner keeps a signed phase in the expanded voice record and only
 * subtracts one on the positive overflow path. */
[[nodiscard]] float vsc32NativeLfoWaveform(std::uint8_t waveform,
                                           float phase) noexcept;

/** Runtime state for the recovered FUN_001B199D LFO clock.  The owner only
 * evaluates the waveform when the update counter reaches the prepared
 * +0xc4 interval; otherwise the counter advances and the previous output is
 * retained.  Producer joins for +0xc1/+0xc2/+0xc4 and the initial phase/fade
 * values remain inputs to this bounded contract. */
struct Vsc32NativeLfoState {
  std::uint16_t updateCounter{};
  float phase{};
  float output{};
  float fade{1.0F};
};

/**
 * Scalar lane contract for the recovered D4E10 packed TVF core.  The owner
 * keeps two signed 20-bit history lanes and derives the three multiplier
 * terms from a packed cutoff word.  This remains the bounded fallback when
 * no exact owner lane row is supplied; it never fabricates owner table values.
 */
struct Vsc32NativeTvfPackedState {
  std::int32_t reg1{};
  std::int32_t reg3{};
};

struct Vsc32NativeTvfPackedParameters {
  std::uint16_t filterWord{};
  std::int16_t resonance{};
  bool selectResonantOutput{};
};

/**
 * Reproduce the owner D4E10 byte-pair interpolation lane. The owner widens
 * signed 8-bit PCM to a signed 16-bit lane, halves both endpoints, performs a
 * signed PMULHW with the masked Q15 fraction, then applies the two packed
 * left-shifts and saturating adds. Keeping this separate from the unresolved
 * mutable TVF coefficient chain prevents the latter from being smuggled into
 * the sample-cursor contract.
 */
  [[nodiscard]] float vsc32NativeD4E10Interpolate(
      std::int8_t lower, std::int8_t upper, std::uint16_t fractionQ15) noexcept;
  [[nodiscard]] std::int16_t vsc32NativeD4E10InterpolateWord(
      std::int8_t lower, std::int8_t upper, std::uint16_t fractionQ15) noexcept;

  /** ADB90's last PCM byte is the adjacent interpolation guard. B8 is
   * sampleLength-loopLength-1 and BC is sampleLength-1; D4850 compares
   * against (BC<<15)-1. Unsafe/degenerate descriptor geometry is rejected. */
  struct Vsc32NativePhaseGeometry {
    std::int32_t oneShotBoundaryQ15{}, endMinusOneQ15{}, loopDeltaQ15{};
  };
  [[nodiscard]] std::optional<Vsc32NativePhaseGeometry>
  vsc32NativePhaseGeometry(std::uint32_t sampleLength,
      std::uint16_t loopLength) noexcept;
  /** B1E79 clamps the ratio to loopLength, then separately truncates the
   * whole and Q15 fractional terms. Zero increment is legitimate. */
  [[nodiscard]] std::uint32_t vsc32NativePitchPhaseIncrement(
      float ratio, std::uint16_t loopLength) noexcept;
  [[nodiscard]] std::int32_t vsc32NativePhaseAdvance(std::int32_t phase,
      std::int32_t increment, const Vsc32NativePhaseGeometry& geometry) noexcept;

  /** Resolve one pointer-free D4E10 sample cursor from caller-owned PCM. */
  [[nodiscard]] float vsc32NativeD4E10SampleAt(
      std::span<const std::int8_t> pcm, std::uint32_t sampleLength,
      std::uint16_t loopLength, std::uint8_t loopMode,
      std::uint64_t phaseQ15) noexcept;

  /**
   * Pointer-free scalar projection of one recovered D4E10 lane.  The fields
   * correspond to the owner packed workspace: phase/history lanes, the two
   * decaying coefficient pairs, the five output multipliers/accumulators, and
   * the three-way output selector.  The owner PCM pointer lane is deliberately
   * absent; callers provide a bounded PCM span instead.
   */
  struct Vsc32NativeD4E10LaneState {
    std::int32_t phaseQ15{};
    std::int32_t phaseIncrementQ15{};
    std::int32_t phaseEndMinusOneQ15{};
    std::int32_t phaseLoopDeltaQ15{};
    std::int16_t filterHistory{};
    std::int16_t filterCoefficient{};
    std::int16_t filterCoefficientDelta{};
    std::int16_t outputCoefficient{};
    std::int16_t outputCoefficientDelta{};
    std::array<std::int16_t, 5U> accumulatorCoefficients{};
    // Legacy diagnostic contribution history only. The exact word-step path
    // uses separate shared per-frame qword accumulators, never these fields.
    std::array<std::int16_t, 5U> accumulators{};
    std::uint8_t outputSelector{};
  };

  /**
   * Four-word packed accumulator as consumed by FUN_001D4B89.  The owner
   * reduces each qword with PSRLQ/PADDSW twice; keeping this lane shape
   * explicit preserves the intermediate saturating additions.
   */
  struct Vsc32NativeD4E10PackedAccumulator {
    std::array<std::int16_t, 4U> lanes{};
  };

  struct Vsc32NativeD4E10ReducedFrame {
    std::array<std::int16_t, 5U> lanes{};
  };

  [[nodiscard]] std::int16_t vsc32NativeD4E10ReducePackedAccumulator(
      const Vsc32NativeD4E10PackedAccumulator& accumulator) noexcept;

  [[nodiscard]] Vsc32NativeD4E10ReducedFrame vsc32NativeD4E10ReduceFrame(
      const std::array<Vsc32NativeD4E10PackedAccumulator, 5U>& accumulators)
      noexcept;
  /** D4D9C..D4DDA expands reduced words into effect-workspace PCM units:
   * left/right unchanged, reverb*4, chorus*2, delay*2. Normalize explicitly
   * at a host-neutral effect API boundary, not inside the native mixer. */
  [[nodiscard]] std::array<float,5U> vsc32NativeD4E10ExpandFrame(
      const Vsc32NativeD4E10ReducedFrame& frame) noexcept;

  /** D4FC2..D504F: shared per-FRAME five qword accumulators, not a per-voice
   * history. slot is active-voice ordinal modulo4 within each channel;
   * preserve original channel0..15 and physical voice order when adding. */
  void vsc32NativeD4E10AccumulateFrame(
      std::array<Vsc32NativeD4E10PackedAccumulator,5U>& frame,
      std::uint8_t slot, std::int16_t postGainWord,
      const std::array<std::int16_t,5U>& coefficients) noexcept;

  /** D548C/D5622 melodic branch: accumulate post-gain words without a
   * pan/send multiply first. The first active voice's parameter+2 chooses
   * this branch for the whole channel; the drum branch routes per voice. */
  void vsc32NativeD4E10AccumulateMonoFrame(
      Vsc32NativeD4E10PackedAccumulator& mono,
      std::uint8_t slot, std::int16_t postGainWord) noexcept;
  /** D56A0..D5758: after all melodic voice groups, route each mono lane
   * using the FIRST FOUR physical active voices' coefficients, reused for
   * subsequent groups. Preserve the intermediate saturation before routing. */
  void vsc32NativeD4E10RouteMonoFrame(
      std::array<Vsc32NativeD4E10PackedAccumulator,5U>& frame,
      const Vsc32NativeD4E10PackedAccumulator& mono,
      const std::array<std::array<std::int16_t,5U>,4U>& firstFourCoefficients)
      noexcept;

  /** Native final-output master lanes are separate from GS master volume in
   * the voice producer. D5780 adds a wrapping signed-word delta; D429F keeps
   * its floating master accumulator in x87 across the complete quantum. */
  struct Vsc32NativeOutputMasterState {
    std::int16_t currentFixed{}, deltaFixed{};
    double currentFloat{};
    float deltaFloat{};
  };
  /** D5780 dry packed output: PMULHW/PSLLW1, then PADDW master ramp. */
  [[nodiscard]] std::array<std::int16_t,2U> vsc32NativePackedOutputFrame(
      const std::array<std::int16_t,2U>& input,
      Vsc32NativeOutputMasterState& master) noexcept;
  /** D429F float/effect output takes PCM-unit floats, NOT [-1,1] values.
   * Positive results cap32767; FISTP WORD truncates, invalid negative/out-of-
   * range conversion produces the native indefinite word -32768. */
  [[nodiscard]] std::array<std::int16_t,2U> vsc32NativeFloatOutputFrame(
      const std::array<float,2U>& pcmUnits,
      Vsc32NativeOutputMasterState& master) noexcept;

  /** Execute one exact signed-word D4E10 lane update and return its selected
   * post-coefficient output in the owner's signed-16 / 32768 scale. */
  [[nodiscard]] float vsc32NativeD4E10LaneStep(
      Vsc32NativeD4E10LaneState& state,
      std::span<const std::int8_t> pcm, std::uint32_t sampleLength,
      std::uint16_t loopLength, std::uint8_t loopMode) noexcept;
  [[nodiscard]] std::int16_t vsc32NativeD4E10LaneWordStep(
      Vsc32NativeD4E10LaneState& state,
      std::span<const std::int8_t> pcm, std::uint32_t sampleLength,
      std::uint16_t loopLength, std::uint8_t loopMode,
      bool tvfEnabled = true) noexcept;

/** Execute one bounded D4E10-style fixed-point TVF step. */
[[nodiscard]] float vsc32NativeTvfPackedStep(
    Vsc32NativeTvfPackedState& state,
    const Vsc32NativeTvfPackedParameters& parameters,
    float input) noexcept;

/** One deterministic owner-clock LFO update.  Returns true when the waveform
 * was evaluated and false when only the owner's update counter advanced. */
[[nodiscard]] bool vsc32NativeLfoStep(
    Vsc32NativeLfoState& state, std::uint8_t waveform,
    std::uint16_t phaseDenominator, std::uint16_t updateInterval,
    float fadeStep) noexcept;

/** Historical compatibility adapter for FUN_001A7260. Despite its old name,
 * the return unit is native control ticks, NOT milliseconds: the final
 * 22050/250000 converts millisecond table values to 250-sample blocks.
 * Native preparation must use vsc32NativeA7260Duration instead. The caller
 * supplies the selected bounded modulation
 * row and key-follow selector. The recovered normalized operands are the
 * owner's 1/64 modulation scale and 0.1 key-follow scale; the curve index is
 * biased by 128 and truncated/clamped exactly as in the owner routine. */
[[nodiscard]] std::uint32_t vsc32NativeTvaDurationMilliseconds(
    std::uint8_t selector, std::uint8_t modulationSelector,
    std::span<const std::uint8_t> modulationMap,
    std::uint8_t keyFollowSelector,
    std::span<const std::uint16_t> indexTable,
    std::span<const float> curveTable) noexcept;

/** FUN_001A4C07's five-byte shape accumulator.  A clear high bit selects the
 * native curved branch; a set high bit selects the linear branch. */
[[nodiscard]] std::uint8_t vsc32NativeTvaShapeMask(
    std::span<const std::uint8_t, 5U> durationSources) noexcept;

/** Select the bounded A4C07 map family by its native selector. */
[[nodiscard]] std::span<const std::uint8_t> vsc32NativeTvaDurationMap(
    std::uint8_t selector, bool release,
    const Vsc32NativeLookupTables& tables) noexcept;

[[nodiscard]] std::uint32_t vsc32NativeTvaDurationFrames(
    std::uint8_t selector, std::uint8_t modulationSelector,
    std::span<const std::uint8_t> modulationMap,
    std::uint8_t keyFollowSelector,
    std::span<const std::uint16_t> indexTable,
    std::span<const float> curveTable,
    double sampleRate) noexcept;

/** Exact FUN_001A7260 duration lookup used by FUN_001AD93F. The caller
 * supplies the selected 128-byte owner map, DAT_001A0214 (128 uint16 words),
 * and DAT_001A0314 (256 float curve entries). Returns native control ticks;
 * its 32-bit multiplication/addition preserve the owner's wrap semantics. */
[[nodiscard]] std::uint32_t vsc32NativeA7260Duration(
    std::uint8_t selector, std::uint8_t keyByte,
    std::span<const std::uint8_t> selectedMap,
    std::uint8_t sourceByte,
    std::span<const std::uint16_t> indexTable,
    std::span<const float> curveTable) noexcept;

/** Exact FUN_001A7329 pitch/TVA time postprocessor. The owner returns the
 * resulting 16-bit word, preserving the two's-complement bit pattern when
 * the x87 toward-zero result is negative. */
[[nodiscard]] std::uint16_t vsc32NativeTvaTimePostprocess(
    std::uint16_t lookupWord, std::uint8_t producerParameter,
    std::uint8_t sourceByte) noexcept;

/**
 * FUN_001AD93F's five-lane pitch-time store.  The owner invokes the shared
 * FUN_001A7329 postprocessor for every lookup word, using one producer byte
 * and one record +0x19 source byte for the complete pitch-time block.  The
 * lookup/table family remains an explicit input; this helper only closes the
 * proven five-word postprocessing and sequential-store contract.
 */
struct Vsc32NativePitchTimePostprocessInputs {
  std::array<std::uint16_t, 5U> lookupWords{};
  std::uint8_t producerParameter{};
  std::array<std::uint8_t, 5U> sourceBytes{};
};

[[nodiscard]] std::array<std::uint16_t, 5U>
vsc32NativePitchTimePostprocess(
    const Vsc32NativePitchTimePostprocessInputs& inputs) noexcept;

/**
 * Bounded FUN_001ADB10 portamento-duration producer.  `distanceCents` is the
 * absolute pitch distance after the owner's negative branch, `selector`
 * selects DAT_001A1C60, and `durationTableScale` is DAT_001A1D6C
 * (float32 0.0125).  The caller supplies the 128-entry owner table as an
 * external preparation input; no table values are embedded here.
 */
struct Vsc32NativePortamentoDurationInputs {
  float distanceCents{};
  std::uint8_t selector{};
  float durationTableScale{0.0125F};
  float zeroSentinel{};
};

[[nodiscard]] std::optional<std::uint32_t>
vsc32NativePortamentoDuration(
    const Vsc32NativePortamentoDurationInputs& inputs,
    std::span<const std::uint16_t> durationTable) noexcept;

/**
 * FUN_001B10xx/FUN_001B1E79's bounded portamento ramp.  The owner starts
 * from the admission distance, derives a linear per-tick increment toward
 * the target, and advances once per pitch-step call.  A zero duration starts
 * directly at the target, matching the owner's initialization branch.
 */
struct Vsc32NativePortamentoRampState {
  float currentCents{};
  float stepCents{};
  float targetCents{};
  std::uint32_t tick{};
  std::uint32_t duration{};
};

[[nodiscard]] Vsc32NativePortamentoRampState
vsc32NativePortamentoRampConfigure(float initialCents, float targetCents,
                                    std::uint32_t duration) noexcept;

void vsc32NativePortamentoRampStep(
    Vsc32NativePortamentoRampState& state) noexcept;

/** Scalar TVF target/ramp recurrence. The shared cutoff converter remains an
 * injected input because its table units are not yet proven. */
class Vsc32TvfRamp final {
public:
  void configure(Vsc32RateMode mode, std::uint8_t filterMode,
                 std::uint32_t blockFrames, float convertedCutoff,
                 float baseScale, float fixedScale) noexcept;
  [[nodiscard]] const Vsc32TvfRampState& state() const noexcept { return state_; }

private:
  Vsc32TvfRampState state_{};
};

} // namespace gehenna::adel::backends
