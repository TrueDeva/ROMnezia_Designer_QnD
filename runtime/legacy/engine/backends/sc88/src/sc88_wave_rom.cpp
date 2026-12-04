#include "gehenna/adel/backends/sc88_wave_rom.h"

#include <cstddef>
#include <cstdint>
#include <limits>

namespace gehenna::adel::backends {
namespace {

constexpr std::size_t kWaveBankBytes = 1024U * 1024U;
constexpr std::size_t kWaveBankCount = 8U;
constexpr std::size_t kCanonicalWaveRomBytes = kWaveBankBytes * kWaveBankCount;

} // namespace

Sc88DpcmDeltaStream decodeSc88DpcmDeltas(
    const std::span<const std::byte> canonicalWaveRom,
    const Sc88SampleDescriptor& descriptor) {
  Sc88DpcmDeltaStream result;
  if (canonicalWaveRom.size() != kCanonicalWaveRomBytes) {
    result.error = Sc88WaveDecodeError::unexpectedWaveRomSize;
    return result;
  }
  if (descriptor.waveBank >= kWaveBankCount) {
    result.error = Sc88WaveDecodeError::invalidWaveBank;
    return result;
  }
  if (descriptor.sampleStart > descriptor.sampleEnd ||
      descriptor.sampleEnd >= kWaveBankBytes) {
    result.error = Sc88WaveDecodeError::invalidSampleGeometry;
    return result;
  }

  const auto bankBase = static_cast<std::size_t>(descriptor.waveBank) * kWaveBankBytes;
  result.deltas.reserve(descriptor.samplePointCount());
  for (auto address = descriptor.sampleStart; address <= descriptor.sampleEnd; ++address) {
    const auto exponentByte = std::to_integer<std::uint8_t>(
      canonicalWaveRom[bankBase + (address >> 5U)]);
    const auto exponent = static_cast<std::uint8_t>(
      (address & 0x10U) == 0U ? exponentByte & 0x0fU : exponentByte >> 4U);
    const auto raw = std::to_integer<std::uint8_t>(canonicalWaveRom[bankBase + address]);
    const auto signedByte = raw < 0x80U
      ? static_cast<std::int32_t>(raw)
      : static_cast<std::int32_t>(raw) - 256;
    result.deltas.push_back(signedByte * (1 << exponent));
  }
  return result;
}

Sc88PcmPointStream integrateSc88DpcmPoints(
    const std::span<const std::int32_t> deltas) {
  Sc88PcmPointStream result;
  constexpr float kReferenceScale = 1.0F / 131072.0F;
  std::int64_t reference = 0;
  result.points.reserve(deltas.size());
  for (const auto delta : deltas) {
    reference += delta;
    if (reference < std::numeric_limits<std::int32_t>::min() ||
        reference > std::numeric_limits<std::int32_t>::max()) {
      result.error = Sc88WaveDecodeError::pcmAccumulatorOverflow;
      result.points.clear();
      return result;
    }
    result.points.push_back(static_cast<float>(reference) * kReferenceScale);
  }
  result.finalReference = static_cast<std::int32_t>(reference);
  return result;
}

Sc88PcmPointStream decodeSc88PcmPoints(
    const std::span<const std::byte> canonicalWaveRom,
    const Sc88SampleDescriptor& descriptor) {
  const auto deltas = decodeSc88DpcmDeltas(canonicalWaveRom, descriptor);
  if (!deltas.valid()) {
    Sc88PcmPointStream result;
    result.error = deltas.error;
    return result;
  }
  return integrateSc88DpcmPoints(deltas.deltas);
}

} // namespace gehenna::adel::backends
