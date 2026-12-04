#pragma once
#include "gehenna/adel/backends/sc88_dry_articulation.h"
#include <array>
#include <span>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
namespace qnd {
struct ScvaTvaTables {
    // Pinned TabulaSonora manifest extents: each native TVA key-follow table
    // is 128 selector rows x 128 MIDI keys (16 KiB). Do not read neighboring
    // DLL data as extra rows when a source selector is outside that domain.
    std::array<std::uint8_t,128U*128U> rateKey{},releaseKey{},levelKey{};
    std::array<int,256> shape{},velocityCurve{};
    std::array<int,256> levelCurve{},amplitudeHigh{},amplitudeLow{};
    bool levelTablesPresent{};
};
// Native SCCore tables read from the exact local image. No ROM/table payload
// is compiled into the product. This maps parameters, not DSP conformance.
struct ScvaFilterTables {
    std::vector<int> acceptedKeyRate; // Frozen v0.4.26 playback table extent.
    std::array<int,2048> keyDepth{};
    // The exact main TVF rate table is 128 rows x 128 keys in the pinned manifest.
    std::array<int,128*128> keyRate{};
    // SCCore's separate TVF Release key-rate table is six 128-key rows
    // immediately preceding the main table in the pinned image.
    std::array<int,6*128> tvfReleaseRateKey{};
    bool tvfReleaseRateKeyPresent{};
    std::array<std::uint8_t,128> lfoSine{};
    std::array<std::uint16_t,128> lfoRates{},lfoPitchDepths{},lfoDelays{};
    bool lfoRatesPresent{};
    std::array<std::uint8_t,32> lfoWaveMap{};
    std::array<std::int16_t,24*129> lfoWavetable{};
    std::array<float,1024> tvfStabilityLimit{};
    bool tvfStabilityLimitPresent{};
    std::array<int,11> tvfRampRate{};
    std::array<int,4> tvfRampModeFlags{};
    std::array<int,4> rampDividerFlags{};
    std::array<int,4> rampCounterMasks{};
    float rampZeroOutput{};
    float rampOutputScale{};
    bool tvfRampTablesPresent{};
    std::shared_ptr<const ScvaTvaTables> tva;
    std::array<int,128> rates{},ceiling{};
    std::array<int,129> warp{};
    std::array<int,256> scale{},shape{},depth{},reso{},qLp{},qT6{};
    std::array<int,512> rateOut{};
    std::array<int,257> exp{};
    std::array<int,7> types{};
    static ScvaFilterTables readAccepted(std::span<const std::byte>);
    static ScvaFilterTables read(std::span<const std::byte>);
    // Opt-in pitch-LFO qualification only: load these arrays into an accepted
    // table set without exposing any other parked SCVA candidate tables.
    static void loadPitchLfoTables(std::span<const std::byte>, ScvaFilterTables&);
    int cutoffUnits(int cutoff,int resonance) const noexcept;
    double coefficient(int units) const noexcept;
};

// Source-native pitch LFO configuration for a deterministic, note-scoped
// candidate. Values remain in SCCore's domains: phase is u16, pitch depth is
// milli-semitones, and each next() result is a control-tick pitch offset.
// Part-level inherited nodes and random waveforms are explicitly unsupported.
struct ScvaPitchLfoConfig {
    std::uint16_t initialPhase{};
    std::uint16_t phaseIncrement{};
    std::uint16_t delayIncrement{};
    std::uint16_t fadeIncrement{};
    std::int32_t pitchDepthMilliSemitones{};
    std::uint8_t waveform{};
    bool partLevelInherited{};
    bool supported{};
};

struct ScvaPitchLfoState {
    std::uint16_t phase{};
    std::uint16_t delayAccumulator{};
    std::uint16_t fadeAccumulator{};
    bool firstTickPending{true};
};

ScvaPitchLfoConfig scvaLfo1PitchConfig(
    const ScvaFilterTables&, std::span<const std::uint8_t,8> toneCommon,
    std::span<const std::uint8_t,110> partialRaw) noexcept;
ScvaPitchLfoConfig scvaLfo2PitchConfig(
    const ScvaFilterTables&, std::span<const std::uint8_t,110> partialRaw) noexcept;
ScvaPitchLfoState scvaInitialPitchLfoState(
    const ScvaPitchLfoConfig&) noexcept;
// Advance LFO1 once for the note, then apply that same waveform/state to each
// partial's distinct depth. LFO2 uses scvaPitchLfoNext with per-partial state.
std::int32_t scvaPitchLfoAdvance(
    const ScvaFilterTables&, const ScvaPitchLfoConfig&,
    ScvaPitchLfoState&) noexcept;
std::int32_t scvaPitchLfoApplyDepth(
    const ScvaPitchLfoConfig&, const ScvaPitchLfoState&,
    std::int32_t waveformValue) noexcept;
std::int32_t scvaPitchLfoNext(
    const ScvaFilterTables&, const ScvaPitchLfoConfig&,
    ScvaPitchLfoState&) noexcept;
// Advance a per-node 100 Hz control clock by one audio sample. The
// accumulator is in sample-rate units and remains in [0, sampleRate).
bool scvaPitchLfoSampleClockTick(
    double sampleRate, double& sampleAccumulator) noexcept;

// Only tone families with retained source/product response witnesses admit the
// empirical CC1 baseline; a valid rate selector alone is not response evidence.
// Strings resolves through layered selector 0x6027 to tone 390. Corrections
// remain root/key bounded; admission does not establish every note or velocity.
constexpr bool scvaCc1ToneQualified(std::uint16_t tone) noexcept {
    switch (tone) {
        case 0U: case 20U: case 39U: case 55U: case 139U:
        case 390U: case 551U: case 646U: case 948U: return true;
        default: return false;
    }
}
double scvaCc1Lfo1RateHz(const ScvaFilterTables&,
                         std::uint16_t toneCommonRateIndex) noexcept;
// The 480-frame epoch and 360-frame wrap were measured at 48 kHz. Other
// sample-rate periods scale with SCCore's 100 Hz control cadence; that
// cross-rate epoch scaling is an implementation inference, not a separate
// delayed-onset source measurement.
double scvaCc1PhaseEpochOffsetFrames(
    double sampleRate, std::uint64_t sampleClock) noexcept;
// The CC1 receive value is sampled on note-relative 100 Hz control ticks;
// oscillator phase and the resulting pitch contribution advance per audio
// sample to avoid the half-tick lag from holding a computed sine value. This
// maps note age in audio frames to the controller-sampling tick index.
std::uint64_t scvaCc1ControlTickIndex(
    double sampleRate, std::uint64_t noteAgeFrames) noexcept;
// Approximate measured CC1 depth: 0.461 semitones peak at CC1=127, with
// evidence-bounded tone/root/note transfers where captures justify them. Phase
// is radians; oscillator rate is supplied by the per-tone descriptor above.
double scvaCc1PitchModulationSemitones(
    std::uint8_t modulation, double phaseRadians,
    bool sampleRootKey = false,
    std::uint16_t toneIndex = 0xffffU,
    std::uint8_t sampleWaveRootKey = 0xffU,
    std::uint8_t midiNote = 0xffU) noexcept;

// Offline-only melodic TVA timing candidate. The caller supplies the already
// resolved partial/velocity layer; the rendered MIDI note selects both native
// melodic rate-key rows. This does not change the live engine or claim native
// audio parity. This timing helper does not change target levels; a separate
// source-derived target-level candidate is available behind its own opt-in
// ablation. Neither candidate is evidence of original-audio parity.
// Evidence/coordinates are
// recorded in docs/scva-original-comparison-2026-10-26.md; its four JP8 cells
// are whole-note post-TVF results, so this candidate still requires isolated
// TVA and TVF attribution before live renderer adoption. The helper accepts
// exact per-stage part-rate biases; current prepared playback supplies neutral
// biases because dynamic live part-state wiring is not yet qualified.
struct ScvaNativeTvaTimingCandidate {
    std::array<double,5> stageSeconds{};
    std::array<bool,5> stageExponential{};
    bool valid{};
};
ScvaNativeTvaTimingCandidate scvaMelodicTvaTimingCandidate(
    const ScvaFilterTables&, std::span<const std::uint8_t,110> partialRaw,
    int renderedNote, int partialLevel,
    std::array<std::uint8_t,5> patchEgDefaults = {{64U,64U,64U,64U,64U}},
    std::array<std::uint8_t,5> partEgOffsets = {{64U,64U,64U,64U,64U}}) noexcept;

// Offline-only source-derived melodic TVA target gains. The caller supplies
// the resolved per-partial velocity level plus the note-specific multisample
// zone level and tone-header level. Targets use SCCore's doubled sampler-gain
// domain; they do not establish output parity or alter live playback.
struct ScvaNativeTvaLevelCandidate {
    int baseLevelUnits{};
    std::array<double,4> stageGains{};
    bool valid{};
};
ScvaNativeTvaLevelCandidate scvaMelodicTvaLevelCandidate(
    const ScvaFilterTables&, std::span<const std::uint8_t,110> partialRaw,
    int renderedNote, int partialLevel, int zoneLevel, int toneLevel) noexcept;

// Offline-only source-derived TVF targets. Cutoff stays in SCCore's raw
// coefficient domain so a future recurrence prototype does not round-trip
// through Hz. A separate one-sample helper below implements the pinned state
// update order with already-ramped f/q coefficients; it does not invent the
// unresolved callsite state sourcing or host scheduling behavior.
// Numeric source-position candidate, not a complete per-stage qualification.
// Inspect tvfReleaseRateKeyRowAvailable before using the Release timing value;
// rows outside the extracted source table are rejected.
struct ScvaNativeTvfTargetCandidate {
    std::array<int,5> stageCutoffUnits{};
    std::array<int,5> stageDampingTargetUnits{};
    std::array<double,5> stageFrequencyCoefficients{};
    // Native float-cache output promoted to double; raw Q target units above
    // remain available separately for ramp-state replay.
    std::array<double,5> stageDampingCoefficients{};
    std::array<double,5> stageSeconds{};
    int initialCutoffUnits{};
    double initialCoefficient{};
    double initialDampingCoefficient{};
    double baseResonanceQ{};
    std::uint16_t frequencyRampControlWord{};
    std::uint16_t dampingRampControlWord{};
    std::uint16_t frequencyRampRate12{};
    std::uint16_t dampingRampRate12{};
    // Native note-on manually initializes the Q ramp from voice +0xDC.
    // Its current and target are equal until a later native setter call.
    std::int32_t dampingRampInitialCurrentUnits{};
    std::int32_t dampingRampInitialTargetUnits{};
    std::int32_t dampingRampInitialStep{};
    float dampingRampInitialOutput{};
    std::uint16_t frequencyRampInitialFlags{};
    std::uint16_t dampingRampInitialFlags{};
    std::uint8_t frequencyRampDurationIndexMs{};
    std::uint8_t frequencyRampDividerIndex{};
    std::uint8_t dampingRampDividerIndex{};
    std::uint8_t filterType{};
    // True only when the selected row exists in the extracted six-row table.
    bool tvfReleaseRateKeyRowAvailable{};
    bool active{};
    bool valid{};
};
// Maps a source-domain TVF cutoff position to raw Q-ramp units. This is valid
// for arbitrary envelope positions as well as the five offline stage endpoints.
// Unsupported/bypass types or out-of-domain inputs leave targetUnits unchanged.
bool scvaTvfDampingTargetUnits(
    const ScvaFilterTables&, std::uint8_t filterType, int resonance,
    int cutoffUnits, std::int32_t& targetUnits) noexcept;
ScvaNativeTvfTargetCandidate scvaNativeTvfTargetCandidate(
    const ScvaFilterTables&, std::span<const std::uint8_t,110> partialRaw,
    int renderedNote, int velocity) noexcept;

// Offline-only source-order TVF recurrence step. `f` and `q` must already be
// source-domain coefficients for this sample; q is damping (inverse Q). The
// helper applies the native per-sample f ceiling indexed by current q. Callsite
// state sourcing and host scheduling remain unqualified. The source setter and
// one control-ramp invocation are modeled separately below; note-on ramp input
// words are source-derived by ScvaNativeTvfTargetCandidate.
// Unsupported filter types return false without mutating state/output; type 3
// is an exact bypass.
struct ScvaTvfRecurrenceState {
    double low{};
    double band{};
};
bool scvaTvfRecurrenceStep(
    const ScvaFilterTables&, std::uint8_t filterType, double input,
    double f, double q, ScvaTvfRecurrenceState&, double& output) noexcept;

// One source-order voice_ctrl_ramp_c/d invocation. Call once per native
// 32-sample engine block; the decoded divider mask determines whether its
// counter advances the ramp. The caller seeds native-like state; target source
// units and block-to-host scheduling remain separate.
struct ScvaTvfRampState {
    std::uint16_t flags{};
    std::uint16_t rate12{};
    std::uint32_t counter{};
    std::int32_t current{};
    std::int32_t target{};
    std::int32_t step{};
    float cachedOutput{};
};
bool scvaTvfRampControlTick(
    const ScvaFilterTables&, ScvaTvfRampState&, float& output) noexcept;
// Models FUN_18008b790. When resetFromInitial is false, initialValueUnits is
// ignored and both current value and block counter are preserved.
bool scvaTvfRampSetTarget(
    const ScvaFilterTables&, ScvaTvfRampState&, std::uint16_t controlFlags,
    std::uint32_t initialValueUnits, std::uint32_t targetValueUnits,
    std::uint16_t rate12, bool resetFromInitial, float& output) noexcept;
// Models the manual Q-ramp retarget path in FUN_18008a1a0: decode rate12 and
// divider flags from the packed damping word, preserve current/counter/step and
// cached output, and update only target plus the active bit.
bool scvaTvfDampingRampRetarget(
    const ScvaFilterTables&, ScvaTvfRampState&, std::uint16_t controlWord,
    std::int32_t targetValueUnits, float& output) noexcept;
// Compose the runtime-witnessed type-0/resonance-64 cutoff -> raw-Q lookup with
// the native manual damping-ramp retarget. This deliberately rejects other
// filter/resonance paths: only JP8 Clav. 1 model 0 at resonance 64 was checked
// against SCCore across a six-second hold and Note Off transition.
bool scvaTvfDampingRampRetargetFromCutoff(
    const ScvaFilterTables&, ScvaTvfRampState&, std::uint8_t filterType,
    int resonance, int cutoffUnits, std::uint16_t controlWord,
    float& output) noexcept;

// Diagnostic source mapping; no value means the filter/Release table selector
// is unsupported and must not be confused with an evidenced bypass.
gehenna::adel::backends::Sc88DryTvfParameters scvaAcceptedFilterParameters(
    const ScvaFilterTables&,std::span<const std::uint8_t,110>,double rate,int note,int velocity,
    int* diagnosticBase=nullptr) noexcept;
// Offline candidate mapper; not selected by product generators.
std::optional<gehenna::adel::backends::Sc88DryTvfParameters> scvaFilterParameters(
    const ScvaFilterTables&,std::span<const std::uint8_t,110>,double rate,int note,int velocity,
    int* diagnosticBase=nullptr) noexcept;
}
