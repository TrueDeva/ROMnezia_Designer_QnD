#include "gehenna/adel/backends/vsc32_waveset.h"

#include "gehenna/adel/types.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <utility>

namespace gehenna::adel::backends {
namespace {

#include "generated/vsc32_native_program_map.inc"

constexpr std::array profiles{
  Vsc32ProfileDescriptor{
    Vsc32Profile::sc55,
    "roland.vsc32.sc55",
    "VSC 3.2 SC-55-compatible software set",
    "vsc55.dat",
    1807804U,
    422588U,
    1385216U,
    "397804c02ec7b1fc57b842fd6a1a331ebf9962404538b57f2c8d01732e6647cb"},
  Vsc32ProfileDescriptor{
    Vsc32Profile::sc88,
    "roland.vsc32.sc88",
    "VSC 3.2 SC-88-compatible software set",
    "vsc88.dat",
    2820984U,
    428408U,
    2392576U,
    "9c37024333e0f7fb26c4be20ad0bf50368fb3baf83ed9719fedbb249abb4d9f2"},
  Vsc32ProfileDescriptor{
    Vsc32Profile::sc88pro,
    "roland.vsc32.sc88pro",
    "VSC 3.2 SC-88Pro-compatible software set",
    "vsc88pro.dat",
    3965564U,
    441212U,
    3524352U,
    "add215cbb6be16d50d589b8743d740a1645baf37d924d2cda7594659ad3f8393"},
};

constexpr std::array rateModes{
  Vsc32RateModeDescriptor{Vsc32RateMode::rate11025, 11025.0, 125U},
  Vsc32RateModeDescriptor{Vsc32RateMode::rate22050, 22050.0, 250U},
  Vsc32RateModeDescriptor{Vsc32RateMode::rate44100, 44100.0, 500U},
};

const std::array rackProfiles{
  RackProfileDescriptor{
    "roland.vsc32.sc55",
    "Roland Virtual Sound Canvas 3.2 (SC-55 mode)",
    "gehenna.roland.vsc32",
    "roland.vsc32.v3.2.family",
    RackProfileClass::softwareInstrument,
    RackProfileReadiness::realtime,
    rackExperiences(RackExperience::player, RackExperience::playback),
    true,
    EvidenceClass::softwareReference,
    "docs/adr/0002-vsc32-owner-media-backend.md",
    "Exact VSC 3.2 owner bank recognized; native deterministic dry PCM subset is realtime; full VSC/SC-55 hardware equivalence is not claimed."},
  RackProfileDescriptor{
    "roland.vsc32.sc88",
    "Roland Virtual Sound Canvas 3.2 (SC-88 mode)",
    "gehenna.roland.vsc32",
    "roland.vsc32.v3.2.family",
    RackProfileClass::softwareInstrument,
    RackProfileReadiness::realtime,
    rackExperiences(RackExperience::player, RackExperience::playback),
    true,
    EvidenceClass::softwareReference,
    "docs/adr/0002-vsc32-owner-media-backend.md",
    "Exact VSC 3.2 owner bank recognized; native deterministic dry PCM subset is realtime; full VSC/SC-88 hardware equivalence is not claimed."},
  RackProfileDescriptor{
    "roland.vsc32.sc88pro",
    "Roland Virtual Sound Canvas 3.2 (SC-88Pro mode)",
    "gehenna.roland.vsc32",
    "roland.vsc32.v3.2.family",
    RackProfileClass::softwareInstrument,
    RackProfileReadiness::realtime,
    rackExperiences(RackExperience::player, RackExperience::playback),
    true,
    EvidenceClass::softwareReference,
    "docs/adr/0002-vsc32-owner-media-backend.md",
    "Exact VSC 3.2 owner bank recognized; native deterministic dry PCM subset is realtime; full VSC/SC-88Pro hardware equivalence is not claimed."},
};

std::uint32_t readLittleEndian24(
    const std::span<const std::byte> bytes,
    const std::size_t offset) noexcept {
  return std::to_integer<std::uint32_t>(bytes[offset]) |
         (std::to_integer<std::uint32_t>(bytes[offset + 1U]) << 8U) |
         (std::to_integer<std::uint32_t>(bytes[offset + 2U]) << 16U);
}

std::uint16_t readLittleEndian16(
    const std::span<const std::byte> bytes,
    const std::size_t offset) noexcept {
  return static_cast<std::uint16_t>(
    std::to_integer<std::uint16_t>(bytes[offset]) |
    (std::to_integer<std::uint16_t>(bytes[offset + 1U]) << 8U));
}

bool isZeroRecord(const std::span<const std::byte> record) noexcept {
  for (const auto value : record) {
    if (value != std::byte{}) return false;
  }
  return true;
}

bool isPrintable(const std::byte value) noexcept {
  const auto byte = std::to_integer<unsigned int>(value);
  return byte >= 0x20U && byte < 0x7fU;
}

std::string decodeBoundedName(const std::span<const std::byte> record) {
  constexpr std::size_t nameBytes = 12U;
  std::string name;
  name.reserve(nameBytes);
  for (std::size_t index = 0; index < nameBytes && index < record.size(); ++index) {
    const auto value = std::to_integer<unsigned int>(record[index]);
    if (value == 0U) break;
    if (!isPrintable(record[index])) return {};
    name.push_back(static_cast<char>(value));
  }
  return name;
}

} // namespace

std::span<const Vsc32ProfileDescriptor> vsc32Profiles() noexcept {
  return profiles;
}

std::span<const Vsc32ProgramMapEntry>
vsc32ProgramMap(const Vsc32Profile profile) noexcept {
  switch (profile) {
    case Vsc32Profile::sc55: return vsc32Sc55ProgramMap;
    case Vsc32Profile::sc88: return vsc32Sc88ProgramMap;
    case Vsc32Profile::sc88pro: return vsc32Sc88proProgramMap;
  }
  return {};
}

std::span<const Vsc32RateModeDescriptor> vsc32RateModes() noexcept {
  return rateModes;
}

std::optional<Vsc32RateMode> vsc32RateModeFor(const double sampleRate) noexcept {
  for (const auto& descriptor : rateModes)
    if (std::abs(sampleRate - descriptor.sampleRate) < 0.5)
      return descriptor.mode;
  return std::nullopt;
}

Vsc32TvaSourceContract vsc32TvaSourceContract(
    const Vsc32DefinitionTopology::ToneRecord::Partial& partial) noexcept {
  Vsc32TvaSourceContract result;
  result.targetFloats[0] = 0.0F;
  for (std::size_t index = 0U; index < 4U; ++index)
    result.targetFloats[index + 1U] =
      static_cast<float>(partial.tvaTargetSources[index]) * 0.007874016F;
  result.durationSelectors = partial.tvaDurationSources;
  return result;
}

Vsc32TvfSourceContract vsc32TvfSourceContract(
    const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
    const std::uint8_t instrumentSelector) noexcept {
  Vsc32TvfSourceContract result;
  result.baseSelector = partial.tvfSource25;
  result.baseInstrumentSelector = instrumentSelector;
  result.baseIndex = static_cast<std::uint8_t>(std::clamp(
      static_cast<int>(result.baseSelector & 0x7fU) - 0x40 +
        static_cast<int>(instrumentSelector & 0x7fU), 0, 0x80));
  result.durationSources = partial.tvfDurationSources;
  result.durationMapSelector = partial.tvfDurationMapSelector;
  result.releaseMapSelector = partial.tvfReleaseMapSelector;
  result.durationKeyFollowSelector = partial.tvfDurationKeyFollowSelector;
  result.releaseKeyFollowSelector = partial.tvfReleaseKeyFollowSelector;
  result.levelSources = partial.tvfLevelSources;
  result.modulationSource = partial.tvfSource24;
  result.modulationSource19 = partial.tvfSource19;
  result.lfoStateSelector = partial.tvfSource3e;
  result.cutoffTableSelector = partial.tvfSource28;
  result.cutoffKeyFollowSource = partial.tvfSource29;
  result.filterMode = static_cast<std::uint8_t>(partial.tvfSource27 & 0x03U);
  result.lfoDepthSelector = partial.tvfSource2a;
  result.lfoIntervalSource = partial.lfoIntervalSource;
  result.lfoFadeSource = partial.lfoFadeSource;
  // Keep the exact AFA08 conversion in the prepared recipe. This is a
  // source-level envelope view, not a claim about the private cutoff table.
  for (std::size_t index = 0U; index < result.levelFloats.size(); ++index)
    result.levelFloats[index] =
      (static_cast<float>(result.levelSources[index] & 0x7fU) - 64.0F) *
      0.015625F;
  return result;
}

std::span<const RackProfileDescriptor> vsc32RackProfiles() noexcept {
  return rackProfiles;
}

Vsc32ContainerLayout inspectVsc32Container(
    const std::span<const std::byte> bytes) noexcept {
  Vsc32ContainerLayout result;
  constexpr std::size_t minimumHeaderBytes = 84U;
  constexpr std::size_t declaredSizeOffset = 0x20U;
  constexpr std::size_t pcmOffsetOffset = 0x28U;
  if (bytes.size() < minimumHeaderBytes ||
      bytes.size() > std::numeric_limits<std::uint32_t>::max())
    return result;

  result.declaredBytes = readLittleEndian24(bytes, declaredSizeOffset);
  result.pcmOffset = readLittleEndian24(bytes, pcmOffsetOffset);
  if (result.declaredBytes != bytes.size() ||
      result.pcmOffset < minimumHeaderBytes ||
      result.pcmOffset >= result.declaredBytes)
    return result;

  result.structurallyValid = true;
  result.definitionBytes = result.pcmOffset;
  result.wavePayloadBytes = result.declaredBytes - result.pcmOffset;
  // XOR reversal and byte de-transposition preserve length. The mapped VSC
  // scalar renderer consumes one signed 8-bit sample per payload byte.
  result.pcmSampleValues = result.wavePayloadBytes;
  return result;
}

const Vsc32ProfileDescriptor* identifyVsc32Container(
    const std::span<const std::byte> bytes) {
  const auto layout = inspectVsc32Container(bytes);
  if (!layout.structurallyValid) return nullptr;

  const auto digest = sha256(bytes).hex();
  for (const auto& profile : profiles) {
    if (bytes.size() == profile.sourceBytes && digest == profile.sha256 &&
        layout.definitionBytes == profile.definitionBytes &&
        layout.pcmSampleValues == profile.pcmSampleValues)
      return &profile;
  }
  return nullptr;
}

std::optional<Vsc32PreparedBank> decodeVsc32Container(
    const Vsc32Profile profile,
    const std::span<const std::byte> bytes) {
  const auto layout = inspectVsc32Container(bytes);
  if (!layout.structurallyValid || bytes.size() < 84U) return std::nullopt;

  std::vector<std::byte> decoded(bytes.begin(), bytes.end());
  const std::array<std::byte, 4U> key{
    decoded[80U], decoded[81U], decoded[82U], decoded[83U]};
  for (std::size_t index = 0x34U; index < decoded.size(); ++index)
    decoded[index] ^= key[index % key.size()];

  std::size_t positionA = layout.pcmOffset;
  std::size_t positionB = layout.pcmOffset;
  std::size_t positionC = layout.pcmOffset;
  while (positionA < decoded.size()) {
    if (positionB >= decoded.size()) return std::nullopt;
    std::swap(decoded[positionA], decoded[positionB]);
    ++positionA;
    positionB += 256U;
    if (positionB >= decoded.size()) {
      ++positionC;
      positionB = positionC;
    }
  }

  Vsc32PreparedBank result;
  result.profile = profile;
  result.definition.assign(decoded.begin(), decoded.begin() + layout.pcmOffset);
  result.pcm.resize(layout.wavePayloadBytes);
  for (std::size_t index = 0; index < result.pcm.size(); ++index)
    std::memcpy(&result.pcm[index], &decoded[layout.pcmOffset + index], 1U);
  return result;
}

std::optional<Vsc32DefinitionTopology> decodeVsc32DefinitionTopology(
    const std::span<const std::byte> definition,
    const std::uint64_t pcmSampleValues) {
  constexpr std::uint16_t kMissingVariation = 0xffffU;
  // These are the clear decoded-table anchors shared by all three VSC 3.2
  // WaveSets. The first table is a fixed 0xD8 tone record; the later table is
  // a fixed 16-byte sample descriptor array terminated by an all-zero record.
  constexpr std::size_t toneTableOffset = 0x34U;
  constexpr std::size_t toneRecordBytes = 0xd8U;
  constexpr std::size_t zoneTableOffset = 0x4f1d4U;
  constexpr std::size_t zoneRecordBytes = 60U;
  constexpr std::size_t zoneRecordCount = 500U;
  constexpr std::size_t sampleTableOffset = 0x56704U;
  constexpr std::size_t sampleRecordBytes = 16U;
  constexpr std::size_t variationTableOffset = 0x5c4c4U;
  constexpr std::size_t variationTableBytes =
      Vsc32DefinitionTopology::variationEntryCount * 2U;
  if (definition.size() < sampleTableOffset + sampleRecordBytes ||
      definition.size() < zoneTableOffset + zoneRecordBytes * zoneRecordCount)
    return std::nullopt;

  Vsc32DefinitionTopology topology;
  topology.toneTableOffset = static_cast<std::uint32_t>(toneTableOffset);
  topology.toneRecordBytes = static_cast<std::uint32_t>(toneRecordBytes);
  topology.zoneTableOffset = static_cast<std::uint32_t>(zoneTableOffset);
  topology.zoneRecordBytes = static_cast<std::uint32_t>(zoneRecordBytes);
  topology.sampleTableOffset = static_cast<std::uint32_t>(sampleTableOffset);
  topology.sampleRecordBytes = static_cast<std::uint32_t>(sampleRecordBytes);
  topology.variationToneIndices.fill(kMissingVariation);

  for (std::size_t offset = toneTableOffset;
       offset + toneRecordBytes <= sampleTableOffset;
       offset += toneRecordBytes) {
    const auto record = definition.subspan(offset, toneRecordBytes);
    if (isZeroRecord(record)) break;
    const auto name = decodeBoundedName(record);
    if (name.empty()) return std::nullopt;
    Vsc32DefinitionTopology::ToneRecord tone;
    tone.definitionOffset = static_cast<std::uint32_t>(offset);
    tone.name = name;
    tone.record.assign(record.begin(), record.end());
    // The fixed record has a 0x20-byte header followed by two 0x5C-byte
    // partial slots. The zone word is partial+2 and the mask is tone+0x12.
    tone.partialMask = std::to_integer<std::uint8_t>(record[0x12U]) & 0x03U;
    tone.gainSource0c = std::to_integer<std::uint8_t>(record[0x0cU]);
    tone.lfoWaveform = std::to_integer<std::uint8_t>(record[0x0eU]) & 0x0fU;
    tone.lfoPhaseSource = std::to_integer<std::uint8_t>(record[0x0fU]);
    tone.pitchCurveSelector = std::to_integer<std::uint8_t>(record[0x13U]);
    for (std::size_t partial = 0; partial < tone.partials.size(); ++partial) {
      // The native producer addresses the two 0x5c voice records from the
      // tone base at +0x20.  The zone/variation word is at record+2; the
      // previous +0x24/+0x5a transcription was four bytes late and crossed
      // the second record by two bytes.
      const auto partialOffset = 0x20U + partial * 0x5cU;
      tone.partials[partial].zoneKeyShift =
        std::to_integer<std::uint8_t>(record[partialOffset + 0x01U]);
      tone.partials[partial].zoneIndex =
        readLittleEndian16(record, partialOffset + 0x02U);
      const auto producerOffset = partialOffset;
      tone.partials[partial].panSource9 =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x09U]);
      tone.partials[partial].coarsePitch =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x0aU]);
      tone.partials[partial].finePitch =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x0bU]);
      tone.partials[partial].keyFollow =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x0dU]);
      tone.partials[partial].pitchLfoTone0e =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x0eU]);
      tone.partials[partial].lfoPhaseTone0f =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x0fU]);
      for (std::size_t source = 0U; source < 5U; ++source)
        tone.partials[partial].pitchDurationSources[source] =
          std::to_integer<std::uint8_t>(record[producerOffset + 0x17U + source]);
      tone.partials[partial].pitchDurationMapSelector =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x1eU]);
      tone.partials[partial].pitchDurationTerminalMapSelector =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x1fU]);
      tone.partials[partial].pitchDurationMapKeyFollow =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x20U]);
      tone.partials[partial].pitchDurationTerminalKeyFollow =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x21U]);
      tone.partials[partial].pitchDurationPostprocessSource =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x23U]);
      tone.partials[partial].pitchEnvelopeToneScaleSelector =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x1aU]);
      for (std::size_t source = 0U; source < 5U; ++source)
        tone.partials[partial].pitchEnvelopeLevelSources[source] =
          std::to_integer<std::uint8_t>(record[producerOffset + 0x1cU + source]);
      tone.partials[partial].pitchEnvelopeSource18 =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x22U]);
      tone.partials[partial].tvaLfoSelector48 =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x48U]);
      tone.partials[partial].gainMap =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x40U]);
      tone.partials[partial].lower =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x41U]);
      tone.partials[partial].base =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x42U]);
      tone.partials[partial].upper =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x43U]);
      tone.partials[partial].envelope =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x44U]);
      tone.partials[partial].partialGain =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x45U]);
      tone.partials[partial].keyMap =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x46U]);
      tone.partials[partial].keyDepth =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x47U]);
      // ADB90 passes partial +0x40 to A4C07.  Its map/key-follow lanes are
      // therefore +0x15..+0x18 relative to that sub-record (+0x55..+0x58
      // in the 0x5c-byte partial), not the earlier TVF source bytes at
      // +0x15..+0x18 of the partial itself.
      tone.partials[partial].tvaAttackMapSelector =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x55U]);
      tone.partials[partial].tvaReleaseMapSelector =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x56U]);
      tone.partials[partial].tvaAttackKeyFollow =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x57U]);
      tone.partials[partial].tvaReleaseKeyFollow =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x58U]);
      tone.partials[partial].tvaAttackVelocitySource =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x59U]);
      tone.partials[partial].tvaDecayVelocitySource =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x5aU]);
      for (std::size_t source = 0U; source < 5U; ++source)
        tone.partials[partial].tvaKeyFollowSources[source] =
          std::to_integer<std::uint8_t>(record[producerOffset + 0x34U + source]);
      for (std::size_t source = 0U; source < 4U; ++source)
        tone.partials[partial].tvaTargetSources[source] =
          std::to_integer<std::uint8_t>(record[producerOffset + 0x4aU + source]);
      for (std::size_t source = 0U; source < 5U; ++source)
        tone.partials[partial].tvaDurationSources[source] =
          std::to_integer<std::uint8_t>(record[producerOffset + 0x4eU + source]);
      for (std::size_t source = 0U; source < 5U; ++source)
        tone.partials[partial].tvfDurationSources[source] =
          std::to_integer<std::uint8_t>(record[producerOffset + 0x32U + source]);
      tone.partials[partial].tvfDurationMapSelector =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x39U]);
      tone.partials[partial].tvfReleaseMapSelector =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x3aU]);
      tone.partials[partial].tvfDurationKeyFollowSelector =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x3bU]);
      tone.partials[partial].tvfReleaseKeyFollowSelector =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x3cU]);
      for (std::size_t source = 0U; source < 5U; ++source)
        tone.partials[partial].tvfLevelSources[source] =
          std::to_integer<std::uint8_t>(record[producerOffset + 0x2dU + source]);
      tone.partials[partial].tvfSource19 =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x3dU]);
      tone.partials[partial].tvfSource24 =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x24U]);
      tone.partials[partial].tvfSource25 =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x25U]);
      tone.partials[partial].tvfSource27 =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x27U]);
      tone.partials[partial].tvfSource28 =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x28U]);
      tone.partials[partial].tvfSource29 =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x29U]);
      tone.partials[partial].tvfSource2a =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x2aU]);
      tone.partials[partial].tvfSource2d =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x2dU]);
      tone.partials[partial].tvfSource3e =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x3eU]);
      tone.partials[partial].tvfSource3f =
        std::to_integer<std::uint8_t>(record[producerOffset + 0x3fU]);
      tone.partials[partial].lfoIntervalSource =
        std::to_integer<std::uint8_t>(record[0x10U]);
      tone.partials[partial].lfoFadeSource =
        std::to_integer<std::uint8_t>(record[0x11U]);
    }
    topology.tones.push_back(std::move(tone));
  }
  if (topology.tones.empty()) return std::nullopt;

  bool sawTerminator = false;
  for (std::size_t offset = sampleTableOffset;
       offset + sampleRecordBytes <= definition.size();
       offset += sampleRecordBytes) {
    const auto record = definition.subspan(offset, sampleRecordBytes);
    if (isZeroRecord(record)) {
      sawTerminator = true;
      break;
    }
    const auto descriptor = Vsc32SampleDescriptor{
      readLittleEndian24(record, 1U),
      readLittleEndian16(record, 4U),
      readLittleEndian16(record, 6U),
      readLittleEndian16(record, 8U),
      std::to_integer<std::uint8_t>(record[10U]),
      std::to_integer<std::uint8_t>(record[11U]),
      readLittleEndian16(record, 12U),
      readLittleEndian16(record, 14U),
      std::to_integer<std::uint8_t>(record[0U]),
    };
    if (descriptor.sampleLength == 0U || descriptor.loopLength > descriptor.sampleLength ||
        descriptor.loopMode > 2U || descriptor.rootKey > 127U ||
        static_cast<std::uint64_t>(descriptor.pcmOffset) + descriptor.sampleLength >
          pcmSampleValues)
      return std::nullopt;
    topology.samples.push_back(descriptor);
  }
  if (!sawTerminator || topology.samples.empty()) return std::nullopt;

  topology.zones.reserve(zoneRecordCount);
  for (std::size_t index = 0; index < zoneRecordCount; ++index) {
    const auto offset = zoneTableOffset + index * zoneRecordBytes;
    const auto record = definition.subspan(offset, zoneRecordBytes);
    Vsc32DefinitionTopology::ZoneRecord zone;
    zone.definitionOffset = static_cast<std::uint32_t>(offset);
    zone.name = decodeBoundedName(record.first<12U>());
    zone.header.assign(record.begin(), record.begin() + 28U);
    for (std::size_t key = 0U; key < zone.keyHigh.size(); ++key)
      zone.keyHigh[key] = std::to_integer<std::uint8_t>(record[12U + key]);
    for (std::size_t sample = 0; sample < zone.sampleIndices.size(); ++sample) {
      const auto value = readLittleEndian16(record, 28U + sample * 2U);
      if (value != 0xffffU && value >= topology.samples.size()) return std::nullopt;
      zone.sampleIndices[sample] = value;
    }
    topology.zones.push_back(std::move(zone));
  }
  if (definition.size() >= variationTableOffset + variationTableBytes) {
    topology.variationTablePresent = true;
    for (std::size_t index = 0U; index < Vsc32DefinitionTopology::variationEntryCount;
         ++index) {
      const auto value = readLittleEndian16(definition,
                                            variationTableOffset + index * 2U);
      if (value != kMissingVariation && value >= topology.tones.size()) return std::nullopt;
      topology.variationToneIndices[index] = value;
      if (value != kMissingVariation) ++topology.variationMappedCount;
    }
  }
  constexpr std::size_t drumProgramTableOffset = 0x644c4U;
  constexpr std::size_t drumKitTableOffset = 0x64544U;
  constexpr std::size_t drumKitRecordBytes = 0x48cU;
  if (definition.size() >= drumKitTableOffset + drumKitRecordBytes) {
    if ((definition.size() - drumKitTableOffset) % drumKitRecordBytes != 0U)
      return std::nullopt;
    const auto count = (definition.size() - drumKitTableOffset) / drumKitRecordBytes;
    if (count > 128U) return std::nullopt;
    topology.drumKits.reserve(count);
    for (std::size_t kit = 0U; kit < count; ++kit) {
      const auto record = definition.subspan(
          drumKitTableOffset + kit * drumKitRecordBytes, drumKitRecordBytes);
      Vsc32DefinitionTopology::DrumKit decoded;
      decoded.name = decodeBoundedName(record.subspan(0x480U, 12U));
      for (std::size_t key = 0U; key < 128U; ++key) {
        const auto tone = readLittleEndian16(record, key * 2U);
        if (tone != 0xffffU && tone >= topology.tones.size()) return std::nullopt;
        decoded.toneIndices[key] = tone;
        auto& entry = decoded.keys[key];
        entry.level = std::to_integer<std::uint8_t>(record[0x100U + key]);
        entry.playNote = std::to_integer<std::uint8_t>(record[0x180U + key]);
        entry.assignGroup = std::to_integer<std::uint8_t>(record[0x200U + key]);
        entry.pan = std::to_integer<std::uint8_t>(record[0x280U + key]);
        entry.reverbSend = std::to_integer<std::uint8_t>(record[0x300U + key]);
        entry.chorusSend = std::to_integer<std::uint8_t>(record[0x380U + key]);
        // AAD67 initializes the extra runtime delay row from DAT_00134F00,
        // whose hash-pinned initial bytes are all zero. It is not a kit lane.
        entry.delaySend = 0U;
        const auto flags = std::to_integer<std::uint8_t>(record[0x400U + key]);
        entry.receiveNoteOff = (flags & 0x01U) != 0U ? 1U : 0U;
        entry.receiveNoteOn = (flags & 0x10U) != 0U ? 1U : 0U;
      }
      topology.drumKits.push_back(std::move(decoded));
    }
    for (std::size_t program = 0U; program < 128U; ++program) {
      const auto kit = std::to_integer<std::uint8_t>(
          definition[drumProgramTableOffset + program]);
      if (kit != 0xffU && kit >= topology.drumKits.size()) return std::nullopt;
      topology.drumProgramKitIndices[program] = kit;
    }
    topology.drumProgramTablePresent = true;
  }
  return topology;
}

std::uint16_t vsc32SelectZoneSample(
    const Vsc32DefinitionTopology& topology,
    const Vsc32DefinitionTopology::ToneRecord::Partial& partial,
    const std::uint8_t midiKey) noexcept {
  constexpr std::uint16_t missing = 0xffffU;
  if (partial.zoneIndex >= topology.zones.size()) return missing;
  // AB3ED uses signed IDIV, truncating toward zero, rather than descriptor
  // root-key ranking. Its input is the native part/global-transposed key.
  const auto key = std::clamp(
      ((static_cast<int>(midiKey) - 60) *
           (static_cast<int>(partial.keyFollow) - 64) + 600) / 10,
      0, 127);
  const auto& zone = topology.zones[partial.zoneIndex];
  for (std::size_t index = 0U; index < zone.sampleIndices.size(); ++index) {
    const auto high = static_cast<int>(zone.keyHigh[index]) +
                      static_cast<int>(partial.zoneKeyShift) - 64;
    if (key != 0 && high < key) continue;
    const auto sample = zone.sampleIndices[index];
    // The owner accepts only the selected slot; it never hunts through other
    // descriptors when that zone is absent.
    return sample < topology.samples.size() ? sample : missing;
  }
  return missing;
}

} // namespace gehenna::adel::backends
