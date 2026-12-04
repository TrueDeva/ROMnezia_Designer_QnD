#include "gehenna/adel/backends/sc88_dry_voice.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <utility>

namespace gehenna::adel::backends {
namespace {

constexpr std::size_t kExactSccoreImageBytes = 27'347'456U;
constexpr std::size_t kInterpolationTableOffset = 0x1a0de10U;

[[nodiscard]] float readLittleEndianFloat(
    const std::span<const std::byte> bytes, const std::size_t offset) noexcept {
  const auto bits = std::to_integer<std::uint32_t>(bytes[offset]) |
      (std::to_integer<std::uint32_t>(bytes[offset + 1U]) << 8U) |
      (std::to_integer<std::uint32_t>(bytes[offset + 2U]) << 16U) |
      (std::to_integer<std::uint32_t>(bytes[offset + 3U]) << 24U);
  return std::bit_cast<float>(bits);
}

} // namespace

Sc88DryInterpolationKernel decodeSc88DryInterpolationKernel(
    const std::span<const std::byte> exactSccoreImage) noexcept {
  Sc88DryInterpolationKernel result;
  if (exactSccoreImage.size() != kExactSccoreImageBytes)
    return result;

  for (std::size_t phase = 0U;
       phase < sc88DryInterpolationPhaseCount; ++phase) {
    auto sum = 0.0F;
    for (std::size_t tap = 0U; tap < sc88DryInterpolationTapCount; ++tap) {
      const auto offset = kInterpolationTableOffset +
          (phase * sc88DryInterpolationTapCount + tap) * sizeof(float);
      const auto coefficient = readLittleEndianFloat(exactSccoreImage, offset);
      if (!std::isfinite(coefficient)) {
        result.error = Sc88DryInterpolationKernelError::malformedCoefficientTable;
        return result;
      }
      result.phases[phase][tap] = coefficient;
      sum += coefficient;
    }
    if (std::abs(sum - 1.0F) > 1.0e-4F) {
      result.error = Sc88DryInterpolationKernelError::malformedCoefficientTable;
      return result;
    }
  }
  result.error = Sc88DryInterpolationKernelError::none;
  return result;
}

double provisionalSc88RootPhaseIncrement(const double outputSampleRate) noexcept {
  constexpr double kProvisionalPcmPointRate = 32000.0;
  if (!std::isfinite(outputSampleRate) || outputSampleRate <= 0.0) return 0.0;
  return kProvisionalPcmPointRate / outputSampleRate;
}

Sc88PreparedDryWave prepareSc88DryWave(
    const std::span<const std::byte> canonicalWaveRom,
    const Sc88SampleDescriptor& descriptor) {
  Sc88PreparedDryWave result;
  auto deltas = decodeSc88DpcmDeltas(canonicalWaveRom, descriptor);
  result.error = deltas.error;
  if (!deltas.valid()) return result;
  auto pcm = integrateSc88DpcmPoints(deltas.deltas);
  result.error = pcm.error;
  if (!pcm.valid()) return result;

  if ((descriptor.playbackMode == Sc88SamplePlaybackMode::forwardLoop ||
       descriptor.playbackMode == Sc88SamplePlaybackMode::pingPongLoop) &&
      (descriptor.loopStart < descriptor.sampleStart ||
       descriptor.loopStart > descriptor.sampleEnd)) {
    result.error = Sc88WaveDecodeError::invalidSampleGeometry;
    return result;
  }

  result.loopStartPoint = descriptor.loopStart >= descriptor.sampleStart
    ? static_cast<std::size_t>(descriptor.loopStart - descriptor.sampleStart)
    : 0U;
  if (descriptor.playbackMode == Sc88SamplePlaybackMode::forwardLoop ||
      descriptor.playbackMode == Sc88SamplePlaybackMode::pingPongLoop) {
    result.loopDeltaSum = std::accumulate(
        deltas.deltas.begin() + static_cast<std::ptrdiff_t>(result.loopStartPoint),
        deltas.deltas.end(), std::int64_t{});
  }
  result.deltas = std::move(deltas.deltas);
  result.points = std::move(pcm.points);
  result.rootKey = descriptor.rootKey;
  result.playbackMode = descriptor.playbackMode;
  return result;
}

bool Sc88DryVoice::start(const Sc88PreparedDryWave& wave,
                         const std::uint8_t velocity,
                         const double initialPhaseIncrement,
                         const double sustainPhaseIncrement,
                         const Sc88DryInterpolation interpolation,
                         const Sc88DryInterpolationKernel* kernel) noexcept {
  stop();
  if (!wave.valid() || wave.playbackMode == Sc88SamplePlaybackMode::unknown ||
      velocity == 0U || !std::isfinite(initialPhaseIncrement) ||
      !std::isfinite(sustainPhaseIncrement) ||
      initialPhaseIncrement <= 0.0 || sustainPhaseIncrement <= 0.0) {
    return false;
  }
  if (interpolation == Sc88DryInterpolation::sccoreFourTapFir &&
      (kernel == nullptr || !kernel->valid()))
    return false;

  wave_ = &wave;
  initialPhaseIncrement_ = initialPhaseIncrement;
  sustainPhaseIncrement_ = sustainPhaseIncrement;
  interpolation_ = interpolation;
  gain_ = static_cast<float>(velocity) / 127.0F;
  direction_ = wave.playbackMode == Sc88SamplePlaybackMode::reverseOneShot ? -1 : 1;
  phase_ = direction_ < 0 ? static_cast<double>(wave.points.size() - 1U) : 0.0;
  enteredLoop_ = false;
  sustainPitchActive_ = false;
  interpolationKernel_ = kernel;
  active_ = true;
  return true;
}

void Sc88DryVoice::setDynamicPitchRatio(const double ratio) noexcept {
  if (std::isfinite(ratio) && ratio > 0.0) dynamicPitchRatio_ = ratio;
}

double Sc88DryVoice::diagnosticPhaseIncrement() const noexcept {
  const auto base = sustainPitchActive_
    ? sustainPhaseIncrement_
    : initialPhaseIncrement_;
  return base * dynamicPitchRatio_;
}

void Sc88DryVoice::stop() noexcept {
  wave_ = nullptr;
  phase_ = 0.0;
  initialPhaseIncrement_ = 0.0;
  sustainPhaseIncrement_ = 0.0;
  dynamicPitchRatio_ = 1.0;
  gain_ = 0.0F;
  direction_ = 1;
  enteredLoop_ = false;
  sustainPitchActive_ = false;
  interpolationKernel_ = nullptr;
  active_ = false;
}

float Sc88DryVoice::sampleAtCurrentPhase() const noexcept {
  if (!active_ || wave_ == nullptr) return 0.0F;
  const auto pointCount = static_cast<std::int64_t>(wave_->points.size());
  const auto last = pointCount - 1;
  const auto clamped = wave_->playbackMode == Sc88SamplePlaybackMode::oneShot ||
                           wave_->playbackMode == Sc88SamplePlaybackMode::reverseOneShot
      ? std::clamp(phase_, 0.0, static_cast<double>(last))
      : std::max(0.0, phase_);

  if (interpolation_ == Sc88DryInterpolation::nearest) {
    return pointAtVirtualIndex(static_cast<std::int64_t>(
        std::floor(clamped + 0.5))) * gain_;
  }

  const auto floorPhase = std::floor(clamped);
  const auto fraction = static_cast<float>(clamped - floorPhase);
  if (interpolation_ == Sc88DryInterpolation::sccoreFourTapFir &&
      interpolationKernel_ != nullptr && pointCount >= 4) {
    auto center = static_cast<std::int64_t>(floorPhase);
    if (wave_->playbackMode == Sc88SamplePlaybackMode::oneShot ||
        wave_->playbackMode == Sc88SamplePlaybackMode::reverseOneShot)
      center = std::clamp<std::int64_t>(center, 1, pointCount - 3);
    else
      center = std::max<std::int64_t>(center, 1);
    const auto phaseIndex = std::min<std::size_t>(
        static_cast<std::size_t>(fraction *
                                 static_cast<float>(sc88DryInterpolationPhaseCount)),
        sc88DryInterpolationPhaseCount - 1U);
    const auto& coefficients = interpolationKernel_->phases[phaseIndex];
    return (coefficients[0] * pointAtVirtualIndex(center - 1) +
            coefficients[1] * pointAtVirtualIndex(center) +
            coefficients[2] * pointAtVirtualIndex(center + 1) +
            coefficients[3] * pointAtVirtualIndex(center + 2)) * gain_;
  }

  const auto lower = static_cast<std::int64_t>(floorPhase);
  return std::lerp(pointAtVirtualIndex(lower),
                   pointAtVirtualIndex(lower + 1), fraction) * gain_;
}

float Sc88DryVoice::pointAtVirtualIndex(std::int64_t index) const noexcept {
  if (wave_ == nullptr || wave_->points.empty()) return 0.0F;
  const auto pointCount = static_cast<std::int64_t>(wave_->points.size());
  const auto last = pointCount - 1;
  if (index <= 0) return wave_->points.front();
  if (index <= last)
    return wave_->points[static_cast<std::size_t>(index)];
  if (wave_->playbackMode == Sc88SamplePlaybackMode::oneShot ||
      wave_->playbackMode == Sc88SamplePlaybackMode::reverseOneShot ||
      wave_->playbackMode == Sc88SamplePlaybackMode::unknown)
    return wave_->points.back();

  const auto loopStart = static_cast<std::int64_t>(wave_->loopStartPoint);
  const auto loopLength = pointCount - loopStart;
  if (loopLength <= 0) return wave_->points.back();
  const auto beforeLoop = loopStart == 0
      ? 0.0F
      : wave_->points[static_cast<std::size_t>(loopStart - 1)];
  const auto loopDrift = static_cast<double>(wave_->loopDeltaSum) *
                         static_cast<double>(wave_->predictorScale);
  const auto afterHead = index - pointCount;

  if (wave_->absolutePcm) {
    if (wave_->playbackMode == Sc88SamplePlaybackMode::forwardLoop) {
      const auto source = loopStart + afterHead % loopLength;
      return wave_->points[static_cast<std::size_t>(source)];
    }
    const auto cycleLength = loopLength * 2;
    const auto offset = afterHead % cycleLength;
    const auto source = offset < loopLength
        ? last - offset
        : loopStart + (offset - loopLength);
    return wave_->points[static_cast<std::size_t>(source)];
  }

  if (wave_->playbackMode == Sc88SamplePlaybackMode::forwardLoop) {
    const auto cycle = afterHead / loopLength;
    const auto offset = afterHead % loopLength;
    const auto source = loopStart + offset;
    const auto value = static_cast<double>(wave_->points.back()) +
        static_cast<double>(cycle) * loopDrift +
        static_cast<double>(wave_->points[static_cast<std::size_t>(source)] -
                            beforeLoop);
    return static_cast<float>(value);
  }

  const auto cycleLength = loopLength * 2;
  const auto cycle = afterHead / cycleLength;
  const auto offset = afterHead % cycleLength;
  const auto cycleBase = static_cast<double>(wave_->points.back()) +
                         static_cast<double>(cycle * 2) * loopDrift;
  if (offset < loopLength) {
    const auto source = last - offset;
    const auto beforeSource = source == 0
        ? 0.0F
        : wave_->points[static_cast<std::size_t>(source - 1)];
    return static_cast<float>(cycleBase +
        static_cast<double>(wave_->points.back() - beforeSource));
  }
  const auto source = loopStart + (offset - loopLength);
  return static_cast<float>(cycleBase + loopDrift +
      static_cast<double>(wave_->points[static_cast<std::size_t>(source)] -
                          beforeLoop));
}

void Sc88DryVoice::advance() noexcept {
  if (!active_ || wave_ == nullptr) return;
  const auto pointCount = static_cast<double>(wave_->points.size());
  phase_ += static_cast<double>(direction_) * diagnosticPhaseIncrement();

  switch (wave_->playbackMode) {
  case Sc88SamplePlaybackMode::forwardLoop:
  case Sc88SamplePlaybackMode::pingPongLoop:
    if (!enteredLoop_ && phase_ >= pointCount) {
      enteredLoop_ = true;
      sustainPitchActive_ = true;
    }
    break;
  case Sc88SamplePlaybackMode::oneShot:
    if (phase_ >= pointCount) active_ = false;
    break;
  case Sc88SamplePlaybackMode::reverseOneShot:
    if (phase_ < 0.0) active_ = false;
    break;
  case Sc88SamplePlaybackMode::unknown:
    active_ = false;
    break;
  }
}

float Sc88DryVoice::renderNext() noexcept {
  const auto value = sampleAtCurrentPhase();
  advance();
  return value;
}

} // namespace gehenna::adel::backends
