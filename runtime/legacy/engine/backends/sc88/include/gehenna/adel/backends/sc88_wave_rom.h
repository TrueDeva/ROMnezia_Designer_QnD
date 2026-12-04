#pragma once

#include "gehenna/adel/backends/sc88_control_rom.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace gehenna::adel::backends {

enum class Sc88WaveDecodeError : std::uint8_t {
  none,
  unexpectedWaveRomSize,
  invalidWaveBank,
  invalidSampleGeometry,
  pcmAccumulatorOverflow,
};

/**
 * Evidence-backed delta stream extracted from one SC-88 sample descriptor.
 *
 * These are signed DPCM increments, not final PCM samples. The custom chip's
 * reference-register initialization, interpolation, and output scale remain
 * separate conformance questions and are deliberately absent from this type.
 */
struct Sc88DpcmDeltaStream {
  Sc88WaveDecodeError error{Sc88WaveDecodeError::none};
  std::vector<std::int32_t> deltas;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return error == Sc88WaveDecodeError::none;
  }
};

/** Decode the descriptor's inclusive [sampleStart, sampleEnd] byte range. */
[[nodiscard]] Sc88DpcmDeltaStream decodeSc88DpcmDeltas(
    std::span<const std::byte> canonicalWaveRom,
    const Sc88SampleDescriptor& descriptor);

/**
 * Zero-reference PCM points used by the measured SCCore decoder path.
 *
 * The private reference initializes its signed accumulator to zero, adds each
 * decoded delta, and normalizes by 2^17 before interpolation. This is the dry
 * encoded-point stream, not final audio and not a hardware-identity claim.
 */
struct Sc88PcmPointStream {
  Sc88WaveDecodeError error{Sc88WaveDecodeError::none};
  std::vector<float> points;
  std::int32_t finalReference{};

  [[nodiscard]] constexpr bool valid() const noexcept {
    return error == Sc88WaveDecodeError::none;
  }
};

/** Integrate an already-decoded DPCM stream from the SCCore zero reference. */
[[nodiscard]] Sc88PcmPointStream integrateSc88DpcmPoints(
    std::span<const std::int32_t> deltas);

[[nodiscard]] Sc88PcmPointStream decodeSc88PcmPoints(
    std::span<const std::byte> canonicalWaveRom,
    const Sc88SampleDescriptor& descriptor);

} // namespace gehenna::adel::backends
