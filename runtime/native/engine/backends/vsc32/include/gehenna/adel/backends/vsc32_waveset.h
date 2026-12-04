#pragma once

#include "gehenna/adel/rack_profile.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace gehenna::adel::backends {

enum class Vsc32Profile : std::uint8_t {
  sc55,
  sc88,
  sc88pro,
};

struct Vsc32ProfileDescriptor {
  Vsc32Profile profile{};
  std::string_view id;
  std::string_view displayName;
  std::string_view sourceFile;
  std::uint64_t sourceBytes{};
  std::uint64_t definitionBytes{};
  std::uint64_t pcmSampleValues{};
  std::string_view sha256;
};

/** One owner-help bank/program coordinate. This is metadata only; it does not
 * contain WaveSet or PCM bytes. */
struct Vsc32ProgramMapEntry {
  Vsc32Profile profile{};
  std::uint8_t bankMsb{};
  std::uint8_t program{};
  std::string_view name;
};

enum class Vsc32RateMode : std::uint8_t {
  rate11025,
  rate22050,
  rate44100,
};

struct Vsc32RateModeDescriptor {
  Vsc32RateMode mode{};
  double sampleRate{};
  std::uint32_t blockFrames{};
};

/**
 * Explicit owner state used by the seven ADB90 private callback producers.
 *
 * The fields intentionally retain the recovered VSC runtime offsets instead
 * of guessing public Roland names.  One row is supplied per native MIDI part
 * (0..15) and is copied into the prepared model.  The caller owns the source
 * bytes; render never follows an owner pointer or performs a loader lookup.
 */
struct Vsc32PrivateCallbackState {
  float pitchBaseAggregate2f8{};
  float tvfBaseAggregate320{};
  float tvaGainAggregate300{};
  std::int32_t lfoPhaseAggregate308{};
  float pitchLfoAggregate310{};
  float tvaLfoAggregate318{};
  float tvfLfoAggregate328{};
  float globalPitch3834{};
  float globalPitch3824{};
  float globalTvaScale38284{};
  float globalScale3a578{};
  float globalTvfScale2fb6c{};
};

/** Exact per-part packed-TVF initializer lanes recovered from FUN_001D4850.
 * These are state/history and mask inputs, not a synthesized resonance value;
 * the native D4E10 lane consumer admits only bounded rows and remains
 * fail-closed for malformed or incomplete producer state. */
struct Vsc32PackedTvfOwnerState {
  // The seven 16-bit lanes are the MOVZX word stores emitted by
  // FUN_001D4850.  They are kept as raw owner lanes; their producer units and
  // signedness are not inferred at this boundary.
  std::uint16_t lane105280{};
  std::uint16_t lane105380{};
  std::uint16_t lane105480{};
  std::uint16_t lane105580{};
  std::uint16_t lane105680{};
  std::uint16_t lane105780{};
  std::uint16_t lane105880{};
  // These are the six dword stores made by the same initializer.  105d80 and
  // 105f80 are derived from owner values but are retained because D4E10 reads
  // them as independent history/coefficient lanes.
  std::uint32_t lane105980{};
  std::uint32_t lane105b80{};
  std::int32_t lane105d80{};
  std::int32_t lane105f80{};
  std::uint32_t lane106180{};
  std::uint32_t lane106380{};
  std::uint16_t lane106580{};
  std::uint16_t lane106680{};
  std::uint16_t lane106780{};
  std::uint8_t maskSelector106872{};
};

/** Immutable owner drum-map entry. The fields mirror the Roland GS drum
 * parameter-list lanes; realtime state may selectively override them through
 * the normal GS SysEx override mask. */
struct Vsc32DrumDefinition {
  std::uint8_t playNote{};
  std::int8_t pitchCoarse{};
  std::uint8_t level{127U};
  std::uint8_t assignGroup{};
  std::uint8_t pan{64U};
  std::uint8_t reverbSend{127U};
  std::uint8_t chorusSend{127U};
  std::uint8_t delaySend{127U};
  std::uint8_t receiveNoteOff{};
  std::uint8_t receiveNoteOn{1U};
};

/** Optional caller-supplied owner pitch-curve rows. The rows are copied into
 * the prepared model during prepare(); no pointer into this input survives
 * preparation. The native owner currently exposes eight 128-float rows. */
struct Vsc32PreparationOptions {
  // Product sound-set selection is independent of Bank Select LSB: the owner
  // MIDI implementation treats that controller as zero. The default matches
  // the original Settings window's SC-88Pro-compatible sound set.
  Vsc32Profile defaultProfile{Vsc32Profile::sc88pro};
  std::span<const float> pitchCurveRows{};
  std::size_t pitchCurveRowCount{};
  // FUN_001ADB10's external 128-entry uint16 duration table. It is copied
  // into the prepared model and remains unavailable to realtime code unless
  // the selector/source join is also proven.
  std::span<const std::uint16_t> portamentoDurationTable{};
  // FUN_001AD93F's two DAT_001A2C6C/DAT_001A2CAC pointer families. Each
  // family is supplied as 128 contiguous 128-byte maps, indexed first by the
  // record selector and then by the owner key byte. The maps are copied into
  // the prepared model; no owner pointer survives preparation.
  std::span<const std::uint8_t> pitchDurationMapA{};
  std::span<const std::uint8_t> pitchDurationMapB{};
  // FUN_001ADA26's DAT_001A1B60 tone-scale row. The owner producer indexes
  // this 128-entry uint16 table with sub-record +0x10 (partial +0x1a).
  std::span<const std::uint16_t> pitchEnvelopeScaleTable{};
  // FUN_001ACBC4/001ABCEB private callback aggregate rows. Exactly sixteen
  // rows are accepted when present; absent rows keep the private lanes
  // disabled rather than inventing owner state.
  std::span<const Vsc32PrivateCallbackState> privateCallbackStates{};
  // FUN_001D4850 packed-TVF initializer rows, one per native part. The
  // complete row is copied for future D4E10 admission; no scalar resonance is
  // inferred from these lanes.
  std::span<const Vsc32PackedTvfOwnerState> packedTvfOwnerStates{};
  // Optional immutable GS drum definitions, flattened as map 0 then map 1,
  // 128 keys each. The table is copied during preparation.
  std::span<const Vsc32DrumDefinition> drumDefinitions{};
  // Optional exact owner VSC.vxd bytes. prepare() hash-pins and reads this LE
  // image as data only, extracting immutable native lookup rows. It never
  // executes/loads the driver, and no input pointer survives preparation.
  std::span<const std::byte> ownerDriverImage{};
  // TVF families DAT_001A38BC/001A38FC contain sixteen 128-byte maps.
  std::span<const std::uint8_t> tvfDurationMapA{};
  std::span<const std::uint8_t> tvfDurationMapB{};
  // B20A4's admitted factor rows; all four are required for an override.
  std::span<const float> tvfCutoffLowFactors{};
  std::span<const float> tvfCutoffHighFactors{};
  std::span<const float> tvfCutoffPositiveOctaves{};
  std::span<const float> tvfCutoffNegativeOctaves{};
  // A4A29's external velocity/key-map families, flattened [16][256], and
  // its 481-float gain curve. Supply all three for an explicit override.
  std::span<const std::uint8_t> gainMapRows{};
  std::span<const std::uint8_t> gainKeyMapRows{};
  std::span<const float> gainCurve{};
  // A4C07's complete DAT_001A1F30/001A1F70 pointer families, flattened
  // [16][128]. Selector zero is an actual owner row, not a missing map.
  std::span<const std::uint8_t> tvaAttackMapRows{};
  std::span<const std::uint8_t> tvaReleaseMapRows{};
  // A4990's exact 129-float pan coefficient row at DAT_0019EB60.
  std::span<const float> panTable{};
};

/** Scalar TVA producer view. Target floats use the recovered float32 1/127
 * source scale; duration selectors retain the raw A4C07 bytes and are
 * normalized only when the native map/key-follow lanes are available. */
struct Vsc32TvaSourceContract {
  std::array<float, 5U> targetFloats{};
  std::array<std::uint8_t, 5U> durationSelectors{};
};

/** Exact TVF/LFO source-record fan-out. Lookup-table values are intentionally
 * external to this pointer-free prepared recipe. */
struct Vsc32TvfSourceContract {
  std::uint8_t baseSelector{};
  std::uint8_t baseInstrumentSelector{};
  std::uint8_t baseIndex{};
  // FUN_001AFA5E duration producer lanes (+0x0e..+0x12) and its
  // attack/release map/key-follow selectors (+0x15..+0x18).
  std::array<std::uint8_t, 5U> durationSources{};
  std::uint8_t durationMapSelector{};
  std::uint8_t releaseMapSelector{};
  std::uint8_t durationKeyFollowSelector{};
  std::uint8_t releaseKeyFollowSelector{};
  std::array<std::uint8_t, 5U> levelSources{};
  std::array<float, 5U> levelFloats{};
  std::uint8_t modulationSource{};
  std::uint8_t modulationSource19{};
  std::uint8_t lfoStateSelector{};
  std::uint8_t cutoffTableSelector{};
  std::uint8_t cutoffKeyFollowSource{};
  std::uint8_t filterMode{};
  std::uint8_t lfoDepthSelector{};
  // FUN_001ADB90 forwards tone-header bytes +0x10/+0x11 into the native LFO
  // update-interval and fade-duration selectors. The second selector inputs
  // are part/instrument state and remain explicit at the runtime join.
  std::uint8_t lfoIntervalSource{};
  std::uint8_t lfoFadeSource{};
};

struct Vsc32ContainerLayout {
  bool structurallyValid{};
  std::uint32_t declaredBytes{};
  std::uint32_t pcmOffset{};
  std::uint64_t definitionBytes{};
  std::uint64_t wavePayloadBytes{};
  std::uint64_t pcmSampleValues{};
};

/** One 16-byte sample descriptor from the decoded definition area. The
 * addresses are offsets into the prepared signed-8-bit PCM view. */
struct Vsc32SampleDescriptor {
  std::uint32_t pcmOffset{};
  std::uint16_t attackEnd{};
  std::uint16_t sampleLength{};
  std::uint16_t loopLength{};
  std::uint8_t loopMode{};
  std::uint8_t rootKey{};
  // Initial tuning word: (raw - 1024) * 0.1 cents in the scalar pitch join.
  std::uint16_t pitch{};
  // Historical name for the trailing descriptor +0x0e word. It is retained
  // as raw owner metadata, not the admitted A4A29 gain source.
  std::uint16_t fineVolume{};
  // ADB90 forwards the first descriptor word to A4A29, which masks its low
  // byte. This gain source is unrelated to the trailing +0x0e word.
  std::uint8_t gainByte0{};
};

/** FUN_001ADB90 copies sample-record byte +0x0A bit 1 into the expanded
 * voice's +0xC0 output-select lane.  The descriptor retains that byte as the
 * owner loop-mode field; keep this source join explicit until the private
 * backend label is proven. */
[[nodiscard]] constexpr bool vsc32SampleSelectResonantOutput(
    const std::uint8_t sampleMode) noexcept {
  return (sampleMode & 0x02U) != 0U;
}

/** Pointer-free topology slice recovered from one decoded WaveSet. The raw
 * record bytes stay runtime-only; this type carries the exact record bounds
 * and scalar descriptor fields needed by later model construction. */
struct Vsc32DefinitionTopology {
  static constexpr std::size_t variationEntryCount = 128U * 128U;
  struct ToneRecord {
    struct Partial {
      // AB3ED adds this centered byte to each raw multisample upper key.
      std::uint8_t zoneKeyShift{64U};
      std::uint16_t zoneIndex{0xffffU};
      std::uint8_t panSource9{};
      // Pitch fields share the same raw partial bytes used by the TVA
      // producer; retaining both typed views avoids losing the proven cents
      // join while keeping the source bytes available for envelope lookup.
      std::uint8_t coarsePitch{};
      std::uint8_t finePitch{};
      std::uint8_t keyFollow{};
      std::uint8_t pitchLfoTone0e{};
      std::uint8_t lfoPhaseTone0f{};
      // FUN_001AD93F receives partial +0x0A. Retain its exact pitch-time
      // selector/source bytes separately from the adjacent TVF lanes.
      std::array<std::uint8_t, 5U> pitchDurationSources{};
      std::uint8_t pitchDurationMapSelector{};
      std::uint8_t pitchDurationTerminalMapSelector{};
      std::uint8_t pitchDurationMapKeyFollow{};
      std::uint8_t pitchDurationTerminalKeyFollow{};
      std::uint8_t pitchDurationPostprocessSource{};
      // FUN_001ADA26 receives partial +0x0A. These fields are the exact
      // tone-scale, five level-source, and complement-selector lanes.
      std::uint8_t pitchEnvelopeToneScaleSelector{};
      std::array<std::uint8_t, 5U> pitchEnvelopeLevelSources{};
      std::uint8_t pitchEnvelopeSource18{};
      // FUN_001AE621 receives partial +0x40, so its +8 selector is partial
      // +0x48. Keep the raw owner selector until the private state operands
      // are supplied by preparation.
      std::uint8_t tvaLfoSelector48{};
      // A4A29 receives partial +0x40. These are its exact eight source
      // lanes, independent of the adjacent TVA level/time sub-record.
      std::uint8_t gainMap{};
      std::uint8_t lower{};
      std::uint8_t base{};
      std::uint8_t upper{};
      std::uint8_t envelope{};
      std::uint8_t partialGain{};
      std::uint8_t keyMap{};
      std::uint8_t keyDepth{};
      // Raw producer source bytes are retained with neutral names. Their
      // table units are not invented here; later preparation can bind them to
      // the scalar TVA/TVF contract once the lookup tables are admitted.
      std::array<std::uint8_t, 4U> tvaTargetSources{};
      std::array<std::uint8_t, 5U> tvaDurationSources{};
      std::array<std::uint8_t, 5U> tvfDurationSources{};
      std::uint8_t tvfDurationMapSelector{};
      std::uint8_t tvfReleaseMapSelector{};
      std::uint8_t tvfDurationKeyFollowSelector{};
      std::uint8_t tvfReleaseKeyFollowSelector{};
      // FUN_001A4C07 receives partial +0x40, so its selector/map lanes are
      // partial +0x55..+0x58. They remain raw until duration preparation.
      std::uint8_t tvaAttackMapSelector{};
      std::uint8_t tvaReleaseMapSelector{};
      std::uint8_t tvaAttackKeyFollow{};
      std::uint8_t tvaReleaseKeyFollow{};
      std::uint8_t tvaAttackVelocitySource{};
      std::uint8_t tvaDecayVelocitySource{};
      // Historical partial+0x34 projection only. A4C07's actual param_4 is
      // five initialized per-part controls at part+0x54, neutral64; these
      // partial bytes must not be used as the native control inputs.
      std::array<std::uint8_t, 5U> tvaKeyFollowSources{};
      // FUN_001AFA08 consumes the five bytes beginning at partial +0x2D.
      std::array<std::uint8_t, 5U> tvfLevelSources{};
      std::uint8_t tvfSource19{};
      std::uint8_t tvfSource24{};
      std::uint8_t tvfSource25{};
      std::uint8_t tvfSource27{};
      std::uint8_t tvfSource28{};
      std::uint8_t tvfSource29{};
      std::uint8_t tvfSource2a{};
      std::uint8_t tvfSource2d{};
      std::uint8_t tvfSource3e{};
      std::uint8_t tvfSource3f{};
    // Tone-header +0x10/+0x11 selectors copied into the runtime LFO
    // interval/fade words by FUN_001ADB90.
    std::uint8_t lfoIntervalSource{};
    std::uint8_t lfoFadeSource{};
    };

    std::uint32_t definitionOffset{};
    std::string name;
    std::vector<std::byte> record;
    // The owner record has two 0x5C partial slots at 0x20 and 0x7C. Byte
    // 0x12 is the observed active-partial bit mask (1, 2, or 3).
    std::uint8_t partialMask{};
    // ADB90 passes tone-header +0x0c to the native A4A29 gain producer.
    std::uint8_t gainSource0c{};
    // FUN_001ADB90 copies the low nibble of tone-header byte +0x0e into the
    // expanded voice's +0xc1 waveform selector consumed by B199D.
    std::uint8_t lfoWaveform{};
    // FUN_001A93D3 consumes tone-header byte +0x0f as the phase selector.
    std::uint8_t lfoPhaseSource{};
    // FUN_001AD7B0 selects a 128-float pitch curve row from this tone-header
    // selector. The row itself remains an external owner-table input.
    std::uint8_t pitchCurveSelector{};
    // Tone-header LFO selectors copied to parameter +0xC4/+0xC6 by ADB90.
    std::uint8_t lfoIntervalSource{};
    std::uint8_t lfoFadeSource{};
    std::array<Partial, 2U> partials{};
  };

  struct ZoneRecord {
    std::uint32_t definitionOffset{};
    std::string name;
    std::vector<std::byte> header;
    // FUN_001AB3ED reads sixteen upper keys at +0x0c and sixteen little-
    // endian descriptor words at +0x1c. The first descriptor is not padding.
    std::array<std::uint8_t, 16U> keyHigh{};
    std::array<std::uint16_t, 16U> sampleIndices{};
  };

  // AAD67/AB0F9 copy one 0x48c raw kit into a runtime user drum map. Its
  // tone words and eight per-key byte lanes are owner WaveSet data, not
  // synthesized GM melodic mappings.
  struct DrumKit {
    std::string name;
    std::array<std::uint16_t, 128U> toneIndices{};
    std::array<Vsc32DrumDefinition, 128U> keys{};
  };

  std::uint32_t toneTableOffset{};
  std::uint32_t toneRecordBytes{};
  std::uint32_t zoneTableOffset{};
  std::uint32_t zoneRecordBytes{};
  std::uint32_t sampleTableOffset{};
  std::uint32_t sampleRecordBytes{};
  bool variationTablePresent{};
  std::uint16_t variationMappedCount{};
  std::array<std::uint16_t, variationEntryCount> variationToneIndices{};
  std::vector<ToneRecord> tones;
  std::vector<ZoneRecord> zones;
  std::vector<Vsc32SampleDescriptor> samples;
  bool drumProgramTablePresent{};
  std::array<std::uint8_t, 128U> drumProgramKitIndices{};
  std::vector<DrumKit> drumKits;
};

/** Exact AB3ED key-follow/upper-key multisample selection. The caller supplies
 * the already part/global-transposed note used by native melodic admission. */
[[nodiscard]] std::uint16_t vsc32SelectZoneSample(
    const Vsc32DefinitionTopology& topology,
    const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
    std::uint8_t midiKey) noexcept;

/** Runtime-only prepared view of one owner WaveSet. The vectors are populated
 * only from caller-supplied external evidence during prepare(); they are not
 * packaged or retained in the repository. */
struct Vsc32PreparedBank {
  static constexpr std::size_t voiceBindingCount = 128U * 128U * 128U;
  static constexpr std::size_t pitchCurveRowCount = 8U;
  static constexpr std::size_t pitchCurveEntryCount = 128U;
  static constexpr std::size_t portamentoDurationEntryCount = 128U;
  static constexpr std::size_t pitchDurationMapSelectorCount = 128U;
  static constexpr std::size_t pitchDurationMapEntryCount = 128U;
  static constexpr std::size_t pitchEnvelopeScaleEntryCount = 128U;
  static constexpr std::size_t privateCallbackStateCount = 16U;
  static constexpr std::size_t packedTvfOwnerStateCount = 16U;

  Vsc32Profile profile{};
  std::vector<std::byte> definition;
  std::vector<std::int8_t> pcm;
  Vsc32DefinitionTopology topology;

  // Prepared, pointer-free bank-MSB/program/note lookup. The lookup is
  // deliberately built off the audio thread; render() only reads these
  // immutable vectors. Their logical shape is [128][128][128].
  std::vector<std::uint16_t> voiceSampleIndices;
  // The resolved native tone is retained alongside the sample binding so the
  // realtime voice can consume the immutable partial envelope recipe without
  // repeating name/variation resolution on the audio thread.
  std::vector<std::uint16_t> voiceToneIndices;
  // A second partial is represented separately until the runtime voice model
  // grows a first-class multi-partial object. Missing entries use the same
  // 0xffff sentinel as voiceSampleIndices.
  std::vector<std::uint16_t> voiceSecondarySampleIndices;

  // Owner DAT_001A2C4C rows, copied from caller-supplied external evidence.
  // A row is usable only when its corresponding presence bit is true; this
  // prevents an absent owner table from being confused with an all-zero row.
  std::array<std::array<float, pitchCurveEntryCount>, pitchCurveRowCount>
      pitchCurveRows{};
  std::array<bool, pitchCurveRowCount> pitchCurveRowPresent{};
  std::array<std::uint16_t, portamentoDurationEntryCount>
      portamentoDurationTable{};
  bool portamentoDurationTablePresent{};
  std::vector<std::uint8_t> pitchDurationMapA;
  std::vector<std::uint8_t> pitchDurationMapB;
  std::array<std::uint16_t, pitchEnvelopeScaleEntryCount>
      pitchEnvelopeScaleTable{};
  bool pitchDurationMapsPresent{};
  bool pitchEnvelopeScaleTablePresent{};
  static constexpr std::size_t tvfDurationMapSelectorCount = 16U;
  std::vector<std::uint8_t> tvfDurationMapA;
  std::vector<std::uint8_t> tvfDurationMapB;
  bool tvfDurationMapsPresent{};
  std::array<float, 256U> tvfCutoffLowFactors{};
  std::array<float, 47U> tvfCutoffHighFactors{};
  std::array<float, 9U> tvfCutoffPositiveOctaves{};
  std::array<float, 8U> tvfCutoffNegativeOctaves{};
  bool tvfCutoffFactorsPresent{};
  std::array<std::uint8_t, 16U * 256U> gainMapRows{};
  std::array<std::uint8_t, 16U * 256U> gainKeyMapRows{};
  std::array<float, 481U> gainCurve{};
  bool gainTablesPresent{};
  std::array<std::uint8_t, 16U * 128U> tvaAttackMapRows{};
  std::array<std::uint8_t, 16U * 128U> tvaReleaseMapRows{};
  bool tvaDurationMapsPresent{};
  std::array<float, 129U> panTable{};
  bool panTablePresent{};
  std::array<Vsc32PrivateCallbackState, privateCallbackStateCount>
      privateCallbackStates{};
  bool privateCallbackStatesPresent{};
  std::array<Vsc32PackedTvfOwnerState, packedTvfOwnerStateCount>
      packedTvfOwnerStates{};
  bool packedTvfOwnerStatesPresent{};
  static constexpr std::size_t drumDefinitionMapCount = 2U;
  static constexpr std::size_t drumDefinitionKeyCount = 128U;
  static constexpr std::size_t drumDefinitionCount =
      drumDefinitionMapCount * drumDefinitionKeyCount;
  std::array<Vsc32DrumDefinition, drumDefinitionCount> drumDefinitions{};
  bool drumDefinitionsPresent{};
  bool drumDefinitionsOwnerDerived{};
};

/** Stable product-profile catalogue; these are VSC software modes, not
 * identities or conformance claims for the similarly named hardware. */
[[nodiscard]] std::span<const Vsc32ProfileDescriptor> vsc32Profiles() noexcept;

/** Owner-help program coordinates used by the off-thread resolver. */
[[nodiscard]] std::span<const Vsc32ProgramMapEntry>
vsc32ProgramMap(Vsc32Profile profile) noexcept;

/** The three owner-exposed internal rates and their fixed render quanta. */
[[nodiscard]] std::span<const Vsc32RateModeDescriptor>
vsc32RateModes() noexcept;

[[nodiscard]] std::optional<Vsc32RateMode>
vsc32RateModeFor(double sampleRate) noexcept;

[[nodiscard]] Vsc32TvaSourceContract vsc32TvaSourceContract(
    const Vsc32DefinitionTopology::ToneRecord::Partial& partial) noexcept;

[[nodiscard]] Vsc32TvfSourceContract vsc32TvfSourceContract(
    const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
    std::uint8_t instrumentSelector = 0U) noexcept;

/** Product-facing rack entries. They remain visible to Player and Playback;
 * readiness reflects the bounded native dry renderer and does not imply full
 * VSC or similarly named hardware conformance. */
[[nodiscard]] std::span<const RackProfileDescriptor> vsc32RackProfiles() noexcept;

/** Inspect only the clear container geometry used for onboarding validation.
 * This function does not decode or copy proprietary definition/PCM data. */
[[nodiscard]] Vsc32ContainerLayout inspectVsc32Container(
    std::span<const std::byte> bytes) noexcept;

/** Return the exact known VSC 3.2 profile for a complete source container. */
[[nodiscard]] const Vsc32ProfileDescriptor* identifyVsc32Container(
    std::span<const std::byte> bytes);

/** Decode the independently mapped container protection/transpose layer.
 * Definition topology is parsed separately by decodeVsc32DefinitionTopology. */
[[nodiscard]] std::optional<Vsc32PreparedBank> decodeVsc32Container(
    Vsc32Profile profile, std::span<const std::byte> bytes);

/** Parse the independently mapped tone and sample-descriptor tables from a
 * decoded definition area. No pointers into the caller's bytes are retained. */
[[nodiscard]] std::optional<Vsc32DefinitionTopology> decodeVsc32DefinitionTopology(
    std::span<const std::byte> definition, std::uint64_t pcmSampleValues);

} // namespace gehenna::adel::backends
