#include "gehenna/adel/backends/sccore_reference.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <unordered_map>

namespace gehenna::adel::backends {
namespace {

constexpr std::size_t imageBytes = 27'347'456U;
constexpr std::size_t waveBankA = 0x92700U;
constexpr std::size_t waveBankB = 0x1092730U;
constexpr std::size_t lut1Offset = 0x19f1e30U;
constexpr std::size_t lut2Offset = 0x19f18b0U;
constexpr std::size_t lut3Offset = 0x19f22b0U;
constexpr std::size_t toneOffset = 0x18f1810U;
constexpr std::size_t toneStride = 0x100U;
constexpr std::size_t toneCount = 2363U;
constexpr std::size_t multisampleOffset = 0x18c9570U;
constexpr std::size_t multisampleStride = 0x8cU;
constexpr std::size_t multisampleCount = 2048U;
constexpr std::size_t descriptorOffset = 0x1896b40U;
constexpr std::size_t descriptorStride = 0x16U;
constexpr std::size_t descriptorCount = 4259U;
constexpr std::size_t layeredOffset = 0x1896690U;
constexpr std::size_t layeredStride = 0x18U;
constexpr std::size_t layeredCount = 50U;
constexpr std::size_t drumToneOffset = 0x19ffc30U;
constexpr std::size_t drumToneStride = 0x1e8U;
constexpr std::size_t drumToneHeaderBytes = 0x30U;
constexpr float predictorScale = 1.0F / 134217728.0F;

[[nodiscard]] std::uint16_t readU16(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept {
  return static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset])) |
      static_cast<std::uint16_t>(
          std::to_integer<std::uint8_t>(bytes[offset + 1U]) << 8U);
}

[[nodiscard]] std::int16_t readI16(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept {
  return static_cast<std::int16_t>(readU16(bytes, offset));
}

[[nodiscard]] std::uint8_t byteAt(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept {
  return std::to_integer<std::uint8_t>(bytes[offset]);
}

[[nodiscard]] std::int32_t wrappingAdd(
    const std::int32_t left, const std::int32_t right) noexcept {
  return std::bit_cast<std::int32_t>(
      static_cast<std::uint32_t>(left) + static_cast<std::uint32_t>(right));
}

[[nodiscard]] std::int32_t shiftedDelta(
    const std::uint8_t raw, const unsigned exponent) noexcept {
  const auto signedDelta = static_cast<std::int32_t>(static_cast<std::int8_t>(raw));
  return std::bit_cast<std::int32_t>(
      static_cast<std::uint32_t>(signedDelta) << exponent);
}

[[nodiscard]] std::uint32_t position20(
    const std::span<const std::byte> image, const std::size_t offset) noexcept {
  return (static_cast<std::uint32_t>(byteAt(image, offset) & 0x0fU) << 16U) |
      (static_cast<std::uint32_t>(byteAt(image, offset + 1U)) << 8U) |
      byteAt(image, offset + 2U);
}

struct ReferenceDescriptor {
  std::uint8_t region{};
  std::uint32_t dataStart{};
  std::uint32_t loopPoint{};
  std::uint32_t dataEnd{};
  std::uint16_t fineTune{};
  std::uint16_t secondFineTune{};
  std::uint8_t rootKey{};
  std::uint8_t flags{};
};

[[nodiscard]] ReferenceDescriptor descriptorAt(
    const std::span<const std::byte> image, const std::uint16_t index) noexcept {
  const auto offset = descriptorOffset + static_cast<std::size_t>(index) * descriptorStride;
  return {
      static_cast<std::uint8_t>(byteAt(image, offset) & 0x7fU),
      position20(image, offset + 1U),
      position20(image, offset + 7U),
      position20(image, offset + 0x0bU),
      readU16(image, offset + 4U),
      readU16(image, offset + 0x0eU),
      byteAt(image, offset + 6U),
      byteAt(image, offset + 0x0aU),
  };
}

[[nodiscard]] std::optional<Sc88PreparedDryWave> prepareWave(
    const std::span<const std::byte> image,
    const ReferenceDescriptor& descriptor) {
  const auto bank = (descriptor.region >> 4U) & 1U;
  const auto region = static_cast<unsigned>(descriptor.region) - bank * 16U;
  if ((bank == 0U && region >= 16U) || (bank == 1U && region >= 8U) ||
      descriptor.dataEnd <= descriptor.dataStart ||
      descriptor.dataEnd - descriptor.dataStart > 2'000'000U)
    return std::nullopt;

  const auto regionBase = (bank == 0U ? waveBankA : waveBankB) +
      static_cast<std::size_t>(region) * 0x100000U;
  const auto sampleCount = descriptor.dataEnd - descriptor.dataStart;
  const auto pointCount = static_cast<std::size_t>(sampleCount) + 1U;
  const auto phase = descriptor.dataStart & 0x1fU;
  const auto deltaOffset = regionBase + descriptor.dataStart;
  const auto scaleOffset = regionBase + (descriptor.dataStart >> 5U);
  const auto scaleBytes = ((phase + pointCount) >> 5U) + 4U;
  if (deltaOffset + pointCount > image.size() ||
      scaleOffset + scaleBytes > image.size())
    return std::nullopt;

  const auto scaleAt = [&](const std::size_t position) {
    const auto packed = byteAt(image, scaleOffset + (position >> 5U));
    return static_cast<unsigned>(((position >> 4U) & 1U) == 0U
        ? packed & 0x0fU : packed >> 4U);
  };

  std::int32_t predictor = 0;
  const auto preamble = descriptor.dataStart & ~0x1fU;
  for (std::size_t index = 0U; index < phase; ++index) {
    const auto step = shiftedDelta(
        byteAt(image, regionBase + preamble + index), scaleAt(index) + 10U);
    predictor = wrappingAdd(predictor, step);
  }

  Sc88PreparedDryWave wave;
  wave.deltas.resize(pointCount);
  wave.points.resize(pointCount);
  for (std::size_t index = 0U; index < pointCount; ++index) {
    const auto step = shiftedDelta(
        byteAt(image, deltaOffset + index), scaleAt(phase + index) + 10U);
    predictor = wrappingAdd(predictor, step);
    wave.deltas[index] = step;
    wave.points[index] = static_cast<float>(
        static_cast<double>(predictor) * static_cast<double>(predictorScale));
  }

  wave.error = Sc88WaveDecodeError::none;
  wave.predictorScale = predictorScale;
  wave.rootKey = descriptor.rootKey;
  wave.loopStartPoint = descriptor.loopPoint >= descriptor.dataStart
      ? static_cast<std::size_t>(descriptor.loopPoint - descriptor.dataStart)
      : 0U;
  if ((descriptor.flags & 0x04U) != 0U) {
    wave.playbackMode = Sc88SamplePlaybackMode::reverseOneShot;
  } else if ((descriptor.flags & 0x01U) != 0U) {
    wave.playbackMode = Sc88SamplePlaybackMode::pingPongLoop;
  } else if (sampleCount > wave.loopStartPoint) {
    wave.playbackMode = Sc88SamplePlaybackMode::forwardLoop;
  } else {
    wave.playbackMode = Sc88SamplePlaybackMode::oneShot;
  }
  if (wave.playbackMode == Sc88SamplePlaybackMode::forwardLoop ||
      wave.playbackMode == Sc88SamplePlaybackMode::pingPongLoop) {
    if (wave.loopStartPoint >= wave.deltas.size()) return std::nullopt;
    wave.loopDeltaSum = std::accumulate(
        wave.deltas.begin() + static_cast<std::ptrdiff_t>(wave.loopStartPoint),
        wave.deltas.end(), std::int64_t{});
  }
  return wave;
}

[[nodiscard]] std::optional<std::uint16_t> rawToneReference(
    const std::span<const std::byte> image, const std::uint8_t map,
    const std::uint8_t bank, const std::uint8_t program) noexcept {
  const auto first = byteAt(image, lut1Offset + map);
  if (first == 0xffU) return std::nullopt;
  const auto second = byteAt(
      image, lut2Offset + static_cast<std::size_t>(first) * 128U + bank);
  if (second == 0xffU) return std::nullopt;
  return readU16(image, lut3Offset +
      (static_cast<std::size_t>(second) * 128U + program) * 2U);
}

[[nodiscard]] std::optional<std::uint16_t> toneReference(
    const std::span<const std::byte> image, const std::uint8_t map,
    const std::uint8_t bank, const std::uint8_t program) noexcept {
  auto raw = rawToneReference(image, map, bank, program);
  if (!raw || *raw == 0xffffU || *raw >= 0x8000U) return std::nullopt;
  if (*raw < 0x6000U)
    return *raw < toneCount ? raw : std::nullopt;

  const auto layer = static_cast<std::size_t>(*raw - 0x6000U);
  if (layer >= layeredCount) return std::nullopt;
  const auto offset = layeredOffset + layer * layeredStride;
  const auto primaryMap = byteAt(image, offset + 0x10U);
  const auto primaryBank = byteAt(image, offset + 0x11U);
  const auto primaryProgram = byteAt(image, offset + 0x12U);
  const auto indirect = rawToneReference(
      image, primaryMap, primaryBank, primaryProgram);
  if (!indirect || *indirect == 0xffffU) return std::nullopt;
  const auto tone = static_cast<std::uint16_t>(*indirect & 0x7fffU);
  return tone < toneCount ? std::optional{tone} : std::nullopt;
}

[[nodiscard]] int zoneFor(
    const std::span<const std::byte> image, const std::size_t record,
    const int key) noexcept {
  for (int zone = 0; zone < 32; ++zone) {
    const auto bound = byteAt(image, record + 0x0cU + zone);
    if (key <= bound || bound >= 0x7fU) return zone;
  }
  return 31;
}

[[nodiscard]] std::optional<std::uint16_t> waveFor(
    const std::span<const std::byte> image, const std::uint16_t multisample,
    const int key) noexcept {
  if (multisample >= multisampleCount) return std::nullopt;
  const auto record = multisampleOffset +
      static_cast<std::size_t>(multisample) * multisampleStride;
  const auto zone = zoneFor(image, record, key);
  auto wave = readI16(image, record + 0x2cU + static_cast<std::size_t>(zone) * 2U);
  if (wave < 0 && zone == 0) return std::nullopt;
  if (wave < 0)
    wave = readI16(image, record + 0x2eU + static_cast<std::size_t>(zone) * 2U);
  if (wave < 0) wave = readI16(image, record + 0x6aU);
  return wave >= 0 && wave < static_cast<int>(descriptorCount)
      ? std::optional{static_cast<std::uint16_t>(wave)} : std::nullopt;
}

[[nodiscard]] std::uint8_t zoneLevelFor(
    const std::span<const std::byte> image, const std::uint16_t multisample,
    const int midiKey, const int keyCenter) noexcept {
  if (multisample >= multisampleCount) return 127U;
  const auto record = multisampleOffset +
      static_cast<std::size_t>(multisample) * multisampleStride;
  const auto key = std::clamp(midiKey + (0x40 - keyCenter), 0, 0x7f);
  if (byteAt(image, record + 0x2bU) < key)
    return byteAt(image, record + 0x8bU);
  const auto zone = zoneFor(image, record, key);
  const auto direct = readI16(
      image, record + 0x2cU + static_cast<std::size_t>(zone) * 2U);
  if (direct < 0) {
    if (zone == 0)
      return byteAt(image, record + 0x6dU);
    return byteAt(image, record + 0x0cU + zone) == 0x7fU
        ? byteAt(image, record + 0x6bU + zone) : 127U;
  }
  return byteAt(image, record + 0x6cU + zone);
}

struct KeyFollow {
  int key{};
  int weight{};
};

[[nodiscard]] KeyFollow keyFollowFor(
    const std::array<std::uint8_t, 0x6e>& raw, const int note) noexcept {
  constexpr std::array scales{
      0, 3276, 6553, 9830, 13107, 16383, 19660, 22937, 26214, 29491, 32767};
  constexpr int pivot = 60;
  const auto transpose = static_cast<int>(raw[0x10]) - 0x40;
  const auto amount = static_cast<int>(raw[0x13]) - 0x40;
  if (amount == 10) return {note + transpose, 0};
  if (amount == 0) return {pivot + transpose, 0};
  const auto magnitude = std::abs(amount);
  const auto inverted = amount < 0;
  const auto distance = note - pivot;
  const auto product = scales[static_cast<std::size_t>(
      std::min(magnitude, 10))] * (std::abs(distance) * 2);
  const auto high = product >> 16;
  const auto low = product & 0xffff;
  const auto ascending = (distance >= 0) != inverted;
  int weight{};
  int step{};
  if (low < 65000) {
    const auto scaled = (low * 999) / 65000;
    weight = ascending ? scaled : 1000 - scaled;
    step = ascending ? high : ~high;
  } else {
    step = ascending ? high + 1 : ~high;
  }
  return {pivot + step + transpose, weight};
}

[[nodiscard]] int basePitch(
    const std::span<const std::byte> image,
    const std::array<std::uint8_t, 0x6e>& raw,
    const std::uint8_t pitchCurveRow, const int note) noexcept {
  const auto follow = keyFollowFor(raw, note);
  const auto key = std::clamp(follow.key, 0, 127);
  const auto curve = pitchCurveRow > 0U && pitchCurveRow < 4U
      ? readI16(image, 0x1a00b20U +
          (static_cast<std::size_t>(pitchCurveRow) * 128U + key) * 2U)
      : 0;
  return key * 1000 + follow.weight + curve +
      (static_cast<int>(raw[0x11]) - 0x40) * 10;
}

[[nodiscard]] int partialLevel(
    const Sc88DryAlphaPartial& partial, const std::uint8_t velocity,
    const SccoreReferenceTables& tables) noexcept {
  const auto& raw = partial.sccoreParameters;
  const auto low = static_cast<int>(raw[0x4f]);
  const auto high = static_cast<int>(raw[0x51]);
  const auto windowLow = std::min(low, high);
  const auto windowHigh = std::max(low, high);
  if (velocity < windowLow || velocity > windowHigh) return 0;
  int position{};
  if (windowHigh == windowLow) {
    position = 0x7f;
  } else {
    const auto offset = static_cast<int>(velocity) - windowLow;
    const auto widened = ((offset * 0x100) | (offset >> 8)) & 0xffff;
    const auto scaled = widened / (windowHigh - windowLow);
    position = scaled > 0xff ? 0x7f : scaled >> 1;
  }
  const auto span = static_cast<std::int8_t>(raw[0x52] - raw[0x50]);
  const auto index = low <= high ? position : (windowLow - position) & 0xff;
  const auto curveRow = static_cast<std::size_t>(raw[0x4e] & 0x0fU) * 128U;
  const auto curve = static_cast<int>(tables.velocityCrossfade[
      curveRow + static_cast<std::size_t>(index)]);
  const auto delta = static_cast<std::int8_t>(
      (((curve * std::abs(static_cast<int>(span))) + 0x7f) * 2) >> 8);
  const auto level = static_cast<std::int8_t>(
      raw[0x50] + (span >= 0 ? delta : -delta));
  return level == 0 ? 1 : std::clamp(static_cast<int>(level), 1, 127);
}

[[nodiscard]] double amplitudeOf(
    const SccoreReferenceTables& tables, const int rawLevel) noexcept {
  const auto level = std::clamp(rawLevel, 0, 0xffff);
  const auto product = static_cast<std::uint64_t>(
      tables.amplitudeHigh[static_cast<std::size_t>(level >> 8)]) *
      tables.amplitudeLow[static_cast<std::size_t>(level & 0xff)];
  return static_cast<double>(product >> 16U) / 65535.0;
}

} // namespace

SccoreReferencePreparation prepareSccoreReference(
    const std::span<const std::byte> image, const std::size_t firstWaveIndex) {
  SccoreReferencePreparation result;
  if (image.size() != imageBytes ||
      firstWaveIndex + descriptorCount > sc88DryAlphaMissingWave) {
    result.error = "The exact SCCore v1.1.6 image is required";
    return result;
  }

  for (std::size_t index = 0U; index < result.tables.levelCurve.size(); ++index)
    result.tables.levelCurve[index] = readU16(image, 0x19a1a00U + index * 2U);
  for (std::size_t index = 0U; index < 256U; ++index) {
    result.tables.amplitudeHigh[index] = readU16(image, 0x19a1ba0U + index * 2U);
    result.tables.amplitudeLow[index] = readU16(image, 0x19a1da0U + index * 2U);
  }
  for (std::size_t index = 0U; index < result.tables.rateCurve.size(); ++index)
    result.tables.rateCurve[index] = readU16(image, 0x19a1900U + index * 2U);
  for (std::size_t index = 0U; index < result.tables.velocityCrossfade.size(); ++index)
    result.tables.velocityCrossfade[index] = byteAt(image, 0x1a00020U + index);

  std::unordered_map<std::uint16_t, std::uint16_t> waveIndices;
  waveIndices.reserve(descriptorCount);
  for (const auto map : {std::uint8_t{3U}, std::uint8_t{4U}}) {
    for (std::uint16_t bank = 0U; bank < 128U; ++bank) {
      // 0x40 and 0x41 are compatibility redirects, not native variation
      // banks. The GS state can still reach their SC-88/SC-55 targets through
      // the corresponding older profile; do not duplicate them in these maps.
      if (bank == 0x40U || bank == 0x41U) continue;
      for (std::uint16_t program = 0U; program < 128U; ++program) {
        const auto rawReference = rawToneReference(
            image, map, static_cast<std::uint8_t>(bank),
            static_cast<std::uint8_t>(program));
        const auto drumTone = rawReference && *rawReference >= 0x4000U &&
            *rawReference < 0x6000U;
        std::size_t toneRecord{};
        std::size_t headerBytes{};
        std::size_t slotCount{};
        if (drumTone) {
          const auto index = static_cast<std::size_t>(*rawReference - 0x4000U);
          toneRecord = drumToneOffset + index * drumToneStride;
          headerBytes = drumToneHeaderBytes;
          slotCount = 4U;
          if (toneRecord + drumToneStride > image.size()) continue;
        } else {
          const auto tone = toneReference(
              image, map, static_cast<std::uint8_t>(bank),
              static_cast<std::uint8_t>(program));
          if (!tone) continue;
          toneRecord = toneOffset + static_cast<std::size_t>(*tone) * toneStride;
          headerBytes = 0x24U;
          slotCount = 2U;
        }
        Sc88DryAlphaPatch patch;
        patch.toneMap = map == 3U ? GsToneMap::sc88Pro : GsToneMap::sc8820;
        patch.bankMsb = static_cast<std::uint8_t>(bank);
        patch.program = static_cast<std::uint8_t>(program);
        std::size_t preparedNotes{};
        for (std::size_t slot = 0U; slot < slotCount; ++slot) {
          const auto partialRecord = toneRecord + headerBytes + slot * 0x6eU;
          const auto multisample = readU16(image, partialRecord + 2U);
          if (multisample == 0xffffU || patch.partialCount >= patch.partials.size())
            continue;
          auto& partial = patch.partials[patch.partialCount++];
          partial.source = Sc88DryAlphaSource::sccoreReference;
          partial.sccoreToneLevel = byteAt(image, toneRecord + 0x0cU);
          for (std::size_t index = 0U; index < partial.sccoreParameters.size(); ++index)
            partial.sccoreParameters[index] = byteAt(image, partialRecord + index);
          partial.forensics.pan = static_cast<std::int8_t>(
              static_cast<int>(partial.sccoreParameters[0x0f]) - 0x40);
          partial.forensics.rawPitchKeyFollow = static_cast<std::int16_t>(
              std::clamp((static_cast<int>(partial.sccoreParameters[0x13]) - 0x40) *
                             16384 / 10,
                         -32768, 32767));
          partial.forensics.rawTvfBaseCutoff = partial.sccoreParameters[0x2f];
          partial.forensics.rawTvfResonance = partial.sccoreParameters[0x30];
          partial.forensics.rawTvfType = partial.sccoreParameters[0x31];

          for (std::uint16_t note = 0U; note < 128U; ++note) {
            const auto key = std::clamp(
                static_cast<int>(note) +
                    (static_cast<int>(partial.sccoreParameters[0x10]) - 0x40) +
                    (0x40 - static_cast<int>(partial.sccoreParameters[0x04])),
                0, 127);
            const auto waveNumber = waveFor(image, multisample, key);
            if (!waveNumber) continue;
            auto [wave, inserted] = waveIndices.try_emplace(
                *waveNumber, static_cast<std::uint16_t>(
                    firstWaveIndex + result.waves.size()));
            if (inserted) {
              auto prepared = prepareWave(image, descriptorAt(image, *waveNumber));
              if (!prepared) {
                waveIndices.erase(wave);
                continue;
              }
              result.waves.push_back(std::move(*prepared));
            }
            const auto descriptor = descriptorAt(image, *waveNumber);
            auto& binding = partial.notes[note];
            binding.waveIndex = wave->second;
            binding.zoneLevel = zoneLevelFor(
                image, multisample, note, partial.sccoreParameters[0x04]);
            const auto base = basePitch(
                image, partial.sccoreParameters, byteAt(image, toneRecord + 0x17U), note);
            const auto nativeAttack = static_cast<int>(descriptor.rootKey) * 1000 +
                1024 - static_cast<int>(descriptor.fineTune);
            const auto nativeSustain = nativeAttack -
                (static_cast<int>(descriptor.secondFineTune) - 1024);
            binding.directInitialPitchRatio = std::exp2(
                static_cast<double>(base - nativeAttack) / 12000.0);
            binding.directSustainPitchRatio = std::exp2(
                static_cast<double>(base - nativeSustain) / 12000.0);
            binding.pitch.midiNote = static_cast<std::uint8_t>(note);
            binding.pitch.partialKeyFollowQ14 =
                partial.forensics.rawPitchKeyFollow;
            ++preparedNotes;
          }
        }
        if (preparedNotes == 0U) continue;
        result.patches.push_back(std::move(patch));
        if (map == 3U) ++result.sc88ProPatchCount;
        else ++result.sc8820PatchCount;
      }
    }
  }
  if (result.sc88ProPatchCount == 0U || result.sc8820PatchCount == 0U)
    result.error = "SCCore did not yield the SC-88Pro and SC-8820 melodic maps";
  return result;
}

Sc88DryTvaParameters sccoreReferenceTvaParameters(
    const Sc88DryAlphaPartial& partial,
    const Sc88DryAlphaNoteBinding& binding,
    const SccoreReferenceTables& tables,
    const std::uint8_t /*midiNote*/,
    const std::uint8_t midiVelocity) noexcept {
  Sc88DryTvaParameters result;
  const auto& raw = partial.sccoreParameters;
  const auto levelByte = partialLevel(partial, midiVelocity, tables);
  if (levelByte <= 0) {
    result.levelGain = 0.0F;
    result.stageLevels.fill(0.0F);
    return result;
  }
  auto base = 0xffff - static_cast<int>(tables.levelCurve[raw[0x53]]);
  for (const auto attenuation : {
           tables.levelCurve[static_cast<std::size_t>(levelByte)],
           tables.levelCurve[binding.zoneLevel],
           tables.levelCurve[partial.sccoreToneLevel]})
    base = std::max(1, base - static_cast<int>(attenuation));

  result.levelGain = 1.0F;
  for (std::size_t index = 0U; index < result.stageLevels.size(); ++index) {
    const auto level = base - static_cast<int>(tables.levelCurve[raw[0x5aU + index]]);
    result.stageLevels[index] = level <= 0 ? 0.0F : static_cast<float>(
        std::min(2.0, 2.0 * amplitudeOf(tables, level)));
  }
  for (std::size_t index = 0U; index < 4U; ++index) {
    result.stageSeconds[index] = static_cast<double>(
        tables.rateCurve[raw[0x5eU + index] & 0x7fU]) / 1000.0;
    result.stageExponential[index] = (raw[0x5eU + index] & 0x80U) == 0U;
  }
  result.stageSeconds[4] = std::max(
      0.004, static_cast<double>(tables.rateCurve[raw[0x62] & 0x7fU]) / 1000.0);
  result.stageExponential[4] = (raw[0x62] & 0x80U) == 0U;
  return result;
}

} // namespace gehenna::adel::backends
