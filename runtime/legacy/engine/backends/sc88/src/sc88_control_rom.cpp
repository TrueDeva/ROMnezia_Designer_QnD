#include "gehenna/adel/backends/sc88_control_rom.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace gehenna::adel::backends {
namespace {

constexpr std::size_t kHeaderOffset = 0x7fc0;
constexpr std::string_view kHeaderMarker{"GS-64 VER=3.00  SC-88"};
constexpr std::size_t kDrumSetTableOffset = 0x24130;
constexpr std::size_t kDrumSetRecordStride = 0x50c;
constexpr std::size_t kDrumSetNameBytes = 12;
constexpr std::size_t kDrumSetEntryCount = 128;
constexpr std::size_t kDrumSetReferenceOffset = kDrumSetNameBytes;
constexpr std::size_t kDrumSetReferenceBytes = kDrumSetEntryCount * 3;
constexpr std::size_t kDrumSetParameterOffset =
  kDrumSetReferenceOffset + kDrumSetReferenceBytes;
constexpr std::size_t kDrumSetParameterArrayCount = 7;
constexpr std::size_t kMultisampleHeaderOffset = 0x2ff80;
constexpr std::string_view kMultisampleHeaderMarker{"SC-88 Ver101"};
constexpr std::size_t kMultisampleTableOffset = 0x30000;
constexpr std::size_t kMultisampleTableEndOffset = 0x3606c;
constexpr std::size_t kMultisampleNameOffset = 2;
constexpr std::size_t kMultisampleNameBytes = 12;
constexpr std::array<std::byte, 2> kMultisamplePayloadHeader{
  std::byte{0x03}, std::byte{0xff}};
constexpr std::size_t kMultisampleZoneBytes = 6;
constexpr std::size_t kSampleDescriptorTableOffset = 0x36100;
constexpr std::size_t kSampleDescriptorReferenceBase = 0x6100;
constexpr std::size_t kSampleDescriptorStride = 20;
constexpr std::size_t kSampleDescriptorCount = 1921;
constexpr std::size_t kToneMapOffset = 0x21680;
constexpr std::size_t kToneMapBankStride = 128 * 3;
constexpr std::uint32_t kMissingTone = 0xffffff;
constexpr std::array<std::uint8_t, 22> kSc88VariationBanks{
  0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
  16, 17, 18, 19, 24, 25, 26, 32, 33, 40};
struct ToneTableSpan { std::size_t begin; std::size_t end; };
constexpr std::array<ToneTableSpan, 4> kToneTableSpans{{
  {0x40000, 0x4ff78},
  {0x50000, 0x5a728},
  {0x60000, 0x6ffa8},
  {0x70000, 0x74f80},
}};

bool matchesAt(const std::span<const std::byte> bytes,
               const std::size_t offset,
               const std::string_view marker) {
  if (offset > bytes.size() || marker.size() > bytes.size() - offset) return false;
  for (std::size_t i = 0; i < marker.size(); ++i) {
    if (std::to_integer<unsigned char>(bytes[offset + i]) !=
        static_cast<unsigned char>(marker[i])) return false;
  }
  return true;
}

bool isDisplayCharacter(const unsigned char value) {
  return value == ' ' || (value >= 0x21 && value <= 0x7e);
}

std::string readName(const std::span<const std::byte> bytes, const std::size_t offset) {
  std::string result;
  result.reserve(kDrumSetNameBytes);
  for (std::size_t i = 0; i < kDrumSetNameBytes; ++i) {
    const auto value = std::to_integer<unsigned char>(bytes[offset + i]);
    if (!isDisplayCharacter(value)) return {};
    result.push_back(static_cast<char>(value));
  }
  while (!result.empty() && result.back() == ' ') result.pop_back();
  return result;
}

bool isRecordStartName(const std::span<const std::byte> bytes, const std::size_t offset) {
  if (offset > bytes.size() || kMultisampleNameBytes > bytes.size() - offset) return false;
  const auto first = std::to_integer<unsigned char>(bytes[offset]);
  if (!std::isalnum(first)) return false;
  for (std::size_t i = 0; i < kMultisampleNameBytes; ++i) {
    if (!isDisplayCharacter(std::to_integer<unsigned char>(bytes[offset + i]))) return false;
  }
  return true;
}

std::uint32_t readBigEndian24(const std::span<const std::byte> bytes,
                              const std::size_t offset) {
  return
    (static_cast<std::uint32_t>(std::to_integer<unsigned char>(bytes[offset])) << 16U) |
    (static_cast<std::uint32_t>(std::to_integer<unsigned char>(bytes[offset + 1])) << 8U) |
    static_cast<std::uint32_t>(std::to_integer<unsigned char>(bytes[offset + 2]));
}

std::uint16_t readBigEndian16(const std::span<const std::byte> bytes,
                              const std::size_t offset) {
  return static_cast<std::uint16_t>(
    (static_cast<std::uint16_t>(std::to_integer<unsigned char>(bytes[offset])) << 8U) |
    static_cast<std::uint16_t>(std::to_integer<unsigned char>(bytes[offset + 1])));
}

std::int16_t readBigEndianSigned16(const std::span<const std::byte> bytes,
                                   const std::size_t offset) {
  return static_cast<std::int16_t>(readBigEndian16(bytes, offset));
}

std::int8_t readSigned8(const std::span<const std::byte> bytes,
                        const std::size_t offset) {
  return std::bit_cast<std::int8_t>(std::to_integer<std::uint8_t>(bytes[offset]));
}

Sc88ToneCommonForensics decodeToneCommonForensics(
    const std::span<const std::byte> common) {
  Sc88ToneCommonForensics decoded;
  decoded.rawLevel = readBigEndian16(common, 0);
  decoded.rawPitchCurve = std::to_integer<std::uint8_t>(common[4]);
  decoded.lfo1Waveform = std::to_integer<std::uint8_t>(common[11]);
  decoded.rawLfo1Rate = std::to_integer<std::uint8_t>(common[14]);
  decoded.rawLfo1Delay = std::to_integer<std::uint8_t>(common[15]);
  decoded.rawLfo1Fade = readBigEndian16(common, 16);
  decoded.partialCount = std::to_integer<std::uint8_t>(common[18]);
  decoded.partialMask = std::to_integer<std::uint8_t>(common[19]);
  decoded.rawTrailer = readBigEndian16(common, 20);
  return decoded;
}

Sc88TonePartialForensics decodeTonePartialForensics(
    const std::span<const std::byte> recipe) {
  Sc88TonePartialForensics decoded;
  decoded.pan = readSigned8(recipe, 4);
  decoded.rawLfo2Waveform = readBigEndian16(recipe, 7);
  decoded.rawLfo2Rate = readBigEndian16(recipe, 10);
  decoded.rawLfo2Delay = readBigEndian16(recipe, 12);
  decoded.rawLfo2Fade = readBigEndian16(recipe, 14);
  decoded.rawFinePitch = readBigEndianSigned16(recipe, 16);
  decoded.rawRandomPitch = readBigEndianSigned16(recipe, 18);
  decoded.rawPitchKeyFollow = readBigEndianSigned16(recipe, 20);
  decoded.coarsePitch = readSigned8(recipe, 22);
  decoded.rawPitchLfo1Depth = std::to_integer<std::uint8_t>(recipe[23]);
  decoded.rawPitchLfo2Depth = readBigEndian16(recipe, 24);
  decoded.rawPitchEnvelopeDepth = readBigEndian16(recipe, 26);
  for (std::size_t index = 0; index < decoded.rawPitchEnvelopeLevels.size(); ++index)
    decoded.rawPitchEnvelopeLevels[index] = readBigEndian16(recipe, 30 + index * 2);
  for (std::size_t index = 0; index < decoded.rawPitchEnvelopeTimes.size(); ++index)
    decoded.rawPitchEnvelopeTimes[index] =
      std::to_integer<std::uint8_t>(recipe[42 + index]);
  decoded.rawPitchTimeKeyFollowT1T4 = std::to_integer<std::uint8_t>(recipe[52]);
  decoded.rawPitchTimeKeyFollowT5 = std::to_integer<std::uint8_t>(recipe[53]);
  decoded.rawPitchEnvelopeVelocity = readBigEndian16(recipe, 54);
  decoded.rawPitchEnvelopeTimeVelocity = std::to_integer<std::uint8_t>(recipe[56]);

  decoded.rawTvfVelocityCurve = readBigEndian16(recipe, 58);
  decoded.rawTvfBaseCutoff = std::to_integer<std::uint8_t>(recipe[60]);
  decoded.rawTvfResonance = std::to_integer<std::uint8_t>(recipe[61]);
  decoded.rawTvfType = std::to_integer<std::uint8_t>(recipe[62]);
  decoded.rawTvfKeyCurve = readBigEndian16(recipe, 64);
  decoded.rawTvfKeyFollow = readBigEndian16(recipe, 66);
  decoded.rawTvfLfo1Depth = readBigEndian16(recipe, 68);
  decoded.rawTvfLfo2Depth = readBigEndian16(recipe, 70);
  decoded.rawTvfEnvelopeDepth = readBigEndian16(recipe, 72);
  for (std::size_t index = 0; index < decoded.rawTvfEnvelopeLevels.size(); ++index)
    decoded.rawTvfEnvelopeLevels[index] = readBigEndian16(recipe, 74 + index * 2);
  for (std::size_t index = 0; index < decoded.rawTvfEnvelopeTimes.size(); ++index)
    decoded.rawTvfEnvelopeTimes[index] =
      std::to_integer<std::uint8_t>(recipe[84 + index]);
  decoded.rawTvfTimeKeyFollowT1T4 = std::to_integer<std::uint8_t>(recipe[94]);
  decoded.rawTvfTimeKeyFollowT5 = std::to_integer<std::uint8_t>(recipe[95]);
  decoded.rawTvfCutoffVelocity = readBigEndian16(recipe, 96);
  decoded.rawTvfTimeVelocityT1T2 = std::to_integer<std::uint8_t>(recipe[98]);
  decoded.rawTvfTimeVelocityT3T5 = std::to_integer<std::uint8_t>(recipe[99]);

  decoded.rawTvaVelocityCurve = readBigEndian16(recipe, 100);
  decoded.rawTvaLevel = readBigEndian16(recipe, 102);
  decoded.rawTvaBiasPoint = readBigEndian16(recipe, 104);
  decoded.rawTvaBiasLevel = readBigEndian16(recipe, 106);
  decoded.rawTvaLfo1Depth = readBigEndian16(recipe, 116);
  decoded.rawTvaLfo2Depth = readBigEndian16(recipe, 118);
  for (std::size_t index = 0; index < decoded.rawTvaEnvelopeLevels.size(); ++index)
    decoded.rawTvaEnvelopeLevels[index] = readBigEndian16(recipe, 120 + index * 2);
  for (std::size_t index = 0; index < decoded.rawTvaEnvelopeTimes.size(); ++index)
    decoded.rawTvaEnvelopeTimes[index] =
      std::to_integer<std::uint8_t>(recipe[128 + index]);
  for (std::size_t index = 0; index < decoded.rawTvaEnvelopeShapes.size(); ++index)
    decoded.rawTvaEnvelopeShapes[index] =
      std::to_integer<std::uint8_t>(recipe[133 + index]);
  decoded.rawTvaTimeKeyFollowT1T4 = std::to_integer<std::uint8_t>(recipe[142]);
  decoded.rawTvaTimeKeyFollowT5 = std::to_integer<std::uint8_t>(recipe[143]);
  decoded.rawTvaTimeVelocityT1T2 = std::to_integer<std::uint8_t>(recipe[144]);
  decoded.rawTvaTimeVelocityT3T5 = std::to_integer<std::uint8_t>(recipe[145]);
  decoded.rawTrailer = readBigEndian16(recipe, 146);
  return decoded;
}

Sc88SamplePlaybackMode decodePlaybackMode(const std::uint8_t raw) {
  switch (raw) {
    case 0x00: return Sc88SamplePlaybackMode::forwardLoop;
    case 0x10: return Sc88SamplePlaybackMode::pingPongLoop;
    case 0x80: return Sc88SamplePlaybackMode::oneShot;
    case 0x88: return Sc88SamplePlaybackMode::reverseOneShot;
    default: return Sc88SamplePlaybackMode::unknown;
  }
}

std::uint8_t decodeWaveBank(const std::uint8_t raw) {
  // The descriptor encodes a four-position segment in the high nibble and a
  // second four-segment plane in bit 0. The canonical 8 MiB reconstruction is
  // ordered by plane, so transpose the two coordinates into [0, 7].
  return static_cast<std::uint8_t>((raw >> 4U) + (raw & 0x01U) * 4U);
}

bool hasValidMultisampleGeometry(const Sc88MultisampleRecord& record) {
  if (record.rawPayload.size() < kMultisamplePayloadHeader.size() + kMultisampleZoneBytes ||
      record.rawHeader != kMultisamplePayloadHeader || record.zones.empty()) return false;
  std::uint8_t priorKey = 0;
  bool first = true;
  for (const auto& zone : record.zones) {
    if (zone.velocityHigh != 0xff || (!first && zone.keyHigh <= priorKey)) return false;
    priorKey = zone.keyHigh;
    first = false;
  }
  return record.zones.back().keyHigh == 0x7f;
}

bool isToneName(const std::span<const std::byte> bytes, const std::size_t offset) {
  if (offset > bytes.size() || 12 > bytes.size() - offset) return false;
  bool hasLetter = false;
  for (std::size_t i = 0; i < 12; ++i) {
    const auto value = std::to_integer<unsigned char>(bytes[offset + i]);
    if (!isDisplayCharacter(value)) return false;
    hasLetter = hasLetter || std::isalpha(value) != 0;
  }
  return hasLetter;
}

bool looksLikeDrumSetName(const std::string_view value) {
  if (value.empty()) return false;
  // The first table is made of device-facing drum-set names. Requiring
  // at least one letter keeps binary parameter bytes from becoming labels.
  return std::any_of(value.begin(), value.end(), [](const char c) {
    return std::isalpha(static_cast<unsigned char>(c)) != 0;
  });
}

} // namespace

Sc88ControlRomLayout decodeSc88ControlRom(const std::span<const std::byte> controlRom) {
  Sc88ControlRomLayout layout;
  layout.headerOffset = static_cast<std::uint32_t>(kHeaderOffset);
  layout.drumSetTableOffset = static_cast<std::uint32_t>(kDrumSetTableOffset);
  layout.drumSetRecordStride = static_cast<std::uint32_t>(kDrumSetRecordStride);
  layout.drumSetEntryCount = static_cast<std::uint32_t>(kDrumSetEntryCount);
  layout.multisampleHeaderOffset = static_cast<std::uint32_t>(kMultisampleHeaderOffset);
  layout.multisampleTableOffset = static_cast<std::uint32_t>(kMultisampleTableOffset);
  layout.multisampleTableEndOffset = static_cast<std::uint32_t>(kMultisampleTableEndOffset);
  layout.sampleDescriptorTableOffset = static_cast<std::uint32_t>(kSampleDescriptorTableOffset);
  layout.sampleDescriptorRecordStride = static_cast<std::uint32_t>(kSampleDescriptorStride);
  layout.toneMapOffset = static_cast<std::uint32_t>(kToneMapOffset);
  layout.headerMatched = matchesAt(controlRom, kHeaderOffset, kHeaderMarker);
  layout.multisampleHeaderMatched =
    matchesAt(controlRom, kMultisampleHeaderOffset, kMultisampleHeaderMarker);

  // Do not infer table offsets from a truncated or unrelated image.  The
  // geometry is a measured fact from the 512 KiB SC-88 control-ROM evidence.
  if (!layout.headerMatched || controlRom.size() < kDrumSetTableOffset + kDrumSetRecordStride)
    return layout;

  for (std::size_t offset = kDrumSetTableOffset;
       offset + kDrumSetRecordStride <= controlRom.size();
       offset += kDrumSetRecordStride) {
    auto name = readName(controlRom, offset);
    if (!looksLikeDrumSetName(name)) break;

    Sc88DrumSet drumSet;
    drumSet.offset = static_cast<std::uint32_t>(offset);
    drumSet.name = std::move(name);
    for (std::size_t entry = 0; entry < kDrumSetEntryCount; ++entry) {
      const auto referenceOffset = offset + kDrumSetReferenceOffset + entry * 3;
      drumSet.entries[entry].rawPresetReference =
        (static_cast<std::uint32_t>(std::to_integer<unsigned char>(controlRom[referenceOffset])) << 16U) |
        (static_cast<std::uint32_t>(std::to_integer<unsigned char>(controlRom[referenceOffset + 1])) << 8U) |
        static_cast<std::uint32_t>(std::to_integer<unsigned char>(controlRom[referenceOffset + 2]));
      for (std::size_t parameter = 0; parameter < kDrumSetParameterArrayCount; ++parameter) {
        const auto parameterOffset =
          offset + kDrumSetParameterOffset + parameter * kDrumSetEntryCount + entry;
        drumSet.entries[entry].rawParameters[parameter] =
          std::to_integer<std::uint8_t>(controlRom[parameterOffset]);
      }
    }
    layout.drumSets.push_back(std::move(drumSet));
  }

  if (!layout.multisampleHeaderMatched ||
      controlRom.size() < kMultisampleTableEndOffset ||
      !isRecordStartName(controlRom, kMultisampleTableOffset + kMultisampleNameOffset))
    return layout;

  std::size_t recordOffset = kMultisampleTableOffset;
  std::uint16_t expectedIndex = 0;
  while (recordOffset + kMultisampleNameOffset + kMultisampleNameBytes <= kMultisampleTableEndOffset) {
    if (readBigEndian16(controlRom, recordOffset) != expectedIndex ||
        !isRecordStartName(controlRom, recordOffset + kMultisampleNameOffset))
      break;

    std::size_t nextOffset = kMultisampleTableEndOffset;
    for (std::size_t candidate = recordOffset + kMultisampleNameOffset + kMultisampleNameBytes;
         candidate + kMultisampleNameOffset + kMultisampleNameBytes <= kMultisampleTableEndOffset;
         ++candidate) {
      if (readBigEndian16(controlRom, candidate) != static_cast<std::uint16_t>(expectedIndex + 1U) ||
          !isRecordStartName(controlRom, candidate + kMultisampleNameOffset))
        continue;
      nextOffset = candidate;
      break;
    }

    Sc88MultisampleRecord record;
    record.index = expectedIndex;
    record.offset = static_cast<std::uint32_t>(recordOffset);
    record.name = readName(controlRom, recordOffset + kMultisampleNameOffset);
    const auto payloadOffset = recordOffset + kMultisampleNameOffset + kMultisampleNameBytes;
    record.rawPayload.assign(controlRom.begin() + static_cast<std::ptrdiff_t>(payloadOffset),
                             controlRom.begin() + static_cast<std::ptrdiff_t>(nextOffset));
    if (record.rawPayload.size() >= 2) {
      std::copy_n(record.rawPayload.begin(), 2, record.rawHeader.begin());
      if (record.rawHeader == kMultisamplePayloadHeader &&
          (record.rawPayload.size() - 2) % kMultisampleZoneBytes == 0) {
        for (std::size_t zoneOffset = 2;
             zoneOffset + kMultisampleZoneBytes <= record.rawPayload.size();
             zoneOffset += kMultisampleZoneBytes) {
          const auto payload = std::span<const std::byte>{record.rawPayload};
          record.zones.push_back({
            std::to_integer<std::uint8_t>(payload[zoneOffset]),
            std::to_integer<std::uint8_t>(payload[zoneOffset + 1]),
            readBigEndian16(payload, zoneOffset + 2),
            readBigEndian16(payload, zoneOffset + 4)});
        }
      }
    }
    layout.multisamples.push_back(std::move(record));

    if (nextOffset == kMultisampleTableEndOffset) break;
    recordOffset = nextOffset;
    ++expectedIndex;
  }

  const auto hasMeasuredZones = std::any_of(
    layout.multisamples.begin(), layout.multisamples.end(), hasValidMultisampleGeometry);
  if (!hasMeasuredZones ||
      controlRom.size() < kSampleDescriptorTableOffset +
        kSampleDescriptorCount * kSampleDescriptorStride) return layout;

  layout.sampleDescriptors.reserve(kSampleDescriptorCount);
  for (std::size_t index = 0; index < kSampleDescriptorCount; ++index) {
    const auto offset = kSampleDescriptorTableOffset + index * kSampleDescriptorStride;
    const auto rawBank = std::to_integer<std::uint8_t>(controlRom[offset]);
    const auto playback = std::to_integer<std::uint8_t>(controlRom[offset + 10]);
    Sc88SampleDescriptor descriptor;
    descriptor.reference = static_cast<std::uint16_t>(
      kSampleDescriptorReferenceBase + index * kSampleDescriptorStride);
    descriptor.offset = static_cast<std::uint32_t>(offset);
    descriptor.rawWaveBank = rawBank;
    descriptor.waveBank = decodeWaveBank(rawBank);
    descriptor.sampleStart = readBigEndian24(controlRom, offset + 1);
    descriptor.initialPitch = readBigEndianSigned16(controlRom, offset + 4);
    descriptor.rootKey = std::to_integer<std::uint8_t>(controlRom[offset + 6]);
    descriptor.loopStart = readBigEndian24(controlRom, offset + 7);
    descriptor.rawPlaybackMode = playback;
    descriptor.playbackMode = decodePlaybackMode(playback);
    descriptor.sampleEnd = readBigEndian24(controlRom, offset + 11);
    descriptor.sustainPitch = readBigEndianSigned16(controlRom, offset + 14);
    descriptor.portamentoOffset = readBigEndian16(controlRom, offset + 16);
    descriptor.rawDescriptorWord18 = readBigEndian16(controlRom, offset + 18);
    if (descriptor.waveBank > 7 || descriptor.sampleStart > descriptor.sampleEnd ||
        descriptor.loopStart > descriptor.sampleEnd ||
        descriptor.playbackMode == Sc88SamplePlaybackMode::unknown) {
      layout.sampleDescriptors.clear();
      return layout;
    }
    layout.sampleDescriptors.push_back(descriptor);
  }

  for (const auto span : kToneTableSpans) {
    if (controlRom.size() < span.end) return layout;
    std::size_t offset = span.begin;
    while (offset < span.end) {
      if (!isToneName(controlRom, offset) || offset + 34 > span.end) {
        layout.tones.clear();
        return layout;
      }
      const auto partialCount = std::to_integer<std::uint8_t>(controlRom[offset + 30]);
      if (partialCount < 1 || partialCount > 2) {
        layout.tones.clear();
        return layout;
      }
      const auto recordSize = 34 + static_cast<std::size_t>(partialCount) * 148;
      if (offset + recordSize > span.end) {
        layout.tones.clear();
        return layout;
      }
      Sc88ToneRecord tone;
      tone.offset = static_cast<std::uint32_t>(offset);
      tone.name = readName(controlRom, offset);
      std::copy_n(controlRom.begin() + static_cast<std::ptrdiff_t>(offset + 12),
                  tone.rawCommon.size(), tone.rawCommon.begin());
      tone.forensics = decodeToneCommonForensics(tone.rawCommon);
      for (std::size_t partial = 0; partial < partialCount; ++partial) {
        const auto partialOffset = offset + 34 + partial * 148;
        Sc88TonePartial recipe;
        recipe.multisampleReference = readBigEndian16(controlRom, partialOffset);
        std::copy_n(controlRom.begin() + static_cast<std::ptrdiff_t>(partialOffset),
                    recipe.rawParameters.size(), recipe.rawParameters.begin());
        recipe.forensics = decodeTonePartialForensics(recipe.rawParameters);
        tone.partials.push_back(recipe);
      }
      layout.tones.push_back(std::move(tone));
      offset += recordSize;
    }
  }

  std::unordered_set<std::uint32_t> toneOffsets;
  toneOffsets.reserve(layout.tones.size());
  for (const auto& tone : layout.tones) toneOffsets.insert(tone.offset);
  if (controlRom.size() < kToneMapOffset + kSc88VariationBanks.size() * kToneMapBankStride)
    return layout;
  for (std::size_t row = 0; row < kSc88VariationBanks.size(); ++row) {
    Sc88ToneMapBank bank;
    bank.bankMsb = kSc88VariationBanks[row];
    for (std::size_t program = 0; program < bank.toneOffsets.size(); ++program) {
      const auto offset = kToneMapOffset + row * kToneMapBankStride + program * 3;
      bank.toneOffsets[program] = readBigEndian24(controlRom, offset);
      if (bank.toneOffsets[program] != kMissingTone &&
          !toneOffsets.contains(bank.toneOffsets[program])) {
        layout.toneMapBanks.clear();
        return layout;
      }
    }
    layout.toneMapBanks.push_back(bank);
  }
  return layout;
}

const Sc88ToneRecord* Sc88ControlRomLayout::resolveTone(
    const std::uint8_t bankMsb, const std::uint8_t program) const noexcept {
  const auto bank = std::find_if(toneMapBanks.begin(), toneMapBanks.end(),
    [bankMsb](const Sc88ToneMapBank& candidate) { return candidate.bankMsb == bankMsb; });
  if (bank == toneMapBanks.end()) return nullptr;
  const auto offset = bank->toneOffsets[program];
  if (offset == kMissingTone) return nullptr;
  const auto tone = std::find_if(tones.begin(), tones.end(),
    [offset](const Sc88ToneRecord& candidate) { return candidate.offset == offset; });
  return tone == tones.end() ? nullptr : &*tone;
}

} // namespace gehenna::adel::backends
