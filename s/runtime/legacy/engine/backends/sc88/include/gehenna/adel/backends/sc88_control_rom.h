#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace gehenna::adel::backends {

struct Sc88DrumEntry {
  // The three-byte value is preserved as a big-endian integer. Its relation
  // to a sample/partial address is not asserted until the tone tables are
  // decoded and cross-checked.
  std::uint32_t rawPresetReference{};
  std::array<std::uint8_t, 7> rawParameters{};
};

struct Sc88DrumSet {
  std::uint32_t offset{};
  std::string name;
  std::array<Sc88DrumEntry, 128> entries{};
};

struct Sc88MultisampleZone {
  std::uint8_t keyHigh{};
  std::uint8_t velocityHigh{};
  // A quantized frequency-ratio-delta progression is observed, but controlled
  // Cello/VA pitch rejects blindly adding it as sample tuning. Keep the native
  // word lossless until its address-generator role is proved.
  std::uint16_t rawPitchRatioDelta{};
  // Low sixteen bits of the descriptor address in the 0x30000 page.
  std::uint16_t sampleDescriptorReference{};
};

struct Sc88MultisampleRecord {
  std::uint16_t index{};
  std::uint32_t offset{};
  std::string name;
  std::array<std::byte, 2> rawHeader{};
  std::vector<Sc88MultisampleZone> zones;
  std::vector<std::byte> rawPayload;
};

enum class Sc88SamplePlaybackMode : std::uint8_t {
  forwardLoop = 0x00,
  pingPongLoop = 0x10,
  oneShot = 0x80,
  reverseOneShot = 0x88,
  unknown = 0xff,
};

struct Sc88SampleDescriptor {
  std::uint16_t reference{};
  std::uint32_t offset{};
  std::uint8_t rawWaveBank{};
  std::uint8_t waveBank{};
  std::uint32_t sampleStart{};
  std::int16_t initialPitch{};
  std::uint8_t rootKey{};
  std::uint32_t loopStart{};
  std::uint8_t rawPlaybackMode{};
  Sc88SamplePlaybackMode playbackMode{Sc88SamplePlaybackMode::unknown};
  std::uint32_t sampleEnd{};
  std::int16_t sustainPitch{};
  std::uint16_t portamentoOffset{};
  // The final descriptor word is preserved losslessly. Cross-generation
  // waveform matches reject the earlier working name "initial value"; its
  // role and signedness remain unproved.
  std::uint16_t rawDescriptorWord18{};

  [[nodiscard]] constexpr std::uint32_t sampleAddressSpan() const noexcept {
    return sampleEnd - sampleStart;
  }
  [[nodiscard]] constexpr std::uint32_t samplePointCount() const noexcept {
    return sampleAddressSpan() + 1U;
  }
  [[nodiscard]] constexpr std::uint32_t loopAddressSpan() const noexcept {
    return sampleEnd - loopStart;
  }
  [[nodiscard]] constexpr std::uint32_t loopPointCount() const noexcept {
    return loopAddressSpan() + 1U;
  }
};

/**
 * Read-only forensic view of lineage-supported SC-88 tone-common fields.
 *
 * Offsets and encoded words are native SC-88 facts. Field group names come
 * from the measured SC-55/SC-88 alignment and do not imply that the two
 * generations share units, curves, or DSP algorithms.
 */
struct Sc88ToneCommonForensics {
  std::uint16_t rawLevel{};
  std::uint8_t rawPitchCurve{};
  std::uint8_t lfo1Waveform{};
  std::uint8_t rawLfo1Rate{};
  std::uint8_t rawLfo1Delay{};
  std::uint16_t rawLfo1Fade{};
  std::uint8_t partialCount{};
  std::uint8_t partialMask{};
  std::uint16_t rawTrailer{};
};

/**
 * Read-only forensic view of the 148-byte SC-88 partial recipe.
 *
 * Values remain lossless ROM encodings. Only the signed centered pan and
 * coarse-pitch bytes have an observed direct ordering; every other conversion
 * must be proved by a controlled SC-88/VA probe before entering the realtime
 * synthesis contract.
 */
struct Sc88TonePartialForensics {
  std::int8_t pan{};
  std::uint16_t rawLfo2Waveform{};
  std::uint16_t rawLfo2Rate{};
  std::uint16_t rawLfo2Delay{};
  std::uint16_t rawLfo2Fade{};
  std::int16_t rawFinePitch{};
  std::int16_t rawRandomPitch{};
  std::int16_t rawPitchKeyFollow{};
  std::int8_t coarsePitch{};
  std::uint8_t rawPitchLfo1Depth{};
  std::uint16_t rawPitchLfo2Depth{};
  std::uint16_t rawPitchEnvelopeDepth{};
  std::array<std::uint16_t, 6> rawPitchEnvelopeLevels{};
  std::array<std::uint8_t, 5> rawPitchEnvelopeTimes{};
  std::uint8_t rawPitchTimeKeyFollowT1T4{};
  std::uint8_t rawPitchTimeKeyFollowT5{};
  std::uint16_t rawPitchEnvelopeVelocity{};
  std::uint8_t rawPitchEnvelopeTimeVelocity{};

  std::uint16_t rawTvfVelocityCurve{};
  std::uint8_t rawTvfBaseCutoff{};
  std::uint8_t rawTvfResonance{};
  std::uint8_t rawTvfType{};
  std::uint16_t rawTvfKeyCurve{};
  std::uint16_t rawTvfKeyFollow{};
  std::uint16_t rawTvfLfo1Depth{};
  std::uint16_t rawTvfLfo2Depth{};
  std::uint16_t rawTvfEnvelopeDepth{};
  std::array<std::uint16_t, 5> rawTvfEnvelopeLevels{};
  std::array<std::uint8_t, 5> rawTvfEnvelopeTimes{};
  std::uint8_t rawTvfTimeKeyFollowT1T4{};
  std::uint8_t rawTvfTimeKeyFollowT5{};
  std::uint16_t rawTvfCutoffVelocity{};
  std::uint8_t rawTvfTimeVelocityT1T2{};
  std::uint8_t rawTvfTimeVelocityT3T5{};

  std::uint16_t rawTvaVelocityCurve{};
  std::uint16_t rawTvaLevel{};
  std::uint16_t rawTvaBiasPoint{};
  std::uint16_t rawTvaBiasLevel{};
  std::uint16_t rawTvaLfo1Depth{};
  std::uint16_t rawTvaLfo2Depth{};
  std::array<std::uint16_t, 4> rawTvaEnvelopeLevels{};
  std::array<std::uint8_t, 5> rawTvaEnvelopeTimes{};
  std::array<std::uint8_t, 5> rawTvaEnvelopeShapes{};
  std::uint8_t rawTvaTimeKeyFollowT1T4{};
  std::uint8_t rawTvaTimeKeyFollowT5{};
  std::uint8_t rawTvaTimeVelocityT1T2{};
  std::uint8_t rawTvaTimeVelocityT3T5{};
  std::uint16_t rawTrailer{};
};

struct Sc88TonePartial {
  std::uint16_t multisampleReference{};
  Sc88TonePartialForensics forensics{};
  std::array<std::byte, 148> rawParameters{};
};

struct Sc88ToneRecord {
  std::uint32_t offset{};
  std::string name;
  Sc88ToneCommonForensics forensics{};
  std::array<std::byte, 22> rawCommon{};
  std::vector<Sc88TonePartial> partials;
};

struct Sc88ToneMapBank {
  std::uint8_t bankMsb{};
  std::array<std::uint32_t, 128> toneOffsets{};
};

/**
 * Evidence-level layout facts decoded from an SC-88 control ROM.
 *
 * The decoder exposes only relationships proved by the native v1.00/v1.01
 * evidence: drum records, named multisample zones, fixed sample descriptors,
 * one/two-partial tone records, and the SC-88 variation-bank index. Unresolved
 * TVA/TVF/LFO parameter bytes remain raw and cannot silently become invented
 * synthesis semantics.
 */
struct Sc88ControlRomLayout {
  bool headerMatched{};
  std::uint32_t headerOffset{};
  std::uint32_t drumSetTableOffset{};
  std::uint32_t drumSetRecordStride{};
  std::uint32_t drumSetEntryCount{};
  std::vector<Sc88DrumSet> drumSets;
  bool multisampleHeaderMatched{};
  std::uint32_t multisampleHeaderOffset{};
  std::uint32_t multisampleTableOffset{};
  std::uint32_t multisampleTableEndOffset{};
  std::vector<Sc88MultisampleRecord> multisamples;
  std::uint32_t sampleDescriptorTableOffset{};
  std::uint32_t sampleDescriptorRecordStride{};
  std::vector<Sc88SampleDescriptor> sampleDescriptors;
  std::vector<Sc88ToneRecord> tones;
  std::uint32_t toneMapOffset{};
  std::vector<Sc88ToneMapBank> toneMapBanks;

  [[nodiscard]] const Sc88ToneRecord* resolveTone(
      std::uint8_t bankMsb, std::uint8_t program) const noexcept;
};

[[nodiscard]] Sc88ControlRomLayout decodeSc88ControlRom(
    std::span<const std::byte> controlRom);

} // namespace gehenna::adel::backends
